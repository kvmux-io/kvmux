// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QList>
#include <QString>

namespace kvmux {

// One host that the user's SSH configuration names: a "Host" line's name without wildcards.
struct SshConfigHost {
	QString name;     // what one types after "ssh"
	QString hostName; // its HostName, when the file gives one
	QString user;
	int port = 0;
};

// The file OpenSSH reads for a user: ~/.ssh/config.
QString sshConfigPath();

// The hosts a configuration file names, in the file's order, with the files it includes.
// Only what a list for people needs is read here; connecting leaves the file to libssh.
// file empty: sshConfigPath().
QList<SshConfigHost> sshConfigHosts(const QString &file = {});

} // namespace kvmux
