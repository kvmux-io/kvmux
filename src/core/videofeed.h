// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/device.h"
#include "core/videodecoder.h"

#include <QObject>

namespace kvmux {

// The pictures of one device, however it delivers them: compressed packets go through a
// decoder, finished pictures are passed on. Front ends use this and need not know which.
class VideoFeed : public QObject {
	Q_OBJECT
public:
	struct Stats {
		quint64 frames = 0;
		quint64 dropped = 0; // packets the decoder skipped while waiting for a key frame
		quint64 errors = 0;
	};

	explicit VideoFeed(Device *device, QObject *parent = nullptr);

	// See VideoDecoder::setKeepOnGpu. Only for a front end whose renderer draws GPU pictures.
	void setKeepOnGpu(bool keep) { m_decoder.setKeepOnGpu(keep); }

	VideoFrame latestFrame() const;
	Stats stats() const;
	// How the pictures are made, for a status line: "h264 (d3d11va)", or "pictures" for a
	// device that sends them finished. Empty before the first one.
	QString description() const;

signals:
	// latestFrame() has a new picture.
	void frameReady();

private:
	VideoDecoder m_decoder;
	VideoFrame m_direct;
	quint64 m_directFrames = 0;
};

} // namespace kvmux
