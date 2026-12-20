// SPDX-License-Identifier: Apache-2.0
#include "devicedelegate.h"

#include "theme.h"

#include <QPainter>
#include <QPainterPath>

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
	const QPointF dotCentre(card.left() + 22, card.center().y());
	painter->setPen(Qt::NoPen);
	painter->setBrush(dot);
	painter->drawEllipse(dotCentre, 5, 5);

	QRectF text = card.adjusted(42, 9, -14, -9);
	// On the far right, the screen of a device that is open.
	if (const QImage thumb = index.data(ThumbRole).value<QImage>(); !thumb.isNull()) {
		const qreal height = card.height() - 16;
		const QRectF frame(card.right() - 8 - height * 16 / 9, card.top() + 8, height * 16 / 9, height);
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
