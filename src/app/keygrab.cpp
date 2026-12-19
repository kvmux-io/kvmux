#include "keygrab.h"

#include "core/keymap.h"

#if defined(Q_OS_WIN)

#include <QSet>

#include <qt_windows.h>

namespace {

KeyGrab *s_active = nullptr;
HHOOK s_hook = nullptr;
QSet<quint32> s_taken; // virtual keys whose press we took: their release is ours too

LRESULT CALLBACK keyboardProc(int code, WPARAM message, LPARAM data)
{
	const auto *info = reinterpret_cast<const KBDLLHOOKSTRUCT *>(data);
	if (code != HC_ACTION || !s_active || (info->flags & LLKHF_INJECTED))
		return CallNextHookEx(s_hook, code, message, data);

	const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
	const quint32 key = info->vkCode;
	const bool alt = info->flags & LLKHF_ALTDOWN;
	const bool control = GetAsyncKeyState(VK_CONTROL) & 0x8000;

	bool take;
	if (down) {
		take = key == VK_LWIN || key == VK_RWIN || (alt && (key == VK_TAB || key == VK_F4 || key == VK_SPACE))
			|| (key == VK_ESCAPE && (alt || control));
		if (take)
			s_taken.insert(key);
	} else {
		take = s_taken.remove(key);
	}
	if (!take)
		return CallNextHookEx(s_hook, code, message, data);

	const quint32 scanCode = info->scanCode | ((info->flags & LLKHF_EXTENDED) ? 0x100 : 0);
	if (const quint16 usage = kvmux::hidUsageFromNativeKey(scanCode, key))
		emit s_active->key(usage, down);
	return 1; // Windows never sees it
}

} // namespace

bool KeyGrab::isSupported() { return true; }

void KeyGrab::setActive(bool active)
{
	if (active == (s_active == this))
		return;
	if (active) {
		s_active = this;
		if (!s_hook)
			s_hook = SetWindowsHookExW(WH_KEYBOARD_LL, keyboardProc, GetModuleHandleW(nullptr), 0);
	} else {
		s_active = nullptr;
		s_taken.clear();
		if (s_hook) {
			UnhookWindowsHookEx(s_hook);
			s_hook = nullptr;
		}
	}
}

#else

bool KeyGrab::isSupported() { return false; }
void KeyGrab::setActive(bool) {}

#endif

KeyGrab::KeyGrab(QObject *parent) : QObject(parent) {}

KeyGrab::~KeyGrab()
{
	setActive(false);
}
