// SPDX-License-Identifier: Apache-2.0
#include "audioplayer.h"

#include <QAudioFormat>
#include <QAudioSink>
#include <QLoggingCategory>

Q_LOGGING_CATEGORY(lcAudio, "kvmux.audio")

using namespace kvmux;

namespace {
constexpr int kBytesPerSecond = kAudioRate * kAudioFrameBytes;
constexpr int kBytesPerMs = kBytesPerSecond / 1000;
constexpr int kBufferBytes = kBytesPerSecond / 4; // what the output holds at most: 250 ms
// The cushion: how much sound waits in the output when a piece arrives at its latest. It is
// what the listener hears as delay, so it is as small as the network's unevenness allows: it
// grows when the output ran empty, and shrinks again while that does not happen.
constexpr int kCushionStartMs = 30, kCushionMinMs = 20, kCushionMaxMs = 120;
constexpr int kCushionStepUpMs = 15, kCushionStepDownMs = 5;
constexpr int kWatchMs = 2000;    // how long the fill is watched before sound is cut
constexpr int kSlackMs = 15;      // more than this over the cushion is cut
constexpr int kCalmMs = 30000;    // without a gap for this long, the cushion shrinks a step
constexpr int kReportMs = 5000;
} // namespace

AudioPlayer::AudioPlayer(Device *device, QObject *parent) : QObject(parent), m_device(device)
{
	// KVMUX_AUDIO_TRIM=0 keeps every sample, to hear or measure what the cutting does.
	m_trim = qEnvironmentVariable("KVMUX_AUDIO_TRIM") != QLatin1String("0");
	connect(device, &Device::audioChunk, this, &AudioPlayer::onChunk);
	connect(&m_outputs, &QMediaDevices::audioOutputsChanged, this, [this] {
		// Headphones went in or out: the next piece opens whatever is the default now.
		closeOutput();
		m_failed = false;
	});
}

AudioPlayer::~AudioPlayer()
{
	setOn(false);
}

void AudioPlayer::setOn(bool on)
{
	if (on == m_on)
		return;
	m_on = on;
	if (on) {
		m_failed = false;
		m_device->retainAudio();
	} else {
		m_device->releaseAudio();
		closeOutput();
	}
}

void AudioPlayer::openOutput()
{
	QAudioFormat format;
	format.setSampleRate(kAudioRate);
	format.setChannelCount(kAudioChannels);
	format.setSampleFormat(QAudioFormat::Int16);
	const QAudioDevice output = QMediaDevices::defaultAudioOutput();
	if (output.isNull()) {
		qCInfo(lcAudio) << "This computer has no sound output";
		m_failed = true;
		return;
	}
	m_sink = std::make_unique<QAudioSink>(output, format);
	m_sink->setBufferSize(kBufferBytes);
	m_feed = m_sink->start();
	if (!m_feed || m_sink->error() != QAudio::NoError) {
		qCWarning(lcAudio).noquote() << "The sound output did not open:" << output.description();
		closeOutput();
		m_failed = true;
		return;
	}
	qCInfo(lcAudio).noquote() << "Playing on" << output.description();
}

void AudioPlayer::closeOutput()
{
	if (m_sink)
		m_sink->stop();
	m_sink.reset();
	m_feed = nullptr;
}

void AudioPlayer::onChunk(const AudioChunk &chunk)
{
	if (!m_on || m_failed)
		return;
	if (!m_sink) {
		openOutput();
		m_cushionMs = kCushionStartMs;
		m_lowest = -1;
		m_cut = 0;
		m_watch.start();
		m_calm.start();
		m_report.start();
		m_sinceSound.invalidate();
	}
	if (!m_feed)
		return;
	// What still waits to be played, just before this piece goes in: the delay a listener has
	// on top of the output's own.
	const qsizetype waiting = qMax<qsizetype>(0, m_sink->bufferSize() - m_sink->bytesFree());
	const bool afterPause = !m_sinceSound.isValid() || m_sinceSound.elapsed() > 500;
	m_sinceSound.start();
	if (waiting == 0) {
		// The output ran empty. After a pause in the sound that is as it should be; in the
		// middle of it, the pieces come less evenly than the cushion covers.
		if (!afterPause) {
			++m_gaps;
			m_cushionMs = qMin(kCushionMaxMs, m_cushionMs + kCushionStepUpMs);
			m_calm.start();
		}
		m_feed->write(QByteArray(m_cushionMs * kBytesPerMs, '\0'));
		m_lowest = -1;
		m_watch.start();
	} else {
		if (m_lowest < 0 || waiting < m_lowest)
			m_lowest = waiting;
		if (m_calm.elapsed() > kCalmMs) {
			m_cushionMs = qMax(kCushionMinMs, m_cushionMs - kCushionStepDownMs);
			m_calm.start();
		}
		// More waited than the cushion asks, the whole time: the surplus is delay and nothing
		// else (a stall that ended, or this computer's output running a little slower than the
		// machine's sound). It is cut out: late sound is worse than a missing moment.
		if (m_watch.elapsed() >= kWatchMs) {
			const qsizetype surplus = m_lowest - qsizetype(m_cushionMs) * kBytesPerMs;
			if (m_trim && surplus > kSlackMs * kBytesPerMs)
				m_cut = surplus - surplus % kAudioFrameBytes;
			m_lowest = -1;
			m_watch.start();
		}
	}
	m_fillSum += waiting / kBytesPerMs;
	m_fillMax = qMax(m_fillMax, int(waiting / kBytesPerMs));
	++m_pieces;

	QByteArray samples = chunk.samples;
	if (m_cut > 0) {
		const qsizetype now = qMin(m_cut, samples.size());
		samples = samples.mid(now);
		m_cut -= now;
		m_cutTotal += now;
	}
	if (!samples.isEmpty() && m_sink->bytesFree() >= samples.size())
		m_feed->write(samples);
	else if (!samples.isEmpty())
		++m_overflows;

	if (m_report.elapsed() >= kReportMs && m_pieces > 0) {
		qCInfo(lcAudio).noquote() << QStringLiteral("waiting before each piece: %1 ms on average, %2 ms at most; cushion %3 ms; gaps %4; cut %5 ms; did not fit %6")
			.arg(m_fillSum / m_pieces).arg(m_fillMax).arg(m_cushionMs).arg(m_gaps).arg(m_cutTotal / kBytesPerMs).arg(m_overflows);
		m_fillSum = 0;
		m_fillMax = 0;
		m_pieces = 0;
		m_gaps = 0;
		m_cutTotal = 0;
		m_overflows = 0;
		m_report.start();
	}
}
