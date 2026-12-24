// SPDX-License-Identifier: Apache-2.0
#include "core/spice/spiceclient.h"

#include "core/keymap.h"
#include "core/spice/spiceimage.h"
#include "core/spice/spiceticket.h"

#include <QLoggingCategory>
#include <QPainter>
#include <QRegion>
#include <QSslConfiguration>
#include <QSslError>
#include <QSslSocket>
#include <QtEndian>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
}

Q_LOGGING_CATEGORY(lcSpice, "kvmux.spice")

namespace kvmux {

namespace {

// Numbers of the protocol (spice-protocol's enums.h), as far as they are used here.
enum ChannelType { MainChannel = 1, DisplayChannel, InputsChannel, CursorChannel, PlaybackChannel };
constexpr quint32 kMagic = 0x51444552; // "REDQ"
constexpr quint32 kCommonCaps = 1 << 0 | 1 << 1 | 1 << 3; // choosing how to log in, SPICE's own login, short message headers
constexpr quint32 kCapMiniHeader = 1 << 3, kCapAuthSelection = 1 << 0;
constexpr qsizetype kPublicKeyBytes = 162;
// What the display channel says it can do: stream pictures of their own size, monitors, asking
// for a compression, several video codecs: MJPEG, H.264, H.265.
constexpr quint32 kDisplayCaps = 1 << 0 | 1 << 1 | 1 << 6 | 1 << 8 | 1 << 9 | 1 << 11 | 1 << 14;
constexpr quint32 kDisplayCapPrefCompression = 1 << 6;

// From the server, on every channel.
enum { MsgMigrate = 1, MsgMigrateData, MsgSetAck, MsgPing, MsgWaitForChannels, MsgDisconnecting, MsgNotify, MsgList };
// To the server, on every channel.
enum { MsgcAckSync = 1, MsgcAck, MsgcPong };

enum { MainMigrateBegin = 101, MainMigrateCancel, MainInit, MainChannelsList, MainMouseMode, MainMultiMediaTime,
	MainAgentConnected, MainAgentDisconnected, MainAgentData, MainAgentToken, MainMigrateSwitchHost };
enum { MaincAttachChannels = 104, MaincMouseModeRequest = 105 };
constexpr int kMouseModeClient = 2;

enum { DisplayMode = 101, DisplayMark, DisplayReset, DisplayCopyBits, DisplayInvalList, DisplayInvalAllPixmaps,
	DisplayInvalPalette, DisplayInvalAllPalettes,
	DisplayStreamCreate = 122, DisplayStreamData, DisplayStreamClip, DisplayStreamDestroy, DisplayStreamDestroyAll,
	DisplayDrawFill = 302, DisplayDrawOpaque, DisplayDrawCopy, DisplayDrawBlend, DisplayDrawBlackness, DisplayDrawWhiteness,
	DisplayDrawInvers, DisplayDrawRop3, DisplayDrawStroke, DisplayDrawText, DisplayDrawTransparent, DisplayDrawAlphaBlend,
	DisplaySurfaceCreate, DisplaySurfaceDestroy, DisplayStreamDataSized, DisplayMonitorsConfig, DisplayDrawComposite,
	DisplayStreamActivateReport };
enum { DisplaycInit = 101, DisplaycPreferredCompression = 103 };
constexpr int kCompressionLz = 6;

enum { ImageBitmap = 0, ImageQuic = 1, ImageLzPlt = 100, ImageLzRgb, ImageGlzRgb, ImageFromCache, ImageSurface, ImageJpeg,
	ImageFromCacheLossless, ImageZlibGlzRgb, ImageJpegAlpha, ImageLz4 };
enum { ImageCacheMe = 1, ImageCacheReplaceMe = 4 };
constexpr int kPaletteCacheMe = 1, kPaletteFromCache = 2; // of a bitmap's flags
// A raster operation, as the drawing commands describe it.
enum { RopInversSrc = 1, RopInversBrush = 2, RopInversDest = 4, RopPut = 8, RopOr = 16, RopAnd = 32, RopXor = 64,
	RopBlackness = 128, RopWhiteness = 256, RopInvers = 512, RopInversRes = 1024 };
constexpr quint32 kSurfacePrimary = 1, kSurfaceArgb = 96;

enum { InputsInit = 101, InputsKeyModifiers = 102, InputsMouseMotionAck = 111 };
enum { InputscKeyDown = 101, InputscKeyUp, InputscMouseMotion = 111, InputscMousePosition, InputscMousePress, InputscMouseRelease };
constexpr int kMotionAckBunch = 4;

enum { CursorInit = 101, CursorReset, CursorSet, CursorMove, CursorHide, CursorTrail, CursorInvalOne, CursorInvalAll };
enum { CursorFlagNone = 1, CursorFlagCacheMe = 2, CursorFlagFromCache = 4 };
enum { CursorAlpha = 0, CursorMono, CursorColor4, CursorColor8, CursorColor16, CursorColor24, CursorColor32 };

enum { PlaybackData = 101, PlaybackMode, PlaybackStart, PlaybackStop };
constexpr int kAudioRaw = 1;

// How many pixels of pictures the server may ask us to keep: 80 MB of them at most.
constexpr qint64 kImageCachePixels = 20 * 1024 * 1024;

QByteArray le16(quint16 value) { QByteArray b(2, '\0'); qToLittleEndian(value, b.data()); return b; }
QByteArray le32(quint32 value) { QByteArray b(4, '\0'); qToLittleEndian(value, b.data()); return b; }
QByteArray le64(quint64 value) { QByteArray b(8, '\0'); qToLittleEndian(value, b.data()); return b; }

QString linkError(quint32 code)
{
	switch (code) {
	case 5: return SpiceClient::tr("The server takes only encrypted connections here");
	case 6: return SpiceClient::tr("The server takes no encrypted connections here");
	case 7: return SpiceClient::tr("The server refused the password");
	case 9: return SpiceClient::tr("The server has no such channel");
	default: return SpiceClient::tr("The server refused the connection (error %1)").arg(code);
	}
}

} // namespace

// One connection of the session.
struct SpiceClient::Channel {
	enum class State { Connecting, Proxy, Tls, LinkHeader, LinkReply, AuthResult, Open };
	int type = 0;
	QSslSocket *socket = nullptr;
	State state = State::Connecting;
	QByteArray buffer;
	qsizetype position = 0;
	quint32 linkSize = 0;
	bool miniHeader = true;
	quint32 serverCaps = 0; // the channel's own
	quint32 ackWindow = 0, ackCount = 0;
	quint64 serial = 0;

	qsizetype available() const { return buffer.size() - position; }
	const uchar *at() const { return reinterpret_cast<const uchar *>(buffer.constData()) + position; }
};

// Reads a message: numbers with the lowest byte first. Reading past the end gives zeros and
// clears ok, which every handler checks before it uses what it read.
struct SpiceClient::Reader {
	const uchar *data;
	qsizetype size;
	qsizetype at = 0;
	bool ok = true;

	bool need(qsizetype count)
	{
		if (count >= 0 && at >= 0 && size - at >= count)
			return true;
		ok = false;
		return false;
	}
	quint8 u8() { return need(1) ? data[at++] : 0; }
	quint16 u16() { if (!need(2)) return 0; const quint16 v = qFromLittleEndian<quint16>(data + at); at += 2; return v; }
	quint32 u32() { if (!need(4)) return 0; const quint32 v = qFromLittleEndian<quint32>(data + at); at += 4; return v; }
	quint64 u64() { if (!need(8)) return 0; const quint64 v = qFromLittleEndian<quint64>(data + at); at += 8; return v; }
	qint32 i32() { return qint32(u32()); }
	qint16 i16() { return qint16(u16()); }
	void skip(qsizetype count) { if (need(count)) at += count; }
	const uchar *bytes(qsizetype count)
	{
		if (!need(count))
			return nullptr;
		const uchar *start = data + at;
		at += count;
		return start;
	}
	QRect rect() // top, left, bottom, right
	{
		const int top = i32(), left = i32(), bottom = i32(), right = i32();
		return QRect(left, top, right - left, bottom - top);
	}
	QPoint point() { const int x = i32(); const int y = i32(); return QPoint(x, y); }
	Reader atOffset(quint32 offset) const
	{
		Reader other{data, size};
		other.at = offset;
		other.ok = offset < quint64(size);
		return other;
	}
};

// What every drawing command starts with: where it draws.
struct SpiceClient::Base {
	quint32 surface = 0;
	QRect box;
	bool clipped = false;
	QRegion clip;
};

// A video stream's decoder: compressed pictures in, images out.
struct SpiceClient::VideoStream {
	quint32 surface = 0;
	QRect place;
	bool topDown = true;
	bool clipped = false;
	QRegion clip;
	AVCodecContext *context = nullptr;
	AVPacket *packet = nullptr;
	AVFrame *picture = nullptr;
	SwsContext *converter = nullptr;

	explicit VideoStream(int codecType)
	{
		const AVCodecID id = codecType == 1 ? AV_CODEC_ID_MJPEG : codecType == 3 ? AV_CODEC_ID_H264 : codecType == 5 ? AV_CODEC_ID_HEVC : AV_CODEC_ID_NONE;
		const AVCodec *codec = id == AV_CODEC_ID_NONE ? nullptr : avcodec_find_decoder(id);
		if (!codec)
			return;
		context = avcodec_alloc_context3(codec);
		context->flags |= AV_CODEC_FLAG_LOW_DELAY;
		context->thread_type = FF_THREAD_SLICE;
		context->thread_count = 0;
		if (avcodec_open2(context, codec, nullptr) < 0) {
			avcodec_free_context(&context);
			return;
		}
		packet = av_packet_alloc();
		picture = av_frame_alloc();
	}
	~VideoStream()
	{
		sws_freeContext(converter);
		av_frame_free(&picture);
		av_packet_free(&packet);
		avcodec_free_context(&context);
	}
	VideoStream(const VideoStream &) = delete;
	VideoStream &operator=(const VideoStream &) = delete;

	QImage decode(const QByteArray &data)
	{
		if (!context || av_new_packet(packet, int(data.size())) < 0)
			return {};
		memcpy(packet->data, data.constData(), size_t(data.size()));
		const int sent = avcodec_send_packet(context, packet);
		av_packet_unref(packet);
		if (sent < 0 && sent != AVERROR(EAGAIN))
			return {};
		bool got = false;
		while (avcodec_receive_frame(context, picture) >= 0)
			got = true; // the last one is the newest
		if (!got || picture->width <= 0 || picture->height <= 0)
			return {};
		converter = sws_getCachedContext(converter, picture->width, picture->height, AVPixelFormat(picture->format),
			picture->width, picture->height, AV_PIX_FMT_BGRA, SWS_POINT, nullptr, nullptr, nullptr);
		if (!converter)
			return {};
		const bool jpeg = context->codec_id == AV_CODEC_ID_MJPEG;
		const bool hd = picture->colorspace == AVCOL_SPC_BT709 || (!jpeg && picture->colorspace == AVCOL_SPC_UNSPECIFIED && picture->height >= 720);
		const int *rules = sws_getCoefficients(hd ? SWS_CS_ITU709 : SWS_CS_ITU601);
		const bool full = jpeg || picture->color_range == AVCOL_RANGE_JPEG;
		sws_setColorspaceDetails(converter, rules, full ? 1 : 0, rules, 1, 0, 1 << 16, 1 << 16);
		QImage image(picture->width, picture->height, QImage::Format_RGB32);
		uint8_t *planes[4] = {image.bits(), nullptr, nullptr, nullptr};
		int strides[4] = {int(image.bytesPerLine()), 0, 0, 0};
		sws_scale(converter, picture->data, picture->linesize, 0, picture->height, planes, strides);
		return image;
	}
};

SpiceClient::SpiceClient(QObject *parent)
	: QObject(parent)
{
	// Many drawing commands make one picture: it is shown when a few milliseconds have passed
	// since the first of them.
	m_frameTimer.setSingleShot(true);
	m_frameTimer.setInterval(4);
	connect(&m_frameTimer, &QTimer::timeout, this, &SpiceClient::showFrame);
	m_typeTimer.setInterval(4);
	connect(&m_typeTimer, &QTimer::timeout, this, &SpiceClient::typeNext);
}

SpiceClient::~SpiceClient()
{
	close();
}

QSize SpiceClient::size() const
{
	if (!m_hasPrimary)
		return {};
	return m_head.isEmpty() ? m_surfaces.value(m_primary).size() : m_head.size();
}

void SpiceClient::open(const SpiceEndpoint &endpoint)
{
	close();
	m_endpoint = endpoint;
	m_failed = false;
	m_loginRefused = false;
	m_main = startChannel(MainChannel);
}

void SpiceClient::close()
{
	stopTyping();
	m_frameTimer.stop();
	const QList<Channel *> channels = m_channels;
	for (Channel *channel : channels)
		dropChannel(channel);
	m_ready = false;
	m_sessionId = 0;
	m_mouseClient = false;
	m_surfaces.clear();
	m_hasPrimary = false;
	m_head = QRect();
	m_images.clear();
	m_palettes.clear();
	m_streams.clear();
	m_cursors.clear();
	m_cursorShape = QImage();
	m_cursorVisible = false;
	m_buttons = 0;
	m_motionsOut = 0;
	m_pointerHeld = false;
}

void SpiceClient::fail(const QString &message)
{
	if (m_failed)
		return;
	m_failed = true;
	qCWarning(lcSpice).noquote() << message;
	const bool refused = m_loginRefused;
	close();
	m_loginRefused = refused;
	m_failed = true;
	emit failed(message);
}

SpiceClient::Channel *SpiceClient::startChannel(int type)
{
	auto *channel = new Channel;
	channel->type = type;
	channel->socket = new QSslSocket(this);
	QSslSocket *socket = channel->socket;
	socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
	socket->setPeerVerifyName(m_endpoint.host);
	if (!m_endpoint.authorities.isEmpty()) {
		QSslConfiguration configuration = socket->sslConfiguration();
		configuration.setCaCertificates(m_endpoint.authorities);
		socket->setSslConfiguration(configuration);
	}
	m_channels.append(channel);
	connect(socket, &QSslSocket::connected, this, [this, channel] { channelConnected(channel); });
	connect(socket, &QSslSocket::encrypted, this, [this, channel] { channelEncrypted(channel); });
	connect(socket, &QSslSocket::readyRead, this, [this, channel] { channelData(channel); });
	connect(socket, &QSslSocket::sslErrors, this, [this, channel](const QList<QSslError> &errors) {
		// A server behind a proxy is not named by the address we asked for: its certificate
		// must come from the authority we were given, and name the subject we were given.
		bool accepted = false;
		if (!m_endpoint.certificateSubject.isEmpty()) {
			accepted = true;
			for (const QSslError &error : errors)
				accepted = accepted && error.error() == QSslError::HostNameMismatch;
			QString name;
			const QStringList parts = m_endpoint.certificateSubject.split(QLatin1Char(','));
			for (const QString &part : parts) {
				if (part.trimmed().startsWith(QLatin1String("CN=")))
					name = part.trimmed().mid(3);
			}
			accepted = accepted && !name.isEmpty()
				&& channel->socket->peerCertificate().subjectInfo(QSslCertificate::CommonName).contains(name);
		}
		if (!accepted && m_tlsCheck)
			accepted = m_tlsCheck(errors);
		if (accepted)
			channel->socket->ignoreSslErrors();
	});
	connect(socket, &QSslSocket::errorOccurred, this, [this, channel](QAbstractSocket::SocketError error) {
		if (error == QAbstractSocket::ConnectionRefusedError)
			channelLost(channel, tr("Nothing answers there; is SPICE switched on for this machine, and on this port?"));
		else if (error == QAbstractSocket::RemoteHostClosedError)
			channelLost(channel, tr("The server closed the connection"));
		else
			channelLost(channel, channel->socket->errorString());
	});
	const bool encrypted = m_endpoint.tlsPort > 0;
	if (!m_endpoint.proxyHost.isEmpty())
		socket->connectToHost(m_endpoint.proxyHost, quint16(m_endpoint.proxyPort));
	else
		socket->connectToHost(m_endpoint.host, quint16(encrypted ? m_endpoint.tlsPort : m_endpoint.port));
	return channel;
}

void SpiceClient::dropChannel(Channel *channel)
{
	if (!m_channels.removeOne(channel))
		return;
	for (Channel **slot : {&m_main, &m_display, &m_inputs, &m_cursorChannel, &m_playback}) {
		if (*slot == channel)
			*slot = nullptr;
	}
	channel->socket->disconnect(this);
	channel->socket->abort();
	channel->socket->deleteLater();
	delete channel;
}

void SpiceClient::channelLost(Channel *channel, const QString &why)
{
	if (!m_channels.contains(channel))
		return;
	// The pointer's shape and the sound can be missed; the rest cannot.
	if (channel->type == CursorChannel || channel->type == PlaybackChannel) {
		qCWarning(lcSpice).noquote() << "channel" << channel->type << "lost:" << why;
		dropChannel(channel);
		return;
	}
	fail(why);
}

void SpiceClient::channelConnected(Channel *channel)
{
	const int port = m_endpoint.tlsPort > 0 ? m_endpoint.tlsPort : m_endpoint.port;
	if (!m_endpoint.proxyHost.isEmpty()) {
		channel->state = Channel::State::Proxy;
		// Named twice: Proxmox VE's proxy reads the Host line, others the first.
		const QString where = QStringLiteral("%1:%2").arg(m_endpoint.host).arg(port);
		channel->socket->write(QStringLiteral("CONNECT %1 HTTP/1.0\r\nHost: %1\r\n\r\n").arg(where).toUtf8());
	} else if (m_endpoint.tlsPort > 0) {
		channel->state = Channel::State::Tls;
		channel->socket->startClientEncryption();
	} else {
		sendLink(channel);
	}
}

void SpiceClient::channelEncrypted(Channel *channel)
{
	if (channel->state == Channel::State::Tls)
		sendLink(channel);
}

// The first message of a connection: which session and channel it is, and what we can do.
void SpiceClient::sendLink(Channel *channel)
{
	const quint32 channelCaps = channel->type == DisplayChannel ? kDisplayCaps : 0;
	QByteArray body;
	body.append(le32(channel->type == MainChannel ? 0 : m_sessionId));
	body.append(char(channel->type)).append(char(0)); // the channel's kind, and the first of its kind
	body.append(le32(1)).append(le32(1)).append(le32(18)); // one word of each kind of capabilities, after these 18 bytes
	body.append(le32(kCommonCaps)).append(le32(channelCaps));
	QByteArray message = le32(kMagic) + le32(2) + le32(2) + le32(quint32(body.size()));
	channel->state = Channel::State::LinkHeader;
	channel->socket->write(message + body);
}

void SpiceClient::channelData(Channel *channel)
{
	channel->buffer.append(channel->socket->readAll());
	while (m_channels.contains(channel) && channelStep(channel)) {
	}
	if (!m_channels.contains(channel))
		return;
	if (channel->position > 0) {
		channel->buffer.remove(0, channel->position);
		channel->position = 0;
	}
}

// Takes one thing from the channel's buffer. False: more bytes are needed, or the channel is gone.
bool SpiceClient::channelStep(Channel *channel)
{
	switch (channel->state) {
	case Channel::State::Connecting:
	case Channel::State::Tls:
		return false;
	case Channel::State::Proxy: {
		const qsizetype end = channel->buffer.indexOf("\r\n\r\n", channel->position);
		if (end < 0)
			return false;
		const QByteArray status = channel->buffer.mid(channel->position, channel->buffer.indexOf('\r', channel->position) - channel->position);
		channel->position = end + 4;
		const QList<QByteArray> words = status.split(' ');
		if (words.size() < 2 || words.at(1) != "200") {
			if (words.size() >= 2 && (words.at(1) == "401" || words.at(1) == "403"))
				m_loginRefused = true;
			channelLost(channel, tr("The proxy did not open the connection: %1").arg(QString::fromLatin1(status)));
			return false;
		}
		if (m_endpoint.tlsPort > 0) {
			channel->state = Channel::State::Tls;
			channel->socket->startClientEncryption();
			return false;
		}
		sendLink(channel);
		return true;
	}
	case Channel::State::LinkHeader: {
		if (channel->available() < 16)
			return false;
		const uchar *header = channel->at();
		const quint32 magic = qFromLittleEndian<quint32>(header), major = qFromLittleEndian<quint32>(header + 4);
		channel->linkSize = qFromLittleEndian<quint32>(header + 12);
		channel->position += 16;
		if (magic != kMagic || major != 2 || channel->linkSize < 4 || channel->linkSize > 4096) {
			channelLost(channel, tr("This is not a SPICE server of version 2"));
			return false;
		}
		channel->state = Channel::State::LinkReply;
		return true;
	}
	case Channel::State::LinkReply: {
		if (channel->available() < qsizetype(channel->linkSize))
			return false;
		Reader in{channel->at(), qsizetype(channel->linkSize)};
		channel->position += channel->linkSize;
		const quint32 error = in.u32();
		if (error != 0) {
			if (error == 7)
				m_loginRefused = true;
			channelLost(channel, linkError(error));
			return false;
		}
		const uchar *key = in.bytes(kPublicKeyBytes);
		const quint32 commonCount = in.u32(), channelCount = in.u32(), capsOffset = in.u32();
		Reader caps = in.atOffset(capsOffset);
		const quint32 common = commonCount > 0 ? caps.u32() : 0;
		caps.skip(commonCount > 1 ? qsizetype(commonCount - 1) * 4 : 0);
		channel->serverCaps = channelCount > 0 ? caps.u32() : 0;
		if (!in.ok || !key) {
			channelLost(channel, tr("The server's first answer is not what it should be"));
			return false;
		}
		channel->miniHeader = (common & kCapMiniHeader) != 0;
		const QByteArray ticket = spiceEncryptTicket(QByteArray(reinterpret_cast<const char *>(key), kPublicKeyBytes), m_endpoint.password.toUtf8());
		if (ticket.isEmpty()) {
			channelLost(channel, tr("The password cannot be sent: it is too long, or the server's key is not readable"));
			return false;
		}
		QByteArray answer;
		if (common & kCapAuthSelection)
			answer.append(le32(1)); // SPICE's own login
		answer.append(ticket);
		channel->state = Channel::State::AuthResult;
		channel->socket->write(answer);
		return true;
	}
	case Channel::State::AuthResult: {
		if (channel->available() < 4)
			return false;
		const quint32 result = qFromLittleEndian<quint32>(channel->at());
		channel->position += 4;
		if (result != 0) {
			m_loginRefused = true;
			channelLost(channel, tr("The server refused the password"));
			return false;
		}
		channel->state = Channel::State::Open;
		channelOpened(channel);
		return true;
	}
	case Channel::State::Open: {
		const qsizetype headerSize = channel->miniHeader ? 6 : 18;
		if (channel->available() < headerSize)
			return false;
		const uchar *header = channel->at() + (channel->miniHeader ? 0 : 8);
		const quint16 type = qFromLittleEndian<quint16>(header);
		const quint32 size = qFromLittleEndian<quint32>(header + 2);
		if (size > 256u * 1024 * 1024) {
			channelLost(channel, tr("The server sent a message of impossible size"));
			return false;
		}
		if (channel->available() < headerSize + qsizetype(size))
			return false;
		const QByteArray body = QByteArray::fromRawData(channel->buffer.constData() + channel->position + headerSize, qsizetype(size));
		channel->position += headerSize + qsizetype(size);
		// The server counts on hearing how far we are, every so many messages.
		if (channel->ackWindow > 0 && ++channel->ackCount >= channel->ackWindow) {
			channel->ackCount = 0;
			send(channel, MsgcAck);
		}
		handleMessage(channel, type, body);
		return true;
	}
	}
	return false;
}

void SpiceClient::send(Channel *channel, quint16 type, const QByteArray &body)
{
	if (!channel || channel->state != Channel::State::Open)
		return;
	QByteArray message;
	if (!channel->miniHeader)
		message.append(le64(++channel->serial));
	message.append(le16(type)).append(le32(quint32(body.size())));
	if (!channel->miniHeader)
		message.append(le32(0));
	channel->socket->write(message + body);
}

void SpiceClient::channelOpened(Channel *channel)
{
	qCDebug(lcSpice) << "channel" << channel->type << "open, short headers:" << channel->miniHeader << "caps:" << Qt::hex << channel->serverCaps;
	if (channel->type == DisplayChannel) {
		// LZ is the compression this client reads; a server that cannot be told sends what it likes.
		if (channel->serverCaps & kDisplayCapPrefCompression)
			send(channel, DisplaycPreferredCompression, QByteArray(1, char(kCompressionLz)));
		else
			qCWarning(lcSpice) << "the server cannot be asked for a compression; some pictures may be missing";
		// Which picture cache is ours and how large, and no dictionary for GLZ.
		send(channel, DisplaycInit, QByteArray(1, char(1)) + le64(quint64(kImageCachePixels)) + QByteArray(1, char(1)) + le32(0));
	}
}

void SpiceClient::handleMessage(Channel *channel, quint16 type, const QByteArray &body)
{
	Reader in{reinterpret_cast<const uchar *>(body.constData()), body.size()};
	switch (type) {
	case MsgSetAck: {
		const quint32 generation = in.u32();
		channel->ackWindow = in.u32();
		channel->ackCount = 0;
		send(channel, MsgcAckSync, le32(generation));
		return;
	}
	case MsgPing: {
		const quint32 id = in.u32();
		const quint64 time = in.u64();
		send(channel, MsgcPong, le32(id) + le64(time));
		return;
	}
	case MsgNotify: {
		in.skip(8 + 4 + 4 + 4);
		const quint32 length = in.u32();
		const uchar *text = in.bytes(length);
		if (text)
			qCInfo(lcSpice).noquote() << "the server says:" << QString::fromUtf8(reinterpret_cast<const char *>(text), length);
		return;
	}
	case MsgMigrate:
	case MsgMigrateData:
	case MsgWaitForChannels:
	case MsgList:
		return;
	case MsgDisconnecting:
		channelLost(channel, tr("The server ended the session"));
		return;
	default:
		break;
	}
	switch (channel->type) {
	case MainChannel: handleMain(type, in); break;
	case DisplayChannel: handleDisplay(type, in); break;
	case InputsChannel: handleInputs(type, in); break;
	case CursorChannel: handleCursor(type, in); break;
	case PlaybackChannel: handlePlayback(type, in); break;
	}
}

void SpiceClient::handleMain(quint16 type, Reader &in)
{
	switch (type) {
	case MainInit: {
		m_sessionId = in.u32();
		in.u32(); // a hint: how many display channels
		const quint32 supported = in.u32(), current = in.u32();
		m_mouseClient = current == kMouseModeClient;
		send(m_main, MaincAttachChannels);
		if ((supported & kMouseModeClient) && !m_mouseClient)
			send(m_main, MaincMouseModeRequest, le16(kMouseModeClient));
		break;
	}
	case MainMouseMode: {
		const quint16 supported = in.u16(), current = in.u16();
		const bool client = current == kMouseModeClient;
		if (!client && (supported & kMouseModeClient))
			send(m_main, MaincMouseModeRequest, le16(kMouseModeClient)); // a tablet came: ask again
		if (client != m_mouseClient) {
			m_mouseClient = client;
			qCDebug(lcSpice) << "the pointer is now" << (client ? "placed by us" : "moved by the machine");
			// The pointer is in the picture for a machine that moves it itself, and ours otherwise.
			if (client)
				emit cursor(m_cursorVisible ? m_cursorShape : QImage(1, 1, QImage::Format_ARGB32_Premultiplied), m_cursorHot);
			else
				emit cursor(QImage(), {});
			touched(m_primary);
		}
		break;
	}
	case MainChannelsList: {
		const quint32 count = in.u32();
		bool display = false, inputs = false, pointer = false, playback = false;
		for (quint32 i = 0; i < count && in.ok; ++i) {
			const int kind = in.u8(), id = in.u8();
			if (id != 0)
				continue;
			display = display || kind == DisplayChannel;
			inputs = inputs || kind == InputsChannel;
			pointer = pointer || kind == CursorChannel;
			playback = playback || kind == PlaybackChannel;
		}
		if (!display || !inputs) {
			fail(tr("The machine has no SPICE screen"));
			return;
		}
		if (!m_display)
			m_display = startChannel(DisplayChannel);
		if (!m_inputs)
			m_inputs = startChannel(InputsChannel);
		if (pointer && !m_cursorChannel)
			m_cursorChannel = startChannel(CursorChannel);
		if (playback && !m_playback)
			m_playback = startChannel(PlaybackChannel);
		break;
	}
	case MainMigrateBegin:
	case MainMigrateSwitchHost:
		fail(tr("The machine is moving to another host"));
		break;
	default:
		break;
	}
}

void SpiceClient::handleInputs(quint16 type, Reader &)
{
	if (type != InputsMouseMotionAck)
		return;
	m_motionsOut = qMax(0, m_motionsOut - kMotionAckBunch);
	if (m_pointerHeld) {
		m_pointerHeld = false;
		sendPointerPosition();
	}
}

void SpiceClient::handlePlayback(quint16 type, Reader &in)
{
	switch (type) {
	case PlaybackMode:
		in.u32();
		m_audioMode = in.u16();
		break;
	case PlaybackStart:
		m_audioChannels = int(in.u32());
		in.u16(); // the format: 16-bit samples, the only one there is
		m_audioRate = int(in.u32());
		break;
	case PlaybackData: {
		in.u32(); // the time
		if (m_audioMode != kAudioRaw || m_audioChannels < 1 || m_audioChannels > 8 || m_audioRate < 8000)
			break;
		const qsizetype frames = (in.size - in.at) / (2 * m_audioChannels);
		const auto *samples = reinterpret_cast<const qint16 *>(in.data + in.at);
		if (frames <= 0)
			break;
		AudioChunk chunk;
		if (m_audioChannels == kAudioChannels && m_audioRate == kAudioRate) {
			chunk.samples = QByteArray(reinterpret_cast<const char *>(samples), frames * kAudioFrameBytes);
		} else {
			// Another rate or count of channels: the nearest sample of the first two channels.
			const qsizetype out = frames * kAudioRate / m_audioRate;
			chunk.samples.resize(out * kAudioFrameBytes);
			auto *to = reinterpret_cast<qint16 *>(chunk.samples.data());
			for (qsizetype i = 0; i < out; ++i) {
				const qsizetype from = qMin(frames - 1, i * m_audioRate / kAudioRate);
				to[2 * i] = samples[from * m_audioChannels];
				to[2 * i + 1] = samples[from * m_audioChannels + (m_audioChannels > 1 ? 1 : 0)];
			}
		}
		emit audio(chunk);
		break;
	}
	default:
		break;
	}
}

// ---- The display ----

void SpiceClient::passedOver(const char *what)
{
	if (m_passedOver.contains(what))
		return;
	m_passedOver.append(what);
	qCWarning(lcSpice) << "not drawn, this client has no" << what;
}

QRegion SpiceClient::readClip(Reader &in, bool *clipped)
{
	QRegion region;
	*clipped = in.u8() == 1;
	if (*clipped) {
		const quint32 count = in.u32();
		for (quint32 i = 0; i < count && in.ok; ++i)
			region += in.rect();
	}
	return region;
}

bool SpiceClient::readBase(Reader &in, Base *base)
{
	base->surface = in.u32();
	base->box = in.rect();
	base->clip = readClip(in, &base->clipped);
	return in.ok;
}

// A brush: the colour to fill with. False: it is a pattern, or none.
bool SpiceClient::readBrush(Reader &in, quint32 *colour)
{
	const int type = in.u8();
	if (type == 1) {
		*colour = in.u32();
		return true;
	}
	if (type == 2)
		in.skip(4 + 8); // a pattern: its picture and where it starts
	return false;
}

QImage *SpiceClient::target(const Base &base)
{
	const auto found = m_surfaces.find(base.surface);
	return found == m_surfaces.end() ? nullptr : &found.value();
}

// The picture a drawing command names, by its place in the message. A null image: there is
// none, or it is of a kind this client does not read.
QImage SpiceClient::readImage(Reader &message, quint32 offset)
{
	if (offset == 0)
		return {};
	Reader in = message.atOffset(offset);
	const quint64 id = in.u64();
	const int type = in.u8(), flags = in.u8();
	const int width = int(in.u32()), height = int(in.u32());
	if (!in.ok)
		return {};
	const auto palette = [&](int paletteFlags) {
		QList<quint32> colours;
		if (paletteFlags & kPaletteFromCache)
			return m_palettes.value(in.u64());
		const quint32 at = in.u32();
		if (at == 0)
			return colours;
		Reader table = message.atOffset(at);
		const quint64 unique = table.u64();
		const int count = table.u16();
		for (int i = 0; i < count && table.ok; ++i)
			colours.append(table.u32() & 0xffffff);
		if (paletteFlags & kPaletteCacheMe)
			m_palettes.insert(unique, colours);
		return colours;
	};
	QImage image;
	switch (type) {
	case ImageBitmap: {
		const int format = in.u8(), bitmapFlags = in.u8();
		const int x = int(in.u32()), y = int(in.u32()), stride = int(in.u32());
		const QList<quint32> colours = palette(bitmapFlags);
		const qsizetype size = y > 0 && stride > 0 ? qsizetype(y) * stride : 0;
		const uchar *data = in.bytes(size);
		if (data)
			image = spiceBitmap(format, bitmapFlags, x, y, stride, data, size, colours);
		break;
	}
	case ImageLzRgb: {
		const quint32 size = in.u32();
		if (const uchar *data = in.bytes(size))
			image = spiceLzImage(data, size, {});
		break;
	}
	case ImageLzPlt: {
		const int paletteFlags = in.u8();
		const quint32 size = in.u32();
		const QList<quint32> colours = palette(paletteFlags);
		if (const uchar *data = in.bytes(size))
			image = spiceLzImage(data, size, colours);
		break;
	}
	case ImageJpeg: {
		const quint32 size = in.u32();
		if (const uchar *data = in.bytes(size))
			image = QImage::fromData(data, int(size), "JPG").convertToFormat(QImage::Format_RGB32);
		break;
	}
	case ImageJpegAlpha: {
		in.u8();
		const quint32 jpegSize = in.u32(), size = in.u32();
		const uchar *data = in.bytes(size);
		if (data && jpegSize <= size) {
			image = QImage::fromData(data, int(jpegSize), "JPG").convertToFormat(QImage::Format_RGB32);
			if (!image.isNull() && !spiceLzAlpha(data + jpegSize, size - jpegSize, &image))
				image = QImage();
		}
		break;
	}
	case ImageFromCache:
	case ImageFromCacheLossless:
		image = m_images.value(id);
		if (image.isNull())
			qCWarning(lcSpice) << "a picture the server counts on is not kept here:" << id;
		return image;
	case ImageSurface:
		return m_surfaces.value(in.u32());
	case ImageQuic: passedOver("QUIC pictures"); return {};
	case ImageGlzRgb:
	case ImageZlibGlzRgb: passedOver("GLZ pictures"); return {};
	case ImageLz4: passedOver("LZ4 pictures"); return {};
	default: passedOver("pictures of an unknown kind"); return {};
	}
	if (image.isNull()) {
		qCWarning(lcSpice) << "a picture of kind" << type << width << "x" << height << "could not be read";
		return {};
	}
	if (flags & (ImageCacheMe | ImageCacheReplaceMe))
		m_images.insert(id, image);
	return image;
}

void SpiceClient::drawImage(const Base &base, const QImage &image, const QRect &source, int rop, bool smooth, qreal opacity)
{
	QImage *to = target(base);
	if (!to || image.isNull())
		return;
	QPainter painter(to);
	if (base.clipped)
		painter.setClipRegion(base.clip);
	QImage inverted;
	if (rop & RopInversSrc) {
		inverted = image;
		inverted.invertPixels();
	}
	if (opacity < 1 || rop == 0) {
		painter.setOpacity(opacity); // a blend: over what is there
	} else if (rop & RopOr) {
		painter.setCompositionMode(QPainter::RasterOp_SourceOrDestination);
	} else if (rop & RopAnd) {
		painter.setCompositionMode(QPainter::RasterOp_SourceAndDestination);
	} else if (rop & RopXor) {
		painter.setCompositionMode(QPainter::RasterOp_SourceXorDestination);
	} else {
		painter.setCompositionMode(QPainter::CompositionMode_Source);
	}
	painter.setRenderHint(QPainter::SmoothPixmapTransform, smooth && source.size() != base.box.size());
	painter.drawImage(base.box, inverted.isNull() ? image : inverted, source);
	painter.end();
	touched(base.surface);
}

void SpiceClient::fillBox(const Base &base, quint32 colour, int rop)
{
	QImage *to = target(base);
	if (!to)
		return;
	QPainter painter(to);
	if (base.clipped)
		painter.setClipRegion(base.clip);
	QColor fill = QColor::fromRgb(colour | 0xff000000);
	if (rop & RopBlackness) {
		fill = Qt::black;
	} else if (rop & RopWhiteness) {
		fill = Qt::white;
	} else if (rop & RopInvers) {
		painter.setCompositionMode(QPainter::RasterOp_NotDestination);
	} else {
		if (rop & RopInversBrush)
			fill = QColor::fromRgb(~colour | 0xff000000);
		painter.setCompositionMode(rop & RopOr ? QPainter::RasterOp_SourceOrDestination : rop & RopAnd ? QPainter::RasterOp_SourceAndDestination
			: rop & RopXor ? QPainter::RasterOp_SourceXorDestination : QPainter::CompositionMode_Source);
	}
	painter.fillRect(base.box, fill);
	painter.end();
	touched(base.surface);
}

void SpiceClient::touched(quint32 surface)
{
	if (m_hasPrimary && surface == m_primary && !m_frameTimer.isActive())
		m_frameTimer.start();
}

void SpiceClient::showFrame()
{
	if (!m_hasPrimary)
		return;
	QImage image = m_surfaces.value(m_primary);
	if (image.isNull())
		return;
	if (!m_head.isEmpty() && m_head != image.rect())
		image = image.copy(m_head);
	// A machine that moves the pointer itself tells where it is: it is drawn into the picture.
	if (!m_mouseClient && m_cursorVisible && !m_cursorShape.isNull()) {
		QPainter painter(&image);
		painter.drawImage(m_cursorAt - m_cursorHot - m_head.topLeft(), m_cursorShape);
	}
	emit frame(image);
}

void SpiceClient::showStream(quint32 id, const QByteArray &data, const QRect *place)
{
	const std::shared_ptr<VideoStream> stream = m_streams.value(id);
	if (!stream)
		return;
	QImage image = stream->decode(data);
	if (image.isNull())
		return;
	if (!stream->topDown)
		image = std::move(image).flipped(Qt::Vertical);
	Base base;
	base.surface = stream->surface;
	base.box = place ? *place : stream->place;
	base.clipped = stream->clipped;
	base.clip = stream->clip;
	drawImage(base, image, image.rect(), RopPut, true);
}

void SpiceClient::handleDisplay(quint16 type, Reader &in)
{
	Base base;
	switch (type) {
	case DisplaySurfaceCreate: {
		const quint32 id = in.u32(), width = in.u32(), height = in.u32(), format = in.u32(), flags = in.u32();
		if (!in.ok || width == 0 || height == 0 || width > 16384 || height > 16384)
			break;
		QImage surface(int(width), int(height), format == kSurfaceArgb ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32);
		if (surface.isNull())
			break;
		surface.fill(format == kSurfaceArgb ? Qt::transparent : Qt::black);
		m_surfaces.insert(id, surface);
		if (flags & kSurfacePrimary) {
			m_primary = id;
			m_hasPrimary = true;
			m_head = QRect();
			qCDebug(lcSpice) << "screen" << width << "x" << height;
			if (!m_ready) {
				m_ready = true;
				emit ready();
			}
			touched(id);
		}
		break;
	}
	case DisplaySurfaceDestroy: {
		const quint32 id = in.u32();
		m_surfaces.remove(id);
		if (m_hasPrimary && id == m_primary)
			m_hasPrimary = false;
		break;
	}
	case DisplayReset:
		m_images.clear();
		m_palettes.clear();
		m_streams.clear();
		break;
	case DisplayMark:
		touched(m_primary);
		break;
	case DisplayMonitorsConfig: {
		const int count = in.u16();
		in.u16();
		QRect head;
		for (int i = 0; i < count && in.ok; ++i) {
			in.u32();
			const quint32 surface = in.u32(), width = in.u32(), height = in.u32(), x = in.u32(), y = in.u32();
			in.u32();
			if (head.isNull() && m_hasPrimary && surface == m_primary)
				head = QRect(int(x), int(y), int(width), int(height));
		}
		if (m_hasPrimary)
			head &= m_surfaces.value(m_primary).rect();
		if (head != m_head) {
			m_head = head;
			touched(m_primary);
		}
		break;
	}
	case DisplayInvalList: {
		const int count = in.u16();
		for (int i = 0; i < count && in.ok; ++i) {
			in.u8();
			m_images.remove(in.u64());
		}
		break;
	}
	case DisplayInvalAllPixmaps:
		m_images.clear();
		break;
	case DisplayInvalPalette:
		m_palettes.remove(in.u64());
		break;
	case DisplayInvalAllPalettes:
		m_palettes.clear();
		break;

	case DisplayDrawCopy:
	case DisplayDrawBlend: {
		if (!readBase(in, &base))
			break;
		const quint32 picture = in.u32();
		const QRect source = in.rect();
		const int rop = in.u16();
		const bool smooth = in.u8() == 0;
		if (in.ok)
			drawImage(base, readImage(in, picture), source, rop == 0 ? RopPut : rop, smooth);
		break;
	}
	case DisplayDrawOpaque:
	case DisplayDrawRop3: {
		if (!readBase(in, &base))
			break;
		const quint32 picture = in.u32();
		const QRect source = in.rect();
		quint32 colour = 0;
		readBrush(in, &colour);
		if (in.ok)
			drawImage(base, readImage(in, picture), source, RopPut, true);
		break;
	}
	case DisplayDrawFill: {
		if (!readBase(in, &base))
			break;
		quint32 colour = 0;
		const bool solid = readBrush(in, &colour);
		const int rop = in.u16();
		if (!in.ok)
			break;
		if (solid || (rop & (RopBlackness | RopWhiteness | RopInvers)))
			fillBox(base, colour, rop);
		else
			passedOver("pattern fills");
		break;
	}
	case DisplayDrawBlackness:
	case DisplayDrawWhiteness:
	case DisplayDrawInvers:
		if (readBase(in, &base))
			fillBox(base, 0, type == DisplayDrawBlackness ? RopBlackness : type == DisplayDrawWhiteness ? RopWhiteness : RopInvers);
		break;
	case DisplayDrawTransparent: {
		if (!readBase(in, &base))
			break;
		const quint32 picture = in.u32();
		const QRect source = in.rect();
		in.u32();
		const quint32 clear = in.u32() & 0xffffff; // pixels of this colour are not drawn
		QImage image = readImage(in, picture).convertToFormat(QImage::Format_ARGB32);
		if (!in.ok || image.isNull())
			break;
		for (int y = 0; y < image.height(); ++y) {
			auto *row = reinterpret_cast<quint32 *>(image.scanLine(y));
			for (int x = 0; x < image.width(); ++x) {
				if ((row[x] & 0xffffff) == clear)
					row[x] = 0;
			}
		}
		drawImage(base, image, source, 0, false);
		break;
	}
	case DisplayDrawAlphaBlend: {
		if (!readBase(in, &base))
			break;
		in.u8();
		const int alpha = in.u8();
		const quint32 picture = in.u32();
		const QRect source = in.rect();
		if (in.ok)
			drawImage(base, readImage(in, picture), source, 0, true, alpha / 255.0);
		break;
	}
	case DisplayCopyBits: {
		if (!readBase(in, &base))
			break;
		const QPoint from = in.point();
		QImage *to = target(base);
		if (!in.ok || !to)
			break;
		// Within one surface: a copy of the part first, the two may overlap.
		const QImage part = to->copy(QRect(from, base.box.size()));
		drawImage(base, part, part.rect(), RopPut, false);
		break;
	}
	case DisplayDrawStroke: passedOver("line drawing"); break;
	case DisplayDrawText: passedOver("text drawing"); break;
	case DisplayDrawComposite: passedOver("compositing"); break;

	case DisplayStreamCreate: {
		const quint32 surface = in.u32(), id = in.u32();
		const int flags = in.u8(), codec = in.u8();
		in.skip(8 + 4 * 4);
		const QRect place = in.rect();
		bool clipped = false;
		const QRegion clip = readClip(in, &clipped);
		if (!in.ok)
			break;
		auto stream = std::make_shared<VideoStream>(codec);
		if (!stream->context) {
			passedOver("decoder for a video stream's codec");
			break;
		}
		stream->surface = surface;
		stream->place = place;
		stream->topDown = (flags & 1) != 0;
		stream->clipped = clipped;
		stream->clip = clip;
		m_streams.insert(id, stream);
		qCDebug(lcSpice) << "video stream" << id << "codec" << codec << place;
		break;
	}
	case DisplayStreamData: {
		const quint32 id = in.u32();
		in.u32();
		const quint32 size = in.u32();
		if (const uchar *data = in.bytes(size))
			showStream(id, QByteArray::fromRawData(reinterpret_cast<const char *>(data), size), nullptr);
		break;
	}
	case DisplayStreamDataSized: {
		const quint32 id = in.u32();
		in.skip(4 + 4 + 4);
		const QRect place = in.rect();
		const quint32 size = in.u32();
		if (const uchar *data = in.bytes(size))
			showStream(id, QByteArray::fromRawData(reinterpret_cast<const char *>(data), size), &place);
		break;
	}
	case DisplayStreamClip: {
		const quint32 id = in.u32();
		bool clipped = false;
		const QRegion clip = readClip(in, &clipped);
		if (const auto stream = m_streams.value(id); stream && in.ok) {
			stream->clipped = clipped;
			stream->clip = clip;
		}
		break;
	}
	case DisplayStreamDestroy:
		m_streams.remove(in.u32());
		break;
	case DisplayStreamDestroyAll:
		m_streams.clear();
		break;
	default:
		break;
	}
	if (!in.ok)
		qCWarning(lcSpice) << "display message" << type << "is shorter than it should be";
}

// ---- The pointer ----

void SpiceClient::readCursor(Reader &in)
{
	const int flags = in.u16();
	if (flags & CursorFlagNone) {
		m_cursorShape = QImage();
		return;
	}
	const quint64 unique = in.u64();
	const int type = in.u8();
	const int width = in.u16(), height = in.u16();
	const int hotX = in.u16(), hotY = in.u16();
	if (!in.ok)
		return;
	if (flags & CursorFlagFromCache) {
		const auto kept = m_cursors.value(unique);
		m_cursorShape = kept.first;
		m_cursorHot = kept.second;
		return;
	}
	QImage shape;
	const qsizetype left = in.size - in.at;
	const uchar *data = in.data + in.at;
	const qsizetype maskRow = (width + 7) / 8;
	const auto maskBit = [&](const uchar *mask, int x, int y) { return (mask[y * maskRow + x / 8] >> (7 - x % 8)) & 1; };
	if (width > 0 && height > 0 && width <= 1024 && height <= 1024) {
		const qsizetype pixels = qsizetype(width) * height;
		if (type == CursorAlpha && left >= pixels * 4) {
			shape = QImage(data, width, height, width * 4, QImage::Format_ARGB32_Premultiplied).copy();
		} else if (type == CursorMono && left >= 2 * maskRow * height) {
			// Two masks: where the first is clear the pointer is black or white by the second;
			// where it is set, nothing, or the screen inverted, which is drawn as black.
			shape = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
			const uchar *second = data + maskRow * height;
			for (int y = 0; y < height; ++y) {
				auto *row = reinterpret_cast<quint32 *>(shape.scanLine(y));
				for (int x = 0; x < width; ++x) {
					const bool keep = maskBit(data, x, y), on = maskBit(second, x, y);
					row[x] = keep ? (on ? 0xff000000 : 0) : (on ? 0xffffffff : 0xff000000);
				}
			}
		} else if ((type == CursorColor32 || type == CursorColor24 || type == CursorColor16)) {
			const int bytes = type == CursorColor32 ? 4 : type == CursorColor24 ? 3 : 2;
			if (left >= pixels * bytes + maskRow * height) {
				shape = QImage(data, width, height, width * bytes, bytes == 4 ? QImage::Format_RGB32 : bytes == 3 ? QImage::Format_BGR888 : QImage::Format_RGB555)
					.convertToFormat(QImage::Format_ARGB32_Premultiplied);
				const uchar *mask = data + pixels * bytes;
				for (int y = 0; y < height; ++y) {
					auto *row = reinterpret_cast<quint32 *>(shape.scanLine(y));
					for (int x = 0; x < width; ++x) {
						if (maskBit(mask, x, y))
							row[x] = 0;
					}
				}
			}
		}
	}
	m_cursorShape = shape;
	m_cursorHot = QPoint(hotX, hotY);
	if (flags & CursorFlagCacheMe)
		m_cursors.insert(unique, {shape, m_cursorHot});
}

void SpiceClient::handleCursor(quint16 type, Reader &in)
{
	switch (type) {
	case CursorInit:
	case CursorSet: {
		const int x = in.i16(), y = in.i16();
		if (type == CursorInit)
			in.skip(4); // a trail behind the pointer, which nothing uses
		const bool visible = in.u8() != 0;
		readCursor(in);
		m_cursorAt = QPoint(x, y);
		m_cursorVisible = visible && !m_cursorShape.isNull();
		break;
	}
	case CursorMove: {
		const int x = in.i16(), y = in.i16();
		m_cursorAt = QPoint(x, y);
		m_cursorVisible = !m_cursorShape.isNull();
		if (m_mouseClient)
			return; // only its place changed, and that is ours to say
		break;
	}
	case CursorHide:
		m_cursorVisible = false;
		break;
	case CursorReset:
		m_cursorVisible = false;
		m_cursorShape = QImage();
		m_cursors.clear();
		break;
	case CursorInvalOne:
		m_cursors.remove(in.u64());
		return;
	case CursorInvalAll:
		m_cursors.clear();
		return;
	default:
		return;
	}
	if (m_mouseClient) {
		QImage hidden(1, 1, QImage::Format_ARGB32_Premultiplied);
		hidden.fill(Qt::transparent);
		emit cursor(m_cursorVisible ? m_cursorShape : hidden, m_cursorHot);
	} else {
		touched(m_primary);
	}
}

// ---- Keyboard and mouse ----

void SpiceClient::sendKey(quint16 hidUsage, bool down)
{
	quint8 code = 0;
	bool extended = false;
	if (!pcScancodeFromHidUsage(hidUsage, &code, &extended))
		return;
	// A scancode as the keyboard sends it: after E0 for the extended keys, and with the high
	// bit set when the key goes up.
	const quint32 key = down ? code : code | 0x80;
	send(m_inputs, down ? InputscKeyDown : InputscKeyUp, le32(extended ? 0xe0 | key << 8 : key));
}

void SpiceClient::sendPointerPosition()
{
	// The server says when it has taken movements; more than two bunches ahead of that, the
	// newest place waits.
	if (m_motionsOut >= 2 * kMotionAckBunch) {
		m_pointerHeld = true;
		return;
	}
	const QPoint at = m_pointer + m_head.topLeft();
	send(m_inputs, InputscMousePosition, le32(quint32(at.x())) + le32(quint32(at.y())) + le16(quint16(m_buttons)) + QByteArray(1, '\0'));
	++m_motionsOut;
}

void SpiceClient::sendPointerMove(double x, double y)
{
	const QSize screen = size();
	if (screen.isEmpty())
		return;
	const QPoint wanted(qBound(0, qRound(x * (screen.width() - 1)), screen.width() - 1), qBound(0, qRound(y * (screen.height() - 1)), screen.height() - 1));
	if (m_mouseClient) {
		m_pointer = wanted;
		sendPointerPosition();
		return;
	}
	// The machine takes only movements: the way from where it says its pointer is.
	const QPoint way = wanted - (m_cursorAt - m_head.topLeft());
	m_cursorAt = wanted + m_head.topLeft();
	sendPointerMoveRelative(way.x(), way.y());
}

void SpiceClient::sendPointerMoveRelative(int dx, int dy)
{
	if (dx == 0 && dy == 0)
		return;
	send(m_inputs, InputscMouseMotion, le32(quint32(dx)) + le32(quint32(dy)) + le16(quint16(m_buttons)));
}

void SpiceClient::sendButtons(int button, bool down)
{
	const int bit = 1 << (button - 1);
	m_buttons = down ? m_buttons | bit : m_buttons & ~bit;
	send(m_inputs, down ? InputscMousePress : InputscMouseRelease, QByteArray(1, char(button)) + le16(quint16(m_buttons)));
}

void SpiceClient::sendPointerButton(MouseButton button, bool down)
{
	// SPICE's numbers: left, middle, right, wheel up, wheel down, side, extra.
	const int number = button == MouseButton::Left ? 1 : button == MouseButton::Middle ? 2 : button == MouseButton::Right ? 3
		: button == MouseButton::Back ? 6 : 7;
	sendButtons(number, down);
}

void SpiceClient::sendWheel(int, int dy)
{
	const int button = dy > 0 ? 4 : 5;
	for (int i = 0; i < qMin(qAbs(dy), 20); ++i) {
		sendButtons(button, true);
		sendButtons(button, false);
	}
}

void SpiceClient::typeText(const QString &text)
{
	for (const QChar character : text) {
		quint16 usage = 0;
		bool shift = false;
		const char ascii = character == QLatin1Char('\n') ? '\n' : character.unicode() < 128 ? char(character.unicode()) : 0;
		if (ascii == '\r' || ascii == 0 || !hidUsageForAscii(ascii, &usage, &shift))
			continue;
		if (shift)
			m_typing.enqueue({quint16(Hid::LeftShift), true});
		m_typing.enqueue({usage, true});
		m_typing.enqueue({usage, false});
		if (shift)
			m_typing.enqueue({quint16(Hid::LeftShift), false});
	}
	if (!m_typing.isEmpty() && !m_typeTimer.isActive())
		m_typeTimer.start();
}

void SpiceClient::stopTyping()
{
	m_typing.clear();
	m_typeTimer.stop();
}

void SpiceClient::typeNext()
{
	if (m_typing.isEmpty()) {
		m_typeTimer.stop();
		return;
	}
	const auto step = m_typing.dequeue();
	sendKey(step.first, step.second);
}

} // namespace kvmux
