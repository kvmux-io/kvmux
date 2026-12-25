// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QListWidget>
#include <QPointer>

class QLabel;

// The list of devices. A row is moved with the mouse: press, pull, let go. The list does this
// itself, without the system's drag and drop, which on Windows draws the dragged picture as the
// mouse pointer (coarse on a scaled display) and refuses a drop anywhere but on the thin edge
// between two rows. Here a small card follows the pointer, a line shows where the row will go,
// and a pointer above the first row or below the last one means the first or the last place.
class DeviceList : public QListWidget {
	Q_OBJECT
public:
	using QListWidget::QListWidget;

	bool isMoving() const { return m_moving; }
	// Tiles side by side, in the place of rows.
	void setGrid(bool grid);
	bool isGrid() const { return m_grid; }
	// Whether rows can be moved: not while the list is sorted or shows only some of them.
	void setMovable(bool movable) { m_movable = movable; }

signals:
	void orderChanged();

protected:
	void mousePressEvent(QMouseEvent *event) override;
	void mouseMoveEvent(QMouseEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;
	void keyPressEvent(QKeyEvent *event) override;
	void paintEvent(QPaintEvent *event) override;

private:
	void begin();
	void end(bool drop);
	int placeAt(const QPoint &at) const;
	// A saved device's row: what can be moved, and what a moved row can go between.
	bool isMovable(int row) const;

	QListWidgetItem *m_pressed = nullptr;
	QPoint m_pressedAt;
	bool m_moving = false, m_grid = false, m_movable = true;
	int m_place = -1; // the row the dragged one would be put before; count() for the end
	QPointer<QLabel> m_card;
	QPoint m_hotSpot;
};
