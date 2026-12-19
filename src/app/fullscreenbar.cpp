#include "fullscreenbar.h"

#include <QApplication>
#include <QCursor>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QToolButton>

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
	m_hide.setInterval(400);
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
	const int reach = 2; // pixels from the edge
	// Only the middle third: corners belong to the remote screen's own menus and buttons.
	const QRectF area = m_owner->rect();
	const bool horizontal = m_edge == Qt::TopEdge || m_edge == Qt::BottomEdge;
	const double along = horizontal ? (position.x() - area.left()) / area.width() : (position.y() - area.top()) / area.height();
	if (along < 1.0 / 3 || along > 2.0 / 3)
		return false;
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
	move(corner);
	show();
	raise();
	m_hide.start();
}

void FullScreenBar::checkHide()
{
	// Stay while the pointer is on the bar, or in a menu opened from it.
	if (geometry().adjusted(-8, -8, 8, 8).contains(QCursor::pos()) || QApplication::activePopupWidget())
		return;
	dismiss();
}

void FullScreenBar::dismiss()
{
	m_dwell.stop();
	m_hide.stop();
	hide();
}
