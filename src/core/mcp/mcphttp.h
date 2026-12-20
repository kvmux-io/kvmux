// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/mcp/mcpserver.h"

#include <QHash>
#include <QObject>
#include <QSet>
#include <QTcpServer>

class QTcpSocket;

namespace kvmux {

// The MCP server over HTTP ("streamable HTTP", answers as plain JSON), for clients on this
// computer only: it listens on 127.0.0.1, and every request must carry the token.
//
//   POST   /mcp   one JSON-RPC message; the answer is JSON, or 202 for a notification
//   DELETE /mcp   the client is done
//
// The token and the port are in a file only the user can read (endpointFile()), which is how
// kvmux-cli finds a running kvmux. The token stays the same from run to run.
class McpHttpServer : public QObject {
	Q_OBJECT
public:
	// Below the ranges systems take outgoing ports from (Linux from 32768, Windows from 49152),
	// and below 44620 to 48715, which a Windows with WSL in mirrored mode keeps for WSL.
	static constexpr quint16 kDefaultPort = 18610;

	explicit McpHttpServer(McpServer *server, QObject *parent = nullptr);
	~McpHttpServer() override;

	// On this port, or on any free one when it cannot be had: see port().
	bool listen(quint16 port, QString *error);
	void close();
	bool isListening() const { return m_tcp.isListening(); }
	quint16 port() const { return m_tcp.serverPort(); }
	QString token() const { return m_token; }
	QString url() const { return QStringLiteral("http://127.0.0.1:%1/mcp").arg(port()); }

	struct Endpoint {
		quint16 port = 0;
		QString token;
	};
	static QString endpointFile();
	static Endpoint savedEndpoint(); // port 0: no kvmux is serving

private:
	struct Request {
		QByteArray method, path, body;
		QHash<QByteArray, QByteArray> headers; // names in lower case
	};
	void read(QTcpSocket *socket);
	void serve(QTcpSocket *socket, const Request &request);
	void send(QTcpSocket *socket, int status, const QByteArray &body = {}, const QByteArray &type = "application/json");
	void writeEndpoint(quint16 port);

	McpServer *m_server = nullptr;
	QTcpServer m_tcp;
	QString m_token;
	QHash<QTcpSocket *, QByteArray> m_buffers;
	QSet<QTcpSocket *> m_busy; // a request is being answered; the next one waits
};

} // namespace kvmux
