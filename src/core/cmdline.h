// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/types.h"

#include <optional>

class QCommandLineParser;

namespace kvmux {

// The options that name one device on a command line, shared by the CLI and the GUI:
// --driver, --url, --user, --set, --password-file, --insecure. The password comes from the file, or
// from the environment variable KVMUX_PASSWORD; never from an argument.
void addDeviceOptions(QCommandLineParser &parser);

// The device the options name. Without --url: nullopt and an empty error.
std::optional<DeviceConfig> deviceFromOptions(const QCommandLineParser &parser, QString *error);

// Puts the --set options into a device's settings, also a saved device's, for this run.
bool applySettings(const QCommandLineParser &parser, DeviceConfig *config, QString *error);

} // namespace kvmux
