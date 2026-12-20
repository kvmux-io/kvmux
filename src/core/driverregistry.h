// SPDX-License-Identifier: Apache-2.0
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

	// A setting of its own that a driver needs, kept in DeviceConfig::extra under key.
	struct Field {
		QString key;
		QString label; // shown to people
		QString hint;  // an example, or what an empty field means
		// For a setting with a fixed set of values: each value and what a person reads for
		// it. The first is the one an empty setting means; it is saved as empty.
		QList<QPair<QString, QString>> choices;
	};

	struct Driver {
		QString name;  // used in config files and on the command line
		QString title; // shown to people
		Factory create;
		QString addressHint; // an example address
		QString defaultUser;
		QString userHint; // what goes into "user" when that is not obvious
		QList<Field> fields;
		// For a device with several machines behind it: the setting (a field's key) that names
		// the one to show. A saved device that leaves it empty connects, lists them in ports()
		// and shows none; a front end lets the person pick, and opens that one with the setting
		// filled in (SessionManager::open with a port).
		QString portField;
	};

	static DriverRegistry &instance();

	void add(Driver driver);
	QList<Driver> drivers() const { return m_drivers; }
	const Driver *driver(const QString &name) const;
	// A new device, or nullptr when no driver has config.driver as its name.
	Device *create(const DeviceConfig &config, QObject *parent = nullptr) const;

private:
	QList<Driver> m_drivers;
};

// Registers the drivers compiled into the core. Call once at startup.
void registerBuiltinDrivers();

} // namespace kvmux
