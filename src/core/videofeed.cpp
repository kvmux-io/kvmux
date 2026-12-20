// SPDX-License-Identifier: Apache-2.0
#include "core/videofeed.h"

namespace kvmux {

VideoFeed::VideoFeed(Device *device, QObject *parent) : QObject(parent)
{
	// Packets go straight to the decoder's queue; pictures come back coalesced.
	connect(device, &Device::videoPacket, &m_decoder, &VideoDecoder::push, Qt::DirectConnection);
	connect(device, &Device::videoReset, &m_decoder, &VideoDecoder::reset, Qt::DirectConnection);
	connect(&m_decoder, &VideoDecoder::frameReady, this, &VideoFeed::frameReady);
	connect(device, &Device::videoFrame, this, [this](const VideoFrame &frame) {
		m_direct = frame;
		++m_directFrames;
		emit frameReady();
	});
	connect(device, &Device::videoReset, this, [this] { m_direct = {}; });
}

VideoFrame VideoFeed::latestFrame() const
{
	return m_direct.isValid() ? m_direct : m_decoder.latestFrame();
}

VideoFeed::Stats VideoFeed::stats() const
{
	const VideoDecoder::Stats decoder = m_decoder.stats();
	return {decoder.frames + m_directFrames, decoder.dropped, decoder.errors};
}

QString VideoFeed::description() const
{
	return m_directFrames ? QStringLiteral("pictures") : m_decoder.decoderName();
}

} // namespace kvmux
