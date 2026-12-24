// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QByteArray>
#include <QFlags>
#include <QList>
#include <QMetaType>
#include <QString>
#include <QUrl>
#include <QVariantMap>

namespace kvmux {

enum class Codec { H264, H265, Mjpeg };

// One access unit of compressed video, as a driver delivers it.
struct VideoPacket {
	Codec codec = Codec::H264;
	bool keyframe = false;
	QByteArray data; // H.264 and H.265: Annex B
};

// Tells H.264 from H.265 by the first unit of an Annex B key frame, for devices that do not say.
// H.265 key frames begin with a parameter set or a delimiter whose two header bytes no H.264
// stream has.
inline Codec annexBCodec(const QByteArray &keyFrame)
{
	qsizetype at = 0;
	while (at < keyFrame.size() && keyFrame.at(at) == 0)
		++at;
	if (at < 2 || at + 2 >= keyFrame.size() || keyFrame.at(at) != 1)
		return Codec::H264;
	const quint8 first = quint8(keyFrame.at(at + 1)), second = quint8(keyFrame.at(at + 2));
	const int type = (first >> 1) & 0x3f; // H.265: 32 VPS, 33 SPS, 34 PPS, 35 delimiter
	return (first & 0x81) == 0 && type >= 32 && type <= 35 && second == 1 ? Codec::H265 : Codec::H264;
}

// A piece of the machine's sound, as every driver delivers it: 48000 samples a second, two
// channels, signed 16-bit samples in this computer's byte order, left and right in turn.
struct AudioChunk {
	QByteArray samples;
};
constexpr int kAudioRate = 48000;
constexpr int kAudioChannels = 2;
constexpr int kAudioFrameBytes = 4; // one sample of both channels

enum class MouseButton { Left, Right, Middle, Back, Forward };

// What a device can do. A front end offers only what is set.
enum class Capability {
	Video = 1 << 0,
	Keyboard = 1 << 1,
	MouseAbsolute = 1 << 2,
	MouseRelative = 1 << 3,
	PasteText = 1 << 4,
	PortSwitch = 1 << 5,
	Power = 1 << 6,
	Clipboard = 1 << 8,    // the machine's clipboard can be shared with this computer's
	VirtualMedia = 1 << 7, // a drive the device shows to the machine, from image files it stores
	Audio = 1 << 9,        // the machine's sound can be heard here
	Resize = 1 << 10,      // the machine's screen can be given another size while it is shown
	StreamSettings = 1 << 11, // how the device compresses its video can be set (bit rate and the like)
	Terminal = 1 << 12,    // a text console: characters in and out, and no pictures (see Terminal)
};
Q_DECLARE_FLAGS(Capabilities, Capability)
Q_DECLARE_OPERATORS_FOR_FLAGS(Capabilities)

// One of several machines behind a device: an input of a multi-port KVM, a guest of a
// hypervisor. A plain KVM has one and lists none.
struct PortInfo {
	QString id;
	QString name;
	QString detail;        // for a person: what it is, where it runs
	bool active = false;   // the one this device shows
	bool available = true; // false: it cannot be opened now (a guest that is stopped)
	// Settings of the driver that go with this port when it is opened, beside the one that
	// names it: a container's console is text, a virtual machine's a screen.
	QVariantMap settings;
};

// One number that says how a device compresses its video: its bit rate, how many pictures a
// second it makes. They are settings of the device itself, for everyone who watches it.
struct StreamSetting {
	QString id;   // the driver's name for it
	QString name; // for a person
	QString unit; // after the number: "kbit/s"
	QString hint; // what it does, in a sentence
	int value = 0;
	int minimum = 0;
	int maximum = 0;
};

// Virtual media: the device plays a USB drive for the machine behind it, in one of two ways.
// It shows one image file from its own store as a CD, or it shows the whole store as a USB
// flash drive that the machine reads and writes. A device offers one of them or both.
struct MediaImage {
	QString name;
	qint64 size = 0;
	bool complete = true; // false: an upload that did not finish
};

struct MediaState {
	bool known = false;     // the device has told its state
	bool available = false; // it has a drive to offer
	bool busy = false;      // the device works on its store
	bool working = false;   // a change asked through this Device is on its way
	bool canInsert = false; // it can show an image as a CD
	bool canShare = false;  // it can show its store as a flash drive
	bool connected = false; // the machine sees the image
	QString image;          // the image chosen for the drive; empty: none
	bool cdrom = true;      // the image is shown as a CD; false: as a flash drive
	bool shared = false;    // the machine sees the store as a flash drive; the device cannot
	                        // read the store meanwhile, so images is empty
	QList<MediaImage> images;
	qint64 storeSize = 0;
	qint64 storeFree = 0;
	QString uploading; // an upload through this Device: the image's name
	qint64 uploadDone = 0;
	qint64 uploadTotal = 0;
};

// An action of a device: something that belongs to the machine behind it but is not the
// device's own doing, such as a network socket that powers the machine or a switch in front of
// it. It is a web request, or a command run on this computer. In target, headers and body,
// {host} stands for the host of the device's address and {name} for the device's name.
struct DeviceAction {
	QString name;
	QString kind = QStringLiteral("http"); // "http" or "command"
	QString method = QStringLiteral("GET"); // http: GET, POST or PUT
	QString target;                         // http: the address; command: the command line
	QString headers;                        // http: lines of "Name: value"
	QString body;                           // http: sent with POST and PUT
	bool confirm = false;                   // ask the person before it runs
	bool agents = false;                    // agents (MCP) may run it
};

// How to reach one device. The password is held in memory only.
struct DeviceConfig {
	QString id;
	QString name;
	QString driver; // a DriverRegistry name, for example "glkvm"
	QUrl url;
	QString user;
	QString password;
	bool verifyTls = true;
	// SHA-256 of the one certificate to accept although it does not verify (a self-signed
	// device). Empty: only certificates that verify.
	QByteArray tlsFingerprint;
	QVariantMap extra; // driver-specific settings
	QList<DeviceAction> actions;
};

} // namespace kvmux

Q_DECLARE_METATYPE(kvmux::VideoPacket)
Q_DECLARE_METATYPE(kvmux::AudioChunk)
