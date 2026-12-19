#pragma once

#include "core/device.h"
#include "core/videoframe.h"

#include <QPointF>
#include <QSet>
#include <QTimer>
#include <QWidget>

class QVideoWidget;

// The picture of one device, and the keyboard and mouse that go to it.
//
// While it has the focus, every key goes to the device, shortcuts and Tab included. Two
// combinations stay local, because full screen has no menu to reach them otherwise:
// Ctrl+Alt+Enter (full screen) and Ctrl+Alt+V (paste the clipboard's text).
class VideoView : public QWidget {
	Q_OBJECT
public:
	explicit VideoView(kvmux::Device *device, QWidget *parent = nullptr);

	void showFrame(const kvmux::VideoFrame &frame);
	QSize pictureSize() const { return m_pictureSize; }
	void releaseAllKeys();

signals:
	void fullScreenToggleRequested();
	void pasteRequested();

protected:
	bool event(QEvent *event) override;
	bool eventFilter(QObject *watched, QEvent *event) override;
	bool focusNextPrevChild(bool) override { return false; } // Tab goes to the device
	void focusOutEvent(QFocusEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	void showEvent(QShowEvent *event) override;

private:
	void adopt(QWidget *widget);
	bool handleKey(QKeyEvent *event, bool down);
	bool handleMouse(QEvent *event, const QPointF &position);
	QRectF pictureRect() const;
	void sendPendingMove();

	kvmux::Device *m_device = nullptr;
	QVideoWidget *m_video = nullptr;
	QSize m_pictureSize;
	QSet<quint16> m_keysDown;
	QTimer m_moveTimer;
	QPointF m_pendingMove;
	bool m_movePending = false;
	int m_wheelRemainderX = 0, m_wheelRemainderY = 0;
};
