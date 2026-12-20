// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/videoframe.h"

#include <QSize>

#include <memory>

class QRhi;
class QRhiTexture;

// Draws pictures that are still on the GPU, without bringing them to system memory. One
// implementation per graphics API that can do it; none for the others, which get the pictures
// downloaded.
class GpuImport {
public:
	struct Planes {
		QRhiTexture *luma = nullptr;   // one channel
		QRhiTexture *chroma = nullptr; // two channels, half the size
		QSize textureSize;             // of luma; the picture is its top left part
	};

	virtual ~GpuImport() = default;

	// Gives textures that hold the picture, valid until the next call. False: this picture
	// cannot be drawn from the GPU.
	virtual bool import(const kvmux::VideoFrame &frame, Planes *planes) = 0;

	// Null when the QRhi's graphics API has no implementation.
	static std::unique_ptr<GpuImport> create(QRhi *rhi);
};
