#pragma once

#include <QImage>
#include <QMetaType>

#include <memory>

struct AVFrame;

namespace kvmux {

// One picture in system memory, shared and immutable. Either 8-bit 4:2:0 from the decoder, in
// one of two layouts, or 32-bit BGRX from a device that delivers finished pictures (a VNC
// framebuffer). A front end handles these three cases and needs no FFmpeg headers.
class VideoFrame {
public:
	enum class Layout {
		Invalid,
		I420, // three planes: Y, U, V
		NV12, // two planes: Y, interleaved UV
		BGRX, // one plane, four bytes a pixel: blue, green, red, unused (QImage::Format_RGB32)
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

	// An RGB copy, for screenshots. Not for the display path: it converts on the CPU.
	QImage toImage() const;

private:
	std::shared_ptr<AVFrame> m_frame;
	QImage m_image;
};

} // namespace kvmux

Q_DECLARE_METATYPE(kvmux::VideoFrame)
