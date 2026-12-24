// SPDX-License-Identifier: Apache-2.0
#include "core/rfb/rfbh264.h"

#include <QLoggingCategory>

#include <algorithm>
#include <cstring>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

Q_DECLARE_LOGGING_CATEGORY(lcRfb)

namespace kvmux {

namespace {

// The encoding's own limit: a client keeps at most this many streams, and forgets the one that
// was used longest ago when a new rectangle comes.
constexpr size_t kMaxStreams = 64;

// Where the next start code (00 00 01) begins at or after from; data.size() when there is none.
qsizetype nextStartCode(const QByteArray &data, qsizetype from)
{
	const char *bytes = data.constData();
	for (qsizetype at = from; at + 3 <= data.size(); ++at) {
		if (bytes[at] == 0 && bytes[at + 1] == 0 && bytes[at + 2] == 1)
			return at;
	}
	return data.size();
}

} // namespace

QList<QByteArray> splitAnnexBPictures(const QByteArray &data)
{
	QList<QByteArray> pictures;
	qsizetype begin = 0;   // of the picture being gathered
	bool hasSlice = false; // it has picture data already
	qsizetype code = nextStartCode(data, 0);
	while (code < data.size()) {
		const qsizetype unit = code + 3;
		if (unit >= data.size())
			break;
		const int type = quint8(data.at(unit)) & 0x1f;
		const bool slice = type == 1 || type == 5;
		// A picture ends where the next one's first unit begins: a delimiter, a parameter set
		// or a note after picture data, or a slice that starts at the picture's first block
		// (its header then begins with a 1 bit).
		const bool firstSlice = slice && unit + 1 < data.size() && (quint8(data.at(unit + 1)) & 0x80);
		const bool opens = (type >= 6 && type <= 9) || firstSlice;
		if (hasSlice && opens) {
			// The zero byte of a four-byte start code belongs to the unit it starts.
			const qsizetype end = code > begin && data.at(code - 1) == 0 ? code - 1 : code;
			pictures.append(data.mid(begin, end - begin));
			begin = end;
			hasSlice = false;
		}
		hasSlice = hasSlice || slice;
		code = nextStartCode(data, unit);
	}
	if (hasSlice)
		pictures.append(data.mid(begin));
	return pictures;
}

struct RfbH264::Stream {
	AVCodecContext *context = nullptr;
	AVPacket *packet = nullptr;
	AVFrame *frame = nullptr;
	SwsContext *converter = nullptr;

	Stream()
	{
		const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_H264);
		if (!codec)
			return;
		context = avcodec_alloc_context3(codec);
		// Every picture out as soon as it is in: no waiting for later ones, and no frame
		// threads, which hold pictures back by their number.
		context->flags |= AV_CODEC_FLAG_LOW_DELAY;
		context->thread_type = FF_THREAD_SLICE;
		context->thread_count = 0;
		if (avcodec_open2(context, codec, nullptr) < 0) {
			avcodec_free_context(&context);
			return;
		}
		packet = av_packet_alloc();
		frame = av_frame_alloc();
	}

	~Stream()
	{
		sws_freeContext(converter);
		av_frame_free(&frame);
		av_packet_free(&packet);
		avcodec_free_context(&context);
	}

	// Decodes one picture; true when frame holds a new one.
	bool push(const QByteArray &picture)
	{
		if (!context || av_new_packet(packet, int(picture.size())) < 0) // adds the padding FFmpeg requires
			return false;
		memcpy(packet->data, picture.constData(), size_t(picture.size()));
		const int sent = avcodec_send_packet(context, packet);
		av_packet_unref(packet);
		if (sent < 0 && sent != AVERROR(EAGAIN))
			return false;
		bool got = false;
		for (;;) {
			AVFrame *next = av_frame_alloc();
			if (avcodec_receive_frame(context, next) < 0) {
				av_frame_free(&next);
				break;
			}
			av_frame_free(&frame);
			frame = next;
			got = true;
		}
		return got;
	}

	void draw(const QRect &rect, QImage *target)
	{
		// The coded picture is at least as large as the rectangle (an encoder may round its
		// size up): the rectangle is its top left part.
		const int width = std::min(frame->width, rect.width()), height = std::min(frame->height, rect.height());
		if (width <= 0 || height <= 0)
			return;
		converter = sws_getCachedContext(converter, frame->width, frame->height, AVPixelFormat(frame->format),
			frame->width, frame->height, AV_PIX_FMT_BGRA, SWS_POINT, nullptr, nullptr, nullptr);
		if (!converter)
			return;
		// What the stream says of its colours; one that says nothing is taken as the rule of
		// its size, as players do.
		const bool hd = frame->colorspace == AVCOL_SPC_BT709 || (frame->colorspace == AVCOL_SPC_UNSPECIFIED && frame->height >= 720);
		const int *rules = sws_getCoefficients(hd ? SWS_CS_ITU709 : SWS_CS_ITU601);
		const bool full = frame->color_range == AVCOL_RANGE_JPEG || frame->format == AV_PIX_FMT_YUVJ420P;
		sws_setColorspaceDetails(converter, rules, full ? 1 : 0, rules, 1, 0, 1 << 16, 1 << 16);
		if (frame->width == rect.width() && frame->height == rect.height()) {
			uint8_t *planes[4] = {target->scanLine(rect.y()) + qsizetype(rect.x()) * 4, nullptr, nullptr, nullptr};
			int strides[4] = {int(target->bytesPerLine()), 0, 0, 0};
			sws_scale(converter, frame->data, frame->linesize, 0, frame->height, planes, strides);
			return;
		}
		QImage whole(frame->width, frame->height, QImage::Format_RGB32);
		uint8_t *planes[4] = {whole.bits(), nullptr, nullptr, nullptr};
		int strides[4] = {int(whole.bytesPerLine()), 0, 0, 0};
		sws_scale(converter, frame->data, frame->linesize, 0, frame->height, planes, strides);
		for (int row = 0; row < height; ++row)
			memcpy(target->scanLine(rect.y() + row) + qsizetype(rect.x()) * 4, whole.constScanLine(row), size_t(width) * 4);
	}
};

RfbH264::RfbH264() = default;
RfbH264::~RfbH264() = default;

void RfbH264::reset()
{
	m_slots.clear();
	m_used = false;
}

bool RfbH264::decode(const QRect &rect, quint32 flags, const QByteArray &data, QImage *target)
{
	if (flags & ResetAllContexts)
		m_slots.clear();
	auto slot = std::find_if(m_slots.begin(), m_slots.end(), [&rect](const Slot &s) { return s.rect == rect; });
	if (slot != m_slots.end() && (flags & ResetContext)) {
		m_slots.erase(slot);
		slot = m_slots.end();
	}
	if (slot == m_slots.end()) {
		if (m_slots.size() >= kMaxStreams)
			m_slots.erase(std::min_element(m_slots.begin(), m_slots.end(), [](const Slot &a, const Slot &b) { return a.lastUsed < b.lastUsed; }));
		m_slots.push_back({rect, 0, std::make_unique<Stream>()});
		slot = m_slots.end() - 1;
	}
	slot->lastUsed = ++m_tick;
	if (data.isEmpty() || rect.isEmpty())
		return false;

	Stream &stream = *slot->stream;
	bool got = false;
	const QList<QByteArray> pictures = splitAnnexBPictures(data);
	for (const QByteArray &picture : pictures)
		got = stream.push(picture) || got;
	if (!got) {
		qCDebug(lcRfb) << "H.264: no picture from" << data.size() << "bytes in" << pictures.size() << "pieces";
		return false;
	}
	if (target->rect().contains(rect))
		stream.draw(rect, target);
	m_used = true;
	return true;
}

} // namespace kvmux
