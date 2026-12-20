#include "core/mcp/mcpserver.h"

#include "core/keymap.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QPointer>
#include <QTimer>

#include <memory>

namespace kvmux {

namespace {

const int kConnectTimeout = 20000; // ms, for a device to connect and show its first picture
const char *const kProtocolVersions[] = {"2025-06-18", "2025-03-26", "2024-11-05"};

const char *const kInstructions =
	"kvmux controls computers through KVM devices: you see a computer's screen and use its keyboard and mouse, "
	"as a person at its desk would, also when it shows a boot menu, a login screen or a crash.\n"
	"- list_devices names the devices. Every other tool takes one of those names and connects by itself.\n"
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
		session->setAgentAttached(false);
}

QJsonObject McpServer::describe(const DeviceConfig &config) const
{
	QJsonObject device{{QStringLiteral("name"), config.name}, {QStringLiteral("kind"), config.driver},
		{QStringLiteral("address"), config.url.toString()}};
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
			if (device->state() == Device::State::Connected && (!needPicture || watched->feed()->latestFrame().isValid())) {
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

void McpServer::withSession(const QJsonObject &arguments, bool needPicture, bool needControl, WithSession then)
{
	const QString name = arguments.value(QLatin1String("device")).toString();
	QString id;
	for (const DeviceConfig &config : m_sessions->store()->devices()) {
		if (config.name.compare(name, Qt::CaseInsensitive) == 0 || config.id == name)
			id = config.id;
	}
	if (id.isEmpty()) {
		then(nullptr, QStringLiteral("There is no device named \"%1\". list_devices gives the names.").arg(name));
		return;
	}
	const bool view = arguments.contains(QLatin1String("view")) ? arguments.value(QLatin1String("view")).toBool() : m_viewByDefault;
	const bool viewAsked = arguments.contains(QLatin1String("view"));
	m_sessions->open(id, [this, needPicture, needControl, view, viewAsked, then](Session *session, const QString &error) {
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

void McpServer::call(const QString &tool, const QJsonObject &arguments, Done done)
{
	if (tool == QLatin1String("list_devices")) {
		listDevices(done);
		return;
	}
	if (tool == QLatin1String("disconnect")) {
		const QString name = arguments.value(QLatin1String("device")).toString();
		for (Session *session : m_sessions->sessions()) {
			if (session->device()->config().name.compare(name, Qt::CaseInsensitive) == 0 && session->agentAttached()) {
				const bool stays = session->personAttached();
				session->setAgentAttached(false);
				done(text(stays ? QStringLiteral("You left %1. Its session stays open for the person.").arg(name)
								: QStringLiteral("Disconnected from %1.").arg(name)));
				return;
			}
		}
		done(text(QStringLiteral("You had no session on \"%1\".").arg(name)));
		return;
	}

	static const QStringList inputTools = {QStringLiteral("mouse_move"), QStringLiteral("mouse_click"), QStringLiteral("mouse_drag"),
		QStringLiteral("mouse_scroll"), QStringLiteral("key"), QStringLiteral("type_text")};
	const bool isInput = inputTools.contains(tool);
	if (!isInput && tool != QLatin1String("connect") && tool != QLatin1String("screenshot")) {
		done(text(QStringLiteral("kvmux has no tool named %1").arg(tool), true));
		return;
	}
	const bool needPicture = tool != QLatin1String("key") && tool != QLatin1String("type_text");
	withSession(arguments, needPicture, isInput, [this, tool, arguments, done](Session *session, const QString &error) {
		if (!session) {
			done(text(error, true));
			return;
		}
		if (tool == QLatin1String("connect")) {
			done(text(QString::fromUtf8(QJsonDocument(describe(session->device()->config())).toJson(QJsonDocument::Indented))));
		} else if (tool == QLatin1String("screenshot")) {
			screenshot(session, arguments, done);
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
			later(20, [point](Device *d) { d->sendMouseMoveAbsolute(point.x(), point.y()); });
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
