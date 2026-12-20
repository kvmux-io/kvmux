// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "gpuimport.h"

#include "core/videoframe.h"

#include <QRhiWidget>

#include <rhi/qrhi.h>

#include <array>
#include <memory>

// Draws a device's picture with the GPU: fitted into the widget, bars on two sides. It takes
// the picture in every layout a VideoFrame has, converts the colours in a shader, and draws
// pictures that are still on the GPU from there where the graphics API allows it.
class VideoSurface : public QRhiWidget {
	Q_OBJECT
public:
	explicit VideoSurface(QWidget *parent = nullptr);
	~VideoSurface() override;

	void setFrame(const kvmux::VideoFrame &frame);
	// The last picture was drawn from the GPU that decoded it.
	bool drawsFromGpu() const { return m_fromGpu; }

signals:
	// GPU pictures cannot be drawn here: send them in system memory from now on.
	void gpuPicturesUnusable();

protected:
	void initialize(QRhiCommandBuffer *commands) override;
	void render(QRhiCommandBuffer *commands) override;
	void releaseResources() override;

private:
	bool prepare(QRhiResourceUpdateBatch *updates);
	bool prepareFromMemory(const kvmux::VideoFrame &frame, QRhiResourceUpdateBatch *updates);
	QRhiTexture *plane(int index, QRhiTexture::Format format, const QSize &size);
	void bind(QRhiTexture *first, QRhiTexture *second, QRhiTexture *third);

	QRhi *m_rhi = nullptr;
	std::unique_ptr<QRhiBuffer> m_vertices;
	std::unique_ptr<QRhiBuffer> m_settings;
	std::unique_ptr<QRhiSampler> m_sampler;
	std::unique_ptr<QRhiTexture> m_blank;
	std::unique_ptr<QRhiShaderResourceBindings> m_bindings;
	std::unique_ptr<QRhiGraphicsPipeline> m_pipeline;
	std::array<std::unique_ptr<QRhiTexture>, 3> m_planes;
	std::array<QRhiTexture *, 3> m_bound = {};
	std::unique_ptr<GpuImport> m_import;

	kvmux::VideoFrame m_frame;
	bool m_frameChanged = false;
	bool m_ready = false; // the textures hold a picture
	bool m_fromGpu = false;
	bool m_gpuFailed = false;
	int m_mode = 0;
	QSize m_pictureSize;
	QSizeF m_used = {1, 1};
	bool m_fullRange = false;
};
