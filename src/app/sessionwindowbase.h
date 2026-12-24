// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/device.h"
#include "core/session.h"

#include <QMainWindow>

// What every window on a session has, whatever it shows: a device with pictures gets a
// SessionWindow, a text console a TerminalWindow. openSessionWindow() makes the right one.
class SessionWindowBase : public QMainWindow {
	Q_OBJECT
public:
	using QMainWindow::QMainWindow;
	virtual kvmux::Device *device() const = 0;

signals:
	// The person changed something worth keeping (so far: trusted a certificate).
	void configChanged(const kvmux::DeviceConfig &config);
	void stateChanged();
	// The person typed a password after a refused login and wants it kept.
	void passwordToRemember(const QString &sessionId, const QString &password);
	// A setting of the device itself (DeviceConfig::extra) was changed in this window.
	void deviceSettingChanged(const QString &sessionId, const QString &key, const QString &value);
};

// A new window on the session, which deletes itself when it is closed.
SessionWindowBase *openSessionWindow(kvmux::Session *session);
