// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/types.h"

#include <QByteArray>
#include <QHash>
#include <QImage>
#include <QList>
#include <QObject>
#include <QPoint>
#include <QQueue>
#include <QRect>
#include <QSslCertificate>
#include <QTimer>

#include <functional>
#include <memory>

class QSslError;
class QSslSocket;

namespace kvmux {

// Where a SPICE server is, and what it wants to let a client in.
struct SpiceEndpoint {
	QString host;
	int port = 0;    // the plain port; 0: none
	int tlsPort = 0; // the encrypted port; used when set
	QString password;
	// An HTTP proxy that is asked for the connection (CONNECT), as Proxmox VE has one.
	QString proxyHost;
	int proxyPort = 0;
	// For the encrypted port: when not empty, the server's certificate must come from one of
	// these authorities, and name certificateSubject's CN, not the host.
	QList<QSslCertificate> authorities;
	QString certificateSubject;
};

// A client of the SPICE protocol, version 2: the screen, keyboard and mouse, mouse pointer and
// sound of a virtual machine, as QEMU serves them. Written for kvmux, from the protocol's public
// description; it uses no other SPICE code.
//
// A SPICE session is several connections, one per channel: main, display, inputs, cursor and
// playback are the ones opened here. All log in with the same password.
//
// What it draws: the commands today's guests send (pictures put on the screen, fills, copies
// within the screen, blends) and video streams (MJPEG, H.264, H.265). Pictures come as plain
// bitmaps, in SPICE's LZ compression or as JPEG; the server is asked to use LZ. Left out: the
// QUIC, GLZ and LZ4 picture compressions, and the drawing commands of old guest drivers (lines,
// text, patterns, three-way raster operations), which are passed over; the guest agent
// (clipboard, screen size); USB; recording sound for the machine.
class SpiceClient : public QObject {
	Q_OBJECT
public:
	// Decides about a certificate that does not verify: true to go on.
	using TlsCheck = std::function<bool(const QList<QSslError> &)>;

	explicit SpiceClient(QObject *parent = nullptr);
	~SpiceClient() override;

	void setTlsCheck(TlsCheck check) { m_tlsCheck = std::move(check); }
	void open(const SpiceEndpoint &endpoint);
	void close();

	bool isReady() const { return m_ready; }
	QSize size() const;
	bool loginRefused() const { return m_loginRefused; }
	// The machine takes the pointer's place on the screen (it has a tablet or an agent).
	// Without that it takes only movements, and places are turned into those as well as may be.
	bool pointerIsAbsolute() const { return m_mouseClient; }

	void sendKey(quint16 hidUsage, bool down);
	void sendPointerMove(double x, double y); // 0..1 of the picture
	void sendPointerMoveRelative(int dx, int dy);
	void sendPointerButton(MouseButton button, bool down);
	void sendWheel(int dx, int dy); // notches; positive dy: away from the person
	void typeText(const QString &text); // as key presses of a US keyboard
	void stopTyping();

signals:
	void ready();
	void frame(const QImage &image);
	void cursor(const QImage &shape, const QPoint &hotSpot);
	void audio(const kvmux::AudioChunk &chunk);
	void failed(const QString &message);

private:
	struct Channel;
	struct Reader;
	struct Base;
	struct VideoStream;

	Channel *startChannel(int type);
	void dropChannel(Channel *channel);
	void channelConnected(Channel *channel);
	void channelEncrypted(Channel *channel);
	void channelData(Channel *channel);
	void channelLost(Channel *channel, const QString &why);
	bool channelStep(Channel *channel);
	void sendLink(Channel *channel);
	void channelOpened(Channel *channel);
	void send(Channel *channel, quint16 type, const QByteArray &body = {});
	void fail(const QString &message);

	void handleMessage(Channel *channel, quint16 type, const QByteArray &body);
	void handleMain(quint16 type, Reader &in);
	void handleDisplay(quint16 type, Reader &in);
	void handleInputs(quint16 type, Reader &in);
	void handleCursor(quint16 type, Reader &in);
	void handlePlayback(quint16 type, Reader &in);

	bool readBase(Reader &in, Base *base);
	QRegion readClip(Reader &in, bool *clipped);
	QImage readImage(Reader &in, quint32 offset);
	bool readBrush(Reader &in, quint32 *colour);
	QImage *target(const Base &base);
	void drawImage(const Base &base, const QImage &image, const QRect &source, int rop, bool smooth, qreal opacity = 1);
	void fillBox(const Base &base, quint32 colour, int rop);
	void touched(quint32 surface);
	void showFrame();
	void readCursor(Reader &in);
	void showStream(quint32 id, const QByteArray &data, const QRect *place);
	void passedOver(const char *what);
	void sendPointerPosition();
	void sendButtons(int button, bool down);
	void typeNext();

	SpiceEndpoint m_endpoint;
	TlsCheck m_tlsCheck;
	QList<Channel *> m_channels;
	Channel *m_main = nullptr, *m_display = nullptr, *m_inputs = nullptr, *m_cursorChannel = nullptr, *m_playback = nullptr;
	quint32 m_sessionId = 0;
	bool m_ready = false, m_failed = false, m_loginRefused = false;
	bool m_mouseClient = false;

	// The display: its surfaces, of which the primary one is the screen; pictures and palettes
	// the server told us to keep; video streams.
	QHash<quint32, QImage> m_surfaces;
	quint32 m_primary = 0;
	bool m_hasPrimary = false;
	QRect m_head; // the part of the primary surface that is the first monitor; empty: all of it
	QHash<quint64, QImage> m_images;
	QHash<quint64, QList<quint32>> m_palettes;
	QHash<quint32, std::shared_ptr<VideoStream>> m_streams;
	QTimer m_frameTimer;
	QList<QByteArray> m_passedOver;

	// The pointer: its shape, and for a machine that moves it itself, where it is.
	QHash<quint64, QPair<QImage, QPoint>> m_cursors;
	QImage m_cursorShape;
	QPoint m_cursorHot, m_cursorAt;
	bool m_cursorVisible = false;

	// Input.
	int m_buttons = 0;
	QPoint m_pointer;        // the last place sent or wanted, in pixels of the screen
	bool m_pointerHeld = false; // a place waits for the server to take the ones before
	int m_motionsOut = 0;    // movements the server has not acknowledged
	QQueue<QPair<quint16, bool>> m_typing;
	QTimer m_typeTimer;

	// Sound.
	int m_audioMode = 1, m_audioChannels = 2, m_audioRate = 48000;
};

} // namespace kvmux
