// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/terminal/terminal.h"

#include <QElapsedTimer>
#include <QFont>
#include <QPointer>
#include <QWidget>

class QScrollBar;

// The screen of a text console, drawn: a grid of characters in a fixed-width font, the cursor,
// the lines that left the top of the screen (wheel, or the bar at the right), and a selection
// to copy. Keys and pasted text go to the Terminal, and so does the mouse while a program on
// the machine asked for it (Shift keeps it for selecting). The widget's size, in characters, is
// the terminal's size.
class TerminalView : public QWidget {
	Q_OBJECT
public:
	explicit TerminalView(kvmux::Terminal *terminal, QWidget *parent = nullptr);

	// False: the person only watches (an agent has control). Selecting and copying still work.
	void setInputEnabled(bool enabled);
	bool inputEnabled() const { return m_inputEnabled; }

	int fontPointSize() const { return m_font.pointSize(); }
	void setFontPointSize(int points); // remembered for the next window
	static int defaultFontPointSize();
	// The widget's size for a screen of this many characters.
	QSize sizeForCells(int columns, int rows) const;

	bool hasSelection() const { return m_selecting || m_selectionStart != m_selectionEnd; }
	QString selectedText() const;
	void copySelection();
	void selectAll();
	void paste();
	void scrollToBottom();

signals:
	void pointerMoved(const QPointF &position); // for the bar of full screen
	void selectionChanged();

protected:
	void paintEvent(QPaintEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	bool event(QEvent *event) override;
	void keyPressEvent(QKeyEvent *event) override;
	void inputMethodEvent(QInputMethodEvent *event) override;
	QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
	void mousePressEvent(QMouseEvent *event) override;
	void mouseMoveEvent(QMouseEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;
	void mouseDoubleClickEvent(QMouseEvent *event) override;
	void wheelEvent(QWheelEvent *event) override;
	void focusInEvent(QFocusEvent *event) override;
	void focusOutEvent(QFocusEvent *event) override;
	bool focusNextPrevChild(bool) override { return false; } // Tab is a key of the machine

private:
	struct Place {
		int row = 0; // as Terminal::line(): below zero, a kept line
		int column = 0;
		bool operator==(const Place &other) const = default;
		bool operator<(const Place &other) const { return row != other.row ? row < other.row : column < other.column; }
	};
	void applyFont();
	void fitTerminal();
	void updateScrollBar();
	Place placeAt(const QPointF &position, bool edge) const; // edge: the nearest gap between characters
	bool mouseToMachine(const QMouseEvent *event) const;
	void sendMouse(QMouseEvent *event, bool pressed, bool moved);
	void selectWordAt(const Place &place);

	QPointer<kvmux::Terminal> m_terminal;
	QScrollBar *m_bar = nullptr;
	QFont m_font;
	qreal m_cellWidth = 8, m_cellHeight = 16, m_ascent = 12;
	int m_scroll = 0; // how many lines the view is above the screen's own place
	int m_keptSeen = 0;
	bool m_inputEnabled = true;
	bool m_selecting = false;
	Place m_selectionStart, m_selectionEnd; // in the order they were made
	Place m_mousePlace;                     // the last one told to the machine
	QElapsedTimer m_lastClick;
	int m_clicks = 0;
};
