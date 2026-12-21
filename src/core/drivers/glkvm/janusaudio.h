// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/types.h"

#include <QJsonObject>
#include <QObject>
#include <QTimer>

#include <memory>

class QWebSocket;

namespace kvmux {

// The sound of a KVM that runs PiKVM's kvmd, or something built on it. Such a KVM sends its
// video over a plain socket too, but its sound only over WebRTC, through the Janus gateway on
// the device (/janus/ws, plugin janus.plugin.ustreamer). This asks that gateway for the sound
// alone, so the KVM compresses no second video for it.
//
// The steps, each a JSON message on the socket:
//   create                                  -> a session
//   attach, plugin janus.plugin.ustreamer   -> a handle
//   message, request "watch", params audio  -> an event with the KVM's offer (SDP)
//   message, request "start", with the answer; then the sound flows, as Opus in RTP,
//   and a keepalive now and then holds the session.
//
// Built only with libdatachannel (KVMUX_HAVE_WEBRTC).
class JanusAudio : public QObject {
	Q_OBJECT
public:
	// Takes the socket, which the caller has set up for the device (address, login, trust) and
	// begun to open with the protocol name "janus-protocol".
	explicit JanusAudio(QWebSocket *socket, QObject *parent = nullptr);
	~JanusAudio() override;

signals:
	void audioChunk(const kvmux::AudioChunk &chunk);
	// It ended, and why. Nothing more comes from this object.
	void failed(const QString &message);

private:
	struct Media;

	void send(QJsonObject message);
	void onMessage(const QString &text);
	void onOffer(const QString &sdp);
	void onAnswerReady(const QString &sdp);
	void onRtp(const QByteArray &packet);
	void fail(const QString &message);

	enum class Step { Opening, Creating, Attaching, Watching, Answering, Running, Ended };

	QWebSocket *m_socket = nullptr;
	Step m_step = Step::Opening;
	qint64 m_session = 0;
	qint64 m_handle = 0;
	int m_transactions = 0;
	QTimer m_keepAlive;
	std::unique_ptr<Media> m_media;
};

} // namespace kvmux
