// SPDX-License-Identifier: Apache-2.0
#include "devicedelegate.h"

#include "theme.h"

#include <QPainter>
#include <QPainterPath>

namespace {

// A small line drawing for each kind of device, in a square of 24 units. No maker's marks:
// what the thing is, not whose.
void paintKind(QPainter *painter, const QRectF &square, const QString &driver, const QColor &colour)
{
	painter->save();
	painter->translate(square.topLeft());
	painter->scale(square.width() / 24.0, square.height() / 24.0);
	painter->setPen(QPen(colour, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
	painter->setBrush(Qt::NoBrush);
	const auto screen = [painter] {
		painter->drawRoundedRect(QRectF(3, 4, 18, 12.5), 1.8, 1.8);
		painter->drawLine(QPointF(12, 16.5), QPointF(12, 19.5));
		painter->drawLine(QPointF(8, 20), QPointF(16, 20));
	};
	if (driver == QLatin1String("glkvm")) {
		// A KVM unit: a small box with its lights, and the two cables that leave it.
		painter->drawRoundedRect(QRectF(3, 6.5, 18, 8.5), 2, 2);
		painter->setBrush(colour);
		painter->setPen(Qt::NoPen);
		for (qreal x : {7.0, 10.5})
			painter->drawEllipse(QPointF(x, 10.75), 1.1, 1.1);
		painter->setPen(QPen(colour, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		painter->drawLine(QPointF(14.5, 10.75), QPointF(17.5, 10.75));
		painter->drawLine(QPointF(8, 15), QPointF(8, 19.5));
		painter->drawLine(QPointF(16, 15), QPointF(16, 19.5));
	} else if (driver == QLatin1String("proxmox")) {
		// A server with guests: three slabs, a light on each.
		for (qreal y : {3.5, 9.75, 16.0}) {
			painter->setBrush(Qt::NoBrush);
			painter->drawRoundedRect(QRectF(3.5, y, 17, 4.5), 1.4, 1.4);
			painter->setBrush(colour);
			painter->drawEllipse(QPointF(7, y + 2.25), 0.6, 0.6);
		}
	} else if (driver == QLatin1String("rdp")) {
		// A screen with a desktop's four panes.
		screen();
		painter->setBrush(colour);
		painter->setPen(Qt::NoPen);
		for (qreal x : {8.4, 12.5}) {
			for (qreal y : {6.7, 10.6})
				painter->drawRect(QRectF(x, y, 3.1, 2.9));
		}
	} else {
		// A screen with a pointer on it: somebody else's desktop.
		screen();
		QPainterPath pointer;
		pointer.moveTo(9.5, 6.5);
		pointer.lineTo(9.5, 13.5);
		pointer.lineTo(11.4, 11.8);
		pointer.lineTo(12.7, 14.3);
		pointer.lineTo(13.9, 13.7);
		pointer.lineTo(12.7, 11.3);
		pointer.lineTo(15, 11.3);
		pointer.closeSubpath();
		painter->setBrush(colour);
		painter->setPen(Qt::NoPen);
		painter->drawPath(pointer);
	}
	painter->restore();
}

} // namespace

QRect DeviceDelegate::menuRect(const QRect &row)
{
	return QRect(row.right() - 2 - 34, row.top() + 3, 34, row.height() - 6);
}

void DeviceDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
	const Theme::Colours &c = Theme::instance()->colours();
	const State state = State(index.data(StateRole).toInt());
	const QRectF card = QRectF(option.rect).adjusted(2, 3, -2, -3);

	painter->save();
	painter->setRenderHint(QPainter::Antialiasing);

	if (state == Hint) {
		painter->setPen(c.secondary);
		painter->drawText(card, Qt::AlignCenter | Qt::TextWordWrap, index.data(Qt::DisplayRole).toString());
		painter->restore();
		return;
	}

	const bool selected = option.state & QStyle::State_Selected;
	const bool hovered = option.state & QStyle::State_MouseOver;
	painter->setPen(QPen(selected ? c.accent : c.border, selected ? 1.5 : 1));
	painter->setBrush(hovered || selected ? c.raised : c.surface);
	painter->drawRoundedRect(card, 10, 10);

	QColor dot = c.faint;
	switch (state) {
	case Connecting: dot = c.warning; break;
	case Connected: dot = c.ok; break;
	case Failed: dot = c.danger; break;
	case Agent: dot = c.agent; break;
	default: break;
	}
	// On the left what kind of device it is, with its state as a dot at the corner.
	const QRectF kind(card.left() + 14, card.center().y() - 14, 28, 28);
	paintKind(painter, kind, index.data(TypeRole).toString(), c.secondary);
	painter->setPen(QPen(hovered || selected ? c.raised : c.surface, 2));
	painter->setBrush(dot);
	painter->drawEllipse(QPointF(kind.right() - 1, kind.bottom() - 2), 5, 5);

	// On the far right the three dots of the row's menu.
	const QRectF menu = QRectF(menuRect(option.rect));
	painter->setPen(Qt::NoPen);
	painter->setBrush(hovered || selected ? c.secondary : c.faint);
	for (int step = -1; step <= 1; ++step)
		painter->drawEllipse(QPointF(menu.center().x(), menu.center().y() + step * 6.0), 1.7, 1.7);

	QRectF text = card.adjusted(56, 9, -(menu.width() + 4), -9);
	// Before them, the screen of a device that is open.
	if (const QImage thumb = index.data(ThumbRole).value<QImage>(); !thumb.isNull()) {
		const qreal height = card.height() - 16;
		const QRectF frame(menu.left() - 2 - height * 16 / 9, card.top() + 8, height * 16 / 9, height);
		QSizeF fitted = QSizeF(thumb.size()).scaled(frame.size(), Qt::KeepAspectRatio);
		const QRectF picture(frame.center().x() - fitted.width() / 2, frame.center().y() - fitted.height() / 2, fitted.width(), fitted.height());
		QPainterPath clip;
		clip.addRoundedRect(picture, 5, 5);
		painter->save();
		painter->setClipPath(clip);
		painter->setRenderHint(QPainter::SmoothPixmapTransform);
		painter->drawImage(picture, thumb);
		painter->restore();
		painter->setPen(QPen(c.border, 1));
		painter->setBrush(Qt::NoBrush);
		painter->drawRoundedRect(picture, 5, 5);
		text.setRight(frame.left() - 12);
	}
	QFont nameFont = option.font;
	nameFont.setPointSizeF(option.font.pointSizeF() + 1.5);
	nameFont.setWeight(QFont::DemiBold);
	QFont small = option.font;
	small.setPointSizeF(option.font.pointSizeF() - 0.5);

	// On the right: what it is doing, in the colour of its dot.
	const QString stateText = index.data(StateTextRole).toString();
	painter->setFont(small);
	const qreal stateWidth = stateText.isEmpty() ? 0 : qMin(text.width() * 0.55, painter->fontMetrics().horizontalAdvance(stateText) + 12.0);
	if (!stateText.isEmpty()) {
		painter->setPen(state == Idle ? c.secondary : dot);
		painter->drawText(QRectF(text.right() - stateWidth, text.top(), stateWidth, text.height()), Qt::AlignRight | Qt::AlignVCenter,
			painter->fontMetrics().elidedText(stateText, Qt::ElideRight, int(stateWidth)));
	}

	const QRectF left = text.adjusted(0, 0, -stateWidth, 0);
	painter->setFont(nameFont);
	painter->setPen(c.text);
	painter->drawText(QRectF(left.left(), left.top(), left.width(), left.height() / 2), Qt::AlignLeft | Qt::AlignVCenter,
		painter->fontMetrics().elidedText(index.data(NameRole).toString(), Qt::ElideRight, int(left.width())));
	painter->setFont(small);
	painter->setPen(c.secondary);
	painter->drawText(QRectF(left.left(), left.center().y(), left.width(), left.height() / 2), Qt::AlignLeft | Qt::AlignVCenter,
		painter->fontMetrics().elidedText(index.data(DetailRole).toString(), Qt::ElideMiddle, int(left.width())));
	painter->restore();
}

QSize DeviceDelegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const
{
	const int row = index.data(StateRole).toInt() == Hint ? 120 : 66;
	return QSize(option.rect.width(), row);
}
