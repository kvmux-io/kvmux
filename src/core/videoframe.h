// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QImage>
#include <QMetaType>

#include <memory>

struct AVFrame;

namespace kvmux {

// One picture, shared and immutable. In system memory it is 8-bit 4:2:0 from the decoder, in one
// of two layouts, or 32-bit BGRX from a device that delivers finished pictures (a VNC
// framebuffer). A picture can also still be on the GPU that decoded it (layout Gpu): a renderer
// that knows the graphics API draws it from there, and downloaded() brings it to system memory
// for everything else. A front end needs no FFmpeg headers for any of this.
class VideoFrame {
public:
	enum class Layout {
		Invalid,
		I420, // three planes: Y, U, V
		NV12, // two planes: Y, interleaved UV
		BGRX, // one plane, four bytes a pixel: blue, green, red, unused (QImage::Format_RGB32)
		Gpu,  // no planes here: see gpuKind()
	};
	enum class GpuKind {
		None,
		D3D11,        // gpuObject(): ID3D11Texture2D *, an NV12 texture array; gpuIndex(): the slice
		VideoToolbox, // gpuObject(): CVPixelBufferRef
	};

	VideoFrame() = default;
	explicit VideoFrame(std::shared_ptr<AVFrame> frame);
	// A picture a driver made itself. The image is shared, not copied: Format_RGB32, or it is
	// converted to that.
	explicit VideoFrame(const QImage &image);

	bool isValid() const { return m_frame != nullptr || !m_image.isNull(); }
	int width() const;
	int height() const;
	Layout layout() const;
	int planeCount() const;
	const uchar *plane(int index) const;
	int stride(int index) const;      // bytes per row, which can exceed the picture's width
	int planeHeight(int index) const; // rows
	bool fullRange() const;           // false: video range (16..235)

	GpuKind gpuKind() const;
	void *gpuObject() const;
	int gpuIndex() const;
	// The same picture in system memory: this one when it already is, otherwise a copy read
	// back from the GPU (invalid when that fails).
	VideoFrame downloaded() const;
	// For the core's own GPU helpers.
	const AVFrame *avFrame() const { return m_frame.get(); }

	// An RGB copy, for screenshots. Not for the display path: it converts on the CPU.
	QImage toImage() const;

private:
	std::shared_ptr<AVFrame> m_frame;
	QImage m_image;
};

} // namespace kvmux

Q_DECLARE_METATYPE(kvmux::VideoFrame)
