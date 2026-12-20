// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/types.h"
#include "core/videoframe.h"

#include <QObject>

#include <memory>

namespace kvmux {

// Decodes a device's video packets on its own thread, with the GPU where it can.
//
// Built for low delay, not for completeness: it keeps only the newest picture, and when packets
// arrive faster than it decodes, it drops to the next key frame instead of falling behind.
// Every public function is safe from any thread.
class VideoDecoder : public QObject {
	Q_OBJECT
public:
	struct Stats {
		quint64 packets = 0;
		quint64 frames = 0;
		quint64 dropped = 0; // packets skipped while waiting for a key frame
		quint64 errors = 0;
	};

	explicit VideoDecoder(QObject *parent = nullptr);
	~VideoDecoder() override;

	void push(const VideoPacket &packet);
	void reset(); // forget the stream; the next key frame starts a new one
	// Leave pictures on the GPU that decoded them (VideoFrame::Layout::Gpu) where a renderer can
	// draw them from there: Direct3D 11 and VideoToolbox. Off by default: pictures arrive in
	// system memory.
	void setKeepOnGpu(bool keep);

	VideoFrame latestFrame() const;
	Stats stats() const;
	QString decoderName() const; // for example "h264 (d3d11va)"; empty before the first packet

signals:
	// latestFrame() has a new picture. Sent once until latestFrame() is called, so a slow
	// receiver gets the newest picture, not a queue of old ones.
	void frameReady();
	void decoderChanged(const QString &name);

private:
	struct Impl;
	std::unique_ptr<Impl> d;
};

} // namespace kvmux
