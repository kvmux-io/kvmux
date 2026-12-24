// SPDX-License-Identifier: Apache-2.0
#include "sessionwindow.h"
#include "noticebar.h"

#include "audioplayer.h"

#include "devicepage.h"
#include "passwordprompt.h"
#include "certificateprompt.h"
#include "mediapanel.h"
#include "sidepane.h"
#include "streampanel.h"
#include "terminalwindow.h"

#include "controlbanner.h"
#include "fullscreenbar.h"
#include "keygrab.h"
#include "videosurface.h"
#include "videoview.h"

#include "core/keymap.h"

#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QVBoxLayout>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QLocale>
#include <QStandardPaths>
#include <QGuiApplication>
#include <QActionGroup>
#include <QLabel>
#include <QMenuBar>
#include <QMimeData>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QStatusBar>
#include <QUrl>
#include <QTimer>
#include <QToolButton>

using namespace kvmux;

SessionWindowBase *openSessionWindow(Session *session)
{
	if (session->terminal())
		return new TerminalWindow(session);
	return new SessionWindow(session);
}

SessionWindow::SessionWindow(Session *session, QWidget *parent)
	: SessionWindowBase(parent), m_session(session), m_device(session->device()), m_feed(session->feed())
{
	Device *device = m_device;
	setAttribute(Qt::WA_DeleteOnClose);
	setWindowTitle(QStringLiteral("%1 - kvmux").arg(device->config().name));
	resize(1280, 780);

	m_view = new VideoView(device, this);
	setCentralWidget(m_view);
	m_notice = new NoticeBar(m_view, true); // over the top of the picture
	m_view->setFocus();
	connect(m_view, &VideoView::fullScreenToggleRequested, this, &SessionWindow::toggleFullScreen);
	connect(m_view, &VideoView::pasteRequested, this, &SessionWindow::pasteClipboard);
	connect(m_view, &VideoView::reconnectRequested, this, &SessionWindow::reconnect);
	connect(m_view, &VideoView::closeRequested, this, &SessionWindow::close);

	// Says how to get the pointer back while relative mouse holds it. Over the picture, so
	// that full screen shows it too.
	m_captureHint = new QLabel(tr("Press and release Ctrl+Alt to free the pointer"), m_view);
	m_captureHint->setObjectName(QStringLiteral("captureHint"));
	m_captureHint->setAttribute(Qt::WA_TransparentForMouseEvents);
	m_captureHint->setStyleSheet(QStringLiteral("QLabel { background: rgba(0, 0, 0, 190); color: white; padding: 6px 12px; border-radius: 6px; }"));
	m_captureHint->hide();
	connect(m_view, &VideoView::pointerCaptureChanged, this, [this](bool captured) {
		if (captured) {
			m_captureHint->adjustSize();
			m_captureHint->move((m_view->width() - m_captureHint->width()) / 2, 16);
			m_captureHint->show();
			m_captureHint->raise();
			QTimer::singleShot(4000, m_captureHint, &QWidget::hide);
			statusBar()->showMessage(m_captureHint->text());
		} else {
			m_captureHint->hide();
			statusBar()->clearMessage();
		}
	});

	m_status = new QLabel(this);
	m_status->setObjectName(QStringLiteral("sessionStatus"));
	statusBar()->addWidget(m_status, 1);
	m_recordStatus = new QLabel(this);
	m_recordStatus->setObjectName(QStringLiteral("recordStatus"));
	m_recordStatus->setStyleSheet(QStringLiteral("QLabel { color: #e5484d; font-weight: 600; }"));
	statusBar()->addPermanentWidget(m_recordStatus);
	m_recordStatus->hide();
	m_recordBadge = new QLabel(tr("\u25cf REC"), m_view);
	m_recordBadge->setObjectName(QStringLiteral("recordBadge"));
	m_recordBadge->setAttribute(Qt::WA_TransparentForMouseEvents);
	m_recordBadge->setStyleSheet(QStringLiteral("QLabel { background: rgba(0, 0, 0, 170); color: #ff5a5f; font-weight: 600; padding: 3px 9px; border-radius: 5px; }"));
	m_recordBadge->adjustSize();
	m_recordBadge->hide();
	Recorder *recorder = session->recorder();
	connect(recorder, &Recorder::started, this, &SessionWindow::updateRecording);
	connect(recorder, &Recorder::stopped, this, [this](const QString &file, const QString &error) {
		updateRecording();
		applyScreenSize(); // held back while the recording ran
		if (error.isEmpty())
			statusBar()->showMessage(tr("Recording saved: %1").arg(QDir::toNativeSeparators(file)), 10000);
		else
			NoticeBar::warn(this, tr("The recording ended: %1").arg(error));
	});
	connect(m_view, &VideoView::devicePointerMoved, recorder, &Recorder::setPointerPosition);
	m_pane = new SidePane(m_view);
	connect(m_pane, &SidePane::closed, this, [this] { m_view->setFocus(); });
	buildMenus();
	buildPane();

	// The bar of full screen has every menu the window has.
	QList<QMenu *> menus;
	for (const QAction *action : menuBar()->actions()) {
		if (action->menu())
			menus.append(action->menu());
	}
	m_bar = new FullScreenBar(device->config().name, menus, this);
	connect(m_bar, &FullScreenBar::paneRequested, m_pane, &SidePane::toggle);
	m_bar->setEdge(Qt::Edge(QSettings().value(QStringLiteral("fullScreen/barEdge"), int(Qt::TopEdge)).toInt()));
	connect(m_bar, &FullScreenBar::exitFullScreenRequested, this, &SessionWindow::toggleFullScreen);
	connect(m_view, &VideoView::pointerMoved, this, [this](const QPointF &position) {
		if (isFullScreen())
			m_bar->pointerAt(position);
	});

	connect(m_feed, &VideoFeed::frameReady, this, [this] { m_view->showFrame(m_feed->latestFrame()); });
	// Pictures stay on the GPU that decoded them while the renderer can draw them from there.
	// KVMUX_ZEROCOPY=0 turns that off, to compare or to get around a driver.
	m_feed->setKeepOnGpu(qEnvironmentVariable("KVMUX_ZEROCOPY") != QLatin1String("0"));
	connect(m_view->surface(), &VideoSurface::gpuPicturesUnusable, this, [this] { m_feed->setKeepOnGpu(false); });
	connect(device, &Device::stateChanged, this, &SessionWindow::updateStatus);
	connect(device, &Device::stateChanged, this, &SessionWindowBase::stateChanged);
	// The kind of mouse is a setting of the device, and a new connection starts with the usual.
	connect(device, &Device::stateChanged, this, [this](Device::State state) {
		if (state == Device::State::Connected && m_relativeMouse && m_relativeMouse->isChecked())
			m_device->setMouseRelative(true);
	});
	// A failure is told over the picture, with a way to try again and, after a refused login,
	// a place for another password.
	m_failure = new FailurePanel(m_view);
	connect(m_failure, &FailurePanel::retryRequested, this, &SessionWindow::reconnect);
	connect(m_failure, &FailurePanel::passwordEntered, this, [this](const QString &password, bool remember) {
		m_device->setPassword(password);
		if (remember)
			emit passwordToRemember(m_session->id(), password);
		reconnect();
	});
	connect(device, &Device::stateChanged, this, &SessionWindow::updateFailure);
	// Queued: the question must not open in the middle of the failing connection.
	connect(device, &Device::certificateRejected, this, &SessionWindow::askAboutCertificate, Qt::QueuedConnection);

	if (device->capabilities().testFlag(Capability::Clipboard)) {
		// The device hears of this computer's clipboard only while this window is the active
		// one: what is copied elsewhere meanwhile stays here. The device's settings decide
		// which directions are open at all.
		QClipboard *clipboard = QGuiApplication::clipboard();
		const auto offer = [this, clipboard] {
			if (!isActiveWindow())
				return;
			// A picture only when there is no text with it: a program that copies both means
			// the text. Neither goes back to where it came from.
			const QMimeData *data = clipboard->mimeData();
			if (data && data->hasUrls()) {
				QStringList paths;
				const QList<QUrl> urls = data->urls();
				for (const QUrl &url : urls) {
					if (url.isLocalFile())
						paths.append(url.toLocalFile());
				}
				if (!paths.isEmpty()) {
					if (paths != m_filesFromDevice)
						m_device->setClipboardFiles(paths);
					return;
				}
			}
			if (data && data->hasImage() && !data->hasText()) {
				const QImage image = clipboard->image();
				if (image != m_imageFromDevice)
					m_device->setClipboardImage(image);
				return;
			}
			const QString text = clipboard->text();
			if (text != m_clipboardFromDevice)
				m_device->setClipboardText(text);
		};
		connect(clipboard, &QClipboard::dataChanged, this, offer);
		connect(qGuiApp, &QGuiApplication::focusWindowChanged, this, offer);
		connect(device, &Device::clipboardTextReceived, this, [this, clipboard](const QString &text) {
			m_clipboardFromDevice = text;
			clipboard->setText(text);
		});
		connect(device, &Device::clipboardImageReceived, this, [this, clipboard](const QImage &image) {
			m_imageFromDevice = image;
			clipboard->setImage(image);
		});
		connect(device, &Device::clipboardFilesReceived, this, [this, clipboard](const QStringList &paths) {
			m_filesFromDevice = paths;
			QList<QUrl> urls;
			QByteArray gnome("copy");
			for (const QString &path : paths) {
				urls.append(QUrl::fromLocalFile(path));
				gnome += '\n' + urls.last().toEncoded();
			}
			auto *data = new QMimeData;
			data->setUrls(urls);
			// GNOME's file manager pastes only what says so in its own format.
			data->setData(QStringLiteral("x-special/gnome-copied-files"), gnome);
			clipboard->setMimeData(data);
			statusBar()->showMessage(tr("%n file(s) or folder(s) from the device are on the clipboard", nullptr, int(paths.size())), 8000);
		});
		connect(device, &Device::clipboardNotice, this, [this](const QString &message) { statusBar()->showMessage(message, 10000); });
	}

	auto *timer = new QTimer(this);
	timer->setInterval(1000);
	connect(timer, &QTimer::timeout, this, &SessionWindow::updateStatus);
	timer->start();
	m_statusClock.start();

	m_banner = new ControlBanner(m_view);
	m_view->installEventFilter(this); // to keep the banner in its place
	connect(m_banner, &ControlBanner::takeControlRequested, this, [this] {
		m_session->setControl(Session::Control::Person);
		m_view->setFocus();
	});
	connect(m_banner, &ControlBanner::giveControlRequested, this, [this] { m_session->setControl(Session::Control::Agent); });
	connect(session, &Session::changed, this, &SessionWindow::updateControl);

	// The session may be older than this window: show what it has.
	session->setPersonAttached(true);
	updateControl();
	updateFailure();
	if (m_feed->latestFrame().isValid())
		m_view->showFrame(m_feed->latestFrame());
}

SessionWindow::~SessionWindow()
{
	if (!m_session)
		return;
	// The session can live on, for an agent: it must not call into a window that is going, and
	// its pictures go back to system memory, where the agent reads them.
	// A recording is the person's: it ends with their window.
	m_session->recorder()->disconnect(this);
	m_session->recorder()->stop();
	m_session->disconnect(this);
	m_device->disconnect(this);
	m_feed->disconnect(this);
	m_feed->setKeepOnGpu(false);
	m_session->setPersonAttached(false);
}

// Who has control, in the banner, the menu and the picture's input.
void SessionWindow::updateControl()
{
	const bool agentHere = m_session->agentAttached();
	const bool mine = m_session->control() == Session::Control::Person;
	m_view->setInputEnabled(mine);
	m_banner->setState(!agentHere ? ControlBanner::State::Hidden : mine ? ControlBanner::State::PersonHasControl : ControlBanner::State::AgentHasControl);
	m_banner->place();
	if (m_giveControl)
		m_giveControl->setEnabled(agentHere && mine);
	updateStatus();
}

bool SessionWindow::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == m_view && event->type() == QEvent::Resize) {
		m_banner->place();
		m_failure->place();
		m_pane->place();
		m_recordBadge->move(m_view->width() - m_recordBadge->width() - 12, 12);
		if (m_matchWindow && m_matchWindow->isChecked())
			m_screenSizeTimer.start(); // again with each step of a drag: it fires once the drag rests
	}
	return SessionWindowBase::eventFilter(watched, event);
}

void SessionWindow::buildMenus()
{
	// No "&" accelerators: Alt belongs to the device.
	QMenu *session = menuBar()->addMenu(tr("Session"));
	session->setObjectName(QStringLiteral("sessionMenu"));
	QAction *again = session->addAction(tr("Reconnect"), this, &SessionWindow::reconnect);
	again->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_R));
	m_giveControl = session->addAction(tr("Give Control Back to the Agent"), this, [this] { m_session->setControl(Session::Control::Agent); });
	m_giveControl->setEnabled(false);
	if (m_device->capabilities().testFlag(Capability::VirtualMedia)) {
		// In the pane beside the picture: the machine's reaction is the point.
		QAction *media = session->addAction(tr("Virtual Media"), this, [this] { m_pane->open(QStringLiteral("media")); });
		media->setObjectName(QStringLiteral("virtualMedia"));
	}
	if (m_device->capabilities().testFlag(Capability::StreamSettings)) {
		QAction *stream = session->addAction(tr("Stream Settings"), this, [this] { m_pane->open(QStringLiteral("stream")); });
		stream->setObjectName(QStringLiteral("streamSettings"));
	}
	// The machine's sound plays on this computer unless the device is set up otherwise (its
	// Sound setting). Muting is for the moment, and remembered for each device.
	if (m_device->capabilities().testFlag(Capability::Audio)
		&& m_device->config().extra.value(QStringLiteral("sound")).toString().trimmed().toLower() != QLatin1String("off")) {
		const QString key = QStringLiteral("mute/%1").arg(m_device->config().id);
		m_audio = new AudioPlayer(m_device, this);
		QAction *mute = session->addAction(tr("Mute Sound"));
		mute->setObjectName(QStringLiteral("muteSound"));
		mute->setCheckable(true);
		mute->setChecked(QSettings().value(key, false).toBool());
		m_audio->setOn(!mute->isChecked());
		auto *button = new QToolButton(this);
		button->setObjectName(QStringLiteral("muteButton"));
		button->setAutoRaise(true);
		button->setFocusPolicy(Qt::NoFocus);
		statusBar()->addPermanentWidget(button);
		const auto show = [button, mute] {
			button->setText(mute->isChecked() ? tr("Sound: muted") : tr("Sound: on"));
			button->setToolTip(mute->isChecked() ? tr("Click to hear the machine's sound") : tr("Click to mute the machine's sound"));
		};
		show();
		connect(button, &QToolButton::clicked, mute, &QAction::toggle);
		connect(mute, &QAction::toggled, this, [this, key, show](bool muted) {
			QSettings().setValue(key, muted);
			m_audio->setOn(!muted);
			show();
		});
	}
	session->addSeparator();
	m_record = session->addAction(tr("Start Recording..."), this, &SessionWindow::toggleRecording);
	m_record->setObjectName(QStringLiteral("record"));
	m_record->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_R)); // works in full screen too
	if (m_device->capabilities().testFlag(Capability::Audio)) {
		QAction *sound = m_recordSound = session->addAction(tr("Record Sound"));
		sound->setObjectName(QStringLiteral("recordSound"));
		sound->setCheckable(true);
		sound->setChecked(QSettings().value(QStringLiteral("record/sound"), true).toBool());
		connect(sound, &QAction::toggled, this, [](bool on) { QSettings().setValue(QStringLiteral("record/sound"), on); });
	}
	{
		// For pictures kvmux compresses itself. A KVM's own video is saved as it arrives.
		QMenu *quality = session->addMenu(tr("Recording Quality"));
		quality->setToolTipsVisible(true);
		auto *group = new QActionGroup(this);
		const QString current = QSettings().value(QStringLiteral("record/quality"), QStringLiteral("standard")).toString();
		const struct {
			const char *name;
			const char *title;
			const char *tip;
		} choices[] = {
			{"standard", QT_TR_NOOP("Standard"), QT_TR_NOOP("Small files; fine for looking something up later")},
			{"high", QT_TR_NOOP("High"), QT_TR_NOOP("Sharp text and clean movement; about three times the size")},
			{"lossless", QT_TR_NOOP("Lossless"), QT_TR_NOOP("Every pixel as it was; very large files, .mkv only")},
		};
		for (const auto &choice : choices) {
			QAction *action = quality->addAction(tr(choice.title));
			action->setToolTip(tr(choice.tip));
			action->setCheckable(true);
			action->setChecked(current == QLatin1String(choice.name));
			group->addAction(action);
			const QString name = QLatin1String(choice.name);
			m_qualityActions.insert(name, action);
			connect(action, &QAction::triggered, this, [name] { QSettings().setValue(QStringLiteral("record/quality"), name); });
		}
		quality->addSeparator();
		QAction *note = quality->addAction(tr("A KVM's own video is saved as it arrives; its quality is in Stream Settings"));
		note->setEnabled(false);
	}
	session->addSeparator();
	QAction *closeWindow = session->addAction(tr("Close"), this, &SessionWindow::close);
	closeWindow->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_W));

	// The device's own actions, as saved when the session opened.
	if (!m_device->config().actions.isEmpty()) {
		QMenu *actions = menuBar()->addMenu(tr("Actions"));
		actions->setObjectName(QStringLiteral("actionsMenu"));
		for (const DeviceAction &action : m_device->config().actions) {
			actions->addAction(action.name, this, [this, action] {
				statusBar()->showMessage(tr("%1: running...").arg(action.name));
				runDeviceAction(this, m_device->config(), action, [this](const QString &message) { statusBar()->showMessage(message, 8000); });
			});
		}
	}

	QMenu *view = menuBar()->addMenu(tr("View"));
	view->setObjectName(QStringLiteral("viewMenu"));
	QAction *fullScreen = view->addAction(tr("Full Screen"), this, &SessionWindow::toggleFullScreen);
	fullScreen->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Return));
	QAction *panel = view->addAction(tr("Side Panel"), this, [this] { m_pane->toggle(); });
	panel->setObjectName(QStringLiteral("sidePanel"));

	QSettings settings;
	QMenu *barEdge = view->addMenu(tr("Full Screen Bar"));
	auto *edges = new QActionGroup(this);
	const struct {
		const char *title;
		Qt::Edge edge;
	} edgeChoices[] = {
		{QT_TR_NOOP("Top"), Qt::TopEdge}, {QT_TR_NOOP("Bottom"), Qt::BottomEdge},
		{QT_TR_NOOP("Left"), Qt::LeftEdge}, {QT_TR_NOOP("Right"), Qt::RightEdge},
	};
	const int currentEdge = settings.value(QStringLiteral("fullScreen/barEdge"), int(Qt::TopEdge)).toInt();
	for (const auto &choice : edgeChoices) {
		QAction *action = barEdge->addAction(tr(choice.title));
		action->setCheckable(true);
		action->setChecked(choice.edge == currentEdge);
		edges->addAction(action);
		const Qt::Edge edge = choice.edge;
		connect(action, &QAction::triggered, this, [this, edge] {
			QSettings().setValue(QStringLiteral("fullScreen/barEdge"), int(edge));
			m_bar->setEdge(edge);
		});
	}
	view->addSeparator();

	QAction *smallPointer = view->addAction(tr("Small Local Pointer"));
	smallPointer->setCheckable(true);
	smallPointer->setChecked(settings.value(QStringLiteral("view/smallPointer"), true).toBool());
	m_view->setSmallPointer(smallPointer->isChecked());
	connect(smallPointer, &QAction::toggled, this, [this](bool on) {
		QSettings().setValue(QStringLiteral("view/smallPointer"), on);
		m_view->setSmallPointer(on);
	});

	if (m_device->capabilities().testFlag(Capability::Resize)) {
		// The machine's screen takes the size of the picture's place in this window, so that
		// nothing is scaled. It is the device's own Screen size setting, "window"; switching it
		// off here gives the device the fixed size it had, or the usual one.
		const QVariantMap &extra = m_device->config().extra;
		const QString size = extra.value(QStringLiteral("size")).toString().trimmed().toLower();
		const QString fixedSize = size == QLatin1String("window") ? QString() : size;
		// Before the setting existed, this was kept apart, for each device.
		const QString oldKey = QStringLiteral("matchWindow/%1").arg(m_device->config().id);
		const bool oldChoice = size.isEmpty() && !extra.contains(QStringLiteral("width")) && settings.value(oldKey, false).toBool();
		m_matchWindow = view->addAction(tr("Match Window Size"));
		m_matchWindow->setObjectName(QStringLiteral("matchWindowSize"));
		m_matchWindow->setCheckable(true);
		m_matchWindow->setChecked(size == QLatin1String("window") || oldChoice);
		m_matchWindow->setToolTip(tr("The remote screen takes this window's size. While a recording runs, it keeps the size it has."));
		m_screenSizeTimer.setSingleShot(true);
		m_screenSizeTimer.setInterval(350);
		connect(&m_screenSizeTimer, &QTimer::timeout, this, &SessionWindow::applyScreenSize);
		connect(m_matchWindow, &QAction::toggled, this, [this, oldKey, fixedSize](bool on) {
			QSettings().remove(oldKey);
			emit deviceSettingChanged(m_session->id(), QStringLiteral("size"), on ? QStringLiteral("window") : fixedSize);
			applyScreenSize();
		});
		if (m_matchWindow->isChecked())
			m_screenSizeTimer.start();
	}

	if (m_device->capabilities().testFlag(Capability::MouseRelative)) {
		// Remembered for each device: it is the machine behind it that needs this or not.
		const QString key = QStringLiteral("relativeMouse/%1").arg(m_device->config().id);
		m_relativeMouse = view->addAction(tr("Relative Mouse"));
		m_relativeMouse->setObjectName(QStringLiteral("relativeMouse"));
		m_relativeMouse->setCheckable(true);
		m_relativeMouse->setChecked(settings.value(key, false).toBool());
		m_relativeMouse->setToolTip(tr("For machines that ignore the usual mouse. A click in the picture captures the pointer; Ctrl+Alt frees it."));
		m_view->setRelativeMouse(m_relativeMouse->isChecked());
		connect(m_relativeMouse, &QAction::toggled, this, [this, key](bool on) {
			QSettings().setValue(key, on);
			m_view->setRelativeMouse(on);
			m_device->setMouseRelative(on);
			statusBar()->showMessage(on ? tr("Relative mouse: click in the picture to capture the pointer, Ctrl+Alt frees it")
										: tr("Relative mouse is off"), 6000);
		});
	}

	QMenu *keys = menuBar()->addMenu(tr("Keys"));
	keys->setObjectName(QStringLiteral("keysMenu"));
	if (KeyGrab::isSupported()) {
		QAction *grab = keys->addAction(tr("Send System Keys to Device"));
		grab->setCheckable(true);
		grab->setChecked(settings.value(QStringLiteral("keys/grabSystemKeys"), true).toBool());
		m_view->setGrabSystemKeys(grab->isChecked());
		connect(grab, &QAction::toggled, this, [this](bool on) {
			QSettings().setValue(QStringLiteral("keys/grabSystemKeys"), on);
			m_view->setGrabSystemKeys(on);
		});
	}
	QAction *paste = keys->addAction(tr("Paste Clipboard Text"), this, &SessionWindow::pasteClipboard);
	paste->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_V));
	keys->addSeparator();

	// The combinations this computer keeps for itself, or that are awkward to press.
	const struct {
		const char *title;
		QList<quint16> usages;
	} combinations[] = {
		{QT_TR_NOOP("Ctrl+Alt+Delete"), {Hid::LeftCtrl, Hid::LeftAlt, Hid::Delete}},
		{QT_TR_NOOP("Alt+Tab"), {Hid::LeftAlt, Hid::Tab}},
		{QT_TR_NOOP("Alt+F4"), {Hid::LeftAlt, Hid::F4}},
		{QT_TR_NOOP("Windows / Command Key"), {Hid::LeftMeta}},
		{QT_TR_NOOP("Ctrl+Escape"), {Hid::LeftCtrl, Hid::Escape}},
		{QT_TR_NOOP("Print Screen"), {Hid::PrintScreen}},
		{QT_TR_NOOP("Ctrl+Alt+F1"), {Hid::LeftCtrl, Hid::LeftAlt, Hid::F1}},
	};
	for (const auto &combination : combinations) {
		const QList<quint16> usages = combination.usages;
		keys->addAction(tr(combination.title), this, [this, usages] {
			if (m_view->inputEnabled())
				m_device->tapKeys(usages);
		});
	}
}

// The pane's sections: what the device has, then recording and the device's own actions.
void SessionWindow::buildPane()
{
	if (m_device->capabilities().testFlag(Capability::VirtualMedia))
		m_pane->addSection(QStringLiteral("media"), tr("Media"), new MediaPanel(m_device));
	if (m_device->capabilities().testFlag(Capability::StreamSettings))
		m_pane->addSection(QStringLiteral("stream"), tr("Stream"), new StreamPanel(m_device));

	auto *recording = new QWidget;
	auto *layout = new QVBoxLayout(recording);
	layout->setContentsMargins(14, 12, 14, 12);
	layout->setSpacing(10);
	m_paneRecord = new QPushButton(recording);
	m_paneRecord->setObjectName(QStringLiteral("paneRecord"));
	m_paneRecord->setProperty("role", QStringLiteral("primary"));
	m_paneRecord->setAutoDefault(false);
	connect(m_paneRecord, &QPushButton::clicked, this, &SessionWindow::toggleRecording);
	layout->addWidget(m_paneRecord, 0, Qt::AlignLeft);
	m_paneRecordInfo = new QLabel(recording);
	m_paneRecordInfo->setObjectName(QStringLiteral("paneRecordInfo"));
	m_paneRecordInfo->setWordWrap(true);
	layout->addWidget(m_paneRecordInfo);
	auto *qualityLabel = new QLabel(tr("Quality of the next recording"), recording);
	qualityLabel->setObjectName(QStringLiteral("section"));
	layout->addWidget(qualityLabel);
	auto *quality = new QComboBox(recording);
	quality->setObjectName(QStringLiteral("paneQuality"));
	quality->setAccessibleName(tr("Recording quality"));
	for (const char *name : {"standard", "high", "lossless"}) {
		QAction *action = m_qualityActions.value(QLatin1String(name));
		quality->addItem(action->text(), QLatin1String(name));
		quality->setItemData(quality->count() - 1, action->toolTip(), Qt::ToolTipRole);
		if (action->isChecked())
			quality->setCurrentIndex(quality->count() - 1);
		// The menu and the pane show the same choice.
		connect(action, &QAction::toggled, quality, [quality, index = quality->count() - 1](bool on) {
			if (on && quality->currentIndex() != index)
				quality->setCurrentIndex(index);
		});
	}
	connect(quality, &QComboBox::currentIndexChanged, this, [this, quality] {
		if (QAction *action = m_qualityActions.value(quality->currentData().toString()); action && !action->isChecked())
			action->trigger();
	});
	layout->addWidget(quality);
	if (m_recordSound) {
		auto *sound = new QCheckBox(tr("Record the machine's sound"), recording);
		sound->setObjectName(QStringLiteral("paneRecordSound"));
		sound->setChecked(m_recordSound->isChecked());
		connect(sound, &QCheckBox::toggled, m_recordSound, &QAction::setChecked);
		connect(m_recordSound, &QAction::toggled, sound, &QCheckBox::setChecked);
		layout->addWidget(sound);
	}
	auto *note = new QLabel(tr("A KVM's own video is saved as it arrives; its quality is under Stream. While a recording runs, the remote screen keeps its size."), recording);
	note->setObjectName(QStringLiteral("hint"));
	note->setWordWrap(true);
	layout->addWidget(note);
	layout->addStretch(1);
	m_pane->addSection(QStringLiteral("recording"), tr("Recording"), recording);

	if (!m_device->config().actions.isEmpty()) {
		auto *actions = new QWidget;
		auto *column = new QVBoxLayout(actions);
		column->setContentsMargins(14, 12, 14, 12);
		column->setSpacing(8);
		auto *said = new QLabel(actions);
		said->setObjectName(QStringLiteral("paneActionStatus"));
		said->setWordWrap(true);
		for (const DeviceAction &action : m_device->config().actions) {
			auto *button = new QPushButton(action.name, actions);
			button->setAutoDefault(false);
			connect(button, &QPushButton::clicked, this, [this, action, said] {
				said->setText(tr("%1: running...").arg(action.name));
				runDeviceAction(this, m_device->config(), action, [said = QPointer<QLabel>(said)](const QString &message) {
					if (said)
						said->setText(message);
				});
			});
			column->addWidget(button, 0, Qt::AlignLeft);
		}
		column->addWidget(said);
		column->addStretch(1);
		m_pane->addSection(QStringLiteral("actions"), tr("Actions"), actions);
	}
	updateRecording();
}

void SessionWindow::toggleRecording()
{
	Recorder *recorder = m_session->recorder();
	if (recorder->isRecording()) {
		recorder->stop();
		return;
	}
	QSettings settings;
	Recorder::Quality quality = Recorder::Quality::Standard;
	Recorder::qualityFromName(settings.value(QStringLiteral("record/quality")).toString(), &quality);
	const QString folder = settings.value(QStringLiteral("record/folder"), QStandardPaths::writableLocation(QStandardPaths::MoviesLocation)).toString();
	const QString kind = settings.value(QStringLiteral("record/kind"), QStringLiteral("mkv")).toString();
	const QString mkv = tr("Matroska video (*.mkv)"), mp4 = tr("MP4 video (*.mp4)");
	// Lossless fits only in Matroska; otherwise the kind used last comes first.
	const bool mp4First = kind == QLatin1String("mp4") && quality != Recorder::Quality::Lossless;
	QString chosen = mp4First ? mp4 : mkv;
	const QString filters = quality == Recorder::Quality::Lossless ? mkv : mp4First ? mp4 + QStringLiteral(";;") + mkv : mkv + QStringLiteral(";;") + mp4;
	m_view->releaseAllKeys();
	QString path = QFileDialog::getSaveFileName(this, tr("Record %1").arg(m_device->config().name),
		QDir(folder).filePath(Recorder::suggestedFileName(m_device->config().name, mp4First ? QStringLiteral("mp4") : QStringLiteral("mkv"))), filters, &chosen);
	if (path.isEmpty())
		return;
	if (QFileInfo(path).suffix().isEmpty())
		path += chosen == mp4 ? QStringLiteral(".mp4") : QStringLiteral(".mkv");
	settings.setValue(QStringLiteral("record/folder"), QFileInfo(path).absolutePath());
	settings.setValue(QStringLiteral("record/kind"), QFileInfo(path).suffix().toLower());
	QString error;
	if (!recorder->start({path, quality, settings.value(QStringLiteral("record/sound"), true).toBool()}, &error)) {
		NoticeBar::warn(this, error);
		return;
	}
	updateRecording();
	m_view->setFocus();
}

// Gives the machine's screen the size of the picture's place in the window, in the display's
// own pixels and with the display's scale, or the device's own size again when that is switched
// off. Not while a recording runs: a video file holds pictures of one size.
void SessionWindow::applyScreenSize()
{
	if (!m_matchWindow || (m_session && m_session->recorder()->isRecording()))
		return;
	if (!m_matchWindow->isChecked()) {
		m_device->setScreenSize(QSize());
		return;
	}
	const qreal ratio = m_view->devicePixelRatioF();
	const QSize pixels = (QSizeF(m_view->size()) * ratio).toSize();
	if (pixels.width() < 200 || pixels.height() < 200)
		return; // a window on its way to the taskbar
	m_device->setScreenSize(pixels, qRound(ratio * 4) * 25);
}

// The marks of a running recording: the menu item, the badge over the picture, the status line.
void SessionWindow::updateRecording()
{
	Recorder *recorder = m_session->recorder();
	const bool on = recorder->isRecording();
	m_record->setText(on ? tr("Stop Recording") : tr("Start Recording..."));
	if (m_paneRecord) {
		m_paneRecord->setText(m_record->text());
		if (!on)
			m_paneRecordInfo->setText(tr("Nothing is being recorded."));
	}
	m_recordBadge->setVisible(on);
	m_recordBadge->move(m_view->width() - m_recordBadge->width() - 12, 12);
	m_recordBadge->raise();
	m_recordStatus->setVisible(on);
	if (!on)
		return;
	const qint64 seconds = recorder->elapsedMs() / 1000;
	QString text = tr("\u25cf REC %1:%2").arg(seconds / 60, 2, 10, QLatin1Char('0')).arg(seconds % 60, 2, 10, QLatin1Char('0'));
	if (recorder->bytesWritten() > 0)
		text += QStringLiteral("  ") + QLocale().formattedDataSize(recorder->bytesWritten(), 1, QLocale::DataSizeSIFormat);
	if (!recorder->description().isEmpty())
		text += QStringLiteral("  ") + recorder->description();
	else
		text += tr("  waiting for the first picture");
	m_recordStatus->setText(text);
	if (m_paneRecordInfo)
		m_paneRecordInfo->setText(text);
}

void SessionWindow::updateFailure()
{
	if (m_device->state() != Device::State::Failed) {
		const bool hadFocus = m_failure->isAncestorOf(focusWidget());
		m_failure->hide();
		if (hadFocus)
			m_view->setFocus();
		return;
	}
	m_view->releaseAllKeys();
	if (m_askingAboutCertificate)
		return; // the question is the next step; the panel comes if the answer is no
	m_failure->showFailure(m_device->stateMessage(), m_device->loginRefused(), m_device->config().user, m_device->config().password.isEmpty());
}

void SessionWindow::askAboutCertificate(const QByteArray &sha256, const QString &details)
{
	if (sha256.isEmpty())
		return; // nothing to trust; the status line says what failed
	const bool changed = !m_device->config().tlsFingerprint.isEmpty();
	m_askingAboutCertificate = true;
	m_failure->hide();
	m_notice->ask(certificateQuestion(m_device->config().name, changed, details), {
		{tr("Cancel"), {}, [this] {
			m_askingAboutCertificate = false;
			updateFailure();
		}, true},
		{tr("Trust This Certificate"), QStringLiteral("primary"), [this, sha256] {
			m_askingAboutCertificate = false;
			m_device->trustCertificate(sha256);
			emit configChanged(m_device->config());
			m_device->open();
		}},
	}, true);
}

void SessionWindow::reconnect()
{
	m_view->releaseAllKeys();
	m_device->close();
	m_device->open();
}

void SessionWindow::pasteClipboard()
{
	const QString text = QGuiApplication::clipboard()->text();
	if (text.isEmpty() || !m_view->inputEnabled())
		return;
	m_view->releaseAllKeys();
	m_device->pasteText(text);
	statusBar()->showMessage(tr("Typing %n character(s) on the device", nullptr, int(text.size())), 3000);
}

void SessionWindow::updateStatus()
{
	QString text;
	switch (m_device->state()) {
	case Device::State::Disconnected: text = tr("Disconnected"); break;
	case Device::State::Connecting: text = tr("Connecting"); break;
	case Device::State::Connected: text = tr("Connected"); break;
	case Device::State::Failed: text = tr("Failed"); break;
	}
	// Not a failure yet: the device was saved without a password, and the question is on screen.
	if (m_device->state() == Device::State::Failed && m_device->loginRefused() && m_device->config().password.isEmpty())
		text = m_device->stateMessage();
	else if (!m_device->stateMessage().isEmpty() && m_device->stateMessage() != text)
		text += QStringLiteral(": ") + m_device->stateMessage();

	if (m_session->agentAttached())
		text += m_session->control() == Session::Control::Agent ? tr("   an agent has control") : tr("   you have control, an agent waits");

	const VideoFeed::Stats stats = m_feed->stats();
	const qint64 elapsed = m_statusClock.restart();
	const QSize picture = m_view->pictureSize();
	if (m_device->state() == Device::State::Connected && picture.isValid() && elapsed > 0) {
		const double rate = (stats.frames - m_lastFrames) * 1000.0 / elapsed;
		text += QStringLiteral("   %1x%2   %3 fps   %4").arg(picture.width()).arg(picture.height())
					.arg(rate, 0, 'f', 0).arg(m_feed->description());
		if (m_view->surface()->drawsFromGpu())
			text += tr(", no copy");
		if (stats.dropped || stats.errors)
			text += tr("   dropped %1, errors %2").arg(stats.dropped).arg(stats.errors);
	}
	m_lastFrames = stats.frames;
	m_status->setText(text);
	if (m_session->recorder()->isRecording())
		updateRecording();
}

void SessionWindow::toggleFullScreen()
{
	const bool entering = !isFullScreen();
	menuBar()->setVisible(!entering);
	statusBar()->setVisible(!entering);
	m_bar->dismiss();
	if (entering)
		showFullScreen();
	else
		showNormal();
	m_view->setFocus();
}
