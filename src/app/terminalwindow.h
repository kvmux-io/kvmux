// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "sessionwindowbase.h"

#include <QPointer>

class ControlBanner;
class FailurePanel;
class FullScreenBar;
class NoticeBar;
class QLabel;
class TerminalView;

// One window on the session of a text console: its screen, the person's keys, and a small menu.
// The same rules as a window with pictures: when an agent uses the session too, one of the two
// has control, and a banner says who.
class TerminalWindow : public SessionWindowBase {
	Q_OBJECT
public:
	explicit TerminalWindow(kvmux::Session *session, QWidget *parent = nullptr);
	~TerminalWindow() override;

	kvmux::Device *device() const override { return m_device; }

private:
	void buildMenus();
	void askAboutCertificate(const QByteArray &sha256, const QString &details);
	void updateStatus();
	void updateFailure();
	void updateControl();
	void toggleFullScreen();
	void reconnect();
	bool eventFilter(QObject *watched, QEvent *event) override;

	QPointer<kvmux::Session> m_session;
	kvmux::Device *m_device = nullptr;
	kvmux::Terminal *m_terminal = nullptr;
	TerminalView *m_view = nullptr;
	NoticeBar *m_notice = nullptr;
	ControlBanner *m_banner = nullptr;
	FailurePanel *m_failure = nullptr;
	FullScreenBar *m_bar = nullptr;
	QLabel *m_status = nullptr;
	QAction *m_giveControl = nullptr;
	QAction *m_copy = nullptr;
	bool m_askingAboutCertificate = false;
};
