// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QtGlobal>

// kvmux-cli mcp: an MCP server on standard input and output, for clients that start their
// servers as programs. When a kvmux with its MCP server on is running, the messages go to it, so
// that the person there can watch and take control; otherwise this process serves them itself,
// without windows.
int runMcpStdio();

// kvmux-cli serve: the MCP server over HTTP, without windows, until the process is stopped.
int runMcpHttp(quint16 port);
