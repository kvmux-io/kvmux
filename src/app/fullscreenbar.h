// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QTimer>
#include <QWidget>

class QBoxLayout;
class QLabel;
class QMenu;
class QToolButton;

// The small bar that slides in at a screen edge in full screen, where there is no menu: the
// device's name, every menu of the window, the pane, and the way out, each with a small picture.
// At the top or bottom it is a row; at a side it is a column, and its menus open beside it.
//
// A window of its own, not a child of the picture: the video is drawn in a native window, which
// would cover a child. It never takes the keyboard focus, so typing keeps going to the device.
class FullScreenBar : public QWidget {
	Q_OBJECT
public:
	// menus: the window's own, in the order of its menu bar.
	// withPane: the window has a pane at its side, and the bar a button for it.
	explicit FullScreenBar(const QString &title, const QList<QMenu *> &menus, QWidget *owner, bool withPane = true);

	// Which edge of the screen: Qt::TopEdge (default), BottomEdge, LeftEdge or RightEdge.
	void setEdge(Qt::Edge edge);
	Qt::Edge edge() const { return m_edge; }

	// Tell it where the pointer is, in the owner's coordinates. It shows itself, centred on its
	// edge, when the pointer rests anywhere on that edge, and hides again a moment after the
	// pointer has left it.
	void pointerAt(const QPointF &position);
	void dismiss();

signals:
	void exitFullScreenRequested();
	void paneRequested(); // show or hide the pane at the side

protected:
	void paintEvent(QPaintEvent *event) override;

private:
	bool pointerOnEdge(const QPointF &position) const;
	void reveal();
	void checkHide();
	void showMenu(QToolButton *button, QMenu *menu);
	void paintIcons();

	QWidget *m_owner = nullptr;
	QBoxLayout *m_layout = nullptr; // a row at the top or bottom, a column at a side
	QLabel *m_name = nullptr;
	QList<QToolButton *> m_buttons; // each with its icon's name in the property "barIcon"
	Qt::Edge m_edge = Qt::TopEdge;
	QTimer m_dwell; // the pointer must rest on the edge this long: screens have menus up there
	QTimer m_hide;
	int m_idleTicks = 0; // checks in a row with the pointer away from the bar and the edge
};
