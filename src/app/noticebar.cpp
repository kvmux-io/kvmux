// SPDX-License-Identifier: Apache-2.0
#include "noticebar.h"

#include <QCheckBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QShortcut>
#include <QStyle>
#include <QVBoxLayout>

NoticeBar::NoticeBar(QWidget *parent, bool overlay) : QFrame(parent), m_overlay(overlay)
{
	setObjectName(QStringLiteral("noticeBar"));
	auto *layout = new QHBoxLayout(this);
	layout->setContentsMargins(14, 10, 10, 10);
	layout->setSpacing(12);
	m_text = new QLabel(this);
	m_text->setObjectName(QStringLiteral("noticeText"));
	m_text->setWordWrap(true);
	m_text->setTextInteractionFlags(Qt::TextSelectableByMouse);
	auto *left = new QVBoxLayout;
	left->setSpacing(8);
	left->addWidget(m_text);
	auto *input = new QHBoxLayout;
	input->setSpacing(12);
	m_edit = new QLineEdit(this);
	m_edit->setObjectName(QStringLiteral("noticeInput"));
	m_edit->setMaximumWidth(320);
	m_check = new QCheckBox(this);
	m_check->setObjectName(QStringLiteral("noticeCheck"));
	input->addWidget(m_edit);
	input->addWidget(m_check);
	input->addStretch(1);
	left->addLayout(input);
	m_edit->hide();
	m_check->hide();
	layout->addLayout(left, 1);
	m_buttons = new QHBoxLayout;
	m_buttons->setSpacing(8);
	layout->addLayout(m_buttons);
	layout->setAlignment(m_buttons, Qt::AlignTop);

	// Only while the bar shows: a hidden widget's shortcut is off.
	auto *escape = new QShortcut(QKeySequence(Qt::Key_Escape), this, nullptr, nullptr, Qt::WindowShortcut);
	connect(escape, &QShortcut::activated, this, &NoticeBar::dismiss);

	if (m_overlay && parent)
		parent->installEventFilter(this);
	hide();
}

NoticeBar *NoticeBar::of(QWidget *widget)
{
	return widget ? widget->window()->findChild<NoticeBar *>() : nullptr;
}

void NoticeBar::warn(QWidget *from, const QString &text)
{
	if (NoticeBar *bar = of(from))
		bar->ask(text, {{tr("OK"), {}, {}, true}}, true);
	else
		QMessageBox::warning(from, from ? from->window()->windowTitle() : QString(), text);
}

void NoticeBar::tell(QWidget *from, const QString &text)
{
	if (NoticeBar *bar = of(from))
		bar->ask(text, {{tr("OK"), {}, {}, true}});
	else
		QMessageBox::information(from, from ? from->window()->windowTitle() : QString(), text);
}

void NoticeBar::ask(const QString &text, const QList<Choice> &choices, bool warning)
{
	// A notice that is replaced was not answered: that is its cancel.
	if (isVisible() && m_cancel) {
		const auto cancel = std::exchange(m_cancel, {});
		cancel();
	}
	while (QLayoutItem *item = m_buttons->takeAt(0)) {
		if (item->widget())
			item->widget()->deleteLater();
		delete item;
	}
	m_cancel = {};
	if (!m_inputWanted) {
		m_edit->hide();
		m_check->hide();
	}
	m_text->setText(text);
	setProperty("warning", warning);
	style()->unpolish(this);
	style()->polish(this);

	QPushButton *first = nullptr;
	for (const Choice &choice : choices) {
		auto *button = new QPushButton(choice.text, this);
		if (!choice.role.isEmpty())
			button->setProperty("role", choice.role);
		button->setObjectName(choice.cancel ? QStringLiteral("noticeCancel") : QStringLiteral("noticeChoice"));
		m_buttons->addWidget(button);
		const auto run = choice.run;
		connect(button, &QPushButton::clicked, this, [this, run] { finish(run); });
		if (choice.cancel)
			m_cancel = run ? run : [] {};
		if (!first || choice.cancel)
			first = button;
	}
	if (m_holder)
		m_holder->show();
	show();
	place();
	raise();
	if (first)
		first->setFocus(); // the harmless choice: Enter does not remove or overwrite anything
}

void NoticeBar::askInput(const QString &text, bool password, const QString &initial, const QString &checkText,
	const QString &acceptText, std::function<void(const QString &typed, bool checked)> accept)
{
	m_edit->setEchoMode(password ? QLineEdit::Password : QLineEdit::Normal);
	m_edit->setAccessibleName(password ? tr("Password") : text);
	m_edit->setText(initial);
	m_edit->show();
	m_check->setText(checkText);
	m_check->setChecked(true);
	m_check->setVisible(!checkText.isEmpty());
	const auto run = [this, accept] { accept(m_edit->text(), m_check->isVisible() && m_check->isChecked()); };
	m_inputWanted = true;
	ask(text, {{tr("Cancel"), {}, {}, true}, {acceptText, QStringLiteral("primary"), run}});
	m_inputWanted = false;
	m_edit->disconnect(this);
	connect(m_edit, &QLineEdit::returnPressed, this, [this, run] { finish(run); });
	m_edit->setFocus();
	m_edit->selectAll();
}

void NoticeBar::dismiss()
{
	if (isVisible())
		finish(m_cancel);
}

void NoticeBar::finish(const std::function<void()> &run)
{
	const auto chosen = run; // the bar's own copy goes with the buttons
	m_cancel = {};
	hide();
	if (m_holder)
		m_holder->hide();
	if (chosen)
		chosen(); // before the field is cleared: it may read it
	m_edit->clear();
	if (!isVisible()) // the choice may have asked the next question
		if (QWidget *host = m_holder ? m_holder->parentWidget() : parentWidget())
			host->setFocus();
}

void NoticeBar::place()
{
	if (!m_overlay || !parentWidget())
		return;
	const int margin = 12;
	const int width = qMin(parentWidget()->width() - 2 * margin, 760);
	if (width <= 0)
		return;
	const int height = qMax(sizeHint().height(), layout()->totalHeightForWidth(width));
	setGeometry((parentWidget()->width() - width) / 2, margin, width, height);
}

bool NoticeBar::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == parentWidget() && event->type() == QEvent::Resize && isVisible())
		place();
	return QFrame::eventFilter(watched, event);
}
