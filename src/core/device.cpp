#include "core/device.h"

#include <QTimer>

namespace kvmux {

Device::Device(const DeviceConfig &config, QObject *parent) : QObject(parent), m_config(config) {}
Device::~Device() = default;

QList<PortInfo> Device::ports() const { return {}; }
void Device::startVideo() {}
void Device::stopVideo() {}
void Device::sendKey(quint16, bool) {}
void Device::sendMouseMoveAbsolute(double, double) {}
void Device::sendMouseMoveRelative(int, int) {}
void Device::sendMouseButton(MouseButton, bool) {}
void Device::sendMouseWheel(int, int) {}
void Device::pasteText(const QString &) {}
void Device::selectPort(const QString &) {}

void Device::tapKeys(const QList<quint16> &hidUsages)
{
	// A pause between the events: a machine can miss a modifier that arrives with its key.
	const int step = 30;
	int at = 0;
	for (quint16 usage : hidUsages) {
		QTimer::singleShot(at, this, [this, usage] { sendKey(usage, true); });
		at += step;
	}
	for (auto usage = hidUsages.crbegin(); usage != hidUsages.crend(); ++usage) {
		QTimer::singleShot(at, this, [this, key = *usage] { sendKey(key, false); });
		at += step;
	}
}

void Device::trustCertificate(const QByteArray &sha256)
{
	m_config.tlsFingerprint = sha256;
}

void Device::setState(State state, const QString &message)
{
	if (state == m_state && message == m_stateMessage)
		return;
	m_state = state;
	m_stateMessage = message;
	emit stateChanged(state, message);
}

} // namespace kvmux
