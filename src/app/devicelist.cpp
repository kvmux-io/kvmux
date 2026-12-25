// SPDX-License-Identifier: Apache-2.0
#include "devicelist.h"

#include "devicedelegate.h"
#include "theme.h"

#include <QApplication>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>

void DeviceList::mousePressEvent(QMouseEvent *event)
{
	m_pressed = nullptr;
	if (event->button() == Qt::LeftButton) {
		QListWidgetItem *item = itemAt(event->position().toPoint());
		if (item && isMovable(row(item))
			&& !DeviceDelegate::menuRect(visualItemRect(item), m_grid).contains(event->position().toPoint())) {
			m_pressed = item;
			m_pressedAt = event->position().toPoint();
		}
	}
	QListWidget::mousePressEvent(event);
}

void DeviceList::mouseMoveEvent(QMouseEvent *event)
{
	const QPoint at = event->position().toPoint();
	if (!m_moving) {
		if (!m_movable || !m_pressed || !(event->buttons() & Qt::LeftButton) || count() < 2
			|| (at - m_pressedAt).manhattanLength() < QApplication::startDragDistance()) {
			QListWidget::mouseMoveEvent(event);
			return;
		}
		begin();
	}
	// Past the top or the bottom, the list follows.
	if (at.y() < 0)
		verticalScrollBar()->setValue(verticalScrollBar()->value() - 12);
	else if (at.y() > viewport()->height())
		verticalScrollBar()->setValue(verticalScrollBar()->value() + 12);
	m_place = placeAt(at);
	if (m_card)
		m_card->move(m_card->parentWidget()->mapFromGlobal(event->globalPosition().toPoint()) - m_hotSpot);
	viewport()->update();
}

void DeviceList::mouseReleaseEvent(QMouseEvent *event)
{
	if (m_moving) {
		end(event->button() == Qt::LeftButton);
		return;
	}
	m_pressed = nullptr;
	QListWidget::mouseReleaseEvent(event);
}

void DeviceList::keyPressEvent(QKeyEvent *event)
{
	if (m_moving && event->key() == Qt::Key_Escape) {
		end(false);
		return;
	}
	QListWidget::keyPressEvent(event);
}

void DeviceList::setGrid(bool grid)
{
	m_grid = grid;
	setProperty("grid", grid); // DeviceDelegate paints tiles
	setViewMode(grid ? QListView::IconMode : QListView::ListMode);
	if (grid) {
		setMovement(QListView::Static);
		setResizeMode(QListView::Adjust);
		setWrapping(true);
		setDragEnabled(false);
	}
	setSpacing(0);
	scheduleDelayedItemsLayout();
}

// The place a pointer there means. Rows: before the first row whose middle is below it. Tiles:
// before the first tile that is in a later line, or in the pointer's line with its middle to
// the right.
bool DeviceList::isMovable(int row) const
{
	const QListWidgetItem *it = item(row);
	return it && !it->data(DeviceDelegate::IdRole).toString().isEmpty() && !it->data(DeviceDelegate::FoundRole).toBool();
}

int DeviceList::placeAt(const QPoint &at) const
{
	// A row stays among its neighbours: within its heading's devices in a grouped list, and
	// before the devices that are not saved ones.
	int first = row(m_pressed), last = first;
	while (isMovable(first - 1))
		--first;
	while (isMovable(last + 1))
		++last;
	int place = 0;
	for (; place < count(); ++place) {
		const QRect tile = visualItemRect(item(place));
		if (!m_grid) {
			if (tile.center().y() >= at.y())
				break;
		} else if (at.y() < tile.top() || (at.y() <= tile.bottom() && at.x() < tile.center().x())) {
			break;
		}
	}
	return qBound(first, place, last + 1);
}

void DeviceList::begin()
{
	m_moving = true;
	setProperty("moving", true); // the rows show no hover meanwhile: see DeviceDelegate
	setCurrentItem(m_pressed);
	viewport()->setCursor(Qt::ClosedHandCursor);

	// The card that follows the pointer: the device's mark and name.
	const Theme::Colours &c = Theme::instance()->colours();
	const qreal ratio = devicePixelRatioF();
	QFont font = this->font();
	font.setWeight(QFont::DemiBold);
	const QString name = QFontMetrics(font).elidedText(m_pressed->data(DeviceDelegate::NameRole).toString(), Qt::ElideRight, 180);
	const QSize size(46 + QFontMetrics(font).horizontalAdvance(name) + 16, 40);
	QPixmap picture(size * ratio);
	picture.setDevicePixelRatio(ratio);
	picture.fill(Qt::transparent);
	{
		QPainter painter(&picture);
		painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
		painter.setPen(QPen(c.accent, 1.5));
		painter.setBrush(c.raised);
		painter.drawRoundedRect(QRectF(QPointF(1, 1), QSizeF(size.width() - 2, size.height() - 2)), 8, 8);
		DeviceDelegate::paintKind(&painter, QRectF(10, 8, 24, 24), m_pressed->data(DeviceDelegate::TypeRole).toString(), c);
		painter.setFont(font);
		painter.setPen(c.text);
		painter.drawText(QRectF(44, 0, size.width() - 52, size.height()), Qt::AlignLeft | Qt::AlignVCenter, name);
	}
	m_card = new QLabel(window());
	m_card->setAttribute(Qt::WA_TransparentForMouseEvents);
	m_card->setPixmap(picture);
	m_card->resize(size);
	m_hotSpot = QPoint(18, size.height() / 2);
	m_card->move(window()->mapFromGlobal(QCursor::pos()) - m_hotSpot);
	m_card->show();
	m_card->raise();
}

void DeviceList::end(bool drop)
{
	QListWidgetItem *moved = m_pressed;
	const int place = m_place;
	m_moving = false;
	m_pressed = nullptr;
	m_place = -1;
	setProperty("moving", false);
	viewport()->unsetCursor();
	delete m_card;
	viewport()->update();
	if (!drop || !moved || place < 0)
		return;
	const int from = row(moved);
	const int to = place > from ? place - 1 : place; // its own row is gone by then
	if (from < 0 || to == from)
		return;
	insertItem(to, takeItem(from));
	setCurrentRow(to);
	emit orderChanged();
}

void DeviceList::paintEvent(QPaintEvent *event)
{
	QListWidget::paintEvent(event);
	if (!m_moving || m_place < 0 || count() == 0)
		return;
	QPainter painter(viewport());
	painter.setRenderHint(QPainter::Antialiasing);
	painter.setPen(QPen(Theme::instance()->colours().accent, 3, Qt::SolidLine, Qt::RoundCap));
	// After the last row it can go behind: the next one is a heading, or none.
	const bool after = m_place > 0 && !isMovable(m_place);
	if (m_grid) {
		// A line at the side of the tile it would go before, or after the last one.
		const QRect tile = visualItemRect(item(after ? m_place - 1 : m_place));
		const int x = qBound(2, after ? tile.right() + 1 : tile.left(), viewport()->width() - 2);
		painter.drawLine(QPointF(x, tile.top() + 12), QPointF(x, tile.bottom() - 12));
		return;
	}
	// A line in the gap where the row would go.
	const int gap = spacing();
	const int y = after ? visualItemRect(item(m_place - 1)).bottom() + 1 + gap : visualItemRect(item(m_place)).top() - gap;
	const int line = qBound(2, y, viewport()->height() - 2);
	painter.drawLine(QPointF(10, line), QPointF(viewport()->width() - 10, line));
}
