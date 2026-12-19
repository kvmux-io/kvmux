#pragma once

#include "core/types.h"

#include <QList>
#include <QString>

#include <functional>

namespace kvmux {

class Device;

// The drivers this build knows. To add one: implement Device, and add() it in
// registerBuiltinDrivers() (driverregistry.cpp).
class DriverRegistry {
public:
	using Factory = std::function<Device *(const DeviceConfig &, QObject *parent)>;

	struct Driver {
		QString name;  // used in config files and on the command line
		QString title; // shown to people
		Factory create;
	};

	static DriverRegistry &instance();

	void add(Driver driver);
	QList<Driver> drivers() const { return m_drivers; }
	// A new device, or nullptr when no driver has config.driver as its name.
	Device *create(const DeviceConfig &config, QObject *parent = nullptr) const;

private:
	QList<Driver> m_drivers;
};

// Registers the drivers compiled into the core. Call once at startup.
void registerBuiltinDrivers();

} // namespace kvmux
