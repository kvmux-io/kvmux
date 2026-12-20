// SPDX-License-Identifier: Apache-2.0
#include "mainwindow.h"

#include "actionsdialog.h"
#include "brand.h"

#include "devicedelegate.h"
#include "devicedialog.h"
#include "portpicker.h"
#include "sessionwindow.h"
#include "theme.h"

#include "core/driverregistry.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QSettings>
#include <QListWidget>
#include <QInputDialog>
#include <QMessageBox>
#include <QStatusBar>
#include <QStyleHints>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QActionGroup>
#include <QHBoxLayout>
#include <QPushButton>
#include <QVBoxLayout>

using namespace kvmux;

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent)
{
	setWindowTitle(QStringLiteral("kvmux"));
	resize(640, 520);

	auto *page = new QWidget(this);
	auto *layout = new QVBoxLayout(page);
	layout->setContentsMargins(18, 16, 18, 8);
	layout->setSpacing(12);

	// The heading, and what can be done with the list, in one row.
	auto *top = new QHBoxLayout;
	top->setSpacing(8);
	auto *heading = new QVBoxLayout;
	heading->setSpacing(0);
	auto *title = new QLabel(tr("Devices"), page);
	title->setObjectName(QStringLiteral("title"));
	QFont titleFont = title->font();
	titleFont.setPointSizeF(titleFont.pointSizeF() * 1.7);
	title->setFont(titleFont);
	m_subtitle = new QLabel(page);
	m_subtitle->setObjectName(QStringLiteral("subtitle"));
	heading->addWidget(title);
	heading->addWidget(m_subtitle);
	top->addLayout(heading, 1);
	const auto button = [&](const QString &text, const char *name, void (MainWindow::*slot)()) {
		auto *made = new QPushButton(text, page);
		made->setObjectName(QLatin1String(name));
		made->setAutoDefault(false);
		connect(made, &QPushButton::clicked, this, slot);
		top->addWidget(made, 0, Qt::AlignBottom);
		return made;
	};
	m_remove = button(tr("Remove"), "danger", &MainWindow::removeDevice);
	m_edit = button(tr("Edit..."), "editDevice", &MainWindow::editDevice);
	button(tr("Add..."), "addDevice", &MainWindow::addDevice);
	m_connect = button(tr("Connect"), "primary", &MainWindow::connectDevice);
	layout->addLayout(top);

	m_list = new QListWidget(page);
	m_list->setObjectName(QStringLiteral("deviceList"));
	m_list->setItemDelegate(new DeviceDelegate(m_list));
	m_list->setMouseTracking(true); // for the cards' hover
	m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
	m_list->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(m_list, &QListWidget::customContextMenuRequested, this, &MainWindow::showDeviceMenu);
	layout->addWidget(m_list, 1);
	setCentralWidget(page);
	connect(Theme::instance(), &Theme::changed, m_list->viewport(), qOverload<>(&QWidget::update));

	connect(m_list, &QListWidget::itemActivated, this, &MainWindow::connectDevice);
	connect(m_list, &QListWidget::itemSelectionChanged, this, &MainWindow::updateActions);
	connect(&m_store, &DeviceStore::changed, this, &MainWindow::refresh);
	connect(&m_manager, &SessionManager::sessionsChanged, this, &MainWindow::refresh);
	connect(&m_manager, &SessionManager::passwordProblem, this, [this](const QString &name, const QString &error) {
		statusBar()->showMessage(tr("The password of %1 could not be read: %2").arg(name, error), 8000);
	});
	statusBar()->showMessage(m_store.path());
	buildViewMenu();
	buildAgentsMenu();
	buildTray();
	refresh();
	// The screens of the open devices, in their rows, now and then.
	auto *thumbs = new QTimer(this);
	thumbs->setInterval(3000);
	connect(thumbs, &QTimer::timeout, this, &MainWindow::updateThumbnails);
	thumbs->start();
}

// An icon in the system's tray or menu bar that says, at a glance, whether a device is open and
// whether an agent has control of one. A click brings the device list back to the front.
void MainWindow::buildTray()
{
	if (!QSystemTrayIcon::isSystemTrayAvailable())
		return;
	m_tray = new QSystemTrayIcon(Brand::trayIcon(Brand::TrayState::Plain), this);
	auto *menu = new QMenu(this);
	const auto show = [this] {
		setWindowState(windowState() & ~Qt::WindowMinimized);
		this->show();
		raise();
		activateWindow();
	};
	menu->addAction(tr("Show kvmux"), this, show);
	menu->addSeparator();
	menu->addAction(tr("Quit"), qApp, &QCoreApplication::quit);
	m_tray->setContextMenu(menu);
#ifndef Q_OS_MACOS // there, a click opens the menu
	connect(m_tray, &QSystemTrayIcon::activated, this, [show](QSystemTrayIcon::ActivationReason reason) {
		if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick)
			show();
	});
#endif
	// Black or white follows the bar's colour, which can change while the program runs.
	connect(qGuiApp->styleHints(), &QStyleHints::colorSchemeChanged, this, &MainWindow::updateTray);
	m_tray->show();
}

void MainWindow::updateTray()
{
	if (!m_tray)
		return;
	int open = 0, agents = 0;
	for (const Session *session : m_manager.sessions()) {
		++open;
		if (session->agentAttached() && session->control() == Session::Control::Agent)
			++agents;
	}
	m_tray->setIcon(Brand::trayIcon(agents ? Brand::TrayState::AgentControl
		: open ? Brand::TrayState::Connected : Brand::TrayState::Plain));
	m_tray->setToolTip(agents ? tr("kvmux: %n open, an agent has control", nullptr, open)
		: open ? tr("kvmux: %n open", nullptr, open) : QStringLiteral("kvmux"));
}

void MainWindow::refresh()
{
	const QString selected = selectedId();
	m_list->clear();
	for (const DeviceConfig &config : m_store.devices()) {
		QString state;
		DeviceDelegate::State shown = DeviceDelegate::Idle;
		if (const Session *session = m_manager.session(config.id)) {
			switch (session->device()->state()) {
			case Device::State::Connecting: state = tr("connecting"); shown = DeviceDelegate::Connecting; break;
			case Device::State::Connected: state = tr("connected"); shown = DeviceDelegate::Connected; break;
			case Device::State::Failed: state = tr("failed: %1").arg(session->device()->stateMessage()); shown = DeviceDelegate::Failed; break;
			case Device::State::Disconnected: break;
			}
			if (session->agentAttached()) {
				state += state.isEmpty() ? tr("in use by an agent") : tr(", in use by an agent");
				if (shown == DeviceDelegate::Connected)
					shown = DeviceDelegate::Agent;
			}
		} else if (const int open = int(m_manager.portSessions(config.id).size())) {
			// A device with several machines behind it: each open one has a session of its own.
			state = tr("%n open", nullptr, open);
			shown = DeviceDelegate::Connected;
		}
		// The plain text is what assistive tools and tests read; the card is painted from the rest.
		auto *item = new QListWidgetItem(
			QStringLiteral("%1\n%2%3").arg(config.name, config.url.toString(), state.isEmpty() ? QString() : QStringLiteral("   -   ") + state), m_list);
		const DriverRegistry::Driver *driver = DriverRegistry::instance().driver(config.driver);
		item->setData(DeviceDelegate::IdRole, config.id);
		item->setData(DeviceDelegate::NameRole, config.name);
		item->setData(DeviceDelegate::DetailRole, QStringLiteral("%1  ·  %2").arg(config.url.toString(QUrl::RemoveScheme).mid(2), driver ? driver->title : config.driver));
		item->setData(DeviceDelegate::StateRole, int(shown));
		item->setData(DeviceDelegate::StateTextRole, state);
		if (config.id == selected)
			m_list->setCurrentItem(item);
	}
	updateThumbnails();
	updateTray();
	const int count = int(m_store.devices().size());
	m_subtitle->setText(count ? tr("%n saved", nullptr, count) : tr("None yet"));
	if (m_list->count() == 0) {
		auto *hint = new QListWidgetItem(tr("No devices yet.\nAdd... enters your first KVM."), m_list);
		hint->setFlags(Qt::NoItemFlags);
		hint->setData(DeviceDelegate::StateRole, int(DeviceDelegate::Hint));
	}
	updateActions();
}

QString MainWindow::selectedId() const
{
	const QListWidgetItem *item = m_list->currentItem();
	return item ? item->data(DeviceDelegate::IdRole).toString() : QString();
}

void MainWindow::updateActions()
{
	const bool any = !selectedId().isEmpty();
	m_connect->setEnabled(any);
	m_edit->setEnabled(any);
	m_remove->setEnabled(any);
}

void MainWindow::updateThumbnails()
{
	if (isMinimized() || !isVisible())
		return; // nobody sees them
	for (int row = 0; row < m_list->count(); ++row) {
		QListWidgetItem *item = m_list->item(row);
		const QString id = item->data(DeviceDelegate::IdRole).toString();
		// A device with several machines shows the first one that is open.
		Session *session = m_manager.session(id);
		if (!session && !id.isEmpty() && !m_manager.portSessions(id).isEmpty())
			session = m_manager.portSessions(id).first();
		QImage thumb;
		if (session && session->device()->state() == Device::State::Connected) {
			const VideoFrame frame = session->feed()->latestFrame();
			if (frame.isValid())
				thumb = frame.toImage().scaled(QSize(240, 135), Qt::KeepAspectRatio, Qt::SmoothTransformation);
		}
		if (thumb.isNull() != item->data(DeviceDelegate::ThumbRole).value<QImage>().isNull() || !thumb.isNull())
			item->setData(DeviceDelegate::ThumbRole, thumb);
	}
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
	if (!dialog.password().isEmpty())
		storePassword(id, dialog.config().name, dialog.password());
}

void MainWindow::storePassword(const QString &deviceId, const QString &deviceName, const QString &password)
{
	// The system's store may ask the person something first, in a window of its own that can
	// open behind this one (a keyring that has no password yet, a locked keychain).
	auto *slow = new QTimer(this);
	slow->setSingleShot(true);
	connect(slow, &QTimer::timeout, this, [this, deviceName] {
		statusBar()->showMessage(tr("Waiting for your system's password store to take the password of %1. It may be asking you something in a window of its own.").arg(deviceName));
	});
	slow->start(1500);
	m_secrets.write(deviceId, password, [this, slow, deviceName](const QString &error) {
		delete slow; // not later: the warning below waits in a loop of its own, where the timer would still fire
		statusBar()->showMessage(m_store.path());
		if (error.isEmpty())
			return;
		QString message = tr("%1 is saved, but its password could not be stored: %2").arg(deviceName, error);
#if defined(Q_OS_LINUX)
		message += QLatin1String("\n\n") + tr("kvmux keeps passwords in the desktop's keyring (GNOME Keyring, KWallet or another secret service), and never in its own files. Without one it cannot keep the password.");
#endif
		QMessageBox::warning(this, windowTitle(), message);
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
		storePassword(config->id, dialog.config().name, dialog.password());
}

void MainWindow::removeDevice()
{
	const auto config = m_store.device(selectedId());
	if (!config)
		return;
	if (QMessageBox::question(this, windowTitle(), tr("Remove %1 from the list?").arg(config->name)) != QMessageBox::Yes)
		return;
	const QStringList open = m_windows.keys(); // the device's own window, and those on its ports
	for (const QString &sessionId : open) {
		SessionWindow *window = m_windows.value(sessionId);
		if (window && SessionManager::deviceIdOf(sessionId) == config->id)
			window->close();
	}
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
	const auto show = [this](Session *session, const QString &error) {
		if (session)
			showSession(session);
		else
			QMessageBox::warning(this, windowTitle(), error);
	};
	const DriverRegistry::Driver *driver = DriverRegistry::instance().driver(config->driver);
	if (!driver || driver->portField.isEmpty() || !config->extra.value(driver->portField).toString().trimmed().isEmpty()) {
		m_manager.open(config->id, show);
		return;
	}
	// Several machines behind it and none named: ask which. Each gets a window of its own.
	m_secrets.read(config->id, [this, show, id = config->id](bool, const QString &password, const QString &) {
		auto config = m_store.device(id);
		if (!config)
			return;
		DeviceConfig withPassword = *config;
		withPassword.password = password;
		PortPicker picker(withPassword, this);
		const bool chosen = picker.exec() == QDialog::Accepted;
		if (!picker.trustedFingerprint().isEmpty()) {
			config->tlsFingerprint = picker.trustedFingerprint();
			m_store.save(*config);
		}
		if (chosen)
			m_manager.open(id, picker.portId(), picker.portName(), show);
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
	connect(window, &SessionWindow::configChanged, this, [this](const DeviceConfig &changed) {
		const QString id = SessionManager::deviceIdOf(changed.id);
		if (id == changed.id) {
			m_store.save(changed);
		} else if (auto saved = m_store.device(id)) {
			// One port of a saved device: only the trusted certificate is the device's own.
			saved->tlsFingerprint = changed.tlsFingerprint;
			m_store.save(*saved);
		}
	});
	window->show();
}

void MainWindow::showDeviceMenu(const QPoint &position)
{
	QListWidgetItem *item = m_list->itemAt(position);
	if (!item || item->data(DeviceDelegate::IdRole).toString().isEmpty())
		return;
	m_list->setCurrentItem(item);
	QMenu menu(this);
	menu.addAction(tr("Connect"), this, &MainWindow::connectDevice);
	menu.addAction(tr("Edit..."), this, &MainWindow::editDevice);
	if (const auto config = m_store.device(selectedId()); config && !config->actions.isEmpty()) {
		menu.addSeparator();
		for (const DeviceAction &action : config->actions) {
			menu.addAction(action.name, this, [this, device = *config, action] {
				statusBar()->showMessage(tr("%1: running...").arg(action.name));
				runDeviceAction(this, device, action, [this](const QString &message) { statusBar()->showMessage(message, 8000); });
			});
		}
	}
	menu.addSeparator();
	menu.addAction(tr("Remove"), this, &MainWindow::removeDevice);
	menu.exec(m_list->viewport()->mapToGlobal(position));
}

void MainWindow::buildViewMenu()
{
	QMenu *appearance = menuBar()->addMenu(tr("View"))->addMenu(tr("Appearance"));
	auto *group = new QActionGroup(this);
	const std::pair<QString, Theme::Choice> choices[] = {
		{tr("As the System"), Theme::Choice::System}, {tr("Light"), Theme::Choice::Light}, {tr("Dark"), Theme::Choice::Dark}};
	for (const auto &[title, choice] : choices) {
		QAction *action = appearance->addAction(title);
		action->setCheckable(true);
		action->setChecked(Theme::instance()->choice() == choice);
		group->addAction(action);
		connect(action, &QAction::triggered, this, [choice] { Theme::instance()->setChoice(choice); });
	}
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
	QAction *port = agents->addAction(tr("Port..."));
	port->setObjectName(QStringLiteral("agentPort"));
	connect(port, &QAction::triggered, this, [this] {
		QSettings settings;
		const int now = settings.value(QStringLiteral("mcp/port"), McpHttpServer::kDefaultPort).toInt();
		bool ok = false;
		const int wanted = QInputDialog::getInt(this, tr("MCP Server Port"),
			tr("The port agents connect to on this computer (usually %1).\nClients set up with a fixed address need the new one.")
				.arg(McpHttpServer::kDefaultPort), now, 1024, 65535, 1, &ok);
		if (!ok || wanted == now)
			return;
		settings.setValue(QStringLiteral("mcp/port"), wanted);
		if (m_http.isListening()) { // again, on the new port
			m_http.close();
			applyAgentSettings();
		}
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
	const int wanted = QSettings().value(QStringLiteral("mcp/port"), McpHttpServer::kDefaultPort).toInt();
	if (!m_http.isListening())
		m_agentStatus->setText(tr("Agents: off"));
	else if (m_http.port() == wanted)
		m_agentStatus->setText(tr("Agents: on, port %1").arg(m_http.port()));
	else // the port was taken: say so, a client with a fixed address will not find this one
		m_agentStatus->setText(tr("Agents: on, port %1 (%2 is taken)").arg(m_http.port()).arg(wanted));
}
