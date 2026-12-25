// SPDX-License-Identifier: Apache-2.0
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
	// The folder, not the file: a save replaces the file, and a watch on the old one would end.
	QDir().mkpath(QFileInfo(m_path).absolutePath());
	m_watcher.addPath(QFileInfo(m_path).absolutePath());
	m_settle.setSingleShot(true);
	m_settle.setInterval(100); // a writer may touch the folder several times for one save
	connect(&m_watcher, &QFileSystemWatcher::directoryChanged, &m_settle, qOverload<>(&QTimer::start));
	connect(&m_settle, &QTimer::timeout, this, &DeviceStore::fileMayHaveChanged);
	load();
}

void DeviceStore::fileMayHaveChanged()
{
	QFile file(m_path);
	const QByteArray now = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
	if (now == m_onDisk)
		return; // our own save, or another file in the folder
	load();
	emit changed();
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
	for (const DeviceConfig &config : m_found) {
		if (config.id == id)
			return config;
	}
	return std::nullopt;
}

void DeviceStore::setFound(const QList<DeviceConfig> &found)
{
	m_found = found;
	emit changed();
}

bool DeviceStore::isFound(const QString &id) const
{
	return std::any_of(m_found.cbegin(), m_found.cend(), [&id](const DeviceConfig &config) { return config.id == id; });
}

void DeviceStore::load()
{
	m_devices.clear();
	m_onDisk.clear();
	QFile file(m_path);
	if (!file.open(QIODevice::ReadOnly))
		return;
	m_onDisk = file.readAll();
	const QJsonArray devices = QJsonDocument::fromJson(m_onDisk).object().value(QLatin1String("devices")).toArray();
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
		for (const QJsonValue &entry : object.value(QLatin1String("actions")).toArray()) {
			const QJsonObject saved = entry.toObject();
			DeviceAction action;
			action.name = saved.value(QLatin1String("name")).toString();
			action.kind = saved.value(QLatin1String("kind")).toString(QStringLiteral("http"));
			action.method = saved.value(QLatin1String("method")).toString(QStringLiteral("GET"));
			action.target = saved.value(QLatin1String("target")).toString();
			action.headers = saved.value(QLatin1String("headers")).toString();
			action.body = saved.value(QLatin1String("body")).toString();
			action.confirm = saved.value(QLatin1String("confirm")).toBool();
			action.agents = saved.value(QLatin1String("agents")).toBool();
			if (!action.name.isEmpty())
				config.actions.append(action);
		}
		if (!config.id.isEmpty())
			m_devices.append(config);
	}
}

bool DeviceStore::write()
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
		QJsonArray actions;
		for (const DeviceAction &action : config.actions) {
			QJsonObject saved{{QStringLiteral("name"), action.name}, {QStringLiteral("kind"), action.kind}, {QStringLiteral("target"), action.target}};
			if (action.kind == QLatin1String("http")) {
				saved.insert(QStringLiteral("method"), action.method);
				if (!action.headers.isEmpty())
					saved.insert(QStringLiteral("headers"), action.headers);
				if (!action.body.isEmpty())
					saved.insert(QStringLiteral("body"), action.body);
			}
			if (action.confirm)
				saved.insert(QStringLiteral("confirm"), true);
			if (action.agents)
				saved.insert(QStringLiteral("agents"), true);
			actions.append(saved);
		}
		if (!actions.isEmpty())
			object.insert(QStringLiteral("actions"), actions);
		devices.append(object);
	}
	if (!QDir().mkpath(QFileInfo(m_path).absolutePath()))
		return false;
	QSaveFile file(m_path); // all or nothing: a crash cannot leave half a file
	if (!file.open(QIODevice::WriteOnly))
		return false;
	const QByteArray bytes = QJsonDocument(QJsonObject{{QStringLiteral("devices"), devices}}).toJson();
	file.write(bytes);
	if (!file.commit())
		return false;
	m_onDisk = bytes;
	return true;
}

QString DeviceStore::save(DeviceConfig config)
{
	if (config.id.isEmpty())
		config.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
	if (isFound(config.id))
		return {}; // not ours to keep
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

bool DeviceStore::reorder(const QStringList &ids)
{
	QList<DeviceConfig> ordered;
	for (const QString &id : ids) {
		for (const DeviceConfig &config : std::as_const(m_devices)) {
			if (config.id == id)
				ordered.append(config);
		}
	}
	for (const DeviceConfig &config : std::as_const(m_devices)) {
		if (!ids.contains(config.id))
			ordered.append(config);
	}
	if (ordered.size() != m_devices.size())
		return false; // an id twice
	m_devices = ordered;
	if (!write())
		return false;
	emit changed();
	return true;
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
