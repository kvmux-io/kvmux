// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QtGlobal>

namespace kvmux {

// Windows' SSH agent (the "OpenSSH Authentication Agent" service, and programs that stand in
// for it, as 1Password does) listens on a named pipe, which libssh cannot open: it speaks to
// an agent through a socket. This opens the pipe and gives a connected socket whose other end
// is carried to the pipe by a thread, for ssh_set_agent_socket(). The thread and the pipe end
// when the socket is closed, which is the caller's to do (sshAgentBridgeClose()).
//
// -1: no agent is there, or this is not Windows, where libssh finds the agent itself.
qintptr sshAgentBridgeOpen();
void sshAgentBridgeClose(qintptr socket);

} // namespace kvmux
