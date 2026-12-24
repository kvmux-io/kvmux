// SPDX-License-Identifier: Apache-2.0
#include "core/cmdline.h"

#include "core/driverregistry.h"

#include <QCommandLineParser>
#include <QFile>

namespace kvmux {

void addDeviceOptions(QCommandLineParser &parser)
{
	parser.addOptions({
		{QStringLiteral("driver"), QStringLiteral("Driver name (default: glkvm)."), QStringLiteral("name"), QStringLiteral("glkvm")},
		{QStringLiteral("url"), QStringLiteral("Address of the device, for example https://kvm.example."), QStringLiteral("url")},
		{QStringLiteral("user"), QStringLiteral("User name (default: the driver's usual one)."), QStringLiteral("name")},
		{QStringLiteral("set"), QStringLiteral("A setting of the driver, for example vmid=100. Can be given more than once."), QStringLiteral("key=value")},
		{QStringLiteral("password-file"), QStringLiteral("File whose first line is the password. Without it: $KVMUX_PASSWORD."), QStringLiteral("path")},
		{QStringLiteral("insecure"), QStringLiteral("Accept any TLS certificate (self-signed devices).")},
	});
}

std::optional<DeviceConfig> deviceFromOptions(const QCommandLineParser &parser, QString *error)
{
	error->clear();
	if (!parser.isSet(QStringLiteral("url")))
		return std::nullopt;

	DeviceConfig config;
	config.driver = parser.value(QStringLiteral("driver"));
	registerBuiltinDrivers();
	const DriverRegistry::Driver *driver = DriverRegistry::instance().driver(config.driver);
	if (!driver) {
		*error = QStringLiteral("No driver named %1").arg(config.driver);
		return std::nullopt;
	}
	// An empty address is one too, for a driver whose device then lists machines to choose from.
	const QString address = parser.value(QStringLiteral("url")).trimmed();
	if (!address.isEmpty() || !driver->addressOptional) {
		config.url = QUrl::fromUserInput(address);
		if (!config.url.isValid() || config.url.host().isEmpty()) {
			*error = QStringLiteral("Not a valid address: %1").arg(address);
			return std::nullopt;
		}
	}
	config.id = address.isEmpty() ? config.driver : config.url.host();
	config.name = address.isEmpty() ? driver->noAddressName : config.url.host();
	config.user = parser.isSet(QStringLiteral("user")) ? parser.value(QStringLiteral("user")) : driver->defaultUser;
	if (!applySettings(parser, &config, error))
		return std::nullopt;
	config.verifyTls = !parser.isSet(QStringLiteral("insecure"));

	const QString passwordFile = parser.value(QStringLiteral("password-file"));
	if (!passwordFile.isEmpty()) {
		QFile file(passwordFile);
		if (!file.open(QIODevice::ReadOnly)) {
			*error = QStringLiteral("Cannot read %1: %2").arg(passwordFile, file.errorString());
			return std::nullopt;
		}
		config.password = QString::fromUtf8(file.readLine()).trimmed();
	} else {
		config.password = qEnvironmentVariable("KVMUX_PASSWORD");
	}
	return config;
}

bool applySettings(const QCommandLineParser &parser, DeviceConfig *config, QString *error)
{
	for (const QString &setting : parser.values(QStringLiteral("set"))) {
		const qsizetype equals = setting.indexOf(QLatin1Char('='));
		if (equals <= 0) {
			*error = QStringLiteral("--set wants key=value, not %1").arg(setting);
			return false;
		}
		config->extra.insert(setting.left(equals), setting.mid(equals + 1));
	}
	return true;
}

} // namespace kvmux
