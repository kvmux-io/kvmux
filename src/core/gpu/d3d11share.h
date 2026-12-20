// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/videoframe.h"

#include <QSize>

#include <memory>

namespace kvmux {

// Windows only. Makes a picture that is on the decoder's Direct3D 11 device reachable from
// another Direct3D 11 device (a renderer's), without bringing it to system memory.
//
// The decoder's pictures are slices of a texture array that only its own device can read. This
// copies one slice, on the GPU, into a texture that is shared by handle and guarded by a keyed
// mutex (key 0). The other device opens the handle once, and takes the mutex while it reads.
class D3D11Share {
public:
	struct Picture {
		void *handle = nullptr;  // an NT handle to an NV12 ID3D11Texture2D; null: it failed
		quint64 generation = 0;  // changes when the handle names a new texture: open it again
		QSize textureSize;       // can be larger than the picture, which is its top left part
	};

	D3D11Share();
	~D3D11Share();

	// From any thread, but one at a time.
	Picture copy(const VideoFrame &frame);

private:
	struct Impl;
	std::unique_ptr<Impl> d;
};

} // namespace kvmux
