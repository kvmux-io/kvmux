// SPDX-License-Identifier: Apache-2.0
#include "core/drivers/proxmox/proxmoxdevice.h"

#include "core/keymap.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QTimer>
#include <QUrlQuery>
#include <QWebSocket>
#include <QWebSocketHandshakeOptions>

Q_LOGGING_CATEGORY(lcProxmox, "kvmux.proxmox")

namespace kvmux {

ProxmoxDevice::ProxmoxDevice(const DeviceConfig &config, QObject *parent)
	: Device(config, parent), m_network(new QNetworkAccessManager(this)),
	  m_text(config.extra.value(QStringLiteral("console")).toString().trimmed().toLower() == QLatin1String("text")),
	  m_keepAlive(new QTimer(this))
{
	m_spiceWanted = config.extra.value(QStringLiteral("console")).toString().trimmed().toLower() == QLatin1String("spice");
	connect(&m_spice, &SpiceClient::ready, this, [this] { setState(State::Connected); });
	connect(&m_spice, &SpiceClient::frame, this, [this](const QImage &image) {
		if (m_videoWanted)
			emit videoFrame(VideoFrame(image));
	});
	connect(&m_spice, &SpiceClient::cursor, this, &Device::pointerShapeChanged);
	connect(&m_spice, &SpiceClient::audio, this, [this](const AudioChunk &chunk) {
		if (audioWanted())
			emit audioChunk(chunk);
	});
	connect(&m_spice, &SpiceClient::failed, this, &ProxmoxDevice::fail);
	// The server ends a text console that says nothing for a while.
	m_keepAlive->setInterval(30000);
	connect(m_keepAlive, &QTimer::timeout, this, [this] {
		if (m_socket && m_textReady)
			m_socket->sendBinaryMessage(QByteArrayLiteral("2"));
	});
	m_rfb.setSettleTime(0); // QEMU sends a change whole
	m_rfb.setH264Allowed(false); // a console is mostly small text, which must stay exact
	connect(&m_rfb, &RfbClient::sendBytes, this, [this](const QByteArray &bytes) {
		if (m_socket)
			m_socket->sendBinaryMessage(bytes);
	});
	connect(&m_rfb, &RfbClient::ready, this, [this] { setState(State::Connected); });
	connect(&m_rfb, &RfbClient::frame, this, [this](const QImage &image) {
		if (m_videoWanted)
			emit videoFrame(VideoFrame(image));
	});
	connect(&m_rfb, &RfbClient::failed, this, &ProxmoxDevice::fail);
	connect(&m_rfb, &RfbClient::cursor, this, &Device::pointerShapeChanged);
}

ProxmoxDevice::~ProxmoxDevice()
{
	close();
}

Capabilities ProxmoxDevice::capabilities() const
{
	if (m_text)
		return Capability::Terminal | Capability::PasteText;
	if (m_spiceWanted)
		return Capability::Video | Capability::Keyboard | Capability::MouseAbsolute | Capability::PasteText | Capability::Audio;
	return Capability::Video | Capability::Keyboard | Capability::MouseAbsolute | Capability::PasteText;
}

QUrl ProxmoxDevice::apiUrl(const QString &path, bool webSocket) const
{
	QUrl url = config().url;
	if (webSocket)
		url.setScheme(QStringLiteral("wss"));
	if (url.port() < 0)
		url.setPort(8006);
	const int query = path.indexOf(QLatin1Char('?'));
	url.setPath(QStringLiteral("/api2/json") + (query < 0 ? path : path.left(query)));
	url.setQuery(query < 0 ? QString() : path.mid(query + 1), QUrl::StrictMode);
	return url;
}

QNetworkRequest ProxmoxDevice::apiRequest(const QString &path, bool webSocket) const
{
	QNetworkRequest request(apiUrl(path, webSocket));
	request.setTransferTimeout(10000);
	if (config().user.contains(QLatin1Char('!'))) {
		request.setRawHeader("Authorization", "PVEAPIToken=" + config().user.toUtf8() + "=" + config().password.toUtf8());
	} else if (!m_authCookie.isEmpty()) {
		request.setRawHeader("Cookie", "PVEAuthCookie=" + m_authCookie);
		request.setRawHeader("CSRFPreventionToken", m_csrfToken);
	}
	return request;
}

QNetworkReply *ProxmoxDevice::watch(QNetworkReply *reply)
{
	connect(reply, &QNetworkReply::sslErrors, this, [this, reply](const QList<QSslError> &errors) {
		if (acceptTlsErrors(errors))
			reply->ignoreSslErrors();
	});
	return reply;
}

bool ProxmoxDevice::replyOk(QNetworkReply *reply, const QString &what)
{
	reply->deleteLater();
	if (state() != State::Connecting)
		return false; // closed meanwhile
	if (reply->error() == QNetworkReply::NoError)
		return true;
	const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
	// Proxmox says what is wrong in the reason phrase ("permission check failed", "VM 100 not running").
	const QString reason = reply->attribute(QNetworkRequest::HttpReasonPhraseAttribute).toString();
	if (certificateWasRejected())
		fail(tr("The server's certificate is not trusted"));
	else if (status == 401) {
		markLoginRefused();
		fail(tr("Wrong user name, password or token"));
	}
	else if (status == 403) // the login is good, but may not do this: say so, and which right is missing
		fail(tr("%1: this login has no permission for it on the server (%2)").arg(what, reason));
	else if (status)
		fail(tr("%1: %2").arg(what, reason.isEmpty() ? QString::number(status) : reason));
	else
		fail(tr("%1: %2").arg(what, reply->errorString()));
	return false;
}

void ProxmoxDevice::fail(const QString &message)
{
	qCWarning(lcProxmox).noquote() << config().name << message;
	dropSocket(true);
	setState(State::Failed, message);
}

void ProxmoxDevice::dropSocket(bool abort)
{
	m_rfb.stopTyping();
	m_spice.close();
	m_keepAlive->stop();
	m_textReady = false;
	if (!m_socket)
		return;
	m_socket->disconnect(this);
	if (abort)
		m_socket->abort();
	else
		m_socket->close();
	m_socket->deleteLater();
	m_socket = nullptr;
}

void ProxmoxDevice::open()
{
	if (state() == State::Connecting || state() == State::Connected)
		return;
	clearCertificateRejection();
	setState(State::Connecting, tr("Logging in"));
	if (config().user.contains(QLatin1Char('!'))) { // an API token needs no login
		findGuest();
		return;
	}

	m_authCookie.clear();
	QNetworkRequest request = apiRequest(QStringLiteral("/access/ticket"));
	request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
	QUrlQuery form;
	// Proxmox wants the realm; a bare name is a system user.
	const QString user = config().user.contains(QLatin1Char('@')) ? config().user : config().user + QStringLiteral("@pam");
	form.addQueryItem(QStringLiteral("username"), QString::fromUtf8(QUrl::toPercentEncoding(user)));
	form.addQueryItem(QStringLiteral("password"), QString::fromUtf8(QUrl::toPercentEncoding(config().password)));
	QNetworkReply *reply = watch(m_network->post(request, form.query(QUrl::FullyEncoded).toUtf8()));
	connect(reply, &QNetworkReply::finished, this, [this, reply] {
		if (!replyOk(reply, tr("Login failed")))
			return;
		const QJsonObject data = QJsonDocument::fromJson(reply->readAll()).object().value(QLatin1String("data")).toObject();
		m_authCookie = QUrl::toPercentEncoding(data.value(QLatin1String("ticket")).toString());
		m_csrfToken = data.value(QLatin1String("CSRFPreventionToken")).toString().toUtf8();
		if (m_authCookie.isEmpty()) {
			fail(tr("Login gave no ticket"));
			return;
		}
		findGuest();
	});
}

void ProxmoxDevice::findGuest()
{
	const QString wanted = config().extra.value(QStringLiteral("vmid")).toString().trimmed();
	const int vmid = wanted.toInt();
	setState(State::Connecting, wanted.isEmpty() ? tr("Reading the guest list") : tr("Looking for guest %1").arg(vmid));
	QNetworkReply *reply = watch(m_network->get(apiRequest(QStringLiteral("/cluster/resources?type=vm"))));
	connect(reply, &QNetworkReply::finished, this, [this, reply, vmid] {
		if (!replyOk(reply, tr("The guest list could not be read")))
			return;
		m_node = config().extra.value(QStringLiteral("node")).toString().trimmed();
		m_kind.clear();
		const QJsonArray guests = QJsonDocument::fromJson(reply->readAll()).object().value(QLatin1String("data")).toArray();
		if (config().extra.value(QStringLiteral("vmid")).toString().trimmed().isEmpty()) {
			// No guest named: list them, for a person to pick. Templates have no console.
			m_guests.clear();
			for (const QJsonValue &value : guests) {
				const QJsonObject guest = value.toObject();
				if (guest.value(QLatin1String("template")).toInt() != 0)
					continue;
				const bool container = guest.value(QLatin1String("type")).toString() == QLatin1String("lxc");
				const QString status = guest.value(QLatin1String("status")).toString();
				PortInfo port;
				port.id = QString::number(guest.value(QLatin1String("vmid")).toInt());
				port.name = guest.value(QLatin1String("name")).toString();
				if (port.name.isEmpty())
					port.name = port.id;
				port.detail = tr("%1 %2 on %3, %4").arg(container ? tr("Container") : tr("VM"), port.id,
					guest.value(QLatin1String("node")).toString(), status);
				// A container's console is text, as in the web interface, unless the device
				// says which console it wants.
				if (container && config().extra.value(QStringLiteral("console")).toString().trimmed().isEmpty())
					port.settings.insert(QStringLiteral("console"), QStringLiteral("text"));
				port.available = status != QLatin1String("stopped");
				m_guests.append(port);
			}
			std::sort(m_guests.begin(), m_guests.end(), [](const PortInfo &a, const PortInfo &b) {
				return a.available != b.available ? a.available : a.id.toInt() < b.id.toInt();
			});
			emit portsChanged();
			setState(State::Connected, tr("Choose a guest"));
			return;
		}
		for (const QJsonValue &value : guests) {
			const QJsonObject guest = value.toObject();
			if (guest.value(QLatin1String("vmid")).toInt() != vmid)
				continue;
			m_kind = guest.value(QLatin1String("type")).toString();
			if (m_node.isEmpty())
				m_node = guest.value(QLatin1String("node")).toString();
			if (guest.value(QLatin1String("status")).toString() == QLatin1String("stopped")) {
				fail(tr("Guest %1 is not running").arg(vmid));
				return;
			}
		}
		if (m_kind != QLatin1String("qemu") && m_kind != QLatin1String("lxc")) {
			fail(tr("This user sees no guest %1 on the server").arg(vmid));
			return;
		}
		requestConsole();
	});
}

void ProxmoxDevice::requestConsole()
{
	setState(State::Connecting, tr("Opening the console"));
	const QString path = QStringLiteral("/nodes/%1/%2/%3").arg(m_node, m_kind, config().extra.value(QStringLiteral("vmid")).toString().trimmed());
	if (m_spiceWanted) {
		requestSpice(path);
		return;
	}
	QNetworkRequest request = apiRequest(path + (m_text ? QStringLiteral("/termproxy") : QStringLiteral("/vncproxy")));
	request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
	QNetworkReply *reply = watch(m_network->post(request, m_text ? QByteArray() : QByteArrayLiteral("websocket=1")));
	connect(reply, &QNetworkReply::finished, this, [this, reply, path] {
		if (!replyOk(reply, m_text && m_kind == QLatin1String("qemu")
				? tr("The text console could not be opened (a virtual machine needs a serial port for it)") : tr("The console could not be opened")))
			return;
		const QJsonObject data = QJsonDocument::fromJson(reply->readAll()).object().value(QLatin1String("data")).toObject();
		const QString ticket = data.value(QLatin1String("ticket")).toString();
		// The port comes as a number or as text, by version.
		const int port = data.value(QLatin1String("port")).toVariant().toInt();
		if (ticket.isEmpty() || port <= 0) {
			fail(tr("The server gave no console ticket"));
			return;
		}

		m_socket = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
		connect(m_socket, &QWebSocket::sslErrors, this, [this](const QList<QSslError> &errors) {
			if (acceptTlsErrors(errors))
				m_socket->ignoreSslErrors();
		});
		connect(m_socket, &QWebSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
			fail(tr("Console: %1").arg(m_socket->errorString()));
		});
		if (m_text) {
			const QString user = data.value(QLatin1String("user")).toString();
			connect(m_socket, &QWebSocket::connected, this, [this, user, ticket] {
				m_socket->sendBinaryMessage(user.toUtf8() + ':' + ticket.toUtf8() + '\n');
			});
			connect(m_socket, &QWebSocket::binaryMessageReceived, this, &ProxmoxDevice::terminalMessage);
			connect(m_socket, &QWebSocket::textMessageReceived, this, [this](const QString &text) { terminalMessage(text.toUtf8()); });
		} else {
			connect(m_socket, &QWebSocket::connected, this, [this, ticket] { m_rfb.start(ticket); });
			connect(m_socket, &QWebSocket::binaryMessageReceived, &m_rfb, &RfbClient::receive);
		}
		connect(m_socket, &QWebSocket::disconnected, this, [this] {
			if (state() == State::Connected || state() == State::Connecting)
				fail(tr("The server closed the console"));
		});
		const QString query = QStringLiteral("/vncwebsocket?port=%1&vncticket=%2")
								  .arg(port).arg(QString::fromLatin1(QUrl::toPercentEncoding(ticket)));
		QWebSocketHandshakeOptions options;
		options.setSubprotocols({QStringLiteral("binary")});
		m_socket->open(apiRequest(path + query, true), options);
	});
}

// The screen over SPICE: the server gives a ticket and says where its SPICE proxy is.
void ProxmoxDevice::requestSpice(const QString &path)
{
	QNetworkRequest request = apiRequest(path + QStringLiteral("/spiceproxy"));
	request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
	// The proxy is asked for under the name this device reaches the server by.
	QNetworkReply *reply = watch(m_network->post(request, "proxy=" + QUrl::toPercentEncoding(config().url.host())));
	connect(reply, &QNetworkReply::finished, this, [this, reply] {
		if (!replyOk(reply, tr("The SPICE console could not be opened (the guest's display must be SPICE, and it must be a virtual machine)")))
			return;
		const QJsonObject data = QJsonDocument::fromJson(reply->readAll()).object().value(QLatin1String("data")).toObject();
		const QUrl proxy(data.value(QLatin1String("proxy")).toString());
		SpiceEndpoint endpoint;
		endpoint.host = data.value(QLatin1String("host")).toString();
		endpoint.tlsPort = data.value(QLatin1String("tls-port")).toVariant().toInt();
		endpoint.password = data.value(QLatin1String("password")).toString();
		endpoint.proxyHost = proxy.host();
		endpoint.proxyPort = proxy.port(3128);
		// The authority's certificate comes with its line ends written out as two characters.
		endpoint.authorities = QSslCertificate::fromData(data.value(QLatin1String("ca")).toString().replace(QLatin1String("\\n"), QLatin1String("\n")).toLatin1());
		endpoint.certificateSubject = data.value(QLatin1String("host-subject")).toString();
		if (endpoint.host.isEmpty() || endpoint.tlsPort <= 0 || endpoint.proxyHost.isEmpty() || endpoint.authorities.isEmpty()) {
			fail(tr("The server gave no SPICE ticket"));
			return;
		}
		m_spice.open(endpoint);
	});
}

void ProxmoxDevice::terminalMessage(const QByteArray &bytes)
{
	if (m_textReady) {
		emit terminalOutput(bytes);
		return;
	}
	if (!bytes.startsWith("OK")) {
		fail(tr("The server refused the console ticket"));
		return;
	}
	m_textReady = true;
	m_keepAlive->start();
	setState(State::Connected);
	setTerminalSize(m_columns, m_rows);
	if (bytes.size() > 2)
		emit terminalOutput(bytes.mid(2));
}

void ProxmoxDevice::sendTerminalInput(const QByteArray &bytes)
{
	if (m_socket && m_textReady && !bytes.isEmpty())
		m_socket->sendBinaryMessage("0:" + QByteArray::number(bytes.size()) + ':' + bytes);
}

void ProxmoxDevice::setTerminalSize(int columns, int rows)
{
	m_columns = columns;
	m_rows = rows;
	if (m_socket && m_textReady)
		m_socket->sendBinaryMessage("1:" + QByteArray::number(columns) + ':' + QByteArray::number(rows) + ':');
}

void ProxmoxDevice::close()
{
	m_videoWanted = false;
	dropSocket(false);
	m_authCookie.clear();
	m_csrfToken.clear();
	setState(State::Disconnected);
}

void ProxmoxDevice::startVideo()
{
	m_videoWanted = true;
}

void ProxmoxDevice::stopVideo()
{
	m_videoWanted = false;
}

void ProxmoxDevice::sendKey(quint16 hidUsage, bool down)
{
	if (m_spiceWanted) {
		m_spice.sendKey(hidUsage, down);
		return;
	}
	m_rfb.sendKey(hidUsage, down);
}

void ProxmoxDevice::sendMouseMoveAbsolute(double x, double y)
{
	if (m_spiceWanted) {
		m_spice.sendPointerMove(x, y);
		return;
	}
	m_rfb.sendPointerMove(x, y);
}

void ProxmoxDevice::sendMouseButton(MouseButton button, bool down)
{
	if (m_spiceWanted) {
		m_spice.sendPointerButton(button, down);
		return;
	}
	m_rfb.sendPointerButton(button, down);
}

void ProxmoxDevice::sendMouseWheel(int dx, int dy)
{
	if (m_spiceWanted) {
		m_spice.sendWheel(dx, dy);
		return;
	}
	m_rfb.sendWheel(dx, dy);
}

// A QEMU console takes keys, not characters: the text goes out as the keys of a US keyboard.
// A guest with another layout gets other characters for some of them.
void ProxmoxDevice::pasteText(const QString &text)
{
	if (m_text) {
		sendTerminalInput(text.toUtf8());
		return;
	}
	if (m_spiceWanted) {
		m_spice.typeText(text);
		return;
	}
	m_rfb.typeText(text);
}

} // namespace kvmux
