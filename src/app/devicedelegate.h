// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "theme.h"

#include <QStyledItemDelegate>

// Paints one device in the list as a card: a picture of its kind with a status dot, the name,
// the address and kind, on the right what the device is doing, and three dots that open its menu.
// In a list shown as a grid (the list's property "grid"), each device is a tile instead: its
// screen or its mark on top, the name and address below. The item's plain text stays what assistive tools read.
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
		TypeRole,  // the driver's name, for the picture of its kind
		FoundRole, // true: not a saved device, but one found on this computer (a host of ~/.ssh/config)
		CollapsedRole, // a heading: true when its devices are not shown
	};
	// Header: the heading of the devices of one kind, in a list that is grouped. NameRole is its
	// title, DetailRole how many it has, TypeRole the driver.
	enum State { Idle, Connecting, Connected, Failed, Agent, Hint, Header };

	using QStyledItemDelegate::QStyledItemDelegate;

	// Where the three dots of a row are, for the list to open the row's menu on a click there.
	static QRect menuRect(const QRect &row, bool grid = false);
	// The size of one device in the grid.
	static QSize tileSize() { return QSize(204, 172); }
	// What the devices of one driver are called together, as a heading.
	static QString groupTitle(const QString &driver);
	// The mark of a kind of device (a driver's name), drawn into that square.
	static void paintKind(QPainter *painter, const QRectF &square, const QString &driver, const Theme::Colours &c);

	void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
	QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;

private:
	void paintTile(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const;
};
