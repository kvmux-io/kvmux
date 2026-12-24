// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/devicestore.h"
#include "core/secretstore.h"
#include "core/session.h"

#include <QHash>
#include <QObject>

#include <functional>
#include <optional>

namespace kvmux {

// The open sessions on saved devices, one per device at most, or one per port of a device that
// has several machines behind it (DriverRegistry::Driver::portField). A session opens when its
// first user asks for it and closes when its last user leaves.
//
// A session on a port has the id "<device id>#<port id>" and a device of its own, made from the
// saved one with the port filled in.
class SessionManager : public QObject {
	Q_OBJECT
public:
	SessionManager(DeviceStore *store, SecretStore *secrets, QObject *parent = nullptr);

	DeviceStore *store() const { return m_store; }
	Session *session(const QString &deviceId) const { return m_sessions.value(deviceId); }
	QList<Session *> sessions() const { return m_sessions.values(); }

	// The session on a saved device: the open one, or a new one once its password is read.
	// The answer comes later, on this thread; with a null session, error says why. The caller
	// attaches itself (person or agent) in the answer, or the session closes again.
	using Opened = std::function<void(Session *session, const QString &error)>;
	void open(const QString &deviceId, Opened opened) { open(deviceId, QString(), QString(), std::move(opened)); }
	// The same for one port of a saved device. portName is for people: it goes into the
	// session's name.
	// typedPassword: one a person just entered, used in place of the saved one.
	// portSettings: the port's own (PortInfo::settings).
	void open(const QString &deviceId, const QString &portId, const QString &portName, Opened opened,
		const std::optional<QString> &typedPassword = {}, const QVariantMap &portSettings = {});
	void open(const QString &deviceId, const PortInfo &port, Opened opened, const std::optional<QString> &typedPassword = {})
	{
		open(deviceId, port.id, port.name, std::move(opened), typedPassword, port.settings);
	}

	// The saved device a session id belongs to: the id itself, or the part before the port.
	static QString deviceIdOf(const QString &sessionId) { return sessionId.section(QLatin1Char('#'), 0, 0); }
	// The sessions on the ports of one saved device.
	QList<Session *> portSessions(const QString &deviceId) const;

	// An agent wants its session shown to the person. A front end with windows opens one.
	void requestView(Session *session) { emit viewRequested(session); }

signals:
	void sessionsChanged(); // one opened, closed, or changed its state or its users
	void viewRequested(kvmux::Session *session);
	// A device's saved password could not be read; the session opens without one.
	void passwordProblem(const QString &deviceName, const QString &error);

private:
	void close(Session *session);

	DeviceStore *m_store = nullptr;
	SecretStore *m_secrets = nullptr;
	QHash<QString, Session *> m_sessions;
	QHash<QString, QList<Opened>> m_opening;
};

} // namespace kvmux
