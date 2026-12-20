// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/device.h"
#include "core/rfb/rfbclient.h"


class QNetworkAccessManager;
class QNetworkReply;
class QNetworkRequest;
class QWebSocket;

namespace kvmux {

// The console of one virtual machine or container on a Proxmox VE server: what its web
// interface shows under "Console", which is VNC through the server's API. Seen on Proxmox VE 9.
//
// The device's address is the server (https://pve.example:8006). Its settings ("extra"):
//   vmid  the guest's number. Empty: the device logs in, lists the guests this user sees in
//         ports() and shows none; a front end opens one as a device of its own with vmid set
//   node  the node it runs on; found by itself when empty
// User and password are either a login (root@pam and its password), or an API token: the token's
// id (user@realm!name) as the user, its secret as the password. The token or user needs the
// privilege VM.Console on the guest.
//
// The protocol, as far as this driver uses it:
//   POST /api2/json/access/ticket (username, password)   a login only: a ticket, sent back as
//                                                        cookie PVEAuthCookie, and a CSRF token
//   GET  /api2/json/cluster/resources?type=vm            where the guest is, and of which kind
//   POST /api2/json/nodes/<node>/<qemu|lxc>/<vmid>/vncproxy (websocket=1)   -> port, ticket
//   WS   .../vncwebsocket?port=..&vncticket=..            RFB in binary messages; the ticket is
//                                                        the VNC password
class ProxmoxDevice : public Device {
	Q_OBJECT
public:
	explicit ProxmoxDevice(const DeviceConfig &config, QObject *parent = nullptr);
	~ProxmoxDevice() override;

	Capabilities capabilities() const override;
	QList<PortInfo> ports() const override { return m_guests; }

	void open() override;
	void close() override;
	void startVideo() override;
	void stopVideo() override;

	void sendKey(quint16 hidUsage, bool down) override;
	void sendMouseMoveAbsolute(double x, double y) override;
	void sendMouseButton(MouseButton button, bool down) override;
	void sendMouseWheel(int dx, int dy) override;
	void pasteText(const QString &text) override;

private:
	QUrl apiUrl(const QString &path, bool webSocket = false) const;
	QNetworkRequest apiRequest(const QString &path, bool webSocket = false) const;
	QNetworkReply *watch(QNetworkReply *reply);
	// False, after fail(): the reply is an error.
	bool replyOk(QNetworkReply *reply, const QString &what);
	void findGuest();
	void requestConsole();
	void openConsole(int port, const QString &ticket);
	void dropSocket(bool abort);
	void fail(const QString &message);

	QNetworkAccessManager *m_network = nullptr;
	QWebSocket *m_socket = nullptr;
	RfbClient m_rfb;
	bool m_videoWanted = false;
	QList<PortInfo> m_guests; // when no vmid is set
	QByteArray m_authCookie, m_csrfToken; // a login; empty with a token
	QString m_node, m_kind;               // kind: "qemu" or "lxc"
};

} // namespace kvmux
