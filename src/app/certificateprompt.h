// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QString>

class QWidget;

// Asks whether to trust a certificate that could not be verified (Device::certificateRejected).
// changed: the device shows another certificate than the one trusted before. True: trust it.
bool askToTrustCertificate(QWidget *parent, const QString &deviceName, bool changed, const QString &details);
