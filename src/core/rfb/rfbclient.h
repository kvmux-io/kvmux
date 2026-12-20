#pragma once

#include "core/types.h"

#include <QByteArray>
#include <QImage>
#include <QObject>

namespace kvmux {

// A client for RFB, the protocol of VNC (RFC 6143), without its transport: feed it the bytes
// that arrive with receive(), and send on the bytes it gives in sendBytes(). So one client
// serves VNC over a WebSocket (a Proxmox console) and over plain TCP.
//
// Protocol versions 3.3 to 3.8, no security or VNC authentication, the encodings Raw, CopyRect
// and Hextile, and a framebuffer that changes its size. With a QEMU server, keys go as scancodes
// (its "extended key event"), so the machine's own keyboard layout applies; with others, as the
// keysyms of a US keyboard.
class RfbClient : public QObject {
	Q_OBJECT
public:
	explicit RfbClient(QObject *parent = nullptr);

	// The transport is connected: begin the handshake. password: for VNC authentication.
	void start(const QString &password);
	void receive(const QByteArray &bytes);

	QSize size() const { return m_image.size(); }
	bool isReady() const { return m_state == State::Message || m_state == State::RectHeader || m_state == State::RectData; }

	void sendKey(quint16 hidUsage, bool down);
	void sendPointerMove(double x, double y); // 0..1 of the picture
	void sendPointerButton(MouseButton button, bool down);
	void sendWheel(int dx, int dy); // notches; positive dy: away from the person

signals:
	void sendBytes(const QByteArray &bytes);
	void ready(const QSize &size, const QString &name);
	// The picture after an update. Shared with the client's own copy until the next update.
	void frame(const QImage &image);
	void failed(const QString &message);

private:
	enum class State {
		Idle, Version, SecurityTypes, SecurityType33, Challenge, SecurityResult, FailureReason, ServerInit,
		Message, RectHeader, RectData, Skip, Failed,
	};

	bool step();
	bool readRect();
	bool readHextile();
	void rectDone();
	void updateDone();
	void requestUpdate(bool incremental);
	void chooseSecurity(const QByteArray &types);
	void fail(const QString &message);
	void write(const QByteArray &bytes) { emit sendBytes(bytes); }
	void sendPointer();
	qsizetype available() const { return m_buffer.size() - m_position; }
	const uchar *at(qsizetype offset = 0) const { return reinterpret_cast<const uchar *>(m_buffer.constData()) + m_position + offset; }

	State m_state = State::Idle;
	QByteArray m_buffer;
	qsizetype m_position = 0;
	QString m_password;
	bool m_version33 = false;
	bool m_scancodes = false; // the server takes QEMU's extended key events
	QImage m_image;
	bool m_fullUpdateNext = false;
	qsizetype m_skip = 0;

	// The update being read.
	int m_rectsLeft = 0;
	int m_x = 0, m_y = 0, m_w = 0, m_h = 0;
	qint32 m_encoding = 0;
	int m_row = 0;                 // Raw: rows done
	int m_tileX = 0, m_tileY = 0;  // Hextile: the tile being read
	quint32 m_background = 0, m_foreground = 0;

	int m_pointerX = 0, m_pointerY = 0;
	quint8 m_buttons = 0;
	int m_shiftsDown = 0;
};

} // namespace kvmux
