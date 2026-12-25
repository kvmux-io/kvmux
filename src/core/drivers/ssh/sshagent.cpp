// SPDX-License-Identifier: Apache-2.0
#include "core/drivers/ssh/sshagent.h"

#ifdef Q_OS_WIN

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <thread>
#include <vector>

namespace kvmux {

namespace {

bool readAll(SOCKET socket, char *to, int size)
{
	for (int got = 0; got < size;) {
		const int now = recv(socket, to + got, size - got, 0);
		if (now <= 0)
			return false;
		got += now;
	}
	return true;
}

bool writeAll(SOCKET socket, const char *from, int size)
{
	for (int sent = 0; sent < size;) {
		const int now = send(socket, from + sent, size - sent, 0);
		if (now <= 0)
			return false;
		sent += now;
	}
	return true;
}

bool readAll(HANDLE pipe, char *to, DWORD size)
{
	for (DWORD got = 0; got < size;) {
		DWORD now = 0;
		if (!ReadFile(pipe, to + got, size - got, &now, nullptr) || now == 0)
			return false;
		got += now;
	}
	return true;
}

bool writeAll(HANDLE pipe, const char *from, DWORD size)
{
	for (DWORD sent = 0; sent < size;) {
		DWORD now = 0;
		if (!WriteFile(pipe, from + sent, size - sent, &now, nullptr))
			return false;
		sent += now;
	}
	return true;
}

quint32 lengthOf(const char *four)
{
	const auto *b = reinterpret_cast<const unsigned char *>(four);
	return quint32(b[0]) << 24 | quint32(b[1]) << 16 | quint32(b[2]) << 8 | quint32(b[3]);
}

// The agent's protocol is one question, one answer, each a length of four bytes and that many
// bytes after it. So one thread carries both ways in turn, until either side ends.
void carry(SOCKET socket, HANDLE pipe)
{
	const quint32 largest = 256 * 1024; // as OpenSSH's own limit for an agent message
	std::vector<char> message;
	for (;;) {
		char head[4];
		if (!readAll(socket, head, 4))
			break;
		quint32 size = lengthOf(head);
		if (size > largest)
			break;
		message.resize(size);
		if (!readAll(socket, message.data(), int(size)) || !writeAll(pipe, head, 4) || !writeAll(pipe, message.data(), size))
			break;
		if (!readAll(pipe, head, 4))
			break;
		size = lengthOf(head);
		if (size > largest)
			break;
		message.resize(size);
		if (!readAll(pipe, message.data(), size) || !writeAll(socket, head, 4) || !writeAll(socket, message.data(), int(size)))
			break;
	}
	closesocket(socket);
	CloseHandle(pipe);
}

} // namespace

qintptr sshAgentBridgeOpen()
{
	// An agent that is named in the environment is one libssh reaches by itself.
	if (!qEnvironmentVariableIsEmpty("SSH_AUTH_SOCK"))
		return -1;
	// Only this user's own agent: the flags keep a pipe's server from acting as this user.
	const HANDLE pipe = CreateFileW(L"\\\\.\\pipe\\openssh-ssh-agent", GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
		SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
	if (pipe == INVALID_HANDLE_VALUE)
		return -1;

	// Two sockets joined on this computer alone: a listener that takes the one connection
	// made here, from the port that connection has, and is closed at once.
	SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), ours = INVALID_SOCKET, theirs = INVALID_SOCKET;
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	int size = sizeof address;
	bool joined = false;
	if (listener != INVALID_SOCKET && bind(listener, reinterpret_cast<sockaddr *>(&address), sizeof address) == 0
		&& listen(listener, 1) == 0 && getsockname(listener, reinterpret_cast<sockaddr *>(&address), &size) == 0) {
		ours = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (ours != INVALID_SOCKET && connect(ours, reinterpret_cast<sockaddr *>(&address), sizeof address) == 0) {
			sockaddr_in from{}, mine{};
			int fromSize = sizeof from, mineSize = sizeof mine;
			theirs = accept(listener, reinterpret_cast<sockaddr *>(&from), &fromSize);
			joined = theirs != INVALID_SOCKET && getsockname(ours, reinterpret_cast<sockaddr *>(&mine), &mineSize) == 0
				&& from.sin_port == mine.sin_port && from.sin_addr.s_addr == mine.sin_addr.s_addr;
		}
	}
	if (listener != INVALID_SOCKET)
		closesocket(listener);
	if (!joined) {
		if (ours != INVALID_SOCKET)
			closesocket(ours);
		if (theirs != INVALID_SOCKET)
			closesocket(theirs);
		CloseHandle(pipe);
		return -1;
	}
	std::thread(carry, theirs, pipe).detach();
	return qintptr(ours);
}

void sshAgentBridgeClose(qintptr socket)
{
	if (socket != -1)
		closesocket(SOCKET(socket));
}

} // namespace kvmux

#else

namespace kvmux {

qintptr sshAgentBridgeOpen()
{
	return -1;
}

void sshAgentBridgeClose(qintptr)
{
}

} // namespace kvmux

#endif
