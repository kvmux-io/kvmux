// SPDX-License-Identifier: Apache-2.0
#include "fullscreenbar.h"

#include <QApplication>
#include <QCursor>
#include <QHBoxLayout>
#include <QLabel>
#include <QLoggingCategory>
#include <QMenu>
#include <QToolButton>

Q_LOGGING_CATEGORY(lcBar, "kvmux.bar", QtWarningMsg)

FullScreenBar::FullScreenBar(const QString &title, QMenu *keysMenu, QWidget *owner)
	: QWidget(owner, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus),
	  m_owner(owner)
{
	setAttribute(Qt::WA_ShowWithoutActivating);
	setFocusPolicy(Qt::NoFocus);
	setAutoFillBackground(true);

	auto *layout = new QHBoxLayout(this);
	layout->setContentsMargins(12, 4, 6, 4);
	layout->setSpacing(8);
	auto *name = new QLabel(title, this);
	layout->addWidget(name);
	layout->addSpacing(12);

	auto *keys = new QToolButton(this);
	keys->setText(tr("Keys"));
	keys->setMenu(keysMenu);
	keys->setPopupMode(QToolButton::InstantPopup);
	keys->setFocusPolicy(Qt::NoFocus);
	keys->setAutoRaise(true);
	layout->addWidget(keys);

	auto *exit = new QToolButton(this);
	exit->setText(tr("Exit Full Screen"));
	exit->setFocusPolicy(Qt::NoFocus);
	exit->setAutoRaise(true);
	connect(exit, &QToolButton::clicked, this, &FullScreenBar::exitFullScreenRequested);
	layout->addWidget(exit);

	m_dwell.setSingleShot(true);
	m_dwell.setInterval(350);
	connect(&m_dwell, &QTimer::timeout, this, &FullScreenBar::reveal);
	m_hide.setInterval(250);
	connect(&m_hide, &QTimer::timeout, this, &FullScreenBar::checkHide);
}

void FullScreenBar::setEdge(Qt::Edge edge)
{
	m_edge = edge;
	if (isVisible())
		reveal();
}

bool FullScreenBar::pointerOnEdge(const QPointF &position) const
{
	// Anywhere along the edge: people look for the way out in a corner as often as in the middle.
	// The bar itself is small and centred, so it covers little of what the device shows there.
	const int reach = 3; // pixels from the edge
	const QRectF area = m_owner->rect();
	switch (m_edge) {
	case Qt::TopEdge: return position.y() <= area.top() + reach;
	case Qt::BottomEdge: return position.y() >= area.bottom() - reach;
	case Qt::LeftEdge: return position.x() <= area.left() + reach;
	case Qt::RightEdge: return position.x() >= area.right() - reach;
	}
	return false;
}

void FullScreenBar::pointerAt(const QPointF &position)
{
	qCDebug(lcBar) << "pointer" << position << "owner" << m_owner->rect() << "on edge" << pointerOnEdge(position) << "visible" << isVisible();
	if (isVisible())
		return;
	if (!pointerOnEdge(position))
		m_dwell.stop();
	else if (!m_dwell.isActive())
		m_dwell.start();
}

void FullScreenBar::reveal()
{
	adjustSize();
	const QRect screen(m_owner->mapToGlobal(QPoint(0, 0)), m_owner->size());
	QPoint corner;
	switch (m_edge) {
	case Qt::TopEdge: corner = QPoint(screen.center().x() - width() / 2, screen.top()); break;
	case Qt::BottomEdge: corner = QPoint(screen.center().x() - width() / 2, screen.bottom() - height() + 1); break;
	case Qt::LeftEdge: corner = QPoint(screen.left(), screen.center().y() - height() / 2); break;
	case Qt::RightEdge: corner = QPoint(screen.right() - width() + 1, screen.center().y() - height() / 2); break;
	}
	qCDebug(lcBar) << "reveal at" << corner << size();
	move(corner);
	show();
	raise();
	m_idleTicks = 0;
	m_hide.start();
}

void FullScreenBar::checkHide()
{
	// Stay while the pointer is on the bar, in a menu opened from it, or still on the edge that
	// called it (the bar is centred; the pointer may be far along the edge). After that, linger:
	// the pointer needs time to travel to the bar.
	const QPoint pointer = QCursor::pos();
	if (geometry().adjusted(-8, -8, 8, 8).contains(pointer) || QApplication::activePopupWidget()
		|| pointerOnEdge(m_owner->mapFromGlobal(pointer))) {
		m_idleTicks = 0;
		return;
	}
	if (++m_idleTicks >= 6) // 1.5 s
		dismiss();
}

void FullScreenBar::dismiss()
{
	m_dwell.stop();
	m_hide.stop();
	hide();
}
