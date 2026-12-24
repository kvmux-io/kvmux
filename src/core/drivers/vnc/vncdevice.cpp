// SPDX-License-Identifier: Apache-2.0
#include "core/drivers/vnc/vncdevice.h"

#include <QLoggingCategory>
#include <QSettings>
#include <QSslSocket>

Q_LOGGING_CATEGORY(lcVnc, "kvmux.vnc")

namespace kvmux {

VncDevice::VncDevice(const DeviceConfig &config, QObject *parent) : Device(config, parent)
{
	m_rfb.setSettleTime(QSettings().value(QStringLiteral("vnc/settle"), 25).toInt());
	m_rfb.setH264Allowed(config.extra.value(QStringLiteral("video")).toString() != QLatin1String("exact"));
	connect(&m_rfb, &RfbClient::sendBytes, this, [this](const QByteArray &bytes) {
		if (m_socket)
			m_socket->write(bytes);
	});
	connect(&m_rfb, &RfbClient::ready, this, [this] {
		setState(State::Connected);
		emit streamSettingsChanged(); // they are known from the start; this tells those who wait for them
	});
	connect(&m_rfb, &RfbClient::frame, this, [this](const QImage &image) {
		if (m_videoWanted)
			emit videoFrame(VideoFrame(image));
	});
	connect(&m_rfb, &RfbClient::cursor, this, &Device::pointerShapeChanged);
	connect(&m_rfb, &RfbClient::failed, this, [this](const QString &message) {
		if (m_rfb.loginRefused())
			markLoginRefused();
		fail(message);
	});
	connect(&m_rfb, &RfbClient::startTls, this, [this] {
		if (m_socket)
			m_socket->startClientEncryption();
	});
	// The server's encrypted logins are not for kvmux, its plain ones are: once more, plainly.
	connect(&m_rfb, &RfbClient::tlsUnusable, this, [this] {
		dropSocket();
		m_tryTls = false;
		connectSocket();
	}, Qt::QueuedConnection);
}

VncDevice::~VncDevice()
{
	close();
}

Capabilities VncDevice::capabilities() const
{
	return Capability::Video | Capability::Keyboard | Capability::MouseAbsolute | Capability::PasteText | Capability::StreamSettings;
}

QList<StreamSetting> VncDevice::streamSettings() const
{
	StreamSetting settle;
	settle.id = QStringLiteral("settle");
	settle.name = tr("Wait for whole pictures");
	settle.unit = tr("ms");
	settle.hint = tr("Some servers, a Mac among them, send a fast-moving window in pieces. kvmux shows the picture when the server has been quiet for this long, so that it is whole. More: less tearing, and fewer pictures a second while things move fast. 0: every piece is shown at once.");
	settle.value = m_rfb.settleTime();
	settle.minimum = 0;
	settle.maximum = 200;
	return {settle};
}

void VncDevice::setStreamSetting(const QString &id, int value)
{
	if (id != QLatin1String("settle"))
		return;
	m_rfb.setSettleTime(value);
	QSettings().setValue(QStringLiteral("vnc/settle"), m_rfb.settleTime());
	emit streamSettingsChanged();
}

void VncDevice::fail(const QString &message)
{
	qCWarning(lcVnc).noquote() << config().name << message;
	dropSocket();
	setState(State::Failed, message);
}

void VncDevice::dropSocket()
{
	m_rfb.stopTyping();
	if (!m_socket)
		return;
	m_socket->disconnect(this);
	m_socket->disconnect(&m_rfb);
	m_socket->abort();
	m_socket->deleteLater();
	m_socket = nullptr;
}

void VncDevice::open()
{
	if (state() == State::Connecting || state() == State::Connected)
		return;
	clearCertificateRejection();
	if (config().url.host().isEmpty()) {
		setState(State::Failed, tr("No address is set for this device"));
		return;
	}
	setState(State::Connecting, tr("Connecting"));
	m_tryTls = true;
	connectSocket();
}

void VncDevice::connectSocket()
{
	m_encrypted = false;
	m_socket = new QSslSocket(this);
	m_socket->setSocketOption(QAbstractSocket::LowDelayOption, 1); // keys and mouse moves at once
	m_socket->setPeerVerifyName(config().url.host());
	connect(m_socket, &QSslSocket::connected, this, [this] { m_rfb.start(config().password, config().user, m_tryTls); });
	connect(m_socket, &QSslSocket::readyRead, this, [this] { m_rfb.receive(m_socket->readAll()); });
	connect(m_socket, &QSslSocket::sslErrors, this, [this](const QList<QSslError> &errors) {
		if (acceptTlsErrors(errors))
			m_socket->ignoreSslErrors();
	});
	connect(m_socket, &QSslSocket::encrypted, this, [this] {
		m_encrypted = true;
		m_rfb.tlsStarted();
	});
	connect(m_socket, &QSslSocket::errorOccurred, this, [this](QAbstractSocket::SocketError error) {
		if (certificateWasRejected())
			fail(tr("The server's certificate is not trusted"));
		else if (error == QAbstractSocket::ConnectionRefusedError)
			fail(tr("Nothing answers there; is the VNC server running, and on this port?"));
		else if (error == QAbstractSocket::RemoteHostClosedError)
			fail(tr("The server closed the connection"));
		else
			fail(m_socket->errorString());
	});
	m_socket->connectToHost(config().url.host(), quint16(config().url.port(5900)));
}

void VncDevice::close()
{
	dropSocket();
	setState(State::Disconnected);
}

void VncDevice::startVideo() { m_videoWanted = true; }
void VncDevice::stopVideo() { m_videoWanted = false; }
void VncDevice::sendKey(quint16 hidUsage, bool down) { m_rfb.sendKey(hidUsage, down); }
void VncDevice::sendMouseMoveAbsolute(double x, double y) { m_rfb.sendPointerMove(x, y); }
void VncDevice::sendMouseButton(MouseButton button, bool down) { m_rfb.sendPointerButton(button, down); }
void VncDevice::sendMouseWheel(int dx, int dy) { m_rfb.sendWheel(dx, dy); }
void VncDevice::pasteText(const QString &text) { m_rfb.typeText(text); }

} // namespace kvmux
