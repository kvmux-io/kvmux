// kvmux-cli: the core without windows. Each command is also a test of one path through it:
//
//   kvmux-cli snapshot --url https://kvm.example --password-file p.txt --insecure --out shot.png
//   kvmux-cli move 0.5 0.5 ...        mouse to the middle of the picture
//   kvmux-cli click 0.5 0.5 ...       move there, then a left click
//   kvmux-cli tap e0 e2 4c ...        press keys together (hex HID usages): Ctrl+Alt+Delete
//   kvmux-cli paste "some text" ...   type text
//
//   kvmux-cli latency ...             time mouse moves until they show in the picture
//
// The input commands also take --out, for a picture of the result.

#include "latency.h"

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
	parser.addPositionalArgument(QStringLiteral("command"), QStringLiteral("snapshot | move X Y | click X Y | tap USAGE... | paste TEXT | latency"));
	addDeviceOptions(parser);
	parser.addOptions({
		{QStringLiteral("out"), QStringLiteral("Picture file to write (snapshot: default snapshot.png)."), QStringLiteral("path")},
		{QStringLiteral("settle"), QStringLiteral("After an input command, wait this long before the picture (default: 800 ms)."), QStringLiteral("ms"), QStringLiteral("800")},
		{QStringLiteral("rounds"), QStringLiteral("latency: how many mouse moves to time (default: 20)."), QStringLiteral("n"), QStringLiteral("20")},
		{QStringLiteral("frames"), QStringLiteral("Decode this many pictures before saving (default: 30)."), QStringLiteral("n"), QStringLiteral("30")},
		{QStringLiteral("timeout"), QStringLiteral("Give up after this many seconds (default: 20)."), QStringLiteral("s"), QStringLiteral("20")},
	});
	parser.process(app);

	const QStringList arguments = parser.positionalArguments();
	const QString command = arguments.value(0);
	const bool isSnapshot = command == QLatin1String("snapshot");
	const int wantedArguments = command == QLatin1String("move") || command == QLatin1String("click") ? 3
		: command == QLatin1String("paste") ? 2 : command == QLatin1String("tap") ? -2
		: isSnapshot || command == QLatin1String("latency") ? 1 : 0;
	if (!wantedArguments || (wantedArguments > 0 ? arguments.size() != wantedArguments : arguments.size() < -wantedArguments))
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

	QString outPath = parser.value(QStringLiteral("out"));
	if (outPath.isEmpty() && isSnapshot)
		outPath = QStringLiteral("snapshot.png");
	const int settle = parser.value(QStringLiteral("settle")).toInt();
	qint64 inputDoneAt = -1; // input commands: when the input went out
	const quint64 wantedFrames = qMax(1, parser.value(QStringLiteral("frames")).toInt());
	VideoDecoder decoder;
	QElapsedTimer clock;
	clock.start();
	qint64 firstFrameAt = -1;

	QObject::connect(device, &Device::stateChanged, &app, [&](Device::State state, const QString &message) {
		err << clock.elapsed() << " ms: " << QVariant::fromValue(state).toString() << (message.isEmpty() ? "" : ": ") << message << Qt::endl;
		if (state == Device::State::Failed)
			QCoreApplication::exit(1);
		if (state != Device::State::Connected || isSnapshot || command == QLatin1String("latency"))
			return;
		int inputTime = 0;
		if (command == QLatin1String("move") || command == QLatin1String("click")) {
			device->sendMouseMoveAbsolute(arguments.at(1).toDouble(), arguments.at(2).toDouble());
			if (command == QLatin1String("click")) {
				QTimer::singleShot(60, device, [device] { device->sendMouseButton(MouseButton::Left, true); });
				QTimer::singleShot(120, device, [device] { device->sendMouseButton(MouseButton::Left, false); });
				inputTime = 120;
			}
		} else if (command == QLatin1String("tap")) {
			QList<quint16> usages;
			for (const QString &argument : arguments.mid(1))
				usages.append(argument.toUShort(nullptr, 16));
			device->tapKeys(usages);
			inputTime = int(usages.size()) * 60;
		} else {
			device->pasteText(arguments.at(1));
			inputTime = 200 + int(arguments.at(1).size()) * 30;
		}
		inputDoneAt = clock.elapsed() + inputTime;
		if (outPath.isEmpty())
			QTimer::singleShot(inputTime + settle, &app, [] { QCoreApplication::exit(0); });
	});
	QObject::connect(device, &Device::videoPacket, &decoder, &VideoDecoder::push, Qt::DirectConnection);
	QObject::connect(device, &Device::videoReset, &decoder, &VideoDecoder::reset, Qt::DirectConnection);
	QObject::connect(&decoder, &VideoDecoder::frameReady, &app, [&] {
		const VideoFrame frame = decoder.latestFrame();
		const VideoDecoder::Stats stats = decoder.stats();
		if (firstFrameAt < 0)
			firstFrameAt = clock.elapsed();
		if (outPath.isEmpty())
			return;
		if (isSnapshot ? stats.frames < wantedFrames : (inputDoneAt < 0 || clock.elapsed() < inputDoneAt + settle))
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

	if (command == QLatin1String("latency"))
		startLatencyTest(device, &decoder, qMax(1, parser.value(QStringLiteral("rounds")).toInt()));

	device->startVideo();
	device->open();
	const int result = app.exec();
	device->close();
	return result;
}
