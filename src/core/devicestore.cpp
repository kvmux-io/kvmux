#include "core/devicestore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>

namespace kvmux {

DeviceStore::DeviceStore(const QString &path, QObject *parent)
	: QObject(parent), m_path(path.isEmpty() ? defaultPath() : path)
{
	load();
}

QString DeviceStore::defaultPath()
{
	// The same folder for the GUI and the CLI, whatever each one's application name is.
	return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/kvmux/devices.json");
}

std::optional<DeviceConfig> DeviceStore::device(const QString &id) const
{
	for (const DeviceConfig &config : m_devices) {
		if (config.id == id)
			return config;
	}
	return std::nullopt;
}

void DeviceStore::load()
{
	m_devices.clear();
	QFile file(m_path);
	if (!file.open(QIODevice::ReadOnly))
		return;
	const QJsonArray devices = QJsonDocument::fromJson(file.readAll()).object().value(QLatin1String("devices")).toArray();
	for (const QJsonValue &value : devices) {
		const QJsonObject object = value.toObject();
		DeviceConfig config;
		config.id = object.value(QLatin1String("id")).toString();
		config.name = object.value(QLatin1String("name")).toString();
		config.driver = object.value(QLatin1String("driver")).toString();
		config.url = QUrl(object.value(QLatin1String("url")).toString());
		config.user = object.value(QLatin1String("user")).toString();
		config.verifyTls = object.value(QLatin1String("verify_tls")).toBool(true);
		config.tlsFingerprint = QByteArray::fromHex(object.value(QLatin1String("tls_fingerprint")).toString().toLatin1());
		config.extra = object.value(QLatin1String("extra")).toObject().toVariantMap();
		if (!config.id.isEmpty())
			m_devices.append(config);
	}
}

bool DeviceStore::write() const
{
	QJsonArray devices;
	for (const DeviceConfig &config : m_devices) {
		QJsonObject object{
			{QStringLiteral("id"), config.id},
			{QStringLiteral("name"), config.name},
			{QStringLiteral("driver"), config.driver},
			{QStringLiteral("url"), config.url.toString()},
			{QStringLiteral("user"), config.user},
		};
		if (!config.verifyTls)
			object.insert(QStringLiteral("verify_tls"), false);
		if (!config.tlsFingerprint.isEmpty())
			object.insert(QStringLiteral("tls_fingerprint"), QString::fromLatin1(config.tlsFingerprint.toHex()));
		if (!config.extra.isEmpty())
			object.insert(QStringLiteral("extra"), QJsonObject::fromVariantMap(config.extra));
		devices.append(object);
	}
	if (!QDir().mkpath(QFileInfo(m_path).absolutePath()))
		return false;
	QSaveFile file(m_path); // all or nothing: a crash cannot leave half a file
	if (!file.open(QIODevice::WriteOnly))
		return false;
	file.write(QJsonDocument(QJsonObject{{QStringLiteral("devices"), devices}}).toJson());
	return file.commit();
}

QString DeviceStore::save(DeviceConfig config)
{
	if (config.id.isEmpty())
		config.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
	config.password.clear(); // never kept here
	bool replaced = false;
	for (DeviceConfig &existing : m_devices) {
		if (existing.id == config.id) {
			existing = config;
			replaced = true;
		}
	}
	if (!replaced)
		m_devices.append(config);
	if (!write())
		return {};
	emit changed();
	return config.id;
}

bool DeviceStore::remove(const QString &id)
{
	const qsizetype removed = m_devices.removeIf([&id](const DeviceConfig &config) { return config.id == id; });
	if (!removed || !write())
		return false;
	emit changed();
	return true;
}

} // namespace kvmux
