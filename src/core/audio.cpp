// SPDX-License-Identifier: Apache-2.0
#include "core/audio.h"

#include <cstring>

namespace kvmux {

void AudioResampler::reset(int rate, int channels)
{
	m_rate = rate > 0 ? rate : kAudioRate;
	m_channels = channels == 1 ? 1 : 2;
	m_position = 0;
	m_last[0] = m_last[1] = 0;
}

AudioChunk AudioResampler::convert(const qint16 *samples, qsizetype frames)
{
	AudioChunk chunk;
	if (frames <= 0)
		return chunk;
	const auto left = [&](qsizetype frame) { return frame < 0 ? m_last[0] : samples[frame * m_channels]; };
	const auto right = [&](qsizetype frame) {
		return frame < 0 ? m_last[1] : samples[frame * m_channels + (m_channels == 2 ? 1 : 0)];
	};
	if (m_rate == kAudioRate) {
		chunk.samples.resize(frames * kAudioFrameBytes);
		auto *out = reinterpret_cast<qint16 *>(chunk.samples.data());
		if (m_channels == 2) {
			memcpy(out, samples, size_t(frames) * kAudioFrameBytes);
		} else {
			for (qsizetype frame = 0; frame < frames; ++frame)
				out[frame * 2] = out[frame * 2 + 1] = samples[frame];
		}
		return chunk;
	}
	// Another rate: each output sample lies between two input samples and takes its share of
	// both. Position 0 is the first frame of this call; -1 the last of the call before.
	const double step = double(m_rate) / kAudioRate;
	chunk.samples.reserve(qsizetype(frames / step + 2) * kAudioFrameBytes);
	double position = m_position;
	while (position < double(frames - 1)) {
		const auto before = qsizetype(position < 0 ? -1 : position);
		const double share = position - double(before);
		const qint16 pair[2] = {
			qint16(left(before) + (left(before + 1) - left(before)) * share),
			qint16(right(before) + (right(before + 1) - right(before)) * share),
		};
		chunk.samples.append(reinterpret_cast<const char *>(pair), kAudioFrameBytes);
		position += step;
	}
	m_last[0] = left(frames - 1);
	m_last[1] = right(frames - 1);
	m_position = position - double(frames);
	return chunk;
}

} // namespace kvmux
