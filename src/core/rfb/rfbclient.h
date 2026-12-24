// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/rfb/rfbh264.h"
#include "core/types.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QList>
#include <QImage>
#include <QObject>
#include <QPoint>
#include <QQueue>
#include <QTimer>

#include <memory>

namespace kvmux {

// A client for RFB, the protocol of VNC (RFC 6143), without its transport: feed it the bytes
// that arrive with receive(), and send on the bytes it gives in sendBytes(). So one client
// serves VNC over a WebSocket (a Proxmox console) and over plain TCP.
//
// Protocol versions 3.3 to 3.8. Logins: none, VNC authentication, the user name and password of
// macOS Screen Sharing (see applelogin.h), and, where the transport can
// switch to TLS, VeNCrypt with a server certificate (its X509 kinds: none, VNC authentication,
// or user name and password). VeNCrypt's anonymous TLS kinds are not used: the TLS libraries of
// Windows and macOS do not have them. The encodings Open H.264 (video,
// from the servers that have it), Tight, ZRLE (both
// compressed, so the ones for a slow network), Hextile, CopyRect and Raw, a framebuffer that changes its size, and the pointer's shape apart from the
// picture. With a QEMU server, keys go as scancodes
// (its "extended key event"), so the machine's own keyboard layout applies; with others, as the
// keysyms of a US keyboard.
class RfbClient : public QObject {
	Q_OBJECT
public:
	explicit RfbClient(QObject *parent = nullptr);
	~RfbClient() override;

	// The transport is connected: begin the handshake. password: for VNC authentication.
	// allowTls: the transport answers startTls(); without it VeNCrypt is not used.
	void start(const QString &password, const QString &user = {}, bool allowTls = false);
	// The transport's answer to startTls(): what follows is encrypted.
	void tlsStarted();
	void receive(const QByteArray &bytes);
	// How long the server must be quiet after a large update before the picture is shown, so
	// that a change sent in pieces shows whole. 0: every update is shown at once.
	void setSettleTime(int milliseconds);
	int settleTime() const { return m_settle; }
	// Whether to take H.264 video from a server that has it (the "Open H.264" encoding), in
	// place of exact pictures. Before start(). On unless set.
	void setH264Allowed(bool allowed) { m_h264Allowed = allowed; }
	// The server sent H.264 on this connection.
	bool h264Used() const { return m_h264.used(); }

	QSize size() const { return m_image.size(); }
	bool isReady() const { return m_state == State::Message || m_state == State::RectHeader || m_state == State::RectData; }

	void sendKey(quint16 hidUsage, bool down);
	void sendPointerMove(double x, double y); // 0..1 of the picture
	void sendPointerButton(MouseButton button, bool down);
	void sendWheel(int dx, int dy); // notches; positive dy: away from the person
	// Types text, a key at a time at a steady pace. A QEMU server gets the keys of a US keyboard,
	// so the machine must use that layout and gets ASCII only; others get each character's
	// keysym, which the server turns into whatever keys its layout needs.
	void typeText(const QString &text);
	void stopTyping();
	bool takesScancodes() const { return m_scancodes; }

	// After failed(): the server refused the login, or wants one that was not given.
	bool loginRefused() const { return m_loginRefused; }

signals:
	void sendBytes(const QByteArray &bytes);
	void ready(const QSize &size, const QString &name);
	// The picture after an update. Shared with the client's own copy until the next update.
	void frame(const QImage &image);
	// The pointer's shape on the server, which is then not in the picture. A fully transparent
	// image: no pointer.
	void cursor(const QImage &shape, const QPoint &hotSpot);
	void failed(const QString &message);
	// VeNCrypt: switch the transport to TLS now, as the client, then call tlsStarted().
	void startTls();
	// The server's encrypted logins are none kvmux has, but it has a plain one: connect anew,
	// and start() with allowTls false.
	void tlsUnusable();

private:
	enum class State {
		Idle, Version, SecurityTypes, SecurityType33, Challenge, AppleNumbers, SecurityResult, FailureReason, ServerInit,
		VeNCryptVersion, VeNCryptAck, VeNCryptKinds, VeNCryptTlsAck, TlsWait,
		Message, RectHeader, RectData, Skip, Failed,
	};

	bool step();
	bool readRect();
	bool readHextile();
	bool readZrle();
	bool readTight();
	bool readH264();
	void answerFence(quint32 flags, const QByteArray &payload);
	void enableContinuousUpdates();
	bool drawZrle(const QByteArray &data);
	void rectDone();
	void updateDone();
	void showUpdate(qint64 area);
	void requestUpdate(bool incremental);
	void chooseSecurity(const QByteArray &types);
	void fail(const QString &message);
	bool m_loginRefused = false;
	void write(const QByteArray &bytes) { emit sendBytes(bytes); }
	void sendPointer();
	void sendKeysym(quint32 keysym, bool down);
	void typeNext();
	qsizetype available() const { return m_buffer.size() - m_position; }
	const uchar *at(qsizetype offset = 0) const { return reinterpret_cast<const uchar *>(m_buffer.constData()) + m_position + offset; }

	State m_state = State::Idle;
	QByteArray m_buffer;
	qsizetype m_position = 0;
	QString m_password, m_user;
	bool m_allowTls = false;
	bool m_plainLoginOffered = false; // beside VeNCrypt
	quint32 m_veNCryptKind = 0;
	bool m_version33 = false;
	bool m_scancodes = false; // the server takes QEMU's extended key events
	QImage m_image;
	// For the log of each update (kvmux.rfb): what it carried and how long it took.
	QElapsedTimer m_updateClock;
	qint64 m_updateBytes = 0, m_updateArea = 0, m_decodeNanos = 0;
	QList<qint32> m_updateEncodings;
	bool m_fullUpdateNext = false;
	qsizetype m_skip = 0;

	// The update being read.
	int m_rectsLeft = 0;
	int m_x = 0, m_y = 0, m_w = 0, m_h = 0;
	qint32 m_encoding = 0;
	int m_row = 0;                 // Raw: rows done
	int m_tileX = 0, m_tileY = 0;  // Hextile: the tile being read
	quint32 m_background = 0, m_foreground = 0;
	struct Inflater;
	std::unique_ptr<Inflater> m_inflater; // ZRLE: one compressed stream for the whole connection
	std::unique_ptr<Inflater> m_tight[4]; // Tight: four of them, named by each rectangle
	bool m_continuous = false;     // the server sends updates unasked (continuous updates)
	RfbH264 m_h264;
	bool m_h264Allowed = true;

	int m_pointerX = 0, m_pointerY = 0;
	quint8 m_buttons = 0;
	int m_shiftsDown = 0;

	struct KeyStep {
		quint16 usage;  // a key, or 0:
		quint32 keysym; // a character
		bool down;
	};
	QQueue<KeyStep> m_typing;
	QTimer m_typeTimer;
	QTimer m_frameTimer;
	qint64 m_heldArea = 0;
	QElapsedTimer m_heldClock;
	int m_settle = 25;
};

} // namespace kvmux
