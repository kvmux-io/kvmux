// SPDX-License-Identifier: Apache-2.0
#include "mcpcommands.h"

#include "core/devicestore.h"
#include "core/driverregistry.h"
#include "core/mcp/mcphttp.h"
#include "core/mcp/mcpserver.h"
#include "core/secretstore.h"
#include "core/sessionmanager.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QTcpSocket>
#include <QTextStream>

#include <cstdio>
#include <iostream>
#include <string>
#include <thread>

#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

using namespace kvmux;

namespace {

// The messages are lines of JSON. Nothing else may go to standard output.
void writeLine(const QJsonObject &message)
{
	const QByteArray line = QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
	std::fwrite(line.constData(), 1, size_t(line.size()), stdout);
	std::fflush(stdout);
}

QJsonObject failure(const QJsonValue &id, const QString &why)
{
	return {{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id},
		{QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), -32000}, {QStringLiteral("message"), why}}}};
}

// A kvmux that serves MCP on this computer right now, or port 0.
McpHttpServer::Endpoint runningKvmux()
{
	McpHttpServer::Endpoint endpoint = McpHttpServer::savedEndpoint();
	if (!endpoint.port)
		return {};
	QTcpSocket probe;
	probe.connectToHost(QHostAddress::LocalHost, endpoint.port);
	if (!probe.waitForConnected(500))
		return {};
	// The port in the file can be an old one that another program has by now. Only kvmux
	// answers a request without the token the way kvmux does; the token goes to nobody else.
	probe.write("POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 0\r\n\r\n");
	QByteArray answer;
	while (!answer.contains("\r\n\r\n") && probe.waitForReadyRead(500))
		answer += probe.readAll();
	if (!answer.startsWith("HTTP/1.1 401"))
		return {};
	while (!answer.contains("kvmux") && probe.waitForReadyRead(300))
		answer += probe.readAll();
	return answer.contains("kvmux") ? endpoint : McpHttpServer::Endpoint();
}

} // namespace

int runMcpStdio()
{
#ifdef Q_OS_WIN
	_setmode(_fileno(stdin), _O_BINARY);
	_setmode(_fileno(stdout), _O_BINARY);
#endif
	QCoreApplication *app = QCoreApplication::instance();
	registerBuiltinDrivers();

	const McpHttpServer::Endpoint running = runningKvmux();
	DeviceStore store;
	SecretStore secrets;
	SessionManager sessions(&store, &secrets);
	McpServer server(&sessions);
	QNetworkAccessManager network;

	// A client may close its end right after its last question: the answers still go out.
	int unanswered = 0;
	bool inputEnded = false;
	const auto answered = [&] {
		if (--unanswered <= 0 && inputEnded)
			QCoreApplication::exit(0);
	};

	// One message, from the reading thread, on the main thread.
	const auto onMessage = [&](const QByteArray &line) {
		const QJsonDocument document = QJsonDocument::fromJson(line);
		if (!document.isObject()) {
			writeLine(failure(QJsonValue(), QStringLiteral("One JSON-RPC message a line, as a JSON object")));
			return;
		}
		const QJsonObject message = document.object();
		++unanswered;
		if (!running.port) {
			server.handle(message, [&answered](const QJsonObject &answer) {
				if (!answer.isEmpty())
					writeLine(answer);
				answered();
			});
			return;
		}
		QNetworkRequest request(QUrl(QStringLiteral("http://127.0.0.1:%1/mcp").arg(running.port)));
		request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
		request.setRawHeader("Authorization", "Bearer " + running.token.toLatin1());
		QNetworkReply *reply = network.post(request, line);
		QObject::connect(reply, &QNetworkReply::finished, app, [reply, &answered, id = message.value(QLatin1String("id"))] {
			reply->deleteLater();
			const QJsonDocument answer = QJsonDocument::fromJson(reply->readAll());
			if (answer.isObject() && answer.object().contains(QLatin1String("jsonrpc")))
				writeLine(answer.object());
			else if (!id.isUndefined() && reply->error() != QNetworkReply::NoError)
				writeLine(failure(id, QStringLiteral("kvmux does not answer (%1). Is it still running, with its MCP server on?").arg(reply->errorString())));
			answered();
		});
	};

	std::thread reader([&] {
		std::string line;
		while (std::getline(std::cin, line)) {
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			if (line.empty())
				continue;
			const QByteArray bytes(line.data(), qsizetype(line.size()));
			QMetaObject::invokeMethod(app, [&onMessage, bytes] { onMessage(bytes); }, Qt::QueuedConnection);
		}
		// The client closed the pipe: it is done.
		QMetaObject::invokeMethod(app, [&] {
			inputEnded = true;
			if (unanswered <= 0)
				QCoreApplication::exit(0);
		}, Qt::QueuedConnection);
	});
	const int result = app->exec();
	server.releaseAll();
	reader.detach(); // it may still sit in a read; the process ends now
	return result;
}

int runMcpHttp(quint16 port)
{
	QTextStream err(stderr);
	registerBuiltinDrivers();
	DeviceStore store;
	SecretStore secrets;
	SessionManager sessions(&store, &secrets);
	McpServer server(&sessions);
	McpHttpServer http(&server);
	QString error;
	if (!http.listen(port, &error)) {
		err << "Cannot listen on port " << port << ": " << error << Qt::endl;
		return 1;
	}
	err << "MCP server at " << http.url() << Qt::endl
		<< "Its token (Authorization: Bearer ...) is in " << McpHttpServer::endpointFile() << Qt::endl;
	return QCoreApplication::exec();
}
