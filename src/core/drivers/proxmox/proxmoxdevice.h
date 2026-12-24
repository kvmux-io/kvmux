// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/device.h"
#include "core/rfb/rfbclient.h"
#include "core/spice/spiceclient.h"


class QNetworkAccessManager;
class QNetworkReply;
class QNetworkRequest;
class QTimer;
class QWebSocket;

namespace kvmux {

// The console of one virtual machine or container on a Proxmox VE server: what its web
// interface shows under "Console", which is VNC through the server's API. Seen on Proxmox VE 9.
//
// The device's address is the server (https://pve.example:8006). Its settings ("extra"):
//   vmid  the guest's number. Empty: the device logs in, lists the guests this user sees in
//         ports() and shows none; a front end opens one as a device of its own with vmid set
//   node  the node it runs on; found by itself when empty
//   console  "text": the guest's text console in place of its screen, which is what the web
//         interface shows for a container ("xterm.js"). A virtual machine has one only when it
//         has a serial port and its system puts a login there. Then the device is a
//         Capability::Terminal and has no pictures. Empty: the screen; in the guest list, a
//         container is marked to be opened as text.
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
// The setting console "spice" takes the screen over SPICE in place of VNC, for a virtual machine
// whose display is one of the SPICE kinds; that also carries the machine's sound:
//   POST .../spiceproxy    -> host, tls-port, password, proxy, ca, host-subject
// The connection then goes to the server's SPICE proxy (an HTTP proxy, port 3128), which is
// asked for "host" and the port, and is encrypted with a certificate from the authority "ca".
// The text console differs in two places: .../termproxy in place of .../vncproxy, which also
// gives a user; and on the same WebSocket, after a first line "<user>:<ticket>" that the server
// answers with "OK", the machine's output as it is, and from the client "0:<length>:<bytes>"
// for input, "1:<columns>:<rows>:" for the screen's size, "2" to stay connected.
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
	void sendTerminalInput(const QByteArray &bytes) override;
	void setTerminalSize(int columns, int rows) override;

private:
	QUrl apiUrl(const QString &path, bool webSocket = false) const;
	QNetworkRequest apiRequest(const QString &path, bool webSocket = false) const;
	QNetworkReply *watch(QNetworkReply *reply);
	// False, after fail(): the reply is an error.
	bool replyOk(QNetworkReply *reply, const QString &what);
	void findGuest();
	void requestConsole();
	void requestSpice(const QString &path);
	void terminalMessage(const QByteArray &bytes);
	void dropSocket(bool abort);
	void fail(const QString &message);

	QNetworkAccessManager *m_network = nullptr;
	QWebSocket *m_socket = nullptr;
	RfbClient m_rfb;
	SpiceClient m_spice;
	bool m_spiceWanted = false; // the screen over SPICE, not VNC
	bool m_videoWanted = false;
	QList<PortInfo> m_guests; // when no vmid is set
	QByteArray m_authCookie, m_csrfToken; // a login; empty with a token
	QString m_node, m_kind;               // kind: "qemu" or "lxc"
	bool m_text = false;      // the text console, not the screen
	bool m_textReady = false; // the server took the ticket
	int m_columns = 80, m_rows = 24;
	QTimer *m_keepAlive = nullptr;
};

} // namespace kvmux
