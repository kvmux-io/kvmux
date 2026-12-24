// SPDX-License-Identifier: Apache-2.0
#include "core/mcp/mcpserver.h"

#include "core/driverregistry.h"
#include "core/keymap.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QDir>
#include <QPointer>
#include <QStandardPaths>
#include <QTimer>

#include <memory>
#include <optional>

namespace kvmux {

namespace {

const int kConnectTimeout = 20000; // ms, for a device to connect and show its first picture
const char *const kProtocolVersions[] = {"2025-06-18", "2025-03-26", "2024-11-05"};

const char *const kInstructions =
	"kvmux controls computers through KVM devices: you see a computer's screen and use its keyboard and mouse, "
	"as a person at its desk would, also when it shows a boot menu, a login screen or a crash.\n"
	"- list_devices names the devices. Every other tool takes one of those names and connects by itself.\n"
	"- Some devices have several computers behind them (a hypervisor and its guests). list_devices marks them; "
	"list_ports names the computers, and every other tool then takes one of them in \"port\".\n"
	"- screenshot shows the screen. Coordinates for the mouse tools are pixels of the device's screen; a "
	"screenshot says how its own pixels relate to them when it is scaled down.\n"
	"- The input is real. After an input, take a screenshot to see what it did, and allow the computer a moment.\n"
	"- A person can watch and take control at any time. Then the input tools answer that the person has control: "
	"tell the user, and do not retry in a loop.";

QJsonObject schema(const QJsonObject &properties, const QStringList &required)
{
	QJsonObject result{{QStringLiteral("type"), QStringLiteral("object")}, {QStringLiteral("properties"), properties}};
	if (!required.isEmpty())
		result.insert(QStringLiteral("required"), QJsonArray::fromStringList(required));
	return result;
}

QJsonObject field(const char *type, const char *description)
{
	return {{QStringLiteral("type"), QLatin1String(type)}, {QStringLiteral("description"), QString::fromUtf8(description)}};
}

QJsonObject tool(const char *name, const char *description, QJsonObject properties, QStringList required = {})
{
	properties.insert(QStringLiteral("device"), field("string", "The device's name, from list_devices."));
	properties.insert(QStringLiteral("port"), field("string", "Only for a device with several computers behind it: the one "
		"to use, by its id or name from list_ports."));
	required.prepend(QStringLiteral("device"));
	return {{QStringLiteral("name"), QLatin1String(name)},
		{QStringLiteral("description"), QString::fromUtf8(description)},
		{QStringLiteral("inputSchema"), schema(properties, required)}};
}

QString stateName(Device::State state)
{
	switch (state) {
	case Device::State::Disconnected: return QStringLiteral("disconnected");
	case Device::State::Connecting: return QStringLiteral("connecting");
	case Device::State::Connected: return QStringLiteral("connected");
	case Device::State::Failed: return QStringLiteral("failed");
	}
	return {};
}

bool buttonNamed(const QString &name, MouseButton *button)
{
	if (name.isEmpty() || name == QLatin1String("left"))
		*button = MouseButton::Left;
	else if (name == QLatin1String("right"))
		*button = MouseButton::Right;
	else if (name == QLatin1String("middle"))
		*button = MouseButton::Middle;
	else
		return false;
	return true;
}

} // namespace

McpServer::McpServer(SessionManager *sessions, QObject *parent) : QObject(parent), m_sessions(sessions)
{
	// HTTP has no end of a conversation: an agent that asks nothing for a while is taken to be
	// gone, and the devices it held open in the background close.
	m_idle.setSingleShot(true);
	m_idle.setInterval(10 * 60 * 1000);
	connect(&m_idle, &QTimer::timeout, this, &McpServer::releaseAll);
}

QJsonArray McpServer::tools()
{
	const QJsonObject x = field("integer", "Pixels from the left edge of the device's screen.");
	const QJsonObject y = field("integer", "Pixels from the top edge of the device's screen.");
	const QJsonObject button = field("string", "left (the default), right or middle.");
	return {
		QJsonObject{{QStringLiteral("name"), QStringLiteral("list_devices")},
			{QStringLiteral("description"), QStringLiteral("Lists the saved KVM devices: name, kind, whether a session is open, "
				"who has control (agent or person) and the screen's size when known.")},
			{QStringLiteral("inputSchema"), schema({}, {})}},
		tool("connect", "Opens a session on a device and waits for its first picture. The other tools do this by themselves; "
			"use it to choose whether the person sees a window on what you do.",
			{{QStringLiteral("view"), field("boolean", "true: show the person a window on this session, where they can watch "
				"and take control. false: work in the background. Left out: as the person has set it.")}}),
		tool("disconnect", "Ends your use of a device. Its session closes unless a person is using it too.", {}),
		tool("list_ports", "The computers behind a device that has several: id, name, what it is, and whether it can be "
			"opened now. Pass one of them as \"port\" to the other tools.", {}),
		tool("screenshot", "A picture of the device's screen as it is now.",
			{{QStringLiteral("max_width"), field("integer", "Scale the picture down to this width at most (default 1600). "
				"0: full size.")},
			 {QStringLiteral("format"), field("string", "jpeg (the default, smaller) or png (exact).")}}),
		tool("mouse_move", "Moves the mouse pointer.", {{QStringLiteral("x"), x}, {QStringLiteral("y"), y}},
			{QStringLiteral("x"), QStringLiteral("y")}),
		tool("mouse_click", "Moves the mouse pointer there and clicks.",
			{{QStringLiteral("x"), x}, {QStringLiteral("y"), y}, {QStringLiteral("button"), button},
			 {QStringLiteral("double"), field("boolean", "true: a double click.")}},
			{QStringLiteral("x"), QStringLiteral("y")}),
		tool("mouse_drag", "Presses a mouse button at one point, moves to another and releases it.",
			{{QStringLiteral("x"), x}, {QStringLiteral("y"), y},
			 {QStringLiteral("to_x"), field("integer", "Where to release: pixels from the left edge.")},
			 {QStringLiteral("to_y"), field("integer", "Where to release: pixels from the top edge.")},
			 {QStringLiteral("button"), button}},
			{QStringLiteral("x"), QStringLiteral("y"), QStringLiteral("to_x"), QStringLiteral("to_y")}),
		tool("mouse_scroll", "Turns the mouse wheel, with the pointer at a point.",
			{{QStringLiteral("x"), x}, {QStringLiteral("y"), y},
			 {QStringLiteral("direction"), field("string", "up, down, left or right.")},
			 {QStringLiteral("amount"), field("integer", "Wheel notches (default 3).")}},
			{QStringLiteral("x"), QStringLiteral("y"), QStringLiteral("direction")}),
		tool("key", "Presses keys. One combination, such as \"ctrl+alt+delete\" or \"enter\", or several with spaces "
			"between them, pressed one after the other: \"ctrl+a delete\". Names: letters, digits, f1 to f12, enter, esc, tab, "
			"space, backspace, delete, insert, home, end, pageup, pagedown, up, down, left, right, ctrl, shift, alt, win, "
			"printscreen, capslock, menu, minus, equal, comma, period, slash, backslash, semicolon, quote, grave, "
			"leftbracket, rightbracket. The keys are physical keys of a US keyboard.",
			{{QStringLiteral("keys"), field("string", "The combinations.")}}, {QStringLiteral("keys")}),
		tool("type_text", "Types text on the device, as key presses. For text, not for shortcuts: use key for those.",
			{{QStringLiteral("text"), field("string", "The text.")}}, {QStringLiteral("text")}),
		tool("terminal_read", "For a device that is a text console (a container's console, a serial line, a shell): its "
			"screen as text, with the cursor's place. Such a device has no picture, so screenshot and the mouse tools do not apply.",
			{{QStringLiteral("history"), field("integer", "Also this many of the lines that left the top of the screen (default 0).")}}),
		tool("terminal_write", "Sends input to a text console, as if typed, then waits until the console has been quiet for a "
			"moment and answers with its screen. Enter is \\r; other keys are their escape sequences (Escape \\u001b, "
			"Control+C \\u0003, arrow up \\u001b[A).",
			{{QStringLiteral("text"), field("string", "What to send.")},
			 {QStringLiteral("wait_ms"), field("integer", "Answer when the console printed nothing for this long (default 500), "
				"and after ten seconds at the latest. 0: at once, without the screen.")}},
			{QStringLiteral("text")}),
		tool("media_status", "Virtual media of a device that has it: which ways it offers (an image file as a CD, its file "
			"store as a USB flash drive), what the computer sees now, and the files in the device's store.", {}),
		tool("media_mount_image", "Shows the computer one image file from the device's store: an .iso as a CD, any other image as a "
			"read-only USB flash drive, for example to boot an installer. It replaces what the computer saw from this device before.",
			{{QStringLiteral("image"), field("string", "The file's name, from media_status.")}}, {QStringLiteral("image")}),
		tool("media_share_files", "Shows the computer the device's whole file store as a USB flash drive, which it can read "
			"and write. The device cannot list or change its files meanwhile.", {}),
		tool("media_disconnect", "Takes away the CD or the flash drive the computer sees from this device.", {}),
		tool("record_start", "Starts recording the device's screen, and its sound when it has any, into a video file in "
			"this computer's video folder. The answer gives the file. The recording runs until record_stop, or until the "
			"session closes.",
			{{QStringLiteral("format"), field("string", "mkv (the default; stays playable if cut short) or mp4.")},
			 {QStringLiteral("quality"), field("string", "standard (the default), high or lossless (mkv only, very large). "
				"A KVM's own video is saved as it arrives whatever this says; stream_settings governs its quality.")},
			 {QStringLiteral("sound"), field("boolean", "false: leave the sound out.")}}),
		tool("record_stop", "Ends the recording you started and gives its file, length and size.", {}),
		tool("record_status", "Whether the device's screen is being recorded, into which file, and for how long.", {}),
		tool("stream_settings", "How a KVM compresses its video: for each setting its name, value, least and greatest "
			"value and unit. These belong to the KVM, for everyone who watches it, and they stay.", {}),
		tool("set_stream_setting", "Changes one of a KVM's stream settings, for example a higher bit rate before a "
			"recording. Note the value it had and set it back when you are done.",
			{{QStringLiteral("setting"), field("string", "The setting's name, from stream_settings.")},
			 {QStringLiteral("value"), field("integer", "The new value, within the setting's limits.")}},
			{QStringLiteral("setting"), QStringLiteral("value")}),
		tool("list_actions", "The actions the person has set up for a device and opened to agents: things around the "
			"computer that are not the KVM itself, such as switching its power or choosing it on a switch.", {}),
		tool("run_action", "Runs one of a device's actions, by its name from list_actions.",
			{{QStringLiteral("action"), field("string", "The action's name.")}}, {QStringLiteral("action")}),
	};
}

McpServer::Result McpServer::text(const QString &message, bool isError)
{
	return {QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), message}}}, isError};
}

void McpServer::handle(const QJsonObject &message, Reply reply)
{
	m_idle.start();
	const QString method = message.value(QLatin1String("method")).toString();
	const QJsonValue id = message.value(QLatin1String("id"));
	if (id.isUndefined() || id.isNull() || method.isEmpty()) {
		reply({}); // a notification, or an answer to something this server never asks
		return;
	}
	const auto answer = [id, reply](const QJsonObject &result) {
		reply({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id}, {QStringLiteral("result"), result}});
	};
	const auto refuse = [id, reply](int code, const QString &why) {
		reply({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id},
			{QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), code}, {QStringLiteral("message"), why}}}});
	};
	const QJsonObject params = message.value(QLatin1String("params")).toObject();

	if (method == QLatin1String("initialize")) {
		// The client's version when this server knows it, otherwise this server's newest.
		QString version = QLatin1String(kProtocolVersions[0]);
		const QString asked = params.value(QLatin1String("protocolVersion")).toString();
		for (const char *known : kProtocolVersions) {
			if (asked == QLatin1String(known))
				version = asked;
		}
		answer({{QStringLiteral("protocolVersion"), version},
			{QStringLiteral("capabilities"), QJsonObject{{QStringLiteral("tools"), QJsonObject()}}},
			{QStringLiteral("serverInfo"), QJsonObject{{QStringLiteral("name"), QStringLiteral("kvmux")},
				{QStringLiteral("version"), QCoreApplication::applicationVersion().isEmpty() ? QStringLiteral("0") : QCoreApplication::applicationVersion()}}},
			{QStringLiteral("instructions"), QString::fromUtf8(kInstructions)}});
	} else if (method == QLatin1String("ping")) {
		answer({});
	} else if (method == QLatin1String("tools/list")) {
		answer({{QStringLiteral("tools"), tools()}});
	} else if (method == QLatin1String("tools/call")) {
		call(params.value(QLatin1String("name")).toString(), params.value(QLatin1String("arguments")).toObject(),
			[answer](const Result &result) {
				answer({{QStringLiteral("content"), result.content}, {QStringLiteral("isError"), result.isError}});
			});
	} else {
		refuse(-32601, QStringLiteral("kvmux has no method %1").arg(method));
	}
}

void McpServer::releaseAll()
{
	for (Session *session : m_sessions->sessions())
		leave(session);
}

void McpServer::leave(Session *session)
{
	// A recording the agent started ends with the agent, also where a person keeps the session.
	if (m_recording.remove(session->id()) && session->recorder()->isRecording())
		session->recorder()->stop();
	session->setAgentAttached(false);
}

QJsonObject McpServer::describe(const DeviceConfig &config) const
{
	QJsonObject device{{QStringLiteral("name"), config.name}, {QStringLiteral("kind"), config.driver},
		{QStringLiteral("address"), config.url.toString()}};
	if (choosesPort(config)) {
		device.insert(QStringLiteral("ports"), QStringLiteral("several computers: see list_ports, and pass one as port"));
		QJsonArray open;
		for (Session *port : m_sessions->portSessions(config.id))
			open.append(port->id().section(QLatin1Char('#'), 1));
		if (!open.isEmpty())
			device.insert(QStringLiteral("open_ports"), open);
	}
	Session *session = m_sessions->session(config.id);
	device.insert(QStringLiteral("session"), session ? stateName(session->device()->state()) : QStringLiteral("none"));
	if (!session)
		return device;
	if (!session->device()->stateMessage().isEmpty())
		device.insert(QStringLiteral("message"), session->device()->stateMessage());
	device.insert(QStringLiteral("control"), session->control() == Session::Control::Agent ? QStringLiteral("agent") : QStringLiteral("person"));
	device.insert(QStringLiteral("person_watching"), session->personAttached());
	const VideoFrame frame = session->feed()->latestFrame();
	if (frame.isValid())
		device.insert(QStringLiteral("screen"), QStringLiteral("%1x%2").arg(frame.width()).arg(frame.height()));
	return device;
}

void McpServer::listDevices(Done done)
{
	QJsonArray devices;
	for (const DeviceConfig &config : m_sessions->store()->devices())
		devices.append(describe(config));
	if (devices.isEmpty()) {
		done(text(QStringLiteral("No devices are saved in kvmux yet. A person adds them in the kvmux window, or with kvmux-cli add.")));
		return;
	}
	done(text(QString::fromUtf8(QJsonDocument(devices).toJson(QJsonDocument::Indented))));
}

void McpServer::whenReady(Session *session, bool needPicture, std::function<void(const QString &error)> then)
{
	Device *device = session->device();
	if (device->state() == Device::State::Failed || device->state() == Device::State::Disconnected)
		device->open(); // an earlier failure: try again

	auto *timer = new QTimer(this);
	timer->setInterval(50);
	auto clock = std::make_shared<QElapsedTimer>();
	clock->start();
	const QPointer<Session> watched(session);
	const auto check = [timer, clock, watched, needPicture, then] {
		QString error;
		if (!watched) {
			error = QStringLiteral("The session was closed");
		} else {
			Device *device = watched->device();
			if (device->state() == Device::State::Connected && (!needPicture || watched->terminal() || watched->feed()->latestFrame().isValid())) {
				// ready
			} else if (device->state() == Device::State::Failed) {
				error = QStringLiteral("Cannot connect to %1: %2").arg(device->config().name, device->stateMessage());
				if (device->stateMessage().contains(QLatin1String("certificate"), Qt::CaseInsensitive))
					error += QStringLiteral(". A person has to trust the device's certificate once: by connecting to it in the "
						"kvmux window, or with kvmux-cli and --trust");
			} else if (clock->elapsed() > kConnectTimeout) {
				error = device->state() == Device::State::Connected
					? QStringLiteral("%1 is connected but sends no picture: its computer may be off, asleep or unplugged").arg(device->config().name)
					: QStringLiteral("%1 did not connect in time").arg(device->config().name);
			} else {
				return; // not yet
			}
		}
		timer->stop();
		timer->deleteLater();
		then(error);
	};
	connect(timer, &QTimer::timeout, this, check);
	timer->start();
}

bool McpServer::choosesPort(const DeviceConfig &config)
{
	const DriverRegistry::Driver *driver = DriverRegistry::instance().driver(config.driver);
	return driver && !driver->portField.isEmpty() && config.extra.value(driver->portField).toString().isEmpty();
}

void McpServer::withSession(const QJsonObject &arguments, bool needPicture, bool needControl, WithSession then)
{
	const QString name = arguments.value(QLatin1String("device")).toString();
	std::optional<DeviceConfig> found;
	for (const DeviceConfig &config : m_sessions->store()->devices()) {
		if (config.name.compare(name, Qt::CaseInsensitive) == 0 || config.id == name)
			found = config;
	}
	if (!found) {
		then(nullptr, QStringLiteral("There is no device named \"%1\". list_devices gives the names.").arg(name));
		return;
	}
	const QString id = found->id;
	const QString port = arguments.value(QLatin1String("port")).toString();
	if (!choosesPort(*found)) {
		if (!port.isEmpty())
			then(nullptr, QStringLiteral("%1 has one computer behind it: leave port out.").arg(found->name));
		else
			openSession(id, PortInfo(), arguments, needPicture, needControl, then);
		return;
	}
	if (port.isEmpty()) {
		then(nullptr, QStringLiteral("%1 has several computers behind it. list_ports names them; pass one as port.").arg(found->name));
		return;
	}
	// The device itself knows its machines: ask it, without a window, then open the one named.
	QJsonObject quiet = arguments;
	quiet.insert(QStringLiteral("view"), false);
	openSession(id, PortInfo(), quiet, false, false, [this, id, port, arguments, needPicture, needControl, then](Session *base, const QString &error) {
		if (!base) {
			then(nullptr, error);
			return;
		}
		PortInfo chosen;
		QStringList names;
		for (const PortInfo &info : base->device()->ports()) {
			names.append(QStringLiteral("%1 (%2)").arg(info.id, info.name));
			if (info.id == port || info.name.compare(port, Qt::CaseInsensitive) == 0)
				chosen = info;
		}
		if (chosen.id.isEmpty())
			then(nullptr, QStringLiteral("%1 has no port \"%2\". It has: %3").arg(base->device()->config().name, port, names.join(QStringLiteral(", "))));
		else if (!chosen.available)
			then(nullptr, QStringLiteral("%1 cannot be opened now: %2").arg(chosen.name, chosen.detail));
		else
			openSession(id, chosen, arguments, needPicture, needControl, then);
	});
}

void McpServer::openSession(const QString &deviceId, const PortInfo &port, const QJsonObject &arguments,
	bool needPicture, bool needControl, WithSession then)
{
	const bool view = arguments.contains(QLatin1String("view")) ? arguments.value(QLatin1String("view")).toBool() : m_viewByDefault;
	const bool viewAsked = arguments.contains(QLatin1String("view"));
	m_sessions->open(deviceId, port, [this, needPicture, needControl, view, viewAsked, then](Session *session, const QString &error) {
		if (!session) {
			then(nullptr, error);
			return;
		}
		const bool arriving = !session->agentAttached();
		session->setAgentAttached(true);
		if (view && (arriving || viewAsked) && !session->personAttached())
			m_sessions->requestView(session);
		const QPointer<Session> opened(session);
		whenReady(session, needPicture, [opened, needControl, then](const QString &problem) {
			if (!problem.isEmpty() || !opened) {
				// Do not hold a device open that does not work.
				if (opened && !opened->personAttached())
					opened->setAgentAttached(false);
				then(nullptr, problem.isEmpty() ? QStringLiteral("The session was closed") : problem);
				return;
			}
			if (needControl && !opened->agentMayAct()) {
				then(nullptr, QStringLiteral("The person at the computer has control of %1, so your input did not go to it. "
					"You can still take screenshots. Tell the user, and wait until they give control back; do not retry in a loop.")
						.arg(opened->device()->config().name));
				return;
			}
			then(opened, {});
		});
	});
}

void McpServer::listPorts(Session *session, Done done)
{
	const QList<PortInfo> ports = session->device()->ports();
	if (ports.isEmpty()) {
		done(text(QStringLiteral("%1 has one computer behind it: no port is needed.").arg(session->device()->config().name)));
		return;
	}
	QJsonArray list;
	for (const PortInfo &info : ports) {
		QJsonObject port{{QStringLiteral("id"), info.id}, {QStringLiteral("name"), info.name}, {QStringLiteral("available"), info.available}};
		if (!info.detail.isEmpty())
			port.insert(QStringLiteral("detail"), info.detail);
		if (info.active)
			port.insert(QStringLiteral("active"), true);
		list.append(port);
	}
	done(text(QString::fromUtf8(QJsonDocument(list).toJson(QJsonDocument::Indented))));
}

void McpServer::media(const QString &tool, Session *session, const QJsonObject &arguments, Done done)
{
	Device *device = session->device();
	if (!device->capabilities().testFlag(Capability::VirtualMedia)) {
		done(text(QStringLiteral("%1 has no virtual media").arg(device->config().name), true));
		return;
	}
	// The state first, then what was asked, then the state after it.
	auto *wait = new QObject(this);
	auto acted = std::make_shared<bool>(tool == QLatin1String("media_status"));
	auto ended = std::make_shared<bool>(false);
	const QPointer<Device> target(device);
	const auto end = [wait, ended, done](const Result &result) {
		if (*ended)
			return;
		*ended = true;
		wait->deleteLater();
		done(result);
	};
	const auto report = [end](const MediaState &state) {
		QJsonArray offers, files;
		if (state.canInsert)
			offers.append(QStringLiteral("media_mount_image"));
		if (state.canShare)
			offers.append(QStringLiteral("media_share_files"));
		for (const MediaImage &image : state.images)
			files.append(QJsonObject{{QStringLiteral("name"), image.name}, {QStringLiteral("bytes"), image.size}, {QStringLiteral("complete"), image.complete}});
		QJsonObject result{{QStringLiteral("offers"), offers},
			{QStringLiteral("computer_sees"), state.shared ? QStringLiteral("the file store as a USB flash drive")
				: state.connected ? QStringLiteral("%1 as %2").arg(state.image, state.cdrom ? QStringLiteral("a CD") : QStringLiteral("a flash drive")) : QStringLiteral("nothing")}};
		if (state.shared) {
			result.insert(QStringLiteral("files"), QStringLiteral("with the computer; listed again after media_disconnect"));
		} else {
			result.insert(QStringLiteral("files"), files);
			result.insert(QStringLiteral("free_bytes"), state.storeFree);
		}
		end(text(QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Indented))));
	};
	connect(device, &Device::mediaFailed, wait, [end](const QString &message) { end(text(message, true)); });
	connect(device, &Device::mediaChanged, wait, [=] {
		if (!target)
			return;
		const MediaState state = target->mediaState();
		if (!state.known || state.working)
			return;
		if (*acted) {
			report(state);
			return;
		}
		*acted = true;
		if (!state.available) {
			end(text(QStringLiteral("The device offers no virtual drive now"), true));
		} else if (tool == QLatin1String("media_mount_image")) {
			const QString image = arguments.value(QLatin1String("image")).toString();
			bool there = false;
			for (const MediaImage &known : state.images)
				there = there || known.name == image;
			if (!state.canInsert)
				end(text(QStringLiteral("This device cannot show an image as a CD. media_status says what it offers."), true));
			else if (state.shared)
				end(text(QStringLiteral("The computer has the file store now, so the device cannot reach its images: media_disconnect first."), true));
			else if (!there)
				end(text(QStringLiteral("The device has no file named \"%1\". media_status lists them.").arg(image), true));
			else
				target->insertMedia(image);
		} else if (tool == QLatin1String("media_share_files")) {
			if (!state.canShare)
				end(text(QStringLiteral("This device cannot share its file store. media_status says what it offers."), true));
			else
				target->shareMediaStore();
		} else {
			target->ejectMedia();
		}
		// Nothing to do (it is so already): the state as it is.
		if (!*ended && !target->mediaState().working)
			report(target->mediaState());
	});
	QTimer::singleShot(60000, wait, [end] { end(text(QStringLiteral("The device did not answer in time"), true)); });
	device->refreshMedia();
}

void McpServer::call(const QString &tool, const QJsonObject &arguments, Done done)
{
	if (tool == QLatin1String("list_devices")) {
		listDevices(done);
		return;
	}
	if (tool == QLatin1String("disconnect")) {
		const QString name = arguments.value(QLatin1String("device")).toString();
		const QString port = arguments.value(QLatin1String("port")).toString();
		int left = 0;
		bool stays = false;
		for (Session *session : m_sessions->sessions()) {
			// A session on a port is named "device / port" and has the id "device id#port id".
			const QString sessionName = session->device()->config().name;
			const bool onPort = session->id().contains(QLatin1Char('#'));
			const bool named = onPort
				? sessionName.section(QStringLiteral(" / "), 0, 0).compare(name, Qt::CaseInsensitive) == 0
					&& (port.isEmpty() || session->id().section(QLatin1Char('#'), 1) == port
						|| sessionName.section(QStringLiteral(" / "), 1).compare(port, Qt::CaseInsensitive) == 0)
				: sessionName.compare(name, Qt::CaseInsensitive) == 0;
			if (named && session->agentAttached()) {
				++left;
				stays = stays || session->personAttached();
				leave(session);
			}
		}
		if (left == 0)
			done(text(QStringLiteral("You had no session on \"%1\".").arg(name)));
		else
			done(text(stays ? QStringLiteral("You left %1. A session stays open for the person.").arg(name)
							: QStringLiteral("Disconnected from %1.").arg(name)));
		return;
	}

	static const QStringList inputTools = {QStringLiteral("mouse_move"), QStringLiteral("mouse_click"), QStringLiteral("mouse_drag"),
		QStringLiteral("mouse_scroll"), QStringLiteral("key"), QStringLiteral("type_text"), QStringLiteral("terminal_write")};
	const bool isInput = inputTools.contains(tool);
	if (tool == QLatin1String("list_actions") || tool == QLatin1String("run_action")) {
		// About the saved device, whichever of its computers is meant: no session is needed.
		const QString name = arguments.value(QLatin1String("device")).toString();
		std::optional<DeviceConfig> found;
		for (const DeviceConfig &config : m_sessions->store()->devices()) {
			if (config.name.compare(name, Qt::CaseInsensitive) == 0 || config.id == name)
				found = config;
		}
		if (!found) {
			done(text(QStringLiteral("There is no device named \"%1\". list_devices gives the names.").arg(name), true));
			return;
		}
		QStringList open;
		for (const DeviceAction &action : found->actions) {
			if (action.agents)
				open.append(action.name);
		}
		if (tool == QLatin1String("list_actions")) {
			done(text(open.isEmpty() ? QStringLiteral("%1 has no actions that agents may run. A person sets them up in the kvmux window.").arg(found->name)
									 : QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(open)).toJson(QJsonDocument::Indented))));
			return;
		}
		const QString wanted = arguments.value(QLatin1String("action")).toString();
		for (const DeviceAction &action : found->actions) {
			if (!action.agents || action.name.compare(wanted, Qt::CaseInsensitive) != 0)
				continue;
			m_actions.run(*found, action, [this, done, name = action.name](bool ok, const QString &message) {
				done(text(QStringLiteral("%1: %2").arg(name, message), !ok));
			});
			return;
		}
		done(text(QStringLiteral("%1 has no action named \"%2\" that agents may run. list_actions gives the names.").arg(found->name, wanted), true));
		return;
	}
	if (tool == QLatin1String("list_ports")) {
		// The device itself, not one of its machines.
		QJsonObject quiet = arguments;
		quiet.remove(QStringLiteral("port"));
		quiet.insert(QStringLiteral("view"), false);
		const QString name = arguments.value(QLatin1String("device")).toString();
		for (const DeviceConfig &config : m_sessions->store()->devices()) {
			if (config.name.compare(name, Qt::CaseInsensitive) == 0 || config.id == name) {
				openSession(config.id, PortInfo(), quiet, false, false, [this, done](Session *session, const QString &error) {
					if (session)
						listPorts(session, done);
					else
						done(text(error, true));
				});
				return;
			}
		}
		done(text(QStringLiteral("There is no device named \"%1\". list_devices gives the names.").arg(name), true));
		return;
	}
	const bool isMedia = tool.startsWith(QLatin1String("media_"));
	static const QStringList mediaTools = {QStringLiteral("media_status"), QStringLiteral("media_mount_image"),
		QStringLiteral("media_share_files"), QStringLiteral("media_disconnect")};
	static const QStringList quietTools = {QStringLiteral("record_start"), QStringLiteral("record_stop"), QStringLiteral("record_status"),
		QStringLiteral("stream_settings"), QStringLiteral("set_stream_setting"), QStringLiteral("terminal_read")};
	const bool isQuiet = quietTools.contains(tool);
	if (!isInput && tool != QLatin1String("connect") && tool != QLatin1String("screenshot") && !mediaTools.contains(tool) && !isQuiet) {
		done(text(QStringLiteral("kvmux has no tool named %1").arg(tool), true));
		return;
	}
	const bool needPicture = tool == QLatin1String("record_start")
		|| (tool != QLatin1String("key") && tool != QLatin1String("type_text") && tool != QLatin1String("terminal_write") && !isMedia && !isQuiet);
	// A drive that comes or goes changes the computer as input does: it needs control too. So
	// does a stream setting, which changes the picture for everyone.
	const bool needControl = isInput || (isMedia && tool != QLatin1String("media_status")) || tool == QLatin1String("set_stream_setting");
	withSession(arguments, needPicture, needControl, [this, tool, arguments, done](Session *session, const QString &error) {
		if (!session) {
			done(text(error, true));
			return;
		}
		Terminal *terminal = session->terminal();
		if (tool == QLatin1String("terminal_read") || tool == QLatin1String("terminal_write")) {
			if (!terminal)
				done(text(QStringLiteral("%1 is not a text console: it has a picture. Use screenshot, key and type_text.").arg(session->device()->config().name), true));
			else
				terminalTool(tool, session, arguments, done);
		} else if (terminal && tool != QLatin1String("connect") && tool != QLatin1String("type_text")) {
			done(text(QStringLiteral("%1 is a text console: it has no picture, mouse or single keys. Use terminal_read and terminal_write.")
				.arg(session->device()->config().name), true));
		} else if (terminal && tool == QLatin1String("type_text")) {
			terminal->send(arguments.value(QLatin1String("text")).toString().toUtf8());
			done(text(QStringLiteral("Sent. terminal_read shows the screen.")));
		} else if (tool == QLatin1String("connect")) {
			done(text(QString::fromUtf8(QJsonDocument(describe(session->device()->config())).toJson(QJsonDocument::Indented))));
		} else if (tool == QLatin1String("screenshot")) {
			screenshot(session, arguments, done);
		} else if (tool.startsWith(QLatin1String("media_"))) {
			media(tool, session, arguments, done);
		} else if (tool.startsWith(QLatin1String("record_"))) {
			record(tool, session, arguments, done);
		} else if (tool == QLatin1String("stream_settings") || tool == QLatin1String("set_stream_setting")) {
			stream(tool, session, arguments, done);
		} else if (tool == QLatin1String("key")) {
			keys(session, arguments, done);
		} else if (tool == QLatin1String("type_text")) {
			const QString typed = arguments.value(QLatin1String("text")).toString();
			if (typed.isEmpty()) {
				done(text(QStringLiteral("type_text needs text"), true));
				return;
			}
			if (!session->device()->capabilities().testFlag(Capability::PasteText)) {
				done(text(QStringLiteral("This device cannot type text; use key"), true));
				return;
			}
			session->device()->pasteText(typed);
			// The device types it over the next moments: answer when it is about done.
			QTimer::singleShot(qMin(5000, 150 + int(typed.size()) * 20), this, [done, typed] {
				done(text(QStringLiteral("Typed %1 characters.").arg(typed.size())));
			});
		} else {
			mouse(tool, session, arguments, done);
		}
	});
}

// A text console's screen for an agent: the lines, then where the cursor is.
static QString terminalScreen(const Terminal *terminal, int history)
{
	const int first = -qBound(0, history, terminal->keptLines());
	QString screen = terminal->text(first, terminal->rows() - 1);
	while (screen.endsWith(QLatin1Char('\n')))
		screen.chop(1);
	return QStringLiteral("%1\n\n[%2 x %3 characters; cursor at line %4, column %5%6%7]")
		.arg(screen).arg(terminal->columns()).arg(terminal->rows()).arg(terminal->cursor().y() + 1).arg(terminal->cursor().x() + 1)
		.arg(terminal->alternateScreen() ? QStringLiteral("; a full-screen program is running") : QString())
		.arg(first < 0 ? QStringLiteral("; with %1 earlier lines").arg(-first) : QString());
}

void McpServer::terminalTool(const QString &tool, Session *session, const QJsonObject &arguments, Done done)
{
	Terminal *terminal = session->terminal();
	const int history = arguments.value(QLatin1String("history")).toInt();
	if (tool == QLatin1String("terminal_read")) {
		done(text(terminalScreen(terminal, history)));
		return;
	}
	const QString typed = arguments.value(QLatin1String("text")).toString();
	if (typed.isEmpty()) {
		done(text(QStringLiteral("terminal_write needs text"), true));
		return;
	}
	const int quiet = arguments.contains(QLatin1String("wait_ms")) ? qBound(0, arguments.value(QLatin1String("wait_ms")).toInt(), 10000) : 500;
	terminal->send(typed.toUtf8());
	if (quiet == 0) {
		done(text(QStringLiteral("Sent.")));
		return;
	}
	// Answer when the console has printed nothing for a moment, or after ten seconds.
	auto *wait = new QTimer(terminal);
	wait->setSingleShot(true);
	wait->setInterval(quiet);
	auto *limit = new QTimer(wait);
	limit->setSingleShot(true);
	const QPointer<Terminal> watched(terminal);
	const auto answer = [wait, watched, done] {
		wait->deleteLater();
		if (watched)
			done(text(terminalScreen(watched, 0)));
	};
	connect(wait, &QTimer::timeout, this, answer);
	connect(limit, &QTimer::timeout, this, answer);
	connect(session->device(), &Device::terminalOutput, wait, [wait] { wait->start(); });
	wait->start();
	limit->start(10000);
}

void McpServer::screenshot(Session *session, const QJsonObject &arguments, Done done)
{
	const VideoFrame frame = session->feed()->latestFrame();
	QImage image = frame.toImage();
	if (image.isNull()) {
		done(text(QStringLiteral("The device's picture could not be read"), true));
		return;
	}
	const QSize screen = image.size();
	const int maxWidth = arguments.contains(QLatin1String("max_width")) ? arguments.value(QLatin1String("max_width")).toInt() : 1600;
	if (maxWidth > 0 && image.width() > maxWidth)
		image = image.scaledToWidth(maxWidth, Qt::SmoothTransformation);

	QByteArray bytes;
	QString mime = QStringLiteral("image/jpeg");
	if (arguments.value(QLatin1String("format")).toString() != QLatin1String("png")) {
		QBuffer buffer(&bytes);
		buffer.open(QIODevice::WriteOnly);
		if (!image.save(&buffer, "JPEG", 85))
			bytes.clear(); // no JPEG support in this installation
	}
	if (bytes.isEmpty()) {
		QBuffer buffer(&bytes);
		buffer.open(QIODevice::WriteOnly);
		image.save(&buffer, "PNG");
		mime = QStringLiteral("image/png");
	}

	QString note = QStringLiteral("%1: the screen is %2x%3 pixels.").arg(session->device()->config().name).arg(screen.width()).arg(screen.height());
	if (image.size() != screen) {
		note += QStringLiteral(" This picture is %1x%2: multiply its coordinates by %3 for the mouse tools.")
					.arg(image.width()).arg(image.height()).arg(double(screen.width()) / image.width(), 0, 'f', 3);
	}
	if (!session->agentMayAct())
		note += QStringLiteral(" The person at the computer has control now.");
	Result result = text(note);
	result.content.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("image")},
		{QStringLiteral("data"), QString::fromLatin1(bytes.toBase64())}, {QStringLiteral("mimeType"), mime}});
	done(result);
}

void McpServer::mouse(const QString &tool, Session *session, const QJsonObject &arguments, Done done)
{
	Device *device = session->device();
	if (!device->capabilities().testFlag(Capability::MouseAbsolute)) {
		done(text(QStringLiteral("This device has no mouse that takes positions"), true));
		return;
	}
	const VideoFrame frame = session->feed()->latestFrame();
	const QSize screen(frame.width(), frame.height());
	const auto inside = [&](const char *xName, const char *yName, QPointF *point) {
		if (!arguments.value(QLatin1String(xName)).isDouble() || !arguments.value(QLatin1String(yName)).isDouble())
			return false;
		const double x = arguments.value(QLatin1String(xName)).toDouble(), y = arguments.value(QLatin1String(yName)).toDouble();
		if (x < 0 || y < 0 || x >= screen.width() || y >= screen.height())
			return false;
		*point = QPointF((x + 0.5) / screen.width(), (y + 0.5) / screen.height());
		return true;
	};
	QPointF from, to;
	if (!inside("x", "y", &from)) {
		done(text(QStringLiteral("x and y must be inside the screen, which is %1x%2 pixels").arg(screen.width()).arg(screen.height()), true));
		return;
	}
	MouseButton button = MouseButton::Left;
	if (!buttonNamed(arguments.value(QLatin1String("button")).toString(), &button)) {
		done(text(QStringLiteral("button is left, right or middle"), true));
		return;
	}

	// The events go out a moment apart: a computer can miss a click that arrives with the move.
	const QPointer<Device> target(device);
	int at = 0;
	const auto later = [&](int after, std::function<void(Device *)> action) {
		at += after;
		QTimer::singleShot(at, this, [target, action] {
			if (target)
				action(target);
		});
	};
	device->sendMouseMoveAbsolute(from.x(), from.y());
	// A recording of a device that sends its pointer apart from the picture draws it there.
	const QPointer<Recorder> recorder(session->recorder());
	recorder->setPointerPosition(from.x(), from.y());
	QString did = QStringLiteral("Moved the pointer.");
	if (tool == QLatin1String("mouse_click")) {
		const int clicks = arguments.value(QLatin1String("double")).toBool() ? 2 : 1;
		for (int click = 0; click < clicks; ++click) {
			later(60, [button](Device *d) { d->sendMouseButton(button, true); });
			later(50, [button](Device *d) { d->sendMouseButton(button, false); });
		}
		did = clicks == 2 ? QStringLiteral("Double-clicked.") : QStringLiteral("Clicked.");
	} else if (tool == QLatin1String("mouse_drag")) {
		if (!inside("to_x", "to_y", &to)) {
			done(text(QStringLiteral("to_x and to_y must be inside the screen, which is %1x%2 pixels").arg(screen.width()).arg(screen.height()), true));
			return;
		}
		later(60, [button](Device *d) { d->sendMouseButton(button, true); });
		// In steps: programs start a drag only when they see the pointer travel.
		const int steps = 12;
		for (int step = 1; step <= steps; ++step) {
			const QPointF point = from + (to - from) * (double(step) / steps);
			later(20, [point, recorder](Device *d) {
				d->sendMouseMoveAbsolute(point.x(), point.y());
				if (recorder)
					recorder->setPointerPosition(point.x(), point.y());
			});
		}
		later(80, [button](Device *d) { d->sendMouseButton(button, false); });
		did = QStringLiteral("Dragged.");
	} else if (tool == QLatin1String("mouse_scroll")) {
		const QString direction = arguments.value(QLatin1String("direction")).toString();
		const int amount = qBound(1, arguments.contains(QLatin1String("amount")) ? arguments.value(QLatin1String("amount")).toInt() : 3, 50);
		int dx = 0, dy = 0;
		if (direction == QLatin1String("up"))
			dy = 1;
		else if (direction == QLatin1String("down"))
			dy = -1;
		else if (direction == QLatin1String("left"))
			dx = -1;
		else if (direction == QLatin1String("right"))
			dx = 1;
		else {
			done(text(QStringLiteral("direction is up, down, left or right"), true));
			return;
		}
		for (int notch = 0; notch < amount; ++notch)
			later(notch == 0 ? 60 : 25, [dx, dy](Device *d) { d->sendMouseWheel(dx, dy); });
		did = QStringLiteral("Scrolled %1 by %2.").arg(direction).arg(amount);
	}
	QTimer::singleShot(at + 40, this, [done, did] { done(text(did)); });
}

void McpServer::record(const QString &tool, Session *session, const QJsonObject &arguments, Done done)
{
	Recorder *recorder = session->recorder();
	const auto state = [recorder](const QString &file) {
		QJsonObject result{{QStringLiteral("recording"), recorder->isRecording()}};
		if (!file.isEmpty()) {
			result.insert(QStringLiteral("file"), QDir::toNativeSeparators(file));
			result.insert(QStringLiteral("megabytes"), qRound(double(QFileInfo(file).size()) / 1e4) / 100.0);
		}
		if (recorder->isRecording()) {
			result.insert(QStringLiteral("seconds"), qRound(double(recorder->elapsedMs()) / 100) / 10.0);
			if (!recorder->description().isEmpty())
				result.insert(QStringLiteral("video"), recorder->description());
		}
		return QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Indented));
	};
	if (tool == QLatin1String("record_status")) {
		done(text(state(recorder->isRecording() ? recorder->file() : QString())));
		return;
	}
	if (tool == QLatin1String("record_stop")) {
		if (!recorder->isRecording()) {
			done(text(QStringLiteral("No recording runs on this device."), true));
			return;
		}
		if (!m_recording.contains(session->id())) {
			done(text(QStringLiteral("The person started this recording; it is theirs to stop."), true));
			return;
		}
		const double seconds = qRound(double(recorder->elapsedMs()) / 100) / 10.0;
		m_recording.remove(session->id());
		recorder->stop(); // waits until the file is whole
		QJsonObject result = QJsonDocument::fromJson(state(recorder->file()).toUtf8()).object();
		result.insert(QStringLiteral("seconds"), seconds);
		done(text(QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Indented))));
		return;
	}
	if (recorder->isRecording()) {
		done(text(QStringLiteral("This device is being recorded already:\n%1").arg(state(recorder->file())), true));
		return;
	}
	const QString format = arguments.value(QLatin1String("format")).toString(QStringLiteral("mkv")).toLower();
	if (format != QLatin1String("mkv") && format != QLatin1String("mp4")) {
		done(text(QStringLiteral("format is mkv or mp4"), true));
		return;
	}
	Recorder::Options options;
	if (!Recorder::qualityFromName(arguments.value(QLatin1String("quality")).toString(QStringLiteral("standard")), &options.quality)) {
		done(text(QStringLiteral("quality is standard, high or lossless"), true));
		return;
	}
	options.sound = arguments.value(QLatin1String("sound")).toBool(true);
	// Where a person's recordings go too. The agent does not choose the place: it could
	// otherwise write over any file of the person's.
	QDir folder(QStandardPaths::writableLocation(QStandardPaths::MoviesLocation));
	if (!folder.mkpath(QStringLiteral("."))) {
		done(text(QStringLiteral("The video folder %1 cannot be made").arg(QDir::toNativeSeparators(folder.path())), true));
		return;
	}
	options.path = folder.filePath(Recorder::suggestedFileName(session->device()->config().name, format));
	QString error;
	if (!recorder->start(options, &error)) {
		done(text(error, true));
		return;
	}
	m_recording.insert(session->id());
	// When it ends by itself, it is no longer the agent's: the next one may be the person's.
	connect(recorder, &Recorder::stopped, this, [this, id = session->id()] { m_recording.remove(id); }, Qt::SingleShotConnection);
	done(text(state(options.path)));
}

void McpServer::stream(const QString &tool, Session *session, const QJsonObject &arguments, Done done)
{
	Device *device = session->device();
	if (!device->capabilities().testFlag(Capability::StreamSettings)) {
		done(text(QStringLiteral("This device has no stream settings"), true));
		return;
	}
	const auto list = [](Device *from) {
		QJsonArray settings;
		for (const StreamSetting &setting : from->streamSettings()) {
			settings.append(QJsonObject{{QStringLiteral("setting"), setting.id}, {QStringLiteral("name"), setting.name},
				{QStringLiteral("value"), setting.value}, {QStringLiteral("minimum"), setting.minimum},
				{QStringLiteral("maximum"), setting.maximum}, {QStringLiteral("unit"), setting.unit}});
		}
		return QString::fromUtf8(QJsonDocument(settings).toJson(QJsonDocument::Indented));
	};
	// The device tells its settings a moment after it connects, and again after each change:
	// wait for that, but not for ever.
	const auto whenTold = [this, device, done, list](bool waitAlways) {
		if (!waitAlways && !device->streamSettings().isEmpty()) {
			done(text(list(device)));
			return;
		}
		auto answered = std::make_shared<bool>(false);
		auto *guard = new QObject(this);
		const auto answer = [device = QPointer<Device>(device), done, list, answered, guard](bool told) {
			if (*answered)
				return;
			*answered = true;
			guard->deleteLater();
			if (!device)
				done(text(QStringLiteral("The session closed"), true));
			else if (!told && device->streamSettings().isEmpty())
				done(text(QStringLiteral("The device did not tell its stream settings"), true));
			else
				done(text(list(device)));
		};
		connect(device, &Device::streamSettingsChanged, guard, [answer] { answer(true); });
		QTimer::singleShot(4000, guard, [answer] { answer(false); });
	};
	if (tool == QLatin1String("stream_settings")) {
		whenTold(false);
		return;
	}
	const QString wanted = arguments.value(QLatin1String("setting")).toString();
	if (!arguments.value(QLatin1String("value")).isDouble()) {
		done(text(QStringLiteral("set_stream_setting needs a value"), true));
		return;
	}
	const int value = arguments.value(QLatin1String("value")).toInt();
	for (const StreamSetting &setting : device->streamSettings()) {
		if (setting.id != wanted)
			continue;
		if (value < setting.minimum || value > setting.maximum) {
			done(text(QStringLiteral("%1 goes from %2 to %3").arg(wanted).arg(setting.minimum).arg(setting.maximum), true));
			return;
		}
		whenTold(true);
		device->setStreamSetting(wanted, value);
		return;
	}
	done(text(QStringLiteral("This device has no stream setting named \"%1\". stream_settings gives the names.").arg(wanted), true));
}

void McpServer::keys(Session *session, const QJsonObject &arguments, Done done)
{
	// Every combination is checked before the first key goes out.
	QList<QList<quint16>> combinations;
	const QStringList words = arguments.value(QLatin1String("keys")).toString().split(QLatin1Char(' '), Qt::SkipEmptyParts);
	for (const QString &word : words) {
		QList<quint16> usages;
		// "+" joins the keys of a combination, and is itself a key when it stands alone.
		const QStringList names = word == QLatin1String("+") ? QStringList{word} : word.split(QLatin1Char('+'), Qt::SkipEmptyParts);
		for (const QString &name : names) {
			bool shift = false;
			const quint16 usage = hidUsageForKeyName(name, &shift);
			if (!usage) {
				done(text(QStringLiteral("\"%1\" is not a key name. See the description of this tool for the names.").arg(name), true));
				return;
			}
			if (shift && !usages.contains(Hid::LeftShift))
				usages.prepend(Hid::LeftShift);
			usages.append(usage);
		}
		combinations.append(usages);
	}
	if (combinations.isEmpty()) {
		done(text(QStringLiteral("key needs keys, for example \"ctrl+alt+delete\""), true));
		return;
	}
	const QPointer<Device> target(session->device());
	int at = 0;
	for (const QList<quint16> &usages : combinations) {
		QTimer::singleShot(at, this, [target, usages] {
			if (target)
				target->tapKeys(usages);
		});
		at += int(usages.size()) * 60 + 60; // tapKeys takes 30 ms a key event
	}
	const int count = int(combinations.size());
	QTimer::singleShot(at, this, [done, count] {
		done(text(count == 1 ? QStringLiteral("Pressed.") : QStringLiteral("Pressed %1 combinations.").arg(count)));
	});
}

} // namespace kvmux
