// SPDX-License-Identifier: Apache-2.0
#include "core/mcp/mcphttp.h"

#include "core/devicestore.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPointer>
#include <QRandomGenerator>
#include <QTcpSocket>

namespace kvmux {

namespace {

const qsizetype kMaxHeader = 16 * 1024;
const qsizetype kMaxBody = 4 * 1024 * 1024;

QByteArray reason(int status)
{
	switch (status) {
	case 200: return "OK";
	case 202: return "Accepted";
	case 400: return "Bad Request";
	case 401: return "Unauthorized";
	case 403: return "Forbidden";
	case 404: return "Not Found";
	case 405: return "Method Not Allowed";
	case 413: return "Content Too Large";
	default: return "Error";
	}
}

// A web page in a browser on this computer can reach 127.0.0.1 too. A browser names the page's
// origin; a real client names none, or this computer.
bool localOrigin(const QByteArray &origin)
{
	if (origin.isEmpty())
		return true;
	const QUrl url(QString::fromLatin1(origin));
	return url.host() == QLatin1String("127.0.0.1") || url.host() == QLatin1String("localhost");
}

} // namespace

McpHttpServer::McpHttpServer(McpServer *server, QObject *parent) : QObject(parent), m_server(server)
{
	m_token = savedEndpoint().token;
	if (m_token.size() < 32) {
		quint32 words[8];
		QRandomGenerator::system()->fillRange(words);
		m_token = QString::fromLatin1(QByteArray(reinterpret_cast<const char *>(words), sizeof(words)).toHex());
	}
	connect(&m_tcp, &QTcpServer::newConnection, this, [this] {
		while (QTcpSocket *socket = m_tcp.nextPendingConnection()) {
			connect(socket, &QTcpSocket::readyRead, this, [this, socket] { read(socket); });
			connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
				m_buffers.remove(socket);
				m_busy.remove(socket);
				socket->deleteLater();
			});
		}
	});
}

McpHttpServer::~McpHttpServer()
{
	close();
}

QString McpHttpServer::endpointFile()
{
	return QFileInfo(DeviceStore::defaultPath()).absolutePath() + QStringLiteral("/mcp.json");
}

McpHttpServer::Endpoint McpHttpServer::savedEndpoint()
{
	QFile file(endpointFile());
	if (!file.open(QIODevice::ReadOnly))
		return {};
	const QJsonObject object = QJsonDocument::fromJson(file.readAll()).object();
	return {quint16(object.value(QLatin1String("port")).toInt()), object.value(QLatin1String("token")).toString()};
}

void McpHttpServer::writeEndpoint(quint16 port)
{
	QFile file(endpointFile());
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
		return;
	file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
	file.write(QJsonDocument(QJsonObject{{QStringLiteral("port"), port}, {QStringLiteral("token"), m_token}}).toJson());
}

bool McpHttpServer::listen(quint16 port, QString *error)
{
	close();
	// A port can be taken, or held back by the system, on one computer and free on the next:
	// then any free one. kvmux-cli finds it in the endpoint file.
	if (!m_tcp.listen(QHostAddress::LocalHost, port) && !m_tcp.listen(QHostAddress::LocalHost, 0)) {
		if (error)
			*error = m_tcp.errorString();
		return false;
	}
	writeEndpoint(m_tcp.serverPort());
	return true;
}

void McpHttpServer::close()
{
	if (!m_tcp.isListening())
		return;
	m_tcp.close();
	const QList<QTcpSocket *> sockets = m_buffers.keys();
	for (QTcpSocket *socket : sockets)
		socket->disconnectFromHost();
	writeEndpoint(0); // the token stays; nobody is serving
	m_server->releaseAll();
}

void McpHttpServer::read(QTcpSocket *socket)
{
	QByteArray &buffer = m_buffers[socket];
	buffer += socket->readAll();
	while (!m_busy.contains(socket)) {
		const qsizetype headerEnd = buffer.indexOf("\r\n\r\n");
		if (headerEnd < 0) {
			if (buffer.size() > kMaxHeader)
				socket->disconnectFromHost();
			return;
		}
		Request request;
		const QList<QByteArray> lines = buffer.left(headerEnd).split('\n');
		const QList<QByteArray> start = lines.value(0).trimmed().split(' ');
		request.method = start.value(0);
		request.path = start.value(1);
		for (qsizetype i = 1; i < lines.size(); ++i) {
			const qsizetype colon = lines.at(i).indexOf(':');
			if (colon > 0)
				request.headers.insert(lines.at(i).left(colon).trimmed().toLower(), lines.at(i).mid(colon + 1).trimmed());
		}
		const qsizetype length = request.headers.value("content-length").toLongLong();
		if (length < 0 || length > kMaxBody || request.headers.contains("transfer-encoding")) {
			send(socket, 413);
			socket->disconnectFromHost();
			return;
		}
		if (buffer.size() < headerEnd + 4 + length)
			return; // the body is still coming
		request.body = buffer.mid(headerEnd + 4, length);
		buffer.remove(0, headerEnd + 4 + length);
		serve(socket, request);
	}
}

void McpHttpServer::serve(QTcpSocket *socket, const Request &request)
{
	if (!localOrigin(request.headers.value("origin"))) {
		send(socket, 403);
		return;
	}
	if (request.headers.value("authorization") != "Bearer " + m_token.toLatin1()) {
		send(socket, 401, R"({"error":"This kvmux wants its token: Authorization: Bearer <token>"})");
		return;
	}
	if (request.path != "/mcp" && !request.path.startsWith("/mcp?")) {
		send(socket, 404);
		return;
	}
	if (request.method == "DELETE") {
		m_server->releaseAll();
		send(socket, 200, "{}");
		return;
	}
	if (request.method != "POST") {
		send(socket, 405); // no stream from the server: it has nothing to say unasked
		return;
	}
	QJsonParseError parseError;
	const QJsonDocument document = QJsonDocument::fromJson(request.body, &parseError);
	if (!document.isObject()) {
		send(socket, 400, R"({"jsonrpc":"2.0","id":null,"error":{"code":-32700,"message":"One JSON-RPC message, as a JSON object"}})");
		return;
	}
	m_busy.insert(socket);
	const QPointer<QTcpSocket> client(socket);
	m_server->handle(document.object(), [this, client](const QJsonObject &answer) {
		if (!client)
			return;
		if (answer.isEmpty())
			send(client, 202);
		else
			send(client, 200, QJsonDocument(answer).toJson(QJsonDocument::Compact));
		m_busy.remove(client);
		// What arrived meanwhile. Later, not from inside this answer.
		QMetaObject::invokeMethod(this, [this, client] {
			if (client)
				read(client);
		}, Qt::QueuedConnection);
	});
}

void McpHttpServer::send(QTcpSocket *socket, int status, const QByteArray &body, const QByteArray &type)
{
	QByteArray head = "HTTP/1.1 " + QByteArray::number(status) + ' ' + reason(status) + "\r\n";
	head += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
	if (!body.isEmpty())
		head += "Content-Type: " + type + "\r\n";
	if (status == 405)
		head += "Allow: POST, DELETE\r\n";
	head += "\r\n";
	socket->write(head + body);
}

} // namespace kvmux
