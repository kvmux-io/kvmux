#include "sessionwindow.h"

#include "videoview.h"

#include "core/keymap.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QLabel>
#include <QMenuBar>
#include <QStatusBar>
#include <QTimer>

using namespace kvmux;

SessionWindow::SessionWindow(Device *device, QWidget *parent) : QMainWindow(parent), m_device(device)
{
	device->setParent(this);
	setWindowTitle(QStringLiteral("%1 - kvmux").arg(device->config().name));
	resize(1280, 780);

	m_view = new VideoView(device, this);
	setCentralWidget(m_view);
	m_view->setFocus();
	connect(m_view, &VideoView::fullScreenToggleRequested, this, &SessionWindow::toggleFullScreen);
	connect(m_view, &VideoView::pasteRequested, this, &SessionWindow::pasteClipboard);

	m_status = new QLabel(this);
	statusBar()->addWidget(m_status, 1);
	buildMenus();

	// Packets go straight to the decoder's queue; pictures come back coalesced.
	connect(device, &Device::videoPacket, &m_decoder, &VideoDecoder::push, Qt::DirectConnection);
	connect(device, &Device::videoReset, &m_decoder, &VideoDecoder::reset, Qt::DirectConnection);
	connect(&m_decoder, &VideoDecoder::frameReady, this, [this] { m_view->showFrame(m_decoder.latestFrame()); });
	connect(device, &Device::stateChanged, this, &SessionWindow::updateStatus);

	auto *timer = new QTimer(this);
	timer->setInterval(1000);
	connect(timer, &QTimer::timeout, this, &SessionWindow::updateStatus);
	timer->start();
	m_statusClock.start();

	device->startVideo();
	device->open();
}

void SessionWindow::buildMenus()
{
	// No "&" accelerators: Alt belongs to the device.
	QMenu *view = menuBar()->addMenu(tr("View"));
	QAction *fullScreen = view->addAction(tr("Full Screen"), this, &SessionWindow::toggleFullScreen);
	fullScreen->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Return));

	QMenu *keys = menuBar()->addMenu(tr("Keys"));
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
		keys->addAction(tr(combination.title), this, [this, usages] { m_device->tapKeys(usages); });
	}
}

void SessionWindow::pasteClipboard()
{
	const QString text = QGuiApplication::clipboard()->text();
	if (text.isEmpty())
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

	const VideoDecoder::Stats stats = m_decoder.stats();
	const qint64 elapsed = m_statusClock.restart();
	const QSize picture = m_view->pictureSize();
	if (m_device->state() == Device::State::Connected && picture.isValid() && elapsed > 0) {
		const double rate = (stats.frames - m_lastFrames) * 1000.0 / elapsed;
		text += QStringLiteral("   %1x%2   %3 fps   %4").arg(picture.width()).arg(picture.height())
					.arg(rate, 0, 'f', 0).arg(m_decoder.decoderName());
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
	if (entering)
		showFullScreen();
	else
		showNormal();
	m_view->setFocus();
}
