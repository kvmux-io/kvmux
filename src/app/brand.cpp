// SPDX-License-Identifier: Apache-2.0
#include "brand.h"

#include <QGuiApplication>
#include <QSettings>
#include <QStyleHints>

namespace {

// True when the bar that holds the tray icons is light, so the icon must be dark.
bool lightBar()
{
#if defined(Q_OS_WIN)
	// The taskbar has a setting of its own, apart from the one for program windows.
	const QSettings personalize(QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize"),
		QSettings::NativeFormat);
	return personalize.value(QStringLiteral("SystemUsesLightTheme"), 0).toInt() != 0;
#elif defined(Q_OS_MACOS)
	return true; // a mask: macOS draws it in the menu bar's own colour
#else
	// Most desktops keep a dark panel whatever the programs use; follow the system where it says light.
	return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Light;
#endif
}

} // namespace

QIcon Brand::appIcon()
{
	QIcon icon;
	// The file beside each, named @2x, is found by Qt for dense screens.
	for (const int size : {16, 24, 32, 48, 64, 128, 256})
		icon.addFile(QStringLiteral(":/brand/app/kvmux-%1.png").arg(size), QSize(size, size));
	return icon;
}

QIcon Brand::trayIcon(TrayState state)
{
	const QString name = state == TrayState::AgentControl ? QStringLiteral("agent-control")
		: state == TrayState::Connected ? QStringLiteral("connected") : QStringLiteral("plain");
	const QString colour = lightBar() ? QStringLiteral("black") : QStringLiteral("white");
	QIcon icon;
	for (const int size : {16, 18, 20, 24, 32})
		icon.addFile(QStringLiteral(":/brand/tray/%1/%2/kvmux-%3.png").arg(colour, name).arg(size), QSize(size, size));
#ifdef Q_OS_MACOS
	icon.setIsMask(true);
#endif
	return icon;
}
