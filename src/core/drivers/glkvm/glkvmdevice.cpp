// SPDX-License-Identifier: Apache-2.0
#include "core/drivers/glkvm/glkvmdevice.h"

#ifdef KVMUX_HAVE_WEBRTC
#include "core/drivers/glkvm/janusaudio.h"
#endif

#include "core/tlstrust.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSslError>
#include <QUrlQuery>
#include <QWebSocket>
#include <QWebSocketHandshakeOptions>

Q_LOGGING_CATEGORY(lcGlkvm, "kvmux.glkvm")

namespace kvmux {

namespace {

const QByteArray kHeartbeat(1, '\0');

QString buttonName(MouseButton button)
{
	switch (button) {
	case MouseButton::Left: return QStringLiteral("left");
	case MouseButton::Right: return QStringLiteral("right");
	case MouseButton::Middle: return QStringLiteral("middle");
	case MouseButton::Back: return QStringLiteral("up");
	case MouseButton::Forward: return QStringLiteral("down");
	}
	return {};
}

} // namespace

GlkvmDevice::GlkvmDevice(const DeviceConfig &config, QObject *parent)
	: Device(config, parent), m_network(new QNetworkAccessManager(this))
{
	// Sound that ended by itself is asked for again after a while, as long as it is wanted.
	m_audioRetry.setSingleShot(true);
	m_audioRetry.setInterval(5000);
	connect(&m_audioRetry, &QTimer::timeout, this, &GlkvmDevice::startAudio);
	m_heartbeat.setInterval(1000);
	connect(&m_heartbeat, &QTimer::timeout, this, [this] {
		for (QWebSocket *socket : {m_session, m_media}) {
			if (socket && socket->state() == QAbstractSocket::ConnectedState)
				socket->sendBinaryMessage(kHeartbeat);
		}
	});
}

GlkvmDevice::~GlkvmDevice()
{
	close();
}

Capabilities GlkvmDevice::capabilities() const
{
	Capabilities can = Capability::Video | Capability::Keyboard | Capability::MouseAbsolute | Capability::MouseRelative
		| Capability::PasteText | Capability::VirtualMedia | Capability::StreamSettings;
#ifdef KVMUX_HAVE_WEBRTC
	can |= Capability::Audio;
#endif
	return can;
}

// The streamer's settings that are plain numbers with limits. kvmd names the bit rate and the
// key frames after H.264; they hold for H.265 too.
void GlkvmDevice::readStreamSettings()
{
	QNetworkRequest request(apiUrl(QStringLiteral("/api/streamer")));
	request.setRawHeader("Cookie", "auth_token=" + m_token);
	request.setTransferTimeout(10000);
	QNetworkReply *reply = m_network->get(request);
	allowSelfSigned(reply);
	connect(reply, &QNetworkReply::finished, this, [this, reply] {
		reply->deleteLater();
		if (reply->error() != QNetworkReply::NoError || state() != State::Connected)
			return;
		const QJsonObject result = QJsonDocument::fromJson(reply->readAll()).object().value(QLatin1String("result")).toObject();
		const QJsonObject params = result.value(QLatin1String("params")).toObject();
		const QJsonObject limits = result.value(QLatin1String("limits")).toObject();
		const struct {
			const char *id;
			QString name, unit, hint;
		} known[] = {
			{"h264_bitrate", tr("Bit rate"), tr("kbit/s"), tr("More bits give a cleaner picture, above all while it moves, and need a faster network.")},
			// Not desired_fps: the H.264 stream sends every picture the HDMI input delivers, whatever
			// that says (measured: 60 a second at 40 and at 15).
			{"h264_gop", tr("Key frame every"), tr("pictures"), tr("A whole picture this often; the ones between hold only what changed. A recording begins with one.")},
		};
		QList<StreamSetting> settings;
		for (const auto &one : known) {
			const QString id = QLatin1String(one.id);
			const QJsonObject limit = limits.value(id).toObject();
			if (!params.contains(id) || !limit.contains(QLatin1String("max")))
				continue;
			settings.append({id, one.name, one.unit, one.hint, params.value(id).toInt(), limit.value(QLatin1String("min")).toInt(),
				limit.value(QLatin1String("max")).toInt()});
		}
		m_streamSettings = settings;
		emit streamSettingsChanged();
	});
}

void GlkvmDevice::setStreamSetting(const QString &id, int value)
{
	if (state() != State::Connected)
		return;
	for (const StreamSetting &known : std::as_const(m_streamSettings)) {
		if (known.id != id)
			continue;
		QUrl url = apiUrl(QStringLiteral("/api/streamer/set_params"));
		url.setQuery(QUrlQuery{{id, QString::number(qBound(known.minimum, value, known.maximum))}});
		QNetworkRequest request(url);
		request.setRawHeader("Cookie", "auth_token=" + m_token);
		request.setTransferTimeout(10000);
		QNetworkReply *reply = m_network->post(request, QByteArray());
		allowSelfSigned(reply);
		connect(reply, &QNetworkReply::finished, this, [this, reply, id] {
			reply->deleteLater();
			if (reply->error() != QNetworkReply::NoError)
				qCWarning(lcGlkvm).noquote() << config().name << "did not take" << id << ":" << reply->errorString();
			if (state() == State::Connected)
				readStreamSettings(); // what the device made of it
		});
		return;
	}
}

void GlkvmDevice::audioWantedChanged(bool wanted)
{
	if (wanted)
		startAudio();
	else
		stopAudio();
}

// The sound has a connection of its own, which lives only while somebody listens. Its
// troubles are not the device's: the picture and the keyboard go on without it.
void GlkvmDevice::startAudio()
{
#ifdef KVMUX_HAVE_WEBRTC
	if (m_audio || !audioWanted() || state() != State::Connected)
		return;
	auto *socket = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
	connect(socket, &QWebSocket::sslErrors, this, [this, socket](const QList<QSslError> &errors) {
		if (acceptTlsErrors(errors))
			socket->ignoreSslErrors();
	});
	QNetworkRequest request(apiUrl(QStringLiteral("/janus/ws"), true));
	request.setRawHeader("Cookie", "auth_token=" + m_token);
	QWebSocketHandshakeOptions options;
	options.setSubprotocols({QStringLiteral("janus-protocol")});
	socket->open(request, options);
	m_audio = new JanusAudio(socket, this);
	connect(m_audio, &JanusAudio::audioChunk, this, &Device::audioChunk);
	connect(m_audio, &JanusAudio::failed, this, [this](const QString &message) {
		qCInfo(lcGlkvm).noquote() << config().name << "sound:" << message;
		m_audio->deleteLater();
		m_audio = nullptr;
		if (audioWanted() && state() == State::Connected)
			m_audioRetry.start();
	});
#endif
}

void GlkvmDevice::stopAudio()
{
	m_audioRetry.stop();
#ifdef KVMUX_HAVE_WEBRTC
	delete m_audio;
#endif
	m_audio = nullptr;
}

QUrl GlkvmDevice::apiUrl(const QString &path, bool webSocket) const
{
	QUrl url = config().url;
	const bool secure = url.scheme() != QLatin1String("http");
	if (webSocket)
		url.setScheme(secure ? QStringLiteral("wss") : QStringLiteral("ws"));
	const int query = path.indexOf(QLatin1Char('?'));
	url.setPath(query < 0 ? path : path.left(query));
	url.setQuery(query < 0 ? QString() : path.mid(query + 1));
	return url;
}

void GlkvmDevice::allowSelfSigned(QNetworkReply *reply)
{
	connect(reply, &QNetworkReply::sslErrors, this, [this, reply](const QList<QSslError> &errors) {
		if (acceptTlsErrors(errors))
			reply->ignoreSslErrors();
	});
}

void GlkvmDevice::fail(const QString &message)
{
	qCWarning(lcGlkvm).noquote() << config().name << message;
	stopAudio();
	m_heartbeat.stop();
	for (QWebSocket **socket : {&m_session, &m_media}) {
		if (*socket) {
			(*socket)->disconnect(this);
			(*socket)->abort();
			(*socket)->deleteLater();
			*socket = nullptr;
		}
	}
	setState(State::Failed, message);
}

void GlkvmDevice::open()
{
	if (state() == State::Connecting || state() == State::Connected)
		return;
	clearCertificateRejection();
	setState(State::Connecting, tr("Logging in"));

	QNetworkRequest request(apiUrl(QStringLiteral("/api/auth/login")));
	request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
	request.setTransferTimeout(10000);
	QUrlQuery form;
	form.addQueryItem(QStringLiteral("user"), QString::fromUtf8(QUrl::toPercentEncoding(config().user)));
	form.addQueryItem(QStringLiteral("passwd"), QString::fromUtf8(QUrl::toPercentEncoding(config().password)));
	QNetworkReply *reply = m_network->post(request, form.query(QUrl::FullyEncoded).toUtf8());
	allowSelfSigned(reply);
	connect(reply, &QNetworkReply::finished, this, [this, reply] { onLoginFinished(reply); });
}

void GlkvmDevice::onLoginFinished(QNetworkReply *reply)
{
	reply->deleteLater();
	if (state() != State::Connecting)
		return; // closed meanwhile
	const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
	if (status == 400 || status == 401 || status == 403) { // 400: an empty password
		markLoginRefused();
		fail(tr("Wrong user name or password"));
		return;
	}
	if (reply->error() != QNetworkReply::NoError) {
		// On macOS "unreachable" for a device that is up means the person has not allowed kvmux
		// on the local network (System Settings > Privacy & Security > Local Network).
		QString message = certificateWasRejected() ? tr("The device's certificate is not trusted") : tr("Login failed: %1").arg(reply->errorString());
#ifdef Q_OS_MACOS
		if (reply->error() == QNetworkReply::HostNotFoundError || reply->error() == QNetworkReply::UnknownNetworkError
			|| reply->error() == QNetworkReply::ConnectionRefusedError)
			message += tr(". If the device is on, allow kvmux under System Settings > Privacy & Security > Local Network");
#endif
		fail(message);
		return;
	}
	const QJsonObject result = QJsonDocument::fromJson(reply->readAll()).object().value(QLatin1String("result")).toObject();
	m_token = result.value(QLatin1String("token")).toString().toUtf8();
	if (m_token.isEmpty()) {
		fail(tr("Login gave no token"));
		return;
	}

	// The compression is a setting of the device, for all its clients. Change it only when this
	// device's configuration asks for one.
	const QString wanted = config().extra.value(QStringLiteral("video")).toString().trimmed().toLower();
	const int format = wanted == QLatin1String("h264") ? 0 : wanted == QLatin1String("h265") ? 1 : -1;
	if (format < 0) {
		openSession();
		return;
	}
	QNetworkRequest request(apiUrl(QStringLiteral("/api/streamer/set_params?video_format=%1").arg(format)));
	request.setRawHeader("Cookie", "auth_token=" + m_token);
	request.setTransferTimeout(10000);
	QNetworkReply *setting = m_network->post(request, QByteArray());
	allowSelfSigned(setting);
	connect(setting, &QNetworkReply::finished, this, [this, setting, wanted] {
		setting->deleteLater();
		if (state() != State::Connecting)
			return;
		if (setting->error() != QNetworkReply::NoError)
			qCWarning(lcGlkvm).noquote() << config().name << "did not take the video format" << wanted << ":" << setting->errorString();
		openSession();
	});
}

void GlkvmDevice::openSession()
{
	setState(State::Connecting, tr("Opening the session"));
	m_session = openSocket(QStringLiteral("/api/ws?stream=1"));
	connect(m_session, &QWebSocket::connected, this, [this] {
		m_heartbeat.start();
		setState(State::Connected);
		startAudio();
		readStreamSettings();
		if (m_videoWanted)
			openMedia();
	});
	// The device tells its state here. Of that, the streamer's settings are of use: somebody
	// else may change them.
	connect(m_session, &QWebSocket::textMessageReceived, this, [this](const QString &message) {
		if (m_streamSettings.isEmpty() || !message.contains(QLatin1String("streamer")))
			return;
		const QJsonObject object = QJsonDocument::fromJson(message.toUtf8()).object();
		if (!object.value(QLatin1String("event_type")).toString().startsWith(QLatin1String("streamer")))
			return;
		const QJsonObject params = object.value(QLatin1String("event")).toObject().value(QLatin1String("params")).toObject();
		bool changed = false;
		for (StreamSetting &setting : m_streamSettings) {
			const QJsonValue value = params.value(setting.id);
			if (value.isDouble() && value.toInt() != setting.value) {
				setting.value = value.toInt();
				changed = true;
			}
		}
		if (changed)
			emit streamSettingsChanged();
	});
	connect(m_session, &QWebSocket::disconnected, this, [this] {
		if (state() == State::Connected || state() == State::Connecting)
			fail(tr("The device closed the session"));
	});
}

QWebSocket *GlkvmDevice::openSocket(const QString &path)
{
	auto *socket = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
	connect(socket, &QWebSocket::sslErrors, this, [this, socket](const QList<QSslError> &errors) {
		if (acceptTlsErrors(errors))
			socket->ignoreSslErrors();
	});
	connect(socket, &QWebSocket::errorOccurred, this, [this, socket, path](QAbstractSocket::SocketError) {
		// Read the text first: fail() deletes the sockets.
		const QString message = tr("%1: %2").arg(path.section(QLatin1Char('?'), 0, 0), socket->errorString());
		fail(message);
	});
	QNetworkRequest request(apiUrl(path, true));
	request.setRawHeader("Cookie", "auth_token=" + m_token);
	socket->open(request);
	return socket;
}

void GlkvmDevice::close()
{
	if (m_mouseRelative && !m_token.isEmpty()) {
		// The device's other users expect the usual mouse. This object may be gone before the
		// answer comes, so the request lives on its own.
		m_mouseRelative = false;
		auto *network = new QNetworkAccessManager(QCoreApplication::instance());
		QNetworkRequest request(apiUrl(QStringLiteral("/api/hid/set_params?mouse_output=usb")));
		request.setRawHeader("Cookie", "auth_token=" + m_token);
		request.setTransferTimeout(5000);
		QNetworkReply *reply = network->post(request, QByteArray());
		connect(reply, &QNetworkReply::sslErrors, reply, [reply, config = config()](const QList<QSslError> &errors) {
			QByteArray presented;
			QString details;
			if (tlsErrorsAcceptable(config, errors, &presented, &details))
				reply->ignoreSslErrors();
		});
		connect(reply, &QNetworkReply::finished, network, &QObject::deleteLater);
	}
	m_videoWanted = false;
	stopAudio();
	m_heartbeat.stop();
	for (QWebSocket **socket : {&m_session, &m_media}) {
		if (*socket) {
			(*socket)->disconnect(this);
			(*socket)->close();
			(*socket)->deleteLater();
			*socket = nullptr;
		}
	}
	m_token.clear();
	setState(State::Disconnected);
}

void GlkvmDevice::startVideo()
{
	m_videoWanted = true;
	if (state() == State::Connected && !m_media)
		openMedia();
}

void GlkvmDevice::stopVideo()
{
	m_videoWanted = false;
	if (m_media) {
		m_media->disconnect(this);
		m_media->close();
		m_media->deleteLater();
		m_media = nullptr;
	}
}

void GlkvmDevice::openMedia()
{
	m_media = openSocket(QStringLiteral("/api/media/ws"));
	connect(m_media, &QWebSocket::textMessageReceived, this, &GlkvmDevice::onMediaText);
	connect(m_media, &QWebSocket::binaryMessageReceived, this, &GlkvmDevice::onMediaBinary);
	connect(m_media, &QWebSocket::disconnected, this, [this] {
		if (m_videoWanted && state() == State::Connected)
			fail(tr("The device closed the video stream"));
	});
}

void GlkvmDevice::onMediaText(const QString &message)
{
	const QJsonObject object = QJsonDocument::fromJson(message.toUtf8()).object();
	if (object.value(QLatin1String("event_type")).toString() != QLatin1String("media"))
		return;
	// Sent at the start, and again whenever the picture changes: a new stream begins.
	const QJsonObject video = object.value(QLatin1String("event")).toObject().value(QLatin1String("video")).toObject();
	qCInfo(lcGlkvm).noquote() << config().name << "offers video" << QJsonDocument(video).toJson(QJsonDocument::Compact);
	if (!video.contains(QLatin1String("h264"))) {
		fail(tr("The device offers no H.264 stream"));
		return;
	}
	emit videoReset();
	const QJsonObject start{{QStringLiteral("event_type"), QStringLiteral("start")},
		{QStringLiteral("event"), QJsonObject{{QStringLiteral("type"), QStringLiteral("video")}, {QStringLiteral("format"), QStringLiteral("h264")}}}};
	m_media->sendTextMessage(QString::fromUtf8(QJsonDocument(start).toJson(QJsonDocument::Compact)));
}

void GlkvmDevice::onMediaBinary(const QByteArray &message)
{
	// [1, keyframe, payload...] is video; [255] answers the heartbeat.
	if (message.size() < 3 || message.at(0) != 1)
		return;
	VideoPacket packet;
	packet.keyframe = message.at(1) != 0;
	packet.data = message.mid(2);
	// A device set to H.265 still announces "h264": look at each key frame to know which it is.
	if (packet.keyframe)
		m_codec = annexBCodec(packet.data);
	packet.codec = m_codec;
	emit videoPacket(packet);
}

void GlkvmDevice::sendEvent(const QString &type, const QJsonObject &event)
{
	if (!m_session || m_session->state() != QAbstractSocket::ConnectedState)
		return;
	const QJsonObject message{{QStringLiteral("event_type"), type}, {QStringLiteral("event"), event}};
	m_session->sendTextMessage(QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)));
}

void GlkvmDevice::sendKey(quint16 hidUsage, bool down)
{
	const QString key = keyName(hidUsage);
	if (!key.isEmpty())
		sendEvent(QStringLiteral("key"), {{QStringLiteral("key"), key}, {QStringLiteral("state"), down}});
}

void GlkvmDevice::sendMouseMoveAbsolute(double x, double y)
{
	// kvmd's absolute range is a signed 16-bit square, whatever the picture's size.
	const auto scaled = [](double value) { return qBound(-32768, qRound(value * 65535.0) - 32768, 32767); };
	sendEvent(QStringLiteral("mouse_move"),
		{{QStringLiteral("to"), QJsonObject{{QStringLiteral("x"), scaled(x)}, {QStringLiteral("y"), scaled(y)}}}});
}

void GlkvmDevice::sendMouseMoveRelative(int dx, int dy)
{
	sendEvent(QStringLiteral("mouse_relative"),
		{{QStringLiteral("delta"), QJsonObject{{QStringLiteral("x"), qBound(-127, dx, 127)}, {QStringLiteral("y"), qBound(-127, dy, 127)}}}});
}

void GlkvmDevice::setMouseRelative(bool relative)
{
	if (state() != State::Connected || relative == m_mouseRelative)
		return;
	m_mouseRelative = relative;
	QNetworkRequest request(apiUrl(QStringLiteral("/api/hid/set_params?mouse_output=%1").arg(relative ? QLatin1String("usb_rel") : QLatin1String("usb"))));
	request.setRawHeader("Cookie", "auth_token=" + m_token);
	request.setTransferTimeout(10000);
	QNetworkReply *reply = m_network->post(request, QByteArray());
	allowSelfSigned(reply);
	connect(reply, &QNetworkReply::finished, this, [this, reply, relative] {
		reply->deleteLater();
		if (reply->error() != QNetworkReply::NoError) {
			qCWarning(lcGlkvm).noquote() << config().name << "did not change its mouse:" << reply->errorString();
			if (m_mouseRelative == relative)
				m_mouseRelative = !relative;
		}
	});
}

void GlkvmDevice::sendMouseButton(MouseButton button, bool down)
{
	sendEvent(QStringLiteral("mouse_button"), {{QStringLiteral("button"), buttonName(button)}, {QStringLiteral("state"), down}});
}

void GlkvmDevice::sendMouseWheel(int dx, int dy)
{
	sendEvent(QStringLiteral("mouse_wheel"),
		{{QStringLiteral("delta"), QJsonObject{{QStringLiteral("x"), qBound(-127, dx, 127)}, {QStringLiteral("y"), qBound(-127, dy, 127)}}}});
}

void GlkvmDevice::pasteText(const QString &text)
{
	if (state() != State::Connected || text.isEmpty())
		return;
	// kvmd types the text itself, as key presses, with its own keymap.
	QNetworkRequest request(apiUrl(QStringLiteral("/api/hid/print?limit=0")));
	request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("text/plain; charset=utf-8"));
	request.setRawHeader("Cookie", "auth_token=" + m_token);
	QNetworkReply *reply = m_network->post(request, text.toUtf8());
	allowSelfSigned(reply);
	connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
}

QUrl GlkvmDevice::mediaUrl(const QString &call, const QList<QPair<QString, QString>> &query) const
{
	QUrl url = apiUrl(QStringLiteral("/api/msd") + call);
	QUrlQuery items;
	for (const auto &item : query)
		items.addQueryItem(item.first, QString::fromUtf8(QUrl::toPercentEncoding(item.second)));
	if (!query.isEmpty())
		url.setQuery(items.query(QUrl::FullyEncoded), QUrl::StrictMode);
	return url;
}

void GlkvmDevice::refreshMedia()
{
	if (state() != State::Connected)
		return;
	// The state does not tell which of the two ways a model has; the model does. Asked once.
	if (m_platform.isEmpty()) {
		QUrl url = apiUrl(QStringLiteral("/api/info"));
		url.setQuery(QStringLiteral("fields=system"));
		QNetworkRequest request(url);
		request.setRawHeader("Cookie", "auth_token=" + m_token);
		request.setTransferTimeout(10000);
		QNetworkReply *reply = m_network->get(request);
		allowSelfSigned(reply);
		connect(reply, &QNetworkReply::finished, this, [this, reply] {
			reply->deleteLater();
			m_platform = QJsonDocument::fromJson(reply->readAll()).object().value(QLatin1String("result")).toObject()
				.value(QLatin1String("system")).toObject().value(QLatin1String("platform")).toObject()
				.value(QLatin1String("base")).toString();
			if (m_platform.isEmpty())
				m_platform = QStringLiteral("?");
			refreshMedia();
		});
		return;
	}
	QNetworkRequest request(mediaUrl({}));
	request.setRawHeader("Cookie", "auth_token=" + m_token);
	request.setTransferTimeout(10000);
	QNetworkReply *reply = m_network->get(request);
	allowSelfSigned(reply);
	connect(reply, &QNetworkReply::finished, this, [this, reply] {
		reply->deleteLater();
		if (reply->error() != QNetworkReply::NoError) {
			emit mediaFailed(tr("The device did not tell its virtual media: %1").arg(reply->errorString()));
			return;
		}
		const QJsonObject result = QJsonDocument::fromJson(reply->readAll()).object().value(QLatin1String("result")).toObject();
		const QJsonObject drive = result.value(QLatin1String("drive")).toObject();
		const QJsonObject storage = result.value(QLatin1String("storage")).toObject();
		m_msd.known = true;
		m_msd.available = result.value(QLatin1String("enabled")).toBool() && result.value(QLatin1String("online")).toBool();
		m_msd.busy = result.value(QLatin1String("busy")).toBool();
		// The Comet Q takes an image without complaint and shows the machine nothing: its USB
		// side has the flash drive only. Every other model gets both ways.
		m_msd.canInsert = !m_platform.contains(QLatin1String("GL-RMQ1"));
		m_msd.canShare = result.contains(QLatin1String("drive_partition"));
		m_msd.connected = drive.value(QLatin1String("connected")).toBool();
		m_msd.image = drive.value(QLatin1String("image")).toObject().value(QLatin1String("name")).toString();
		m_msd.cdrom = drive.value(QLatin1String("cdrom")).toBool(true);
		m_msd.shared = result.value(QLatin1String("drive_partition")).toObject().value(QLatin1String("connected")).toBool();
		m_msd.images.clear();
		const QJsonObject images = storage.value(QLatin1String("images")).toObject();
		for (auto it = images.begin(); it != images.end(); ++it) {
			const QJsonObject image = it.value().toObject();
			m_msd.images.append({it.key(), qint64(image.value(QLatin1String("size")).toDouble()), image.value(QLatin1String("complete")).toBool(true)});
		}
		// With the machine, the store is out of the device's reach; its list lags behind.
		if (m_msd.shared)
			m_msd.images.clear();
		// One store, or several parts of it: the first is where images go.
		const QJsonObject parts = storage.value(QLatin1String("parts")).toObject();
		const QJsonObject part = parts.isEmpty() ? storage : parts.begin().value().toObject();
		m_msd.storeSize = qint64(part.value(QLatin1String("size")).toDouble());
		m_msd.storeFree = qint64(part.value(QLatin1String("free")).toDouble());
		emit mediaChanged();
	});
}

QNetworkReply *GlkvmDevice::mediaCall(const QUrl &url, QIODevice *body, std::function<void()> then, bool get)
{
	QNetworkRequest request(url);
	request.setRawHeader("Cookie", "auth_token=" + m_token);
	QNetworkReply *reply;
	if (body) {
		request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/octet-stream"));
		reply = m_network->post(request, body); // as long as it takes
	} else {
		request.setTransferTimeout(30000);
		reply = get ? m_network->get(request) : m_network->post(request, QByteArray());
	}
	allowSelfSigned(reply);
	connect(reply, &QNetworkReply::finished, this, [this, reply, then = std::move(then)] {
		reply->deleteLater();
		if (reply->error() == QNetworkReply::NoError) {
			then();
			return;
		}
		// kvmd says why in the body: {"ok": false, "result": {"error_msg": ...}}.
		const QString why = QJsonDocument::fromJson(reply->readAll()).object().value(QLatin1String("result")).toObject()
			.value(QLatin1String("error_msg")).toString();
		const bool cancelled = reply->error() == QNetworkReply::OperationCanceledError;
		mediaDone();
		if (!cancelled)
			emit mediaFailed(why.isEmpty() ? reply->errorString() : why);
	});
	return reply;
}

void GlkvmDevice::mediaDone()
{
	m_msd.working = false;
	m_msd.uploading.clear();
	m_msd.uploadDone = m_msd.uploadTotal = 0;
	refreshMedia(); // tells the new state
	// The store's list follows a moment later (a deleted image is still listed at first).
	QTimer::singleShot(1500, this, &GlkvmDevice::refreshMedia);
}

void GlkvmDevice::mediaDisconnect(std::function<void()> then)
{
	if (m_msd.shared) {
		// The device takes a moment to have its store back; an image is not found before that.
		mediaCall(mediaUrl(QStringLiteral("/partition_disconnect")), nullptr, [this, then = std::move(then)] {
			m_msd.shared = false;
			QTimer::singleShot(2500, this, [this, then] { mediaDisconnect(then); });
		}, true);
	} else if (m_msd.connected) {
		mediaCall(mediaUrl(QStringLiteral("/set_connected"), {{QStringLiteral("connected"), QStringLiteral("0")}}), nullptr, [this, then = std::move(then)] {
			m_msd.connected = false;
			then();
		});
	} else {
		then();
	}
}

void GlkvmDevice::insertMedia(const QString &image)
{
	if (state() != State::Connected || m_msd.working || !m_msd.canInsert)
		return;
	m_msd.working = true;
	emit mediaChanged();
	// kvmd changes the drive only while the machine does not see it.
	mediaDisconnect([this, image] {
		// An .iso is a CD; any other image is a flash drive's content. Neither is written to.
		const bool cd = image.endsWith(QLatin1String(".iso"), Qt::CaseInsensitive);
		const QUrl params = mediaUrl(QStringLiteral("/set_params"), {{QStringLiteral("image"), image},
			{QStringLiteral("cdrom"), cd ? QStringLiteral("1") : QStringLiteral("0")}, {QStringLiteral("rw"), QStringLiteral("0")}});
		mediaCall(params, nullptr, [this] {
			mediaCall(mediaUrl(QStringLiteral("/set_connected"), {{QStringLiteral("connected"), QStringLiteral("1")}}), nullptr, [this] { mediaDone(); });
		});
	});
}

void GlkvmDevice::shareMediaStore()
{
	if (state() != State::Connected || m_msd.working || !m_msd.canShare || m_msd.shared)
		return;
	m_msd.working = true;
	emit mediaChanged();
	mediaDisconnect([this] {
		// The store by the name every model gives it.
		mediaCall(mediaUrl(QStringLiteral("/partition_connect"), {{QStringLiteral("path"), QStringLiteral("/dev/block/by-name/media")}}),
			nullptr, [this] { mediaDone(); }, true);
	});
}

void GlkvmDevice::ejectMedia()
{
	if (state() != State::Connected || m_msd.working)
		return;
	m_msd.working = true;
	emit mediaChanged();
	mediaDisconnect([this] { mediaDone(); });
}

void GlkvmDevice::uploadMedia(const QString &localFile)
{
	if (state() != State::Connected || m_msd.working)
		return;
	auto *file = new QFile(localFile);
	if (!file->open(QIODevice::ReadOnly)) {
		emit mediaFailed(tr("Cannot read %1: %2").arg(localFile, file->errorString()));
		delete file;
		return;
	}
	m_msd.working = true;
	m_msd.uploading = QFileInfo(localFile).fileName();
	m_msd.uploadDone = 0;
	m_msd.uploadTotal = file->size();
	emit mediaChanged();
	m_upload = mediaCall(mediaUrl(QStringLiteral("/write"), {{QStringLiteral("image"), m_msd.uploading}, {QStringLiteral("remove_incomplete"), QStringLiteral("1")}}),
		file, [this] { mediaDone(); });
	file->setParent(m_upload);
	connect(m_upload, &QNetworkReply::uploadProgress, this, [this](qint64 sent, qint64 total) {
		if (total <= 0)
			return;
		m_msd.uploadDone = sent;
		m_msd.uploadTotal = total;
		emit mediaChanged();
	});
}

void GlkvmDevice::cancelMediaUpload()
{
	if (m_upload)
		m_upload->abort();
}

void GlkvmDevice::removeMedia(const QString &image)
{
	if (state() != State::Connected || m_msd.working)
		return;
	m_msd.working = true;
	emit mediaChanged();
	mediaCall(mediaUrl(QStringLiteral("/remove"), {{QStringLiteral("image"), image}}), nullptr, [this] { mediaDone(); });
}

QString GlkvmDevice::keyName(quint16 usage)
{
	// USB HID keyboard page -> KeyboardEvent.code, from 0x28 to 0x65 in usage order.
	static const char *const named[] = {
		"Enter", "Escape", "Backspace", "Tab", "Space", "Minus", "Equal", "BracketLeft", "BracketRight", "Backslash",
		"IntlHash", "Semicolon", "Quote", "Backquote", "Comma", "Period", "Slash", "CapsLock",
		"F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12",
		"PrintScreen", "ScrollLock", "Pause", "Insert", "Home", "PageUp", "Delete", "End", "PageDown",
		"ArrowRight", "ArrowLeft", "ArrowDown", "ArrowUp", "NumLock",
		"NumpadDivide", "NumpadMultiply", "NumpadSubtract", "NumpadAdd", "NumpadEnter",
		"Numpad1", "Numpad2", "Numpad3", "Numpad4", "Numpad5", "Numpad6", "Numpad7", "Numpad8", "Numpad9", "Numpad0",
		"NumpadDecimal", "IntlBackslash", "ContextMenu",
	};
	static const char *const modifiers[] = {
		"ControlLeft", "ShiftLeft", "AltLeft", "MetaLeft", "ControlRight", "ShiftRight", "AltRight", "MetaRight",
	};
	if (usage >= 0x04 && usage <= 0x1D)
		return QStringLiteral("Key%1").arg(QChar(u'A' + (usage - 0x04)));
	if (usage >= 0x1E && usage <= 0x26)
		return QStringLiteral("Digit%1").arg(usage - 0x1E + 1);
	if (usage == 0x27)
		return QStringLiteral("Digit0");
	if (usage >= 0x28 && usage <= 0x65)
		return QLatin1String(named[usage - 0x28]);
	if (usage >= 0xE0 && usage <= 0xE7)
		return QLatin1String(modifiers[usage - 0xE0]);
	return {};
}

} // namespace kvmux
