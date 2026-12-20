#pragma once

#include "core/sessionmanager.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QTimer>

#include <functional>

namespace kvmux {

// The Model Context Protocol, served by kvmux: an agent lists the saved devices, sees their
// screens and works their keyboard and mouse. This class is the protocol and the tools; how the
// JSON-RPC messages travel (HTTP, standard input and output) is the transports' business.
//
// The agent works on the same sessions as the person (SessionManager). Its input reaches a
// device only while the session's control is the agent's.
class McpServer : public QObject {
	Q_OBJECT
public:
	explicit McpServer(SessionManager *sessions, QObject *parent = nullptr);

	// Whether an agent's sessions are shown to the person when the agent does not say. A front
	// end without windows leaves it off.
	void setViewByDefault(bool view) { m_viewByDefault = view; }

	// One JSON-RPC message in. The answer comes at once or later, on this thread; an empty
	// object means there is nothing to send back (the message was a notification).
	using Reply = std::function<void(const QJsonObject &answer)>;
	void handle(const QJsonObject &message, Reply reply);

	// The agent is gone: its sessions close, unless a person uses them too.
	void releaseAll();

private:
	struct Result {
		QJsonArray content;
		bool isError = false;
	};
	using Done = std::function<void(const Result &result)>;
	using WithSession = std::function<void(Session *session, const QString &error)>;

	static QJsonArray tools();
	static Result text(const QString &message, bool isError = false);
	void call(const QString &tool, const QJsonObject &arguments, Done done);
	// The session on the device the arguments name, connected (and with a picture, if wanted).
	void withSession(const QJsonObject &arguments, bool needPicture, bool needControl, WithSession then);
	void whenReady(Session *session, bool needPicture, std::function<void(const QString &error)> then);
	QJsonObject describe(const DeviceConfig &config) const;

	void listDevices(Done done);
	void screenshot(Session *session, const QJsonObject &arguments, Done done);
	void mouse(const QString &tool, Session *session, const QJsonObject &arguments, Done done);
	void keys(Session *session, const QJsonObject &arguments, Done done);

	SessionManager *m_sessions = nullptr;
	bool m_viewByDefault = false;
	QTimer m_idle;
};

} // namespace kvmux
