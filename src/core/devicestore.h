#pragma once

#include "core/types.h"

#include <QList>
#include <QObject>

#include <optional>

namespace kvmux {

// The saved devices: a JSON file a person can read and edit. Passwords are never in it; they
// are in the system's password store (SecretStore), under the device's id.
class DeviceStore : public QObject {
	Q_OBJECT
public:
	// path empty: defaultPath().
	explicit DeviceStore(const QString &path = {}, QObject *parent = nullptr);

	static QString defaultPath(); // devices.json in the user's configuration folder for kvmux
	QString path() const { return m_path; }

	QList<DeviceConfig> devices() const { return m_devices; }
	std::optional<DeviceConfig> device(const QString &id) const;

	// Adds the device, or replaces the one with its id; an empty id gets a new one. Writes the
	// file. Returns the id, or an empty string when the file cannot be written.
	QString save(DeviceConfig config);
	bool remove(const QString &id);

signals:
	void changed();

private:
	void load();
	bool write() const;

	QString m_path;
	QList<DeviceConfig> m_devices;
};

} // namespace kvmux
