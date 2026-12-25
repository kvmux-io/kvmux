// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/types.h"

#include <QFileSystemWatcher>
#include <QList>
#include <QObject>
#include <QTimer>

#include <optional>

namespace kvmux {

// The saved devices: a JSON file a person can read and edit. Passwords are never in it; they
// are in the system's password store (SecretStore), under the device's id.
//
// The file is watched: when another program changes it (kvmux-cli, an editor, a second kvmux),
// the list is read again and changed() tells, so that no later save here undoes that change.
class DeviceStore : public QObject {
	Q_OBJECT
public:
	// path empty: defaultPath().
	explicit DeviceStore(const QString &path = {}, QObject *parent = nullptr);

	static QString defaultPath(); // devices.json in the user's configuration folder for kvmux
	QString path() const { return m_path; }

	QList<DeviceConfig> devices() const { return m_devices; }
	// A saved device, or a found one.
	std::optional<DeviceConfig> device(const QString &id) const;

	// Devices that are not saved here but found elsewhere on this computer (the hosts of the
	// user's SSH configuration): a front end shows them beside the saved ones and opens them
	// by their ids, which it chooses and which must not be those of saved devices. They are
	// never written to the file.
	void setFound(const QList<DeviceConfig> &found);
	QList<DeviceConfig> found() const { return m_found; }
	bool isFound(const QString &id) const;

	// Adds the device, or replaces the one with its id; an empty id gets a new one. Writes the
	// file. Returns the id, or an empty string when the file cannot be written.
	QString save(DeviceConfig config);
	bool remove(const QString &id);
	// Puts the devices in this order, by their ids; one that is not named keeps its place
	// after those that are.
	bool reorder(const QStringList &ids);

signals:
	void changed();

private:
	void load();
	bool write();
	void fileMayHaveChanged();

	QString m_path;
	QList<DeviceConfig> m_devices, m_found;
	QByteArray m_onDisk; // the file as this store last read or wrote it
	QFileSystemWatcher m_watcher;
	QTimer m_settle;
};

} // namespace kvmux
