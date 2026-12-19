#pragma once

#include "core/device.h"
#include "core/videodecoder.h"

#include <QElapsedTimer>
#include <QMainWindow>

class FullScreenBar;
class QLabel;
class QMenu;
class VideoView;

// One window on one device: its picture, its keyboard and mouse, and the menu around them.
class SessionWindow : public QMainWindow {
	Q_OBJECT
public:
	explicit SessionWindow(kvmux::Device *device, QWidget *parent = nullptr);

private:
	void buildMenus();
	void updateStatus();
	void toggleFullScreen();
	void pasteClipboard();

	kvmux::Device *m_device = nullptr;
	kvmux::VideoDecoder m_decoder;
	VideoView *m_view = nullptr;
	QLabel *m_status = nullptr;
	QMenu *m_keysMenu = nullptr;
	FullScreenBar *m_bar = nullptr;
	quint64 m_lastFrames = 0;
	QElapsedTimer m_statusClock;
};
