// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/device.h"

namespace kvmux {

class SshConnection;

// A shell on a machine, over SSH: a text console (Capability::Terminal), built on libssh.
//
// The device's address is the machine: ssh://server.example, with a port when it is not 22, or
// a name from the user's SSH configuration. Its settings ("extra"):
//   host     the machine, in place of the address: set for a host chosen from the list below
//   config   "no": ~/.ssh/config is not read. Empty: it is, as ssh does, so a host's name,
//            port, user, keys and jump hosts come from there unless the device says otherwise
//   key      a private key file. Empty: the keys ssh would try (the agent's, those the
//            configuration names, the usual files in ~/.ssh)
//   command  a program to run in place of the login shell
//
// A device with neither address nor host connects to nothing: it lists the hosts that
// ~/.ssh/config names in ports(), and a front end opens one as a device of its own.
//
// Login: the keys first, then the password, also as the answer to questions the server asks
// (keyboard-interactive) and as the passphrase of a key that has one.
//
// The machine's host key takes the place of a certificate. A key that the user's known_hosts
// file holds is trusted. Any other is reported with certificateRejected(); trustCertificate()
// then keeps it in a file of kvmux's own (ssh_hosts, beside the device list), and known_hosts
// is never written.
//
// libssh's calls block, so each connection has a thread of its own that does nothing else.
class SshDevice : public Device {
	Q_OBJECT
public:
	explicit SshDevice(const DeviceConfig &config, QObject *parent = nullptr);
	~SshDevice() override;

	Capabilities capabilities() const override;
	QList<PortInfo> ports() const override { return m_hosts; }

	void open() override;
	void close() override;

	void pasteText(const QString &text) override;
	void sendTerminalInput(const QByteArray &bytes) override;
	void setTerminalSize(int columns, int rows) override;
	void trustCertificate(const QByteArray &sha256) override;

private:
	void drop();

	QString m_host;
	QList<PortInfo> m_hosts;
	SshConnection *m_connection = nullptr;
	QString m_keyHost; // whose key certificateRejected() last told of: "host:port"
	int m_columns = 80, m_rows = 24;
};

} // namespace kvmux
