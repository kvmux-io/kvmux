// SPDX-License-Identifier: Apache-2.0
#include "core/drivers/ssh/sshdevice.h"

#include "core/devicestore.h"
#include "core/drivers/ssh/sshagent.h"
#include "core/drivers/ssh/sshconfig.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QSaveFile>
#include <QThread>

#include <libssh/libssh.h>

#include <atomic>

namespace kvmux {

namespace {

// The host keys a person trusted here: lines of "<host>:<port> <SHA-256 of the key, in hex>".
QString trustFile()
{
	return QFileInfo(DeviceStore::defaultPath()).absolutePath() + QStringLiteral("/ssh_hosts");
}

QByteArray trustedKey(const QString &keyHost)
{
	QFile file(trustFile());
	if (!file.open(QIODevice::ReadOnly))
		return {};
	while (!file.atEnd()) {
		const QList<QByteArray> words = file.readLine().simplified().split(' ');
		if (words.size() == 2 && QString::fromUtf8(words.at(0)) == keyHost)
			return QByteArray::fromHex(words.at(1));
	}
	return {};
}

void trustKey(const QString &keyHost, const QByteArray &sha256)
{
	QList<QByteArray> lines;
	QFile old(trustFile());
	if (old.open(QIODevice::ReadOnly)) {
		while (!old.atEnd()) {
			const QByteArray line = old.readLine().simplified();
			if (!line.isEmpty() && QString::fromUtf8(line.split(' ').first()) != keyHost)
				lines.append(line);
		}
	}
	lines.append(keyHost.toUtf8() + ' ' + sha256.toHex());
	QDir().mkpath(QFileInfo(trustFile()).absolutePath());
	QSaveFile file(trustFile());
	if (file.open(QIODevice::WriteOnly)) {
		file.write(lines.join('\n') + '\n');
		file.commit();
	}
}

struct SshParams {
	QString host, user, password, key, command;
	int port = 0;
	bool useConfig = true;
	int columns = 80, rows = 24;
};

} // namespace

// One connection and the thread that serves it. The device drops it without waiting: it ends
// by itself, at the latest when a connection attempt times out, and deletes itself then.
class SshConnection : public QThread {
	Q_OBJECT
public:
	explicit SshConnection(const SshParams &params) : m(params) {}

	void send(const QByteArray &bytes)
	{
		const QMutexLocker lock(&m_mutex);
		m_input.append(bytes);
	}
	void resize(int columns, int rows)
	{
		const QMutexLocker lock(&m_mutex);
		m.columns = columns;
		m.rows = rows;
		m_resized = true;
	}
	void stop() { m_stop = true; }

signals:
	void progress(const QString &message);
	void ready();
	void output(const QByteArray &bytes);
	void hostKeyUnknown(const QByteArray &sha256, const QString &keyHost, const QString &details);
	// failed false: the shell ended. refused: the login was not accepted.
	void ended(bool failed, bool refused, const QString &message);

protected:
	void run() override;

private:
	bool checkHostKey(ssh_session session);
	bool logIn(ssh_session session, QString *tried);

	SshParams m;
	QMutex m_mutex;
	QByteArray m_input;
	bool m_resized = false;
	std::atomic_bool m_stop{false};
};

bool SshConnection::checkHostKey(ssh_session session)
{
	ssh_key key = nullptr;
	unsigned char *hash = nullptr;
	size_t length = 0;
	if (ssh_get_server_publickey(session, &key) != SSH_OK
		|| ssh_get_publickey_hash(key, SSH_PUBLICKEY_HASH_SHA256, &hash, &length) != SSH_OK) {
		if (key)
			ssh_key_free(key);
		emit ended(true, false, tr("The host showed no key"));
		return false;
	}
	const QByteArray sha256(reinterpret_cast<const char *>(hash), qsizetype(length));
	ssh_clean_pubkey_hash(&hash);
	const QString type = QString::fromLatin1(ssh_key_type_to_char(ssh_key_type(key)));
	ssh_key_free(key);

	// The machine the configuration made of the name, which is the one the key belongs to.
	char *name = nullptr;
	unsigned int port = 22;
	ssh_options_get(session, SSH_OPTIONS_HOST, &name);
	ssh_options_get_port(session, &port);
	const QString keyHost = QStringLiteral("%1:%2").arg(name ? QString::fromUtf8(name) : m.host).arg(port);
	if (name)
		ssh_string_free_char(name);

	const QByteArray trusted = trustedKey(keyHost);
	const ssh_known_hosts_e known = ssh_session_is_known_server(session);
	if (trusted == sha256 || known == SSH_KNOWN_HOSTS_OK)
		return true;
	QString details = QStringLiteral("%1\n%2\nSHA256:%3").arg(keyHost, type,
		QString::fromLatin1(sha256.toBase64(QByteArray::OmitTrailingEquals)));
	if (!trusted.isEmpty() || known == SSH_KNOWN_HOSTS_CHANGED || known == SSH_KNOWN_HOSTS_OTHER) {
		details.prepend(tr("Warning: this host showed another key before. That happens when the host was set up anew, "
			"and also when something sits between you and it. Trust the new key only if you expect it.") + QLatin1String("\n\n"));
	}
	emit hostKeyUnknown(sha256, keyHost, details);
	emit ended(true, false, tr("The host's key is not trusted"));
	return false;
}

bool SshConnection::logIn(ssh_session session, QString *tried)
{
	const QByteArray password = m.password.toUtf8();
	QStringList names;
	int result = ssh_userauth_none(session, nullptr);
	const auto offers = [session](int method) { return (ssh_userauth_list(session, nullptr) & method) != 0; };
	const auto keys = [&](const char *passphrase) {
		if (m.key.isEmpty())
			return ssh_userauth_publickey_auto(session, nullptr, passphrase);
		QString path = m.key;
		if (path.startsWith(QLatin1String("~/")))
			path = QDir::homePath() + path.mid(1);
		ssh_key key = nullptr;
		if (ssh_pki_import_privkey_file(QFile::encodeName(path).constData(), passphrase, nullptr, nullptr, &key) != SSH_OK)
			return int(SSH_AUTH_DENIED);
		const int answer = ssh_userauth_publickey(session, nullptr, key);
		ssh_key_free(key);
		return answer;
	};
	if (result != SSH_AUTH_SUCCESS && result != SSH_AUTH_ERROR && offers(SSH_AUTH_METHOD_PUBLICKEY) && !m_stop) {
		names.append(tr("keys"));
		result = keys(nullptr);
	}
	if (result != SSH_AUTH_SUCCESS && result != SSH_AUTH_ERROR && !password.isEmpty() && offers(SSH_AUTH_METHOD_PASSWORD) && !m_stop) {
		names.append(tr("the password"));
		result = ssh_userauth_password(session, nullptr, password.constData());
	}
	if (result != SSH_AUTH_SUCCESS && result != SSH_AUTH_ERROR && !password.isEmpty() && offers(SSH_AUTH_METHOD_INTERACTIVE) && !m_stop) {
		names.append(tr("the password as the answer to the server's question"));
		result = ssh_userauth_kbdint(session, nullptr, nullptr);
		for (int round = 0; result == SSH_AUTH_INFO && round < 4; ++round) {
			const int prompts = ssh_userauth_kbdint_getnprompts(session);
			for (int i = 0; i < prompts; ++i)
				ssh_userauth_kbdint_setanswer(session, unsigned(i), password.constData());
			result = ssh_userauth_kbdint(session, nullptr, nullptr);
		}
	}
	// Last, the password as the passphrase of a key.
	if (result != SSH_AUTH_SUCCESS && result != SSH_AUTH_ERROR && !password.isEmpty() && offers(SSH_AUTH_METHOD_PUBLICKEY) && !m_stop) {
		names.append(tr("the password as a key's passphrase"));
		result = keys(password.constData());
	}
	*tried = names.join(QStringLiteral(", "));
	return result == SSH_AUTH_SUCCESS;
}

void SshConnection::run()
{
	const ssh_session session = ssh_new();
	if (!session) {
		emit ended(true, false, tr("No memory for the connection"));
		return;
	}
	// On Windows the agent's keys come through a socket made here (sshagent.h). It is closed
	// when this function is left, whichever way, after the session that used it.
	struct Agent {
		qintptr socket = -1;
		~Agent() { sshAgentBridgeClose(socket); }
	} agent;
	const auto fail = [&](const QString &what) {
		const QString detail = QString::fromUtf8(ssh_get_error(session)).trimmed();
		if (!m_stop)
			emit ended(true, false, detail.isEmpty() ? what : QStringLiteral("%1: %2").arg(what, detail));
		ssh_disconnect(session);
		ssh_free(session);
	};

	const int processConfig = m.useConfig ? 1 : 0;
	const long timeout = 15; // seconds
	ssh_options_set(session, SSH_OPTIONS_PROCESS_CONFIG, &processConfig);
	ssh_options_set(session, SSH_OPTIONS_TIMEOUT, &timeout);
	ssh_options_set(session, SSH_OPTIONS_HOST, m.host.toUtf8().constData());
	if (!m.user.isEmpty())
		ssh_options_set(session, SSH_OPTIONS_USER, m.user.toUtf8().constData());
	if (m.port > 0) {
		const unsigned int port = unsigned(m.port);
		ssh_options_set(session, SSH_OPTIONS_PORT, &port);
	}

	emit progress(tr("Connecting"));
	if (ssh_connect(session) != SSH_OK) {
		fail(tr("Cannot connect"));
		return;
	}
	if (m_stop || !checkHostKey(session)) {
		ssh_disconnect(session);
		ssh_free(session);
		return;
	}

	emit progress(tr("Logging in"));
	agent.socket = sshAgentBridgeOpen();
	if (agent.socket != -1)
		ssh_set_agent_socket(session, socket_t(agent.socket));
	QString tried;
	if (!logIn(session, &tried)) {
		if (!m_stop) {
			emit ended(true, true, tried.isEmpty() ? tr("The server did not accept the login: nothing to log in with. It wants a password, or a key that is not here")
				: tr("The server did not accept the login. Tried: %1").arg(tried));
		}
		ssh_disconnect(session);
		ssh_free(session);
		return;
	}

	const ssh_channel channel = ssh_channel_new(session);
	int columns, rows;
	{
		const QMutexLocker lock(&m_mutex);
		columns = m.columns;
		rows = m.rows;
		m_resized = false;
	}
	if (!channel || ssh_channel_open_session(channel) != SSH_OK
		|| ssh_channel_request_pty_size(channel, "xterm-256color", columns, rows) != SSH_OK
		|| (m.command.isEmpty() ? ssh_channel_request_shell(channel) : ssh_channel_request_exec(channel, m.command.toUtf8().constData())) != SSH_OK) {
		if (channel)
			ssh_channel_free(channel);
		fail(m.command.isEmpty() ? tr("The server gave no shell") : tr("The server did not run the program"));
		return;
	}
	emit ready();

	// The connection's whole life: what was typed goes out, what the machine prints comes in.
	// Reading waits a few milliseconds at most, so that typing is never held up for longer.
	char buffer[16384];
	bool lost = false;
	int idle = 0; // in read waits, for a sign of life to the server about once a minute
	while (!m_stop) {
		QByteArray input;
		bool resized;
		{
			const QMutexLocker lock(&m_mutex);
			input.swap(m_input);
			resized = m_resized;
			m_resized = false;
			columns = m.columns;
			rows = m.rows;
		}
		if (resized)
			ssh_channel_change_pty_size(channel, columns, rows);
		for (qsizetype sent = 0; sent < input.size();) {
			const int wrote = ssh_channel_write(channel, input.constData() + sent, uint32_t(qMin<qsizetype>(input.size() - sent, 32768)));
			if (wrote < 0) {
				lost = true;
				break;
			}
			sent += wrote;
		}
		if (lost)
			break;
		const int got = ssh_channel_read_timeout(channel, buffer, sizeof buffer, 0, 8);
		if (got > 0) {
			emit output(QByteArray(buffer, got));
			idle = 0;
			continue;
		}
		if (got < 0 && got != SSH_AGAIN) {
			lost = true;
			break;
		}
		if (ssh_channel_is_eof(channel) || !ssh_channel_is_open(channel))
			break;
		if (++idle >= 7500) {
			ssh_send_ignore(session, "kvmux");
			idle = 0;
		}
	}
	if (!m_stop) {
		if (lost && !ssh_channel_is_eof(channel) && ssh_channel_is_open(channel))
			emit ended(true, false, tr("The connection was lost: %1").arg(QString::fromUtf8(ssh_get_error(session)).trimmed()));
		else
			emit ended(false, false, m.command.isEmpty() ? tr("The shell ended") : tr("The program ended"));
	}
	ssh_channel_close(channel);
	ssh_channel_free(channel);
	ssh_disconnect(session);
	ssh_free(session);
}

SshDevice::SshDevice(const DeviceConfig &config, QObject *parent)
	: Device(config, parent)
{
	m_host = config.extra.value(QStringLiteral("host")).toString().trimmed();
	if (m_host.isEmpty())
		m_host = config.url.host();
}

SshDevice::~SshDevice()
{
	drop();
}

Capabilities SshDevice::capabilities() const
{
	if (m_host.isEmpty())
		return {};
	return Capability::Terminal | Capability::PasteText;
}

// Lets the connection go. Its thread ends by itself and takes the object with it.
void SshDevice::drop()
{
	if (!m_connection)
		return;
	SshConnection *connection = m_connection;
	m_connection = nullptr;
	connection->stop();
	disconnect(connection, nullptr, this, nullptr);
	connect(connection, &QThread::finished, connection, &QObject::deleteLater);
	if (connection->isFinished())
		connection->deleteLater();
}

void SshDevice::open()
{
	drop();
	clearCertificateRejection();
	if (m_host.isEmpty()) {
		// No machine of its own: the hosts of the user's SSH configuration, to choose from.
		m_hosts.clear();
		for (const SshConfigHost &host : sshConfigHosts()) {
			PortInfo port;
			port.id = port.name = host.name;
			QString detail = host.hostName;
			if (!host.user.isEmpty())
				detail = host.user + QLatin1Char('@') + (detail.isEmpty() ? host.name : detail);
			if (host.port > 0 && host.port != 22)
				detail = (detail.isEmpty() ? host.name : detail) + QLatin1Char(':') + QString::number(host.port);
			port.detail = detail;
			m_hosts.append(port);
		}
		emit portsChanged();
		if (m_hosts.isEmpty())
			setState(State::Failed, tr("%1 names no hosts").arg(QDir::toNativeSeparators(sshConfigPath())));
		else
			setState(State::Connected, tr("Choose a host"));
		return;
	}

	SshParams params;
	params.host = m_host;
	const bool fromAddress = config().extra.value(QStringLiteral("host")).toString().trimmed().isEmpty();
	params.user = config().user.isEmpty() && fromAddress ? config().url.userName() : config().user;
	params.port = fromAddress ? config().url.port(0) : 0;
	params.password = config().password;
	params.key = config().extra.value(QStringLiteral("key")).toString().trimmed();
	params.command = config().extra.value(QStringLiteral("command")).toString().trimmed();
	params.useConfig = config().extra.value(QStringLiteral("config")).toString().trimmed().toLower() != QLatin1String("no");
	params.columns = m_columns;
	params.rows = m_rows;

	m_connection = new SshConnection(params);
	connect(m_connection, &SshConnection::progress, this, [this](const QString &message) { setState(State::Connecting, message); });
	connect(m_connection, &SshConnection::ready, this, [this] { setState(State::Connected); });
	connect(m_connection, &SshConnection::output, this, &Device::terminalOutput);
	connect(m_connection, &SshConnection::hostKeyUnknown, this, [this](const QByteArray &sha256, const QString &keyHost, const QString &details) {
		m_keyHost = keyHost;
		emit certificateRejected(sha256, details);
	});
	connect(m_connection, &SshConnection::ended, this, [this](bool failed, bool refused, const QString &message) {
		drop();
		if (refused)
			markLoginRefused();
		setState(failed ? State::Failed : State::Disconnected, message);
	});
	setState(State::Connecting, tr("Connecting"));
	m_connection->start();
}

void SshDevice::close()
{
	drop();
	setState(State::Disconnected);
}

void SshDevice::pasteText(const QString &text)
{
	QString typed = text;
	typed.replace(QLatin1String("\r\n"), QLatin1String("\r")).replace(QLatin1Char('\n'), QLatin1Char('\r'));
	sendTerminalInput(typed.toUtf8());
}

void SshDevice::sendTerminalInput(const QByteArray &bytes)
{
	if (m_connection && state() == State::Connected && !bytes.isEmpty())
		m_connection->send(bytes);
}

void SshDevice::setTerminalSize(int columns, int rows)
{
	m_columns = qMax(1, columns);
	m_rows = qMax(1, rows);
	if (m_connection)
		m_connection->resize(m_columns, m_rows);
}

// A host key is trusted for the machine it came from, not for this device: a device that
// lists hosts has many. So it goes to kvmux's own list of host keys.
void SshDevice::trustCertificate(const QByteArray &sha256)
{
	if (!m_keyHost.isEmpty() && !sha256.isEmpty())
		trustKey(m_keyHost, sha256);
}

} // namespace kvmux

#include "sshdevice.moc"
