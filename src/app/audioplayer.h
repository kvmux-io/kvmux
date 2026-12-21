// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/device.h"

#include <QElapsedTimer>
#include <QMediaDevices>
#include <QObject>

#include <memory>

class QAudioSink;
class QIODevice;

// Plays one device's sound on this computer's default output, while it is switched on. It holds
// the device's sound for that time (Device::retainAudio).
//
// The sound is played as it arrives, behind a cushion that covers the unevenness of a network
// and is kept as short as that allows, because it is delay against the picture. Sound that
// piles up behind it (a stall that ended, two clocks that differ) is cut out. The log category
// kvmux.audio tells how long the sound waits.
class AudioPlayer : public QObject {
	Q_OBJECT
public:
	explicit AudioPlayer(kvmux::Device *device, QObject *parent = nullptr);
	~AudioPlayer() override;

	bool isOn() const { return m_on; }
	void setOn(bool on);

private:
	void onChunk(const kvmux::AudioChunk &chunk);
	void openOutput();
	void closeOutput();

	kvmux::Device *m_device = nullptr;
	QMediaDevices m_outputs; // tells when the default output changes
	std::unique_ptr<QAudioSink> m_sink;
	QIODevice *m_feed = nullptr; // the sink's; what is written here is played
	bool m_on = false;
	bool m_failed = false; // this output did not open: wait for another before trying again
	bool m_trim = true;
	int m_cushionMs = 0;
	qsizetype m_lowest = -1; // the least that waited since m_watch started; -1: nothing seen yet
	qsizetype m_cut = 0;     // bytes still to leave out
	QElapsedTimer m_watch, m_calm, m_report, m_sinceSound;
	// For the log, since the last report.
	qint64 m_fillSum = 0, m_cutTotal = 0;
	int m_fillMax = 0, m_pieces = 0, m_gaps = 0, m_overflows = 0;
};

