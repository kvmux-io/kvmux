#pragma once

#include "core/types.h"

#include <QList>
#include <QObject>

namespace kvmux {

// One KVM device: the interface every driver implements.
//
// A driver overrides what its hardware can do and reports it in capabilities(); the defaults do
// nothing. All calls and signals are on the thread the device lives in. Nothing blocks.
//
// Keys are USB HID usage ids of the keyboard page (0x07): layout-independent, and what the
// target machine receives in the end. Each driver maps them to its own protocol.
class Device : public QObject {
	Q_OBJECT
public:
	enum class State { Disconnected, Connecting, Connected, Failed };
	Q_ENUM(State)

	explicit Device(const DeviceConfig &config, QObject *parent = nullptr);
	~Device() override;

	const DeviceConfig &config() const { return m_config; }
	State state() const { return m_state; }
	QString stateMessage() const { return m_stateMessage; }

	virtual Capabilities capabilities() const = 0;
	virtual QList<PortInfo> ports() const;

	virtual void open() = 0;
	virtual void close() = 0;

	// Video: packets arrive in videoPacket() between startVideo() and stopVideo().
	virtual void startVideo();
	virtual void stopVideo();

	virtual void sendKey(quint16 hidUsage, bool down);
	virtual void sendMouseMoveAbsolute(double x, double y); // 0..1 of the picture, from top left
	virtual void sendMouseMoveRelative(int dx, int dy);
	virtual void sendMouseButton(MouseButton button, bool down);
	virtual void sendMouseWheel(int dx, int dy);
	virtual void pasteText(const QString &text);
	virtual void selectPort(const QString &portId);

	// Presses the keys in order, then releases them in reverse: a combination such as
	// Ctrl+Alt+Delete, or a single key. Returns at once; the events go out over the next moments.
	void tapKeys(const QList<quint16> &hidUsages);

	// Accept this certificate from now on (see certificateRejected). Call open() again after.
	void trustCertificate(const QByteArray &sha256);

signals:
	void stateChanged(kvmux::Device::State state, const QString &message);
	void videoPacket(const kvmux::VideoPacket &packet);
	void videoReset(); // the stream starts anew (a new resolution, a new source)
	void portsChanged();
	// The device showed a certificate that does not verify and is not the trusted one. The
	// connection fails after this. details is text for a person: who, until when, fingerprint.
	void certificateRejected(const QByteArray &sha256, const QString &details);

protected:
	void setState(State state, const QString &message = {});

private:
	DeviceConfig m_config;
	State m_state = State::Disconnected;
	QString m_stateMessage;
};

} // namespace kvmux
