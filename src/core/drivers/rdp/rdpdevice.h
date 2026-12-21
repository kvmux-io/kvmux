// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/device.h"

#include <memory>

namespace kvmux {

struct RdpLink;

// A Windows machine's own remote desktop (RDP), through the FreeRDP library. Not a KVM: it shows
// a login session, not the machine's screen, and only while Windows runs. Built only when
// FreeRDP 3 is found.
//
// The device's address is the machine (rdp://pc.example, port 3389 unless given). User and
// password are a Windows login; "DOMAIN\user" names a domain. Its settings ("extra"):
//   width, height  the size of the remote desktop; 1920 x 1080 when empty. setScreenSize()
//                  changes it while connected, where the server allows that (Windows 8.1 and
//                  later do)
//   sound          "off" leaves the sound at the machine's own speakers; otherwise it comes here
//   clipboard      which way copied things go: "send" (to the remote desktop; the default),
//                  "receive", "both" or "off"
//   clipboard_images  what goes: text when empty, "yes" for pictures too, "files" for files too
//   clipboard_limit   the largest copy of files to fetch from the remote desktop, in MB;
//                  256 when empty, 0 for any size
//
// One monitor. FreeRDP works on a thread of its own, which draws into a buffer in memory; the
// pictures come from there, and keys and mouse go to it through a queue. Keys are sent as
// scancodes, so the session's keyboard layout applies, as for a real keyboard; pasted text goes
// as Unicode characters and needs no layout.
class RdpDevice : public Device {
	Q_OBJECT
public:
	explicit RdpDevice(const DeviceConfig &config, QObject *parent = nullptr);
	~RdpDevice() override;

	Capabilities capabilities() const override;

	void open() override;
	void close() override;
	void startVideo() override;
	void stopVideo() override;

	void sendKey(quint16 hidUsage, bool down) override;
	void sendMouseMoveAbsolute(double x, double y) override;
	void setScreenSize(const QSize &size, int scalePercent) override;
	void sendMouseButton(MouseButton button, bool down) override;
	void sendMouseWheel(int dx, int dy) override;
	void pasteText(const QString &text) override;
	void setClipboardText(const QString &text) override;
	void setClipboardImage(const QImage &image) override;
	void setClipboardFiles(const QStringList &paths) override;

protected:
	void audioWantedChanged(bool wanted) override;

private:
	friend struct RdpLink;
	void drop();
	void setClipboard(const QString &text, const QByteArray &image, const QStringList &paths);

	std::shared_ptr<RdpLink> m_link; // shared with the FreeRDP thread, which outlives a close()
	bool m_videoWanted = false;
	QSize m_screenSize; // asked for with setScreenSize(); empty: as the device is set up
	int m_screenScale = 100;
	QString m_clipboardText; // this computer's, for the next connection too
	QByteArray m_clipboardImage; // the same, a picture as Windows' CF_DIB
	QStringList m_clipboardPaths; // the same, files and folders; one of the three at most
};

} // namespace kvmux
