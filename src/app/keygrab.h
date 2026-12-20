// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QObject>

// Takes the keys the operating system keeps for itself (the Windows key, Alt+Tab, Alt+F4,
// Ctrl+Esc, Alt+Space) before it acts on them, so that they can go to a device instead.
// Only while active; one grab can be active at a time.
//
// Windows only so far. Elsewhere isSupported() is false and setActive() does nothing.
class KeyGrab : public QObject {
	Q_OBJECT
public:
	explicit KeyGrab(QObject *parent = nullptr);
	~KeyGrab() override;

	static bool isSupported();
	void setActive(bool active);
	bool isActive() const;

signals:
	void key(quint16 hidUsage, bool down);
};
