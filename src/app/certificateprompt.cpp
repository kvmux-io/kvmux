// SPDX-License-Identifier: Apache-2.0
#include "certificateprompt.h"

#include <QCoreApplication>
#include <QMessageBox>
#include <QPushButton>

bool askToTrustCertificate(QWidget *parent, const QString &deviceName, bool changed, const QString &details)
{
	const auto tr = [](const char *text) { return QCoreApplication::translate("CertificatePrompt", text); };
	QMessageBox box(parent);
	box.setIcon(QMessageBox::Warning);
	box.setWindowTitle(tr("Certificate"));
	box.setText(changed
			? tr("%1 shows a different certificate than the one you trusted.").arg(deviceName)
			: tr("The certificate of %1 cannot be verified.").arg(deviceName));
	box.setInformativeText(changed
			? tr("That happens after a firmware reset or a renewed certificate, and also when something sits between you and the device. Trust the new one only if you expect it.\n\n%1").arg(details)
			: tr("That is normal for a KVM with a self-signed certificate. If you trust it, kvmux accepts exactly this certificate for this device from now on.\n\n%1").arg(details));
	QPushButton *trust = box.addButton(tr("Trust This Certificate"), QMessageBox::AcceptRole);
	box.addButton(QMessageBox::Cancel);
	box.setDefaultButton(QMessageBox::Cancel);
	box.exec();
	return box.clickedButton() == trust;
}
