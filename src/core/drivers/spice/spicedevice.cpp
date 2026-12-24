// SPDX-License-Identifier: Apache-2.0
#include "core/drivers/spice/spicedevice.h"

namespace kvmux {

SpiceDevice::SpiceDevice(const DeviceConfig &config, QObject *parent)
	: Device(config, parent)
{
	m_spice.setTlsCheck([this](const QList<QSslError> &errors) { return acceptTlsErrors(errors); });
	connect(&m_spice, &SpiceClient::ready, this, [this] { setState(State::Connected); });
	connect(&m_spice, &SpiceClient::frame, this, [this](const QImage &image) {
		if (m_videoWanted)
			emit videoFrame(VideoFrame(image));
	});
	connect(&m_spice, &SpiceClient::cursor, this, &Device::pointerShapeChanged);
	connect(&m_spice, &SpiceClient::audio, this, [this](const AudioChunk &chunk) {
		if (audioWanted())
			emit audioChunk(chunk);
	});
	connect(&m_spice, &SpiceClient::failed, this, [this](const QString &message) {
		if (m_spice.loginRefused())
			markLoginRefused();
		setState(State::Failed, certificateWasRejected() ? tr("The server's certificate is not trusted") : message);
	});
}

SpiceDevice::~SpiceDevice()
{
	m_spice.close();
}

Capabilities SpiceDevice::capabilities() const
{
	return Capability::Video | Capability::Keyboard | Capability::MouseAbsolute | Capability::PasteText | Capability::Audio;
}

void SpiceDevice::open()
{
	if (state() == State::Connecting || state() == State::Connected)
		return;
	clearCertificateRejection();
	if (config().url.host().isEmpty()) {
		setState(State::Failed, tr("No address is set for this device"));
		return;
	}
	SpiceEndpoint endpoint;
	endpoint.host = config().url.host();
	endpoint.port = config().url.port(5900);
	endpoint.tlsPort = config().extra.value(QStringLiteral("tls_port")).toString().toInt();
	endpoint.password = config().password;
	setState(State::Connecting, tr("Connecting"));
	m_spice.open(endpoint);
}

void SpiceDevice::close()
{
	m_spice.close();
	setState(State::Disconnected);
}

} // namespace kvmux
