// SPDX-License-Identifier: Apache-2.0
#include "theme.h"

#include <QApplication>
#include <QComboBox>
#include <QEvent>
#include <QWidget>
#include <QFile>
#include <QPalette>
#include <QSettings>
#include <QStyleFactory>
#include <QStyleHints>
#include <QStyledItemDelegate>

namespace {

// The accent is the brand's orange, with its dark neutral on top: see branding/README.md.
Theme::Colours darkColours()
{
	return {
		QColor(0x15, 0x17, 0x1c), QColor(0x1d, 0x20, 0x27), QColor(0x26, 0x2a, 0x33), QColor(0x2f, 0x34, 0x3f), QColor(0x33, 0x39, 0x45),
		QColor(0xe6, 0xe8, 0xec), QColor(0x9a, 0xa1, 0xad), QColor(0x62, 0x69, 0x76),
		QColor(0xf3, 0x69, 0x26), QColor(0xf6, 0x84, 0x4b), QColor(0x12, 0x18, 0x20),
		QColor(0x3f, 0xb9, 0x50), QColor(0xd2, 0x99, 0x22), QColor(0xe5, 0x48, 0x4d), QColor(0xa3, 0x71, 0xf7),
	};
}

Theme::Colours lightColours()
{
	return {
		QColor(0xf5, 0xf6, 0xf8), QColor(0xff, 0xff, 0xff), QColor(0xec, 0xee, 0xf2), QColor(0xe2, 0xe5, 0xea), QColor(0xd5, 0xd9, 0xe0),
		QColor(0x1c, 0x1f, 0x24), QColor(0x5f, 0x67, 0x73), QColor(0x9a, 0xa1, 0xad),
		QColor(0xf3, 0x69, 0x26), QColor(0xe2, 0x5a, 0x17), QColor(0x12, 0x18, 0x20),
		QColor(0x1a, 0x7f, 0x37), QColor(0x9a, 0x67, 0x00), QColor(0xcf, 0x22, 0x2e), QColor(0x82, 0x50, 0xdf),
	};
}

} // namespace

Theme *Theme::instance()
{
	static Theme theme;
	return &theme;
}

void Theme::install(QApplication *app)
{
	m_app = app;
	app->installEventFilter(this); // for the windows of drop-down lists, see eventFilter
	// One style everywhere, so that the style sheet meets the same widgets on every system.
	app->setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
	m_choice = Choice(qBound(0, QSettings().value(QStringLiteral("view/appearance"), 0).toInt(), 2));
	connect(app->styleHints(), &QStyleHints::colorSchemeChanged, this, &Theme::apply);
	setChoice(m_choice);
}

// A menu, and the list of a drop-down, open in a window of their own, a plain rectangle with a
// shadow. The style sheet rounds what is inside it, so the window has to be see-through and
// bare, or its square corners show behind the round ones.
bool Theme::eventFilter(QObject *watched, QEvent *event)
{
	if (event->type() == QEvent::Polish && watched->isWidgetType() && (watched->inherits("QComboBoxPrivateContainer") || watched->inherits("QMenu"))) {
		auto *popup = static_cast<QWidget *>(watched);
		popup->setWindowFlags(popup->windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
		popup->setAttribute(Qt::WA_TranslucentBackground);
	}
	// The style sheet's rules for the rows of that list reach only a styled delegate.
	if (event->type() == QEvent::Polish) {
		if (auto *combo = qobject_cast<QComboBox *>(watched); combo && !qobject_cast<QStyledItemDelegate *>(combo->itemDelegate()))
			combo->setItemDelegate(new QStyledItemDelegate(combo));
	}
	return QObject::eventFilter(watched, event);
}

void Theme::setChoice(Choice choice)
{
	m_choice = choice;
	QSettings().setValue(QStringLiteral("view/appearance"), int(choice));
	// Also tells the system, which colours the windows' title bars to match.
	m_app->styleHints()->setColorScheme(choice == Choice::Light ? Qt::ColorScheme::Light
		: choice == Choice::Dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Unknown);
	apply();
}

void Theme::apply()
{
	m_dark = m_choice == Choice::Dark || (m_choice == Choice::System && m_app->styleHints()->colorScheme() != Qt::ColorScheme::Light);
	m_colours = m_dark ? darkColours() : lightColours();
	const Colours &c = m_colours;

	// The palette, for everything the style sheet does not reach.
	QPalette palette;
	palette.setColor(QPalette::Window, c.window);
	palette.setColor(QPalette::WindowText, c.text);
	palette.setColor(QPalette::Base, c.surface);
	palette.setColor(QPalette::AlternateBase, c.raised);
	palette.setColor(QPalette::Text, c.text);
	palette.setColor(QPalette::Button, c.raised);
	palette.setColor(QPalette::ButtonText, c.text);
	palette.setColor(QPalette::ToolTipBase, c.raised);
	palette.setColor(QPalette::ToolTipText, c.text);
	palette.setColor(QPalette::PlaceholderText, c.faint);
	palette.setColor(QPalette::Highlight, c.accent);
	palette.setColor(QPalette::HighlightedText, c.onAccent);
	// The brand's orange is too pale for text on white; a link there gets a darker one.
	palette.setColor(QPalette::Link, m_dark ? c.accent : QColor(0xb8, 0x47, 0x0e));
	for (QPalette::ColorRole role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
		palette.setColor(QPalette::Disabled, role, c.faint);
	m_app->setPalette(palette);

	QFile file(QStringLiteral(":/style/kvmux.qss"));
	QString sheet = file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
	// Longer names first: @accentHover must not be read as @accent.
	const std::pair<const char *, QColor> names[] = {
		{"@accentHover", c.accentHover}, {"@onAccent", c.onAccent}, {"@accent", c.accent},
		{"@secondary", c.secondary}, {"@surface", c.surface}, {"@window", c.window}, {"@raised", c.raised},
		{"@border", c.border}, {"@danger", c.danger}, {"@hover", c.hover}, {"@faint", c.faint}, {"@text", c.text},
	};
	for (const auto &[name, colour] : names)
		sheet.replace(QLatin1String(name), colour.name());
	m_app->setStyleSheet(sheet);
	emit changed();
}
