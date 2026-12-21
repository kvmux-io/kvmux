// SPDX-License-Identifier: Apache-2.0
#include "certificateprompt.h"

#include <QCoreApplication>

QString certificateQuestion(const QString &deviceName, bool changed, const QString &details)
{
	const auto tr = [](const char *text) { return QCoreApplication::translate("CertificatePrompt", text); };
	const QString what = changed
			? tr("%1 shows a different certificate than the one you trusted.").arg(deviceName)
			: tr("The certificate of %1 cannot be verified.").arg(deviceName);
	const QString why = changed
			? tr("That happens after a firmware reset or a renewed certificate, and also when something sits between you and the device. Trust the new one only if you expect it.")
			: tr("That is normal for a KVM with a self-signed certificate. If you trust it, kvmux accepts exactly this certificate for this device from now on.");
	return what + QLatin1Char(' ') + why + QLatin1String("\n\n") + details;
}
