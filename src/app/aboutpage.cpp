// SPDX-License-Identifier: Apache-2.0
#include "aboutpage.h"

#include "brand.h"
#include "theme.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QPlainTextEdit>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QVBoxLayout>

namespace {

struct Library {
	const char *name, *address, *license, *note;
};

// The same list as the NOTICE file at the top of the sources.
const Library kLibraries[] = {
	{"Qt", "https://www.qt.io", "LGPL-3.0-only", "linked dynamically"},
	{"FFmpeg", "https://ffmpeg.org", "LGPL-2.1-or-later", "linked dynamically"},
	{"QtKeychain", "https://github.com/frankosterfeld/qtkeychain", "BSD-3-Clause", ""},
	{"zlib", "https://zlib.net", "Zlib", ""},
	{"ICU", "https://icu.unicode.org", "Unicode-3.0", "with Qt on Linux"},
	{"libvterm", "https://www.leonerd.org.uk/code/libvterm/", "MIT", "the screen of text consoles"},
	{"libssh", "https://www.libssh.org", "LGPL-2.1", "in builds with SSH"},
	{"FreeRDP", "https://www.freerdp.com", "Apache-2.0", "in builds with Windows Remote Desktop"},
	{"OpenSSL", "https://www.openssl.org", "Apache-2.0", "with FreeRDP"},
	{"cJSON", "https://github.com/DaveGamble/cJSON", "MIT", "with FreeRDP on Windows"},
	{"libdatachannel", "https://libdatachannel.org", "MPL-2.0", "in builds with sound from KVMs"},
	{"libjuice", "https://github.com/paullouisageneau/libjuice", "MPL-2.0", "with libdatachannel"},
	{"libSRTP", "https://github.com/cisco/libsrtp", "BSD-3-Clause", "with libdatachannel"},
	{"usrsctp", "https://github.com/sctplab/usrsctp", "BSD-3-Clause", "with libdatachannel"},
	{"plog", "https://github.com/SergiusTheBest/plog", "MIT", "with libdatachannel"},
	{"Simple Icons", "https://simpleicons.org", "CC0-1.0", "the outlines of the device marks"},
	{"Space Grotesk", "https://github.com/floriankarsten/space-grotesk", "OFL-1.1", "the typeface of the kvmux name"},
};

// "Many machines. One console.": the middle of the brand's wide picture, with round corners.
QPixmap tagline(int width, qreal ratio)
{
	const QPixmap whole(QStringLiteral(":/brand/about/many-machines.png"));
	if (whole.isNull())
		return {};
	const QPixmap middle = whole.copy(QRect(200, 150, 880, 340)).scaledToWidth(int(width * ratio), Qt::SmoothTransformation);
	QPixmap picture(middle.size());
	picture.fill(Qt::transparent);
	QPainter painter(&picture);
	painter.setRenderHint(QPainter::Antialiasing);
	QPainterPath round;
	round.addRoundedRect(QRectF(picture.rect()), 12 * ratio, 12 * ratio);
	painter.setClipPath(round);
	painter.drawPixmap(0, 0, middle);
	painter.end();
	picture.setDevicePixelRatio(ratio);
	return picture;
}

} // namespace

AboutPage::AboutPage(QWidget *parent) : EditPage(tr("About kvmux"), tr("Devices"), QString(), parent)
{
	setObjectName(QStringLiteral("aboutPage"));
	saveButton()->hide();

	auto *picture = new QLabel(this);
	picture->setObjectName(QStringLiteral("aboutPicture"));
	picture->setAccessibleName(tr("kvmux: Many machines. One console."));
	picture->setPixmap(tagline(440, devicePixelRatioF()));
	body()->addWidget(picture, 0, Qt::AlignLeft);

	m_text = new QLabel(this);
	m_text->setObjectName(QStringLiteral("aboutText"));
	m_text->setWordWrap(true);
	m_text->setTextFormat(Qt::RichText);
	m_text->setOpenExternalLinks(true);
	m_text->setTextInteractionFlags(Qt::TextBrowserInteraction);
	body()->addWidget(m_text);

	// The full texts, which ship in the program: kvmux's own first, then those of the libraries.
	auto *heading = new QLabel(QStringLiteral("<b>%1</b>").arg(tr("License texts").toHtmlEscaped()), this);
	body()->addWidget(heading);
	m_license = new QComboBox(this);
	m_license->setObjectName(QStringLiteral("licenseChoice"));
	m_license->setAccessibleName(tr("License texts"));
	m_license->addItem(tr("kvmux (Apache License 2.0)"), QStringLiteral(":/licenses/kvmux.txt"));
	m_license->addItem(tr("kvmux: notices"), QStringLiteral(":/licenses/kvmux-NOTICE.txt"));
	QDir texts(QStringLiteral(":/licenses"));
	const QStringList files = texts.entryList({QStringLiteral("*.txt")}, QDir::Files, QDir::Name | QDir::IgnoreCase);
	for (const QString &file : files) {
		if (!file.startsWith(QLatin1String("kvmux")))
			m_license->addItem(QString(file).chopped(4).replace(QLatin1Char('-'), QLatin1Char(' ')), texts.filePath(file));
	}
	body()->addWidget(m_license, 0, Qt::AlignLeft);
	m_licenseText = new QPlainTextEdit(this);
	m_licenseText->setObjectName(QStringLiteral("licenseText"));
	m_licenseText->setAccessibleName(tr("The chosen license text"));
	m_licenseText->setReadOnly(true);
	m_licenseText->setLineWrapMode(QPlainTextEdit::WidgetWidth);
	m_licenseText->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
	m_licenseText->setMinimumHeight(320);
	body()->addWidget(m_licenseText);
	connect(m_license, &QComboBox::currentIndexChanged, this, &AboutPage::showLicense);
	showLicense();
	body()->addStretch(1);
	connect(Theme::instance(), &Theme::changed, this, &AboutPage::showText);
	showText();
}

void AboutPage::showLicense()
{
	QFile file(m_license->currentData().toString());
	m_licenseText->setPlainText(file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString());
}

void AboutPage::showText()
{
	const Theme::Colours &c = Theme::instance()->colours();
	const QString linkStyle = QStringLiteral("color:%1; text-decoration:none").arg(c.accent.name());
	const auto link = [&linkStyle](const QString &address, const QString &text) {
		return QStringLiteral("<a href=\"%1\" style=\"%2\">%3</a>").arg(address, linkStyle, text.toHtmlEscaped());
	};
	const QString quiet = QStringLiteral("color:%1").arg(c.secondary.name());
	const QString website = Brand::website();

	QString html;
	html += QStringLiteral("<p><b>kvmux %1</b><br><span style=\"%2\">%3</span></p>")
		.arg(QCoreApplication::applicationVersion().toHtmlEscaped(), quiet,
			tr("One program for the consoles of many machines: IP KVMs, Proxmox VE guests, VNC and SPICE servers, Windows Remote Desktop and SSH shells. Built with Qt %1.").arg(QString::fromLatin1(qVersion())).toHtmlEscaped());
	html += QStringLiteral("<p>%1 %2<br>%3 %4</p>")
		.arg(tr("Website:").toHtmlEscaped(), link(website, QString(website).remove(QStringLiteral("https://"))),
			tr("Source and issues:").toHtmlEscaped(), link(Brand::sourceAddress(), QString(Brand::sourceAddress()).remove(QStringLiteral("https://"))));
	html += QStringLiteral("<p>%1</p>").arg(tr("Made by Adam Haile. Copyright 2026 Adam Haile.").toHtmlEscaped());

	html += QStringLiteral("<p><b>%1</b><br>%2 %3</p>")
		.arg(tr("License").toHtmlEscaped(),
			tr("kvmux is open source under the Apache License, Version 2.0. You may use it, change it and pass it on, also in commercial work, as long as you keep the license and the notices with it and say what you changed. It comes without warranty of any kind.").toHtmlEscaped(),
			link(QStringLiteral("https://www.apache.org/licenses/LICENSE-2.0"), tr("The full text of the license")));

	html += QStringLiteral("<p><b>%1</b><br><span style=\"%2\">%3</span></p>")
		.arg(tr("Open source in kvmux").toHtmlEscaped(), quiet,
			tr("kvmux's builds use these, each under its own license. Thank you to the people who make them.").toHtmlEscaped());
	html += QStringLiteral("<table cellspacing=\"0\" cellpadding=\"3\">");
	for (const Library &library : kLibraries) {
		const QString license = QString::fromLatin1(library.license);
		html += QStringLiteral("<tr><td>%1&nbsp;&nbsp;</td><td>%2&nbsp;&nbsp;</td><td><span style=\"%3\">%4</span></td></tr>")
			.arg(link(QString::fromLatin1(library.address), QString::fromLatin1(library.name)),
				link(QStringLiteral("https://spdx.org/licenses/%1.html").arg(license), license), quiet,
				tr(library.note).toHtmlEscaped());
	}
	html += QStringLiteral("</table>");
	html += QStringLiteral("<p><span style=\"%1\">%2</span></p>").arg(quiet,
		tr("The marks of Proxmox, GL.iNet and Windows in the device list say what kind of device a row is. They are trademarks of their owners (Proxmox Server Solutions GmbH, GL Technologies (Hong Kong) Limited, Microsoft Corporation); kvmux is not affiliated with them or endorsed by them.").toHtmlEscaped());
	m_text->setText(html);
}
