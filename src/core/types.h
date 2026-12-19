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
};
Q_DECLARE_FLAGS(Capabilities, Capability)
Q_DECLARE_OPERATORS_FOR_FLAGS(Capabilities)

// A selectable input of a device. A plain KVM has one.
struct PortInfo {
	QString id;
	QString name;
	bool active = false;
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
