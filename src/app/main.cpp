#include "sessionwindow.h"

#include "core/cmdline.h"
#include "core/driverregistry.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QMessageBox>

using namespace kvmux;

int main(int argc, char *argv[])
{
	QApplication app(argc, argv);
	QCoreApplication::setOrganizationName(QStringLiteral("kvmux"));
	QCoreApplication::setApplicationName(QStringLiteral("kvmux"));
	QCoreApplication::setApplicationVersion(QStringLiteral("0.1.0"));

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
		// The device list comes later; for now a device is named on the command line.
		QMessageBox::information(nullptr, QStringLiteral("kvmux"),
			error.isEmpty() ? QStringLiteral("Name a device on the command line, for example:\n\n"
											 "kvmux --url https://kvm.example --password-file password.txt --insecure")
							: error);
		return error.isEmpty() ? 0 : 2;
	}
	Device *device = DriverRegistry::instance().create(*config);
	if (!device) {
		QMessageBox::critical(nullptr, QStringLiteral("kvmux"), QStringLiteral("No driver named %1.").arg(config->driver));
		return 2;
	}

	SessionWindow window(device);
	window.show();
	return app.exec();
}
