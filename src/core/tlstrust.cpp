// SPDX-License-Identifier: Apache-2.0
#include "core/tlstrust.h"

#include <QCryptographicHash>
#include <QLocale>
#include <QSslCertificate>
#include <QSslError>

namespace kvmux {

QString formatFingerprint(const QByteArray &sha256)
{
	return QString::fromLatin1(sha256.toHex(':')).toUpper();
}

bool tlsErrorsAcceptable(const DeviceConfig &config, const QList<QSslError> &errors, QByteArray *presented, QString *details)
{
	if (!config.verifyTls)
		return true;

	QSslCertificate shown;
	bool allPinned = !config.tlsFingerprint.isEmpty();
	for (const QSslError &error : errors) {
		const QSslCertificate certificate = error.certificate();
		if (certificate.isNull()) {
			allPinned = false; // an error about no certificate: nothing a pin can vouch for
			continue;
		}
		if (shown.isNull())
			shown = certificate;
		if (certificate.digest(QCryptographicHash::Sha256) != config.tlsFingerprint)
			allPinned = false;
	}
	if (allPinned && !errors.isEmpty())
		return true;

	*presented = shown.isNull() ? QByteArray() : shown.digest(QCryptographicHash::Sha256);
	QStringList lines;
	if (!shown.isNull()) {
		lines << QStringLiteral("Issued to: %1").arg(shown.subjectInfo(QSslCertificate::CommonName).join(QStringLiteral(", ")));
		lines << QStringLiteral("Issued by: %1").arg(shown.issuerInfo(QSslCertificate::CommonName).join(QStringLiteral(", ")));
		lines << QStringLiteral("Valid until: %1").arg(QLocale().toString(shown.expiryDate().toLocalTime(), QLocale::ShortFormat));
		lines << QStringLiteral("SHA-256: %1").arg(formatFingerprint(*presented));
	}
	QStringList problems;
	for (const QSslError &error : errors)
		problems << error.errorString();
	problems.removeDuplicates();
	lines << QStringLiteral("Problem: %1").arg(problems.join(QStringLiteral("; ")));
	*details = lines.join(QLatin1Char('\n'));
	return false;
}

} // namespace kvmux
