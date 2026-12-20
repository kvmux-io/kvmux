#pragma once

#include "core/devicestore.h"
#include "core/secretstore.h"
#include "core/session.h"

#include <QHash>
#include <QObject>

#include <functional>

namespace kvmux {

// The open sessions on saved devices, one per device at most. A session opens when its first
// user asks for it and closes when its last user leaves.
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
	void open(const QString &deviceId, Opened opened);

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
