// SPDX-License-Identifier: Apache-2.0
#include "videoview.h"

#include "keygrab.h"
#include "videosurface.h"

#include "core/keymap.h"

#include <QCursor>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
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

	m_surface = new VideoSurface(this);

	// Mouse moves arrive far more often than a device needs: send the newest every few ms.
	m_moveTimer.setSingleShot(true);
	m_moveTimer.setInterval(8);
	connect(&m_moveTimer, &QTimer::timeout, this, &VideoView::sendPendingMove);

	m_grab = new KeyGrab(this);
	connect(m_grab, &KeyGrab::key, this, &VideoView::sendKey);
	connect(m_device, &Device::pointerShapeChanged, this, &VideoView::setDevicePointer);
}

void VideoView::setInputEnabled(bool enabled)
{
	if (m_inputEnabled == enabled)
		return;
	if (!enabled)
		releaseAllKeys();
	m_inputEnabled = enabled;
	m_movePending = false;
	m_grab->setActive(enabled && m_grabWanted && hasFocus());
	updatePointer();
}

void VideoView::setSmallPointer(bool small)
{
	m_smallPointer = small;
	updatePointer();
}

void VideoView::setDevicePointer(const QImage &shape, const QPoint &hotSpot)
{
	m_hasDevicePointer = true;
	m_devicePointer = shape;
	m_devicePointerHotSpot = hotSpot;
	updatePointer();
}

void VideoView::updatePointer()
{
	// While only watching, the plain arrow: this pointer moves nothing on the device.
	if (!m_inputEnabled) {
		unsetCursor();
		return;
	}
	if (m_captured) {
		setCursor(Qt::BlankCursor); // the machine's own pointer is the one that moves
		return;
	}
	if (m_hasDevicePointer) {
		// The device's pointer, as large as the picture is drawn.
		m_pointerScale = m_pictureSize.isEmpty() ? 1 : pictureRect().width() / m_pictureSize.width();
		if (m_devicePointer.isNull()) {
			unsetCursor();
			return;
		}
		QPixmap shape = QPixmap::fromImage(m_devicePointer);
		QPointF hotSpot = m_devicePointerHotSpot;
		if (qAbs(m_pointerScale - 1) > 0.05) {
			const QSize scaled = (QSizeF(shape.size()) * m_pointerScale).toSize().expandedTo(QSize(1, 1));
			shape = shape.scaled(scaled, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
			hotSpot *= m_pointerScale;
		}
		setCursor(QCursor(shape, qRound(hotSpot.x()), qRound(hotSpot.y())));
		return;
	}
	if (!m_smallPointer) {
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

void VideoView::setRelativeMouse(bool relative)
{
	if (m_relative == relative)
		return;
	m_relative = relative;
	if (!relative)
		setCaptured(false);
}

void VideoView::setCaptured(bool captured)
{
	if (m_captured == captured)
		return;
	m_captured = captured;
	m_releaseArmed = false;
	m_relativePending = {};
	m_movePending = false;
	if (captured) {
		// Held in the middle of the picture: far from every edge, so a fast move stays inside.
		m_captureAnchor = mapToGlobal(rect().center());
		QCursor::setPos(m_captureAnchor);
		m_captureFrom = QCursor::pos();
		grabMouse();
	} else {
		releaseMouse();
	}
	updatePointer();
	emit pointerCaptureChanged(captured);
}

void VideoView::setGrabSystemKeys(bool grab)
{
	m_grabWanted = grab;
	m_grab->setActive(grab && m_inputEnabled && hasFocus());
}

void VideoView::focusInEvent(QFocusEvent *event)
{
	m_grab->setActive(m_grabWanted && m_inputEnabled);
	QWidget::focusInEvent(event);
}

void VideoView::resizeEvent(QResizeEvent *event)
{
	m_surface->setGeometry(rect());
	QWidget::resizeEvent(event);
	if (m_hasDevicePointer)
		updatePointer();
}

void VideoView::showFrame(const VideoFrame &frame)
{
	if (!frame.isValid() || frame.layout() == VideoFrame::Layout::Invalid)
		return;
	const bool resized = m_pictureSize != QSize(frame.width(), frame.height());
	m_pictureSize = QSize(frame.width(), frame.height());
	m_surface->setFrame(frame);
	if (resized && m_hasDevicePointer)
		updatePointer();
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

bool VideoView::handleKey(QKeyEvent *event, bool down)
{
	if (down && (event->modifiers() & Qt::ControlModifier) && (event->modifiers() & Qt::AltModifier)) {
		if (event->key() != Qt::Key_Control && event->key() != Qt::Key_Alt)
			m_releaseArmed = false; // a combination, not Ctrl+Alt alone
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
	// Without the grab, Alt+F4 closes this window. The machine must not get it as well, or
	// one key press closes a program there too. Keys > Alt+F4 sends it on purpose.
	if (down && event->key() == Qt::Key_F4 && (event->modifiers() & Qt::AltModifier) && !m_grab->isActive()) {
		releaseAllKeys();
		return false;
	}
	if (event->isAutoRepeat() || !m_inputEnabled)
		return true; // the machine behind the device repeats a held key itself

	sendKey(hidUsageFromNativeKey(event->nativeScanCode(), event->nativeVirtualKey()), down);
	return true;
}

void VideoView::sendKey(quint16 usage, bool down)
{
	if (!usage || !m_inputEnabled)
		return;
	if (m_captured) {
		// Ctrl+Alt, pressed and released with no other key between, frees the pointer. The
		// device gets these presses and releases like any others; alone they do nothing there.
		const bool ctrl = usage == Hid::LeftCtrl || usage == Hid::RightCtrl;
		const bool alt = usage == Hid::LeftAlt || usage == Hid::RightAlt;
		if (down) {
			const bool ctrlDown = ctrl || m_keysDown.contains(Hid::LeftCtrl) || m_keysDown.contains(Hid::RightCtrl);
			const bool altDown = alt || m_keysDown.contains(Hid::LeftAlt) || m_keysDown.contains(Hid::RightAlt);
			m_releaseArmed = (ctrl || alt) && ctrlDown && altDown;
		} else if ((ctrl || alt) && m_releaseArmed) {
			setCaptured(false);
		}
	}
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
	setCaptured(false);
	QWidget::focusOutEvent(event);
}

bool VideoView::handleMouse(QEvent *event, const QPointF &position)
{
	if (event->type() == QEvent::MouseMove)
		emit pointerMoved(position);
	const QRectF picture = pictureRect();
	if (picture.isEmpty() || !m_inputEnabled)
		return true;
	if (m_relative) {
		if (!m_captured) {
			// Nothing reaches the device before the pointer is captured: its pointer would not
			// be where this one is. The click that captures is not passed on either.
			if (event->type() == QEvent::MouseButtonPress && picture.contains(position)) {
				setFocus(Qt::MouseFocusReason);
				setCaptured(true);
			}
			event->accept();
			return true;
		}
		switch (event->type()) {
		case QEvent::MouseMove: {
			const QPoint now = QCursor::pos();
			if (now == m_captureFrom)
				break; // the move that put the pointer back
			m_relativePending += now - m_captureFrom;
			QCursor::setPos(m_captureAnchor);
			// Where the next movement is measured from: the anchor, or, on a system that
			// does not let a program place the pointer (Wayland), wherever it still is.
			m_captureFrom = QCursor::pos();
			if (!m_moveTimer.isActive()) {
				sendPendingRelative();
				m_moveTimer.start();
			}
			break;
		}
		case QEvent::MouseButtonPress:
		case QEvent::MouseButtonDblClick:
		case QEvent::MouseButtonRelease: {
			MouseButton button;
			if (!mouseButton(static_cast<QMouseEvent *>(event)->button(), &button))
				break;
			sendPendingRelative(); // the button lands where the movement ended
			m_device->sendMouseButton(button, event->type() != QEvent::MouseButtonRelease);
			break;
		}
		case QEvent::Wheel: {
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

// A device takes a small step at a time: a long movement goes out as several.
void VideoView::sendPendingRelative()
{
	for (int sent = 0; !m_relativePending.isNull() && sent < 16; ++sent) {
		const QPoint step(qBound(-127, m_relativePending.x(), 127), qBound(-127, m_relativePending.y(), 127));
		m_relativePending -= step;
		m_device->sendMouseMoveRelative(step.x(), step.y());
	}
	m_relativePending = {};
}

void VideoView::sendPendingMove()
{
	if (m_captured) {
		if (!m_relativePending.isNull()) {
			sendPendingRelative();
			m_moveTimer.start();
		}
		return;
	}
	if (!m_movePending)
		return;
	m_movePending = false;
	if (sender() == &m_moveTimer)
		m_moveTimer.start(); // more may follow: keep thinning
	m_device->sendMouseMoveAbsolute(m_pendingMove.x(), m_pendingMove.y());
	emit devicePointerMoved(m_pendingMove.x(), m_pendingMove.y());
}
