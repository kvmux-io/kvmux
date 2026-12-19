#pragma once

#include "core/device.h"

#include <QJsonObject>
#include <QTimer>

class QNetworkAccessManager;
class QNetworkReply;
class QSslError;
class QWebSocket;

namespace kvmux {

// GL.iNet Comet KVMs on GLKVM firmware, a fork of PiKVM's kvmd. Seen on kvmd 4.82.
//
// The protocol, as far as this driver uses it:
//   POST /api/auth/login (form user, passwd)  -> result.token, sent back as cookie auth_token
//   WS   /api/ws?stream=1                     the session: input events out, state events in.
//                                             kvmd runs its video streamer only while a client
//                                             holds this open, so it stays open for the
//                                             device's whole life, video or not.
//   WS   /api/media/ws                        video: a JSON "media" event names the formats,
//                                             {"event_type":"start",...} asks for one, then each
//                                             binary message is [1, keyframe, Annex B...].
//   Both sockets: the client sends the byte 0 as a heartbeat; kvmd answers 255.
class GlkvmDevice : public Device {
	Q_OBJECT
public:
	explicit GlkvmDevice(const DeviceConfig &config, QObject *parent = nullptr);
	~GlkvmDevice() override;

	Capabilities capabilities() const override;

	void open() override;
	void close() override;
	void startVideo() override;
	void stopVideo() override;

	void sendKey(quint16 hidUsage, bool down) override;
	void sendMouseMoveAbsolute(double x, double y) override;
	void sendMouseMoveRelative(int dx, int dy) override;
	void sendMouseButton(MouseButton button, bool down) override;
	void sendMouseWheel(int dx, int dy) override;
	void pasteText(const QString &text) override;

	// The name kvmd uses for a key (the web's KeyboardEvent.code), or an empty string.
	static QString keyName(quint16 hidUsage);

private:
	QUrl apiUrl(const QString &path, bool webSocket = false) const;
	void allowSelfSigned(QNetworkReply *reply);
	bool acceptTlsErrors(const QList<QSslError> &errors);
	QWebSocket *openSocket(const QString &path);
	void sendEvent(const QString &type, const QJsonObject &event);
	void onLoginFinished(QNetworkReply *reply);
	void openMedia();
	void onMediaText(const QString &message);
	void onMediaBinary(const QByteArray &message);
	void fail(const QString &message);

	QNetworkAccessManager *m_network = nullptr;
	QWebSocket *m_session = nullptr;
	QWebSocket *m_media = nullptr;
	QTimer m_heartbeat;
	QByteArray m_token;
	bool m_videoWanted = false;
	bool m_certificateRejected = false;
};

} // namespace kvmux
