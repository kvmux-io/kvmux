// SPDX-License-Identifier: Apache-2.0
#include "core/videoframe.h"

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>
}

namespace kvmux {

VideoFrame::VideoFrame(std::shared_ptr<AVFrame> frame) : m_frame(std::move(frame)) {}

VideoFrame::VideoFrame(const QImage &image)
	: m_image(image.format() == QImage::Format_RGB32 ? image : image.convertToFormat(QImage::Format_RGB32))
{
}

int VideoFrame::width() const { return m_frame ? m_frame->width : m_image.width(); }
int VideoFrame::height() const { return m_frame ? m_frame->height : m_image.height(); }

VideoFrame::Layout VideoFrame::layout() const
{
	if (!m_frame)
		return m_image.isNull() ? Layout::Invalid : Layout::BGRX;
	switch (m_frame->format) {
	case AV_PIX_FMT_YUV420P:
	case AV_PIX_FMT_YUVJ420P:
		return Layout::I420;
	case AV_PIX_FMT_NV12:
		return Layout::NV12;
	case AV_PIX_FMT_D3D11:
	case AV_PIX_FMT_VIDEOTOOLBOX:
		return Layout::Gpu;
	default:
		return Layout::Invalid;
	}
}

VideoFrame::GpuKind VideoFrame::gpuKind() const
{
	if (!m_frame)
		return GpuKind::None;
	switch (m_frame->format) {
	case AV_PIX_FMT_D3D11: return GpuKind::D3D11;
	case AV_PIX_FMT_VIDEOTOOLBOX: return GpuKind::VideoToolbox;
	default: return GpuKind::None;
	}
}

void *VideoFrame::gpuObject() const
{
	switch (gpuKind()) {
	case GpuKind::D3D11: return m_frame->data[0];
	case GpuKind::VideoToolbox: return m_frame->data[3];
	default: return nullptr;
	}
}

int VideoFrame::gpuIndex() const
{
	return gpuKind() == GpuKind::D3D11 ? int(reinterpret_cast<intptr_t>(m_frame->data[1])) : 0;
}

VideoFrame VideoFrame::downloaded() const
{
	if (layout() != Layout::Gpu)
		return *this;
	AVFrame *local = av_frame_alloc();
	if (av_hwframe_transfer_data(local, m_frame.get(), 0) < 0) {
		av_frame_free(&local);
		return {};
	}
	av_frame_copy_props(local, m_frame.get());
	VideoFrame result(std::shared_ptr<AVFrame>(local, [](AVFrame *frame) { av_frame_free(&frame); }));
	return result.layout() == Layout::Invalid ? VideoFrame() : result;
}

int VideoFrame::planeCount() const
{
	switch (layout()) {
	case Layout::I420: return 3;
	case Layout::NV12: return 2;
	case Layout::BGRX: return 1;
	default: return 0;
	}
}

const uchar *VideoFrame::plane(int index) const
{
	if (index < 0 || index >= planeCount())
		return nullptr;
	return m_frame ? m_frame->data[index] : m_image.constBits();
}

int VideoFrame::stride(int index) const
{
	if (index < 0 || index >= planeCount())
		return 0;
	return m_frame ? m_frame->linesize[index] : int(m_image.bytesPerLine());
}

int VideoFrame::planeHeight(int index) const
{
	if (index < 0 || index >= planeCount())
		return 0;
	return index == 0 ? height() : (height() + 1) / 2;
}

bool VideoFrame::fullRange() const
{
	return m_frame && (m_frame->format == AV_PIX_FMT_YUVJ420P || m_frame->color_range == AVCOL_RANGE_JPEG);
}

QImage VideoFrame::toImage() const
{
	if (layout() == Layout::Invalid)
		return {};
	if (layout() == Layout::Gpu)
		return downloaded().toImage();
	if (!m_frame)
		return m_image;
	const int w = m_frame->width, h = m_frame->height;
	// The J format is the same memory layout; the range goes in through the colourspace details.
	const AVPixelFormat source = m_frame->format == AV_PIX_FMT_YUVJ420P ? AV_PIX_FMT_YUV420P
																		 : static_cast<AVPixelFormat>(m_frame->format);
	SwsContext *sws = sws_getContext(w, h, source, w, h, AV_PIX_FMT_BGRA, SWS_BILINEAR, nullptr, nullptr, nullptr);
	if (!sws)
		return {};
	// Screens are BT.709; KVM encoders rarely say, and the default (BT.601) shifts the colours.
	const int *coefficients = sws_getCoefficients(SWS_CS_ITU709);
	sws_setColorspaceDetails(sws, coefficients, fullRange() ? 1 : 0, coefficients, 1, 0, 1 << 16, 1 << 16);

	QImage image(w, h, QImage::Format_RGB32);
	uint8_t *target[4] = {image.bits(), nullptr, nullptr, nullptr};
	int targetStride[4] = {static_cast<int>(image.bytesPerLine()), 0, 0, 0};
	sws_scale(sws, m_frame->data, m_frame->linesize, 0, h, target, targetStride);
	sws_freeContext(sws);
	return image;
}

} // namespace kvmux
