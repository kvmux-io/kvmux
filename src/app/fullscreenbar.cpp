// SPDX-License-Identifier: Apache-2.0
#include "fullscreenbar.h"

#include "theme.h"

#include <QApplication>
#include <QCursor>
#include <QBoxLayout>
#include <QLabel>
#include <QLoggingCategory>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QToolButton>

Q_LOGGING_CATEGORY(lcBar, "kvmux.bar", QtWarningMsg)

namespace {

// A small line drawing for each item of the bar, in a square of 16 units.
QIcon barIcon(const QString &name, const QColor &colour, qreal ratio)
{
	QPixmap picture(QSize(16, 16) * ratio);
	picture.setDevicePixelRatio(ratio);
	picture.fill(Qt::transparent);
	QPainter painter(&picture);
	painter.setRenderHint(QPainter::Antialiasing);
	painter.setPen(QPen(colour, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
	painter.setBrush(Qt::NoBrush);
	if (name == QLatin1String("sessionMenu")) { // a screen on its foot
		painter.drawRoundedRect(QRectF(1.5, 2.5, 13, 8.5), 1.4, 1.4);
		painter.drawLine(QPointF(8, 11), QPointF(8, 13.5));
		painter.drawLine(QPointF(5, 13.5), QPointF(11, 13.5));
	} else if (name == QLatin1String("actionsMenu")) { // a bolt
		QPainterPath bolt;
		bolt.moveTo(9.2, 1.5);
		bolt.lineTo(3.8, 9);
		bolt.lineTo(7.6, 9);
		bolt.lineTo(6.6, 14.5);
		bolt.lineTo(12.2, 6.8);
		bolt.lineTo(8.4, 6.8);
		bolt.closeSubpath();
		painter.drawPath(bolt);
	} else if (name == QLatin1String("viewMenu")) { // an eye
		QPainterPath eye;
		eye.moveTo(1.5, 8);
		eye.quadTo(8, 1.5, 14.5, 8);
		eye.quadTo(8, 14.5, 1.5, 8);
		painter.drawPath(eye);
		painter.setBrush(colour);
		painter.drawEllipse(QPointF(8, 8), 1.6, 1.6);
	} else if (name == QLatin1String("keysMenu")) { // a keyboard
		painter.drawRoundedRect(QRectF(1.5, 3.5, 13, 9), 1.6, 1.6);
		painter.setPen(QPen(colour, 1.5, Qt::SolidLine, Qt::RoundCap));
		for (qreal x : {4.2, 6.7, 9.3, 11.8})
			painter.drawPoint(QPointF(x, 6.6));
		painter.drawLine(QPointF(5.2, 9.7), QPointF(10.8, 9.7));
	} else if (name == QLatin1String("pane")) { // a window with its side panel
		painter.drawRoundedRect(QRectF(1.5, 2.5, 13, 11), 1.6, 1.6);
		painter.setBrush(colour);
		painter.setPen(Qt::NoPen);
		painter.drawRoundedRect(QRectF(9.6, 4.2, 3.4, 7.6), 0.8, 0.8);
	} else { // leave full screen: two arrows that point inward
		const auto arrow = [&painter](QPointF tip, qreal sign) {
			painter.drawLine(tip, tip + QPointF(sign * 4.2, -sign * 4.2));
			painter.drawLine(tip, tip + QPointF(sign * 3.4, 0));
			painter.drawLine(tip, tip + QPointF(0, -sign * 3.4));
		};
		arrow(QPointF(9.4, 6.6), 1);
		arrow(QPointF(6.6, 9.4), -1);
	}
	return QIcon(picture);
}

} // namespace

FullScreenBar::FullScreenBar(const QString &title, const QList<QMenu *> &menus, QWidget *owner, bool withPane)
	: QWidget(owner, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus),
	  m_owner(owner)
{
	setAttribute(Qt::WA_ShowWithoutActivating);
	setFocusPolicy(Qt::NoFocus);
	setAttribute(Qt::WA_TranslucentBackground); // the corners away from the edge are round

	m_layout = new QBoxLayout(QBoxLayout::LeftToRight, this);
	m_name = new QLabel(title, this);
	m_name->setObjectName(QStringLiteral("barName"));
	m_layout->addWidget(m_name);

	const auto button = [this](const QString &text, const QString &icon) {
		auto *made = new QToolButton(this);
		made->setText(text);
		made->setProperty("barIcon", icon);
		made->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
		made->setIconSize(QSize(16, 16));
		made->setFocusPolicy(Qt::NoFocus);
		made->setAutoRaise(true);
		made->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed); // in a column, as wide as the widest
		m_layout->addWidget(made);
		m_buttons.append(made);
		return made;
	};
	// Everything the menu bar has: full screen takes nothing away.
	for (QMenu *menu : menus) {
		QToolButton *made = button(menu->title(), menu->objectName());
		connect(made, &QToolButton::clicked, this, [this, made, menu] { showMenu(made, menu); });
	}
	if (withPane) {
		QToolButton *pane = button(tr("Panel"), QStringLiteral("pane"));
		pane->setObjectName(QStringLiteral("barPane"));
		pane->setToolTip(tr("Virtual media, stream settings, recording"));
		connect(pane, &QToolButton::clicked, this, &FullScreenBar::paneRequested);
	}
	QToolButton *exit = button(tr("Exit Full Screen"), QStringLiteral("exit"));
	exit->setObjectName(QStringLiteral("barExit"));
	connect(exit, &QToolButton::clicked, this, &FullScreenBar::exitFullScreenRequested);

	connect(Theme::instance(), &Theme::changed, this, &FullScreenBar::paintIcons);
	paintIcons();
	setEdge(m_edge);

	m_dwell.setSingleShot(true);
	m_dwell.setInterval(350);
	connect(&m_dwell, &QTimer::timeout, this, &FullScreenBar::reveal);
	m_hide.setInterval(250);
	connect(&m_hide, &QTimer::timeout, this, &FullScreenBar::checkHide);
}

void FullScreenBar::paintIcons()
{
	const QColor colour = Theme::instance()->colours().secondary;
	for (QToolButton *button : std::as_const(m_buttons))
		button->setIcon(barIcon(button->property("barIcon").toString(), colour, devicePixelRatioF()));
}

// The bar grows out of the screen's edge: square where it touches the edge, round elsewhere.
void FullScreenBar::paintEvent(QPaintEvent *)
{
	const Theme::Colours colours = Theme::instance()->colours();
	const qreal radius = 10;
	// Push the side on the edge out of the window, and its corners and border go with it.
	QRectF shape = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
	switch (m_edge) {
	case Qt::TopEdge: shape.setTop(shape.top() - radius - 1); break;
	case Qt::BottomEdge: shape.setBottom(shape.bottom() + radius + 1); break;
	case Qt::LeftEdge: shape.setLeft(shape.left() - radius - 1); break;
	case Qt::RightEdge: shape.setRight(shape.right() + radius + 1); break;
	}
	QPainter painter(this);
	painter.setRenderHint(QPainter::Antialiasing);
	painter.setPen(QPen(colours.border, 1));
	painter.setBrush(colours.surface);
	painter.drawRoundedRect(shape, radius, radius);
}

// A menu opens away from the screen's edge: below a bar at the top, beside a bar at a side.
void FullScreenBar::showMenu(QToolButton *button, QMenu *menu)
{
	const QSize size = menu->sizeHint();
	const QRect place(button->mapToGlobal(QPoint(0, 0)), button->size());
	QPoint corner;
	switch (m_edge) {
	case Qt::TopEdge: corner = place.bottomLeft() + QPoint(0, 2); break;
	case Qt::BottomEdge: corner = place.topLeft() - QPoint(0, size.height() + 2); break;
	case Qt::LeftEdge: corner = place.topRight() + QPoint(6, 0); break;
	case Qt::RightEdge: corner = place.topLeft() - QPoint(size.width() + 6, 0); break;
	}
	menu->popup(corner);
}

void FullScreenBar::setEdge(Qt::Edge edge)
{
	m_edge = edge;
	// A row along the top or bottom, a column down a side.
	const bool column = edge == Qt::LeftEdge || edge == Qt::RightEdge;
	m_layout->setDirection(column ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
	m_layout->setContentsMargins(column ? 6 : 12, column ? 8 : 4, 6, column ? 8 : 4);
	m_layout->setSpacing(column ? 2 : 4);
	m_name->setContentsMargins(column ? 8 : 0, 0, column ? 8 : 10, column ? 6 : 0);
	for (QToolButton *button : std::as_const(m_buttons))
		button->setProperty("column", column);
	update();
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
