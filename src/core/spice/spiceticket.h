// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QByteArray>

namespace kvmux {

// The password of a SPICE connection, as the server wants it: encrypted with the RSA key the
// server sent for this connection (RSA-OAEP with SHA-1, as PKCS #1 v2 describes it).
// publicKey is that key as the server sends it, a DER "SubjectPublicKeyInfo". Empty when the
// key cannot be read or the password is too long for it.
//
// The arithmetic is done here, with the public key only: nothing secret depends on how long
// it takes, and so kvmux needs no cryptography library for this one use.
QByteArray spiceEncryptTicket(const QByteArray &publicKey, const QByteArray &password);

} // namespace kvmux
