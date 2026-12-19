#include "devicedialog.h"

#include "core/driverregistry.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QMessageBox>

using namespace kvmux;

DeviceDialog::DeviceDialog(const DeviceConfig &config, QWidget *parent) : QDialog(parent), m_config(config)
{
	const bool isNew = config.id.isEmpty();
	setWindowTitle(isNew ? tr("Add Device") : tr("Edit Device"));

	auto *form = new QFormLayout(this);
	m_name = new QLineEdit(config.name, this);
	m_name->setPlaceholderText(tr("Shown in the list; the address when left empty"));
	form->addRow(tr("Name"), m_name);

	m_driver = new QComboBox(this);
	for (const DriverRegistry::Driver &driver : DriverRegistry::instance().drivers())
		m_driver->addItem(driver.title, driver.name);
	if (const int index = m_driver->findData(config.driver); index >= 0)
		m_driver->setCurrentIndex(index);
	form->addRow(tr("Type"), m_driver);

	m_url = new QLineEdit(config.url.toString(), this);
	m_url->setPlaceholderText(QStringLiteral("https://192.168.1.50"));
	m_url->setMinimumWidth(320);
	form->addRow(tr("Address"), m_url);

	m_user = new QLineEdit(isNew ? QStringLiteral("admin") : config.user, this);
	form->addRow(tr("User"), m_user);

	m_password = new QLineEdit(this);
	m_password->setEchoMode(QLineEdit::Password);
	if (!isNew)
		m_password->setPlaceholderText(tr("Unchanged"));
	form->addRow(tr("Password"), m_password);

	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
	connect(buttons, &QDialogButtonBox::accepted, this, &DeviceDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, this, &DeviceDialog::reject);
	form->addRow(buttons);
}

void DeviceDialog::accept()
{
	QString address = m_url->text().trimmed();
	// A bare host means HTTPS: these devices serve nothing useful over plain HTTP.
	if (!address.isEmpty() && !address.contains(QLatin1String("://")))
		address.prepend(QStringLiteral("https://"));
	const QUrl url(address);
	if (!url.isValid() || url.host().isEmpty()) {
		QMessageBox::warning(this, windowTitle(), tr("Enter the device's address, for example https://192.168.1.50."));
		m_url->setFocus();
		return;
	}
	if (url != m_config.url)
		m_config.tlsFingerprint.clear(); // another address is another device: trust starts over
	m_config.url = url;
	m_config.name = m_name->text().trimmed().isEmpty() ? url.host() : m_name->text().trimmed();
	m_config.driver = m_driver->currentData().toString();
	m_config.user = m_user->text().trimmed();
	QDialog::accept();
}

DeviceConfig DeviceDialog::config() const { return m_config; }
QString DeviceDialog::password() const { return m_password->text(); }
