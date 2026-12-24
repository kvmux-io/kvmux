// SPDX-License-Identifier: Apache-2.0
#include "portpage.h"
#include "noticebar.h"
#include <QPointer>

#include "certificateprompt.h"
#include "core/device.h"
#include "core/driverregistry.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

using namespace kvmux;

PortPage::PortPage(const DeviceConfig &config, QWidget *parent) : EditPage(config.name, tr("Devices"), tr("Connect"), parent)
{
	setObjectName(QStringLiteral("portPage"));
	m_status = new QLabel(this);
	m_status->setObjectName(QStringLiteral("portStatus"));
	m_status->setWordWrap(true);
	auto *top = new QHBoxLayout;
	m_filter = new QLineEdit(this);
	m_filter->setObjectName(QStringLiteral("portFilter"));
	m_filter->setPlaceholderText(tr("Filter by name or number"));
	m_filter->setAccessibleName(tr("Filter"));
	m_filter->setClearButtonEnabled(true);
	m_refresh = new QPushButton(tr("Refresh"), this);
	m_refresh->setObjectName(QStringLiteral("portRefresh"));
	m_refresh->setAutoDefault(false);
	top->addWidget(m_filter, 1);
	top->addWidget(m_refresh);
	m_list = new QListWidget(this);
	m_list->setObjectName(QStringLiteral("portList"));
	m_list->setAccessibleName(tr("Machines"));
	m_list->setSpacing(2);
	m_list->setMinimumHeight(260);
	body()->addWidget(m_status);
	body()->addLayout(top);
	body()->addWidget(m_list, 1);
	saveButton()->setEnabled(false);

	connect(m_filter, &QLineEdit::textChanged, this, &PortPage::applyFilter);
	// Reads the list again: a guest may have been started or stopped meanwhile.
	connect(m_refresh, &QPushButton::clicked, this, [this] {
		if (!m_device)
			return;
		m_device->close();
		m_device->open();
	});
	connect(m_list, &QListWidget::itemActivated, this, [this] { save(); });
	connect(m_list, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item) { saveButton()->setEnabled(item != nullptr); });

	m_device = DriverRegistry::instance().create(config, this);
	if (!m_device) {
		m_status->setText(tr("This build has no driver named %1").arg(config.driver));
		m_refresh->setEnabled(false);
		return;
	}
	connect(m_device, &Device::stateChanged, this, &PortPage::showState);
	connect(m_device, &Device::portsChanged, this, &PortPage::showPorts);
	connect(m_device, &Device::certificateRejected, this, &PortPage::askAboutCertificate, Qt::QueuedConnection);
	// After the page is up: a question about the certificate belongs on top of it.
	QTimer::singleShot(0, m_device, [this] { m_device->open(); });
	showState();
	m_filter->setFocus();
}

PortPage::~PortPage()
{
	// The device says that it closes when it goes: not to a page that is half gone.
	if (m_device) {
		m_device->disconnect(this);
		delete m_device;
	}
}

void PortPage::showState()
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

void PortPage::showPorts()
{
	// The choice survives a new list, when the machine is still in it.
	const QString chosenBefore = m_list->currentItem() ? m_list->currentItem()->data(Qt::UserRole).toString() : QString();
	m_list->clear();
	const int rowHeight = m_list->fontMetrics().lineSpacing() * 2 + 14; // two lines, whatever the display's scale
	for (const PortInfo &port : m_device->ports()) {
		auto *item = new QListWidgetItem(QStringLiteral("%1\n%2").arg(port.name, port.detail), m_list);
		item->setSizeHint(QSize(0, rowHeight));
		item->setData(Qt::UserRole, port.id);
		item->setData(Qt::UserRole + 1, port.name);
		item->setData(Qt::UserRole + 2, port.settings);
		if (!port.available) {
			item->setFlags(item->flags() & ~(Qt::ItemIsEnabled | Qt::ItemIsSelectable));
			item->setForeground(palette().brush(QPalette::Disabled, QPalette::Text));
		} else if (port.id == chosenBefore) {
			m_list->setCurrentItem(item);
		}
	}
	applyFilter();
	showState();
}

void PortPage::applyFilter()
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

void PortPage::askAboutCertificate(const QByteArray &sha256, const QString &details)
{
	if (sha256.isEmpty())
		return; // nothing to trust; the status line says what failed
	const bool changed = !m_device->config().tlsFingerprint.isEmpty();
	NoticeBar *bar = NoticeBar::of(this);
	if (!bar)
		return;
	const QPointer<PortPage> page(this);
	bar->ask(certificateQuestion(m_device->config().name, changed, details), {
		{tr("Cancel"), {}, {}, true},
		{tr("Trust This Certificate"), QStringLiteral("primary"), [page, sha256] {
			if (!page)
				return;
			emit page->certificateTrusted(sha256);
			page->m_device->trustCertificate(sha256);
			page->m_device->open();
		}},
	}, true);
}

bool PortPage::save()
{
	const QListWidgetItem *item = m_list->currentItem();
	if (!item || !(item->flags() & Qt::ItemIsEnabled))
		return false;
	emit chosen(item->data(Qt::UserRole).toString(), item->data(Qt::UserRole + 1).toString(), item->data(Qt::UserRole + 2).toMap());
	return true;
}
