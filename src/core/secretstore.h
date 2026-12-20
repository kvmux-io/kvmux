// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QObject>
#include <QString>

#include <functional>

namespace kvmux {

// Device passwords, in the system's own password store: Windows Credential Manager, the macOS
// Keychain, libsecret or KWallet on Linux. Keyed by device id. Every call returns at once and
// answers later, on the caller's thread.
class SecretStore : public QObject {
	Q_OBJECT
public:
	using QObject::QObject;

	// found is false both when there is none and when the store failed; error says which.
	using ReadResult = std::function<void(bool found, const QString &password, const QString &error)>;
	using WriteResult = std::function<void(const QString &error)>; // empty: done

	void read(const QString &deviceId, ReadResult result);
	void write(const QString &deviceId, const QString &password, WriteResult result = {});
	void remove(const QString &deviceId, WriteResult result = {});
};

} // namespace kvmux
