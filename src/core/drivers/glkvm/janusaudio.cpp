// SPDX-License-Identifier: Apache-2.0
#include "core/drivers/glkvm/janusaudio.h"

#include <QJsonDocument>
#include <QLoggingCategory>
#include <QWebSocket>

#include <mutex>

#include <rtc/rtc.hpp>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
}

Q_LOGGING_CATEGORY(lcJanus, "kvmux.glkvm.audio")

namespace kvmux {

namespace {

// libdatachannel calls back on threads of its own, at any time until its objects are gone. What
// it has to say goes through this to the JanusAudio's thread, and nowhere once its media are
// gone. The functions handed to post() run on that thread, while the JanusAudio lives.
struct Relay {
	std::mutex mutex;
	JanusAudio *owner = nullptr;

	template <typename F> void post(F f)
	{
		std::lock_guard lock(mutex);
		if (owner)
			QMetaObject::invokeMethod(owner, std::move(f), Qt::QueuedConnection);
	}
};

// The Opus packet inside an RTP packet, or nothing when it is not one worth decoding.
QByteArray rtpPayload(const QByteArray &packet)
{
	const auto *bytes = reinterpret_cast<const uchar *>(packet.constData());
	qsizetype size = packet.size();
	if (size < 12 || (bytes[0] >> 6) != 2)
		return {};
	const int type = bytes[1] & 0x7f;
	if (type >= 64 && type <= 95)
		return {}; // RTCP, which shares the port
	qsizetype header = 12 + 4 * (bytes[0] & 0x0f);
	if (bytes[0] & 0x10) { // an extension: four bytes that tell its length, in words
		if (size < header + 4)
			return {};
		header += 4 + 4 * ((bytes[header + 2] << 8) | bytes[header + 3]);
	}
	if (bytes[0] & 0x20) // padding at the end; its last byte says how much
		size -= bytes[size - 1];
	if (size <= header)
		return {};
	return packet.mid(header, size - header);
}

} // namespace

struct JanusAudio::Media {
	std::shared_ptr<Relay> relay = std::make_shared<Relay>();
	std::shared_ptr<rtc::PeerConnection> peer;
	std::shared_ptr<rtc::Track> track;
	AVCodecContext *decoder = nullptr;
	AVPacket *packet = av_packet_alloc();
	AVFrame *frame = av_frame_alloc();
	bool answered = false;
	quint64 packets = 0, holes = 0;
	quint16 lastNumber = 0;

	~Media()
	{
		{
			std::lock_guard lock(relay->mutex);
			relay->owner = nullptr;
		}
		if (track)
			track->onMessage(nullptr, nullptr);
		if (peer) {
			peer->onTrack(nullptr);
			peer->onStateChange(nullptr);
			peer->onGatheringStateChange(nullptr);
			peer->close();
		}
		track.reset();
		peer.reset();
		avcodec_free_context(&decoder);
		av_packet_free(&packet);
		av_frame_free(&frame);
	}
};

JanusAudio::JanusAudio(QWebSocket *socket, QObject *parent) : QObject(parent), m_socket(socket)
{
	socket->setParent(this);
	connect(socket, &QWebSocket::connected, this, [this] {
		m_step = Step::Creating;
		send({{QStringLiteral("janus"), QStringLiteral("create")}});
	});
	connect(socket, &QWebSocket::textMessageReceived, this, &JanusAudio::onMessage);
	connect(socket, &QWebSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) { fail(m_socket->errorString()); });
	connect(socket, &QWebSocket::disconnected, this, [this] { fail(tr("The device closed the sound connection")); });
	// Janus forgets a session that is silent for a minute.
	m_keepAlive.setInterval(25000);
	connect(&m_keepAlive, &QTimer::timeout, this, [this] {
		if (m_session)
			send({{QStringLiteral("janus"), QStringLiteral("keepalive")}});
	});
}

JanusAudio::~JanusAudio()
{
	m_media.reset();
	if (m_session && m_socket->state() == QAbstractSocket::ConnectedState)
		send({{QStringLiteral("janus"), QStringLiteral("destroy")}});
	m_socket->disconnect(this);
	m_socket->close();
}

void JanusAudio::fail(const QString &message)
{
	if (m_step == Step::Ended)
		return;
	m_step = Step::Ended;
	m_keepAlive.stop();
	m_media.reset();
	emit failed(message);
}

void JanusAudio::send(QJsonObject message)
{
	message.insert(QStringLiteral("transaction"), QStringLiteral("kvmux%1").arg(++m_transactions));
	if (m_session)
		message.insert(QStringLiteral("session_id"), m_session);
	if (m_handle && message.value(QLatin1String("janus")).toString() == QLatin1String("message"))
		message.insert(QStringLiteral("handle_id"), m_handle);
	m_socket->sendTextMessage(QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)));
}

void JanusAudio::onMessage(const QString &text)
{
	const QJsonObject message = QJsonDocument::fromJson(text.toUtf8()).object();
	const QString kind = message.value(QLatin1String("janus")).toString();
	qCDebug(lcJanus).noquote() << "step" << int(m_step) << "received" << kind;
	if (kind == QLatin1String("error")) {
		fail(message.value(QLatin1String("error")).toObject().value(QLatin1String("reason")).toString());
		return;
	}
	if (kind == QLatin1String("hangup") || kind == QLatin1String("timeout") || kind == QLatin1String("detached")) {
		fail(tr("The device ended the sound (%1)").arg(message.value(QLatin1String("reason")).toString(kind)));
		return;
	}
	const qint64 id = message.value(QLatin1String("data")).toObject().value(QLatin1String("id")).toInteger();
	if (kind == QLatin1String("success") && m_step == Step::Creating && id) {
		m_session = id;
		m_step = Step::Attaching;
		m_keepAlive.start();
		send({{QStringLiteral("janus"), QStringLiteral("attach")}, {QStringLiteral("plugin"), QStringLiteral("janus.plugin.ustreamer")}});
	} else if (kind == QLatin1String("success") && m_step == Step::Attaching && id) {
		m_handle = id;
		m_step = Step::Watching;
		// The sound alone: the video comes its own way already.
		const QJsonObject params{{QStringLiteral("audio"), true}, {QStringLiteral("video"), false}, {QStringLiteral("mic"), false}};
		send({{QStringLiteral("janus"), QStringLiteral("message")},
			{QStringLiteral("body"), QJsonObject{{QStringLiteral("request"), QStringLiteral("watch")}, {QStringLiteral("params"), params}}}});
	} else if (m_step == Step::Watching) {
		const QJsonObject jsep = message.value(QLatin1String("jsep")).toObject();
		if (jsep.value(QLatin1String("type")).toString() == QLatin1String("offer")) {
			m_step = Step::Answering;
			onOffer(jsep.value(QLatin1String("sdp")).toString());
		}
	} else if (kind == QLatin1String("webrtcup")) {
		qCInfo(lcJanus) << "The sound connection is up";
	} else if (kind == QLatin1String("slowlink")) {
		// The device counted lost packets, by what this side reported or asked for again.
		qCDebug(lcJanus).noquote() << "slowlink" << text;
	}
}

void JanusAudio::onOffer(const QString &sdp)
{
	if (!sdp.contains(QLatin1String("m=audio"))) {
		fail(tr("The device offers no sound"));
		return;
	}
	static std::once_flag once;
	std::call_once(once, [] { rtc::InitLogger(rtc::LogLevel::None); });

	m_media = std::make_unique<Media>();
	m_media->relay->owner = this;
	const std::shared_ptr<Relay> relay = m_media->relay;
	try {
		// No helpers from outside: the KVM is reached directly, as its other sockets are.
		rtc::Configuration configuration;
		m_media->peer = std::make_shared<rtc::PeerConnection>(configuration);
		m_media->peer->onStateChange([this, relay](rtc::PeerConnection::State state) {
			if (state == rtc::PeerConnection::State::Failed || state == rtc::PeerConnection::State::Closed)
				relay->post([this] { fail(tr("The sound connection to the device was lost")); });
		});
		// The answer goes out whole, once every address this computer can be reached at is in it.
		m_media->peer->onGatheringStateChange([this, relay, peer = std::weak_ptr(m_media->peer)](rtc::PeerConnection::GatheringState state) {
			if (state != rtc::PeerConnection::GatheringState::Complete)
				return;
			const auto held = peer.lock();
			const auto description = held ? held->localDescription() : std::nullopt;
			if (!description)
				return;
			const QString answer = QString::fromStdString(std::string(*description));
			relay->post([this, answer] { onAnswerReady(answer); });
		});
		m_media->peer->onTrack([this, relay](std::shared_ptr<rtc::Track> track) {
			// Tells the KVM what arrived, as a receiver should; the packets pass through it.
			track->setMediaHandler(std::make_shared<rtc::RtcpReceivingSession>());
			track->onMessage([this, relay](rtc::binary data) {
				const QByteArray packet(reinterpret_cast<const char *>(data.data()), qsizetype(data.size()));
				relay->post([this, packet] { onRtp(packet); });
			}, nullptr);
			relay->post([this, track] {
				if (m_media)
					m_media->track = track;
			});
		});
		m_media->peer->setRemoteDescription(rtc::Description(sdp.toStdString(), rtc::Description::Type::Offer));
	} catch (const std::exception &error) {
		fail(tr("The device's sound offer could not be used: %1").arg(QString::fromUtf8(error.what())));
	}
}

void JanusAudio::onAnswerReady(const QString &sdp)
{
	if (m_step != Step::Answering || !m_media || m_media->answered)
		return;
	m_media->answered = true;
	m_step = Step::Running;
	qCDebug(lcJanus) << "answering the device's offer";
	const QJsonObject jsep{{QStringLiteral("type"), QStringLiteral("answer")}, {QStringLiteral("sdp"), sdp}};
	send({{QStringLiteral("janus"), QStringLiteral("message")},
		{QStringLiteral("body"), QJsonObject{{QStringLiteral("request"), QStringLiteral("start")}}},
		{QStringLiteral("jsep"), jsep}});
}

void JanusAudio::onRtp(const QByteArray &packet)
{
	if (!m_media)
		return;
	const QByteArray opus = rtpPayload(packet);
	if (opus.isEmpty())
		return;
	Media &media = *m_media;
	// Packets that did not come show as holes in the numbering.
	const quint16 number = quint16(quint8(packet.at(2)) << 8 | quint8(packet.at(3)));
	if (media.packets && quint16(number - media.lastNumber) != 1)
		media.holes++;
	media.lastNumber = number;
	if (++media.packets % 500 == 0)
		qCDebug(lcJanus) << media.packets << "sound packets," << media.holes << "breaks in their numbering";
	if (!media.decoder) {
		const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_OPUS);
		AVCodecContext *context = codec ? avcodec_alloc_context3(codec) : nullptr;
		if (context) {
			context->sample_rate = kAudioRate;
			av_channel_layout_default(&context->ch_layout, kAudioChannels);
		}
		if (!context || avcodec_open2(context, codec, nullptr) < 0) {
			avcodec_free_context(&context);
			fail(tr("This build cannot decode the device's sound (Opus)"));
			return;
		}
		media.decoder = context;
	}
	if (av_new_packet(media.packet, int(opus.size())) < 0)
		return;
	memcpy(media.packet->data, opus.constData(), size_t(opus.size()));
	const int sent = avcodec_send_packet(media.decoder, media.packet);
	av_packet_unref(media.packet);
	if (sent < 0)
		return;
	while (avcodec_receive_frame(media.decoder, media.frame) >= 0) {
		const AVFrame *frame = media.frame;
		const int frames = frame->nb_samples, channels = frame->ch_layout.nb_channels;
		AudioChunk chunk;
		chunk.samples.resize(qsizetype(frames) * kAudioFrameBytes);
		auto *out = reinterpret_cast<qint16 *>(chunk.samples.data());
		const auto fromFloat = [](float value) { return qint16(qBound(-32768.0f, value * 32768.0f, 32767.0f)); };
		// Which decoder FFmpeg has decides the samples' form; mono becomes both channels.
		for (int at = 0; at < frames; ++at) {
			for (int side = 0; side < 2; ++side) {
				const int channel = qMin(side, channels - 1);
				qint16 value = 0;
				switch (frame->format) {
				case AV_SAMPLE_FMT_FLTP: value = fromFloat(reinterpret_cast<const float *>(frame->extended_data[channel])[at]); break;
				case AV_SAMPLE_FMT_FLT: value = fromFloat(reinterpret_cast<const float *>(frame->data[0])[at * channels + channel]); break;
				case AV_SAMPLE_FMT_S16P: value = reinterpret_cast<const qint16 *>(frame->extended_data[channel])[at]; break;
				case AV_SAMPLE_FMT_S16: value = reinterpret_cast<const qint16 *>(frame->data[0])[at * channels + channel]; break;
				default: break;
				}
				out[at * 2 + side] = value;
			}
		}
		av_frame_unref(media.frame);
		emit audioChunk(chunk);
	}
}

} // namespace kvmux
