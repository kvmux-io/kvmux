// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QStyledItemDelegate>

// Paints one device in the list as a card: a status dot, the name, the address and kind, and
// on the right what the device is doing. The item's plain text stays what assistive tools read.
class DeviceDelegate : public QStyledItemDelegate {
	Q_OBJECT
public:
	enum Role {
		IdRole = Qt::UserRole,
		NameRole,
		DetailRole, // address and kind
		StateRole,  // a State
		StateTextRole,
		ThumbRole, // a QImage: the screen of an open device, small; null: none
	};
	enum State { Idle, Connecting, Connected, Failed, Agent, Hint };

	using QStyledItemDelegate::QStyledItemDelegate;

	void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
	QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;
};
