// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "sessionwindowbase.h"

#include <QElapsedTimer>
#include <QHash>
#include <QPointer>
#include <QTimer>

class AudioPlayer;
class ControlBanner;
class FailurePanel;
class FullScreenBar;
class QLabel;
class QCheckBox;
class QComboBox;
class QMenu;
class QPushButton;
class SidePane;
class NoticeBar;
class VideoView;

// One window on one session: the device's picture, the person's keyboard and mouse, and the menu
// around them. When an agent uses the session too, the window shows who has control: while it
// is the agent, the person only watches, and a banner offers to take control.
class SessionWindow : public SessionWindowBase {
	Q_OBJECT
public:
	explicit SessionWindow(kvmux::Session *session, QWidget *parent = nullptr);
	~SessionWindow() override;

	kvmux::Device *device() const override { return m_device; }

private:
	void buildMenus();
	void buildPane();
	void askAboutCertificate(const QByteArray &sha256, const QString &details);
	void updateStatus();
	void updateFailure();
	void toggleFullScreen();
	void pasteClipboard();
	void reconnect();
	void updateControl();
	void toggleRecording();
	void updateRecording();
	void applyScreenSize();
	bool eventFilter(QObject *watched, QEvent *event) override;

	QPointer<kvmux::Session> m_session;
	kvmux::Device *m_device = nullptr;
	QString m_clipboardFromDevice; // the text the device's machine copied last
	QImage m_imageFromDevice;      // or the picture
	QStringList m_filesFromDevice; // or the files, where they were fetched to
	kvmux::VideoFeed *m_feed = nullptr;
	ControlBanner *m_banner = nullptr;
	FailurePanel *m_failure = nullptr; // over the picture while the device has failed
	bool m_askingAboutCertificate = false; // the certificate question is open: no panel behind it
	QAction *m_giveControl = nullptr;
	QAction *m_relativeMouse = nullptr;
	AudioPlayer *m_audio = nullptr; // only for a device with sound
	QAction *m_matchWindow = nullptr; // only for a device whose screen can change its size
	QTimer m_screenSizeTimer;         // waits until the window's size has settled
	QLabel *m_captureHint = nullptr;
	QAction *m_record = nullptr;
	QLabel *m_recordBadge = nullptr;  // over the picture, so that full screen shows it too
	QLabel *m_recordStatus = nullptr; // in the status line: how long, how large
	NoticeBar *m_notice = nullptr;
	VideoView *m_view = nullptr;
	QLabel *m_status = nullptr;
	SidePane *m_pane = nullptr; // over the right of the picture: media, stream settings, recording, actions
	QPushButton *m_paneRecord = nullptr;
	QLabel *m_paneRecordInfo = nullptr;
	QHash<QString, QAction *> m_qualityActions; // by the quality's name
	QAction *m_recordSound = nullptr;
	FullScreenBar *m_bar = nullptr;
	quint64 m_lastFrames = 0;
	QElapsedTimer m_statusClock;
};
