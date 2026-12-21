// SPDX-License-Identifier: Apache-2.0
#include "editpage.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include "noticebar.h"
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>

EditPage::EditPage(const QString &title, const QString &backText, const QString &saveText, QWidget *parent) : QWidget(parent)
{
	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(18, 16, 18, 8);
	layout->setSpacing(12);

	auto *top = new QHBoxLayout;
	top->setSpacing(4);
	// Only an arrow, so that the heading stays where the list's heading is.
	auto *back = new QToolButton(this);
	back->setObjectName(QStringLiteral("pageBack"));
	back->setText(QStringLiteral("\u2039"));
	back->setAccessibleName(tr("Back to %1").arg(backText));
	back->setToolTip(tr("Back to %1").arg(backText));
	back->setAutoRaise(true);
	back->setFixedSize(26, 30);
	back->setFocusPolicy(Qt::TabFocus);
	auto *heading = new QLabel(title, this);
	heading->setObjectName(QStringLiteral("title"));
	QFont font = heading->font();
	font.setPointSizeF(font.pointSizeF() * 1.7);
	heading->setFont(font);
	m_save = new QPushButton(saveText, this);
	m_save->setObjectName(QStringLiteral("pageSave"));
	m_save->setProperty("role", QStringLiteral("primary"));
	m_save->setAutoDefault(false);
	top->addWidget(back, 0, Qt::AlignVCenter);
	top->addWidget(heading, 1, Qt::AlignVCenter);
	top->addWidget(m_save, 0, Qt::AlignVCenter);
	layout->addLayout(top);

	auto *scroll = new QScrollArea(this);
	scroll->setObjectName(QStringLiteral("pageScroll"));
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	auto *content = new QWidget(scroll);
	content->setObjectName(QStringLiteral("pageContent"));
	m_body = new QVBoxLayout(content);
	m_body->setContentsMargins(0, 0, 8, 0);
	m_body->setSpacing(12);
	scroll->setWidget(content);
	layout->addWidget(scroll, 1);

	connect(back, &QToolButton::clicked, this, &EditPage::goBack);
	connect(m_save, &QPushButton::clicked, this, [this] { save(); });
}

void EditPage::goBack()
{
	if (!isChanged()) {
		emit closed();
		return;
	}
	if (NoticeBar *bar = NoticeBar::of(this)) {
		const QPointer<EditPage> page(this);
		bar->ask(tr("Keep what you changed?"), {
			{tr("Cancel"), {}, {}, true},
			{tr("Discard"), QStringLiteral("danger"), [page] { if (page) emit page->closed(); }},
			{tr("Save"), QStringLiteral("primary"), [page] { if (page) page->save(); }},
		});
		return;
	}
	QMessageBox box(QMessageBox::Question, window()->windowTitle(), tr("Keep what you changed?"),
		QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, this);
	box.setDefaultButton(QMessageBox::Save);
	switch (box.exec()) {
	case QMessageBox::Save: save(); break;
	case QMessageBox::Discard: emit closed(); break;
	default: break;
	}
}

void EditPage::keyPressEvent(QKeyEvent *event)
{
	if (event->key() == Qt::Key_Escape) {
		goBack();
		return;
	}
	// Enter in a one-line field keeps the page, as the default button of a dialog would.
	if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
		save();
		return;
	}
	QWidget::keyPressEvent(event);
}
