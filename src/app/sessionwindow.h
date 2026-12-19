#pragma once

#include "core/device.h"
#include "core/videodecoder.h"

#include <QElapsedTimer>
#include <QMainWindow>

class QLabel;
class QVideoWidget;

// One window on one device: its picture, and (later) its keyboard and mouse.
class SessionWindow : public QMainWindow {
	Q_OBJECT
public:
	explicit SessionWindow(kvmux::Device *device, QWidget *parent = nullptr);

protected:
	void keyPressEvent(QKeyEvent *event) override;

private:
	void showFrame();
	void updateStatus();
	void toggleFullScreen();

	kvmux::Device *m_device = nullptr;
	kvmux::VideoDecoder m_decoder;
	QVideoWidget *m_video = nullptr;
	QLabel *m_status = nullptr;
	QSize m_pictureSize;
	quint64 m_lastFrames = 0;
	QElapsedTimer m_statusClock;
};
