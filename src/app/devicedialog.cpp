// SPDX-License-Identifier: Apache-2.0
#include "devicedialog.h"

#include "actionsdialog.h"

#include "core/driverregistry.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>

using namespace kvmux;

DeviceDialog::DeviceDialog(const DeviceConfig &config, QWidget *parent) : QDialog(parent), m_config(config)
{
	const bool isNew = config.id.isEmpty();
	setWindowTitle(isNew ? tr("Add Device") : tr("Edit Device"));

	m_form = new QFormLayout(this);
	m_form->setContentsMargins(20, 18, 20, 16);
	m_form->setHorizontalSpacing(14);
	m_form->setVerticalSpacing(10);
	m_form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
	m_name = new QLineEdit(config.name, this);
	m_name->setObjectName(QStringLiteral("deviceName"));
	m_name->setPlaceholderText(tr("Shown in the list; the address when left empty"));
	m_form->addRow(tr("Name"), m_name);

	m_driver = new QComboBox(this);
	m_driver->setObjectName(QStringLiteral("deviceType"));
	for (const DriverRegistry::Driver &driver : DriverRegistry::instance().drivers())
		m_driver->addItem(driver.title, driver.name);
	if (const int index = m_driver->findData(config.driver); index >= 0)
		m_driver->setCurrentIndex(index);
	m_form->addRow(tr("Type"), m_driver);

	m_url = new QLineEdit(config.url.toString(), this);
	m_url->setObjectName(QStringLiteral("deviceAddress"));
	m_url->setMinimumWidth(320);
	m_form->addRow(tr("Address"), m_url);

	m_user = new QLineEdit(config.user, this);
	m_user->setObjectName(QStringLiteral("deviceUser"));
	m_form->addRow(tr("User"), m_user);
	m_userHint = new QLabel(this);
	m_userHint->setWordWrap(true);
	m_userHint->setObjectName(QStringLiteral("hint")); // the quiet colour of a note
	m_form->addRow(QString(), m_userHint);

	m_password = new QLineEdit(this);
	m_password->setObjectName(QStringLiteral("devicePassword"));
	m_password->setEchoMode(QLineEdit::Password);
	if (!isNew)
		m_password->setPlaceholderText(tr("Unchanged"));
	m_form->addRow(tr("Password"), m_password);

	// What else belongs to the machine: see ActionsDialog. Saved with the device.
	auto *actionsRow = new QHBoxLayout;
	m_actions = new QLabel(this);
	m_actions->setObjectName(QStringLiteral("deviceActionCount"));
	auto *editActions = new QPushButton(tr("Actions..."), this);
	editActions->setObjectName(QStringLiteral("deviceActions"));
	editActions->setAutoDefault(false);
	actionsRow->addWidget(m_actions, 1);
	actionsRow->addWidget(editActions);
	m_form->addRow(tr("Actions"), actionsRow);
	connect(editActions, &QPushButton::clicked, this, [this] {
		DeviceConfig shown = m_config;
		shown.name = m_name->text().trimmed();
		shown.url = QUrl(m_url->text().trimmed().contains(QLatin1String("://")) ? m_url->text().trimmed() : QStringLiteral("https://") + m_url->text().trimmed());
		ActionsDialog dialog(shown, this);
		if (dialog.exec() == QDialog::Accepted) {
			m_config.actions = dialog.actions();
			showActionCount();
		}
	});
	showActionCount();

	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
	buttons->button(QDialogButtonBox::Ok)->setText(isNew ? tr("Add") : tr("Save"));
	buttons->setContentsMargins(0, 8, 0, 0);
	connect(buttons, &QDialogButtonBox::accepted, this, &DeviceDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, this, &DeviceDialog::reject);
	m_form->addRow(buttons);

	connect(m_driver, &QComboBox::currentIndexChanged, this, &DeviceDialog::driverChanged);
	driverChanged();
}

// Fits the dialog to the chosen type: its example address, its usual user, and a row for each
// setting of its own, between the password and the buttons.
void DeviceDialog::driverChanged()
{
	const DriverRegistry::Driver *driver = DriverRegistry::instance().driver(m_driver->currentData().toString());
	if (!driver)
		return;
	m_url->setPlaceholderText(driver->addressHint);
	// The usual user of the type, unless the person typed another.
	if (m_user->text().isEmpty() || m_user->text() == m_defaultUser)
		m_user->setText(driver->defaultUser);
	m_defaultUser = driver->defaultUser;
	m_userHint->setText(driver->userHint);
	m_form->setRowVisible(m_userHint, !driver->userHint.isEmpty());

	// What was typed survives a change of type and back.
	QHash<QString, QString> typed;
	for (auto field = m_fields.cbegin(); field != m_fields.cend(); ++field) {
		typed.insert(field.key(), fieldValue(field.value()));
		m_form->removeRow(field.value());
	}
	m_fields.clear();
	int row = m_form->rowCount() - 2; // before the actions and the buttons
	for (const DriverRegistry::Field &field : driver->fields) {
		const QString value = typed.value(field.key, m_config.extra.value(field.key).toString());
		QWidget *input;
		if (field.choices.isEmpty()) {
			auto *edit = new QLineEdit(value, this);
			edit->setPlaceholderText(field.hint);
			input = edit;
		} else {
			auto *choice = new QComboBox(this);
			for (const auto &[choiceValue, title] : field.choices)
				choice->addItem(title, choiceValue);
			// A value from a file written by hand that is none of them stays what it is.
			if (choice->findData(value) < 0)
				choice->addItem(value, value);
			choice->setCurrentIndex(choice->findData(value));
			choice->setToolTip(field.hint);
			input = choice;
		}
		input->setObjectName(QStringLiteral("deviceSetting_") + field.key);
		m_form->insertRow(row++, field.label, input);
		m_fields.insert(field.key, input);
	}
	adjustSize();
}

void DeviceDialog::accept()
{
	QString address = m_url->text().trimmed();
	// A bare host means HTTPS: these devices serve nothing useful over plain HTTP.
	if (!address.isEmpty() && !address.contains(QLatin1String("://")))
		address.prepend(QStringLiteral("https://"));
	const QUrl url(address);
	if (!url.isValid() || url.host().isEmpty()) {
		QMessageBox::warning(this, windowTitle(), tr("Enter the device's address, for example %1.").arg(m_url->placeholderText()));
		m_url->setFocus();
		return;
	}
	if (url != m_config.url)
		m_config.tlsFingerprint.clear(); // another address is another device: trust starts over
	m_config.url = url;
	m_config.name = m_name->text().trimmed().isEmpty() ? url.host() : m_name->text().trimmed();
	m_config.driver = m_driver->currentData().toString();
	m_config.user = m_user->text().trimmed();
	m_config.extra.clear();
	for (auto field = m_fields.cbegin(); field != m_fields.cend(); ++field) {
		if (const QString value = fieldValue(field.value()); !value.isEmpty())
			m_config.extra.insert(field.key(), value);
	}
	QDialog::accept();
}

QString DeviceDialog::fieldValue(const QWidget *field)
{
	if (const auto *choice = qobject_cast<const QComboBox *>(field))
		return choice->currentData().toString();
	if (const auto *edit = qobject_cast<const QLineEdit *>(field))
		return edit->text().trimmed();
	return {};
}

void DeviceDialog::showActionCount()
{
	QStringList names;
	for (const DeviceAction &action : m_config.actions)
		names.append(action.name);
	m_actions->setText(names.isEmpty() ? tr("None") : names.join(QStringLiteral(", ")));
}

DeviceConfig DeviceDialog::config() const { return m_config; }
QString DeviceDialog::password() const { return m_password->text(); }
