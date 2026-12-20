// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QByteArray>
#include <QString>

namespace kvmux {

// The login of macOS Screen Sharing (RFB security type 30, from Apple Remote Desktop): a user
// name and password of the Mac, sent encrypted with a key that the two sides agree on by
// Diffie-Hellman. The picture and the keys that follow are not encrypted.
//
// The server gives a generator, a prime and its public key (both as long as the prime, most
// significant byte first). The answer to send back is the encrypted name and password (128
// bytes) followed by the client's public key. Empty when the server's numbers are not usable.
QByteArray appleLoginAnswer(quint16 generator, const QByteArray &prime, const QByteArray &serverKey,
	const QString &user, const QString &password);

} // namespace kvmux
