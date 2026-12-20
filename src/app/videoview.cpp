#include "videoview.h"

#include "keygrab.h"

#include "core/keymap.h"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QVideoFrame>
#include <QVideoFrameFormat>
#include <QVideoSink>
#include <QVideoWidget>
#include <QWheelEvent>

using namespace kvmux;

namespace {

bool mouseButton(Qt::MouseButton button, MouseButton *out)
{
	switch (button) {
	case Qt::LeftButton: *out = MouseButton::Left; return true;
	case Qt::RightButton: *out = MouseButton::Right; return true;
	case Qt::MiddleButton: *out = MouseButton::Middle; return true;
	case Qt::BackButton: *out = MouseButton::Back; return true;
	case Qt::ForwardButton: *out = MouseButton::Forward; return true;
	default: return false;
	}
}

} // namespace

VideoView::VideoView(Device *device, QWidget *parent) : QWidget(parent), m_device(device)
{
	setFocusPolicy(Qt::StrongFocus);
	setMouseTracking(true);
	setAttribute(Qt::WA_InputMethodEnabled, false);

	m_video = new QVideoWidget(this);
	m_video->setAspectRatioMode(Qt::KeepAspectRatio);
	adopt(m_video);

	// Mouse moves arrive far more often than a device needs: send the newest every few ms.
	m_moveTimer.setSingleShot(true);
	m_moveTimer.setInterval(8);
	connect(&m_moveTimer, &QTimer::timeout, this, &VideoView::sendPendingMove);

	m_grab = new KeyGrab(this);
	connect(m_grab, &KeyGrab::key, this, &VideoView::sendKey);
}

void VideoView::setSmallPointer(bool small)
{
	if (!small) {
		unsetCursor();
		return;
	}
	// A white dot with a dark rim, visible on any picture.
	const int size = 9;
	QPixmap dot(size, size);
	dot.fill(Qt::transparent);
	QPainter painter(&dot);
	painter.setRenderHint(QPainter::Antialiasing);
	painter.setPen(QPen(QColor(0, 0, 0, 200), 1.5));
	painter.setBrush(Qt::white);
	painter.drawEllipse(QRectF(1.5, 1.5, size - 3, size - 3));
	painter.end();
	setCursor(QCursor(dot, size / 2, size / 2));
}

void VideoView::setGrabSystemKeys(bool grab)
{
	m_grabWanted = grab;
	m_grab->setActive(grab && hasFocus());
}

void VideoView::focusInEvent(QFocusEvent *event)
{
	m_grab->setActive(m_grabWanted);
	QWidget::focusInEvent(event);
}

// The video widget draws through child widgets and a window of its own, which would swallow the
// mouse. Watch them all, so that every mouse event comes to this widget.
void VideoView::adopt(QWidget *widget)
{
	widget->setFocusPolicy(Qt::NoFocus);
	widget->setMouseTracking(true);
	widget->removeEventFilter(this);
	widget->installEventFilter(this);
	for (QWidget *child : widget->findChildren<QWidget *>(Qt::FindDirectChildrenOnly))
		adopt(child);
}

void VideoView::showEvent(QShowEvent *event)
{
	adopt(m_video); // it creates its children late
	QWidget::showEvent(event);
}

void VideoView::resizeEvent(QResizeEvent *event)
{
	m_video->setGeometry(rect());
	QWidget::resizeEvent(event);
}

// Hands the picture to Qt's video sink, which converts and scales it on the GPU.
void VideoView::showFrame(const VideoFrame &frame)
{
	if (!frame.isValid() || frame.layout() == VideoFrame::Layout::Invalid)
		return;
	m_pictureSize = QSize(frame.width(), frame.height());

	QVideoFrameFormat::PixelFormat pixels = QVideoFrameFormat::Format_YUV420P;
	if (frame.layout() == VideoFrame::Layout::NV12)
		pixels = QVideoFrameFormat::Format_NV12;
	else if (frame.layout() == VideoFrame::Layout::BGRX)
		pixels = QVideoFrameFormat::Format_BGRX8888;
	QVideoFrameFormat format(m_pictureSize, pixels);
	if (frame.layout() != VideoFrame::Layout::BGRX) {
		format.setColorSpace(QVideoFrameFormat::ColorSpace_BT709);
		format.setColorRange(frame.fullRange() ? QVideoFrameFormat::ColorRange_Full : QVideoFrameFormat::ColorRange_Video);
	}
	QVideoFrame target(format);
	if (!target.map(QVideoFrame::WriteOnly))
		return;
	for (int plane = 0; plane < frame.planeCount() && plane < target.planeCount(); ++plane) {
		const uchar *from = frame.plane(plane);
		uchar *to = target.bits(plane);
		const int fromStride = frame.stride(plane), toStride = target.bytesPerLine(plane);
		const int bytes = qMin(fromStride, toStride);
		for (int row = 0; row < frame.planeHeight(plane); ++row)
			memcpy(to + qsizetype(row) * toStride, from + qsizetype(row) * fromStride, size_t(bytes));
	}
	target.unmap();
	m_video->videoSink()->setVideoFrame(target);
}

// Where the picture is inside the widget: fitted, centred, bars on two sides.
QRectF VideoView::pictureRect() const
{
	if (!m_pictureSize.isValid())
		return rect();
	const QSizeF fitted = QSizeF(m_pictureSize).scaled(size(), Qt::KeepAspectRatio);
	return QRectF(QPointF((width() - fitted.width()) / 2, (height() - fitted.height()) / 2), fitted);
}

bool VideoView::event(QEvent *event)
{
	switch (event->type()) {
	case QEvent::ShortcutOverride:
		// Every key is the device's: no menu shortcuts, no Alt to the menu bar.
		event->accept();
		return true;
	case QEvent::KeyPress:
		if (handleKey(static_cast<QKeyEvent *>(event), true))
			return true;
		break;
	case QEvent::KeyRelease:
		if (handleKey(static_cast<QKeyEvent *>(event), false))
			return true;
		break;
	case QEvent::MouseMove:
	case QEvent::MouseButtonPress:
	case QEvent::MouseButtonRelease:
	case QEvent::MouseButtonDblClick:
		if (handleMouse(event, static_cast<QMouseEvent *>(event)->position()))
			return true;
		break;
	case QEvent::Wheel:
		if (handleMouse(event, static_cast<QWheelEvent *>(event)->position()))
			return true;
		break;
	default:
		break;
	}
	return QWidget::event(event);
}

bool VideoView::eventFilter(QObject *watched, QEvent *event)
{
	auto *widget = qobject_cast<QWidget *>(watched);
	if (!widget)
		return false;
	switch (event->type()) {
	case QEvent::MouseMove:
	case QEvent::MouseButtonPress:
	case QEvent::MouseButtonRelease:
	case QEvent::MouseButtonDblClick:
		return handleMouse(event, widget->mapTo(this, static_cast<QMouseEvent *>(event)->position()));
	case QEvent::Wheel:
		return handleMouse(event, widget->mapTo(this, static_cast<QWheelEvent *>(event)->position()));
	case QEvent::ChildAdded:
		adopt(m_video);
		return false;
	default:
		return false;
	}
}

bool VideoView::handleKey(QKeyEvent *event, bool down)
{
	if (down && (event->modifiers() & Qt::ControlModifier) && (event->modifiers() & Qt::AltModifier)) {
		if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
			if (!event->isAutoRepeat())
				emit fullScreenToggleRequested();
			return true;
		}
		if (event->key() == Qt::Key_V) {
			if (!event->isAutoRepeat()) {
				// The device would see Ctrl+Alt held while it types: let go of them first.
				releaseAllKeys();
				emit pasteRequested();
			}
			return true;
		}
		if (event->key() == Qt::Key_R || event->key() == Qt::Key_W) {
			if (!event->isAutoRepeat()) {
				releaseAllKeys();
				if (event->key() == Qt::Key_R)
					emit reconnectRequested();
				else
					emit closeRequested();
			}
			return true;
		}
	}
	if (event->isAutoRepeat())
		return true; // the machine behind the device repeats a held key itself

	sendKey(hidUsageFromNativeKey(event->nativeScanCode(), event->nativeVirtualKey()), down);
	return true;
}

void VideoView::sendKey(quint16 usage, bool down)
{
	if (!usage)
		return;
	if (down) {
		if (m_keysDown.contains(usage))
			return; // a repeat of a held key
		m_keysDown.insert(usage);
	} else if (!m_keysDown.remove(usage)) {
		return; // its press went elsewhere (a local shortcut, another window)
	}
	m_device->sendKey(usage, down);
}

void VideoView::releaseAllKeys()
{
	for (quint16 usage : std::as_const(m_keysDown))
		m_device->sendKey(usage, false);
	m_keysDown.clear();
}

void VideoView::focusOutEvent(QFocusEvent *event)
{
	// The releases would go to another window: no key may stay down on the device.
	releaseAllKeys();
	m_grab->setActive(false);
	QWidget::focusOutEvent(event);
}

bool VideoView::handleMouse(QEvent *event, const QPointF &position)
{
	if (event->type() == QEvent::MouseMove)
		emit pointerMoved(position);
	const QRectF picture = pictureRect();
	if (picture.isEmpty())
		return true;
	const QPointF at(qBound(0.0, (position.x() - picture.left()) / picture.width(), 1.0),
		qBound(0.0, (position.y() - picture.top()) / picture.height(), 1.0));

	switch (event->type()) {
	case QEvent::MouseMove:
		// The first move goes out at once; the timer only thins out the ones that follow.
		m_pendingMove = at;
		m_movePending = true;
		if (!m_moveTimer.isActive()) {
			sendPendingMove();
			m_moveTimer.start();
		}
		break;
	case QEvent::MouseButtonPress:
	case QEvent::MouseButtonDblClick:
	case QEvent::MouseButtonRelease: {
		setFocus(Qt::MouseFocusReason);
		MouseButton button;
		if (!mouseButton(static_cast<QMouseEvent *>(event)->button(), &button))
			break;
		// The button must land where the pointer is now, not where the last sent move left it.
		m_pendingMove = at;
		m_movePending = true;
		sendPendingMove();
		m_device->sendMouseButton(button, event->type() != QEvent::MouseButtonRelease);
		break;
	}
	case QEvent::Wheel: {
		// One wheel notch is 120; touchpads send fractions, which add up here.
		const QPoint delta = static_cast<QWheelEvent *>(event)->angleDelta();
		m_wheelRemainderX += delta.x();
		m_wheelRemainderY += delta.y();
		const int stepsX = m_wheelRemainderX / 120, stepsY = m_wheelRemainderY / 120;
		m_wheelRemainderX -= stepsX * 120;
		m_wheelRemainderY -= stepsY * 120;
		if (stepsX || stepsY)
			m_device->sendMouseWheel(stepsX, stepsY);
		break;
	}
	default:
		break;
	}
	event->accept();
	return true;
}

void VideoView::sendPendingMove()
{
	if (!m_movePending)
		return;
	m_movePending = false;
	if (sender() == &m_moveTimer)
		m_moveTimer.start(); // more may follow: keep thinning
	m_device->sendMouseMoveAbsolute(m_pendingMove.x(), m_pendingMove.y());
}
