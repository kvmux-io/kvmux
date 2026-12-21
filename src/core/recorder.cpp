// SPDX-License-Identifier: Apache-2.0
#include "core/recorder.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QPainter>
#include <QRegularExpression>

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}

Q_LOGGING_CATEGORY(lcRecorder, "kvmux.recorder")

namespace kvmux {

namespace {

QString avError(int code)
{
	char text[AV_ERROR_MAX_STRING_SIZE] = {};
	av_strerror(code, text, sizeof text);
	return QString::fromUtf8(text);
}

// The parameter sets of an Annex B key frame (H.264: SPS and PPS; H.265: VPS, SPS and PPS), each
// behind a start code. They are what a file needs to know before the first picture, and when
// they change, a new stream has begun.
QByteArray parameterSets(const QByteArray &keyFrame, bool hevc)
{
	QByteArray sets;
	const auto *data = reinterpret_cast<const uchar *>(keyFrame.constData());
	const qsizetype size = keyFrame.size();
	qsizetype unit = -1; // where the unit after the last start code begins
	for (qsizetype at = 0; at <= size; ++at) {
		const bool end = at == size;
		const bool startCode = !end && at + 2 < size && data[at] == 0 && data[at + 1] == 0 && data[at + 2] == 1;
		if (!end && !startCode)
			continue;
		if (unit >= 0 && unit < at) {
			qsizetype last = at;
			while (last > unit && data[last - 1] == 0)
				--last; // the zeros before the next start code belong to it
			const int type = hevc ? (data[unit] >> 1) & 0x3f : data[unit] & 0x1f;
			if (hevc ? (type >= 32 && type <= 34) : (type == 7 || type == 8)) {
				sets.append("\0\0\0\1", 4);
				sets.append(keyFrame.constData() + unit, last - unit);
			}
		}
		if (startCode) {
			unit = at + 3;
			at += 2;
		}
	}
	return sets;
}

AVCodecID codecId(Codec codec)
{
	switch (codec) {
	case Codec::H264: return AV_CODEC_ID_H264;
	case Codec::H265: return AV_CODEC_ID_HEVC;
	case Codec::Mjpeg: return AV_CODEC_ID_MJPEG;
	}
	return AV_CODEC_ID_NONE;
}

// The picture's size, read from a key frame by FFmpeg's parser. Empty when it cannot tell.
QSize sizeOfKeyFrame(AVCodecID id, const QByteArray &keyFrame)
{
	const AVCodec *codec = avcodec_find_decoder(id);
	AVCodecParserContext *parser = av_parser_init(id);
	AVCodecContext *context = codec ? avcodec_alloc_context3(codec) : nullptr;
	QSize size;
	if (parser && context) {
		QByteArray padded = keyFrame;
		padded.append(AV_INPUT_BUFFER_PADDING_SIZE, '\0');
		parser->flags |= PARSER_FLAG_COMPLETE_FRAMES;
		uint8_t *out = nullptr;
		int outSize = 0;
		av_parser_parse2(parser, context, &out, &outSize, reinterpret_cast<const uint8_t *>(padded.constData()), int(keyFrame.size()),
			AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
		if (parser->width > 0 && parser->height > 0)
			size = QSize(parser->width, parser->height);
	}
	if (parser)
		av_parser_close(parser);
	avcodec_free_context(&context);
	return size;
}

// One way to compress pictures, tried in the order they are listed.
struct Encoder {
	const char *name;
	AVPixelFormat format;                // what it takes, in system memory
	bool vaapi = false;                  // it takes the pictures through VA-API's own memory
	const char *option = nullptr;        // one private option, and its value
	const char *value = nullptr;
};

QList<Encoder> encodersFor(Recorder::Quality quality)
{
	if (quality == Recorder::Quality::Lossless)
		return {{"utvideo", AV_PIX_FMT_GBRP}};
	QList<Encoder> list;
#if defined(Q_OS_WIN)
	// Media Foundation: the GPU's encoder first, then the one Windows itself brings.
	list.append({"h264_mf", AV_PIX_FMT_NV12, false, "hw_encoding", "1"});
	list.append({"h264_mf", AV_PIX_FMT_NV12});
#elif defined(Q_OS_MACOS)
	list.append({"h264_videotoolbox", AV_PIX_FMT_NV12, false, "allow_sw", "1"});
#elif defined(Q_OS_LINUX)
	list.append({"h264_vaapi", AV_PIX_FMT_NV12, true});
#endif
	list.append({"mpeg4", AV_PIX_FMT_YUV420P});
	return list;
}

} // namespace

// The thread that owns the file. Everything that touches FFmpeg's writer happens in run().
class Recorder::Writer {
public:
	struct Job {
		enum class Kind { Packet, Frame, Audio, Stop } kind = Kind::Stop;
		VideoPacket packet;
		AudioChunk audio;
		VideoFrame frame;
		QSize sizeHint;   // packets: the size of the pictures the decoder made of this stream
		QImage pointer;   // frames: the mouse pointer to draw in, and where its top left goes
		QPoint pointerAt;
		qint64 ms = 0; // since the recording began
	};

	Writer(const QString &path, Quality quality, int frameRate, bool sound, std::function<void()> notify)
		: m_path(path), m_quality(quality), m_frameRate(frameRate), m_sound(sound), m_notify(std::move(notify)), m_thread([this] { run(); })
	{
	}

	~Writer() { finish(); }

	void push(Job job)
	{
		{
			std::lock_guard lock(m_mutex);
			if (job.kind == Job::Kind::Frame)
				++m_queuedFrames;
			m_jobs.push_back(std::move(job));
		}
		m_wake.notify_one();
	}

	// Writes what is queued, ends the file and waits for that.
	void finish()
	{
		if (!m_thread.joinable())
			return;
		push({});
		m_thread.join();
	}

	int queuedFrames() const
	{
		std::lock_guard lock(m_mutex);
		return m_queuedFrames;
	}
	QString file() const
	{
		std::lock_guard lock(m_mutex);
		return m_file;
	}
	QString error() const
	{
		std::lock_guard lock(m_mutex);
		return m_error;
	}
	QString description() const
	{
		std::lock_guard lock(m_mutex);
		return m_description;
	}
	qint64 bytes() const
	{
		std::lock_guard lock(m_mutex);
		return m_bytes;
	}

private:
	void run()
	{
		for (;;) {
			Job job;
			{
				std::unique_lock lock(m_mutex);
				m_wake.wait(lock, [this] { return !m_jobs.empty(); });
				job = std::move(m_jobs.front());
				m_jobs.pop_front();
				if (job.kind == Job::Kind::Frame)
					--m_queuedFrames;
			}
			if (job.kind == Job::Kind::Stop)
				break;
			if (m_failed)
				continue; // nothing more can be written; the queue only empties
			bool ok = true;
			switch (job.kind) {
			case Job::Kind::Packet: ok = writePacket(job) && soundUpTo(job.ms - kSoundWait); break;
			case Job::Kind::Frame: ok = writeFrame(job) && soundUpTo(job.ms - kSoundWait); break;
			case Job::Kind::Audio: ok = writeAudio(job); break;
			case Job::Kind::Stop: break;
			}
			m_lastMs = job.ms;
			if (!ok) {
				m_failed = true;
				closeFile();
				m_notify();
			}
		}
		closeFile();
	}

	void fail(const QString &message)
	{
		qCWarning(lcRecorder).noquote() << message;
		std::lock_guard lock(m_mutex);
		if (m_error.isEmpty())
			m_error = message;
	}

	// The name of the file with this number: the path itself, then "name-2.mkv", "name-3.mkv".
	QString fileName(int number) const
	{
		if (number <= 1)
			return m_path;
		const QFileInfo info(m_path);
		return info.dir().filePath(QStringLiteral("%1-%2.%3").arg(info.completeBaseName()).arg(number).arg(info.suffix()));
	}

	// Starts the next file with one video stream. The caller fills in what the stream is, in
	// setUp, before the header is written.
	bool openFile(const std::function<bool(AVStream *)> &setUp, const QString &description)
	{
		const QString name = fileName(++m_fileNumber);
		const QByteArray path = QDir::toNativeSeparators(name).toUtf8();
		int result = avformat_alloc_output_context2(&m_format, nullptr, nullptr, path.constData());
		if (result < 0 || !m_format) {
			fail(QStringLiteral("This build cannot write that kind of file: %1").arg(name));
			return false;
		}
		m_stream = avformat_new_stream(m_format, nullptr);
		if (!m_stream || !setUp(m_stream)) {
			closeFile();
			return false;
		}
		m_stream->time_base = {1, 1000};
		if (m_sound && !openSound()) {
			closeFile();
			return false;
		}
		result = avio_open(&m_format->pb, path.constData(), AVIO_FLAG_WRITE);
		if (result >= 0)
			result = avformat_write_header(m_format, nullptr);
		if (result < 0) {
			fail(QStringLiteral("Cannot write %1: %2").arg(name, avError(result)));
			closeFile();
			return false;
		}
		m_headerWritten = true;
		m_lastPts = -1;
		m_firstMs = -1;
		m_lastFramePts = -1;
		m_soundFrames = m_soundEncoded = 0;
		m_soundPending.clear();
		{
			std::lock_guard lock(m_mutex);
			m_file = name;
			m_description = description;
		}
		m_notify();
		return true;
	}

	void closeFile()
	{
		if (m_encoder && m_headerWritten && !m_failed)
			encode(nullptr); // what the encoder still holds
		if (m_soundEncoder && m_headerWritten && !m_failed && m_firstMs >= 0) {
			// Sound until the last picture, then what is left over and what the encoder holds.
			soundUpTo(m_lastMs);
			if (m_soundEncoder->frame_size > 0 && !m_soundPending.isEmpty())
				m_soundPending.append(QByteArray(m_soundEncoder->frame_size * kAudioFrameBytes, '\0'));
			encodeSound(true);
		}
		avcodec_free_context(&m_soundEncoder);
		av_frame_free(&m_soundFrame);
		m_soundStream = nullptr;
		if (m_format && m_headerWritten)
			av_write_trailer(m_format);
		if (m_format && m_format->pb) {
			std::lock_guard lock(m_mutex);
			m_bytes = m_bytesBefore + qMax<qint64>(0, avio_tell(m_format->pb));
			m_bytesBefore = m_bytes;
		}
		if (m_format) {
			avio_closep(&m_format->pb);
			avformat_free_context(m_format);
			m_format = nullptr;
		}
		m_stream = nullptr;
		m_headerWritten = false;
		avcodec_free_context(&m_encoder);
		av_frame_free(&m_picture);
		av_buffer_unref(&m_hwFrames);
		av_buffer_unref(&m_hwDevice);
		sws_freeContext(m_scaler);
		m_scaler = nullptr;
		m_sets.clear();
	}

	// Hands one packet to the file. Its times are in ms since the file began.
	bool store(AVPacket *packet, AVRational from)
	{
		if (packet->pts <= m_lastPts) // two pictures in the same ms: a file wants time to pass
			packet->pts = packet->dts = m_lastPts + 1;
		m_lastPts = packet->pts;
		av_packet_rescale_ts(packet, from, m_stream->time_base);
		packet->stream_index = m_stream->index;
		const int result = av_interleaved_write_frame(m_format, packet);
		if (result < 0) {
			fail(QStringLiteral("Writing the recording failed: %1").arg(avError(result)));
			return false;
		}
		std::lock_guard lock(m_mutex);
		m_bytes = m_bytesBefore + qMax<qint64>(0, avio_tell(m_format->pb));
		return true;
	}

	// Compressed video, as the device sent it.
	bool writePacket(const Job &job)
	{
		const AVCodecID id = codecId(job.packet.codec);
		const bool hevc = id == AV_CODEC_ID_HEVC;
		const bool plain = id == AV_CODEC_ID_MJPEG; // every picture stands alone, nothing to know before
		if (job.packet.keyframe || plain) {
			const QByteArray sets = plain ? QByteArray() : parameterSets(job.packet.data, hevc);
			if (!plain && sets.isEmpty())
				return true; // not a real start; wait for one that is
			if (m_stream && (sets != m_sets || id != m_packetCodec))
				closeFile(); // a new stream: another size, another kind
			if (!m_stream) {
				QSize size = plain ? QSize() : sizeOfKeyFrame(id, job.packet.data);
				if (size.isEmpty())
					size = job.sizeHint;
				if (size.isEmpty())
					return true; // the size is not known yet; the next key frame may tell
				const bool mp4 = m_path.endsWith(QLatin1String(".mp4"), Qt::CaseInsensitive);
				const auto setUp = [&](AVStream *stream) {
					AVCodecParameters *par = stream->codecpar;
					par->codec_type = AVMEDIA_TYPE_VIDEO;
					par->codec_id = id;
					par->width = size.width();
					par->height = size.height();
					if (hevc && mp4)
						par->codec_tag = MKTAG('h', 'v', 'c', '1'); // the name Apple's players know
					if (!sets.isEmpty()) {
						par->extradata = static_cast<uint8_t *>(av_mallocz(sets.size() + AV_INPUT_BUFFER_PADDING_SIZE));
						if (!par->extradata)
							return false;
						memcpy(par->extradata, sets.constData(), sets.size());
						par->extradata_size = int(sets.size());
					}
					return true;
				};
				const char *kind = hevc ? "h265" : plain ? "mjpeg" : "h264";
				if (!openFile(setUp, QStringLiteral("%1, as it arrives").arg(QLatin1String(kind))))
					return false;
				m_sets = sets;
				m_packetCodec = id;
			}
		}
		if (!m_stream)
			return true; // a recording begins with a key frame
		// The packets come over a network, in bursts; the pictures were made at an even pace.
		// The file gets times that follow the arrival, with the unevenness taken out.
		const double arrived = double(job.ms);
		const double gap = arrived - m_lastArrival;
		m_lastArrival = arrived;
		if (m_firstMs < 0 || gap > 250 || qAbs(arrived - (m_evenTime + m_pace)) > 120) {
			m_evenTime = arrived; // the start, or the stream paused: begin again from now
		} else {
			m_pace += 0.05 * (gap - m_pace);
			const double expected = m_evenTime + m_pace;
			m_evenTime = expected + 0.1 * (arrived - expected);
		}
		if (m_firstMs < 0)
			m_firstMs = qint64(m_evenTime);
		AVPacket *packet = av_packet_alloc();
		if (!packet || av_new_packet(packet, int(job.packet.data.size())) < 0) {
			av_packet_free(&packet);
			fail(QStringLiteral("Out of memory"));
			return false;
		}
		memcpy(packet->data, job.packet.data.constData(), job.packet.data.size());
		packet->pts = packet->dts = qint64(m_evenTime) - m_firstMs;
		if (job.packet.keyframe || plain)
			packet->flags |= AV_PKT_FLAG_KEY;
		const bool ok = store(packet, {1, 1000});
		av_packet_free(&packet);
		return ok;
	}

	// The sound's stream and its encoder, before the file's header is written. A build without
	// an encoder for it records without sound.
	bool openSound()
	{
		const bool mkv = !m_path.endsWith(QLatin1String(".mp4"), Qt::CaseInsensitive);
		const AVCodec *codec = nullptr;
		if (m_quality == Quality::Lossless && mkv)
			codec = avcodec_find_encoder(AV_CODEC_ID_PCM_S16LE);
		if (!codec)
			codec = avcodec_find_encoder(AV_CODEC_ID_AAC);
		if (!codec && mkv)
			codec = avcodec_find_encoder(AV_CODEC_ID_PCM_S16LE);
		if (!codec) {
			qCWarning(lcRecorder) << "This build has no sound encoder: recording without sound";
			return true;
		}
		AVCodecContext *context = avcodec_alloc_context3(codec);
		const bool aac = codec->id == AV_CODEC_ID_AAC;
		context->sample_rate = kAudioRate;
		context->sample_fmt = aac ? AV_SAMPLE_FMT_FLTP : AV_SAMPLE_FMT_S16;
		av_channel_layout_default(&context->ch_layout, kAudioChannels);
		context->time_base = {1, kAudioRate};
		if (aac)
			context->bit_rate = m_quality == Quality::Standard ? 160'000 : 256'000;
		if (m_format->oformat->flags & AVFMT_GLOBALHEADER)
			context->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
		int result = avcodec_open2(context, codec, nullptr);
		AVStream *stream = result >= 0 ? avformat_new_stream(m_format, nullptr) : nullptr;
		if (stream)
			result = avcodec_parameters_from_context(stream->codecpar, context);
		if (result < 0 || !stream) {
			qCWarning(lcRecorder).noquote() << "The sound encoder did not open: recording without sound:" << avError(result);
			avcodec_free_context(&context);
			return true;
		}
		stream->time_base = {1, kAudioRate};
		m_soundEncoder = context;
		m_soundStream = stream;
		m_soundFrame = av_frame_alloc();
		return true;
	}

	// Stores what the sound encoder has ready.
	bool storeSound()
	{
		AVPacket *packet = av_packet_alloc();
		bool ok = true;
		while (ok && avcodec_receive_packet(m_soundEncoder, packet) >= 0) {
			av_packet_rescale_ts(packet, m_soundEncoder->time_base, m_soundStream->time_base);
			packet->stream_index = m_soundStream->index;
			const int result = av_interleaved_write_frame(m_format, packet);
			if (result < 0) {
				fail(QStringLiteral("Writing the recording failed: %1").arg(avError(result)));
				ok = false;
			}
			av_packet_unref(packet);
		}
		av_packet_free(&packet);
		return ok;
	}

	// Compresses what is waiting, in pieces of the size the encoder takes. With last set, a
	// rest that is no whole piece goes too where the encoder takes any size, and the encoder
	// gives what it still holds.
	bool encodeSound(bool last)
	{
		const bool anySize = m_soundEncoder->frame_size <= 0;
		const int piece = anySize ? 1024 : m_soundEncoder->frame_size;
		for (;;) {
			const qsizetype have = m_soundPending.size() / kAudioFrameBytes;
			int frames = 0;
			if (have >= piece)
				frames = piece;
			else if (last && anySize && have > 0)
				frames = int(have);
			else
				break;
			av_frame_unref(m_soundFrame);
			m_soundFrame->format = m_soundEncoder->sample_fmt;
			m_soundFrame->sample_rate = kAudioRate;
			av_channel_layout_copy(&m_soundFrame->ch_layout, &m_soundEncoder->ch_layout);
			m_soundFrame->nb_samples = frames;
			m_soundFrame->pts = m_soundEncoded;
			if (av_frame_get_buffer(m_soundFrame, 0) < 0) {
				fail(QStringLiteral("Out of memory"));
				return false;
			}
			const auto *in = reinterpret_cast<const qint16 *>(m_soundPending.constData());
			if (m_soundEncoder->sample_fmt == AV_SAMPLE_FMT_FLTP) {
				auto *left = reinterpret_cast<float *>(m_soundFrame->data[0]);
				auto *right = reinterpret_cast<float *>(m_soundFrame->data[1]);
				for (int frame = 0; frame < frames; ++frame) {
					left[frame] = in[frame * 2] / 32768.0f;
					right[frame] = in[frame * 2 + 1] / 32768.0f;
				}
			} else {
				memcpy(m_soundFrame->data[0], in, size_t(frames) * kAudioFrameBytes);
			}
			m_soundPending.remove(0, qsizetype(frames) * kAudioFrameBytes);
			m_soundEncoded += frames;
			const int result = avcodec_send_frame(m_soundEncoder, m_soundFrame);
			if (result < 0) {
				fail(QStringLiteral("Compressing the sound failed: %1").arg(avError(result)));
				return false;
			}
			if (!storeSound())
				return false;
		}
		if (!last)
			return true;
		avcodec_send_frame(m_soundEncoder, nullptr);
		return storeSound();
	}

	// Fills the sound with silence up to this moment of the recording, where the machine sent
	// none: a file's sound has no holes.
	bool soundUpTo(qint64 ms)
	{
		if (!m_soundEncoder || !m_headerWritten || m_firstMs < 0)
			return true;
		const qint64 wanted = (ms - m_firstMs) * kAudioRate / 1000;
		if (wanted <= m_soundFrames)
			return true;
		m_soundPending.append(QByteArray((wanted - m_soundFrames) * kAudioFrameBytes, '\0'));
		m_soundFrames = wanted;
		return encodeSound(false);
	}

	// A piece of the machine's sound. It belongs to the moment it arrived at, less its own
	// length; when the sound so far ends earlier than that, silence fills the gap.
	bool writeAudio(const Job &job)
	{
		if (!m_soundEncoder || !m_headerWritten || m_firstMs < 0)
			return true; // no file yet: it begins with a picture
		const qint64 frames = job.audio.samples.size() / kAudioFrameBytes;
		const qint64 begins = (job.ms - m_firstMs) * kAudioRate / 1000 - frames;
		if (begins + frames <= 0)
			return true; // from before the file began
		// A machine whose clock runs a little fast sends more sound than there is time for.
		// Left alone, the sound would fall behind the pictures by and by: a piece goes instead.
		if (m_soundFrames > begins + frames + kAudioRate * kSoundAhead / 1000)
			return true;
		if (begins > m_soundFrames + kAudioRate * kSoundSlack / 1000) {
			m_soundPending.append(QByteArray((begins - m_soundFrames) * kAudioFrameBytes, '\0'));
			m_soundFrames = begins;
		}
		m_soundPending.append(job.audio.samples.constData(), frames * kAudioFrameBytes);
		m_soundFrames += frames;
		return encodeSound(false);
	}

	// Opens one encoder for pictures of this size, or says why not.
	bool openEncoder(const Encoder &choice, int width, int height, QString *why)
	{
		const AVCodec *codec = avcodec_find_encoder_by_name(choice.name);
		if (!codec) {
			*why = QStringLiteral("not in this build");
			return false;
		}
		AVCodecContext *context = avcodec_alloc_context3(codec);
		context->width = width;
		context->height = height;
		context->time_base = {1, 1000};
		context->framerate = {m_frameRate, 1};
		context->gop_size = m_frameRate * 2;
		context->max_b_frames = 0;
		context->pix_fmt = choice.format;
		if (choice.format != AV_PIX_FMT_GBRP) {
			context->color_range = AVCOL_RANGE_MPEG;
			context->colorspace = AVCOL_SPC_BT709;
			context->color_primaries = AVCOL_PRI_BT709;
			context->color_trc = AVCOL_TRC_BT709;
		}
		const bool high = m_quality == Quality::High;
		if (qstrcmp(choice.name, "mpeg4") == 0) {
			// A fixed quality for every picture: 2 is the best this encoder does well, 3 a third smaller.
			context->flags |= AV_CODEC_FLAG_QSCALE;
			context->global_quality = FF_QP2LAMBDA * (high ? 2 : 3);
		} else if (choice.format != AV_PIX_FMT_GBRP) {
			// 8 Mbit/s for a 1920 x 1080 screen, 20 for High, and in proportion for other sizes.
			const double perPixel = (high ? 20e6 : 8e6) / (1920.0 * 1080.0);
			context->bit_rate = qBound(qint64(2'000'000), qint64(perPixel * width * height), qint64(80'000'000));
		}
		if (m_format->oformat->flags & AVFMT_GLOBALHEADER)
			context->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
		if (choice.option)
			av_opt_set(context->priv_data, choice.option, choice.value, 0);
		if (qstrcmp(choice.name, "utvideo") == 0)
			av_opt_set(context->priv_data, "pred", "median", 0);

		AVBufferRef *hwDevice = nullptr, *hwFrames = nullptr;
		int result = 0;
		if (choice.vaapi) {
			result = av_hwdevice_ctx_create(&hwDevice, AV_HWDEVICE_TYPE_VAAPI, nullptr, nullptr, 0);
			if (result >= 0) {
				hwFrames = av_hwframe_ctx_alloc(hwDevice);
				auto *frames = reinterpret_cast<AVHWFramesContext *>(hwFrames->data);
				frames->format = AV_PIX_FMT_VAAPI;
				frames->sw_format = choice.format;
				frames->width = width;
				frames->height = height;
				frames->initial_pool_size = 8;
				result = av_hwframe_ctx_init(hwFrames);
			}
			if (result >= 0) {
				context->pix_fmt = AV_PIX_FMT_VAAPI;
				context->hw_frames_ctx = av_buffer_ref(hwFrames);
			}
		}
		if (result >= 0)
			result = avcodec_open2(context, codec, nullptr);
		if (result < 0) {
			*why = avError(result);
			avcodec_free_context(&context);
			av_buffer_unref(&hwFrames);
			av_buffer_unref(&hwDevice);
			return false;
		}
		m_encoder = context;
		m_hwDevice = hwDevice;
		m_hwFrames = hwFrames;
		m_encoderFormat = choice.format;
		return true;
	}

	// Sends one picture (or, with nullptr, the end) to the encoder and stores what comes out.
	bool encode(AVFrame *picture)
	{
		int result = avcodec_send_frame(m_encoder, picture);
		if (result < 0 && result != AVERROR_EOF) {
			fail(QStringLiteral("Compressing the recording failed: %1").arg(avError(result)));
			return false;
		}
		AVPacket *packet = av_packet_alloc();
		bool ok = true;
		while (ok && avcodec_receive_packet(m_encoder, packet) >= 0) {
			ok = store(packet, m_encoder->time_base);
			av_packet_unref(packet);
		}
		av_packet_free(&packet);
		return ok;
	}

	// A finished picture, to be compressed here.
	bool writeFrame(const Job &job)
	{
		VideoFrame frame = job.frame.downloaded();
		AVPixelFormat sourceFormat = AV_PIX_FMT_NONE;
		switch (frame.layout()) {
		case VideoFrame::Layout::BGRX: sourceFormat = AV_PIX_FMT_BGR0; break;
		case VideoFrame::Layout::I420: sourceFormat = AV_PIX_FMT_YUV420P; break;
		case VideoFrame::Layout::NV12: sourceFormat = AV_PIX_FMT_NV12; break;
		default: return true; // nothing to draw from
		}
		// The encoders want even sizes: an odd last column or row is left out.
		const int width = frame.width() & ~1, height = frame.height() & ~1;
		if (width < 16 || height < 16)
			return true;
		if (m_stream && (width != m_encoder->width || height != m_encoder->height))
			closeFile(); // the screen changed its size: the recording goes on in a new file

		if (!m_stream) {
			QStringList tried;
			const auto setUp = [&](AVStream *stream) {
				for (const Encoder &choice : encodersFor(m_quality)) {
					QString why;
					if (openEncoder(choice, width, height, &why)) {
						m_encoderName = QString::fromLatin1(choice.name);
						return avcodec_parameters_from_context(stream->codecpar, m_encoder) >= 0;
					}
					tried.append(QStringLiteral("%1: %2").arg(QLatin1String(choice.name), why));
				}
				fail(QStringLiteral("No video encoder works here (%1)").arg(tried.join(QStringLiteral("; "))));
				return false;
			};
			// The description is filled in after the encoder is chosen, so open with a
			// placeholder and name it after.
			if (!openFile(setUp, QString()))
				return false;
			if (!tried.isEmpty())
				qCInfo(lcRecorder).noquote() << "Encoders that did not open:" << tried.join(QStringLiteral("; "));
			const bool h264 = m_encoder->codec_id == AV_CODEC_ID_H264;
			{
				std::lock_guard lock(m_mutex);
				m_description = h264 ? QStringLiteral("h264 (%1)").arg(m_encoderName) : m_encoderName;
			}
			m_notify();
			m_picture = av_frame_alloc();
			m_picture->format = m_encoderFormat;
			m_picture->width = width;
			m_picture->height = height;
			if (av_frame_get_buffer(m_picture, 0) < 0) {
				fail(QStringLiteral("Out of memory"));
				return false;
			}
		}

		// The mouse pointer, for pictures that come without one.
		QImage withPointer;
		const uchar *planes[4] = {};
		int strides[4] = {};
		if (!job.pointer.isNull() && sourceFormat == AV_PIX_FMT_BGR0) {
			withPointer = QImage(frame.plane(0), frame.width(), frame.height(), frame.stride(0), QImage::Format_RGB32).copy();
			QPainter painter(&withPointer);
			painter.drawImage(job.pointerAt, job.pointer);
			painter.end();
			planes[0] = withPointer.constBits();
			strides[0] = int(withPointer.bytesPerLine());
		} else {
			for (int plane = 0; plane < frame.planeCount() && plane < 4; ++plane) {
				planes[plane] = frame.plane(plane);
				strides[plane] = frame.stride(plane);
			}
		}

		const bool toRgb = m_encoderFormat == AV_PIX_FMT_GBRP;
		m_scaler = sws_getCachedContext(m_scaler, width, height, sourceFormat, width, height, m_encoderFormat, SWS_POINT, nullptr, nullptr, nullptr);
		if (!m_scaler) {
			fail(QStringLiteral("Cannot convert the pictures for the encoder"));
			return false;
		}
		if (!toRgb) {
			// Screen colours into video's narrower range, by the rules HD video uses.
			const int *rules = sws_getCoefficients(SWS_CS_ITU709);
			const bool sourceIsFull = sourceFormat == AV_PIX_FMT_BGR0 || frame.fullRange();
			sws_setColorspaceDetails(m_scaler, rules, sourceIsFull ? 1 : 0, rules, 0, 0, 1 << 16, 1 << 16);
		}
		if (av_frame_make_writable(m_picture) < 0) {
			fail(QStringLiteral("Out of memory"));
			return false;
		}
		sws_scale(m_scaler, planes, strides, 0, height, m_picture->data, m_picture->linesize);

		if (m_firstMs < 0)
			m_firstMs = job.ms;
		qint64 pts = job.ms - m_firstMs;
		if (pts <= m_lastFramePts)
			pts = m_lastFramePts + 1;
		m_lastFramePts = pts;
		m_picture->pts = pts;

		if (!m_hwFrames)
			return encode(m_picture);
		// VA-API: the picture goes into the GPU's memory first.
		AVFrame *onGpu = av_frame_alloc();
		int result = av_hwframe_get_buffer(m_hwFrames, onGpu, 0);
		if (result >= 0)
			result = av_hwframe_transfer_data(onGpu, m_picture, 0);
		bool ok = result >= 0;
		if (ok) {
			onGpu->pts = pts;
			ok = encode(onGpu);
		} else {
			fail(QStringLiteral("The GPU did not take a picture: %1").arg(avError(result)));
		}
		av_frame_free(&onGpu);
		return ok;
	}

	const QString m_path;
	const Quality m_quality;
	const int m_frameRate;
	const bool m_sound;
	const std::function<void()> m_notify;

	// Shared with the recorder's thread.
	mutable std::mutex m_mutex;
	std::condition_variable m_wake;
	std::deque<Job> m_jobs;
	int m_queuedFrames = 0;
	QString m_file, m_error, m_description;
	qint64 m_bytes = 0;

	// The writing thread's own.
	bool m_failed = false;
	int m_fileNumber = 0;
	qint64 m_bytesBefore = 0; // in the files already closed
	AVFormatContext *m_format = nullptr;
	AVStream *m_stream = nullptr;
	bool m_headerWritten = false;
	qint64 m_lastPts = -1;
	qint64 m_firstMs = -1;
	QByteArray m_sets;
	AVCodecID m_packetCodec = AV_CODEC_ID_NONE;
	AVCodecContext *m_encoder = nullptr;
	QString m_encoderName;
	AVPixelFormat m_encoderFormat = AV_PIX_FMT_NONE;
	AVBufferRef *m_hwDevice = nullptr, *m_hwFrames = nullptr;
	AVFrame *m_picture = nullptr;
	SwsContext *m_scaler = nullptr;
	qint64 m_lastFramePts = -1;
	double m_lastArrival = 0, m_evenTime = 0, m_pace = 1000.0 / 60;
	// Sound: a piece that arrives up to kSoundSlack ms late joins the one before; silence is
	// filled in only kSoundWait ms behind the pictures, so that it never takes a late piece's place.
	// Sound that has run kSoundAhead ms ahead of its time loses a piece.
	static constexpr qint64 kSoundSlack = 150, kSoundWait = 1000, kSoundAhead = 400;
	AVCodecContext *m_soundEncoder = nullptr;
	AVStream *m_soundStream = nullptr;
	AVFrame *m_soundFrame = nullptr;
	QByteArray m_soundPending; // not yet a whole piece for the encoder
	qint64 m_soundFrames = 0;  // of this file, taken in so far: where the next piece begins
	qint64 m_soundEncoded = 0; // of them, handed to the encoder
	qint64 m_lastMs = 0;       // the newest job's time

	std::thread m_thread; // last: it starts in the constructor and uses the rest
};

Recorder::Recorder(Device *device, VideoFeed *feed, QObject *parent) : QObject(parent), m_device(device), m_feed(feed)
{
	connect(device, &Device::videoPacket, this, &Recorder::onPacket);
	connect(device, &Device::videoFrame, this, &Recorder::onFrame);
	connect(device, &Device::audioChunk, this, &Recorder::onAudio);
	connect(device, &Device::pointerShapeChanged, this, [this](const QImage &shape, const QPoint &hotSpot) {
		m_pointer = shape;
		m_pointerHotSpot = hotSpot;
	});
	m_frameTimer.setSingleShot(true);
	connect(&m_frameTimer, &QTimer::timeout, this, &Recorder::queueFrame);
	m_stillTimer.setInterval(1000);
	connect(&m_stillTimer, &QTimer::timeout, this, [this] {
		m_latestQueued = false; // the same picture again: a second went by
		queueFrame();
	});
}

Recorder::~Recorder()
{
	stop();
}

bool Recorder::qualityFromName(const QString &name, Quality *quality)
{
	const QString wanted = name.trimmed().toLower();
	if (wanted.isEmpty() || wanted == QLatin1String("standard"))
		*quality = Quality::Standard;
	else if (wanted == QLatin1String("high"))
		*quality = Quality::High;
	else if (wanted == QLatin1String("lossless"))
		*quality = Quality::Lossless;
	else
		return false;
	return true;
}

QString Recorder::qualityName(Quality quality)
{
	switch (quality) {
	case Quality::Standard: return QStringLiteral("standard");
	case Quality::High: return QStringLiteral("high");
	case Quality::Lossless: return QStringLiteral("lossless");
	}
	return {};
}

QString Recorder::suggestedFileName(const QString &deviceName, const QString &suffix)
{
	QString name = deviceName;
	name.replace(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N}._-]+")), QStringLiteral("-"));
	return QStringLiteral("kvmux-%1-%2.%3").arg(name, QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd-HHmmss")), suffix);
}

qint64 Recorder::bytesWritten() const
{
	return m_writer ? m_writer->bytes() : 0;
}

QString Recorder::description() const
{
	return m_writer ? m_writer->description() : QString();
}

bool Recorder::start(const Options &options, QString *error)
{
	QString unused;
	if (!error)
		error = &unused;
	if (isRecording()) {
		*error = tr("A recording is already running");
		return false;
	}
	const QFileInfo info(options.path);
	const QString suffix = info.suffix().toLower();
	if (suffix != QLatin1String("mkv") && suffix != QLatin1String("mp4")) {
		*error = tr("The file's name must end in .mkv or .mp4");
		return false;
	}
	if (options.quality == Quality::Lossless && suffix != QLatin1String("mkv")) {
		*error = tr("A lossless recording needs a file that ends in .mkv");
		return false;
	}
	if (!info.dir().exists()) {
		*error = tr("There is no folder %1").arg(QDir::toNativeSeparators(info.dir().path()));
		return false;
	}

	// Pictures compressed here: 30 a second, 60 for the better qualities.
	const int frameRate = options.quality == Quality::Standard ? 30 : 60;
	m_frameInterval = 1000 / frameRate;
	m_file = info.absoluteFilePath();
	m_announced.clear();
	m_compressed = false;
	m_latest = {};
	m_latestQueued = true;
	m_lastQueuedAt = -m_frameInterval;
	m_clock.start();
	// The writer tells of news from its own thread: it is read here, in this one.
	m_sound = options.sound && m_device->capabilities().testFlag(Capability::Audio);
	if (m_sound)
		m_device->retainAudio();
	m_writer = std::make_unique<Writer>(m_file, options.quality, frameRate, m_sound,
		[this] { QMetaObject::invokeMethod(this, &Recorder::onWriterEvent, Qt::QueuedConnection); });

	// A screen that is still sends nothing more: start with what is on it now.
	if (m_feed->description() == QLatin1String("pictures"))
		onFrame(m_feed->latestFrame());
	return true;
}

void Recorder::stop()
{
	if (!m_writer)
		return;
	m_frameTimer.stop();
	m_stillTimer.stop();
	if (!m_compressed && m_latest.isValid()) {
		// The last picture once more, so that the file lasts until now.
		m_latestQueued = false;
		m_lastQueuedAt = -m_frameInterval;
		queueFrame();
		m_stillTimer.stop();
	}
	m_writer->finish();
	const QString error = m_writer->error();
	const QString written = m_writer->file();
	const bool nothing = written.isEmpty() && error.isEmpty();
	if (!written.isEmpty())
		m_file = written;
	m_writer.reset();
	m_latest = {};
	if (m_sound)
		m_device->releaseAudio();
	m_sound = false;
	emit stopped(m_file, nothing ? tr("No picture arrived, so nothing was recorded") : error);
}

void Recorder::setPointerPosition(double x, double y)
{
	m_pointerAt = QPointF(x, y);
}

void Recorder::onWriterEvent()
{
	if (!m_writer)
		return;
	if (!m_writer->error().isEmpty()) {
		stop();
		return;
	}
	// A file counts as started once it is known how the video gets into it.
	const QString now = m_writer->file();
	if (!now.isEmpty() && now != m_announced && !m_writer->description().isEmpty()) {
		m_file = m_announced = now;
		emit started(now);
	}
}

void Recorder::onPacket(const VideoPacket &packet)
{
	if (!m_writer)
		return;
	m_compressed = true;
	Writer::Job job;
	job.kind = Writer::Job::Kind::Packet;
	job.packet = packet;
	job.ms = m_clock.elapsed();
	if (packet.keyframe) {
		const VideoFrame decoded = m_feed->latestFrame();
		if (decoded.isValid())
			job.sizeHint = QSize(decoded.width(), decoded.height());
	}
	m_writer->push(std::move(job));
}

void Recorder::onAudio(const AudioChunk &chunk)
{
	if (!m_writer || !m_sound || chunk.samples.isEmpty())
		return;
	Writer::Job job;
	job.kind = Writer::Job::Kind::Audio;
	job.audio = chunk;
	job.ms = m_clock.elapsed();
	m_writer->push(std::move(job));
}

void Recorder::onFrame(const VideoFrame &frame)
{
	if (!m_writer || m_compressed || !frame.isValid())
		return;
	m_latest = frame;
	m_latestQueued = false;
	const qint64 wait = m_lastQueuedAt + m_frameInterval - m_clock.elapsed();
	if (wait <= 0)
		queueFrame();
	else if (!m_frameTimer.isActive())
		m_frameTimer.start(int(wait));
}

void Recorder::queueFrame()
{
	if (!m_writer || m_latestQueued || !m_latest.isValid())
		return;
	// An encoder that cannot keep up gets fewer pictures, not older ones.
	if (m_writer->queuedFrames() >= 3) {
		m_frameTimer.start(m_frameInterval);
		return;
	}
	Writer::Job job;
	job.kind = Writer::Job::Kind::Frame;
	job.frame = m_latest;
	job.ms = m_clock.elapsed();
	if (!m_pointer.isNull() && m_pointerAt.x() >= 0) {
		job.pointer = m_pointer;
		job.pointerAt = QPoint(qRound(m_pointerAt.x() * m_latest.width()), qRound(m_pointerAt.y() * m_latest.height())) - m_pointerHotSpot;
	}
	m_latestQueued = true;
	m_lastQueuedAt = job.ms;
	m_writer->push(std::move(job));
	m_stillTimer.start();
}

} // namespace kvmux
