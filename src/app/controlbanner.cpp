// SPDX-License-Identifier: Apache-2.0
#include "controlbanner.h"

#include <QApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>

ControlBanner::ControlBanner(QWidget *parent) : QFrame(parent)
{
	setObjectName(QStringLiteral("controlBanner"));
	setAutoFillBackground(true);
	setFocusPolicy(Qt::NoFocus);
	setCursor(Qt::ArrowCursor);

	auto *layout = new QHBoxLayout(this);
	m_text = new QLabel(this);
	m_text->setObjectName(QStringLiteral("controlBannerText"));
	layout->addWidget(m_text);
	m_button = new QPushButton(this);
	m_button->setObjectName(QStringLiteral("controlBannerButton"));
	m_button->setFocusPolicy(Qt::NoFocus); // the keys stay with the picture
	m_button->setCursor(Qt::PointingHandCursor);
	layout->addWidget(m_button);
	connect(m_button, &QPushButton::clicked, this, [this] {
		if (m_state == State::AgentHasControl)
			emit takeControlRequested();
		else
			emit giveControlRequested();
	});
	hide();
}

void ControlBanner::setState(State state)
{
	m_state = state;
	if (state == State::Hidden) {
		hide();
		return;
	}
	const bool large = state == State::AgentHasControl;
	m_text->setText(large ? tr("An agent is using this device. You are watching.") : tr("You have control. The agent waits."));
	m_button->setText(large ? tr("Take Control") : tr("Give Control Back"));
	layout()->setContentsMargins(large ? 22 : 12, large ? 16 : 6, large ? 16 : 6, large ? 16 : 6);
	layout()->setSpacing(large ? 20 : 10);
	const double base = QApplication::font().pointSizeF(); // each system has its own text size
	// Its own colours: it lies on someone else's screen and must read on any of them.
	setStyleSheet(QStringLiteral(
		"#controlBanner { background: rgba(20, 22, 28, 235); border: 1px solid rgba(255, 255, 255, 60); border-radius: %1px; }"
		"#controlBannerText { color: white; font-size: %2pt; }"
		"#controlBannerButton { color: white; background: %3; border: none; border-radius: %4px; padding: %5; font-size: %6pt; font-weight: 600; }"
		"#controlBannerButton:hover { background: %7; }")
			.arg(large ? 14 : 8).arg(base * (large ? 1.25 : 1.0), 0, 'f', 1)
			.arg(large ? QStringLiteral("#d9363e") : QStringLiteral("#3a6ea5"))
			.arg(large ? 10 : 6).arg(large ? QStringLiteral("14px 28px") : QStringLiteral("4px 12px")).arg(base * (large ? 1.55 : 1.0), 0, 'f', 1)
			.arg(large ? QStringLiteral("#ef4a52") : QStringLiteral("#4a82bd")));
	show();
	raise();
	place();
}

void ControlBanner::place()
{
	if (m_state == State::Hidden || !parentWidget())
		return;
	adjustSize();
	const int top = m_state == State::AgentHasControl ? qMax(24, parentWidget()->height() / 10) : 10;
	move((parentWidget()->width() - width()) / 2, top);
}
