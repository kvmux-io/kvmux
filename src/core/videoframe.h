#pragma once

#include <QImage>
#include <QMetaType>

#include <memory>

struct AVFrame;

namespace kvmux {

// One decoded picture in system memory, shared and immutable. Always 8-bit 4:2:0, in one of two
// layouts, so a front end handles two cases and needs no FFmpeg headers.
class VideoFrame {
public:
	enum class Layout {
		Invalid,
		I420, // three planes: Y, U, V
		NV12, // two planes: Y, interleaved UV
	};

	VideoFrame() = default;
	explicit VideoFrame(std::shared_ptr<AVFrame> frame);

	bool isValid() const { return m_frame != nullptr; }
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
};

} // namespace kvmux

Q_DECLARE_METATYPE(kvmux::VideoFrame)
