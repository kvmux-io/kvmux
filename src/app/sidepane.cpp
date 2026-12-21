// SPDX-License-Identifier: Apache-2.0
#include "sidepane.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QPropertyAnimation>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>

SidePane::SidePane(QWidget *over) : QFrame(over)
{
	setObjectName(QStringLiteral("sidePane"));
	setAutoFillBackground(true);
	setCursor(Qt::ArrowCursor);
	setAttribute(Qt::WA_NoMousePropagation); // a click beside a button is not a click on the device
	setFocusPolicy(Qt::ClickFocus);
	over->installEventFilter(this);

	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);
	auto *top = new QHBoxLayout;
	top->setContentsMargins(8, 6, 6, 0);
	m_tabs = new QTabBar(this);
	m_tabs->setObjectName(QStringLiteral("paneTabs"));
	m_tabs->setDrawBase(false);
	m_tabs->setExpanding(false);
	m_tabs->setUsesScrollButtons(true);
	m_tabs->setFocusPolicy(Qt::TabFocus);
	auto *shut = new QToolButton(this);
	shut->setObjectName(QStringLiteral("paneClose"));
	shut->setText(QStringLiteral("\u2715"));
	shut->setAccessibleName(tr("Close the pane"));
	shut->setToolTip(tr("Close (Esc)"));
	shut->setAutoRaise(true);
	shut->setFocusPolicy(Qt::NoFocus);
	top->addWidget(m_tabs, 1);
	top->addWidget(shut);
	layout->addLayout(top);
	m_stack = new QStackedWidget(this);
	layout->addWidget(m_stack, 1);
	connect(m_tabs, &QTabBar::currentChanged, m_stack, &QStackedWidget::setCurrentIndex);
	connect(shut, &QToolButton::clicked, this, &SidePane::close);

	m_slide = new QPropertyAnimation(this, "pos", this);
	m_slide->setDuration(140);
	m_slide->setEasingCurve(QEasingCurve::OutCubic);
	connect(m_slide, &QPropertyAnimation::finished, this, [this] {
		if (!m_open)
			hide();
	});
	hide();
}

void SidePane::addSection(const QString &id, const QString &title, QWidget *content)
{
	// Each section scrolls by itself when the window is low.
	auto *scroll = new QScrollArea(m_stack);
	scroll->setObjectName(QStringLiteral("paneScroll"));
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	content->setObjectName(QStringLiteral("paneContent"));
	scroll->setWidget(content);
	m_ids.append(id);
	m_stack->addWidget(scroll);
	m_tabs->addTab(title);
}

int SidePane::paneWidth() const
{
	const int room = parentWidget() ? parentWidget()->width() : 420;
	return qMax(260, qMin(420, room - 40));
}

void SidePane::place()
{
	if (!parentWidget() || !isVisible())
		return;
	m_slide->stop();
	const int width = paneWidth();
	setGeometry(m_open ? parentWidget()->width() - width : parentWidget()->width(), 0, width, parentWidget()->height());
}

void SidePane::open(const QString &id)
{
	if (const int index = int(m_ids.indexOf(id)); index >= 0)
		m_tabs->setCurrentIndex(index);
	if (m_ids.isEmpty() || !parentWidget())
		return;
	const int width = paneWidth();
	const QPoint shown(parentWidget()->width() - width, 0);
	if (!m_open) {
		m_open = true;
		setGeometry(parentWidget()->width(), 0, width, parentWidget()->height());
		show();
		raise();
		m_slide->stop();
		m_slide->setStartValue(pos());
		m_slide->setEndValue(shown);
		m_slide->start();
	}
	setFocus();
}

void SidePane::close()
{
	if (!m_open)
		return;
	m_open = false;
	m_slide->stop();
	m_slide->setStartValue(pos());
	m_slide->setEndValue(QPoint(parentWidget()->width(), 0));
	m_slide->start();
	emit closed();
}

void SidePane::toggle()
{
	if (m_open)
		close();
	else
		open();
}

// A press on the picture beside the open pane closes the pane, as with a menu. Neither the
// press nor its release goes on to the picture, which would send them to the device.
bool SidePane::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == parentWidget()) {
		if (m_open && (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick)) {
			m_swallowRelease = true;
			close();
			return true;
		}
		if (m_swallowRelease && event->type() == QEvent::MouseButtonRelease) {
			m_swallowRelease = false;
			return true;
		}
	}
	return QFrame::eventFilter(watched, event);
}

// Keys end here: the picture behind would send them to the device.
void SidePane::keyPressEvent(QKeyEvent *event)
{
	if (event->key() == Qt::Key_Escape)
		close();
	event->accept();
}

void SidePane::keyReleaseEvent(QKeyEvent *event)
{
	event->accept();
}

// The picture this lies on keeps Tab for the device; in here it moves between the fields.
bool SidePane::focusNextPrevChild(bool next)
{
	QWidget *from = focusWidget() ? focusWidget() : this;
	QWidget *widget = from;
	for (int step = 0; step < 500; ++step) {
		widget = next ? widget->nextInFocusChain() : widget->previousInFocusChain();
		if (!widget || widget == from)
			break;
		if (isAncestorOf(widget) && widget->isVisibleTo(this) && widget->isEnabled() && (widget->focusPolicy() & Qt::TabFocus)) {
			widget->setFocus(next ? Qt::TabFocusReason : Qt::BacktabFocusReason);
			return true;
		}
	}
	return true;
}

void SidePane::wheelEvent(QWheelEvent *event)
{
	event->accept();
}
