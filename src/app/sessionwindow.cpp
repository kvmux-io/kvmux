// SPDX-License-Identifier: Apache-2.0
#include "sessionwindow.h"

#include "actionsdialog.h"
#include "certificateprompt.h"
#include "mediadialog.h"

#include "controlbanner.h"
#include "fullscreenbar.h"
#include "keygrab.h"
#include "videosurface.h"
#include "videoview.h"

#include "core/keymap.h"

#include <QClipboard>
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

using namespace kvmux;

SessionWindow::SessionWindow(Session *session, QWidget *parent)
	: QMainWindow(parent), m_session(session), m_device(session->device()), m_feed(session->feed())
{
	Device *device = m_device;
	setAttribute(Qt::WA_DeleteOnClose);
	setWindowTitle(QStringLiteral("%1 - kvmux").arg(device->config().name));
	resize(1280, 780);

	m_view = new VideoView(device, this);
	setCentralWidget(m_view);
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
	buildMenus();

	m_bar = new FullScreenBar(device->config().name, m_keysMenu, this);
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
	connect(device, &Device::stateChanged, this, &SessionWindow::stateChanged);
	// The kind of mouse is a setting of the device, and a new connection starts with the usual.
	connect(device, &Device::stateChanged, this, [this](Device::State state) {
		if (state == Device::State::Connected && m_relativeMouse && m_relativeMouse->isChecked())
			m_device->setMouseRelative(true);
	});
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
	if (m_feed->latestFrame().isValid())
		m_view->showFrame(m_feed->latestFrame());
}

SessionWindow::~SessionWindow()
{
	if (!m_session)
		return;
	// The session can live on, for an agent: it must not call into a window that is going, and
	// its pictures go back to system memory, where the agent reads them.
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
	if (watched == m_view && event->type() == QEvent::Resize)
		m_banner->place();
	return QMainWindow::eventFilter(watched, event);
}

void SessionWindow::buildMenus()
{
	// No "&" accelerators: Alt belongs to the device.
	QMenu *session = menuBar()->addMenu(tr("Session"));
	QAction *again = session->addAction(tr("Reconnect"), this, &SessionWindow::reconnect);
	again->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_R));
	m_giveControl = session->addAction(tr("Give Control Back to the Agent"), this, [this] { m_session->setControl(Session::Control::Agent); });
	m_giveControl->setEnabled(false);
	if (m_device->capabilities().testFlag(Capability::VirtualMedia)) {
		QAction *media = session->addAction(tr("Virtual Media..."), this, [this] {
			auto *dialog = new MediaDialog(m_device, this);
			dialog->setAttribute(Qt::WA_DeleteOnClose);
			dialog->show(); // beside the picture: the machine's reaction is the point
		});
		media->setObjectName(QStringLiteral("virtualMedia"));
	}
	session->addSeparator();
	QAction *closeWindow = session->addAction(tr("Close"), this, &SessionWindow::close);
	closeWindow->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_W));

	// The device's own actions, as saved when the session opened.
	if (!m_device->config().actions.isEmpty()) {
		QMenu *actions = menuBar()->addMenu(tr("Actions"));
		for (const DeviceAction &action : m_device->config().actions) {
			actions->addAction(action.name, this, [this, action] {
				statusBar()->showMessage(tr("%1: running...").arg(action.name));
				runDeviceAction(this, m_device->config(), action, [this](const QString &message) { statusBar()->showMessage(message, 8000); });
			});
		}
	}

	QMenu *view = menuBar()->addMenu(tr("View"));
	QAction *fullScreen = view->addAction(tr("Full Screen"), this, &SessionWindow::toggleFullScreen);
	fullScreen->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Return));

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
	m_keysMenu = keys;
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

void SessionWindow::askAboutCertificate(const QByteArray &sha256, const QString &details)
{
	if (sha256.isEmpty())
		return; // nothing to trust; the status line says what failed
	const bool changed = !m_device->config().tlsFingerprint.isEmpty();
	if (!askToTrustCertificate(this, m_device->config().name, changed, details))
		return;
	m_device->trustCertificate(sha256);
	emit configChanged(m_device->config());
	m_device->open();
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
	if (!m_device->stateMessage().isEmpty())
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
