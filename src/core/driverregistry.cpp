#include "core/driverregistry.h"

#include "core/drivers/glkvm/glkvmdevice.h"

namespace kvmux {

DriverRegistry &DriverRegistry::instance()
{
	static DriverRegistry registry;
	return registry;
}

void DriverRegistry::add(Driver driver)
{
	m_drivers.append(std::move(driver));
}

Device *DriverRegistry::create(const DeviceConfig &config, QObject *parent) const
{
	for (const Driver &driver : m_drivers) {
		if (driver.name == config.driver)
			return driver.create(config, parent);
	}
	return nullptr;
}

void registerBuiltinDrivers()
{
	static bool done = false;
	if (done)
		return;
	done = true;
	DriverRegistry::instance().add({QStringLiteral("glkvm"), QStringLiteral("GL.iNet Comet (GLKVM)"),
		[](const DeviceConfig &config, QObject *parent) -> Device * { return new GlkvmDevice(config, parent); }});
}

} // namespace kvmux
