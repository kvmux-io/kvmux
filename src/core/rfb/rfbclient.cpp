// SPDX-License-Identifier: Apache-2.0
#include "core/rfb/rfbclient.h"

#include "core/keymap.h"
#include "core/rfb/applelogin.h"

#include <QLoggingCategory>
#include <QtEndian>

#include <cstring>

#include <zlib.h>

extern "C" {
#include <libavutil/des.h>
#include <libavutil/mem.h>
}

Q_LOGGING_CATEGORY(lcRfb, "kvmux.rfb", QtWarningMsg)

namespace kvmux {

namespace {

enum : qint32 {
	EncodingRaw = 0,
	EncodingCopyRect = 1,
	EncodingHextile = 5,
	EncodingTight = 7,
	EncodingZrle = 16,
	EncodingH264 = 50,
	EncodingCursor = -239,
	EncodingDesktopSize = -223,
	EncodingLastRect = -224,
	EncodingQemuExtendedKey = -258,
	EncodingFence = -312,
	EncodingContinuousUpdates = -313,
};

// A framebuffer larger than this is a broken or hostile server, not a screen.
const int kMaxSide = 16384;

quint16 be16(const uchar *p) { return qFromBigEndian<quint16>(p); }
quint32 be32(const uchar *p) { return qFromBigEndian<quint32>(p); }

void put16(QByteArray &to, quint16 value)
{
	uchar bytes[2];
	qToBigEndian(value, bytes);
	to.append(reinterpret_cast<const char *>(bytes), 2);
}

void put32(QByteArray &to, quint32 value)
{
	uchar bytes[4];
	qToBigEndian(value, bytes);
	to.append(reinterpret_cast<const char *>(bytes), 4);
}

// VNC authentication: the 16-byte challenge, encrypted with DES, the password as the key. VNC
// reads the bits of each key byte in the opposite order to DES's.
QByteArray answerChallenge(const uchar *challenge, const QString &password)
{
	uchar key[8] = {};
	const QByteArray bytes = password.toLatin1();
	for (int i = 0; i < 8 && i < bytes.size(); ++i) {
		const uchar c = uchar(bytes.at(i));
		uchar reversed = 0;
		for (int bit = 0; bit < 8; ++bit) {
			if (c & (1 << bit))
				reversed |= uchar(0x80 >> bit);
		}
		key[i] = reversed;
	}
	QByteArray answer(16, '\0');
	AVDES *des = av_des_alloc();
	av_des_init(des, key, 64, 0);
	av_des_crypt(des, reinterpret_cast<uint8_t *>(answer.data()), challenge, 2, nullptr, 0);
	av_free(des);
	return answer;
}

} // namespace

struct RfbClient::Inflater {
	z_stream stream = {};
	Inflater() { inflateInit(&stream); }
	~Inflater() { inflateEnd(&stream); }
};

RfbClient::~RfbClient() = default;

RfbClient::RfbClient(QObject *parent) : QObject(parent)
{
	// A machine's keyboard takes only so many keys at once: typed text goes out at a steady pace.
	m_typeTimer.setInterval(8);
	connect(&m_typeTimer, &QTimer::timeout, this, &RfbClient::typeNext);
	// A Mac sends a fast-moving window in pieces: the window at its new place, then, 20 to 100 ms
	// later, the areas it left. Shown between them, the picture has the window twice or cut in
	// half. So after a large update the picture waits until the server has been quiet for a
	// moment (setSettleTime), though never for long.
	m_frameTimer.setSingleShot(true);
	m_frameTimer.setTimerType(Qt::PreciseTimer);
	connect(&m_frameTimer, &QTimer::timeout, this, [this] {
		m_heldArea = 0;
		if (!m_image.isNull())
			emit frame(m_image);
	});
}

void RfbClient::start(const QString &password, const QString &user, bool allowTls)
{
	m_password = password;
	m_loginRefused = false;
	m_user = user;
	m_allowTls = allowTls;
	m_buffer.clear();
	m_position = 0;
	m_image = {};
	m_frameTimer.stop();
	m_heldArea = 0;
	m_scancodes = false;
	m_version33 = false;
	m_fullUpdateNext = false;
	m_buttons = 0;
	m_shiftsDown = 0;
	stopTyping();
	m_inflater.reset();
	for (auto &stream : m_tight)
		stream.reset();
	m_continuous = false;
	m_h264.reset();
	m_state = State::Version;
}

void RfbClient::receive(const QByteArray &bytes)
{
	if (m_state == State::Idle || m_state == State::Failed)
		return;
	m_buffer.append(bytes);
	m_updateBytes += bytes.size();
	QElapsedTimer spent;
	spent.start();
	while (m_state != State::Failed && step()) {
	}
	m_decodeNanos += spent.nsecsElapsed();
	if (m_position > 0) {
		m_buffer.remove(0, m_position);
		m_position = 0;
	}
}

void RfbClient::tlsStarted()
{
	if (m_state != State::TlsWait)
		return;
	if (m_veNCryptKind == 261) {
		m_state = State::Challenge;
	} else {
		if (m_veNCryptKind == 262) {
			const QByteArray user = m_user.toUtf8(), password = m_password.toUtf8();
			QByteArray login;
			put32(login, quint32(user.size()));
			put32(login, quint32(password.size()));
			write(login + user + password);
		}
		m_state = State::SecurityResult;
	}
	receive({});
}

void RfbClient::fail(const QString &message)
{
	if (m_state == State::Failed)
		return;
	m_state = State::Failed;
	stopTyping();
	m_buffer.clear();
	m_position = 0;
	emit failed(message);
}

void RfbClient::chooseSecurity(const QByteArray &types)
{
	const bool none = types.contains(char(1)), vnc = types.contains(char(2));
	// VeNCrypt first, when there is a way to switch to TLS: it is the only encrypted one.
	if (m_allowTls && !m_version33 && types.contains(char(19))) {
		m_plainLoginOffered = none || vnc;
		write(QByteArray(1, char(19)));
		m_state = State::VeNCryptVersion;
		return;
	}
	// A Mac's own login, when there is a user name to log in with: it is the one a Mac always
	// has, and its password does not cross the network in a form that can be replayed.
	if (!m_version33 && types.contains(char(30)) && !m_user.isEmpty() && !m_password.isEmpty()) {
		write(QByteArray(1, char(30)));
		m_state = State::AppleNumbers;
		return;
	}
	if (vnc && !none && m_password.isEmpty() && !m_version33) {
		// A password is wanted and there is none: say so, without a try that the server would
		// count as a failed login. A front end asks for it and connects again.
		m_loginRefused = true;
		fail(tr("This server asks for a password"));
	} else if (vnc && (!m_password.isEmpty() || !none)) {
		if (!m_version33)
			write(QByteArray(1, char(2)));
		m_state = State::Challenge;
	} else if (none) {
		if (!m_version33)
			write(QByteArray(1, char(1)));
		// Version 3.8 reports a result also for "none"; the older ones go straight on.
		if (m_version33) {
			write(QByteArray(1, char(1))); // ClientInit: share the desktop
			m_state = State::ServerInit;
		} else {
			m_state = State::SecurityResult;
		}
	} else if (!m_version33 && types.contains(char(30))) {
		// A Mac's Screen Sharing: only the login of one of its accounts. With the name known,
		// the password is all that is missing, and a front end can ask for it.
		m_loginRefused = !m_user.isEmpty();
		fail(m_user.isEmpty() ? tr("This is a Mac: it wants the name of one of its accounts as the user, and that account's password. Enter them in the device's settings")
		                      : tr("This is a Mac: it wants the password of its account %1").arg(m_user));
	} else {
		fail(tr("The server offers no way to log in that kvmux knows"));
	}
}

// Takes one piece off the buffer. False: it needs more bytes first.
bool RfbClient::step()
{
	switch (m_state) {
	case State::Idle:
	case State::Failed:
		return false;

	case State::Version: {
		if (available() < 12)
			return false;
		const QByteArray version(reinterpret_cast<const char *>(at()), 12);
		m_position += 12;
		if (!version.startsWith("RFB ")) {
			fail(tr("Not a VNC server"));
			return false;
		}
		const int major = version.mid(4, 3).toInt(), minor = version.mid(8, 3).toInt();
		m_version33 = major == 3 && minor < 7;
		write(m_version33 ? QByteArrayLiteral("RFB 003.003\n") : QByteArrayLiteral("RFB 003.008\n"));
		m_state = m_version33 ? State::SecurityType33 : State::SecurityTypes;
		return true;
	}

	case State::SecurityTypes: {
		if (available() < 1)
			return false;
		const int count = *at();
		if (count == 0) {
			++m_position;
			m_state = State::FailureReason;
			return true;
		}
		if (available() < 1 + count)
			return false;
		const QByteArray types(reinterpret_cast<const char *>(at(1)), count);
		m_position += 1 + count;
		chooseSecurity(types);
		return true;
	}

	case State::SecurityType33: {
		if (available() < 4)
			return false;
		const quint32 type = be32(at());
		m_position += 4;
		if (type == 0) {
			m_state = State::FailureReason;
			return true;
		}
		chooseSecurity(QByteArray(1, char(type)));
		return true;
	}

	// VeNCrypt: versions, then the kinds of login the server has, of which the client picks one.
	case State::VeNCryptVersion: {
		if (available() < 2)
			return false;
		m_position += 2;
		write(QByteArray("\0\2", 2)); // version 0.2, the one in use
		m_state = State::VeNCryptAck;
		return true;
	}

	case State::VeNCryptAck: {
		if (available() < 1)
			return false;
		if (*at() != 0) {
			fail(tr("The server's encrypted login is of a version kvmux does not have"));
			return false;
		}
		++m_position;
		m_state = State::VeNCryptKinds;
		return true;
	}

	case State::VeNCryptKinds: {
		if (available() < 1)
			return false;
		const int count = *at();
		if (available() < 1 + count * 4)
			return false;
		QList<quint32> offered;
		for (int i = 0; i < count; ++i)
			offered << be32(at(1 + i * 4));
		m_position += 1 + count * 4;

		// With a server certificate: 260 no login, 261 VNC authentication, 262 name and password.
		QList<quint32> wanted;
		if (!m_user.isEmpty())
			wanted << 262;
		if (!m_password.isEmpty())
			wanted << 261;
		wanted << 260 << 261;
		m_veNCryptKind = 0;
		for (quint32 kind : std::as_const(wanted)) {
			if (offered.contains(kind)) {
				m_veNCryptKind = kind;
				break;
			}
		}
		if (!m_veNCryptKind) {
			if (m_plainLoginOffered) {
				m_state = State::Idle;
				emit tlsUnusable();
			} else {
				m_loginRefused = offered.contains(262);
				fail(offered.contains(262) ? tr("The server wants a user name and a password")
				                           : tr("The server's encrypted logins are of kinds kvmux does not have"));
			}
			return false;
		}
		QByteArray choice;
		put32(choice, m_veNCryptKind);
		write(choice);
		m_state = State::VeNCryptTlsAck;
		return true;
	}

	case State::VeNCryptTlsAck: {
		if (available() < 1)
			return false;
		if (*at() != 1) {
			fail(tr("The server could not start the encryption"));
			return false;
		}
		++m_position;
		m_state = State::TlsWait;
		emit startTls();
		return false;
	}

	case State::TlsWait:
		return false;

	case State::Challenge: {
		if (available() < 16)
			return false;
		write(answerChallenge(at(), m_password));
		m_position += 16;
		m_state = State::SecurityResult;
		return true;
	}

	// macOS Screen Sharing: a generator, the length of the numbers, a prime and the server's key.
	case State::AppleNumbers: {
		if (available() < 4)
			return false;
		const quint16 generator = be16(at()), length = be16(at(2));
		if (available() < 4 + 2 * qsizetype(length))
			return false;
		const QByteArray prime(reinterpret_cast<const char *>(at(4)), length);
		const QByteArray serverKey(reinterpret_cast<const char *>(at(4 + length)), length);
		m_position += 4 + 2 * qsizetype(length);
		const QByteArray answer = appleLoginAnswer(generator, prime, serverKey, m_user, m_password);
		if (answer.isEmpty()) {
			fail(tr("The Mac's login sent numbers that cannot be used"));
			return false;
		}
		write(answer);
		m_state = State::SecurityResult;
		return true;
	}

	case State::SecurityResult: {
		if (available() < 4)
			return false;
		const quint32 result = be32(at());
		m_position += 4;
		if (result != 0) {
			m_loginRefused = true;
			fail(m_user.isEmpty() ? tr("The server refused the password") : tr("The server refused the user name or the password"));
			return false;
		}
		write(QByteArray(1, char(1))); // ClientInit: share the desktop
		m_state = State::ServerInit;
		return true;
	}

	case State::FailureReason: {
		if (available() < 4)
			return false;
		const quint32 length = be32(at());
		if (length > 4096 || available() < 4 + qsizetype(length))
			return length > 4096 ? (fail(tr("The server refused the connection")), false) : false;
		fail(tr("The server refused the connection: %1").arg(QString::fromUtf8(reinterpret_cast<const char *>(at(4)), length)));
		return false;
	}

	case State::ServerInit: {
		if (available() < 24)
			return false;
		const quint32 nameLength = be32(at(20));
		if (nameLength > 4096) {
			fail(tr("The server sent a broken greeting"));
			return false;
		}
		if (available() < 24 + qsizetype(nameLength))
			return false;
		const int width = be16(at(0)), height = be16(at(2));
		const QString name = QString::fromUtf8(reinterpret_cast<const char *>(at(24)), nameLength);
		m_position += 24 + nameLength;
		if (width <= 0 || height <= 0 || width > kMaxSide || height > kMaxSide) {
			fail(tr("The server sent a broken greeting"));
			return false;
		}
		m_image = QImage(width, height, QImage::Format_RGB32);
		m_image.fill(Qt::black);

		// Pixels as QImage::Format_RGB32 has them in memory on every machine Qt runs on today:
		// four bytes, blue first.
		QByteArray format;
		format.append(char(0)).append(3, '\0');
		format.append(char(32)).append(char(24)).append(char(0)).append(char(1)); // bits, depth, little-endian, true colour
		put16(format, 255);
		put16(format, 255);
		put16(format, 255);
		format.append(char(16)).append(char(8)).append(char(0)).append(3, '\0'); // shifts: red, green, blue
		write(format);

		// In the order of preference. No JPEG quality is named, so Tight stays exact: a console's
		// small text must not smear.
		// H.264 is not exact, but a server that has it moves a whole screen smoothly with it;
		// setH264Allowed() leaves it out.
		QList<qint32> encodings = {EncodingTight, EncodingZrle, EncodingHextile, EncodingCopyRect, EncodingRaw, EncodingDesktopSize,
								   EncodingLastRect, EncodingCursor, EncodingQemuExtendedKey, EncodingFence, EncodingContinuousUpdates};
		if (m_h264Allowed)
			encodings.prepend(EncodingH264);
		QByteArray set;
		set.append(char(2)).append(char(0));
		put16(set, quint16(encodings.size()));
		for (qint32 encoding : std::as_const(encodings))
			put32(set, quint32(encoding));
		write(set);

		m_state = State::Message;
		emit ready(m_image.size(), name);
		requestUpdate(false);
		return true;
	}

	case State::Message: {
		if (available() < 1)
			return false;
		switch (*at()) {
		case 0: // FramebufferUpdate
			if (available() < 4)
				return false;
			m_rectsLeft = be16(at(2));
			m_position += 4;
			// Ask for the next update now, not when this one has arrived and is drawn: the
			// server can work on it meanwhile, which is worth a third of the pictures a second
			// with a server that sends one update for each request.
			requestUpdate(true);
			if (m_rectsLeft == 0)
				updateDone();
			else
				m_state = State::RectHeader;
			return true;
		case 1: // SetColourMapEntries: not for true colour, skipped
			if (available() < 6)
				return false;
			m_skip = qsizetype(be16(at(4))) * 6;
			m_position += 6;
			m_state = State::Skip;
			return true;
		case 2: // Bell
			++m_position;
			return true;
		case 3: // ServerCutText: the server's clipboard, not used yet
			if (available() < 8)
				return false;
			m_skip = be32(at(4));
			m_position += 8;
			m_state = State::Skip;
			return true;
		case 150: // EndOfContinuousUpdates: also how a server says that it knows them
			++m_position;
			if (!m_continuous)
				enableContinuousUpdates();
			return true;
		case 248: { // ServerFence: a mark in the stream, sent back so the server can time the way
			if (available() < 9)
				return false;
			const quint32 flags = be32(at(4));
			const int length = *at(8);
			if (length > 64) {
				fail(tr("The server sent a broken message"));
				return false;
			}
			if (available() < 9 + length)
				return false;
			const QByteArray payload(reinterpret_cast<const char *>(at(9)), length);
			m_position += 9 + length;
			answerFence(flags, payload);
			return true;
		}
		default:
			fail(tr("The server sent a message kvmux does not know (%1)").arg(*at()));
			return false;
		}
	}

	case State::Skip: {
		const qsizetype now = qMin(m_skip, available());
		m_position += now;
		m_skip -= now;
		if (m_skip > 0)
			return false;
		m_state = State::Message;
		return true;
	}

	case State::RectHeader: {
		if (available() < 12)
			return false;
		m_x = be16(at(0));
		m_y = be16(at(2));
		m_w = be16(at(4));
		m_h = be16(at(6));
		m_encoding = qint32(be32(at(8)));
		m_position += 12;
		m_row = 0;
		m_tileX = m_tileY = 0;
		if (m_encoding >= 0) {
			m_updateArea += qint64(m_w) * m_h;
			if (!m_updateEncodings.contains(m_encoding))
				m_updateEncodings.append(m_encoding);
		}

		switch (m_encoding) {
		case EncodingDesktopSize: {
			if (m_w <= 0 || m_h <= 0 || m_w > kMaxSide || m_h > kMaxSide) {
				fail(tr("The server sent a broken screen size"));
				return false;
			}
			m_image = QImage(m_w, m_h, QImage::Format_RGB32);
			m_image.fill(Qt::black);
			m_fullUpdateNext = true;
			rectDone();
			return true;
		}
		case EncodingQemuExtendedKey:
			m_scancodes = true;
			rectDone();
			return true;
		case EncodingLastRect:
			m_rectsLeft = 1;
			rectDone();
			return true;
		case EncodingCursor: // x and y are the hot spot
			if (m_w > 1024 || m_h > 1024) {
				fail(tr("The server sent a broken pointer shape"));
				return false;
			}
			if (m_w == 0 || m_h == 0) {
				QImage none(1, 1, QImage::Format_ARGB32);
				none.fill(Qt::transparent);
				emit cursor(none, QPoint());
				rectDone();
				return true;
			}
			m_state = State::RectData;
			return true;
		case EncodingRaw:
		case EncodingCopyRect:
		case EncodingHextile:
		case EncodingTight:
		case EncodingZrle:
		case EncodingH264:
			if (m_x + m_w > m_image.width() || m_y + m_h > m_image.height()) {
				fail(tr("The server sent a rectangle outside the screen"));
				return false;
			}
			if ((m_w == 0 || m_h == 0) && m_encoding != EncodingZrle && m_encoding != EncodingTight && m_encoding != EncodingH264) { // those three have bytes to read
				rectDone();
				return true;
			}
			m_state = State::RectData;
			return true;
		default:
			fail(tr("The server used an encoding kvmux did not ask for (%1)").arg(m_encoding));
			return false;
		}
	}

	case State::RectData:
		return readRect();
	}
	return false;
}

bool RfbClient::readRect()
{
	if (m_encoding == EncodingCursor) {
		// The pixels, then one bit a pixel that says where the shape is, rows padded to bytes.
		const qsizetype pixels = qsizetype(m_w) * m_h * 4, maskRow = (m_w + 7) / 8;
		if (available() < pixels + maskRow * m_h)
			return false;
		QImage shape(m_w, m_h, QImage::Format_ARGB32);
		for (int row = 0; row < m_h; ++row) {
			quint32 *line = reinterpret_cast<quint32 *>(shape.scanLine(row));
			memcpy(line, at(qsizetype(row) * m_w * 4), size_t(m_w) * 4);
			const uchar *mask = at(pixels + row * maskRow);
			for (int x = 0; x < m_w; ++x)
				line[x] = (mask[x / 8] & (0x80 >> (x % 8))) ? (line[x] | 0xff000000u) : 0u;
		}
		m_position += pixels + maskRow * m_h;
		emit cursor(shape, QPoint(m_x, m_y));
		rectDone();
		return true;
	}
	if (m_encoding == EncodingRaw) {
		const qsizetype rowBytes = qsizetype(m_w) * 4;
		if (available() < rowBytes)
			return false;
		while (m_row < m_h && available() >= rowBytes) {
			memcpy(m_image.scanLine(m_y + m_row) + qsizetype(m_x) * 4, at(), size_t(rowBytes));
			m_position += rowBytes;
			++m_row;
		}
		if (m_row == m_h)
			rectDone();
		return true;
	}
	if (m_encoding == EncodingCopyRect) {
		if (available() < 4)
			return false;
		const int fromX = be16(at(0)), fromY = be16(at(2));
		m_position += 4;
		if (fromX + m_w > m_image.width() || fromY + m_h > m_image.height()) {
			fail(tr("The server sent a rectangle outside the screen"));
			return false;
		}
		// Through a copy: the two rectangles may overlap.
		const QImage source = m_image.copy(fromX, fromY, m_w, m_h);
		for (int row = 0; row < m_h; ++row)
			memcpy(m_image.scanLine(m_y + row) + qsizetype(m_x) * 4, source.constScanLine(row), size_t(m_w) * 4);
		rectDone();
		return true;
	}
	if (m_encoding == EncodingZrle)
		return readZrle();
	if (m_encoding == EncodingTight)
		return readTight();
	if (m_encoding == EncodingH264)
		return readH264();
	return readHextile();
}

bool RfbClient::readH264()
{
	// The data's length, flags (RfbH264::Flag), then the data: pictures of this rectangle's
	// own stream.
	if (available() < 8)
		return false;
	const quint32 length = be32(at(0)), flags = be32(at(4));
	if (length > 64u * 1024 * 1024) {
		fail(tr("The server sent a broken picture"));
		return false;
	}
	if (available() < 8 + qsizetype(length))
		return false;
	const QByteArray data(reinterpret_cast<const char *>(at(8)), qsizetype(length));
	m_position += 8 + qsizetype(length);
	if (!(m_w == 0 || m_h == 0) || flags)
		m_h264.decode(QRect(m_x, m_y, m_w, m_h), flags, data, &m_image);
	rectDone();
	return true;
}

// ZRLE: the rectangle's bytes, compressed with zlib, in one stream that runs through the whole
// connection. Decompressed, they are tiles of 64 x 64 (drawZrle).
bool RfbClient::readZrle()
{
	if (available() < 4)
		return false;
	const quint32 length = be32(at());
	if (length > 64u * 1024 * 1024) {
		fail(tr("The server sent a broken picture"));
		return false;
	}
	if (available() < 4 + qsizetype(length))
		return false;

	if (!m_inflater)
		m_inflater = std::make_unique<Inflater>();
	// No tile is larger decompressed than its pixels and a byte; more is a broken server.
	const qsizetype limit = qsizetype(m_w) * m_h * 3 + (qsizetype(m_w) / 64 + 1) * (m_h / 64 + 1) + 1024;
	QByteArray data;
	z_stream &stream = m_inflater->stream;
	stream.next_in = const_cast<Bytef *>(at(4));
	stream.avail_in = length;
	for (;;) {
		const qsizetype had = data.size();
		data.resize(had + 65536);
		stream.next_out = reinterpret_cast<Bytef *>(data.data()) + had;
		stream.avail_out = 65536;
		const int result = inflate(&stream, Z_SYNC_FLUSH);
		data.resize(had + 65536 - stream.avail_out);
		if ((result != Z_OK && result != Z_BUF_ERROR) || data.size() > limit) {
			fail(tr("The server sent a broken picture"));
			return false;
		}
		if (stream.avail_out != 0) // all of this rectangle's input is used up
			break;
	}
	m_position += 4 + length;
	if (!drawZrle(data)) {
		fail(tr("The server sent a broken picture"));
		return false;
	}
	rectDone();
	return true;
}

// Tight: a rectangle is one colour, a JPEG picture, or pixels compressed with zlib in one of
// four streams, after one of three filters: none, a palette, or the difference to what the
// pixels beside and above predict. A pixel is three bytes here, red first.
bool RfbClient::readTight()
{
	qsizetype offset = 0;
	const auto have = [this, &offset](qsizetype more) { return available() >= offset + more; };
	// A length in one to three bytes: seven bits, seven bits, eight bits, lowest first.
	const auto compact = [this, &offset, &have](quint32 *length) {
		*length = 0;
		for (int i = 0; i < 3; ++i) {
			if (!have(1))
				return false;
			const uchar byte = *at(offset++);
			*length |= quint32(i < 2 ? byte & 0x7f : byte) << (7 * i);
			if (i == 2 || !(byte & 0x80))
				break;
		}
		return true;
	};
	const auto broken = [this] {
		fail(tr("The server sent a broken picture"));
		return false;
	};
	const auto resetStreams = [this](uchar control) {
		for (int i = 0; i < 4; ++i)
			if ((control & (1 << i)) && m_tight[i])
				inflateReset(&m_tight[i]->stream);
	};
	const auto rgb = [](const uchar *from) { return quint32(from[0]) << 16 | quint32(from[1]) << 8 | quint32(from[2]); };

	if (!have(1))
		return false;
	const uchar control = *at(offset++);
	const int kind = control >> 4;

	if (kind == 8) { // one colour
		if (!have(3))
			return false;
		const quint32 colour = rgb(at(offset));
		offset += 3;
		resetStreams(control);
		for (int row = 0; row < m_h; ++row) {
			quint32 *line = reinterpret_cast<quint32 *>(m_image.scanLine(m_y + row)) + m_x;
			std::fill(line, line + m_w, colour);
		}
		m_position += offset;
		rectDone();
		return true;
	}

	if (kind == 9) { // a JPEG picture
		quint32 length = 0;
		if (!compact(&length) || !have(length))
			return false;
		resetStreams(control);
		const QImage picture = QImage::fromData(QByteArrayView(reinterpret_cast<const char *>(at(offset)), qsizetype(length)), "JPG")
			.convertToFormat(QImage::Format_RGB32);
		if (picture.width() != m_w || picture.height() != m_h)
			return broken();
		for (int row = 0; row < m_h; ++row)
			memcpy(m_image.scanLine(m_y + row) + qsizetype(m_x) * 4, picture.constScanLine(row), size_t(m_w) * 4);
		m_position += offset + length;
		rectDone();
		return true;
	}
	if (kind > 9)
		return broken();

	// Compressed pixels.
	const int streamId = kind & 3;
	int filter = 0;
	quint32 palette[256];
	int colours = 0;
	if (kind & 4) {
		if (!have(1))
			return false;
		filter = *at(offset++);
		if (filter > 2)
			return broken();
		if (filter == 1) {
			if (!have(1))
				return false;
			colours = *at(offset++) + 1;
			if (!have(qsizetype(colours) * 3))
				return false;
			for (int i = 0; i < colours; ++i, offset += 3)
				palette[i] = rgb(at(offset));
		}
	}
	const qsizetype rowBytes = filter == 1 ? (colours == 2 ? (m_w + 7) / 8 : m_w) : qsizetype(m_w) * 3;
	const qsizetype size = rowBytes * m_h;
	QByteArray data;
	if (size < 12) { // too little to be worth compressing
		if (!have(size))
			return false;
		data = QByteArray(reinterpret_cast<const char *>(at(offset)), size);
		offset += size;
		resetStreams(control);
	} else {
		quint32 length = 0;
		if (!compact(&length) || !have(length))
			return false;
		resetStreams(control);
		if (!m_tight[streamId])
			m_tight[streamId] = std::make_unique<Inflater>();
		z_stream &stream = m_tight[streamId]->stream;
		data.resize(size);
		stream.next_in = const_cast<Bytef *>(at(offset));
		stream.avail_in = length;
		stream.next_out = reinterpret_cast<Bytef *>(data.data());
		stream.avail_out = uInt(size);
		const int result = inflate(&stream, Z_SYNC_FLUSH);
		if ((result != Z_OK && result != Z_STREAM_END) || stream.avail_out != 0 || stream.avail_in != 0)
			return broken();
		offset += length;
	}

	const uchar *bytes = reinterpret_cast<const uchar *>(data.constData());
	if (filter == 1) {
		for (int row = 0; row < m_h; ++row) {
			quint32 *line = reinterpret_cast<quint32 *>(m_image.scanLine(m_y + row)) + m_x;
			const uchar *from = bytes + row * rowBytes;
			for (int x = 0; x < m_w; ++x) {
				const int index = colours == 2 ? (from[x / 8] >> (7 - x % 8)) & 1 : from[x];
				if (index >= colours)
					return broken();
				line[x] = palette[index];
			}
		}
	} else if (filter == 2) {
		// Each value is the difference to left + above - above left, kept within a byte's range.
		QByteArray above(qsizetype(m_w) * 3, '\0'), current(qsizetype(m_w) * 3, '\0');
		for (int row = 0; row < m_h; ++row) {
			quint32 *line = reinterpret_cast<quint32 *>(m_image.scanLine(m_y + row)) + m_x;
			const uchar *from = bytes + row * rowBytes;
			uchar *now = reinterpret_cast<uchar *>(current.data());
			const uchar *up = reinterpret_cast<const uchar *>(above.constData());
			for (int x = 0; x < m_w; ++x) {
				for (int c = 0; c < 3; ++c) {
					const int left = x ? now[(x - 1) * 3 + c] : 0;
					const int upLeft = x ? up[(x - 1) * 3 + c] : 0;
					const int predicted = qBound(0, left + up[x * 3 + c] - upLeft, 255);
					now[x * 3 + c] = uchar(from[x * 3 + c] + predicted);
				}
				line[x] = rgb(now + x * 3);
			}
			above.swap(current);
		}
	} else {
		for (int row = 0; row < m_h; ++row) {
			quint32 *line = reinterpret_cast<quint32 *>(m_image.scanLine(m_y + row)) + m_x;
			const uchar *from = bytes + row * rowBytes;
			for (int x = 0; x < m_w; ++x)
				line[x] = rgb(from + x * 3);
		}
	}
	m_position += offset;
	rectDone();
	return true;
}

// A fence comes back as it came, without the request mark and without flags kvmux does not
// know: the server learns from it how long its data takes to arrive and be read.
void RfbClient::answerFence(quint32 flags, const QByteArray &payload)
{
	constexpr quint32 kRequest = 0x80000000u, kKnown = 0x7; // block before, block after, sync next
	if (!(flags & kRequest))
		return; // an answer to a fence of ours: kvmux sends none
	QByteArray fence;
	fence.append('\xf8').append(3, '\0');
	put32(fence, flags & kKnown);
	fence.append(char(payload.size())).append(payload);
	write(fence);
}

// From here on the server sends updates as the screen changes, at the pace it finds the
// connection can take, and no request is needed for them.
void RfbClient::enableContinuousUpdates()
{
	QByteArray enable;
	enable.append('\x96').append(char(1));
	put16(enable, 0);
	put16(enable, 0);
	put16(enable, quint16(m_image.width()));
	put16(enable, quint16(m_image.height()));
	write(enable);
	if (!m_continuous)
		qCDebug(lcRfb) << "the server sends updates unasked from here on";
	m_continuous = true;
}

// False: the data ends too early, or says something impossible.
bool RfbClient::drawZrle(const QByteArray &data)
{
	const uchar *p = reinterpret_cast<const uchar *>(data.constData());
	const uchar *const end = p + data.size();
	// A pixel is three bytes here, blue first: the fourth byte of ours carries nothing.
	const auto pixel = [](const uchar *from) { return quint32(from[0]) | quint32(from[1]) << 8 | quint32(from[2]) << 16; };
	const auto runLength = [&p, end](int *length) {
		int run = 1;
		for (;;) {
			if (p >= end)
				return false;
			const uchar byte = *p++;
			run += byte;
			if (byte != 255)
				break;
		}
		*length = run;
		return true;
	};

	for (int tileY = 0; tileY < m_h; tileY += 64) {
		for (int tileX = 0; tileX < m_w; tileX += 64) {
			const int w = qMin(64, m_w - tileX), h = qMin(64, m_h - tileY), count = w * h;
			quint32 tile[64 * 64];
			if (p >= end)
				return false;
			const int kind = *p++;
			quint32 palette[127];
			const int paletteSize = kind >= 130 ? kind - 128 : (kind >= 2 && kind <= 16 ? kind : 0);
			if (paletteSize) {
				if (end - p < paletteSize * 3)
					return false;
				for (int i = 0; i < paletteSize; ++i, p += 3)
					palette[i] = pixel(p);
			}

			if (kind == 0) { // every pixel
				if (end - p < count * 3)
					return false;
				for (int i = 0; i < count; ++i, p += 3)
					tile[i] = pixel(p);
			} else if (kind == 1) { // one colour
				if (end - p < 3)
					return false;
				std::fill(tile, tile + count, pixel(p));
				p += 3;
			} else if (kind <= 16) { // a few colours: a number for each pixel, in 1, 2 or 4 bits
				const int bits = paletteSize == 2 ? 1 : (paletteSize <= 4 ? 2 : 4);
				const int rowBytes = (w * bits + 7) / 8;
				if (end - p < qsizetype(rowBytes) * h)
					return false;
				for (int y = 0; y < h; ++y, p += rowBytes) {
					for (int x = 0; x < w; ++x) {
						const int at = x * bits;
						const int index = (p[at / 8] >> (8 - bits - at % 8)) & ((1 << bits) - 1);
						if (index >= paletteSize)
							return false;
						tile[y * w + x] = palette[index];
					}
				}
			} else if (kind == 128) { // runs of one colour
				for (int done = 0; done < count;) {
					if (end - p < 3)
						return false;
					const quint32 colour = pixel(p);
					p += 3;
					int run = 0;
					if (!runLength(&run) || run > count - done)
						return false;
					std::fill(tile + done, tile + done + run, colour);
					done += run;
				}
			} else if (kind >= 130) { // runs of a few colours
				for (int done = 0; done < count;) {
					if (p >= end)
						return false;
					const int entry = *p++;
					int run = 1;
					if ((entry & 128) && !runLength(&run))
						return false;
					if ((entry & 127) >= paletteSize || run > count - done)
						return false;
					std::fill(tile + done, tile + done + run, palette[entry & 127]);
					done += run;
				}
			} else {
				return false; // 17 to 127 and 129 mean nothing
			}

			for (int y = 0; y < h; ++y)
				memcpy(m_image.scanLine(m_y + tileY + y) + qsizetype(m_x + tileX) * 4, tile + y * w, size_t(w) * 4);
		}
	}
	return true;
}

// Hextile: the rectangle in tiles of 16 x 16, each either raw or a background with coloured
// rectangles on it. One call reads one tile.
bool RfbClient::readHextile()
{
	const int tileW = qMin(16, m_w - m_tileX), tileH = qMin(16, m_h - m_tileY);
	if (available() < 1)
		return false;
	const uchar kind = *at();
	const int left = m_x + m_tileX, top = m_y + m_tileY;

	if (kind & 1) { // raw
		const qsizetype need = 1 + qsizetype(tileW) * tileH * 4;
		if (available() < need)
			return false;
		for (int row = 0; row < tileH; ++row)
			memcpy(m_image.scanLine(top + row) + qsizetype(left) * 4, at(1 + qsizetype(row) * tileW * 4), size_t(tileW) * 4);
		m_position += need;
	} else {
		qsizetype need = 1;
		if (kind & 2)
			need += 4;
		if (kind & 4)
			need += 4;
		int subrects = 0;
		const bool coloured = kind & 16;
		if (kind & 8) {
			if (available() < need + 1)
				return false;
			subrects = *at(need);
			need += 1 + qsizetype(subrects) * (coloured ? 6 : 2);
		}
		if (available() < need)
			return false;

		qsizetype offset = 1;
		if (kind & 2) {
			memcpy(&m_background, at(offset), 4);
			offset += 4;
		}
		if (kind & 4) {
			memcpy(&m_foreground, at(offset), 4);
			offset += 4;
		}
		for (int row = 0; row < tileH; ++row) {
			quint32 *line = reinterpret_cast<quint32 *>(m_image.scanLine(top + row)) + left;
			std::fill(line, line + tileW, m_background);
		}
		if (kind & 8) {
			++offset;
			for (int i = 0; i < subrects; ++i) {
				quint32 colour = m_foreground;
				if (coloured) {
					memcpy(&colour, at(offset), 4);
					offset += 4;
				}
				const uchar xy = *at(offset), wh = *at(offset + 1);
				offset += 2;
				const int x = xy >> 4, y = xy & 15, w = (wh >> 4) + 1, h = (wh & 15) + 1;
				if (x + w > tileW || y + h > tileH)
					continue; // outside its tile: a broken server, drawn nowhere
				for (int row = 0; row < h; ++row) {
					quint32 *line = reinterpret_cast<quint32 *>(m_image.scanLine(top + y + row)) + left + x;
					std::fill(line, line + w, colour);
				}
			}
		}
		m_position += need;
	}

	m_tileX += 16;
	if (m_tileX >= m_w) {
		m_tileX = 0;
		m_tileY += 16;
		if (m_tileY >= m_h)
			rectDone();
	}
	return true;
}

void RfbClient::rectDone()
{
	if (--m_rectsLeft > 0)
		m_state = State::RectHeader;
	else
		updateDone();
}

void RfbClient::updateDone()
{
	m_state = State::Message;
	const bool full = m_fullUpdateNext;
	m_fullUpdateNext = false;
	qCDebug(lcRfb) << "update after" << (m_updateClock.isValid() ? m_updateClock.elapsed() : 0) << "ms," << m_updateBytes << "bytes,"
		<< m_updateArea << "pixels, encodings" << m_updateEncodings << "decoded in" << m_decodeNanos / 1000000.0 << "ms, buffered" << available();
	const qint64 area = m_updateArea;
	m_updateClock.start();
	m_updateBytes = m_updateArea = m_decodeNanos = 0;
	m_updateEncodings.clear();
	if (!full)
		showUpdate(area);
	else
		requestUpdate(false); // a new screen size: all of it, beside the request already sent
}

void RfbClient::setSettleTime(int milliseconds)
{
	m_settle = qBound(0, milliseconds, 200);
}

void RfbClient::showUpdate(qint64 area)
{
	constexpr qint64 kSmall = 10000; // the pointer and other small changes: they neither start nor prolong a wait
	constexpr qint64 kLarge = 200000;
	const bool waiting = m_heldArea > 0;
	if (m_settle <= 0 || (!waiting && area < kLarge)) {
		emit frame(m_image);
		return;
	}
	if (waiting && area < kSmall)
		return; // shown with what waits
	if (!waiting) {
		m_heldArea = area;
		m_heldClock.start();
	}
	// Quiet for the settle time, or four times that since the first piece: a steady stream of
	// large updates (a video) is still shown several times a second.
	const qint64 left = qMax<qint64>(1, 4 * m_settle - m_heldClock.elapsed());
	m_frameTimer.start(int(qMin<qint64>(m_settle, left)));
}

void RfbClient::requestUpdate(bool incremental)
{
	if (m_continuous) {
		if (incremental)
			return; // they come unasked
		enableContinuousUpdates(); // for the screen's new size
	}
	QByteArray request;
	request.append(char(3)).append(char(incremental ? 1 : 0));
	put16(request, 0);
	put16(request, 0);
	put16(request, quint16(m_image.width()));
	put16(request, quint16(m_image.height()));
	write(request);
}

void RfbClient::sendKey(quint16 hidUsage, bool down)
{
	if (!isReady())
		return;
	if (hidUsage == Hid::LeftShift || hidUsage == Hid::RightShift)
		m_shiftsDown = qMax(0, m_shiftsDown + (down ? 1 : -1));
	quint32 keysym = x11KeysymFromHidUsage(hidUsage);
	// A letter's keysym says its case. QEMU compares that with the Shift it has seen, takes a
	// mismatch for a Caps Lock that differs between the two sides, and presses Caps Lock on the
	// machine to "fix" it. So the case must follow Shift.
	if (m_shiftsDown > 0 && keysym >= 'a' && keysym <= 'z')
		keysym -= 'a' - 'A';
	quint8 code = 0;
	bool extended = false;
	if (m_scancodes && pcScancodeFromHidUsage(hidUsage, &code, &extended)) {
		QByteArray message;
		message.append('\xff').append(char(0));
		put16(message, down ? 1 : 0);
		put32(message, keysym);
		put32(message, quint32(code) | (extended ? 0x80u : 0u));
		write(message);
		return;
	}
	if (keysym)
		sendKeysym(keysym, down);
}

void RfbClient::sendKeysym(quint32 keysym, bool down)
{
	QByteArray message;
	message.append(char(4)).append(char(down ? 1 : 0)).append(2, '\0');
	put32(message, keysym);
	write(message);
}

void RfbClient::typeText(const QString &text)
{
	if (!isReady())
		return;
	for (const uint character : text.toUcs4()) {
		if (m_scancodes) {
			quint16 usage = 0;
			bool shift = false;
			if (character > 126 || !hidUsageForAscii(char(character), &usage, &shift))
				continue;
			if (shift)
				m_typing.enqueue({Hid::LeftShift, 0, true});
			m_typing.enqueue({usage, 0, true});
			m_typing.enqueue({usage, 0, false});
			if (shift)
				m_typing.enqueue({Hid::LeftShift, 0, false});
			continue;
		}
		// Keysyms: Latin-1 as it is, the rest of Unicode above 0x01000000; Enter and Tab have
		// their own.
		quint32 keysym = 0;
		if (character == '\n')
			keysym = 0xff0d;
		else if (character == '\t')
			keysym = 0xff09;
		else if (character >= 0x20 && character <= 0xff && character != 0x7f)
			keysym = character;
		else if (character > 0xff)
			keysym = 0x01000000u | character;
		if (!keysym)
			continue;
		m_typing.enqueue({0, keysym, true});
		m_typing.enqueue({0, keysym, false});
	}
	if (!m_typing.isEmpty() && !m_typeTimer.isActive())
		m_typeTimer.start();
}

void RfbClient::stopTyping()
{
	m_typeTimer.stop();
	m_typing.clear();
}

void RfbClient::typeNext()
{
	if (m_typing.isEmpty() || !isReady()) {
		stopTyping();
		return;
	}
	const KeyStep step = m_typing.dequeue();
	if (step.usage)
		sendKey(step.usage, step.down);
	else
		sendKeysym(step.keysym, step.down);
}

void RfbClient::sendPointer()
{
	QByteArray message;
	message.append(char(5)).append(char(m_buttons));
	put16(message, quint16(m_pointerX));
	put16(message, quint16(m_pointerY));
	write(message);
}

void RfbClient::sendPointerMove(double x, double y)
{
	if (!isReady())
		return;
	m_pointerX = qBound(0, qRound(x * (m_image.width() - 1)), m_image.width() - 1);
	m_pointerY = qBound(0, qRound(y * (m_image.height() - 1)), m_image.height() - 1);
	sendPointer();
}

void RfbClient::sendPointerButton(MouseButton button, bool down)
{
	if (!isReady())
		return;
	quint8 bit = 0;
	switch (button) {
	case MouseButton::Left: bit = 1; break;
	case MouseButton::Middle: bit = 2; break;
	case MouseButton::Right: bit = 4; break;
	default: return; // RFB has no back and forward buttons
	}
	m_buttons = down ? (m_buttons | bit) : (m_buttons & ~bit);
	sendPointer();
}

void RfbClient::sendWheel(int dx, int dy)
{
	if (!isReady())
		return;
	// The wheel is four more buttons: 8 and 16 up and down, 32 and 64 left and right.
	const auto notches = [this](int count, quint8 forward, quint8 backward) {
		const quint8 bit = count > 0 ? forward : backward;
		for (int i = 0; i < qAbs(count) && i < 20; ++i) {
			m_buttons |= bit;
			sendPointer();
			m_buttons &= ~bit;
			sendPointer();
		}
	};
	notches(dy, 8, 16);
	notches(dx, 64, 32);
}

} // namespace kvmux
