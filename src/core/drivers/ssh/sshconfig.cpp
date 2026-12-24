// SPDX-License-Identifier: Apache-2.0
#include "core/drivers/ssh/sshconfig.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>

namespace kvmux {

namespace {

// A line's words: the keyword, then its arguments. They are separated by blanks, the keyword
// also by "="; an argument in double quotes may hold blanks.
QStringList wordsOf(const QString &line)
{
	QStringList words;
	QString word;
	bool quoted = false, any = false;
	for (const QChar c : line) {
		if (c == QLatin1Char('"')) {
			quoted = !quoted;
			any = true;
		} else if (!quoted && (c.isSpace() || (words.isEmpty() && c == QLatin1Char('=')))) {
			if (any || !word.isEmpty())
				words.append(word);
			word.clear();
			any = false;
		} else {
			word.append(c);
		}
	}
	if (any || !word.isEmpty())
		words.append(word);
	return words;
}

struct Reader {
	QList<SshConfigHost> hosts;
	QHash<QString, int> known;
	QString folder; // of the first file: where relative includes are looked for

	void read(const QString &path, int depth)
	{
		QFile file(path);
		if (depth > 16 || !file.open(QIODevice::ReadOnly))
			return;
		QList<int> block; // the hosts the lines being read belong to
		while (!file.atEnd()) {
			const QString line = QString::fromUtf8(file.readLine()).trimmed();
			if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
				continue;
			const QStringList words = wordsOf(line);
			if (words.size() < 2)
				continue;
			const QString keyword = words.first().toLower();
			if (keyword == QLatin1String("host")) {
				block.clear();
				for (const QString &name : words.mid(1)) {
					if (name.contains(QLatin1Char('*')) || name.contains(QLatin1Char('?')) || name.startsWith(QLatin1Char('!')))
						continue; // a pattern: settings for several hosts, not a host
					auto at = known.constFind(name);
					if (at == known.constEnd()) {
						at = known.insert(name, int(hosts.size()));
						hosts.append({name, {}, {}, 0});
					}
					block.append(*at);
				}
			} else if (keyword == QLatin1String("match")) {
				block.clear();
			} else if (keyword == QLatin1String("include")) {
				for (QString pattern : words.mid(1)) {
					if (pattern.startsWith(QLatin1String("~/")))
						pattern = QDir::homePath() + pattern.mid(1);
					else if (QDir::isRelativePath(pattern))
						pattern = folder + QLatin1Char('/') + pattern;
					const QFileInfo info(pattern);
					const QStringList found = info.dir().entryList({info.fileName()}, QDir::Files, QDir::Name);
					for (const QString &name : found)
						read(info.dir().filePath(name), depth + 1);
				}
			} else {
				// The first value a host gets is the one that counts, as for ssh itself.
				for (const int index : std::as_const(block)) {
					SshConfigHost &host = hosts[index];
					if (keyword == QLatin1String("hostname") && host.hostName.isEmpty())
						host.hostName = words.at(1);
					else if (keyword == QLatin1String("user") && host.user.isEmpty())
						host.user = words.at(1);
					else if (keyword == QLatin1String("port") && host.port == 0)
						host.port = words.at(1).toInt();
				}
			}
		}
	}
};

} // namespace

QString sshConfigPath()
{
	return QDir::homePath() + QStringLiteral("/.ssh/config");
}

QList<SshConfigHost> sshConfigHosts(const QString &file)
{
	Reader reader;
	const QString path = file.isEmpty() ? sshConfigPath() : file;
	reader.folder = QFileInfo(path).absolutePath();
	reader.read(path, 0);
	return reader.hosts;
}

} // namespace kvmux
