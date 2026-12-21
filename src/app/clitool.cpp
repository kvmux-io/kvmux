// SPDX-License-Identifier: Apache-2.0
#include "clitool.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QProcess>
#include <QWidget>

#ifdef Q_OS_WIN
#include <qt_windows.h>

#include <vector>
#endif

namespace {

#if defined(Q_OS_WIN)
QString toolPath() { return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("kvmux-cli.exe")); }
#else
QString toolPath()
{
	const QDir here(QCoreApplication::applicationDirPath());
#if defined(Q_OS_MACOS)
	// A build that was not packaged has the tool beside the application, not inside it.
	if (!here.exists(QStringLiteral("kvmux-cli")) && here.exists(QStringLiteral("../../../kvmux-cli")))
		return QDir::cleanPath(here.filePath(QStringLiteral("../../../kvmux-cli")));
#endif
	return here.filePath(QStringLiteral("kvmux-cli"));
}
#endif

#if defined(Q_OS_MACOS)
const QString kLink = QStringLiteral("/usr/local/bin/kvmux-cli");

// A path inside single quotes for a shell, itself inside double quotes for AppleScript.
QString quoted(QString path)
{
	path.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
	path = QLatin1Char('\'') + path + QLatin1Char('\'');
	path.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
	path.replace(QLatin1Char('"'), QStringLiteral("\\\""));
	return path;
}
#elif !defined(Q_OS_WIN)
QString linkPath() { return QDir::home().filePath(QStringLiteral(".local/bin/kvmux-cli")); }

bool onPath(const QString &folder)
{
	const QStringList folders = qEnvironmentVariable("PATH").split(QLatin1Char(':'), Qt::SkipEmptyParts);
	for (const QString &one : folders) {
		if (QDir(one).canonicalPath() == QDir(folder).canonicalPath())
			return true;
	}
	return false;
}
#endif

} // namespace

QString CliTool::plan()
{
#if defined(Q_OS_WIN)
	return QObject::tr("This adds kvmux's folder to your Path, so that terminals know the command kvmux-cli:\n\n%1")
		.arg(QDir::toNativeSeparators(QCoreApplication::applicationDirPath()));
#elif defined(Q_OS_MACOS)
	return QObject::tr("This makes %1 a link to the tool inside this application, so that terminals know the command kvmux-cli. macOS may ask for an administrator's password.").arg(kLink);
#else
	return QObject::tr("This puts the command kvmux-cli into %1, so that terminals know it.").arg(QDir::toNativeSeparators(QFileInfo(linkPath()).absolutePath()));
#endif
}

void CliTool::install(QWidget *window, std::function<void(bool ok, const QString &message)> done)
{
	if (!QFileInfo::exists(toolPath())) {
		done(false, QObject::tr("This copy of kvmux has no kvmux-cli beside it (%1).").arg(QDir::toNativeSeparators(toolPath())));
		return;
	}
#if defined(Q_OS_WIN)
	Q_UNUSED(window);
	// The user's own Path, as it is stored: with its %NAME% parts, and of the kind it has.
	const QString folder = QDir::toNativeSeparators(QCoreApplication::applicationDirPath());
	HKEY key = nullptr;
	if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Environment", 0, KEY_READ | KEY_WRITE, &key) != ERROR_SUCCESS) {
		done(false, QObject::tr("Your Path could not be read."));
		return;
	}
	DWORD kind = REG_EXPAND_SZ, bytes = 0;
	QString path;
	if (RegQueryValueExW(key, L"Path", nullptr, &kind, nullptr, &bytes) == ERROR_SUCCESS && bytes >= sizeof(wchar_t)) {
		std::vector<wchar_t> text(bytes / sizeof(wchar_t) + 1, 0);
		if (RegQueryValueExW(key, L"Path", nullptr, &kind, reinterpret_cast<LPBYTE>(text.data()), &bytes) == ERROR_SUCCESS)
			path = QString::fromWCharArray(text.data());
	}
	if (kind != REG_SZ && kind != REG_EXPAND_SZ)
		kind = REG_EXPAND_SZ;
	const QStringList parts = path.split(QLatin1Char(';'), Qt::SkipEmptyParts);
	for (const QString &part : parts) {
		if (QDir::cleanPath(QDir::fromNativeSeparators(part)).compare(QDir::cleanPath(QCoreApplication::applicationDirPath()), Qt::CaseInsensitive) == 0) {
			RegCloseKey(key);
			done(true, QObject::tr("kvmux's folder is on your Path already. A new terminal knows kvmux-cli."));
			return;
		}
	}
	if (!path.isEmpty() && !path.endsWith(QLatin1Char(';')))
		path += QLatin1Char(';');
	path += folder;
	const std::wstring wide = path.toStdWString();
	const LSTATUS written = RegSetValueExW(key, L"Path", 0, kind, reinterpret_cast<const BYTE *>(wide.c_str()), DWORD((wide.size() + 1) * sizeof(wchar_t)));
	RegCloseKey(key);
	if (written != ERROR_SUCCESS) {
		done(false, QObject::tr("Your Path could not be changed."));
		return;
	}
	// Tells the running programs (Explorer, and through it new terminals) to read it again.
	DWORD_PTR result = 0;
	SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"Environment"), SMTO_ABORTIFHUNG, 2000, &result);
	done(true, QObject::tr("Done. Terminals opened from now on know kvmux-cli."));
#elif defined(Q_OS_MACOS)
	const QString tool = toolPath();
	// From a disk image, or before macOS has let the application settle in a folder, the link
	// would point at a place that goes away.
	if (tool.startsWith(QLatin1String("/Volumes/")) || tool.contains(QLatin1String("/AppTranslocation/"))) {
		done(false, QObject::tr("Move kvmux into the Applications folder first, and start it from there: the command has to point at a place that stays."));
		return;
	}
	const QString said = QObject::tr("Done. Terminals know kvmux-cli now.");
	if (QFileInfo(kLink).symLinkTarget() == tool) {
		done(true, said);
		return;
	}
	if (QDir().mkpath(QFileInfo(kLink).absolutePath()) && (!QFileInfo(kLink).isSymLink() || QFile::remove(kLink)) && QFile::link(tool, kLink)) {
		done(true, said);
		return;
	}
	// The folder belongs to the administrator: macOS asks for the password and makes the link.
	auto *process = new QProcess(window);
	const QString script = QStringLiteral("do shell script \"mkdir -p /usr/local/bin && ln -sfn %1 %2\" with administrator privileges").arg(quoted(tool), quoted(kLink));
	QObject::connect(process, &QProcess::finished, process, [process, done, said](int code, QProcess::ExitStatus status) {
		process->deleteLater();
		if (status == QProcess::NormalExit && code == 0)
			done(true, said);
		else
			done(false, QObject::tr("The link was not made: %1").arg(QString::fromUtf8(process->readAllStandardError()).trimmed()));
	});
	QObject::connect(process, &QProcess::errorOccurred, process, [process, done](QProcess::ProcessError error) {
		if (error == QProcess::FailedToStart) {
			process->deleteLater();
			done(false, QObject::tr("The link was not made: osascript did not start."));
		}
	});
	process->start(QStringLiteral("/usr/bin/osascript"), {QStringLiteral("-e"), script});
#else
	Q_UNUSED(window);
	const QString link = linkPath(), folder = QFileInfo(link).absolutePath();
	if (!QDir().mkpath(folder)) {
		done(false, QObject::tr("%1 could not be made.").arg(folder));
		return;
	}
	if (QFileInfo::exists(link) || QFileInfo(link).isSymLink())
		QFile::remove(link);
	bool ok = false;
	// An AppImage's inside is somewhere else at every start: the command starts the AppImage.
	if (const QString image = qEnvironmentVariable("APPIMAGE"); !image.isEmpty()) {
		QFile script(link);
		QString name = image;
		name.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
		if (script.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
			script.write("#!/bin/sh\n# Made by kvmux: Tools > Install Command Line Tool.\nexec '" + name.toUtf8() + "' cli \"$@\"\n");
			script.close();
			ok = script.setPermissions(script.permissions() | QFileDevice::ExeOwner | QFileDevice::ExeGroup | QFileDevice::ExeOther);
		}
	} else {
		ok = QFile::link(toolPath(), link);
	}
	if (!ok) {
		done(false, QObject::tr("%1 could not be written.").arg(link));
		return;
	}
	done(true, onPath(folder) ? QObject::tr("Done. Terminals know kvmux-cli now.")
		: QObject::tr("Done: %1 is there. That folder is not on your PATH yet. Most systems add it at the next login; otherwise add it in your shell's profile.").arg(link));
#endif
}
