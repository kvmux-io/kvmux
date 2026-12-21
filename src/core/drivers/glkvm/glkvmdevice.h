// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/device.h"

#include <QJsonObject>
#include <QPointer>
#include <QTimer>

class QNetworkAccessManager;
class QIODevice;
class QNetworkReply;
class QSslError;
class QWebSocket;

namespace kvmux {

class JanusAudio;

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
//   GET  /api/msd                             virtual media: the drive and the image store.
//   POST /api/msd/set_params?image=&cdrom=1   the image for the CD (only while disconnected).
//                                             The machine gets a CD whatever cdrom says.
//   POST /api/msd/set_connected?connected=    shows the CD to the machine, or takes it away
//   GET  /api/msd/partition_connect?path=     shows the whole store as a flash drive
//   GET  /api/msd/partition_disconnect
//   GET  /api/info?fields=system              the model: the Comet Q (GL-RMQ1) has no CD
//   POST /api/msd/write?image=                the body becomes an image in the store
//   POST /api/msd/remove?image=
//   GET  /api/streamer                        how the video is compressed: params, and limits
//   POST /api/streamer/set_params?h264_bitrate=  one of them, for all the device's clients
//   POST /api/hid/set_params?mouse_output=    usb: a mouse that reports places; usb_rel: one
//                                             that reports movement. For all its clients.
//   WS   /janus/ws                            the machine's sound, over WebRTC: see JanusAudio.
//                                             Only in a build with libdatachannel.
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
	void setMouseRelative(bool relative) override;
	void sendMouseButton(MouseButton button, bool down) override;
	void sendMouseWheel(int dx, int dy) override;
	void pasteText(const QString &text) override;

	QList<StreamSetting> streamSettings() const override { return m_streamSettings; }
	void setStreamSetting(const QString &id, int value) override;

	MediaState mediaState() const override { return m_msd; }
	void refreshMedia() override;
	void insertMedia(const QString &image) override;
	void shareMediaStore() override;
	void ejectMedia() override;
	void uploadMedia(const QString &localFile) override;
	void cancelMediaUpload() override;
	void removeMedia(const QString &image) override;

	// The name kvmd uses for a key (the web's KeyboardEvent.code), or an empty string.
	static QString keyName(quint16 hidUsage);

protected:
	void audioWantedChanged(bool wanted) override;

private:
	void startAudio();
	void readStreamSettings();
	void stopAudio();
	QUrl apiUrl(const QString &path, bool webSocket = false) const;
	void allowSelfSigned(QNetworkReply *reply);
	QWebSocket *openSocket(const QString &path);
	void sendEvent(const QString &type, const QJsonObject &event);
	void onLoginFinished(QNetworkReply *reply);
	void openSession();
	void openMedia();
	void onMediaText(const QString &message);
	void onMediaBinary(const QByteArray &message);
	void fail(const QString &message);
	QUrl mediaUrl(const QString &call, const QList<QPair<QString, QString>> &query = {}) const;
	// Posts one virtual-media call. then runs when the device took it; otherwise the change
	// under way ends with mediaFailed().
	QNetworkReply *mediaCall(const QUrl &url, QIODevice *body, std::function<void()> then, bool get = false);
	// Takes away what the machine sees, the CD or the store, then runs then.
	void mediaDisconnect(std::function<void()> then);
	void mediaDone();

	QNetworkAccessManager *m_network = nullptr;
	QWebSocket *m_session = nullptr;
	QWebSocket *m_media = nullptr;
	QTimer m_heartbeat;
	QByteArray m_token;
	bool m_videoWanted = false;
	MediaState m_msd;
	QString m_platform; // from /api/info, asked once; "?" when the device did not tell
	QPointer<QNetworkReply> m_upload;
	Codec m_codec = Codec::H264;
	bool m_mouseRelative = false; // this object made the device a relative mouse
	QList<StreamSetting> m_streamSettings;
	JanusAudio *m_audio = nullptr; // while somebody wants the sound and the device is connected
	QTimer m_audioRetry;
};

} // namespace kvmux
