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

} // namespace kvmux
