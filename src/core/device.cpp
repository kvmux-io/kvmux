// SPDX-License-Identifier: Apache-2.0
#include "core/device.h"

#include "core/tlstrust.h"

#include <QSslError>
#include <QTimer>

namespace kvmux {

Device::Device(const DeviceConfig &config, QObject *parent) : QObject(parent), m_config(config) {}
Device::~Device() = default;

QList<PortInfo> Device::ports() const { return {}; }
void Device::startVideo() {}
void Device::stopVideo() {}
void Device::sendKey(quint16, bool) {}
void Device::sendMouseMoveAbsolute(double, double) {}
void Device::sendMouseMoveRelative(int, int) {}
void Device::setMouseRelative(bool) {}
void Device::audioWantedChanged(bool) {}
QList<StreamSetting> Device::streamSettings() const { return {}; }
void Device::setStreamSetting(const QString &, int) {}
void Device::setScreenSize(const QSize &, int) {}

void Device::retainAudio()
{
	if (++m_audioUsers == 1)
		audioWantedChanged(true);
}

void Device::releaseAudio()
{
	if (m_audioUsers > 0 && --m_audioUsers == 0)
		audioWantedChanged(false);
}
void Device::sendMouseButton(MouseButton, bool) {}
void Device::sendMouseWheel(int, int) {}
void Device::pasteText(const QString &) {}
void Device::sendTerminalInput(const QByteArray &) {}
void Device::setTerminalSize(int, int) {}
void Device::selectPort(const QString &) {}
void Device::setClipboardText(const QString &) {}
void Device::setClipboardImage(const QImage &) {}
void Device::setClipboardFiles(const QStringList &) {}
MediaState Device::mediaState() const { return {}; }
void Device::refreshMedia() {}
void Device::insertMedia(const QString &) {}
void Device::shareMediaStore() {}
void Device::ejectMedia() {}
void Device::uploadMedia(const QString &) {}
void Device::cancelMediaUpload() {}
void Device::removeMedia(const QString &) {}

void Device::tapKeys(const QList<quint16> &hidUsages)
{
	// A pause between the events: a machine can miss a modifier that arrives with its key.
	const int step = 30;
	int at = 0;
	for (quint16 usage : hidUsages) {
		QTimer::singleShot(at, this, [this, usage] { sendKey(usage, true); });
		at += step;
	}
	for (auto usage = hidUsages.crbegin(); usage != hidUsages.crend(); ++usage) {
		QTimer::singleShot(at, this, [this, key = *usage] { sendKey(key, false); });
		at += step;
	}
}

void Device::trustCertificate(const QByteArray &sha256)
{
	m_config.tlsFingerprint = sha256;
}

bool Device::acceptTlsErrors(const QList<QSslError> &errors)
{
	QByteArray presented;
	QString details;
	if (tlsErrorsAcceptable(m_config, errors, &presented, &details))
		return true;
	if (!m_certificateRejected) {
		m_certificateRejected = true;
		emit certificateRejected(presented, details);
	}
	return false;
}

void Device::setState(State state, const QString &message)
{
	if (state != State::Failed)
		m_loginRefused = false;
	if (state == m_state && message == m_stateMessage)
		return;
	m_state = state;
	m_stateMessage = message;
	emit stateChanged(state, message);
}

} // namespace kvmux
