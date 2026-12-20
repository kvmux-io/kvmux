// SPDX-License-Identifier: Apache-2.0
#include "latency.h"

#include "core/device.h"
#include "core/videofeed.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTextStream>
#include <QTimer>

#include <algorithm>
#include <memory>

using namespace kvmux;

namespace {

const int kPatch = 32;        // pixels, down and right of the pointer's tip
const int kThreshold = 1500;  // summed brightness change that counts as "the pointer is here"
const int kPause = 350;       // ms between rounds, for the picture to settle
const int kGiveUp = 2000;     // ms without seeing the pointer

struct Test {
	Device *device = nullptr;
	VideoFeed *decoder = nullptr;
	int rounds = 0;
	QPointF spots[2] = {{0.3, 0.45}, {0.7, 0.55}};
	int target = 0;
	bool waiting = false;
	QByteArray baseline;
	QElapsedTimer sent, sinceFrame;
	QList<qint64> delays, frameGaps;
	int missed = 0;

	// The brightness of the patch at a spot.
	static QByteArray patch(const VideoFrame &frame, const QPointF &spot)
	{
		const int x = qBound(0, int(spot.x() * frame.width()), frame.width() - kPatch);
		const int y = qBound(0, int(spot.y() * frame.height()), frame.height() - kPatch);
		QByteArray pixels;
		pixels.reserve(kPatch * kPatch);
		for (int row = 0; row < kPatch; ++row)
			pixels.append(reinterpret_cast<const char *>(frame.plane(0)) + qsizetype(y + row) * frame.stride(0) + x, kPatch);
		return pixels;
	}

	static int difference(const QByteArray &a, const QByteArray &b)
	{
		int sum = 0;
		for (qsizetype i = 0; i < a.size() && i < b.size(); ++i)
			sum += qAbs(int(uchar(a.at(i))) - int(uchar(b.at(i))));
		return sum;
	}

	void nextRound()
	{
		const VideoFrame frame = decoder->latestFrame();
		if (!frame.isValid())
			return;
		if (delays.size() + missed >= rounds) {
			report();
			return;
		}
		target = 1 - target;
		baseline = patch(frame, spots[target]); // the pointer is at the other spot now
		device->sendMouseMoveAbsolute(spots[target].x(), spots[target].y());
		sent.start();
		waiting = true;
	}

	void onFrame()
	{
		const VideoFrame frame = decoder->latestFrame();
		if (sinceFrame.isValid())
			frameGaps.append(sinceFrame.restart());
		else
			sinceFrame.start();
		if (!waiting || !frame.isValid())
			return;
		const qint64 elapsed = sent.elapsed();
		if (difference(patch(frame, spots[target]), baseline) >= kThreshold) {
			delays.append(elapsed);
		} else if (elapsed > kGiveUp) {
			++missed;
		} else {
			return;
		}
		waiting = false;
		QTimer::singleShot(kPause, device, [this] { nextRound(); });
	}

	void report()
	{
		QTextStream out(stdout);
		if (delays.isEmpty()) {
			out << "The pointer never showed up at the target (" << missed << " rounds). Is the screen awake, with a visible pointer?" << Qt::endl;
			QCoreApplication::exit(1);
			return;
		}
		std::sort(delays.begin(), delays.end());
		std::sort(frameGaps.begin(), frameGaps.end());
		out << "Mouse move to decoded picture, " << delays.size() << " rounds: median " << delays.at(delays.size() / 2)
			<< " ms, fastest " << delays.first() << " ms, slowest " << delays.last() << " ms";
		if (missed)
			out << ", " << missed << " missed";
		out << Qt::endl;
		if (!frameGaps.isEmpty())
			out << "Time between pictures: median " << frameGaps.at(frameGaps.size() / 2) << " ms, longest " << frameGaps.last()
				<< " ms. Decoder: " << decoder->description() << Qt::endl;
		QCoreApplication::exit(0);
	}
};

} // namespace

void startLatencyTest(Device *device, VideoFeed *decoder, int rounds)
{
	auto test = std::make_shared<Test>();
	test->device = device;
	test->decoder = decoder;
	test->rounds = rounds;
	QObject::connect(decoder, &VideoFeed::frameReady, device, [test] { test->onFrame(); });
	// Start once pictures flow: park the pointer on the first spot, then go.
	auto started = std::make_shared<bool>(false);
	QObject::connect(decoder, &VideoFeed::frameReady, device, [test, started] {
		if (*started || test->decoder->stats().frames < 30)
			return;
		*started = true;
		test->device->sendMouseMoveAbsolute(test->spots[0].x(), test->spots[0].y());
		QTimer::singleShot(600, test->device, [test] { test->nextRound(); });
	});
}
