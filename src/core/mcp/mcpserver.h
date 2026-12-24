// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/actionrunner.h"
#include "core/sessionmanager.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QSet>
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
	// For a device with several machines behind it, arguments name one in "port".
	void withSession(const QJsonObject &arguments, bool needPicture, bool needControl, WithSession then);
	// The same on a known device: the saved one (no port), or one of its machines.
	void terminalTool(const QString &tool, Session *session, const QJsonObject &arguments, Done done);
	void openSession(const QString &deviceId, const PortInfo &port, const QJsonObject &arguments,
		bool needPicture, bool needControl, WithSession then);
	// True for a saved device that leaves open which of its machines to show.
	static bool choosesPort(const DeviceConfig &config);
	void whenReady(Session *session, bool needPicture, std::function<void(const QString &error)> then);
	QJsonObject describe(const DeviceConfig &config) const;

	void listDevices(Done done);
	void screenshot(Session *session, const QJsonObject &arguments, Done done);
	void mouse(const QString &tool, Session *session, const QJsonObject &arguments, Done done);
	void keys(Session *session, const QJsonObject &arguments, Done done);
	void listPorts(Session *session, Done done);
	void media(const QString &tool, Session *session, const QJsonObject &arguments, Done done);
	void record(const QString &tool, Session *session, const QJsonObject &arguments, Done done);
	void stream(const QString &tool, Session *session, const QJsonObject &arguments, Done done);
	void leave(Session *session);

	SessionManager *m_sessions = nullptr;
	bool m_viewByDefault = false;
	QTimer m_idle;
	QSet<QString> m_recording; // the sessions whose recording the agent started
	ActionRunner m_actions;
};

} // namespace kvmux
