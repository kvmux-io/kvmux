// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/device.h"
#include "core/rfb/rfbclient.h"

class QSslSocket;

namespace kvmux {

// A VNC server, over TCP: a machine's own screen sharing, a virtual machine's console, a KVM
// that speaks VNC.
//
// The device's address is the server (vnc://host, port 5900 unless given; vnc://host:5901 is
// what many servers call display 1). The password is the VNC password; servers without one
// need none. A server that offers encryption with a certificate (VeNCrypt's X509 kinds) is
// used that way, and its certificate is checked like any device's; such a server can also ask
// for a user name. The protocol itself is RfbClient's.
class VncDevice : public Device {
	Q_OBJECT
public:
	explicit VncDevice(const DeviceConfig &config, QObject *parent = nullptr);
	~VncDevice() override;

	Capabilities capabilities() const override;

	void open() override;
	void close() override;
	void startVideo() override;
	void stopVideo() override;

	void sendKey(quint16 hidUsage, bool down) override;
	void sendMouseMoveAbsolute(double x, double y) override;
	void sendMouseButton(MouseButton button, bool down) override;
	void sendMouseWheel(int dx, int dy) override;
	void pasteText(const QString &text) override;

	QList<StreamSetting> streamSettings() const override;
	void setStreamSetting(const QString &id, int value) override;

private:
	void connectSocket();
	void dropSocket();
	void fail(const QString &message);

	QSslSocket *m_socket = nullptr;
	RfbClient m_rfb;
	bool m_videoWanted = false;
	bool m_tryTls = true;
	bool m_encrypted = false;
};

} // namespace kvmux
