// SPDX-License-Identifier: Apache-2.0
// kvmux-cli: the core without windows. Each command is also a test of one path through it.
//
// A device is named either by --device NAME (a saved one, see "add"), or by --url with
// --password-file.
//
//   kvmux-cli add --name desk --url https://kvm.example --password-file p.txt   save a device
//   kvmux-cli devices                                                           list the saved ones
//   kvmux-cli remove desk
//   kvmux-cli snapshot --device desk --out shot.png      one picture of the screen
//   kvmux-cli record --device desk --out desk.mkv        a video of the screen, until Ctrl+C
//   kvmux-cli record --device desk --seconds 30 --quality high    (.mkv or .mp4; standard, high, lossless)
//   kvmux-cli move 0.5 0.5 --device desk                 mouse to the middle of the picture
//   kvmux-cli click 0.5 0.5 --device desk                move there, then a left click
//   kvmux-cli tap e0 e2 4c --device desk                 keys together (hex HID usages): Ctrl+Alt+Delete
//   kvmux-cli paste "some text" --device desk            type text
//   kvmux-cli media --device desk                        virtual media: the drive and the image store
//   kvmux-cli media upload boot.iso --device desk        (give --timeout for a large file)
//   kvmux-cli media insert boot.iso --device desk        the machine gets it as a CD
//   kvmux-cli media share --device desk                  the machine gets the whole store as a flash drive
//   kvmux-cli media eject --device desk
//   kvmux-cli media remove boot.iso --device desk
//   kvmux-cli stream --device desk                       how the device compresses its video
//   kvmux-cli stream h264_bitrate 8000 --device desk     sets one of those, on the device, for all who watch
//   kvmux-cli latency --device desk                      time mouse moves until they show in the picture
//   kvmux-cli actions --device desk                      the device's actions (added in the kvmux window)
//   kvmux-cli action "Power Cycle" --device desk         runs one
//   kvmux-cli mcp                                        an MCP server on standard input and output
//   kvmux-cli serve [--port N]                           an MCP server over HTTP, without windows
//
// The input commands also take --out, for a picture of the result. A device with a self-signed
// certificate needs --trust once, which pins that certificate.

#include "latency.h"
#include "mcpcommands.h"

#include "core/actionrunner.h"
#include "core/cmdline.h"
#include "core/device.h"
#include "core/devicestore.h"
#include "core/driverregistry.h"
#include "core/mcp/mcphttp.h"
#include "core/recorder.h"
#include "core/secretstore.h"
#include "core/terminal/terminal.h"
#include "core/tlstrust.h"
#include "core/videofeed.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTextStream>
#include <QTimer>

#include <atomic>
#include <csignal>

using namespace kvmux;

namespace {

QTextStream out(stdout), err(stderr);

std::atomic<bool> interrupted{false}; // Ctrl+C: record ends its file before the program ends

std::optional<DeviceConfig> findSaved(const DeviceStore &store, const QString &name)
{
	for (const DeviceConfig &config : store.devices()) {
		if (config.id == name || config.name.compare(name, Qt::CaseInsensitive) == 0)
			return config;
	}
	return std::nullopt;
}

// text: the input as typed on the command line, where \r is Enter, \n a line feed, \t a tab,
// \e Escape, \xHH any byte and \\ a backslash.
QByteArray unescaped(const QString &text)
{
	const QByteArray from = text.toUtf8();
	QByteArray to;
	for (qsizetype i = 0; i < from.size(); ++i) {
		const char c = from.at(i);
		if (c != '\\' || i + 1 >= from.size()) {
			to.append(c);
			continue;
		}
		const char next = from.at(++i);
		if (next == 'r')
			to.append('\r');
		else if (next == 'n')
			to.append('\n');
		else if (next == 't')
			to.append('\t');
		else if (next == 'e')
			to.append('\x1b');
		else if (next == 'x' && i + 2 < from.size()) {
			to.append(char(from.mid(i + 1, 2).toInt(nullptr, 16)));
			i += 2;
		} else
			to.append(next);
	}
	return to;
}

// How many positional arguments a command takes, the command included. Negative: at least that
// many. 0: no such command.
int argumentCount(const QString &command)
{
	if (command == QLatin1String("move") || command == QLatin1String("click"))
		return 3;
	if (command == QLatin1String("paste") || command == QLatin1String("remove") || command == QLatin1String("action"))
		return 2;
	if (command == QLatin1String("tap"))
		return -2;
	if (command == QLatin1String("stream") || command == QLatin1String("text"))
		return -1;
	if (command == QLatin1String("media"))
		return -1;
	if (command == QLatin1String("snapshot") || command == QLatin1String("record") || command == QLatin1String("latency") || command == QLatin1String("devices")
		|| command == QLatin1String("ports") || command == QLatin1String("actions")
		|| command == QLatin1String("add") || command == QLatin1String("mcp") || command == QLatin1String("serve"))
		return 1;
	return 0;
}

} // namespace

int main(int argc, char *argv[])
{
	// No QGuiApplication: QImage needs none, and so no screen and no platform plugin either.
	QCoreApplication app(argc, argv);
	QCoreApplication::setApplicationName(QStringLiteral("kvmux-cli"));

	QCommandLineParser parser;
	parser.setApplicationDescription(QStringLiteral("kvmux without windows."));
	parser.addHelpOption();
	parser.addPositionalArgument(QStringLiteral("command"),
		QStringLiteral("devices | add | remove NAME | ports | media [insert NAME | share | eject | upload FILE | remove NAME] | actions | action NAME | snapshot | record | move X Y | click X Y | tap USAGE... | paste TEXT | text [INPUT] | stream [NAME VALUE] | latency | mcp | serve"));
	addDeviceOptions(parser);
	parser.addOptions({
		{QStringLiteral("device"), QStringLiteral("A saved device, by name."), QStringLiteral("name")},
		{QStringLiteral("name"), QStringLiteral("add: the name to save the device under."), QStringLiteral("name")},
		{QStringLiteral("trust"), QStringLiteral("Trust the certificate the device shows, and remember it for a saved device.")},
		{QStringLiteral("out"), QStringLiteral("Picture file to write (snapshot: default snapshot.png). record: the video file, .mkv or .mp4 (default: a name with the device and the time, .mkv)."), QStringLiteral("path")},
		{QStringLiteral("seconds"), QStringLiteral("record: stop after this long (default: at Ctrl+C)."), QStringLiteral("s")},
		{QStringLiteral("no-sound"), QStringLiteral("record: leave the machine's sound out (default: it is recorded when the device has it).")},
		{QStringLiteral("quality"), QStringLiteral("record: standard, high or lossless, for pictures compressed here (default: standard). A KVM's own video is saved as it arrives, whatever this says."), QStringLiteral("name"), QStringLiteral("standard")},
		{QStringLiteral("settle"), QStringLiteral("After an input command, wait this long before the picture (default: 800 ms). text: print the screen when the console was quiet for this long."), QStringLiteral("ms"), QStringLiteral("800")},
		{QStringLiteral("size"), QStringLiteral("text: the screen's size in characters (default: 80x24)."), QStringLiteral("COLSxROWS"), QStringLiteral("80x24")},
		{QStringLiteral("history"), QStringLiteral("text: also print the lines that left the top of the screen.")},
		{QStringLiteral("rounds"), QStringLiteral("latency: how many mouse moves to time (default: 20)."), QStringLiteral("n"), QStringLiteral("20")},
		{QStringLiteral("frames"), QStringLiteral("snapshot: decode this many pictures before saving (default: 30)."), QStringLiteral("n"), QStringLiteral("30")},
		{QStringLiteral("timeout"), QStringLiteral("Give up after this many seconds (default: 20)."), QStringLiteral("s"), QStringLiteral("20")},
		{QStringLiteral("port"), QStringLiteral("serve: the port to listen on (default: %1).").arg(McpHttpServer::kDefaultPort), QStringLiteral("n"),
			QString::number(McpHttpServer::kDefaultPort)},
	});
	parser.process(app);

	const QStringList arguments = parser.positionalArguments();
	const QString command = arguments.value(0);
	const int wanted = argumentCount(command);
	if (!wanted || (wanted > 0 ? arguments.size() != wanted : arguments.size() < -wanted))
		parser.showHelp(2);

	if (command == QLatin1String("mcp"))
		return runMcpStdio();
	if (command == QLatin1String("serve"))
		return runMcpHttp(parser.value(QStringLiteral("port")).toUShort());

	registerBuiltinDrivers();
	DeviceStore store;
	SecretStore secrets;

	// The commands about the list itself.
	if (command == QLatin1String("devices")) {
		for (const DeviceConfig &config : store.devices()) {
			out << config.name << "  " << config.url.toString() << "  " << config.driver << "  user " << config.user
				<< (config.tlsFingerprint.isEmpty() ? "" : "  certificate pinned") << Qt::endl;
		}
		if (store.devices().isEmpty())
			err << "No saved devices (" << store.path() << ")" << Qt::endl;
		return 0;
	}
	if (command == QLatin1String("remove")) {
		const auto saved = findSaved(store, arguments.at(1));
		if (!saved) {
			err << "No saved device named " << arguments.at(1) << Qt::endl;
			return 1;
		}
		store.remove(saved->id);
		secrets.remove(saved->id, [](const QString &error) {
			if (!error.isEmpty())
				err << "The password could not be removed: " << error << Qt::endl;
			QCoreApplication::exit(error.isEmpty() ? 0 : 1);
		});
		return app.exec();
	}

	if (command == QLatin1String("actions") || command == QLatin1String("action")) {
		const auto saved = findSaved(store, parser.value(QStringLiteral("device")));
		if (!saved) {
			err << "Name a saved device: --device NAME" << Qt::endl;
			return 2;
		}
		if (command == QLatin1String("actions")) {
			for (const DeviceAction &action : saved->actions) {
				out << action.name << "  " << (action.kind == QLatin1String("http") ? action.method + QLatin1Char(' ') : QString()) << action.target
					<< (action.agents ? "  (agents too)" : "") << Qt::endl;
			}
			if (saved->actions.isEmpty())
				err << saved->name << " has no actions. Add them in the kvmux window: Edit, Actions." << Qt::endl;
			return 0;
		}
		for (const DeviceAction &action : saved->actions) {
			if (action.name.compare(arguments.at(1), Qt::CaseInsensitive) != 0)
				continue;
			ActionRunner runner;
			runner.run(*saved, action, [](bool ok, const QString &message) {
				(ok ? out : err) << message << Qt::endl;
				QCoreApplication::exit(ok ? 0 : 1);
			});
			return app.exec();
		}
		err << saved->name << " has no action named " << arguments.at(1) << Qt::endl;
		return 1;
	}

	QString error;
	std::optional<DeviceConfig> config = deviceFromOptions(parser, &error);
	if (!error.isEmpty()) {
		err << error << Qt::endl;
		return 2;
	}

	if (command == QLatin1String("add")) {
		if (!config) {
			err << "add needs --url (and --name, --user, --password-file)" << Qt::endl;
			return 2;
		}
		config->id.clear();
		if (parser.isSet(QStringLiteral("name")))
			config->name = parser.value(QStringLiteral("name"));
		if (const auto existing = findSaved(store, config->name))
			config->id = existing->id; // the same name again: replace it
		const QString password = config->password;
		const QString id = store.save(*config);
		if (id.isEmpty()) {
			err << "Cannot write " << store.path() << Qt::endl;
			return 1;
		}
		const QString name = config->name;
		secrets.write(id, password, [name](const QString &error) {
			if (error.isEmpty())
				out << "Saved " << name << Qt::endl;
			else
				err << "Saved " << name << ", but the password could not be stored: " << error << Qt::endl;
			QCoreApplication::exit(error.isEmpty() ? 0 : 1);
		});
		return app.exec();
	}

	// The commands on one device.
	bool saved = false;
	if (parser.isSet(QStringLiteral("device"))) {
		config = findSaved(store, parser.value(QStringLiteral("device")));
		if (!config) {
			err << "No saved device named " << parser.value(QStringLiteral("device")) << Qt::endl;
			return 2;
		}
		QString settingError;
		if (!applySettings(parser, &*config, &settingError)) {
			err << settingError << Qt::endl;
			return 2;
		}
		saved = true;
	}
	if (!config) {
		err << "Name a device: --device NAME, or --url" << Qt::endl;
		return 2;
	}

	const bool isSnapshot = command == QLatin1String("snapshot");
	const bool isLatency = command == QLatin1String("latency");
	const bool isRecord = command == QLatin1String("record");
	Recorder::Quality quality = Recorder::Quality::Standard;
	if (isRecord && !Recorder::qualityFromName(parser.value(QStringLiteral("quality")), &quality)) {
		err << "--quality is standard, high or lossless" << Qt::endl;
		return 2;
	}
	Recorder *recorder = nullptr; // record: made with the device
	bool recordingStarted = false;
	QString outPath = parser.value(QStringLiteral("out"));
	if (outPath.isEmpty() && isSnapshot)
		outPath = QStringLiteral("snapshot.png");
	const int settle = parser.value(QStringLiteral("settle")).toInt();
	const quint64 wantedFrames = qMax(1, parser.value(QStringLiteral("frames")).toInt());
	const bool trust = parser.isSet(QStringLiteral("trust"));

	VideoFeed *feed = nullptr; // made with the device
	Device *device = nullptr;
	QElapsedTimer clock;
	clock.start();
	qint64 firstFrameAt = -1;
	qint64 inputDoneAt = -1; // input commands: when the input went out
	bool retrying = false;   // a certificate was just trusted: the failing attempt gets a second one

	const auto sendInput = [&] {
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
	};

	// A device that sends pictures only when the screen changes (VNC) may never send the next
	// one: when none came for a second, the newest is the answer.
	QTimer quiet;
	quiet.setSingleShot(true);
	quiet.setInterval(1000);
	bool pictureSaved = false;

	const auto onFrame = [&](bool screenIsQuiet) {
		if (!feed || pictureSaved || isRecord)
			return;
		const VideoFrame frame = feed->latestFrame();
		const VideoFeed::Stats stats = feed->stats();
		if (!frame.isValid())
			return;
		if (firstFrameAt < 0)
			firstFrameAt = clock.elapsed();
		if (outPath.isEmpty() || isLatency)
			return;
		if (!screenIsQuiet)
			quiet.start();
		if (isSnapshot ? (stats.frames < wantedFrames && !screenIsQuiet) : (inputDoneAt < 0 || clock.elapsed() < inputDoneAt + settle)) {
			if (screenIsQuiet)
				quiet.start(); // not yet time: look again
			return;
		}
		pictureSaved = true;
		const QImage image = frame.toImage();
		if (image.isNull() || !image.save(outPath)) {
			err << "Cannot write " << outPath << Qt::endl;
			QCoreApplication::exit(1);
			return;
		}
		const double seconds = (clock.elapsed() - firstFrameAt) / 1000.0;
		out << outPath << ": " << frame.width() << "x" << frame.height()
			<< (frame.layout() == VideoFrame::Layout::NV12 ? " NV12" : frame.layout() == VideoFrame::Layout::BGRX ? " BGRX" : " I420")
			<< (frame.layout() == VideoFrame::Layout::BGRX ? "" : frame.fullRange() ? " full range" : " video range")
			<< ", from " << feed->description() << ", first picture after " << firstFrameAt << " ms, "
			<< stats.frames << " pictures"
			<< (seconds > 0 ? QStringLiteral(" (%1 a second)").arg(stats.frames / seconds, 0, 'f', 1) : QString())
			<< ", " << stats.dropped << " packets dropped, " << stats.errors << " errors" << Qt::endl;
		QCoreApplication::exit(0);
	};

	QObject::connect(&quiet, &QTimer::timeout, &app, [&] { onFrame(true); });

	// stream: print the settings, after setting one if that was asked.
	const bool isStream = command == QLatin1String("stream");
	bool streamAsked = false;
	const auto onStream = [&] {
		const QList<StreamSetting> settings = device->streamSettings();
		if (arguments.size() >= 3 && !streamAsked) {
			streamAsked = true;
			for (const StreamSetting &setting : settings) {
				if (setting.id == arguments.at(1)) {
					device->setStreamSetting(setting.id, arguments.at(2).toInt());
					return; // the device's answer comes here again
				}
			}
			err << "This device has no stream setting " << arguments.at(1) << Qt::endl;
			QCoreApplication::exit(1);
			return;
		}
		for (const StreamSetting &setting : settings)
			out << setting.id << "\t" << setting.value << "\t" << setting.minimum << ".." << setting.maximum << "\t" << setting.unit << "\t" << setting.name << Qt::endl;
		QCoreApplication::exit(0);
	};

	// media: read the state, do what was asked, and print the state after it.
	const bool isMedia = command == QLatin1String("media");
	bool mediaAsked = false;
	const auto onMedia = [&] {
		const MediaState media = device->mediaState();
		if (!media.known)
			return;
		const QString action = arguments.value(1);
		if (!mediaAsked) {
			mediaAsked = true;
			if ((action == QLatin1String("insert") && !media.canInsert) || (action == QLatin1String("share") && !media.canShare)) {
				err << "This device cannot do that. It offers: " << (media.canInsert ? "insert (an image as a CD) " : "")
					<< (media.canShare ? "share (the store as a flash drive)" : "") << Qt::endl;
				QCoreApplication::exit(1);
				return;
			}
			if (action == QLatin1String("insert") && arguments.size() == 3)
				device->insertMedia(arguments.at(2));
			else if (action == QLatin1String("share"))
				device->shareMediaStore();
			else if (action == QLatin1String("eject"))
				device->ejectMedia();
			else if (action == QLatin1String("upload") && arguments.size() == 3)
				device->uploadMedia(arguments.at(2));
			else if (action == QLatin1String("remove") && arguments.size() == 3)
				device->removeMedia(arguments.at(2));
			else if (!action.isEmpty()) {
				err << "media: insert NAME | share | eject | upload FILE | remove NAME" << Qt::endl;
				QCoreApplication::exit(2);
				return;
			}
			if (!action.isEmpty())
				return; // the state after it comes next
		}
		if (media.working) {
			if (!media.uploading.isEmpty() && media.uploadTotal > 0)
				err << "\r" << media.uploading << ": " << (media.uploadDone * 100 / media.uploadTotal) << " %" << Qt::flush;
			return;
		}
		if (arguments.value(1) == QLatin1String("upload"))
			err << Qt::endl; // after the progress line
		if (!media.available)
			out << "The device has no virtual drive now" << Qt::endl;
		out << "Offers: " << (media.canInsert ? "an image as a CD" : "") << (media.canInsert && media.canShare ? ", " : "")
			<< (media.canShare ? "the store as a flash drive" : "") << Qt::endl;
		out << "The machine sees: " << (media.shared ? QStringLiteral("the store as a flash drive")
			: media.connected ? media.image + (media.cdrom ? QStringLiteral(" as a CD") : QStringLiteral(" as a flash drive")) : QStringLiteral("nothing")) << Qt::endl;
		if (media.canInsert && !media.connected && !media.image.isEmpty())
			out << "Chosen for the CD: " << media.image << Qt::endl;
		if (media.shared)
			out << "Store: with the machine, so its files are not listed" << Qt::endl;
		else
			out << "Store: " << media.storeFree / 1000000 << " MB free of " << media.storeSize / 1000000 << " MB" << Qt::endl;
		for (const MediaImage &image : media.images)
			out << "  " << image.name << "  " << image.size << " bytes" << (image.complete ? "" : "  (incomplete)") << Qt::endl;
		QCoreApplication::exit(0);
	};

	// text: a text console's screen, as text. With INPUT: sent once the console is quiet (its
	// prompt is there), and the screen is printed when it is quiet again.
	const bool isText = command == QLatin1String("text");
	Terminal *terminal = nullptr; // made with the device
	QByteArray textInput = isText && arguments.size() > 1 ? unescaped(arguments.mid(1).join(QLatin1Char(' '))) : QByteArray();
	QTimer textQuiet;
	textQuiet.setSingleShot(true);
	textQuiet.setInterval(qMax(50, settle));
	QObject::connect(&textQuiet, &QTimer::timeout, &app, [&] {
		if (!textInput.isEmpty()) {
			terminal->send(textInput);
			textInput.clear();
			textQuiet.start();
			return;
		}
		// Without the empty lines under the last one that has something.
		QString screen = terminal->text(parser.isSet(QStringLiteral("history")) ? -terminal->keptLines() : 0, terminal->rows() - 1);
		while (screen.endsWith(QLatin1Char('\n')))
			screen.chop(1);
		out << screen << Qt::endl;
		QCoreApplication::exit(0);
	});

	const auto start = [&](const DeviceConfig &ready) {
		device = DriverRegistry::instance().create(ready, &app);
		if (!device) {
			err << "No driver named " << ready.driver << Qt::endl;
			QCoreApplication::exit(2);
			return;
		}
		if (isText && !device->capabilities().testFlag(Capability::Terminal)) {
			err << "This device is not a text console" << Qt::endl;
			QCoreApplication::exit(1);
			return;
		}
		if (device->capabilities().testFlag(Capability::Terminal)) {
			terminal = new Terminal(device);
			const QStringList size = parser.value(QStringLiteral("size")).toLower().split(QLatin1Char('x'));
			terminal->resize(size.value(0).toInt(), size.value(1).toInt());
			device->setTerminalSize(terminal->columns(), terminal->rows());
			QObject::connect(device, &Device::terminalOutput, terminal, &Terminal::write);
			QObject::connect(terminal, &Terminal::output, device, &Device::sendTerminalInput);
			if (isText)
				QObject::connect(device, &Device::terminalOutput, &textQuiet, [&] { textQuiet.start(); });
		}
		QObject::connect(device, &Device::certificateRejected, &app, [&](const QByteArray &sha256, const QString &details) {
			if (!trust || sha256.isEmpty()) {
				err << "The device's certificate is not trusted:\n" << details
					<< "\nIf that is the certificate you expect, run once with --trust." << Qt::endl;
				return; // the failure that follows ends the run
			}
			err << "Trusting the certificate " << formatFingerprint(sha256) << Qt::endl;
			// This attempt still fails, a moment from now; the next one starts from there.
			retrying = true;
			device->trustCertificate(sha256);
			if (saved)
				store.save(device->config());
		});
		QObject::connect(device, &Device::stateChanged, &app, [&](Device::State state, const QString &message) {
			err << clock.elapsed() << " ms: " << QVariant::fromValue(state).toString() << (message.isEmpty() ? "" : ": ") << message << Qt::endl;
			if (state == Device::State::Failed) {
				if (!retrying) {
					QCoreApplication::exit(1);
					return;
				}
				retrying = false;
				QTimer::singleShot(0, device, [&] { device->open(); });
			}
			if (state == Device::State::Connected && command == QLatin1String("ports")) {
				// The machines behind a device that has several, for --set of the next command.
				for (const PortInfo &port : device->ports())
					out << port.id << "\t" << port.name << "\t" << port.detail << (port.available ? "" : "\t(not available)") << Qt::endl;
				if (device->ports().isEmpty())
					err << "This device lists no ports" << Qt::endl;
				QCoreApplication::exit(0);
			} else if (state == Device::State::Connected && isStream) {
				if (!device->capabilities().testFlag(Capability::StreamSettings)) {
					err << "This device has no stream settings" << Qt::endl;
					QCoreApplication::exit(1);
				} // else the device tells them by itself
			} else if (state == Device::State::Connected && isMedia) {
				if (!device->capabilities().testFlag(Capability::VirtualMedia)) {
					err << "This device has no virtual media" << Qt::endl;
					QCoreApplication::exit(1);
				} else {
					device->refreshMedia();
				}
			} else if (state == Device::State::Connected && isRecord) {
				if (recorder->isRecording())
					return; // connected again
				QString recordError;
				const QString path = outPath.isEmpty() ? Recorder::suggestedFileName(device->config().name) : outPath;
				if (!recorder->start({path, quality, !parser.isSet(QStringLiteral("no-sound"))}, &recordError)) {
					err << recordError << Qt::endl;
					QCoreApplication::exit(2);
				}
			} else if (state == Device::State::Connected && isText)
				textQuiet.start();
			else if (state == Device::State::Connected && !isSnapshot && !isLatency)
				sendInput();
		});
		QObject::connect(device, &Device::streamSettingsChanged, &app, [&] { if (isStream) onStream(); });
		QObject::connect(device, &Device::mediaChanged, &app, [&] { if (isMedia) onMedia(); });
		QObject::connect(device, &Device::mediaFailed, &app, [&](const QString &message) {
			err << "Virtual media: " << message << Qt::endl;
			QCoreApplication::exit(1);
		});
		feed = new VideoFeed(device, device);
		if (isRecord) {
			recorder = new Recorder(device, feed, device);
			QObject::connect(recorder, &Recorder::started, &app, [&](const QString &file) {
				err << clock.elapsed() << " ms: recording to " << file << " (" << recorder->description() << ")" << Qt::endl;
				if (recordingStarted)
					return; // the recording went on in a new file
				recordingStarted = true;
				if (parser.isSet(QStringLiteral("seconds")))
					QTimer::singleShot(qMax(1, int(parser.value(QStringLiteral("seconds")).toDouble() * 1000)), recorder, [&] { recorder->stop(); });
			});
			QObject::connect(recorder, &Recorder::stopped, &app, [&](const QString &file, const QString &recordError) {
				if (!recordError.isEmpty()) {
					err << recordError << Qt::endl;
					QCoreApplication::exit(1);
					return;
				}
				out << file << Qt::endl;
				QCoreApplication::exit(0);
			});
			std::signal(SIGINT, [](int) { interrupted = true; });
			auto *watch = new QTimer(recorder);
			QObject::connect(watch, &QTimer::timeout, recorder, [&] {
				if (interrupted)
					recorder->stop();
			});
			watch->start(100);
		}
		QObject::connect(feed, &VideoFeed::frameReady, &app, [&] { onFrame(false); });
		if (isLatency)
			startLatencyTest(device, feed, qMax(1, parser.value(QStringLiteral("rounds")).toInt()));
		device->startVideo();
		device->open();
	};

	QTimer::singleShot(parser.value(QStringLiteral("timeout")).toInt() * 1000, &app, [&] {
		if (recordingStarted)
			return; // the time limit is for getting a picture, not for the recording
		const VideoFeed::Stats stats = feed ? feed->stats() : VideoFeed::Stats();
		err << "Timed out: " << stats.frames << " pictures, " << stats.errors << " errors" << Qt::endl;
		QCoreApplication::exit(1);
	});

	if (saved) {
		secrets.read(config->id, [&](bool, const QString &password, const QString &readError) {
			if (!readError.isEmpty())
				err << "The password could not be read: " << readError << Qt::endl;
			config->password = password;
			start(*config);
		});
	} else {
		QTimer::singleShot(0, &app, [&] { start(*config); });
	}
	const int result = app.exec();
	if (device)
		device->close();
	return result;
}
