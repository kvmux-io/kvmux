// kvmux-cli: the core without windows. For now one command, which is also the test of the whole
// path from login to decoded picture:
//
//   kvmux-cli snapshot --url https://kvm.example --password-file p.txt --insecure --out shot.png

#include "core/cmdline.h"
#include "core/device.h"
#include "core/driverregistry.h"
#include "core/videodecoder.h"

#include <QCommandLineParser>
#include <QElapsedTimer>
#include <QCoreApplication>
#include <QTextStream>
#include <QTimer>

using namespace kvmux;

int main(int argc, char *argv[])
{
	// No QGuiApplication: QImage needs none, and so no screen and no platform plugin either.
	QCoreApplication app(argc, argv);
	QCoreApplication::setApplicationName(QStringLiteral("kvmux-cli"));
	QTextStream out(stdout), err(stderr);

	QCommandLineParser parser;
	parser.setApplicationDescription(QStringLiteral("kvmux without windows."));
	parser.addHelpOption();
	parser.addPositionalArgument(QStringLiteral("command"), QStringLiteral("snapshot: save one picture of the device's screen."));
	addDeviceOptions(parser);
	parser.addOptions({
		{QStringLiteral("out"), QStringLiteral("Picture file to write (default: snapshot.png)."), QStringLiteral("path"), QStringLiteral("snapshot.png")},
		{QStringLiteral("frames"), QStringLiteral("Decode this many pictures before saving (default: 30)."), QStringLiteral("n"), QStringLiteral("30")},
		{QStringLiteral("timeout"), QStringLiteral("Give up after this many seconds (default: 20)."), QStringLiteral("s"), QStringLiteral("20")},
	});
	parser.process(app);

	if (parser.positionalArguments().value(0) != QLatin1String("snapshot"))
		parser.showHelp(2);

	registerBuiltinDrivers();
	QString error;
	const auto config = deviceFromOptions(parser, &error);
	if (!config) {
		err << (error.isEmpty() ? QStringLiteral("--url is required") : error) << Qt::endl;
		return 2;
	}
	Device *device = DriverRegistry::instance().create(*config, &app);
	if (!device) {
		err << "No driver named " << config->driver << Qt::endl;
		return 2;
	}

	const QString outPath = parser.value(QStringLiteral("out"));
	const quint64 wantedFrames = qMax(1, parser.value(QStringLiteral("frames")).toInt());
	VideoDecoder decoder;
	QElapsedTimer clock;
	clock.start();
	qint64 firstFrameAt = -1;

	QObject::connect(device, &Device::stateChanged, &app, [&](Device::State state, const QString &message) {
		err << clock.elapsed() << " ms: " << QVariant::fromValue(state).toString() << (message.isEmpty() ? "" : ": ") << message << Qt::endl;
		if (state == Device::State::Failed)
			QCoreApplication::exit(1);
	});
	QObject::connect(device, &Device::videoPacket, &decoder, &VideoDecoder::push, Qt::DirectConnection);
	QObject::connect(device, &Device::videoReset, &decoder, &VideoDecoder::reset, Qt::DirectConnection);
	QObject::connect(&decoder, &VideoDecoder::frameReady, &app, [&] {
		const VideoFrame frame = decoder.latestFrame();
		const VideoDecoder::Stats stats = decoder.stats();
		if (firstFrameAt < 0)
			firstFrameAt = clock.elapsed();
		if (stats.frames < wantedFrames)
			return;
		const QImage image = frame.toImage();
		if (image.isNull() || !image.save(outPath)) {
			err << "Cannot write " << outPath << Qt::endl;
			QCoreApplication::exit(1);
			return;
		}
		const double seconds = (clock.elapsed() - firstFrameAt) / 1000.0;
		out << outPath << ": " << frame.width() << "x" << frame.height()
			<< (frame.layout() == VideoFrame::Layout::NV12 ? " NV12" : " I420") << (frame.fullRange() ? " full range" : " video range")
			<< ", decoder " << decoder.decoderName() << ", first picture after " << firstFrameAt << " ms, "
			<< stats.frames << " pictures"
			<< (seconds > 0 ? QStringLiteral(" (%1 a second)").arg(stats.frames / seconds, 0, 'f', 1) : QString())
			<< ", " << stats.dropped << " packets dropped, " << stats.errors << " errors" << Qt::endl;
		QCoreApplication::exit(0);
	});

	QTimer::singleShot(parser.value(QStringLiteral("timeout")).toInt() * 1000, &app, [&] {
		const VideoDecoder::Stats stats = decoder.stats();
		err << "Timed out: " << stats.packets << " packets, " << stats.frames << " pictures, " << stats.errors << " errors" << Qt::endl;
		QCoreApplication::exit(1);
	});

	device->startVideo();
	device->open();
	const int result = app.exec();
	device->close();
	return result;
}
