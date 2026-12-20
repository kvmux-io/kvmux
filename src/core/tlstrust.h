// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/types.h"

#include <QList>

class QSslError;

namespace kvmux {

// Decides about TLS errors for a device, the same way for every driver:
// - config.verifyTls false: accept anything.
// - config.tlsFingerprint set: accept when every error is about that one certificate (a pinned
//   self-signed device). A different certificate is refused: that is what a pin is for.
// - otherwise refuse.
// When it refuses, presented gets the SHA-256 of the certificate the device showed and details a
// description of it for a person, so a front end can ask whether to trust it.
bool tlsErrorsAcceptable(const DeviceConfig &config, const QList<QSslError> &errors, QByteArray *presented, QString *details);

// "AB:CD:..." for showing a fingerprint.
QString formatFingerprint(const QByteArray &sha256);

} // namespace kvmux
