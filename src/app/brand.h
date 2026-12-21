// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QIcon>

// kvmux's own pictures, from the branding folder: the program's icon, and the small one-colour
// icons for the system tray or menu bar.
namespace Brand {

// What the tray icon says: nothing open, a device open, or an agent in control of one.
enum class TrayState { Plain, Connected, AgentControl };

// Where kvmux lives on the web, and where its sources are.
inline QString website() { return QStringLiteral("https://kvmux.io"); }
inline QString sourceAddress() { return QStringLiteral("https://github.com/kvmux-io/kvmux"); }

QIcon appIcon();
// The icon for the tray of this system as it looks now: a mask that macOS colours itself, and
// black or white elsewhere, to stand out from the bar.
QIcon trayIcon(TrayState state);

} // namespace Brand
