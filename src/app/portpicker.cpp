// SPDX-License-Identifier: Apache-2.0
#include "portpicker.h"

#include "certificateprompt.h"
#include "core/device.h"
#include "core/driverregistry.h"

#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

using namespace kvmux;

PortPicker::PortPicker(const DeviceConfig &config, QWidget *parent) : QDialog(parent)
{
	setWindowTitle(config.name);
	resize(440, 480);

	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(20, 18, 20, 16);
	layout->setSpacing(10);
	m_status = new QLabel(this);
	m_status->setObjectName(QStringLiteral("portStatus"));
	m_status->setWordWrap(true);
	layout->addWidget(m_status);
	m_filter = new QLineEdit(this);
	m_filter->setObjectName(QStringLiteral("portFilter"));
	m_filter->setPlaceholderText(tr("Filter by name or number"));
	m_filter->setAccessibleName(tr("Filter"));
	m_filter->setClearButtonEnabled(true);
	layout->addWidget(m_filter);
	connect(m_filter, &QLineEdit::textChanged, this, &PortPicker::applyFilter);
	m_list = new QListWidget(this);
	m_list->setObjectName(QStringLiteral("portList"));
	m_list->setAccessibleName(tr("Machines"));
	m_list->setSpacing(3);
	layout->addWidget(m_list, 1);
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
	m_ok = buttons->addButton(tr("Connect"), QDialogButtonBox::AcceptRole);
	m_ok->setProperty("role", "primary");
	m_ok->setEnabled(false);
	m_refresh = buttons->addButton(tr("Refresh"), QDialogButtonBox::ActionRole);
	m_refresh->setObjectName(QStringLiteral("portRefresh"));
	m_refresh->setAutoDefault(false);
	layout->addWidget(buttons);
	// Reads the list again: a guest may have been started or stopped meanwhile.
	connect(m_refresh, &QPushButton::clicked, this, [this] {
		if (!m_device)
			return;
		m_device->close();
		m_device->open();
	});
	connect(buttons, &QDialogButtonBox::accepted, this, &PortPicker::accept);
	connect(buttons, &QDialogButtonBox::rejected, this, &PortPicker::reject);
	connect(m_list, &QListWidget::itemActivated, this, &PortPicker::accept);
	connect(m_list, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item) {
		m_ok->setEnabled(item != nullptr);
		if (item)
			m_ok->setDefault(true); // Enter connects; without this, Cancel keeps the role it got while Connect was off
	});

	m_device = DriverRegistry::instance().create(config, this);
	if (!m_device) {
		m_status->setText(tr("This build has no driver named %1").arg(config.driver));
		m_refresh->setEnabled(false);
		return;
	}
	connect(m_device, &Device::stateChanged, this, &PortPicker::showState);
	connect(m_device, &Device::portsChanged, this, &PortPicker::showPorts);
	connect(m_device, &Device::certificateRejected, this, &PortPicker::askAboutCertificate, Qt::QueuedConnection);
	// After the dialog is up: a question about the certificate belongs on top of it.
	QTimer::singleShot(0, m_device, [this] { m_device->open(); });
	showState();
}

PortPicker::~PortPicker()
{
	// The device says that it closes when it goes: not to a dialog that is half gone.
	if (m_device) {
		m_device->disconnect(this);
		delete m_device;
	}
}

void PortPicker::showState()
{
	m_refresh->setEnabled(m_device->state() != Device::State::Connecting);
	switch (m_device->state()) {
	case Device::State::Disconnected:
	case Device::State::Connecting:
		m_status->setText(m_device->stateMessage().isEmpty() ? tr("Connecting...") : m_device->stateMessage());
		break;
	case Device::State::Connected:
		m_status->setText(m_list->count() ? tr("Choose the machine to connect to.") : tr("This login sees no machines."));
		break;
	case Device::State::Failed:
		m_status->setText(m_device->stateMessage());
		break;
	}
}

void PortPicker::showPorts()
{
	// The choice survives a new list, when the machine is still in it.
	const QString chosen = m_list->currentItem() ? m_list->currentItem()->data(Qt::UserRole).toString() : QString();
	m_list->clear();
	for (const PortInfo &port : m_device->ports()) {
		auto *item = new QListWidgetItem(QStringLiteral("%1\n%2").arg(port.name, port.detail), m_list);
		item->setData(Qt::UserRole, port.id);
		item->setData(Qt::UserRole + 1, port.name);
		if (!port.available) {
			item->setFlags(item->flags() & ~(Qt::ItemIsEnabled | Qt::ItemIsSelectable));
			item->setForeground(palette().brush(QPalette::Disabled, QPalette::Text));
		} else if (port.id == chosen) {
			m_list->setCurrentItem(item);
		}
	}
	applyFilter();
	showState();
}

void PortPicker::applyFilter()
{
	const QString wanted = m_filter->text().trimmed();
	for (int row = 0; row < m_list->count(); ++row) {
		QListWidgetItem *item = m_list->item(row);
		const bool shown = wanted.isEmpty() || item->text().contains(wanted, Qt::CaseInsensitive);
		item->setHidden(!shown);
		if (!shown && item == m_list->currentItem())
			m_list->setCurrentItem(nullptr);
	}
	if (wanted.isEmpty() || m_list->currentItem())
		return;
	// One machine left that can be opened: Enter connects to it.
	QListWidgetItem *only = nullptr;
	for (int row = 0; row < m_list->count(); ++row) {
		QListWidgetItem *item = m_list->item(row);
		if (item->isHidden() || !(item->flags() & Qt::ItemIsEnabled))
			continue;
		if (only)
			return;
		only = item;
	}
	if (only)
		m_list->setCurrentItem(only);
}

void PortPicker::askAboutCertificate(const QByteArray &sha256, const QString &details)
{
	if (sha256.isEmpty())
		return; // nothing to trust; the status line says what failed
	const bool changed = !m_device->config().tlsFingerprint.isEmpty();
	if (!askToTrustCertificate(this, m_device->config().name, changed, details))
		return;
	m_trusted = sha256;
	m_device->trustCertificate(sha256);
	m_device->open();
}

void PortPicker::accept()
{
	const QListWidgetItem *item = m_list->currentItem();
	if (!item || !(item->flags() & Qt::ItemIsEnabled))
		return;
	m_portId = item->data(Qt::UserRole).toString();
	m_portName = item->data(Qt::UserRole + 1).toString();
	QDialog::accept();
}
