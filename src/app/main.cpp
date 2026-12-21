// SPDX-License-Identifier: Apache-2.0
#include "brand.h"
#include "mainwindow.h"
#include "sessionwindow.h"
#include "theme.h"

#include "core/cmdline.h"
#include "core/driverregistry.h"
#include "core/session.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QMessageBox>

using namespace kvmux;

int main(int argc, char *argv[])
{
	QApplication app(argc, argv);
	QCoreApplication::setOrganizationName(QStringLiteral("kvmux"));
	// macOS names the settings by the domain: io.kvmux.kvmux, the same as the bundle.
	QCoreApplication::setOrganizationDomain(QStringLiteral("kvmux.io"));
	QCoreApplication::setApplicationName(QStringLiteral("kvmux"));
	QCoreApplication::setApplicationVersion(QStringLiteral("0.1.0"));

	// The name of the desktop entry: how a Linux desktop finds this program's name and icon.
	QGuiApplication::setDesktopFileName(QStringLiteral("io.kvmux.kvmux"));
	QApplication::setWindowIcon(Brand::appIcon());

	Theme::instance()->install(&app);

	QCommandLineParser parser;
	parser.setApplicationDescription(QStringLiteral("IP KVM viewer and controller."));
	parser.addHelpOption();
	parser.addVersionOption();
	addDeviceOptions(parser);
	parser.process(app);

	registerBuiltinDrivers();
	QString error;
	const auto config = deviceFromOptions(parser, &error);
	if (!config) {
		if (!error.isEmpty()) {
			QMessageBox::critical(nullptr, QStringLiteral("kvmux"), error);
			return 2;
		}
		// No device named on the command line: the device list.
		MainWindow window;
		window.show();
		return app.exec();
	}
	Device *device = DriverRegistry::instance().create(*config);
	if (!device) {
		QMessageBox::critical(nullptr, QStringLiteral("kvmux"), QStringLiteral("No driver named %1.").arg(config->driver));
		return 2;
	}

	auto *session = new Session(device, &app);
	QObject::connect(session, &Session::unused, session, &QObject::deleteLater);
	auto *window = new SessionWindow(session); // deletes itself when closed
	window->show();
	return app.exec();
}
