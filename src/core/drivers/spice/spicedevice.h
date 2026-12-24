// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/device.h"
#include "core/spice/spiceclient.h"

namespace kvmux {

// A virtual machine's screen over SPICE, as QEMU serves it (-spice port=...): the picture,
// keyboard and mouse, and the machine's sound.
//
// The device's address is the server: spice://host:5900, port 5900 unless given. Its setting
// ("extra"):
//   tls_port  the server's encrypted port (QEMU's tls-port). When set, every connection goes
//             there, and the address's port is not used
// The password is the one the server was given (QEMU's password, or a ticket); a server
// without one takes any.
class SpiceDevice : public Device {
	Q_OBJECT
public:
	explicit SpiceDevice(const DeviceConfig &config, QObject *parent = nullptr);
	~SpiceDevice() override;

	Capabilities capabilities() const override;
	void open() override;
	void close() override;
	void startVideo() override { m_videoWanted = true; }
	void stopVideo() override { m_videoWanted = false; }

	void sendKey(quint16 hidUsage, bool down) override { m_spice.sendKey(hidUsage, down); }
	void sendMouseMoveAbsolute(double x, double y) override { m_spice.sendPointerMove(x, y); }
	void sendMouseButton(MouseButton button, bool down) override { m_spice.sendPointerButton(button, down); }
	void sendMouseWheel(int dx, int dy) override { m_spice.sendWheel(dx, dy); }
	void pasteText(const QString &text) override { m_spice.typeText(text); }

private:
	SpiceClient m_spice;
	bool m_videoWanted = false;
};

} // namespace kvmux
