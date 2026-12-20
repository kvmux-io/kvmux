// SPDX-License-Identifier: Apache-2.0
#include "core/actionrunner.h"

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QTimer>

namespace kvmux {

namespace {

const int kRequestTimeout = 15000; // ms
const int kCommandTimeout = 30000;

// What came back, cut to what fits a status line.
QString brief(const QByteArray &output)
{
	QString text = QString::fromUtf8(output).simplified();
	if (text.size() > 200)
		text = text.left(200) + QStringLiteral("...");
	return text;
}

} // namespace

ActionRunner::ActionRunner(QObject *parent) : QObject(parent), m_network(new QNetworkAccessManager(this)) {}

QString ActionRunner::filled(const QString &text, const DeviceConfig &device)
{
	QString result = text;
	// A session on one port is "<device> / <port>": the device's own name is the first part.
	result.replace(QLatin1String("{host}"), device.url.host());
	result.replace(QLatin1String("{name}"), device.name);
	return result;
}

void ActionRunner::run(const DeviceConfig &device, const DeviceAction &action, Done answer)
{
	// Always later, as promised: also what is known at once (a program that is not there).
	const Done done = [this, answer](bool ok, const QString &message) {
		QTimer::singleShot(0, this, [answer, ok, message] { answer(ok, message); });
	};
	const QString target = filled(action.target, device).trimmed();
	if (target.isEmpty()) {
		done(false, tr("The action has nothing to do: its address or command is empty"));
		return;
	}

	if (action.kind == QLatin1String("command")) {
		QStringList words = QProcess::splitCommand(target);
		const QString program = words.takeFirst();
		auto *process = new QProcess(this);
		process->setProcessChannelMode(QProcess::MergedChannels);
		auto *limit = new QTimer(process);
		limit->setSingleShot(true);
		connect(limit, &QTimer::timeout, process, [process] { process->kill(); });
		connect(process, &QProcess::errorOccurred, this, [process, done, program](QProcess::ProcessError error) {
			if (error != QProcess::FailedToStart)
				return; // the others end in finished()
			const QString why = process->errorString();
			process->deleteLater();
			done(false, tr("%1 could not be started: %2").arg(program, why));
		});
		connect(process, &QProcess::finished, this, [process, limit, done](int code, QProcess::ExitStatus status) {
			process->deleteLater();
			const QString output = brief(process->readAll());
			if (status != QProcess::NormalExit)
				done(false, limit->isActive() ? tr("The command crashed. %1").arg(output) : tr("The command did not end in time. %1").arg(output));
			else if (code != 0)
				done(false, tr("The command ended with %1. %2").arg(code).arg(output));
			else
				done(true, output.isEmpty() ? tr("Done") : output);
		});
		limit->start(kCommandTimeout);
		process->start(program, words);
		return;
	}

	QUrl url(target);
	if (!url.isValid() || url.host().isEmpty() || !(url.scheme() == QLatin1String("http") || url.scheme() == QLatin1String("https"))) {
		done(false, tr("%1 is not a web address (http:// or https://)").arg(target));
		return;
	}
	QNetworkRequest request(url);
	request.setTransferTimeout(kRequestTimeout);
	bool hasType = false;
	const QStringList lines = filled(action.headers, device).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
	for (const QString &line : lines) {
		const qsizetype colon = line.indexOf(QLatin1Char(':'));
		if (colon <= 0)
			continue;
		const QByteArray name = line.left(colon).trimmed().toUtf8();
		request.setRawHeader(name, line.mid(colon + 1).trimmed().toUtf8());
		hasType = hasType || name.compare("Content-Type", Qt::CaseInsensitive) == 0;
	}
	const QByteArray body = filled(action.body, device).toUtf8();
	const QString method = action.method.toUpper();
	QNetworkReply *reply;
	if (method == QLatin1String("POST") || method == QLatin1String("PUT")) {
		if (!hasType) // what a body is when nobody says: JSON if it looks like it, else a form
			request.setHeader(QNetworkRequest::ContentTypeHeader, body.startsWith('{') || body.startsWith('[')
				? QStringLiteral("application/json") : QStringLiteral("application/x-www-form-urlencoded"));
		reply = method == QLatin1String("POST") ? m_network->post(request, body) : m_network->put(request, body);
	} else {
		reply = m_network->get(request);
	}
	connect(reply, &QNetworkReply::finished, this, [reply, done] {
		reply->deleteLater();
		const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		const QString answer = brief(reply->readAll());
		if (status == 0)
			done(false, reply->errorString());
		else if (status < 200 || status >= 300)
			done(false, tr("The answer was HTTP %1. %2").arg(status).arg(answer));
		else
			done(true, answer.isEmpty() ? tr("Done (HTTP %1)").arg(status) : answer);
	});
}

} // namespace kvmux
