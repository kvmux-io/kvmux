// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QPoint>
#include <QRgb>
#include <QString>

#include <deque>
#include <memory>

namespace kvmux {

// One character place of a text console's screen.
struct TerminalCell {
	enum Flag : quint16 {
		Bold = 1 << 0,
		Italic = 1 << 1,
		Underline = 1 << 2,
		Strike = 1 << 3,
		Reverse = 1 << 4, // foreground and background change places
		Conceal = 1 << 5, // not shown
		// The machine named no colour: whoever draws the screen uses its own.
		DefaultForeground = 1 << 6,
		DefaultBackground = 1 << 7,
	};
	// The character, and what combines with it (an accent). All zero: an empty place.
	char32_t chars[4] = {};
	QRgb foreground = 0, background = 0;
	quint16 flags = DefaultForeground | DefaultBackground;
	// 1, or 2 for a character two places wide; the place after such a one has 0 and is not
	// drawn.
	quint8 width = 1;

	QString text() const;
};

// The screen of a text console: the machine's output goes in as bytes (write()), and comes out
// as lines of cells; a person's keys go in as keys and come out as the bytes a terminal sends
// for them (output()). It is an xterm, as far as libvterm is one: colours, the alternate screen
// that full-screen programs use, mouse reports, pasting in brackets. Lines that leave the top
// of the screen are kept, up to a limit.
//
// No widget, no font: a front end draws the cells, a command line prints text(), an agent reads
// it.
class Terminal : public QObject {
	Q_OBJECT
public:
	explicit Terminal(QObject *parent = nullptr);
	~Terminal() override;

	int columns() const { return m_columns; }
	int rows() const { return m_rows; }
	// The machine is told with sizeChanged(); the screen's lines are laid out anew.
	void resize(int columns, int rows);

	// From the machine.
	void write(const QByteArray &bytes);
	// Empties the screen and forgets the kept lines and every mode: a new connection.
	void reset();

	// Rows 0 to rows() - 1 are the screen. Rows below zero are the kept lines, -1 the newest
	// of them, down to -keptLines(). A line can be shorter than the screen is wide: the rest
	// is empty.
	int keptLines() const { return int(m_kept.size()); }
	QList<TerminalCell> line(int row) const;
	// A line's characters, without the empty places at its end.
	QString lineText(int row) const;
	// Rows first to last, a line each; the screen when no rows are named.
	QString text() const { return text(0, m_rows - 1); }
	QString text(int firstRow, int lastRow) const;
	// True: the row goes on in the next one (a long line that the screen wrapped).
	bool lineContinues(int row) const;

	QPoint cursor() const { return m_cursor; } // x: column, y: row
	bool cursorVisible() const { return m_cursorVisible; }
	enum class CursorShape { Block, Underline, Bar };
	CursorShape cursorShape() const { return m_cursorShape; }
	bool alternateScreen() const { return m_alternate; } // a full-screen program runs
	QString title() const { return m_title; }
	// The program on the machine wants the mouse: clicks, or also movement.
	bool mouseWanted() const { return m_mouse != 0; }
	bool mouseMovesWanted() const { return m_mouse >= 2; }

	// A person's input. key: a Qt::Key; text: what the key types, if anything. On a Mac give
	// Qt::MetaModifier, the Control key there, as Qt::ControlModifier.
	void key(int key, Qt::KeyboardModifiers modifiers, const QString &text);
	// Text as if typed, a whole piece at once; told to the machine as a paste when its
	// program asked for that (so an editor does not indent it again).
	void paste(const QString &text);
	// Bytes for the machine as they are: an agent's or a script's input.
	void send(const QByteArray &bytes);
	void mouseMove(int column, int row, Qt::KeyboardModifiers modifiers);
	// button: 1 left, 2 middle, 3 right, 4 and 5 the wheel away and toward.
	void mouseButton(int button, bool pressed, Qt::KeyboardModifiers modifiers);
	void setFocused(bool focused); // told to a program that asked

signals:
	void output(const QByteArray &bytes); // to the machine
	void changed();                       // cells, the cursor or the kept lines
	void sizeChanged(int columns, int rows);
	void titleChanged(const QString &title);
	void bell();

private:
	struct Impl;
	friend struct Impl;
	std::unique_ptr<Impl> d;

	int m_columns = 80, m_rows = 24;
	std::deque<QList<TerminalCell>> m_kept;
	QPoint m_cursor;
	bool m_cursorVisible = true;
	CursorShape m_cursorShape = CursorShape::Block;
	bool m_alternate = false;
	int m_mouse = 0;
	QString m_title;
};

} // namespace kvmux
