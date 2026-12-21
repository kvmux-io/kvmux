// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/types.h"

namespace kvmux {

// Turns 16-bit sound of any rate, with one or two channels, into what an AudioChunk holds.
// It keeps its place between calls, so that pieces of one stream join without a click.
class AudioResampler {
public:
	// A new stream: forgets the last one's end.
	void reset(int rate, int channels);
	// samples: whole frames, interleaved, in this computer's byte order.
	AudioChunk convert(const qint16 *samples, qsizetype frames);

private:
	int m_rate = kAudioRate;
	int m_channels = kAudioChannels;
	double m_position = 0;    // of the next output sample, in input frames from this call's start
	qint16 m_last[2] = {0, 0}; // the frame before this call's first
};

} // namespace kvmux
