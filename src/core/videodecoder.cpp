// SPDX-License-Identifier: Apache-2.0
#include "core/videodecoder.h"

#include <QLoggingCategory>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

Q_LOGGING_CATEGORY(lcDecoder, "kvmux.decoder")

namespace kvmux {

namespace {

const int kMaxQueued = 120;      // packets; more means the decoder cannot keep up
const int kHardwareFailures = 8; // decode errors in a row before giving up on the GPU

AVCodecID codecId(Codec codec)
{
	switch (codec) {
	case Codec::H264: return AV_CODEC_ID_H264;
	case Codec::H265: return AV_CODEC_ID_HEVC;
	case Codec::Mjpeg: return AV_CODEC_ID_MJPEG;
	}
	return AV_CODEC_ID_NONE;
}

// The GPU decoders to try, best first, per platform.
QList<AVHWDeviceType> hardwareTypes()
{
#if defined(Q_OS_WIN)
	return {AV_HWDEVICE_TYPE_D3D11VA, AV_HWDEVICE_TYPE_DXVA2};
#elif defined(Q_OS_MACOS)
	return {AV_HWDEVICE_TYPE_VIDEOTOOLBOX};
#else
	return {AV_HWDEVICE_TYPE_VAAPI};
#endif
}

void freeFrame(AVFrame *frame) { av_frame_free(&frame); }

} // namespace

struct VideoDecoder::Impl {
	VideoDecoder *q = nullptr;
	std::thread thread;

	// Guarded by mutex.
	std::mutex mutex;
	std::condition_variable wake;
	std::deque<VideoPacket> queue;
	bool quit = false;
	bool resetRequested = false;
	bool dropUntilKey = true;
	Stats stats;
	QString name;

	// Guarded by frameMutex.
	mutable std::mutex frameMutex;
	VideoFrame latest;
	std::atomic<bool> notified{false};
	std::atomic<bool> keepOnGpu{false};

	// The decoding thread's own.
	AVCodecContext *context = nullptr;
	AVPixelFormat hardwareFormat = AV_PIX_FMT_NONE;
	Codec codec = Codec::H264;
	SwsContext *converter = nullptr;
	bool hardwareAllowed = qEnvironmentVariable("KVMUX_HWDEC") != QLatin1String("0");
	int failuresInARow = 0;

	void run();
	bool open(Codec codec);
	void close();
	void decode(const VideoPacket &packet);
	AVFrame *normalised(AVFrame *frame);
	void publish(AVFrame *frame);
	bool canStayOnGpu(const AVFrame *frame) const;
	void count(quint64 Stats::*field);

	static AVPixelFormat chooseFormat(AVCodecContext *context, const AVPixelFormat *formats);
};

// FFmpeg asks which of the formats it can produce we want: the GPU one when it is offered,
// otherwise the first software one.
AVPixelFormat VideoDecoder::Impl::chooseFormat(AVCodecContext *context, const AVPixelFormat *formats)
{
	const auto *self = static_cast<const Impl *>(context->opaque);
	for (const AVPixelFormat *format = formats; *format != AV_PIX_FMT_NONE; ++format) {
		if (*format == self->hardwareFormat)
			return *format;
	}
	for (const AVPixelFormat *format = formats; *format != AV_PIX_FMT_NONE; ++format) {
		const AVPixFmtDescriptor *description = av_pix_fmt_desc_get(*format);
		if (description && !(description->flags & AV_PIX_FMT_FLAG_HWACCEL))
			return *format;
	}
	return AV_PIX_FMT_NONE;
}

void VideoDecoder::Impl::count(quint64 Stats::*field)
{
	std::lock_guard lock(mutex);
	++(stats.*field);
}

bool VideoDecoder::Impl::open(Codec wanted)
{
	close();
	codec = wanted;
	const AVCodec *decoder = avcodec_find_decoder(codecId(wanted));
	if (!decoder) {
		qCWarning(lcDecoder) << "this FFmpeg has no decoder for codec" << int(wanted);
		return false;
	}
	context = avcodec_alloc_context3(decoder);
	context->flags |= AV_CODEC_FLAG_LOW_DELAY;
	// Frame threads add one picture of delay per thread; slice threads add none.
	context->thread_type = FF_THREAD_SLICE;
	context->thread_count = 4;
	context->opaque = this;
	// Pictures that stay on the GPU are held a little longer (the newest, and the one on screen).
	context->extra_hw_frames = 4;

	QString label = QString::fromLatin1(decoder->name);
	hardwareFormat = AV_PIX_FMT_NONE;
	if (hardwareAllowed) {
		for (AVHWDeviceType type : hardwareTypes()) {
			AVPixelFormat format = AV_PIX_FMT_NONE;
			for (int i = 0;; ++i) {
				const AVCodecHWConfig *config = avcodec_get_hw_config(decoder, i);
				if (!config)
					break;
				if ((config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) && config->device_type == type) {
					format = config->pix_fmt;
					break;
				}
			}
			if (format == AV_PIX_FMT_NONE)
				continue;
			AVBufferRef *device = nullptr;
			if (av_hwdevice_ctx_create(&device, type, nullptr, nullptr, 0) < 0)
				continue;
			context->hw_device_ctx = device; // the context owns it now
			context->get_format = &Impl::chooseFormat;
			hardwareFormat = format;
			label += QStringLiteral(" (%1)").arg(QLatin1String(av_hwdevice_get_type_name(type)));
			break;
		}
	}
	if (hardwareFormat == AV_PIX_FMT_NONE)
		label += QStringLiteral(" (software)");

	if (avcodec_open2(context, decoder, nullptr) < 0) {
		qCWarning(lcDecoder) << "cannot open decoder" << label;
		close();
		return false;
	}
	failuresInARow = 0;
	{
		std::lock_guard lock(mutex);
		name = label;
	}
	qCInfo(lcDecoder) << "decoder:" << label;
	emit q->decoderChanged(label);
	return true;
}

void VideoDecoder::Impl::close()
{
	if (context)
		avcodec_free_context(&context);
	if (converter) {
		sws_freeContext(converter);
		converter = nullptr;
	}
	hardwareFormat = AV_PIX_FMT_NONE;
}

// Brings a decoded frame to one of VideoFrame's two layouts. Takes the frame; gives one back, or
// nullptr.
AVFrame *VideoDecoder::Impl::normalised(AVFrame *frame)
{
	if (frame->format == AV_PIX_FMT_YUV420P || frame->format == AV_PIX_FMT_YUVJ420P || frame->format == AV_PIX_FMT_NV12)
		return frame;

	// Anything else (10-bit, 4:2:2, 4:4:4): convert on the CPU. Rare for a KVM.
	AVFrame *target = av_frame_alloc();
	target->format = AV_PIX_FMT_YUV420P;
	target->width = frame->width;
	target->height = frame->height;
	if (av_frame_get_buffer(target, 0) < 0) {
		av_frame_free(&target);
		av_frame_free(&frame);
		return nullptr;
	}
	converter = sws_getCachedContext(converter, frame->width, frame->height, static_cast<AVPixelFormat>(frame->format),
		frame->width, frame->height, AV_PIX_FMT_YUV420P, SWS_BILINEAR, nullptr, nullptr, nullptr);
	if (!converter) {
		av_frame_free(&target);
		av_frame_free(&frame);
		return nullptr;
	}
	sws_scale(converter, frame->data, frame->linesize, 0, frame->height, target->data, target->linesize);
	av_frame_copy_props(target, frame);
	av_frame_free(&frame);
	return target;
}

// A GPU picture a renderer can use as it is: 8-bit 4:2:0 in the two APIs the renderers know.
bool VideoDecoder::Impl::canStayOnGpu(const AVFrame *frame) const
{
	if (!keepOnGpu || (frame->format != AV_PIX_FMT_D3D11 && frame->format != AV_PIX_FMT_VIDEOTOOLBOX))
		return false;
	if (!frame->hw_frames_ctx)
		return false;
	const auto *frames = reinterpret_cast<const AVHWFramesContext *>(frame->hw_frames_ctx->data);
	return frames->sw_format == AV_PIX_FMT_NV12;
}

void VideoDecoder::Impl::publish(AVFrame *frame)
{
	VideoFrame picture(std::shared_ptr<AVFrame>(frame, &freeFrame));
	{
		std::lock_guard lock(frameMutex);
		latest = std::move(picture);
	}
	count(&Stats::frames);
	if (!notified.exchange(true))
		emit q->frameReady();
}

void VideoDecoder::Impl::decode(const VideoPacket &packet)
{
	AVPacket *input = av_packet_alloc();
	if (av_new_packet(input, int(packet.data.size())) < 0) { // adds the padding FFmpeg requires
		av_packet_free(&input);
		return;
	}
	memcpy(input->data, packet.data.constData(), size_t(packet.data.size()));
	if (packet.keyframe)
		input->flags |= AV_PKT_FLAG_KEY;
	const int sent = avcodec_send_packet(context, input);
	av_packet_free(&input);

	bool failed = sent < 0 && sent != AVERROR(EAGAIN);
	while (!failed) {
		AVFrame *frame = av_frame_alloc();
		const int received = avcodec_receive_frame(context, frame);
		if (received < 0) {
			av_frame_free(&frame);
			failed = received != AVERROR(EAGAIN) && received != AVERROR_EOF;
			break;
		}
		if (frame->format == hardwareFormat && canStayOnGpu(frame)) {
			failuresInARow = 0;
			publish(frame);
			continue;
		}
		if (frame->format == hardwareFormat) {
			// The picture is in GPU memory, and nobody can draw it from there: bring it down.
			AVFrame *local = av_frame_alloc();
			if (av_hwframe_transfer_data(local, frame, 0) < 0) {
				av_frame_free(&local);
				av_frame_free(&frame);
				failed = true;
				break;
			}
			av_frame_copy_props(local, frame);
			av_frame_free(&frame);
			frame = local;
		}
		frame = normalised(frame);
		if (!frame) {
			failed = true;
			break;
		}
		failuresInARow = 0;
		publish(frame);
	}

	if (!failed)
		return;
	count(&Stats::errors);
	if (hardwareFormat != AV_PIX_FMT_NONE && ++failuresInARow >= kHardwareFailures) {
		qCWarning(lcDecoder) << "the GPU decoder keeps failing; using software";
		hardwareAllowed = false;
		close();
		std::lock_guard lock(mutex);
		dropUntilKey = true;
	}
}

void VideoDecoder::Impl::run()
{
	for (;;) {
		VideoPacket packet;
		{
			std::unique_lock lock(mutex);
			wake.wait(lock, [this] { return quit || resetRequested || !queue.empty(); });
			if (quit)
				break;
			if (resetRequested) {
				resetRequested = false;
				dropUntilKey = true;
				lock.unlock();
				close();
				continue;
			}
			packet = std::move(queue.front());
			queue.pop_front();
			++stats.packets;
			if (dropUntilKey) {
				if (!packet.keyframe) {
					++stats.dropped;
					continue;
				}
				dropUntilKey = false;
			}
		}
		if (context && packet.keyframe && codec == packet.codec && failuresInARow > 0)
			avcodec_flush_buffers(context);
		if (!context || codec != packet.codec) {
			if (!open(packet.codec)) {
				count(&Stats::errors);
				std::lock_guard lock(mutex);
				dropUntilKey = true;
				continue;
			}
		}
		decode(packet);
	}
	close();
}

VideoDecoder::VideoDecoder(QObject *parent) : QObject(parent), d(new Impl)
{
	qRegisterMetaType<kvmux::VideoPacket>();
	d->q = this;
	d->thread = std::thread([this] { d->run(); });
}

VideoDecoder::~VideoDecoder()
{
	{
		std::lock_guard lock(d->mutex);
		d->quit = true;
	}
	d->wake.notify_one();
	d->thread.join();
}

void VideoDecoder::push(const VideoPacket &packet)
{
	{
		std::lock_guard lock(d->mutex);
		if (int(d->queue.size()) >= kMaxQueued) {
			// Too far behind: what is queued is already old. Start again at a key frame.
			d->stats.dropped += d->queue.size();
			d->queue.clear();
			d->dropUntilKey = true;
		}
		d->queue.push_back(packet);
	}
	d->wake.notify_one();
}

void VideoDecoder::setKeepOnGpu(bool keep) { d->keepOnGpu = keep; }

void VideoDecoder::reset()
{
	{
		std::lock_guard lock(d->mutex);
		d->queue.clear();
		d->resetRequested = true;
	}
	d->wake.notify_one();
}

VideoFrame VideoDecoder::latestFrame() const
{
	std::lock_guard lock(d->frameMutex);
	d->notified = false;
	return d->latest;
}

VideoDecoder::Stats VideoDecoder::stats() const
{
	std::lock_guard lock(d->mutex);
	return d->stats;
}

QString VideoDecoder::decoderName() const
{
	std::lock_guard lock(d->mutex);
	return d->name;
}

} // namespace kvmux
