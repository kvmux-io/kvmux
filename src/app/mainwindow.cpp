// SPDX-License-Identifier: Apache-2.0
#include "mainwindow.h"
#include "noticebar.h"

#include "aboutpage.h"
#include "brand.h"
#include "clitool.h"

#include "devicedelegate.h"
#include "devicepage.h"
#include "passwordprompt.h"
#include "devicelist.h"
#include "portpage.h"
#include "sessionwindow.h"
#include "theme.h"

#include "core/driverregistry.h"
#include "core/drivers/ssh/sshconfig.h"

#include <QDir>
#include <QFileInfo>

#include <QClipboard>
#include <QCollator>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QLineEdit>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFrame>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QSettings>
#include <QListWidget>
#include <QStatusBar>
#include <QStyleHints>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QActionGroup>
#include <QHBoxLayout>
#include <QPushButton>
#include <QScreen>
#include <QDropEvent>
#include <QMouseEvent>
#include <QShortcut>
#include <QPainter>
#include <QPainterPath>
#include <QStackedWidget>
#include <QToolButton>
#include <QVBoxLayout>

using namespace kvmux;

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent)
{
	setWindowTitle(QStringLiteral("kvmux"));
	setMinimumSize(600, 460);
	resize(700, 600);
	// Where it was and how large, from the last run. Qt puts it back on a screen that is there.
	restoreGeometry(QSettings().value(QStringLiteral("window/geometry")).toByteArray());
	connect(qApp, &QCoreApplication::aboutToQuit, this, &MainWindow::saveGeometryNow);
	// The screen can change under a window that is open: a remote desktop session that is
	// connected again brings its own screen and scale.
	connect(qGuiApp, &QGuiApplication::primaryScreenChanged, this, [this] { QTimer::singleShot(300, this, &MainWindow::keepSizeAcrossScale); });
	connect(qGuiApp, &QGuiApplication::screenAdded, this, [this] { QTimer::singleShot(300, this, &MainWindow::keepSizeAcrossScale); });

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
	button(tr("Add..."), "addDevice", &MainWindow::addDevice);
	m_connect = button(tr("Connect"), "primary", &MainWindow::connectDevice);
	layout->addLayout(top);

	// What the list shows, in what order, and as rows or tiles.
	QSettings settings;
	auto *tools = new QHBoxLayout;
	tools->setSpacing(8);
	m_search = new QLineEdit(page);
	m_search->setObjectName(QStringLiteral("deviceSearch"));
	m_search->setAccessibleName(tr("Search"));
	m_search->setPlaceholderText(tr("Search by name, type or address"));
	m_search->setClearButtonEnabled(true);
	tools->addWidget(m_search, 1);
	m_sort = new QComboBox(page);
	m_sort->setObjectName(QStringLiteral("deviceSort"));
	m_sort->setAccessibleName(tr("Order"));
	m_sort->setToolTip(tr("The order of the list. Devices can be dragged in your own order only."));
	m_sort->addItem(tr("My own order"), QStringLiteral("custom"));
	m_sort->addItem(tr("By type"), QStringLiteral("type"));
	m_sort->addItem(tr("By name"), QStringLiteral("name"));
	m_sort->addItem(tr("Recently connected"), QStringLiteral("recent"));
	m_sort->setCurrentIndex(qMax(0, m_sort->findData(settings.value(QStringLiteral("list/order")).toString())));
	tools->addWidget(m_sort);
	m_view = new QToolButton(page);
	m_view->setObjectName(QStringLiteral("deviceView"));
	m_view->setCheckable(true);
	m_view->setChecked(settings.value(QStringLiteral("list/grid"), false).toBool());
	tools->addWidget(m_view);
	m_group = new QToolButton(page);
	m_group->setObjectName(QStringLiteral("deviceGroup"));
	m_group->setCheckable(true);
	m_group->setChecked(settings.value(QStringLiteral("list/grouped"), false).toBool());
	m_group->setAccessibleName(tr("Group by type"));
	m_group->setToolTip(tr("Group by type: a heading for each kind of device, which a click closes and opens."));
	tools->addWidget(m_group);
	layout->addLayout(tools);

	m_list = new DeviceList(page);
	m_list->setObjectName(QStringLiteral("deviceList"));
	m_list->setItemDelegate(new DeviceDelegate(m_list));
	m_list->setMouseTracking(true); // for the cards' hover
	m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
	m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); // rows are as wide as the list
	m_list->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(m_list, &QListWidget::customContextMenuRequested, this, &MainWindow::showDeviceMenu);
	// Dragging a row puts the device elsewhere in the list.
	connect(m_list, &DeviceList::orderChanged, this, &MainWindow::saveOrder);
	m_list->viewport()->installEventFilter(this); // the menu button of a row
	layout->addWidget(m_list, 1);

	m_list->setGrid(m_view->isChecked());
	connect(m_search, &QLineEdit::textChanged, this, &MainWindow::refresh);
	connect(m_sort, &QComboBox::currentIndexChanged, this, [this] {
		QSettings().setValue(QStringLiteral("list/order"), m_sort->currentData());
		refresh();
	});
	connect(m_view, &QToolButton::toggled, this, [this](bool grid) {
		QSettings().setValue(QStringLiteral("list/grid"), grid);
		m_list->setGrid(grid);
		showViewButton();
		refresh();
	});
	connect(m_group, &QToolButton::toggled, this, [this](bool grouped) {
		QSettings().setValue(QStringLiteral("list/grouped"), grouped);
		showGroupButton();
		refresh();
	});
	connect(Theme::instance(), &Theme::changed, this, &MainWindow::showViewButton);
	connect(Theme::instance(), &Theme::changed, this, &MainWindow::showGroupButton);
	showViewButton();
	showGroupButton();
	auto *find = new QShortcut(QKeySequence::Find, page);
	connect(find, &QShortcut::activated, this, [this] {
		m_search->setFocus();
		m_search->selectAll();
	});
	m_pages = new QStackedWidget(this);
	m_pages->addWidget(page);
	// Questions and warnings show in a bar above the pages, not in windows of their own.
	auto *central = new QWidget(this);
	auto *centralLayout = new QVBoxLayout(central);
	centralLayout->setContentsMargins(0, 0, 0, 0);
	centralLayout->setSpacing(0);
	auto *noticeHolder = new QWidget(central); // the bar's margins, which go when it goes
	auto *noticeRow = new QHBoxLayout(noticeHolder);
	noticeRow->setContentsMargins(20, 12, 20, 0);
	m_notice = new NoticeBar(noticeHolder);
	noticeRow->addWidget(m_notice);
	noticeHolder->hide();
	m_notice->setHolder(noticeHolder);
	centralLayout->addWidget(noticeHolder);
	centralLayout->addWidget(m_pages, 1);
	setCentralWidget(central);
	connect(m_pages, &QStackedWidget::currentChanged, m_notice, &NoticeBar::dismiss);
	connect(m_list, &QListWidget::currentRowChanged, m_notice, &NoticeBar::dismiss);
	auto *remove = new QShortcut(QKeySequence::Delete, m_list);
	remove->setContext(Qt::WidgetShortcut);
	connect(remove, &QShortcut::activated, this, &MainWindow::removeDevice);
	connect(Theme::instance(), &Theme::changed, m_list->viewport(), qOverload<>(&QWidget::update));

	connect(m_list, &QListWidget::itemActivated, this, &MainWindow::connectDevice);
	connect(m_list, &QListWidget::itemSelectionChanged, this, &MainWindow::updateActions);
	connect(&m_store, &DeviceStore::changed, this, &MainWindow::refresh);
	connect(&m_manager, &SessionManager::sessionsChanged, this, &MainWindow::refresh);
	connect(&m_manager, &SessionManager::passwordProblem, this, [this](const QString &name, const QString &error) {
		statusBar()->showMessage(tr("The password of %1 could not be read: %2").arg(name, error), 8000);
	});
	statusBar()->showMessage(m_store.path());
	buildAgentsMenu();
	buildToolsMenu();
	buildHelpMenu();
	buildAppearanceButton();
	buildTray();
	// The hosts of ~/.ssh/config follow that file. Its folder is watched, not the file: an
	// editor that saves replaces the file.
	if (m_showSshHosts) {
		const QString folder = QFileInfo(sshConfigPath()).absolutePath();
		if (QFileInfo(folder).isDir())
			m_sshWatcher.addPath(folder);
		auto *settle = new QTimer(this);
		settle->setSingleShot(true);
		settle->setInterval(300);
		connect(&m_sshWatcher, &QFileSystemWatcher::directoryChanged, settle, qOverload<>(&QTimer::start));
		connect(settle, &QTimer::timeout, this, &MainWindow::findSshHosts);
		findSshHosts(); // refreshes the list
	}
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

	// Only the devices that have every word of the search in their name, type or address.
	const DriverRegistry &registry = DriverRegistry::instance();
	const auto typeOf = [&registry](const DeviceConfig &config) {
		const DriverRegistry::Driver *driver = registry.driver(config.driver);
		return driver ? driver->title : config.driver;
	};
	const QStringList words = m_search->text().toCaseFolded().split(QLatin1Char(' '), Qt::SkipEmptyParts);
	// The saved devices, then the found ones that no saved device stands for.
	QList<DeviceConfig> all = m_store.devices();
	const qsizetype savedCount = all.size();
	for (const DeviceConfig &found : m_store.found()) {
		const QString host = found.extra.value(QStringLiteral("host")).toString();
		const bool saved = std::any_of(all.cbegin(), all.cbegin() + savedCount, [&](const DeviceConfig &config) {
			return config.driver == found.driver && (config.extra.value(QStringLiteral("host")).toString() == host
				|| config.url.host().compare(host, Qt::CaseInsensitive) == 0);
		});
		if (!saved)
			all.append(found);
	}
	const qsizetype foundCount = all.size() - savedCount;
	QList<DeviceConfig> listed;
	for (const DeviceConfig &config : std::as_const(all)) {
		const QString haystack = (config.name + QLatin1Char(' ') + typeOf(config) + QLatin1Char(' ') + config.driver + QLatin1Char(' ') + config.url.host()).toCaseFolded();
		if (std::all_of(words.cbegin(), words.cend(), [&haystack](const QString &word) { return haystack.contains(word); }))
			listed.append(config);
	}
	// In the chosen order; what is equal keeps the person's own order.
	const QString order = m_sort->currentData().toString();
	QCollator text;
	text.setNumericMode(true); // vm2 before vm10
	text.setCaseSensitivity(Qt::CaseInsensitive);
	if (order == QLatin1String("name")) {
		std::stable_sort(listed.begin(), listed.end(), [&text](const DeviceConfig &a, const DeviceConfig &b) { return text.compare(a.name, b.name) < 0; });
	} else if (order == QLatin1String("type")) {
		std::stable_sort(listed.begin(), listed.end(), [&](const DeviceConfig &a, const DeviceConfig &b) {
			const int byType = text.compare(typeOf(a), typeOf(b));
			return byType != 0 ? byType < 0 : text.compare(a.name, b.name) < 0;
		});
	} else if (order == QLatin1String("recent")) {
		QSettings settings;
		const auto when = [&settings](const DeviceConfig &config) { return settings.value(QStringLiteral("recent/") + config.id).toLongLong(); };
		std::stable_sort(listed.begin(), listed.end(), [&when](const DeviceConfig &a, const DeviceConfig &b) { return when(a) > when(b); });
	}
	m_list->setMovable(order == QLatin1String("custom") && words.isEmpty());

	// Grouped: the kinds in the order the program knows them, each under a heading. A heading
	// that is closed hides its devices, but not from a search.
	const bool grouped = m_group->isChecked();
	if (grouped) {
		QStringList kinds;
		for (const DriverRegistry::Driver &driver : registry.drivers())
			kinds.append(driver.name);
		const auto place = [&kinds](const DeviceConfig &config) {
			const qsizetype at = kinds.indexOf(config.driver);
			return at < 0 ? kinds.size() : at;
		};
		std::stable_sort(listed.begin(), listed.end(), [&place](const DeviceConfig &a, const DeviceConfig &b) { return place(a) < place(b); });
	}
	QSettings collapsedSettings;
	QString heading; // the kind whose heading was made last
	bool hidden = false;

	for (const DeviceConfig &config : std::as_const(listed)) {
		if (grouped && config.driver != heading) {
			heading = config.driver;
			const int members = int(std::count_if(listed.cbegin(), listed.cend(), [&](const DeviceConfig &other) { return other.driver == heading; }));
			hidden = words.isEmpty() && collapsedSettings.value(QStringLiteral("list/collapsed/") + heading, false).toBool();
			const QString title = DeviceDelegate::groupTitle(heading);
			auto *header = new QListWidgetItem(hidden ? tr("%1, %2, closed").arg(title).arg(members) : tr("%1, %2").arg(title).arg(members), m_list);
			header->setFlags(Qt::ItemIsEnabled);
			header->setData(DeviceDelegate::StateRole, int(DeviceDelegate::Header));
			header->setData(DeviceDelegate::TypeRole, heading);
			header->setData(DeviceDelegate::NameRole, title);
			header->setData(DeviceDelegate::DetailRole, QString::number(members));
			header->setData(DeviceDelegate::CollapsedRole, hidden);
		}
		if (grouped && hidden)
			continue;
		const bool found = m_store.isFound(config.id);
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
		const DriverRegistry::Driver *driver = DriverRegistry::instance().driver(config.driver);
		// Where it is: its address, or the machine it names another way (a host of ~/.ssh/config).
		const QString where = !config.url.isEmpty() ? config.url.toString(QUrl::RemoveScheme).mid(2)
			: driver ? config.extra.value(driver->portField).toString() : QString();
		const QString detail = found ? m_foundDetails.value(config.id)
			: where.isEmpty() ? (driver ? driver->title : config.driver)
			: QStringLiteral("%1  ·  %2").arg(where, driver ? driver->title : config.driver);
		auto *item = new QListWidgetItem(
			QStringLiteral("%1\n%2%3").arg(config.name, found ? detail : config.url.toString(), state.isEmpty() ? QString() : QStringLiteral("   -   ") + state), m_list);
		item->setData(DeviceDelegate::IdRole, config.id);
		item->setData(DeviceDelegate::TypeRole, config.driver);
		item->setData(DeviceDelegate::NameRole, config.name);
		item->setData(DeviceDelegate::FoundRole, found);
		item->setData(DeviceDelegate::DetailRole, detail);
		item->setData(DeviceDelegate::StateRole, int(shown));
		item->setData(DeviceDelegate::StateTextRole, state);
		if (config.id == selected)
			m_list->setCurrentItem(item);
	}
	updateThumbnails();
	updateTray();
	const int count = int(all.size());
	m_subtitle->setText(!count ? tr("None yet") : listed.size() < count ? tr("%1 of %2 shown").arg(listed.size()).arg(count)
		: foundCount ? tr("%1 saved, %2 from ~/.ssh/config").arg(savedCount).arg(foundCount) : tr("%n saved", nullptr, count));
	if (m_list->count() == 0) {
		auto *hint = new QListWidgetItem(count ? tr("No device matches the search.") : tr("No devices yet.\nAdd... enters your first KVM."), m_list);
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

// The hosts the user's SSH configuration names become devices that are found: shown and opened
// as the saved ones, but kept nowhere. Each is the SSH driver with that host's name, so the
// file says the rest (address, port, user, keys), as for ssh.
void MainWindow::findSshHosts()
{
	QList<DeviceConfig> found;
	m_foundDetails.clear();
	if (m_showSshHosts && m_showSshHosts->isChecked()) {
		for (const SshConfigHost &host : sshConfigHosts()) {
			DeviceConfig config;
			config.id = QStringLiteral("sshconfig:") + host.name;
			config.name = host.name;
			config.driver = QStringLiteral("ssh");
			config.extra.insert(QStringLiteral("host"), host.name);
			QString where = host.hostName.isEmpty() ? host.name : host.hostName;
			if (!host.user.isEmpty())
				where.prepend(host.user + QLatin1Char('@'));
			if (host.port > 0 && host.port != 22)
				where += QLatin1Char(':') + QString::number(host.port);
			m_foundDetails.insert(config.id, QStringLiteral("%1  ·  %2").arg(where, tr("SSH, from ~/.ssh/config")));
			found.append(config);
		}
	}
	m_store.setFound(found); // tells the list
}

// The device page, filled in for a found device: saving it there makes it the person's own,
// with a name, a password or other settings.
void MainWindow::saveFoundDevice()
{
	auto config = m_store.device(selectedId());
	if (!config || !m_store.isFound(config->id))
		return;
	config->id.clear();
	openDevicePage(*config);
}

void MainWindow::setCollapsed(const QString &driver, bool collapsed)
{
	QSettings().setValue(QStringLiteral("list/collapsed/") + driver, collapsed);
	refresh();
}

void MainWindow::updateActions()
{
	const bool any = !selectedId().isEmpty();
	m_connect->setEnabled(any);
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
	openDevicePage(fresh);
}

void MainWindow::editDevice()
{
	if (m_store.isFound(selectedId()))
		saveFoundDevice();
	else if (const auto config = m_store.device(selectedId()))
		openDevicePage(*config);
}

void MainWindow::openDevicePage(const DeviceConfig &config)
{
	closePages();
	auto *page = new DevicePage(config, m_pages);
	m_pages->addWidget(page);
	m_pages->setCurrentWidget(page);
	connect(page, &EditPage::closed, this, &MainWindow::closePages);
	connect(page, &DevicePage::saved, this, [this](const DeviceConfig &changed, const QString &password) {
		const QString id = m_store.save(changed);
		if (id.isEmpty()) {
			NoticeBar::warn(this, tr("Cannot write %1.").arg(m_store.path()));
			return;
		}
		if (!password.isEmpty())
			storePassword(id, changed.name, password);
		closePages();
		for (int row = 0; row < m_list->count(); ++row) {
			if (m_list->item(row)->data(DeviceDelegate::IdRole).toString() == id)
				m_list->setCurrentRow(row);
		}
		// The list was laid out while this page hid it: once it shows again, lay it out anew
		// and bring the device into view, or it stands alone at the top with nothing under it.
		QTimer::singleShot(0, m_list, [list = m_list] {
			list->doItemsLayout();
			if (list->currentItem())
				list->scrollToItem(list->currentItem());
		});
	});
	// One action is edited on a page of its own, over this one; it comes back here.
	connect(page, &DevicePage::actionEditRequested, this, [this, page, isNewDevice = config.id.isEmpty()](int row) {
		const DeviceConfig draft = page->draft();
		const bool isNew = row < 0 || row >= draft.actions.size();
		auto *actionPage = new ActionPage(isNew ? DeviceAction() : draft.actions.at(row), isNew, isNewDevice ? tr("Add Device") : tr("Edit Device"), m_pages);
		m_pages->addWidget(actionPage);
		m_pages->setCurrentWidget(actionPage);
		const auto leave = [this, page, actionPage] {
			m_pages->setCurrentWidget(page);
			m_pages->removeWidget(actionPage);
			actionPage->deleteLater();
		};
		connect(actionPage, &EditPage::closed, this, leave);
		connect(actionPage, &ActionPage::done, this, [page, leave, isNew, row](const DeviceAction &action) {
			page->setAction(isNew ? -1 : row, action);
			leave();
		});
	});
}

// Back to the device list, from whatever page is over it.
void MainWindow::closePages()
{
	m_pages->setCurrentIndex(0);
	while (m_pages->count() > 1) {
		QWidget *page = m_pages->widget(m_pages->count() - 1);
		m_pages->removeWidget(page);
		page->deleteLater();
	}
	m_list->setFocus();
}

void MainWindow::noteConnected(const QString &deviceId)
{
	QSettings().setValue(QStringLiteral("recent/") + deviceId, QDateTime::currentMSecsSinceEpoch());
	if (m_sort->currentData().toString() == QLatin1String("recent"))
		refresh();
}

// The button that changes between rows and tiles: its picture is what a click gives.
void MainWindow::showViewButton()
{
	const bool grid = m_view->isChecked();
	const qreal ratio = devicePixelRatioF();
	QPixmap picture(QSize(16, 16) * ratio);
	picture.setDevicePixelRatio(ratio);
	picture.fill(Qt::transparent);
	{
		QPainter painter(&picture);
		painter.setRenderHint(QPainter::Antialiasing);
		const QColor colour = Theme::instance()->colours().secondary;
		if (grid) { // to rows: three lines
			painter.setPen(QPen(colour, 1.6, Qt::SolidLine, Qt::RoundCap));
			for (qreal y : {4.0, 8.0, 12.0})
				painter.drawLine(QPointF(2.5, y), QPointF(13.5, y));
		} else { // to tiles: four squares
			painter.setPen(QPen(colour, 1.4));
			painter.setBrush(Qt::NoBrush);
			for (qreal x : {2.5, 9.5}) {
				for (qreal y : {2.5, 9.5})
					painter.drawRoundedRect(QRectF(x, y, 4, 4), 1, 1);
			}
		}
	}
	m_view->setIcon(QIcon(picture));
	m_view->setAccessibleName(grid ? tr("Show as a list") : tr("Show as a grid"));
	m_view->setToolTip(m_view->accessibleName());
}

void MainWindow::saveGeometryNow()
{
	QSettings().setValue(QStringLiteral("window/geometry"), saveGeometry());
}

bool MainWindow::event(QEvent *event)
{
	if (event->type() == QEvent::DevicePixelRatioChange || event->type() == QEvent::ScreenChangeInternal)
		QTimer::singleShot(300, this, &MainWindow::keepSizeAcrossScale);
	return QMainWindow::event(event);
}

void MainWindow::resizeEvent(QResizeEvent *event)
{
	QMainWindow::resizeEvent(event);
	if (m_scale == 0)
		m_scale = devicePixelRatioF();
	if (qFuzzyCompare(m_scale, devicePixelRatioF()) && !isMaximized() && !isFullScreen())
		m_sizeAtScale = size();
}

// A window made at one scale and shown at another keeps its number of screen pixels where the
// system does not tell it of the change (a window made while no one was connected to the
// desktop): at a larger scale it is then smaller than its content. So the size it had is put
// back, within the screen.
void MainWindow::keepSizeAcrossScale()
{
	const qreal scale = devicePixelRatioF();
	if (m_scale == 0 || qFuzzyCompare(m_scale, scale) || !m_sizeAtScale.isValid())
		return;
	m_scale = scale;
	if (isMaximized() || isFullScreen())
		return;
	QSize wanted = m_sizeAtScale.expandedTo(minimumSize());
	QRect place(pos(), wanted);
	if (const QScreen *here = screen()) {
		const QRect room = here->availableGeometry().adjusted(8, 40, -8, -8); // the frame and title bar
		place.setSize(wanted.boundedTo(room.size()));
		place.moveLeft(qBound(room.left(), place.left(), room.right() - place.width() + 1));
		place.moveTop(qBound(room.top(), place.top(), room.bottom() - place.height() + 1));
	}
	move(place.topLeft());
	resize(place.size());
}

void MainWindow::closeEvent(QCloseEvent *event)
{
	saveGeometryNow();
	QMainWindow::closeEvent(event);
}

// After a row was dragged: the list's order becomes the saved one.
void MainWindow::saveOrder()
{
	QStringList ids, saved;
	for (int row = 0; row < m_list->count(); ++row) {
		if (const QString id = m_list->item(row)->data(DeviceDelegate::IdRole).toString(); !id.isEmpty() && !m_store.isFound(id))
			ids.append(id);
	}
	for (const DeviceConfig &config : m_store.devices())
		saved.append(config.id);
	if (m_group->isChecked()) {
		// A grouped list shows each kind together, and not the devices under a closed heading.
		// So only the order within each kind is taken from it: the places that kind's shown
		// devices have in the saved order get them in their new order.
		QHash<QString, QStringList> shown; // by driver
		for (const QString &id : std::as_const(ids)) {
			if (const auto config = m_store.device(id))
				shown[config->driver].append(id);
		}
		QStringList merged;
		for (const DeviceConfig &config : m_store.devices()) {
			QStringList &queue = shown[config.driver];
			merged.append(ids.contains(config.id) && !queue.isEmpty() ? queue.takeFirst() : config.id);
		}
		ids = merged;
	}
	if (ids != saved && !m_store.reorder(ids))
		refresh(); // not written: show the order that is
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == m_list->viewport()) {
		if (event->type() == QEvent::MouseButtonRelease && !m_list->isMoving()) {
			// The three dots at the right of a row open its menu.
			const auto *mouse = static_cast<QMouseEvent *>(event);
			const QListWidgetItem *item = m_list->itemAt(mouse->position().toPoint());
			// A heading closes and opens its devices.
			if (mouse->button() == Qt::LeftButton && item && item->data(DeviceDelegate::StateRole).toInt() == DeviceDelegate::Header) {
				setCollapsed(item->data(DeviceDelegate::TypeRole).toString(), !item->data(DeviceDelegate::CollapsedRole).toBool());
				return true;
			}
			if (mouse->button() == Qt::LeftButton && item && !item->data(DeviceDelegate::IdRole).toString().isEmpty()
				&& DeviceDelegate::menuRect(m_list->visualItemRect(item), m_list->isGrid()).contains(mouse->position().toPoint())) {
				showDeviceMenu(mouse->position().toPoint());
				return true;
			}
		}
	}
	return QMainWindow::eventFilter(watched, event);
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
		NoticeBar::warn(this, message);
	});
}

void MainWindow::removeDevice()
{
	const auto config = m_store.device(selectedId());
	if (!config || m_store.isFound(config->id))
		return;
	const QString id = config->id;
	m_notice->ask(tr("Remove %1 from the list?").arg(config->name), {
		{tr("Cancel"), {}, {}, true},
		{tr("Remove"), QStringLiteral("danger"), [this, id] { removeConfirmed(id); }},
	});
}

void MainWindow::removeConfirmed(const QString &id)
{
	const auto config = m_store.device(id);
	if (!config)
		return;
	const QStringList open = m_windows.keys(); // the device's own window, and those on its ports
	for (const QString &sessionId : open) {
		SessionWindowBase *window = m_windows.value(sessionId);
		if (window && SessionManager::deviceIdOf(sessionId) == config->id)
			window->close();
	}
	m_store.remove(config->id);
	m_secrets.remove(config->id);
	QSettings().remove(QStringLiteral("recent/") + config->id);
}

void MainWindow::connectDevice()
{
	const auto config = m_store.device(selectedId());
	if (!config)
		return;
	if (SessionWindowBase *window = m_windows.value(config->id)) {
		// Already open: bring it forward, and try again if it had failed.
		window->showNormal();
		window->raise();
		window->activateWindow();
		if (window->device()->state() == Device::State::Failed || window->device()->state() == Device::State::Disconnected)
			window->device()->open();
		return;
	}
	const auto show = [this](Session *session, const QString &error) {
		if (session) {
			noteConnected(SessionManager::deviceIdOf(session->id()));
			showSession(session);
		} else {
			NoticeBar::warn(this, error);
		}
	};
	// The saved password first: a device without one is asked for it here, before anything
	// is sent to it.
	m_secrets.read(config->id, [this, show, id = config->id](bool, const QString &saved, const QString &error) {
		auto config = m_store.device(id);
		if (!config)
			return;
		if (!error.isEmpty())
			statusBar()->showMessage(tr("The password of %1 could not be read: %2").arg(config->name, error), 8000);
		const DriverRegistry::Driver *driver = DriverRegistry::instance().driver(config->driver);
		const bool needsPort = DriverRegistry::choosesPort(*config);
		const auto go = [this, show, id, needsPort](const QString &password) {
			const auto config = m_store.device(id);
			if (!config)
				return;
			if (!needsPort) {
				m_manager.open(id, {}, {}, show, password);
				return;
			}
			// Several machines behind it and none named: a page asks which. Each gets a window of its own.
			openPortPage(*config, password);
		};
		if (!saved.isEmpty() || (driver && driver->passwordOptional)) {
			go(saved);
			return;
		}
		const QString name = config->name;
		m_notice->askInput(config->user.isEmpty()
				? tr("No password is saved for %1. Enter it to connect.").arg(name)
				: tr("No password is saved for %1. Enter the password of %2 to connect.").arg(name, config->user),
			true, {}, tr("Remember it"), tr("Connect"), [this, go, id, name](const QString &typed, bool remember) {
				if (remember && !typed.isEmpty())
					storePassword(id, name, typed);
				go(typed);
			});
	});
}

void MainWindow::openPortPage(const DeviceConfig &config, const QString &password)
{
	closePages();
	DeviceConfig withPassword = config;
	withPassword.password = password;
	auto *page = new PortPage(withPassword, m_pages);
	m_pages->addWidget(page);
	m_pages->setCurrentWidget(page);
	const QString id = config.id;
	connect(page, &EditPage::closed, this, &MainWindow::closePages);
	connect(page, &PortPage::certificateTrusted, this, [this, id](const QByteArray &sha256) {
		if (auto saved = m_store.device(id)) {
			saved->tlsFingerprint = sha256;
			m_store.save(*saved);
		}
	});
	connect(page, &PortPage::chosen, this, [this, id, password](const QString &portId, const QString &portName, const QVariantMap &settings) {
		closePages();
		m_manager.open(id, portId, portName, [this, id](Session *session, const QString &error) {
			if (session) {
				noteConnected(id);
				showSession(session);
			} else {
				NoticeBar::warn(this, error);
			}
		}, password, settings);
	});
}

// A window on a session: the person's own, or one an agent asked to be shown.
void MainWindow::showSession(Session *session)
{
	if (SessionWindowBase *open = m_windows.value(session->id())) {
		open->showNormal();
		open->raise();
		return;
	}
	SessionWindowBase *window = openSessionWindow(session);
	m_windows.insert(session->id(), window);
	connect(window, &SessionWindowBase::configChanged, this, [this](const DeviceConfig &changed) {
		const QString id = SessionManager::deviceIdOf(changed.id);
		if (m_store.isFound(id))
			return; // nothing of it is kept
		if (id == changed.id) {
			m_store.save(changed);
		} else if (auto saved = m_store.device(id)) {
			// One port of a saved device: only the trusted certificate is the device's own.
			saved->tlsFingerprint = changed.tlsFingerprint;
			m_store.save(*saved);
		}
	});
	// A password typed after a refused login, to keep.
	connect(window, &SessionWindowBase::passwordToRemember, this, [this](const QString &sessionId, const QString &password) {
		const QString id = SessionManager::deviceIdOf(sessionId);
		if (const auto saved = m_store.device(id))
			storePassword(id, saved->name, password);
	});
	// A setting of the device that is changed in its window (the remote screen follows the window).
	connect(window, &SessionWindowBase::deviceSettingChanged, this, [this](const QString &sessionId, const QString &key, const QString &value) {
		auto saved = m_store.device(SessionManager::deviceIdOf(sessionId));
		if (!saved || m_store.isFound(saved->id))
			return;
		if (value.isEmpty())
			saved->extra.remove(key);
		else
			saved->extra.insert(key, value);
		m_store.save(*saved);
	});
	window->show();
}

void MainWindow::showDeviceMenu(const QPoint &position)
{
	QListWidgetItem *item = m_list->itemAt(position);
	if (item && item->data(DeviceDelegate::StateRole).toInt() == DeviceDelegate::Header) {
		showHeaderMenu(position);
		return;
	}
	if (!item || item->data(DeviceDelegate::IdRole).toString().isEmpty())
		return;
	m_list->setCurrentItem(item);
	QMenu menu(this);
	menu.addAction(tr("Connect"), this, &MainWindow::connectDevice);
	if (m_store.isFound(selectedId())) {
		// A host of ~/.ssh/config: it can be made a device of one's own, not changed or removed.
		menu.addAction(tr("Save as Device..."), this, &MainWindow::saveFoundDevice);
		menu.addSeparator();
		menu.addAction(tr("Hide the Hosts of ~/.ssh/config"), this, [this] { m_showSshHosts->setChecked(false); });
		menu.exec(m_list->viewport()->mapToGlobal(position));
		return;
	}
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

void MainWindow::showHeaderMenu(const QPoint &position)
{
	const QListWidgetItem *item = m_list->itemAt(position);
	if (!item)
		return;
	const QString driver = item->data(DeviceDelegate::TypeRole).toString();
	const bool collapsed = item->data(DeviceDelegate::CollapsedRole).toBool();
	const auto setAll = [this](bool closed) {
		QSettings settings;
		for (const DriverRegistry::Driver &known : DriverRegistry::instance().drivers())
			settings.setValue(QStringLiteral("list/collapsed/") + known.name, closed);
		refresh();
	};
	QMenu menu(this);
	menu.addAction(collapsed ? tr("Open") : tr("Close"), this, [this, driver, collapsed] { setCollapsed(driver, !collapsed); });
	menu.addAction(tr("Close All"), this, [setAll] { setAll(true); });
	menu.addAction(tr("Open All"), this, [setAll] { setAll(false); });
	if (driver == QLatin1String("ssh") && m_showSshHosts) {
		menu.addSeparator();
		menu.addAction(m_showSshHosts);
	}
	menu.exec(m_list->viewport()->mapToGlobal(position));
}

// The button that groups the list: a heading's arrow and line over two rows. It is a switch, and
// shows which way it is.
void MainWindow::showGroupButton()
{
	const qreal ratio = devicePixelRatioF();
	QPixmap picture(QSize(16, 16) * ratio);
	picture.setDevicePixelRatio(ratio);
	picture.fill(Qt::transparent);
	{
		QPainter painter(&picture);
		painter.setRenderHint(QPainter::Antialiasing);
		// Switched on, the button is filled with the accent (kvmux.qss), and the picture goes on top.
		const Theme::Colours &colours = Theme::instance()->colours();
		painter.setPen(QPen(m_group->isChecked() ? colours.onAccent : colours.secondary, 1.5, Qt::SolidLine, Qt::RoundCap,
							Qt::RoundJoin));
		painter.drawPolyline(QPolygonF({QPointF(2, 3), QPointF(4.2, 5.2), QPointF(6.4, 3)}));
		painter.drawLine(QPointF(9, 4), QPointF(14, 4));
		painter.drawLine(QPointF(5, 9), QPointF(14, 9));
		painter.drawLine(QPointF(5, 13), QPointF(14, 13));
	}
	m_group->setIcon(QIcon(picture));
}

// One button in the status line for the appearance: its picture says which of the three it is
// (a moon, a sun, or half of each for "as the system"), and a click goes to the next.
void MainWindow::buildAppearanceButton()
{
	m_appearance = new QToolButton(this);
	m_appearance->setObjectName(QStringLiteral("appearance"));
	m_appearance->setAutoRaise(true);
	m_appearance->setFocusPolicy(Qt::TabFocus);
	statusBar()->addPermanentWidget(m_appearance);
	const auto show = [this] {
		const Theme::Choice choice = Theme::instance()->choice();
		const qreal ratio = devicePixelRatioF();
		QPixmap picture(QSize(16, 16) * ratio);
		picture.setDevicePixelRatio(ratio);
		picture.fill(Qt::transparent);
		{
			QPainter painter(&picture);
			painter.setRenderHint(QPainter::Antialiasing);
			const QColor colour = Theme::instance()->colours().secondary;
			painter.setPen(QPen(colour, 1.4, Qt::SolidLine, Qt::RoundCap));
			if (choice == Theme::Choice::Dark) {
				// A moon: a disc with a bite out of it.
				QPainterPath moon, bite;
				moon.addEllipse(QPointF(8, 8), 6, 6);
				bite.addEllipse(QPointF(11, 5.5), 5, 5);
				painter.setPen(Qt::NoPen);
				painter.setBrush(colour);
				painter.drawPath(moon.subtracted(bite));
			} else if (choice == Theme::Choice::Light) {
				// A sun: a disc and its rays.
				painter.setBrush(colour);
				painter.drawEllipse(QPointF(8, 8), 3, 3);
				for (int ray = 0; ray < 8; ++ray) {
					painter.save();
					painter.translate(8, 8);
					painter.rotate(ray * 45);
					painter.drawLine(QPointF(0, -5.2), QPointF(0, -7));
					painter.restore();
				}
			} else {
				// As the system: a circle, one half filled.
				painter.setBrush(Qt::NoBrush);
				painter.drawEllipse(QPointF(8, 8), 6, 6);
				painter.setBrush(colour);
				painter.setPen(Qt::NoPen);
				painter.drawPie(QRectF(2, 2, 12, 12), 90 * 16, 180 * 16);
			}
		}
		m_appearance->setIcon(QIcon(picture));
		const QString now = choice == Theme::Choice::Dark ? tr("dark") : choice == Theme::Choice::Light ? tr("light") : tr("as the system");
		const QString next = choice == Theme::Choice::Dark ? tr("light") : choice == Theme::Choice::Light ? tr("as the system") : tr("dark");
		m_appearance->setAccessibleName(tr("Appearance: %1").arg(now));
		m_appearance->setToolTip(tr("Appearance: %1. Click for %2.").arg(now, next));
	};
	connect(m_appearance, &QToolButton::clicked, this, [] {
		const Theme::Choice choice = Theme::instance()->choice();
		Theme::instance()->setChoice(choice == Theme::Choice::Dark ? Theme::Choice::Light
			: choice == Theme::Choice::Light ? Theme::Choice::System : Theme::Choice::Dark);
	});
	connect(Theme::instance(), &Theme::changed, m_appearance, show);
	show();
}

void MainWindow::buildToolsMenu()
{
	QMenu *tools = menuBar()->addMenu(tr("Tools"));
	QAction *install = tools->addAction(tr("Install Command Line Tool..."));
	install->setObjectName(QStringLiteral("installCli"));
	install->setMenuRole(QAction::NoRole);
	connect(install, &QAction::triggered, this, [this] {
		m_notice->ask(CliTool::plan(), {
			{tr("Cancel"), {}, {}, true},
			{tr("Install"), QStringLiteral("primary"), [this] {
				CliTool::install(this, [this](bool ok, const QString &message) {
					if (ok)
						NoticeBar::tell(this, message);
					else
						NoticeBar::warn(this, message);
				});
			}},
		});
	});
	// Only where this build can open them.
	if (DriverRegistry::instance().driver(QStringLiteral("ssh"))) {
		tools->addSeparator();
		m_showSshHosts = tools->addAction(tr("Show the Hosts of ~/.ssh/config"));
		m_showSshHosts->setObjectName(QStringLiteral("showSshHosts"));
		m_showSshHosts->setCheckable(true);
		m_showSshHosts->setChecked(QSettings().value(QStringLiteral("list/sshConfig"), true).toBool());
		connect(m_showSshHosts, &QAction::toggled, this, [this](bool on) {
			QSettings().setValue(QStringLiteral("list/sshConfig"), on);
			findSshHosts();
		});
	}
}

void MainWindow::buildHelpMenu()
{
	QMenu *help = menuBar()->addMenu(tr("Help"));
	QAction *about = help->addAction(tr("About"), this, &MainWindow::openAboutPage);
	about->setObjectName(QStringLiteral("helpAbout"));
	about->setMenuRole(QAction::AboutRole); // a Mac shows it in the program's own menu, as "About kvmux"
	QAction *website = help->addAction(tr("Website"), this, [] { QDesktopServices::openUrl(QUrl(Brand::website())); });
	website->setObjectName(QStringLiteral("helpWebsite"));
	website->setMenuRole(QAction::NoRole);
}

// About is a page of this window, as everything else that is not a session.
void MainWindow::openAboutPage()
{
	closePages();
	auto *page = new AboutPage(m_pages);
	m_pages->addWidget(page);
	m_pages->setCurrentWidget(page);
	connect(page, &EditPage::closed, this, &MainWindow::closePages);
	setWindowState(windowState() & ~Qt::WindowMinimized);
	show();
	raise();
	activateWindow();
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
		m_notice->askInput(tr("The port agents connect to on this computer (usually %1). Clients set up with a fixed address need the new one.")
				.arg(McpHttpServer::kDefaultPort), false, QString::number(now), {}, tr("Set"), [this, now](const QString &typed, bool) {
			bool ok = false;
			const int wanted = typed.trimmed().toInt(&ok);
			if (!ok || wanted < 1024 || wanted > 65535) {
				NoticeBar::warn(this, tr("A port is a number from 1024 to 65535."));
				return;
			}
			if (wanted == now)
				return;
			QSettings().setValue(QStringLiteral("mcp/port"), wanted);
			if (m_http.isListening()) { // again, on the new port
				m_http.close();
				applyAgentSettings();
			}
		});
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
			NoticeBar::warn(this, tr("The MCP server cannot listen on port %1: %2").arg(port).arg(error));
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
