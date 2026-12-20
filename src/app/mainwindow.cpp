#include "mainwindow.h"

#include "devicedialog.h"
#include "sessionwindow.h"

#include "core/driverregistry.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenuBar>
#include <QSettings>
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
	connect(&m_manager, &SessionManager::sessionsChanged, this, &MainWindow::refresh);
	connect(&m_manager, &SessionManager::passwordProblem, this, [this](const QString &name, const QString &error) {
		statusBar()->showMessage(tr("The password of %1 could not be read: %2").arg(name, error), 8000);
	});
	statusBar()->showMessage(m_store.path());
	buildAgentsMenu();
	refresh();
}

void MainWindow::refresh()
{
	const QString selected = selectedId();
	m_list->clear();
	for (const DeviceConfig &config : m_store.devices()) {
		QString state;
		if (const Session *session = m_manager.session(config.id)) {
			switch (session->device()->state()) {
			case Device::State::Connecting: state = tr("connecting"); break;
			case Device::State::Connected: state = tr("connected"); break;
			case Device::State::Failed: state = tr("failed: %1").arg(session->device()->stateMessage()); break;
			case Device::State::Disconnected: break;
			}
			if (session->agentAttached())
				state += state.isEmpty() ? tr("in use by an agent") : tr(", in use by an agent");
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
	if (SessionWindow *window = m_windows.value(config->id))
		window->close();
	m_store.remove(config->id);
	m_secrets.remove(config->id);
}

void MainWindow::connectDevice()
{
	const auto config = m_store.device(selectedId());
	if (!config)
		return;
	if (SessionWindow *window = m_windows.value(config->id)) {
		// Already open: bring it forward, and try again if it had failed.
		window->showNormal();
		window->raise();
		window->activateWindow();
		if (window->device()->state() == Device::State::Failed || window->device()->state() == Device::State::Disconnected)
			window->device()->open();
		return;
	}
	m_manager.open(config->id, [this](Session *session, const QString &error) {
		if (session)
			showSession(session);
		else
			QMessageBox::warning(this, windowTitle(), error);
	});
}

// A window on a session: the person's own, or one an agent asked to be shown.
void MainWindow::showSession(Session *session)
{
	if (SessionWindow *open = m_windows.value(session->id())) {
		open->showNormal();
		open->raise();
		return;
	}
	auto *window = new SessionWindow(session); // its own window; deletes itself when closed
	m_windows.insert(session->id(), window);
	connect(window, &SessionWindow::configChanged, this, [this](const DeviceConfig &changed) { m_store.save(changed); });
	window->show();
}

void MainWindow::buildAgentsMenu()
{
	QSettings settings;
	QMenu *agents = menuBar()->addMenu(tr("Agents"));
	m_allowAgents = agents->addAction(tr("Let Agents Use the Devices (MCP Server)"));
	m_allowAgents->setCheckable(true);
	m_allowAgents->setChecked(settings.value(QStringLiteral("mcp/enabled"), false).toBool());
	m_showAgents = agents->addAction(tr("Show a Window When an Agent Uses a Device"));
	m_showAgents->setCheckable(true);
	m_showAgents->setChecked(settings.value(QStringLiteral("mcp/view"), true).toBool());
	agents->addSeparator();
	m_copyAgentSetup = agents->addAction(tr("Copy the Connection Settings"), this, [this] {
		// What MCP clients take in their configuration files.
		const QJsonObject server{{QStringLiteral("type"), QStringLiteral("http")}, {QStringLiteral("url"), m_http.url()},
			{QStringLiteral("headers"), QJsonObject{{QStringLiteral("Authorization"), QStringLiteral("Bearer ") + m_http.token()}}}};
		const QJsonObject setup{{QStringLiteral("mcpServers"), QJsonObject{{QStringLiteral("kvmux"), server}}}};
		QGuiApplication::clipboard()->setText(QString::fromUtf8(QJsonDocument(setup).toJson(QJsonDocument::Indented)));
		statusBar()->showMessage(tr("Copied. The token in it lets a program use your devices: keep it to yourself."), 6000);
	});
	connect(m_allowAgents, &QAction::toggled, this, [this](bool on) {
		QSettings().setValue(QStringLiteral("mcp/enabled"), on);
		applyAgentSettings();
	});
	connect(m_showAgents, &QAction::toggled, this, [this](bool on) {
		QSettings().setValue(QStringLiteral("mcp/view"), on);
		applyAgentSettings();
	});

	m_agentStatus = new QLabel(this);
	m_agentStatus->setObjectName(QStringLiteral("agentStatus"));
	statusBar()->addPermanentWidget(m_agentStatus);
	connect(&m_manager, &SessionManager::viewRequested, this, &MainWindow::showSession);
	applyAgentSettings();
}

void MainWindow::applyAgentSettings()
{
	m_mcp.setViewByDefault(m_showAgents->isChecked());
	if (m_allowAgents->isChecked() && !m_http.isListening()) {
		QString error;
		const quint16 port = quint16(QSettings().value(QStringLiteral("mcp/port"), McpHttpServer::kDefaultPort).toUInt());
		if (!m_http.listen(port, &error)) {
			QMessageBox::warning(this, windowTitle(), tr("The MCP server cannot listen on port %1: %2").arg(port).arg(error));
			m_allowAgents->setChecked(false); // comes back here, to the branch below
			return;
		}
	} else if (!m_allowAgents->isChecked() && m_http.isListening()) {
		m_http.close();
	}
	m_copyAgentSetup->setEnabled(m_http.isListening());
	m_agentStatus->setText(m_http.isListening() ? tr("Agents: on, port %1").arg(m_http.port()) : tr("Agents: off"));
}
