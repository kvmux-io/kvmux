#include "core/rfb/rfbclient.h"

#include "core/keymap.h"

#include <QtEndian>

#include <cstring>

extern "C" {
#include <libavutil/des.h>
#include <libavutil/mem.h>
}

namespace kvmux {

namespace {

enum : qint32 {
	EncodingRaw = 0,
	EncodingCopyRect = 1,
	EncodingHextile = 5,
	EncodingCursor = -239,
	EncodingDesktopSize = -223,
	EncodingLastRect = -224,
	EncodingQemuExtendedKey = -258,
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

RfbClient::RfbClient(QObject *parent) : QObject(parent)
{
	// A machine's keyboard takes only so many keys at once: typed text goes out at a steady pace.
	m_typeTimer.setInterval(8);
	connect(&m_typeTimer, &QTimer::timeout, this, &RfbClient::typeNext);
}

void RfbClient::start(const QString &password)
{
	m_password = password;
	m_buffer.clear();
	m_position = 0;
	m_image = {};
	m_scancodes = false;
	m_version33 = false;
	m_fullUpdateNext = false;
	m_buttons = 0;
	m_shiftsDown = 0;
	stopTyping();
	m_state = State::Version;
}

void RfbClient::receive(const QByteArray &bytes)
{
	if (m_state == State::Idle || m_state == State::Failed)
		return;
	m_buffer.append(bytes);
	while (m_state != State::Failed && step()) {
	}
	if (m_position > 0) {
		m_buffer.remove(0, m_position);
		m_position = 0;
	}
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
	if (vnc && (!m_password.isEmpty() || !none)) {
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

	case State::Challenge: {
		if (available() < 16)
			return false;
		write(answerChallenge(at(), m_password));
		m_position += 16;
		m_state = State::SecurityResult;
		return true;
	}

	case State::SecurityResult: {
		if (available() < 4)
			return false;
		const quint32 result = be32(at());
		m_position += 4;
		if (result != 0) {
			fail(tr("The server refused the password"));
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

		const qint32 encodings[] = {EncodingHextile, EncodingCopyRect, EncodingRaw, EncodingDesktopSize,
									EncodingLastRect, EncodingCursor, EncodingQemuExtendedKey};
		QByteArray set;
		set.append(char(2)).append(char(0));
		put16(set, quint16(std::size(encodings)));
		for (qint32 encoding : encodings)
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
			if (m_x + m_w > m_image.width() || m_y + m_h > m_image.height()) {
				fail(tr("The server sent a rectangle outside the screen"));
				return false;
			}
			if (m_w == 0 || m_h == 0) {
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
	return readHextile();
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
	if (!full)
		emit frame(m_image);
	requestUpdate(!full);
}

void RfbClient::requestUpdate(bool incremental)
{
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
		message.append(char(255)).append(char(0));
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
