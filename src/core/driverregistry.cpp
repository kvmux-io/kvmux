// SPDX-License-Identifier: Apache-2.0
#include "core/driverregistry.h"

#include "core/drivers/glkvm/glkvmdevice.h"
#include "core/drivers/proxmox/proxmoxdevice.h"
#include "core/drivers/spice/spicedevice.h"
#include "core/drivers/vnc/vncdevice.h"
#ifdef KVMUX_HAVE_SSH
#include "core/drivers/ssh/sshdevice.h"
#endif
#ifdef KVMUX_HAVE_RDP
#include "core/drivers/rdp/rdpdevice.h"
#endif

namespace kvmux {

DriverRegistry &DriverRegistry::instance()
{
	static DriverRegistry registry;
	return registry;
}

void DriverRegistry::add(Driver driver)
{
	m_drivers.append(std::move(driver));
}

bool DriverRegistry::choosesPort(const DeviceConfig &config)
{
	const Driver *driver = instance().driver(config.driver);
	return driver && !driver->portField.isEmpty() && config.extra.value(driver->portField).toString().trimmed().isEmpty()
		&& (!driver->addressOptional || config.url.host().isEmpty());
}

const DriverRegistry::Driver *DriverRegistry::driver(const QString &name) const
{
	for (const Driver &driver : m_drivers) {
		if (driver.name == name)
			return &driver;
	}
	return nullptr;
}

Device *DriverRegistry::create(const DeviceConfig &config, QObject *parent) const
{
	for (const Driver &driver : m_drivers) {
		if (driver.name == config.driver)
			return driver.create(config, parent);
	}
	return nullptr;
}

void registerBuiltinDrivers()
{
	static bool done = false;
	if (done)
		return;
	done = true;
	DriverRegistry::instance().add({QStringLiteral("glkvm"), QStringLiteral("GL.iNet Comet (GLKVM)"),
		[](const DeviceConfig &config, QObject *parent) -> Device * { return new GlkvmDevice(config, parent); },
		QStringLiteral("https://192.168.1.50"), QStringLiteral("admin"),
		QStringLiteral("admin, unless your device's own login page asks for a user name"),
		{{QStringLiteral("video"), QStringLiteral("Video format"),
			QStringLiteral("H.264 or H.265 sets the device to it, for all its users"),
			{{QString(), QStringLiteral("As the device is set")}, {QStringLiteral("h264"), QStringLiteral("H.264")},
			 {QStringLiteral("h265"), QStringLiteral("H.265")}}},
		 {QStringLiteral("sound"), QStringLiteral("Sound"), QStringLiteral("Whether the machine's sound plays on this computer"),
			{{QString(), QStringLiteral("On this computer")}, {QStringLiteral("off"), QStringLiteral("Not played")}}}}});
	DriverRegistry::Field proxmoxGuest{QStringLiteral("vmid"), QStringLiteral("VM ID"), QStringLiteral("A guest's number, for example 100. Empty: choose when connecting")};
	proxmoxGuest.help = QStringLiteral("The number Proxmox VE gives each virtual machine and container, shown before its name in the web interface. Leave it empty to pick from a list each time you connect.");
	DriverRegistry::Field proxmoxNode{QStringLiteral("node"), QStringLiteral("Node"), QStringLiteral("Found by itself when empty")};
	proxmoxNode.help = QStringLiteral("A node is one physical server of a Proxmox VE cluster, by its name in the web interface's tree, for example pve1. The guest runs on one of them. Leave it empty: kvmux asks the server which node the guest is on.");
	DriverRegistry::instance().add({QStringLiteral("proxmox"), QStringLiteral("Proxmox VE console"),
		[](const DeviceConfig &config, QObject *parent) -> Device * { return new ProxmoxDevice(config, parent); },
		QStringLiteral("https://pve.example:8006"), QStringLiteral("root@pam"),
		QStringLiteral("A login such as root@pam, or an API token: user@realm!token, with its secret as the password"),
		{proxmoxGuest, proxmoxNode,
		 {QStringLiteral("console"), QStringLiteral("Console"),
			QStringLiteral("Text: a virtual machine needs a serial port, and a system that uses it. SPICE: its display must be a SPICE one; the machine's sound comes too"),
			{{QString(), QStringLiteral("The screen; text for a container chosen from the list")}, {QStringLiteral("screen"), QStringLiteral("Always the screen")},
			 {QStringLiteral("spice"), QStringLiteral("The screen over SPICE, with sound")},
			 {QStringLiteral("text"), QStringLiteral("Always text")}}}},
		QStringLiteral("vmid")});
	DriverRegistry::instance().add({QStringLiteral("vnc"), QStringLiteral("VNC server"),
		[](const DeviceConfig &config, QObject *parent) -> Device * { return new VncDevice(config, parent); },
		QStringLiteral("vnc://pc.example:5900"), QString(),
		QStringLiteral("Not needed for a VNC password alone. A Mac wants the name of one of its accounts, and that account's password"),
		{{QStringLiteral("video"), QStringLiteral("Pictures"),
			QStringLiteral("Few servers have H.264 video; with the others the pictures are exact either way"),
			{{QString(), QStringLiteral("H.264 video, where the server has it")}, {QStringLiteral("exact"), QStringLiteral("Always exact")}}}},
		{}, true});
	DriverRegistry::instance().add({QStringLiteral("spice"), QStringLiteral("SPICE server"),
		[](const DeviceConfig &config, QObject *parent) -> Device * { return new SpiceDevice(config, parent); },
		QStringLiteral("spice://host.example:5900"), QString(), QString(),
		{{QStringLiteral("tls_port"), QStringLiteral("Encrypted port"),
			QStringLiteral("The server's TLS port, when it has one. Empty: the connection is not encrypted"), {},
			DriverRegistry::Field::Kind::Text}},
		{}, true});
#ifdef KVMUX_HAVE_RDP
	DriverRegistry::instance().add({QStringLiteral("rdp"), QStringLiteral("Windows Remote Desktop (RDP)"),
		[](const DeviceConfig &config, QObject *parent) -> Device * { return new RdpDevice(config, parent); },
		QStringLiteral("rdp://pc.example"), QString(),
		QStringLiteral("A Windows login; DOMAIN\\user for a domain account"),
		{{QStringLiteral("size"), QStringLiteral("Screen size"),
			QStringLiteral("Of the remote desktop, in pixels. Another size can be typed, for example 1600x900"), {},
			DriverRegistry::Field::Kind::ScreenSize},
		 {QStringLiteral("sound"), QStringLiteral("Sound"), QStringLiteral("Where the remote desktop's sound plays"),
			{{QString(), QStringLiteral("On this computer")}, {QStringLiteral("off"), QStringLiteral("At the remote machine")}}},
		 {QStringLiteral("clipboard"), QStringLiteral("Clipboard"), QStringLiteral("Which way copied things cross"),
			{{QString(), QStringLiteral("From this computer to the remote desktop")}, {QStringLiteral("receive"), QStringLiteral("From the remote desktop to this computer")},
			 {QStringLiteral("both"), QStringLiteral("Both ways")}, {QStringLiteral("off"), QStringLiteral("Not shared")}}},
		 {QStringLiteral("clipboard_images"), QStringLiteral("It shares"), QStringLiteral("What crosses through the clipboard"),
			{{QString(), QStringLiteral("Text")}, {QStringLiteral("yes"), QStringLiteral("Text and pictures")},
			 {QStringLiteral("files"), QStringLiteral("Text, pictures and files")}}},
		 {QStringLiteral("clipboard_limit"), QStringLiteral("Fetch files up to"),
			QStringLiteral("The largest copy on the remote desktop that is fetched to this computer"), {},
			DriverRegistry::Field::Kind::Number, 0, 100000, 256, QStringLiteral("MB"), QStringLiteral("Any size")}}});
#endif
#ifdef KVMUX_HAVE_SSH
	DriverRegistry::instance().add({QStringLiteral("ssh"), QStringLiteral("SSH (a shell as text)"),
		[](const DeviceConfig &config, QObject *parent) -> Device * { return new SshDevice(config, parent); },
		QStringLiteral("ssh://server.example"), QString(),
		QStringLiteral("Empty: as ~/.ssh/config says, or your name on this computer"),
		{{QStringLiteral("host"), QStringLiteral("Host in ~/.ssh/config"),
			QStringLiteral("A host's name in that file, in place of an address")},
		 {QStringLiteral("key"), QStringLiteral("Key file"),
			QStringLiteral("A private key. Empty: the keys ssh would use; the password is also tried as a key's passphrase")},
		 {QStringLiteral("config"), QStringLiteral("~/.ssh/config"),
			QStringLiteral("A host's name, port, user, keys and jump hosts come from there, as for ssh"),
			{{QString(), QStringLiteral("Used")}, {QStringLiteral("no"), QStringLiteral("Not read")}}},
		 {QStringLiteral("command"), QStringLiteral("Program"),
			QStringLiteral("Run in place of the login shell, for example: tmux new -A -s main")}},
		QStringLiteral("host"), true, true, QStringLiteral("SSH hosts")});
#endif
}

} // namespace kvmux
