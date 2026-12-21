// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QString>

#include <functional>

class QWidget;

// Makes kvmux-cli a command that terminals know, for this user or this computer:
//   Windows: the program's folder is added to the user's Path;
//   macOS:   /usr/local/bin/kvmux-cli becomes a link to the tool inside the application;
//   Linux:   ~/.local/bin/kvmux-cli becomes a link to the tool, or, for an AppImage, a small
//            script that starts the AppImage's tool.
namespace CliTool {

// What installing will do, in a sentence for the person, before it is done.
QString plan();

// Does it. The answer may come later (macOS asks for an administrator's password first):
// ok, and what to tell the person.
void install(QWidget *window, std::function<void(bool ok, const QString &message)> done);

} // namespace CliTool
