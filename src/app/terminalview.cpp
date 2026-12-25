// SPDX-License-Identifier: Apache-2.0
#include "terminalview.h"

#include "theme.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QPainter>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QStyleHints>

#include <cmath>

using namespace kvmux;

namespace {

// A console is light on dark whatever the windows around it are, as the programs in it expect.
const QColor kBackground(0x12, 0x14, 0x18);
const QColor kForeground(0xd7, 0xda, 0xe0);
constexpr int kPadding = 4;

Qt::KeyboardModifiers machineModifiers(Qt::KeyboardModifiers modifiers)
{
#ifdef Q_OS_MACOS
	// Qt calls the Mac's Command key Control, and its Control key Meta. The machine's Control
	// is the key that says Control.
	Qt::KeyboardModifiers result = modifiers & (Qt::ShiftModifier | Qt::AltModifier);
	if (modifiers & Qt::MetaModifier)
		result |= Qt::ControlModifier;
	return result;
#else
	return modifiers & (Qt::ShiftModifier | Qt::AltModifier | Qt::ControlModifier);
#endif
}

bool isWordCharacter(const TerminalCell &cell)
{
	if (!cell.chars[0])
		return false;
	const QChar c = cell.chars[0] <= 0xffff ? QChar(char16_t(cell.chars[0])) : QChar(u'x');
	// What a double click should take whole: words, paths, addresses.
	return c.isLetterOrNumber() || QStringLiteral("_-./~:@%+#=?&").contains(c);
}

} // namespace

TerminalView::TerminalView(Terminal *terminal, QWidget *parent) : QWidget(parent), m_terminal(terminal)
{
	setFocusPolicy(Qt::StrongFocus);
	setAttribute(Qt::WA_OpaquePaintEvent);
	setAttribute(Qt::WA_InputMethodEnabled);
	setMouseTracking(true);
	setCursor(Qt::IBeamCursor);
	m_bar = new QScrollBar(Qt::Vertical, this);
	m_bar->setCursor(Qt::ArrowCursor);
	m_bar->setFocusPolicy(Qt::NoFocus);
	connect(m_bar, &QScrollBar::valueChanged, this, [this](int value) {
		m_scroll = m_bar->maximum() - value;
		update();
	});
	m_font.setFamilies({QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas"), QStringLiteral("Menlo"), QStringLiteral("DejaVu Sans Mono"),
		QStringLiteral("Liberation Mono"), QStringLiteral("monospace")});
	m_font.setStyleHint(QFont::Monospace);
	m_font.setFixedPitch(true);
	m_font.setPointSize(defaultFontPointSize());
	applyFont();
	m_keptSeen = terminal->keptLines();
	connect(terminal, &Terminal::changed, this, [this] {
		// Lines that left the top of the screen moved everything up by one: what is selected,
		// and what a view that looks at older lines shows, stay the same text.
		const int kept = m_terminal->keptLines();
		const int moved = kept - m_keptSeen;
		m_keptSeen = kept;
		if (moved > 0) {
			m_selectionStart.row -= moved;
			m_selectionEnd.row -= moved;
			if (m_scroll > 0)
				m_scroll = qMin(kept, m_scroll + moved);
		}
		m_scroll = qMin(m_scroll, kept);
		updateScrollBar();
		update();
	});
	m_lastClick.start();
}

int TerminalView::defaultFontPointSize()
{
	return qBound(6, QSettings().value(QStringLiteral("terminal/fontSize"), 11).toInt(), 40);
}

void TerminalView::setFontPointSize(int points)
{
	points = qBound(6, points, 40);
	if (points == m_font.pointSize())
		return;
	m_font.setPointSize(points);
	QSettings().setValue(QStringLiteral("terminal/fontSize"), points);
	applyFont();
	fitTerminal();
	update();
}

// Every character gets a whole number of pixels, so the grid's lines meet: the font's own
// advance is rounded up, and the difference becomes spacing between its letters, so that a
// run of text drawn at once lands on the grid too.
void TerminalView::applyFont()
{
	m_font.setLetterSpacing(QFont::AbsoluteSpacing, 0);
	const QFontMetricsF plain(m_font);
	const qreal advance = plain.horizontalAdvance(QLatin1Char('M'));
	m_cellWidth = std::ceil(advance);
	m_font.setLetterSpacing(QFont::AbsoluteSpacing, m_cellWidth - advance);
	m_cellHeight = std::ceil(plain.lineSpacing());
	m_ascent = std::round(plain.ascent() + (m_cellHeight - plain.height()) / 2);
}

QSize TerminalView::sizeForCells(int columns, int rows) const
{
	return QSize(int(columns * m_cellWidth) + 2 * kPadding + m_bar->sizeHint().width(), int(rows * m_cellHeight) + 2 * kPadding);
}

void TerminalView::fitTerminal()
{
	if (!m_terminal)
		return;
	const int columns = int((width() - 2 * kPadding - m_bar->sizeHint().width()) / m_cellWidth);
	const int rows = int((height() - 2 * kPadding) / m_cellHeight);
	if (columns >= 2 && rows >= 1)
		m_terminal->resize(columns, rows);
	updateScrollBar();
}

void TerminalView::updateScrollBar()
{
	const int kept = m_terminal ? m_terminal->keptLines() : 0;
	const QSignalBlocker blocker(m_bar);
	m_bar->setRange(0, kept);
	m_bar->setPageStep(m_terminal ? m_terminal->rows() : 1);
	m_bar->setValue(kept - m_scroll);
	m_bar->setVisible(kept > 0);
}

void TerminalView::resizeEvent(QResizeEvent *)
{
	const int barWidth = m_bar->sizeHint().width();
	m_bar->setGeometry(width() - barWidth, 0, barWidth, height());
	fitTerminal();
}

void TerminalView::setInputEnabled(bool enabled)
{
	m_inputEnabled = enabled;
	update();
}

void TerminalView::scrollToBottom()
{
	if (m_scroll == 0)
		return;
	m_scroll = 0;
	updateScrollBar();
	update();
}

void TerminalView::paintEvent(QPaintEvent *)
{
	QPainter painter(this);
	painter.fillRect(rect(), kBackground);
	if (!m_terminal)
		return;
	const int rows = m_terminal->rows(), columns = m_terminal->columns();
	Place from = m_selectionStart, to = m_selectionEnd;
	if (to < from)
		std::swap(from, to);
	const QColor selection = Theme::instance()->colours().accent;

	QFont bold = m_font, italic = m_font, boldItalic = m_font;
	bold.setBold(true);
	italic.setItalic(true);
	boldItalic.setBold(true);
	boldItalic.setItalic(true);

	for (int shown = 0; shown < rows; ++shown) {
		const int row = shown - m_scroll;
		const QList<TerminalCell> cells = m_terminal->line(row);
		const qreal y = kPadding + shown * m_cellHeight;

		// What is behind the characters first, so that none of it covers a neighbour's glyph.
		for (int column = 0; column < cells.size() && column < columns; ++column) {
			const TerminalCell &cell = cells.at(column);
			const bool reverse = cell.flags & TerminalCell::Reverse;
			if (!reverse && (cell.flags & TerminalCell::DefaultBackground))
				continue;
			const QColor colour = reverse ? ((cell.flags & TerminalCell::DefaultForeground) ? kForeground : QColor(cell.foreground))
										  : QColor(cell.background);
			painter.fillRect(QRectF(kPadding + column * m_cellWidth, y, m_cellWidth, m_cellHeight), colour);
		}

		// The characters, in runs of one look: a run is drawn in one go.
		int column = 0;
		while (column < cells.size() && column < columns) {
			const TerminalCell &first = cells.at(column);
			if (first.width == 0 || !first.chars[0] || first.chars[0] == U' ' || (first.flags & TerminalCell::Conceal)) {
				// Nothing to draw, but an underline or a strike still shows on a space.
				if (first.chars[0] == U' ' && (first.flags & (TerminalCell::Underline | TerminalCell::Strike)) && !(first.flags & TerminalCell::Conceal)) {
					// falls through to the run below
				} else {
					++column;
					continue;
				}
			}
			const quint16 look = first.flags & ~TerminalCell::Conceal;
			const bool reverse = look & TerminalCell::Reverse;
			QColor colour = reverse ? ((look & TerminalCell::DefaultBackground) ? kBackground : QColor(first.background))
									: ((look & TerminalCell::DefaultForeground) ? kForeground : QColor(first.foreground));
			QString run;
			int end = column;
			// Only plain one-place characters share a run; anything else gets its own place,
			// so that a wide or combined character cannot push its neighbours off the grid.
			const auto simple = [](const TerminalCell &cell) { return cell.width == 1 && cell.chars[0] >= 0x20 && cell.chars[0] < 0x7f && !cell.chars[1]; };
			if (simple(first)) {
				while (end < cells.size() && end < columns) {
					const TerminalCell &next = cells.at(end);
					if (!simple(next) || (next.flags & ~TerminalCell::Conceal) != look || (next.flags & TerminalCell::Conceal)
						|| next.foreground != first.foreground || next.background != first.background)
						break;
					run += QChar(char16_t(next.chars[0]));
					++end;
				}
			} else {
				run = first.text();
				end = column + 1;
			}
			QFont font = (look & TerminalCell::Bold) ? ((look & TerminalCell::Italic) ? boldItalic : bold) : ((look & TerminalCell::Italic) ? italic : m_font);
			font.setUnderline(look & TerminalCell::Underline);
			font.setStrikeOut(look & TerminalCell::Strike);
			painter.setFont(font);
			painter.setPen(colour);
			painter.drawText(QPointF(kPadding + column * m_cellWidth, y + m_ascent), run);
			column = end;
		}

		// The selection, over the line.
		if (from != to && row >= from.row && row <= to.row) {
			const int begin = row == from.row ? from.column : 0;
			// On a line the selection runs past, it ends one place after the line's text,
			// which stands for the line's end.
			int used = int(qMin<qsizetype>(cells.size(), columns));
			while (used > 0 && !cells.at(used - 1).chars[0] && cells.at(used - 1).width == 1)
				--used;
			const int stop = row == to.row ? to.column : qMin(columns, qMax(used + 1, begin + 1));
			if (stop > begin) {
				QColor wash = selection;
				wash.setAlpha(90);
				painter.fillRect(QRectF(kPadding + begin * m_cellWidth, y, (stop - begin) * m_cellWidth, m_cellHeight), wash);
			}
		}
	}

	// The cursor: full while the keys go here, an outline otherwise.
	const QPoint cursor = m_terminal->cursor();
	const int cursorShown = cursor.y() + m_scroll;
	if (m_terminal->cursorVisible() && cursorShown >= 0 && cursorShown < rows) {
		const QRectF place(kPadding + cursor.x() * m_cellWidth, kPadding + cursorShown * m_cellHeight, m_cellWidth, m_cellHeight);
		const QColor colour = m_inputEnabled ? kForeground : Theme::instance()->colours().agent;
		if (!hasFocus()) {
			painter.setPen(colour);
			painter.setBrush(Qt::NoBrush);
			painter.drawRect(place.adjusted(0.5, 0.5, -0.5, -0.5));
		} else if (m_terminal->cursorShape() == Terminal::CursorShape::Bar) {
			painter.fillRect(QRectF(place.left(), place.top(), 2, place.height()), colour);
		} else if (m_terminal->cursorShape() == Terminal::CursorShape::Underline) {
			painter.fillRect(QRectF(place.left(), place.bottom() - 2, place.width(), 2), colour);
		} else {
			painter.fillRect(place, colour);
			const QList<TerminalCell> cells = m_terminal->line(cursor.y());
			if (cursor.x() < cells.size() && cells.at(cursor.x()).chars[0]) {
				painter.setFont(m_font);
				painter.setPen(kBackground);
				painter.drawText(QPointF(place.left(), place.top() + m_ascent), cells.at(cursor.x()).text());
			}
		}
	}
}

TerminalView::Place TerminalView::placeAt(const QPointF &position, bool edge) const
{
	Place place;
	const int rows = m_terminal ? m_terminal->rows() : 1, columns = m_terminal ? m_terminal->columns() : 1;
	const int shown = qBound(0, int(std::floor((position.y() - kPadding) / m_cellHeight)), rows - 1);
	place.row = shown - m_scroll;
	const qreal column = (position.x() - kPadding) / m_cellWidth;
	place.column = edge ? qBound(0, int(std::round(column)), columns) : qBound(0, int(std::floor(column)), columns - 1);
	return place;
}

QString TerminalView::selectedText() const
{
	if (!m_terminal || m_selectionStart == m_selectionEnd)
		return {};
	Place from = m_selectionStart, to = m_selectionEnd;
	if (to < from)
		std::swap(from, to);
	QString text;
	for (int row = from.row; row <= to.row; ++row) {
		const QList<TerminalCell> cells = m_terminal->line(row);
		const int begin = row == from.row ? from.column : 0;
		const int stop = qMin<int>(row == to.row ? to.column : m_terminal->columns(), int(cells.size()));
		QString line;
		for (int column = begin; column < stop; ++column) {
			const TerminalCell &cell = cells.at(column);
			if (cell.width == 0)
				continue;
			line += cell.chars[0] ? cell.text() : QStringLiteral(" ");
		}
		// A long line that the screen wrapped is one line again; any other loses the empty
		// places at its end.
		const bool continues = row < to.row && m_terminal->lineContinues(row);
		if (!continues) {
			while (line.endsWith(QLatin1Char(' ')))
				line.chop(1);
		}
		text += line;
		if (row < to.row && !continues)
			text += QLatin1Char('\n');
	}
	return text;
}

void TerminalView::copySelection()
{
	const QString text = selectedText();
	if (!text.isEmpty())
		QGuiApplication::clipboard()->setText(text);
}

void TerminalView::selectAll()
{
	if (!m_terminal)
		return;
	m_selectionStart = {-m_terminal->keptLines(), 0};
	m_selectionEnd = {m_terminal->rows() - 1, m_terminal->columns()};
	emit selectionChanged();
	update();
}

void TerminalView::paste()
{
	if (!m_terminal || !m_inputEnabled)
		return;
	scrollToBottom();
	m_terminal->paste(QGuiApplication::clipboard()->text());
}

bool TerminalView::event(QEvent *event)
{
	// The keys are the machine's: a key that is also a shortcut of the window goes there, not
	// to the window. The window keeps the combinations no terminal program gets anyway: with
	// Command on a Mac; elsewhere Control with Shift, and Control with Alt unless that types a
	// character (AltGr); and Control with plus, minus and zero, the text's size.
	if (event->type() == QEvent::ShortcutOverride) {
		const auto *key = static_cast<QKeyEvent *>(event);
		const Qt::KeyboardModifiers modifiers = key->modifiers();
#ifdef Q_OS_MACOS
		const bool windows = modifiers & Qt::ControlModifier;
#else
		const bool printable = !key->text().isEmpty() && key->text().at(0).unicode() >= 0x20;
		const bool size = !(modifiers & Qt::AltModifier) && (key->key() == Qt::Key_Plus || key->key() == Qt::Key_Equal || key->key() == Qt::Key_Minus || key->key() == Qt::Key_0);
		const bool windows = (modifiers & Qt::ControlModifier)
							 && ((modifiers & Qt::ShiftModifier) || ((modifiers & Qt::AltModifier) && !printable) || size);
#endif
		if (!windows) {
			event->accept();
			return true;
		}
	}
	return QWidget::event(event);
}

void TerminalView::keyPressEvent(QKeyEvent *event)
{
	if (!m_terminal)
		return;
	const int key = event->key();
	if (key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_Alt || key == Qt::Key_Meta || key == Qt::Key_AltGr
		|| key == Qt::Key_CapsLock || key == Qt::Key_NumLock || key == Qt::Key_unknown)
		return;
	// The kept lines, by keyboard. A full-screen program has none, and gets the keys.
	if ((event->modifiers() & Qt::ShiftModifier) && (key == Qt::Key_PageUp || key == Qt::Key_PageDown) && !m_terminal->alternateScreen()) {
		const int page = qMax(1, m_terminal->rows() - 1);
		m_scroll = qBound(0, m_scroll + (key == Qt::Key_PageUp ? page : -page), m_terminal->keptLines());
		updateScrollBar();
		update();
		return;
	}
	if ((event->modifiers() & Qt::ShiftModifier) && key == Qt::Key_Insert) {
		paste();
		return;
	}
	if (!m_inputEnabled)
		return;
	scrollToBottom();
	m_terminal->key(key, machineModifiers(event->modifiers()), event->text());
}

void TerminalView::inputMethodEvent(QInputMethodEvent *event)
{
	if (m_terminal && m_inputEnabled && !event->commitString().isEmpty()) {
		scrollToBottom();
		m_terminal->key(0, Qt::NoModifier, event->commitString());
	}
	event->accept();
}

QVariant TerminalView::inputMethodQuery(Qt::InputMethodQuery query) const
{
	if (query == Qt::ImCursorRectangle && m_terminal) {
		const QPoint cursor = m_terminal->cursor();
		return QRectF(kPadding + cursor.x() * m_cellWidth, kPadding + (cursor.y() + m_scroll) * m_cellHeight, m_cellWidth, m_cellHeight).toRect();
	}
	return QWidget::inputMethodQuery(query);
}

// The mouse is the program's when it asked for it, the person may act, and the screen's own
// place is in view. Shift keeps it here, to select.
bool TerminalView::mouseToMachine(const QMouseEvent *event) const
{
	return m_terminal && m_inputEnabled && m_scroll == 0 && m_terminal->mouseWanted() && !(event->modifiers() & Qt::ShiftModifier);
}

void TerminalView::sendMouse(QMouseEvent *event, bool pressed, bool moved)
{
	const Place place = placeAt(event->position(), false);
	const Qt::KeyboardModifiers modifiers = machineModifiers(event->modifiers());
	if (!moved || place != m_mousePlace) {
		m_mousePlace = place;
		m_terminal->mouseMove(place.column, place.row, modifiers);
	}
	if (moved)
		return;
	const int button = event->button() == Qt::LeftButton ? 1 : event->button() == Qt::MiddleButton ? 2 : event->button() == Qt::RightButton ? 3 : 0;
	if (button)
		m_terminal->mouseButton(button, pressed, modifiers);
}

void TerminalView::mousePressEvent(QMouseEvent *event)
{
	setFocus();
	if (mouseToMachine(event)) {
		sendMouse(event, true, false);
		return;
	}
	if (event->button() == Qt::MiddleButton) {
		paste();
		return;
	}
	if (event->button() == Qt::RightButton) {
		// As terminals do: the right button copies what is selected, or pastes.
		if (m_selectionStart != m_selectionEnd) {
			copySelection();
			m_selectionEnd = m_selectionStart;
			emit selectionChanged();
			update();
		} else {
			paste();
		}
		return;
	}
	if (event->button() != Qt::LeftButton)
		return;
	m_clicks = m_lastClick.restart() < QGuiApplication::styleHints()->mouseDoubleClickInterval() ? m_clicks + 1 : 1;
	const Place place = placeAt(event->position(), true);
	if (m_clicks >= 3) { // the whole line
		m_selectionStart = {place.row, 0};
		m_selectionEnd = {place.row, m_terminal->columns()};
		m_selecting = false;
	} else if (m_clicks == 2) {
		selectWordAt(placeAt(event->position(), false));
		m_selecting = false;
	} else {
		m_selectionStart = m_selectionEnd = place;
		m_selecting = true;
	}
	emit selectionChanged();
	update();
}

void TerminalView::mouseDoubleClickEvent(QMouseEvent *event)
{
	mousePressEvent(event); // counted there
}

void TerminalView::selectWordAt(const Place &place)
{
	const QList<TerminalCell> cells = m_terminal->line(place.row);
	if (place.column >= cells.size() || !isWordCharacter(cells.at(place.column))) {
		m_selectionStart = place;
		m_selectionEnd = {place.row, place.column + 1};
		return;
	}
	int begin = place.column, end = place.column + 1;
	while (begin > 0 && isWordCharacter(cells.at(begin - 1)))
		--begin;
	while (end < cells.size() && isWordCharacter(cells.at(end)))
		++end;
	m_selectionStart = {place.row, begin};
	m_selectionEnd = {place.row, end};
}

void TerminalView::mouseMoveEvent(QMouseEvent *event)
{
	emit pointerMoved(event->position());
	if (m_selecting) {
		m_selectionEnd = placeAt(event->position(), true);
		emit selectionChanged();
		update();
		return;
	}
	if (mouseToMachine(event) && (m_terminal->mouseMovesWanted() || event->buttons() != Qt::NoButton))
		sendMouse(event, false, true);
}

void TerminalView::mouseReleaseEvent(QMouseEvent *event)
{
	if (m_selecting && event->button() == Qt::LeftButton) {
		m_selecting = false;
		emit selectionChanged();
		return;
	}
	if (mouseToMachine(event))
		sendMouse(event, false, false);
}

void TerminalView::wheelEvent(QWheelEvent *event)
{
	if (!m_terminal)
		return;
	const int notches = event->angleDelta().y();
	if (notches == 0)
		return;
	const int lines = qMax(1, qAbs(notches) * 3 / 120);
	const bool away = notches > 0;
	if (m_inputEnabled && m_scroll == 0 && m_terminal->mouseWanted() && !(event->modifiers() & Qt::ShiftModifier)) {
		for (int i = 0; i < lines; ++i) {
			m_terminal->mouseButton(away ? 4 : 5, true, machineModifiers(event->modifiers()));
		}
		return;
	}
	if (m_terminal->alternateScreen()) {
		// A full-screen program (a pager, an editor) has no kept lines: the wheel is its
		// arrow keys, as other terminals do.
		if (m_inputEnabled) {
			for (int i = 0; i < lines; ++i)
				m_terminal->key(away ? Qt::Key_Up : Qt::Key_Down, Qt::NoModifier, {});
		}
		return;
	}
	m_scroll = qBound(0, m_scroll + (away ? lines : -lines), m_terminal->keptLines());
	updateScrollBar();
	update();
}

void TerminalView::focusInEvent(QFocusEvent *)
{
	if (m_terminal)
		m_terminal->setFocused(true);
	update();
}

void TerminalView::focusOutEvent(QFocusEvent *)
{
	if (m_terminal)
		m_terminal->setFocused(false);
	update();
}
