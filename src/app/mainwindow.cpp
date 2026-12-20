#include "mainwindow.h"

#include "devicedialog.h"
#include "sessionwindow.h"

#include "core/driverregistry.h"

#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QStatusBar>
#include <QToolBar>

using namespace kvmux;

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent)
{
	setWindowTitle(QStringLiteral("kvmux"));
	resize(520, 420);

	m_list = new QListWidget(this);
	m_list->setObjectName(QStringLiteral("deviceList"));
	m_list->setAlternatingRowColors(true);
	m_list->setSpacing(2);
	setCentralWidget(m_list);

	QToolBar *bar = addToolBar(tr("Devices"));
	bar->setMovable(false);
	bar->setToolButtonStyle(Qt::ToolButtonTextOnly);
	m_connect = bar->addAction(tr("Connect"), this, &MainWindow::connectDevice);
	bar->addSeparator();
	bar->addAction(tr("Add..."), this, &MainWindow::addDevice);
	m_edit = bar->addAction(tr("Edit..."), this, &MainWindow::editDevice);
	m_remove = bar->addAction(tr("Remove"), this, &MainWindow::removeDevice);

	connect(m_list, &QListWidget::itemActivated, this, &MainWindow::connectDevice);
	connect(m_list, &QListWidget::itemSelectionChanged, this, &MainWindow::updateActions);
	connect(&m_store, &DeviceStore::changed, this, &MainWindow::refresh);
	statusBar()->showMessage(m_store.path());
	refresh();
}

void MainWindow::refresh()
{
	const QString selected = selectedId();
	m_list->clear();
	for (const DeviceConfig &config : m_store.devices()) {
		QString state;
		if (const SessionWindow *session = m_sessions.value(config.id)) {
			switch (session->device()->state()) {
			case Device::State::Connecting: state = tr("connecting"); break;
			case Device::State::Connected: state = tr("connected"); break;
			case Device::State::Failed: state = tr("failed: %1").arg(session->device()->stateMessage()); break;
			case Device::State::Disconnected: break;
			}
		}
		auto *item = new QListWidgetItem(
			QStringLiteral("%1\n%2%3").arg(config.name, config.url.toString(), state.isEmpty() ? QString() : QStringLiteral("   -   ") + state), m_list);
		item->setData(Qt::UserRole, config.id);
		if (config.id == selected)
			m_list->setCurrentItem(item);
	}
	if (m_list->count() == 0) {
		auto *hint = new QListWidgetItem(tr("No devices yet. Use Add... to enter your first KVM."), m_list);
		hint->setFlags(Qt::NoItemFlags);
	}
	updateActions();
}

QString MainWindow::selectedId() const
{
	const QListWidgetItem *item = m_list->currentItem();
	return item ? item->data(Qt::UserRole).toString() : QString();
}

void MainWindow::updateActions()
{
	const bool any = !selectedId().isEmpty();
	m_connect->setEnabled(any);
	m_edit->setEnabled(any);
	m_remove->setEnabled(any);
}

void MainWindow::addDevice()
{
	DeviceConfig fresh;
	fresh.driver = QStringLiteral("glkvm");
	DeviceDialog dialog(fresh, this);
	if (dialog.exec() != QDialog::Accepted)
		return;
	const QString id = m_store.save(dialog.config());
	if (id.isEmpty()) {
		QMessageBox::warning(this, windowTitle(), tr("Cannot write %1.").arg(m_store.path()));
		return;
	}
	m_secrets.write(id, dialog.password(), [this](const QString &error) {
		if (!error.isEmpty())
			QMessageBox::warning(this, windowTitle(), tr("The password could not be stored: %1").arg(error));
	});
}

void MainWindow::editDevice()
{
	const auto config = m_store.device(selectedId());
	if (!config)
		return;
	DeviceDialog dialog(*config, this);
	if (dialog.exec() != QDialog::Accepted)
		return;
	if (m_store.save(dialog.config()).isEmpty()) {
		QMessageBox::warning(this, windowTitle(), tr("Cannot write %1.").arg(m_store.path()));
		return;
	}
	if (!dialog.password().isEmpty())
		m_secrets.write(config->id, dialog.password());
}

void MainWindow::removeDevice()
{
	const auto config = m_store.device(selectedId());
	if (!config)
		return;
	if (QMessageBox::question(this, windowTitle(), tr("Remove %1 from the list?").arg(config->name)) != QMessageBox::Yes)
		return;
	if (SessionWindow *session = m_sessions.value(config->id))
		session->close();
	m_store.remove(config->id);
	m_secrets.remove(config->id);
}

void MainWindow::connectDevice()
{
	const auto config = m_store.device(selectedId());
	if (!config)
		return;
	if (SessionWindow *session = m_sessions.value(config->id)) {
		// Already open: bring it forward, and try again if it had failed.
		session->showNormal();
		session->raise();
		session->activateWindow();
		if (session->device()->state() == Device::State::Failed || session->device()->state() == Device::State::Disconnected)
			session->device()->open();
		return;
	}
	m_secrets.read(config->id, [this, config = *config](bool, const QString &password, const QString &error) mutable {
		if (!error.isEmpty())
			QMessageBox::warning(this, windowTitle(), tr("The password could not be read: %1").arg(error));
		config.password = password;
		openSession(config);
	});
}

void MainWindow::openSession(DeviceConfig config)
{
	Device *device = DriverRegistry::instance().create(config);
	if (!device) {
		QMessageBox::warning(this, windowTitle(), tr("This build has no driver named %1.").arg(config.driver));
		return;
	}
	auto *session = new SessionWindow(device); // its own window; deletes itself when closed
	m_sessions.insert(config.id, session);
	connect(session, &SessionWindow::configChanged, this, [this](const DeviceConfig &changed) { m_store.save(changed); });
	connect(session, &SessionWindow::stateChanged, this, &MainWindow::refresh);
	connect(session, &QObject::destroyed, this, &MainWindow::refresh);
	session->show();
	refresh();
}
