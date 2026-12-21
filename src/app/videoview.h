// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/device.h"
#include "core/videoframe.h"

#include <QPointF>
#include <QSet>
#include <QTimer>
#include <QWidget>

class KeyGrab;
class VideoSurface;

// The picture of one device, and the keyboard and mouse that go to it.
//
// While it has the focus, every key goes to the device, shortcuts and Tab included. A few
// combinations with Ctrl+Alt stay local, because full screen has no menu to reach them otherwise:
// Enter (full screen), V (paste the clipboard's text), R (connect again) and W (close).
class VideoView : public QWidget {
	Q_OBJECT
public:
	explicit VideoView(kvmux::Device *device, QWidget *parent = nullptr);

	void showFrame(const kvmux::VideoFrame &frame);
	QSize pictureSize() const { return m_pictureSize; }
	VideoSurface *surface() const { return m_surface; }
	void releaseAllKeys();

	// A small dot instead of the arrow over the picture: the device's own pointer follows a
	// moment behind, and two arrows are harder to read than a dot and an arrow.
	void setSmallPointer(bool small);
	// Send the keys the system keeps for itself (Windows key, Alt+Tab...) to the device too.
	void setGrabSystemKeys(bool grab);
	// Off: the person only watches. No key and no mouse event goes to the device; the local
	// combinations still work.
	void setInputEnabled(bool enabled);
	bool inputEnabled() const { return m_inputEnabled; }
	// The device's own pointer shape (Device::pointerShapeChanged): from the first one on, it
	// is the pointer over the picture, instead of the dot or the arrow.
	void setDevicePointer(const QImage &shape, const QPoint &hotSpot);
	// Relative mouse: the device gets how far the mouse moved, not where the pointer is, for
	// machines that take no other kind (some firmware screens, games). That needs this
	// computer's pointer held in place, so it is captured: by a click in the picture, never by
	// itself, and until Ctrl+Alt is pressed and released alone or the window loses the focus.
	// Without relative mouse nothing is ever captured.
	void setRelativeMouse(bool relative);
	bool pointerCaptured() const { return m_captured; }

signals:
	void fullScreenToggleRequested();
	void pasteRequested();
	void reconnectRequested();
	void closeRequested();
	void pointerMoved(const QPointF &position); // in this widget's coordinates
	void pointerCaptureChanged(bool captured);
	// Where the device's pointer was just sent, in 0..1 of the picture.
	void devicePointerMoved(double x, double y);

protected:
	bool event(QEvent *event) override;
	bool focusNextPrevChild(bool) override { return false; } // Tab goes to the device
	void focusInEvent(QFocusEvent *event) override;
	void focusOutEvent(QFocusEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;

private:
	bool handleKey(QKeyEvent *event, bool down);
	void sendKey(quint16 usage, bool down);
	bool handleMouse(QEvent *event, const QPointF &position);
	QRectF pictureRect() const;
	void sendPendingMove();
	void updatePointer();
	void setCaptured(bool captured);
	void sendPendingRelative();

	kvmux::Device *m_device = nullptr;
	VideoSurface *m_surface = nullptr;
	QSize m_pictureSize;
	QSet<quint16> m_keysDown;
	QTimer m_moveTimer;
	QPointF m_pendingMove;
	bool m_movePending = false;
	int m_wheelRemainderX = 0, m_wheelRemainderY = 0;
	KeyGrab *m_grab = nullptr;
	bool m_grabWanted = true;
	bool m_inputEnabled = true;
	bool m_smallPointer = false;
	bool m_hasDevicePointer = false;
	QImage m_devicePointer;
	QPoint m_devicePointerHotSpot;
	qreal m_pointerScale = 1;
	bool m_relative = false;
	bool m_captured = false;
	QPoint m_captureAnchor;       // where the pointer is held, on the screen
	QPoint m_captureFrom;         // where it was after the last move was taken
	QPoint m_relativePending;     // movement not yet sent
	bool m_releaseArmed = false;  // Ctrl and Alt are down, and nothing else was pressed since
};
