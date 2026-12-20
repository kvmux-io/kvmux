#pragma once

#include <QByteArray>
#include <QFlags>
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
	bool connected = false; // the machine sees the image as a CD
	QString image;          // the image chosen for the CD; empty: none
	bool shared = false;    // the machine sees the store as a flash drive; the device cannot
	                        // read the store meanwhile, so images is empty
	QList<MediaImage> images;
	qint64 storeSize = 0;
	qint64 storeFree = 0;
	QString uploading; // an upload through this Device: the image's name
	qint64 uploadDone = 0;
	qint64 uploadTotal = 0;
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
};

} // namespace kvmux

Q_DECLARE_METATYPE(kvmux::VideoPacket)
