// SPDX-License-Identifier: Apache-2.0
#include "core/sessionmanager.h"

#include "core/driverregistry.h"

#include <QTimer>

namespace kvmux {

SessionManager::SessionManager(DeviceStore *store, SecretStore *secrets, QObject *parent)
	: QObject(parent), m_store(store), m_secrets(secrets)
{
}

void SessionManager::open(const QString &deviceId, const QString &portId, const QString &portName, Opened opened,
	const std::optional<QString> &typedPassword, const QVariantMap &portSettings)
{
	const QString key = portId.isEmpty() ? deviceId : deviceId + QLatin1Char('#') + portId;
	if (Session *existing = m_sessions.value(key)) {
		opened(existing, {});
		return;
	}
	auto config = m_store->device(deviceId);
	if (!config) {
		opened(nullptr, tr("There is no saved device with the id %1").arg(deviceId));
		return;
	}
	if (!portId.isEmpty()) {
		const DriverRegistry::Driver *driver = DriverRegistry::instance().driver(config->driver);
		if (!driver || driver->portField.isEmpty()) {
			opened(nullptr, tr("%1 has no ports to choose from").arg(config->name));
			return;
		}
		config->id = key;
		config->name = QStringLiteral("%1 / %2").arg(config->name, portName.isEmpty() ? portId : portName);
		config->extra.insert(driver->portField, portId);
		for (auto it = portSettings.cbegin(); it != portSettings.cend(); ++it)
			config->extra.insert(it.key(), it.value());
	}
	// Several may ask while the password is read: they all get the one session.
	const bool first = !m_opening.contains(key);
	m_opening[key].append(std::move(opened));
	if (!first)
		return;

	auto start = [this, key, config = *config](bool, const QString &password, const QString &error) mutable {
		const QList<Opened> waiting = m_opening.take(key);
		if (!error.isEmpty())
			emit passwordProblem(config.name, error);
		config.password = password;
		Device *device = DriverRegistry::instance().create(config);
		if (!device) {
			for (const Opened &answer : waiting)
				answer(nullptr, tr("This build has no driver named %1").arg(config.driver));
			return;
		}
		auto *session = new Session(device, this);
		m_sessions.insert(key, session);
		connect(session, &Session::changed, this, &SessionManager::sessionsChanged);
		connect(device, &Device::stateChanged, this, &SessionManager::sessionsChanged);
		connect(session, &Session::unused, this, [this, session] { close(session); });
		for (const Opened &answer : waiting)
			answer(session, {});
		emit sessionsChanged();
		// Nobody attached itself: do not keep the device open.
		QTimer::singleShot(0, session, [this, session] {
			if (!session->personAttached() && !session->agentAttached())
				close(session);
		});
	};
	if (typedPassword)
		start(true, *typedPassword, {});
	else
		m_secrets->read(deviceId, start);
}

QList<Session *> SessionManager::portSessions(const QString &deviceId) const
{
	QList<Session *> found;
	const QString prefix = deviceId + QLatin1Char('#');
	for (auto it = m_sessions.cbegin(); it != m_sessions.cend(); ++it) {
		if (it.key().startsWith(prefix))
			found.append(it.value());
	}
	return found;
}

void SessionManager::close(Session *session)
{
	if (m_sessions.value(session->id()) != session)
		return;
	m_sessions.remove(session->id());
	session->deleteLater();
	emit sessionsChanged();
}

} // namespace kvmux
