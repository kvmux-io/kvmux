#pragma once

#include <QtGlobal>

namespace kvmux {

// USB HID usage ids of the keyboard page (0x07) that the code names.
namespace Hid {
enum : quint16 {
	Enter = 0x28, Escape = 0x29, Backspace = 0x2A, Tab = 0x2B, Space = 0x2C,
	F1 = 0x3A, F4 = 0x3D, F11 = 0x44, F12 = 0x45, PrintScreen = 0x46, Insert = 0x49, Delete = 0x4C,
	LeftCtrl = 0xE0, LeftShift = 0xE1, LeftAlt = 0xE2, LeftMeta = 0xE3,
	RightCtrl = 0xE4, RightShift = 0xE5, RightAlt = 0xE6, RightMeta = 0xE7,
};
}

// The HID usage of a physical key, from what the platform reports for it: pass a QKeyEvent's
// nativeScanCode() and nativeVirtualKey(). 0 when the key has none.
//
// Physical keys, not characters: the machine behind the KVM applies its own layout, as it would
// for a keyboard plugged into it.
quint16 hidUsageFromNativeKey(quint32 nativeScanCode, quint32 nativeVirtualKey);

} // namespace kvmux
