// SPDX-License-Identifier: Apache-2.0
#include "devicelist.h"

#include "devicedelegate.h"
#include "theme.h"

#include <QDrag>
#include <QMimeData>
#include <QPainter>

void DeviceList::startDrag(Qt::DropActions supportedActions)
{
	QListWidgetItem *item = currentItem();
	const QString id = item ? item->data(DeviceDelegate::IdRole).toString() : QString();
	if (id.isEmpty())
		return;
	QMimeData *dragged = model()->mimeData(selectedIndexes());
	if (!dragged)
		return;

	const Theme::Colours &c = Theme::instance()->colours();
	const qreal ratio = devicePixelRatioF();
	QFont font = this->font();
	font.setWeight(QFont::DemiBold);
	const QString name = QFontMetrics(font).elidedText(item->data(DeviceDelegate::NameRole).toString(), Qt::ElideRight, 180);
	const QSize size(46 + QFontMetrics(font).horizontalAdvance(name) + 16, 40);
	QPixmap picture(size * ratio);
	picture.setDevicePixelRatio(ratio);
	picture.fill(Qt::transparent);
	{
		QPainter painter(&picture);
		painter.setRenderHint(QPainter::Antialiasing);
		painter.setOpacity(0.92);
		painter.setPen(QPen(c.accent, 1.5));
		painter.setBrush(c.raised);
		painter.drawRoundedRect(QRectF(QPointF(1, 1), QSizeF(size.width() - 2, size.height() - 2)), 8, 8);
		DeviceDelegate::paintKind(&painter, QRectF(10, 8, 24, 24), item->data(DeviceDelegate::TypeRole).toString(), c);
		painter.setFont(font);
		painter.setPen(c.text);
		painter.drawText(QRectF(44, 0, size.width() - 52, size.height()), Qt::AlignLeft | Qt::AlignVCenter, name);
	}

	auto *drag = new QDrag(this);
	drag->setMimeData(dragged);
	drag->setPixmap(picture);
	drag->setHotSpot(QPoint(18, size.height() / 2));
	drag->exec(supportedActions, Qt::MoveAction);
	// The list moves the row itself. Should it ever have copied it instead, the old one goes.
	int found = 0;
	for (int row = 0; row < count(); ++row)
		found += this->item(row)->data(DeviceDelegate::IdRole).toString() == id;
	if (found > 1)
		delete item;
}
