// SPDX-License-Identifier: Apache-2.0
#include "audioplayer.h"

#include <QAudioFormat>
#include <QAudioSink>
#include <QLoggingCategory>

Q_LOGGING_CATEGORY(lcAudio, "kvmux.audio")

using namespace kvmux;

namespace {
constexpr int kBytesPerSecond = kAudioRate * kAudioFrameBytes;
constexpr int kBufferBytes = kBytesPerSecond / 4;   // what the output holds at most: 250 ms
constexpr int kCushionBytes = kBytesPerSecond / 20; // silence before the first piece: 50 ms
} // namespace

AudioPlayer::AudioPlayer(Device *device, QObject *parent) : QObject(parent), m_device(device)
{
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
	if (!m_sink)
		openOutput();
	if (!m_feed)
		return;
	const qsizetype room = m_sink->bytesFree();
	// The output ran empty (the start, or a pause in the sound): a little silence first, so
	// that the next pieces need not arrive to the millisecond.
	if (room >= m_sink->bufferSize() && room >= kCushionBytes + chunk.samples.size())
		m_feed->write(QByteArray(kCushionBytes, '\0'));
	if (m_sink->bytesFree() >= chunk.samples.size())
		m_feed->write(chunk.samples);
}

