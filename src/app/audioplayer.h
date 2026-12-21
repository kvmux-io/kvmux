// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/device.h"

#include <QMediaDevices>
#include <QObject>

#include <memory>

class QAudioSink;
class QIODevice;

// Plays one device's sound on this computer's default output, while it is switched on. It holds
// the device's sound for that time (Device::retainAudio).
//
// The sound is played as it arrives, behind a short cushion that covers the unevenness of a
// network. When the pieces come faster than they play (a stall that ended), the surplus is
// dropped: late sound is worse than a missing moment.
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
};

