// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QStringView>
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

// The other direction, for drivers whose protocol does not speak HID.

// The PC keyboard scancode (set 1) of a key, which QEMU and RDP take. extended: the code follows
// an E0 prefix. False when the key has none.
bool pcScancodeFromHidUsage(quint16 usage, quint8 *code, bool *extended);

// The X11 keysym a US keyboard gives for the key without Shift, for VNC servers that take only
// keysyms. 0 when the key has none here.
quint32 x11KeysymFromHidUsage(quint16 usage);

// The key that types an ASCII character on a US keyboard, and whether it needs Shift. For typing
// text on a machine key by key; the result is right only if that machine uses the US layout.
bool hidUsageForAscii(char character, quint16 *usage, bool *shift);

// The key a name stands for, as people write key combinations: "ctrl", "enter", "f5", "a", "7",
// "pagedown", "win". Case does not matter. A single ASCII character names the key that types it
// on a US keyboard; needsShift then says whether that takes Shift ("?" is Shift and "/"). 0 when
// the name is unknown.
quint16 hidUsageForKeyName(QStringView name, bool *needsShift = nullptr);

} // namespace kvmux
