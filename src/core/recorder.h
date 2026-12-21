// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/device.h"
#include "core/videofeed.h"

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

#include <memory>

namespace kvmux {

// Records what one device shows into a video file: Matroska (.mkv) or MP4 (.mp4), by the file's
// name.
//
// A device that sends compressed video (a KVM's H.264 or H.265) is recorded as it arrives: the
// same pictures, bit for bit, and next to no work for this computer. Such a recording begins
// with the stream's next key frame. A device that sends finished pictures (VNC, a remote
// desktop) has them compressed here, with the system's H.264 encoder where there is one and
// MPEG-4 otherwise; the quality says how many bits that may cost.
//
// The machine's sound goes into the file too, when the device has it (Capability::Audio) and
// the options ask for it: as AAC, or untouched in a lossless recording. Where the machine is
// silent, so is the file.
//
// A file holds pictures of one size. When the size changes, the recording goes on in a new
// file, with a number added to the name.
//
// The writing happens on a thread of the recorder's own; every function here is for the thread
// the recorder lives in, and returns at once except stop(), which waits until the file is whole.
class Recorder : public QObject {
	Q_OBJECT
public:
	// For pictures that are compressed here. Standard is for looking something up later; High
	// spends about three times the bits, for sharp text and clean movement; Lossless keeps
	// every pixel (Matroska only, and large).
	enum class Quality { Standard, High, Lossless };
	Q_ENUM(Quality)

	struct Options {
		QString path; // ends in .mkv or .mp4
		Quality quality = Quality::Standard;
		bool sound = true; // record the machine's sound, when the device has it
	};

	Recorder(Device *device, VideoFeed *feed, QObject *parent = nullptr);
	~Recorder() override;

	bool isRecording() const { return m_writer != nullptr; }
	// The file being written now; after the end, the last one.
	QString file() const { return m_file; }
	qint64 elapsedMs() const { return isRecording() ? m_clock.elapsed() : 0; }
	qint64 bytesWritten() const;
	// How the video gets into the file, for a status line: "h264, as it arrives" or
	// "h264 (h264_mf)". Empty until the first picture is in.
	QString description() const;

	// False, with a message, when the options cannot work: an unknown kind of file, a folder
	// that is not there. Problems that show later come with stopped().
	bool start(const Options &options, QString *error = nullptr);
	void stop();

	// For devices whose pictures have no mouse pointer in them: its shape (as in
	// Device::pointerShapeChanged; the recorder follows that signal itself) is drawn into the
	// recording at the place a front end names here, in 0..1 of the picture.
	void setPointerPosition(double x, double y);

	static bool qualityFromName(const QString &name, Quality *quality);
	static QString qualityName(Quality quality);
	// "kvmux-NAME-2026-01-31-141500.mkv": a file name for a recording that starts now.
	static QString suggestedFileName(const QString &deviceName, const QString &suffix = QStringLiteral("mkv"));

signals:
	void started(const QString &file);
	// The recording ended: because stop() was called (error is empty), or because it could not
	// go on.
	void stopped(const QString &file, const QString &error);

private:
	class Writer;

	void onPacket(const VideoPacket &packet);
	void onFrame(const VideoFrame &frame);
	void onAudio(const AudioChunk &chunk);
	void queueFrame();
	void onWriterEvent();

	Device *m_device = nullptr;
	VideoFeed *m_feed = nullptr;
	std::unique_ptr<Writer> m_writer;
	QString m_file;
	QString m_announced; // the file started() last told of
	QElapsedTimer m_clock;
	QTimer m_frameTimer; // thins out pictures that come faster than the recording takes them
	QTimer m_stillTimer; // repeats the last picture while nothing changes, so that time passes
	VideoFrame m_latest;
	bool m_latestQueued = true;
	qint64 m_lastQueuedAt = 0;
	int m_frameInterval = 33;
	bool m_compressed = false; // the device sends packets: they are what is recorded
	bool m_sound = false;      // this recording holds the device's sound
	QImage m_pointer;
	QPoint m_pointerHotSpot;
	QPointF m_pointerAt{-1, -1};
};

} // namespace kvmux
