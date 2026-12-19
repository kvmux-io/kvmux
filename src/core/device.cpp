#include "core/device.h"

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

void Device::setState(State state, const QString &message)
{
	if (state == m_state && message == m_stateMessage)
		return;
	m_state = state;
	m_stateMessage = message;
	emit stateChanged(state, message);
}

} // namespace kvmux
