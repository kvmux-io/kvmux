// SPDX-License-Identifier: Apache-2.0
#include "gpuimport.h"

#include <rhi/qrhi.h>
#include <rhi/qrhi_platform.h>

#import <CoreVideo/CoreVideo.h>
#import <Metal/Metal.h>

#include <array>

namespace {

// VideoToolbox decodes into pixel buffers the GPU already holds. Core Video hands out each of
// their two planes as a Metal texture, with no copy at all.
class MetalImport : public GpuImport {
public:
	explicit MetalImport(QRhi *rhi) : m_rhi(rhi) {}

	~MetalImport() override
	{
		for (Held &held : m_held)
			held.release();
		if (m_cache)
			CFRelease(m_cache);
	}

	bool import(const kvmux::VideoFrame &frame, Planes *planes) override
	{
		if (frame.gpuKind() != kvmux::VideoFrame::GpuKind::VideoToolbox)
			return false;
		auto buffer = static_cast<CVPixelBufferRef>(frame.gpuObject());
		const OSType format = CVPixelBufferGetPixelFormatType(buffer);
		if (format != kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange
			&& format != kCVPixelFormatType_420YpCbCr8BiPlanarFullRange)
			return false;
		if (!m_cache) {
			const auto *native = static_cast<const QRhiMetalNativeHandles *>(m_rhi->nativeHandles());
			if (CVMetalTextureCacheCreate(kCFAllocatorDefault, nil, (id<MTLDevice>)native->dev, nil, &m_cache)
				!= kCVReturnSuccess)
				return false;
		}

		// What the GPU may still be drawing stays alive for one more picture.
		m_held[1].release();
		m_held[1] = std::move(m_held[0]);
		m_held[0] = Held();
		Held &held = m_held[0];
		held.frame = frame;
		const MTLPixelFormat formats[2] = {MTLPixelFormatR8Unorm, MTLPixelFormatRG8Unorm};
		const QRhiTexture::Format rhiFormats[2] = {QRhiTexture::R8, QRhiTexture::RG8};
		for (int plane = 0; plane < 2; ++plane) {
			const size_t width = CVPixelBufferGetWidthOfPlane(buffer, size_t(plane));
			const size_t height = CVPixelBufferGetHeightOfPlane(buffer, size_t(plane));
			if (CVMetalTextureCacheCreateTextureFromImage(kCFAllocatorDefault, m_cache, buffer, nil,
					formats[plane], width, height, size_t(plane), &held.source[plane]) != kCVReturnSuccess)
				return false;
			id<MTLTexture> texture = CVMetalTextureGetTexture(held.source[plane]);
			if (!texture)
				return false;
			held.texture[plane].reset(m_rhi->newTexture(rhiFormats[plane], QSize(int(width), int(height))));
			if (!held.texture[plane]->createFrom({quint64(reinterpret_cast<quintptr>(texture)), 0}))
				return false;
		}
		planes->luma = held.texture[0].get();
		planes->chroma = held.texture[1].get();
		planes->textureSize = held.texture[0]->pixelSize();
		return true;
	}

private:
	struct Held {
		kvmux::VideoFrame frame;
		CVMetalTextureRef source[2] = {nullptr, nullptr};
		std::unique_ptr<QRhiTexture> texture[2];

		void release()
		{
			for (int plane = 0; plane < 2; ++plane) {
				texture[plane].reset();
				if (source[plane])
					CFRelease(source[plane]);
				source[plane] = nullptr;
			}
			frame = {};
		}
	};

	QRhi *m_rhi = nullptr;
	CVMetalTextureCacheRef m_cache = nullptr;
	std::array<Held, 2> m_held;
};

} // namespace

std::unique_ptr<GpuImport> createMetalImport(QRhi *rhi) { return std::make_unique<MetalImport>(rhi); }
