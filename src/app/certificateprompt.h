// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QString>

// The question whether to trust a certificate that could not be verified
// (Device::certificateRejected). changed: the device shows another certificate than the one
// trusted before.
// hostKey: what could not be verified is the key of an SSH host; details says the rest.
QString certificateQuestion(const QString &deviceName, bool changed, const QString &details, bool hostKey = false);
