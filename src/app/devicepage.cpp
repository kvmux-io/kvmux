// SPDX-License-Identifier: Apache-2.0
#include "devicepage.h"

#include "core/actionrunner.h"
#include "core/driverregistry.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include "noticebar.h"
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QVBoxLayout>

using namespace kvmux;

namespace {

QFormLayout *makeForm()
{
	auto *form = new QFormLayout;
	form->setContentsMargins(0, 0, 0, 0);
	form->setHorizontalSpacing(14);
	form->setVerticalSpacing(10);
	form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
	form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	return form;
}

// A bare host gets the scheme of its type's example address: https for the KVMs (they serve
// nothing useful over plain HTTP), vnc for a VNC server.
QUrl addressOf(const QString &typed, const QString &driverName)
{
	QString address = typed.trimmed();
	if (!address.isEmpty() && !address.contains(QLatin1String("://"))) {
		const DriverRegistry::Driver *driver = DriverRegistry::instance().driver(driverName);
		const QString scheme = driver ? QUrl(driver->addressHint).scheme() : QString();
		address.prepend((scheme.isEmpty() ? QStringLiteral("https") : scheme) + QLatin1String("://"));
	}
	return QUrl(address);
}

// "1600 x 900", "1600X900" and the like, as the setting has it: "1600x900". Empty: not a size.
QString screenSizeOf(const QString &typed)
{
	static const QRegularExpression pattern(QStringLiteral("^\\s*(\\d{3,4})\\s*[xX\u00d7*]\\s*(\\d{3,4})\\s*$"));
	const QRegularExpressionMatch match = pattern.match(typed);
	return match.hasMatch() ? match.captured(1) + QLatin1Char('x') + match.captured(2) : QString();
}

QString actionText(const DeviceAction &action)
{
	return QStringList{action.name, action.kind, action.method, action.target, action.headers, action.body,
		action.confirm ? QStringLiteral("1") : QStringLiteral("0"), action.agents ? QStringLiteral("1") : QStringLiteral("0")}
		.join(QChar(0x1f));
}

} // namespace

DevicePage::DevicePage(const DeviceConfig &config, QWidget *parent)
	: EditPage(config.id.isEmpty() ? tr("Add Device") : tr("Edit Device"), tr("Devices"), config.id.isEmpty() ? tr("Add") : tr("Save"), parent),
	  m_config(config)
{
	const bool isNew = config.id.isEmpty();
	setObjectName(QStringLiteral("devicePage"));

	m_form = makeForm();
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
	m_form->addRow(tr("Address"), m_url);

	m_user = new QLineEdit(config.user, this);
	m_user->setObjectName(QStringLiteral("deviceUser"));
	m_form->addRow(tr("User"), m_user);
	m_userHint = new QLabel(this);
	m_userHint->setWordWrap(true);
	m_userHint->setAlignment(Qt::AlignLeft | Qt::AlignTop); // right under the field it explains
	m_userHint->setObjectName(QStringLiteral("hint")); // the quiet colour of a note
	m_form->addRow(QString(), m_userHint);

	m_password = new QLineEdit(this);
	m_password->setObjectName(QStringLiteral("devicePassword"));
	m_password->setEchoMode(QLineEdit::Password);
	m_password->setPlaceholderText(isNew ? tr("Asked for when connecting, if left empty") : tr("Unchanged"));
	m_form->addRow(tr("Password"), m_password);
	body()->addLayout(m_form);

	// What else belongs to the machine: see DeviceAction. Saved with the device.
	auto *actionsTitle = new QLabel(tr("Actions"), this);
	actionsTitle->setObjectName(QStringLiteral("section"));
	body()->addSpacing(6);
	body()->addWidget(actionsTitle);
	auto *intro = new QLabel(tr("What else belongs to this machine: a network socket that powers it, a switch in front of it. Each action is a web request or a command, and appears in the device's menus."), this);
	intro->setObjectName(QStringLiteral("hint"));
	intro->setWordWrap(true);
	body()->addWidget(intro);

	m_actions = new QListWidget(this);
	m_actions->setObjectName(QStringLiteral("actionList"));
	m_actions->setAccessibleName(tr("Actions"));
	m_actions->setSpacing(3);
	m_actions->setMinimumHeight(70);
	m_actions->setMaximumHeight(150);
	body()->addWidget(m_actions);

	auto *row = new QHBoxLayout;
	const auto button = [&](const QString &text, const char *name) {
		auto *made = new QPushButton(text, this);
		made->setObjectName(QLatin1String(name));
		made->setAutoDefault(false);
		row->addWidget(made);
		return made;
	};
	QPushButton *add = button(tr("Add Action..."), "actionAdd");
	m_editAction = button(tr("Edit..."), "actionEdit");
	m_removeAction = button(tr("Remove"), "actionRemove");
	row->addStretch(1);
	m_runAction = button(tr("Run Now"), "actionRun");
	body()->addLayout(row);

	m_actionStatus = new QLabel(this);
	m_actionStatus->setObjectName(QStringLiteral("actionStatus"));
	m_actionStatus->setWordWrap(true);
	body()->addWidget(m_actionStatus);
	body()->addStretch(1);

	connect(add, &QPushButton::clicked, this, [this] { emit actionEditRequested(-1); });
	connect(m_editAction, &QPushButton::clicked, this, [this] { emit actionEditRequested(m_actions->currentRow()); });
	connect(m_actions, &QListWidget::itemActivated, this, [this] { emit actionEditRequested(m_actions->currentRow()); });
	connect(m_removeAction, &QPushButton::clicked, this, [this] {
		const int at = m_actions->currentRow();
		if (at >= 0 && at < m_config.actions.size()) {
			m_config.actions.removeAt(at);
			showActions();
		}
	});
	connect(m_runAction, &QPushButton::clicked, this, [this] {
		const int at = m_actions->currentRow();
		if (at < 0 || at >= m_config.actions.size())
			return;
		m_actionStatus->setText(tr("Running..."));
		runDeviceAction(this, draft(), m_config.actions.at(at), [status = QPointer<QLabel>(m_actionStatus)](const QString &message) {
			if (status)
				status->setText(message);
		});
	});
	connect(m_actions, &QListWidget::currentRowChanged, this, [this](int at) {
		m_editAction->setEnabled(at >= 0);
		m_removeAction->setEnabled(at >= 0);
		m_runAction->setEnabled(at >= 0);
	});
	showActions();

	connect(m_driver, &QComboBox::currentIndexChanged, this, &DevicePage::driverChanged);
	driverChanged();
	m_startState = state();
	m_name->setFocus();
}

// Fits the page to the chosen type: its example address, its usual user, and a row for each
// setting of its own, below the password.
void DevicePage::driverChanged()
{
	const DriverRegistry::Driver *driver = DriverRegistry::instance().driver(m_driver->currentData().toString());
	if (!driver)
		return;
	const bool isNew = m_config.id.isEmpty();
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
	using Kind = DriverRegistry::Field::Kind;
	for (const DriverRegistry::Field &field : driver->fields) {
		QString value = typed.value(field.key, m_config.extra.value(field.key).toString());
		QWidget *input;
		if (field.kind == Kind::Number) {
			auto *number = new QSpinBox(this);
			number->setRange(field.minimum, field.maximum);
			if (!field.unit.isEmpty())
				number->setSuffix(QLatin1Char(' ') + field.unit);
			if (!field.zeroText.isEmpty() && field.minimum == 0)
				number->setSpecialValueText(field.zeroText);
			bool ok = false;
			const int stored = value.toInt(&ok);
			number->setValue(ok ? stored : field.fallback);
			number->setProperty("fallback", field.fallback);
			number->setToolTip(field.hint);
			number->setMaximumWidth(160);
			input = number;
		} else if (field.kind == Kind::ScreenSize) {
			// A device saved with the older two settings shows them as one size.
			if (value.isEmpty() && !typed.contains(field.key)) {
				const QString width = m_config.extra.value(QStringLiteral("width")).toString(), height = m_config.extra.value(QStringLiteral("height")).toString();
				if (!width.isEmpty() && !height.isEmpty())
					value = width + QLatin1Char('x') + height;
				else if (isNew)
					value = QStringLiteral("window");
			}
			auto *size = new QComboBox(this);
			size->setEditable(true);
			size->setInsertPolicy(QComboBox::NoInsert);
			size->addItem(tr("As large as the window"), QStringLiteral("window"));
			size->addItem(QStringLiteral("1280 x 720"), QStringLiteral("1280x720"));
			size->addItem(QStringLiteral("1920 x 1080"), QString()); // what an empty setting means
			size->addItem(QStringLiteral("2560 x 1440"), QStringLiteral("2560x1440"));
			size->addItem(QStringLiteral("3840 x 2160"), QStringLiteral("3840x2160"));
			if (value == QLatin1String("1920x1080"))
				value.clear();
			if (const int at = size->findData(value); at >= 0)
				size->setCurrentIndex(at);
			else
				size->setEditText(QString(value).replace(QLatin1Char('x'), QStringLiteral(" x ")));
			size->setProperty("screenSize", true);
			size->setToolTip(field.hint);
			input = size;
		} else if (field.choices.isEmpty()) {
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
		m_form->addRow(field.label, input);
		// What the word means, on the field and on its label.
		if (!field.help.isEmpty()) {
			input->setToolTip(field.help);
			if (QWidget *label = m_form->labelForField(input))
				label->setToolTip(field.help);
		}
		m_fields.insert(field.key, input);
	}
}

// What a field says, as the setting is saved; empty for "as usual".
QString DevicePage::fieldValue(const QWidget *field)
{
	if (const auto *number = qobject_cast<const QSpinBox *>(field))
		return number->value() == number->property("fallback").toInt() ? QString() : QString::number(number->value());
	if (const auto *choice = qobject_cast<const QComboBox *>(field)) {
		if (!choice->isEditable())
			return choice->currentData().toString();
		// A size: one of the list by its text, or one that was typed. What is no size at all
		// stays as typed, for save() to refuse.
		const QString text = choice->currentText().trimmed();
		if (const int at = choice->findText(text, Qt::MatchFixedString); at >= 0)
			return choice->itemData(at).toString();
		const QString size = screenSizeOf(text);
		return size == QLatin1String("1920x1080") ? QString() : size.isEmpty() ? text : size;
	}
	if (const auto *edit = qobject_cast<const QLineEdit *>(field))
		return edit->text().trimmed();
	return {};
}

DeviceConfig DevicePage::draft() const
{
	DeviceConfig config = m_config;
	const QUrl url = addressOf(m_url->text(), m_driver->currentData().toString());
	config.url = url;
	config.driver = m_driver->currentData().toString();
	const DriverRegistry::Driver *driver = DriverRegistry::instance().driver(config.driver);
	config.name = !m_name->text().trimmed().isEmpty() ? m_name->text().trimmed()
		: !url.host().isEmpty() ? url.host() : QString();
	config.user = m_user->text().trimmed();
	config.extra.clear();
	for (auto field = m_fields.cbegin(); field != m_fields.cend(); ++field) {
		if (const QString value = fieldValue(field.value()); !value.isEmpty())
			config.extra.insert(field.key(), value);
	}
	// Without a name and an address: the machine it names (a host of ~/.ssh/config).
	if (config.name.isEmpty() && driver)
		config.name = config.extra.value(driver->portField).toString();
	if (config.name.isEmpty() && driver)
		config.name = driver->noAddressName;
	return config;
}

// Everything a person can change here, as one text.
QString DevicePage::state() const
{
	QStringList parts{m_name->text(), m_driver->currentData().toString(), m_url->text(), m_user->text(), m_password->text()};
	QStringList keys = m_fields.keys();
	keys.sort();
	for (const QString &key : std::as_const(keys))
		parts.append(key + QLatin1Char('=') + fieldValue(m_fields.value(key)));
	for (const DeviceAction &action : m_config.actions)
		parts.append(actionText(action));
	return parts.join(QChar(0x1e));
}

bool DevicePage::isChanged() const
{
	return state() != m_startState;
}

bool DevicePage::save()
{
	const QUrl url = addressOf(m_url->text(), m_driver->currentData().toString());
	const DriverRegistry::Driver *driver = DriverRegistry::instance().driver(m_driver->currentData().toString());
	// A device may do without an address when it names its machine another way (SSH: a host
	// of ~/.ssh/config).
	QWidget *named = driver && driver->addressOptional ? m_fields.value(driver->portField) : nullptr;
	const bool noAddress = m_url->text().trimmed().isEmpty() && named && !fieldValue(named).isEmpty();
	if (!noAddress && (!url.isValid() || url.host().isEmpty())) {
		NoticeBar::warn(this, named ? tr("Enter the device's address, for example %1, or fill in \"%2\".").arg(m_url->placeholderText(), driver->fields.first().label)
			: tr("Enter the device's address, for example %1.").arg(m_url->placeholderText()));
		m_url->setFocus();
		return false;
	}
	for (auto field = m_fields.cbegin(); field != m_fields.cend(); ++field) {
		if (!field.value()->property("screenSize").toBool())
			continue;
		const QString value = fieldValue(field.value());
		const QString size = screenSizeOf(value);
		const QStringList numbers = size.split(QLatin1Char('x'));
		const bool fits = numbers.size() == 2 && numbers.at(0).toInt() >= 640 && numbers.at(0).toInt() <= 8192
			&& numbers.at(1).toInt() >= 480 && numbers.at(1).toInt() <= 8192;
		if (!value.isEmpty() && value != QLatin1String("window") && !fits) {
			NoticeBar::warn(this, tr("Choose a screen size from the list, or type one as width x height, from 640 x 480 to 8192 x 8192. For example: 1600 x 900."));
			field.value()->setFocus();
			return false;
		}
	}
	DeviceConfig config = draft();
	if (url != m_config.url)
		config.tlsFingerprint.clear(); // another address is another device: trust starts over
	emit saved(config, m_password->text());
	return true;
}

void DevicePage::setAction(int row, const DeviceAction &action)
{
	if (row < 0 || row >= m_config.actions.size()) {
		m_config.actions.append(action);
		row = int(m_config.actions.size()) - 1;
	} else {
		m_config.actions[row] = action;
	}
	showActions();
	m_actions->setCurrentRow(row);
}

void DevicePage::showActions()
{
	const int at = m_actions->currentRow();
	m_actions->clear();
	for (const DeviceAction &action : std::as_const(m_config.actions)) {
		QString what = action.kind == QLatin1String("http") ? QStringLiteral("%1 %2").arg(action.method, action.target) : action.target;
		if (action.agents)
			what += tr("  (agents too)");
		m_actions->addItem(QStringLiteral("%1\n%2").arg(action.name, what));
	}
	if (m_actions->count() == 0) {
		auto *none = new QListWidgetItem(tr("None"), m_actions);
		none->setFlags(Qt::NoItemFlags);
	}
	m_actions->setCurrentRow(m_config.actions.isEmpty() ? -1 : qBound(0, at, m_actions->count() - 1));
	const bool any = !m_config.actions.isEmpty() && m_actions->currentRow() >= 0;
	m_editAction->setEnabled(any);
	m_removeAction->setEnabled(any);
	m_runAction->setEnabled(any);
}

ActionPage::ActionPage(const DeviceAction &action, bool isNew, const QString &backText, QWidget *parent)
	: EditPage(isNew ? tr("Add Action") : tr("Edit Action"), backText, isNew ? tr("Add") : tr("Done"), parent), m_action(action)
{
	setObjectName(QStringLiteral("actionPage"));
	m_form = makeForm();

	m_name = new QLineEdit(action.name, this);
	m_name->setObjectName(QStringLiteral("actionName"));
	m_name->setPlaceholderText(tr("For example: Power Cycle"));
	m_form->addRow(tr("Name"), m_name);

	m_kind = new QComboBox(this);
	m_kind->setObjectName(QStringLiteral("actionKind"));
	m_kind->addItem(tr("Web request"), QStringLiteral("http"));
	m_kind->addItem(tr("Command on this computer"), QStringLiteral("command"));
	m_kind->setCurrentIndex(qMax(0, m_kind->findData(action.kind)));
	m_form->addRow(tr("Kind"), m_kind);

	m_method = new QComboBox(this);
	m_method->setObjectName(QStringLiteral("actionMethod"));
	m_method->addItems({QStringLiteral("GET"), QStringLiteral("POST"), QStringLiteral("PUT")});
	m_method->setCurrentIndex(qMax(0, m_method->findText(action.method.toUpper())));
	m_form->addRow(tr("Method"), m_method);

	m_target = new QLineEdit(action.target, this);
	m_target->setObjectName(QStringLiteral("actionTarget"));
	m_form->addRow(tr("Address"), m_target);

	m_headers = new QPlainTextEdit(action.headers, this);
	m_headers->setObjectName(QStringLiteral("actionHeaders"));
	m_headers->setPlaceholderText(tr("One a line, for example: Authorization: Bearer abc"));
	m_headers->setFixedHeight(64);
	m_headers->setTabChangesFocus(true);
	m_form->addRow(tr("Headers"), m_headers);

	m_body = new QPlainTextEdit(action.body, this);
	m_body->setObjectName(QStringLiteral("actionBody"));
	m_body->setPlaceholderText(tr("Sent with POST and PUT"));
	m_body->setFixedHeight(64);
	m_body->setTabChangesFocus(true);
	m_form->addRow(tr("Body"), m_body);

	m_note = new QLabel(this);
	m_note->setObjectName(QStringLiteral("hint"));
	m_note->setWordWrap(true);
	m_form->addRow(QString(), m_note);

	m_confirm = new QCheckBox(tr("Ask before it runs"), this);
	m_confirm->setObjectName(QStringLiteral("actionConfirm"));
	m_confirm->setChecked(action.confirm);
	m_form->addRow(QString(), m_confirm);
	m_agents = new QCheckBox(tr("Agents may run it"), this);
	m_agents->setObjectName(QStringLiteral("actionAgents"));
	m_agents->setChecked(action.agents);
	m_form->addRow(QString(), m_agents);
	body()->addLayout(m_form);
	body()->addStretch(1);

	connect(m_kind, &QComboBox::currentIndexChanged, this, &ActionPage::kindChanged);
	connect(m_method, &QComboBox::currentIndexChanged, this, &ActionPage::kindChanged);
	kindChanged();
	m_startState = actionText(collect()); // as the page shows it, so an untouched page is unchanged
	m_name->setFocus();
}

void ActionPage::kindChanged()
{
	const bool http = m_kind->currentData().toString() == QLatin1String("http");
	m_form->setRowVisible(m_method, http);
	m_form->setRowVisible(m_headers, http);
	m_form->setRowVisible(m_body, http && m_method->currentText() != QLatin1String("GET"));
	if (auto *label = qobject_cast<QLabel *>(m_form->labelForField(m_target)))
		label->setText(http ? tr("Address") : tr("Command"));
	m_target->setPlaceholderText(http ? QStringLiteral("http://switch.example/port/3") : tr("The program and its arguments"));
	m_note->setText(http
		? tr("{host} stands for the host of the device's address, {name} for its name. All of this is kept in the device list as plain text, a token in a header too.")
		: tr("Run without a shell, so no pipes or redirections. {host} stands for the host of the device's address, {name} for its name."));
}

DeviceAction ActionPage::collect() const
{
	DeviceAction action = m_action;
	action.name = m_name->text().trimmed();
	action.kind = m_kind->currentData().toString();
	action.method = m_method->currentText();
	action.target = m_target->text().trimmed();
	action.headers = m_headers->toPlainText().trimmed();
	action.body = m_body->toPlainText();
	action.confirm = m_confirm->isChecked();
	action.agents = m_agents->isChecked();
	return action;
}

bool ActionPage::isChanged() const
{
	return actionText(collect()) != m_startState;
}

bool ActionPage::save()
{
	const DeviceAction action = collect();
	if (action.name.isEmpty() || action.target.isEmpty()) {
		NoticeBar::warn(this, tr("An action needs a name and %1.").arg(action.kind == QLatin1String("http") ? tr("an address") : tr("a command")));
		return false;
	}
	emit done(action);
	return true;
}

void runDeviceAction(QWidget *window, const DeviceConfig &device, const DeviceAction &action, std::function<void(const QString &message)> say)
{
	const QPointer<QWidget> asked(window);
	const auto run = [asked, device, action, say] {
		if (!asked)
			return;
		auto *runner = new ActionRunner(asked);
		const QString name = action.name;
		runner->run(device, action, [runner, asked, name, say](bool ok, const QString &message) {
			runner->deleteLater();
			if (!asked)
				return;
			say(QStringLiteral("%1: %2").arg(name, message));
			if (!ok)
				NoticeBar::warn(asked, QObject::tr("\"%1\" did not work.\n%2").arg(name, message));
		});
	};
	if (!action.confirm) {
		run();
		return;
	}
	const QString question = QObject::tr("Run \"%1\" for %2?").arg(action.name, device.name);
	if (NoticeBar *bar = NoticeBar::of(window)) {
		bar->ask(question, {
			{QObject::tr("Cancel"), {}, [say] { say({}); }, true},
			{QObject::tr("Run"), QStringLiteral("primary"), run},
		});
		return;
	}
	if (QMessageBox::question(window, window->window()->windowTitle(), question) != QMessageBox::Yes) {
		say({});
		return;
	}
	run();
}
