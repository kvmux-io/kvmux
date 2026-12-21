// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QString>

// The question whether to trust a certificate that could not be verified
// (Device::certificateRejected). changed: the device shows another certificate than the one
// trusted before.
QString certificateQuestion(const QString &deviceName, bool changed, const QString &details);
