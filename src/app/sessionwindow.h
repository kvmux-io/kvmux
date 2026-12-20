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
	~SessionWindow() override;

signals:
	// The person changed something worth keeping (so far: trusted a certificate).
	void configChanged(const kvmux::DeviceConfig &config);
	void stateChanged();

public:
	kvmux::Device *device() const { return m_device; }

private:
	void buildMenus();
	void askAboutCertificate(const QByteArray &sha256, const QString &details);
	void updateStatus();
	void toggleFullScreen();
	void pasteClipboard();
	void reconnect();

	kvmux::Device *m_device = nullptr;
	kvmux::VideoDecoder m_decoder;
	VideoView *m_view = nullptr;
	QLabel *m_status = nullptr;
	QMenu *m_keysMenu = nullptr;
	FullScreenBar *m_bar = nullptr;
	quint64 m_lastFrames = 0;
	QElapsedTimer m_statusClock;
};
