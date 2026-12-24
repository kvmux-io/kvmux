// SPDX-License-Identifier: Apache-2.0
#include "core/terminal/terminal.h"

#include <QColor>

#include <cstring>

#include <vterm.h>

namespace kvmux {

namespace {

// How many lines are kept after they left the top of the screen.
constexpr size_t kKeptLines = 10000;
constexpr int kMaxColumns = 1000, kMaxRows = 500;

// The sixteen named colours. libvterm's own are the pure ones of old terminals, which are hard
// to read on a dark background (its blue most of all).
constexpr QRgb kPalette[16] = {
	0xff1d1f21, 0xffe06c75, 0xff98c379, 0xffe5c07b, 0xff61afef, 0xffc678dd, 0xff56b6c2, 0xffc8ccd4,
	0xff6b7280, 0xfff2828d, 0xffb5e08c, 0xfff5d98e, 0xff82c4ff, 0xffd89cf0, 0xff7fd6e0, 0xffffffff,
};

VTermModifier modifiersOf(Qt::KeyboardModifiers modifiers)
{
	int result = VTERM_MOD_NONE;
	if (modifiers & Qt::ShiftModifier)
		result |= VTERM_MOD_SHIFT;
	if (modifiers & Qt::AltModifier)
		result |= VTERM_MOD_ALT;
	if (modifiers & Qt::ControlModifier)
		result |= VTERM_MOD_CTRL;
	return VTermModifier(result);
}

} // namespace

QString TerminalCell::text() const
{
	QString result;
	for (char32_t c : chars) {
		if (!c)
			break;
		result += QString::fromUcs4(&c, 1);
	}
	return result;
}

struct Terminal::Impl {
	Terminal *q = nullptr;
	VTerm *vt = nullptr;
	VTermScreen *screen = nullptr;
	VTermState *state = nullptr;
	QByteArray title; // gathered from its pieces

	TerminalCell convert(const VTermScreenCell &from) const
	{
		TerminalCell cell;
		if (from.chars[0] == uint32_t(-1)) { // the second half of a wide character
			cell.width = 0;
		} else {
			for (int i = 0; i < 4 && i < VTERM_MAX_CHARS_PER_CELL && from.chars[i]; ++i)
				cell.chars[i] = char32_t(from.chars[i]);
			cell.width = from.width == 2 ? 2 : 1;
		}
		quint16 flags = 0;
		if (from.attrs.bold)
			flags |= TerminalCell::Bold;
		if (from.attrs.italic)
			flags |= TerminalCell::Italic;
		if (from.attrs.underline)
			flags |= TerminalCell::Underline;
		if (from.attrs.strike)
			flags |= TerminalCell::Strike;
		if (from.attrs.reverse)
			flags |= TerminalCell::Reverse;
		if (from.attrs.conceal)
			flags |= TerminalCell::Conceal;
		VTermColor foreground = from.fg, background = from.bg;
		if (VTERM_COLOR_IS_DEFAULT_FG(&foreground))
			flags |= TerminalCell::DefaultForeground;
		if (VTERM_COLOR_IS_DEFAULT_BG(&background))
			flags |= TerminalCell::DefaultBackground;
		vterm_screen_convert_color_to_rgb(screen, &foreground);
		vterm_screen_convert_color_to_rgb(screen, &background);
		cell.foreground = qRgb(foreground.rgb.red, foreground.rgb.green, foreground.rgb.blue);
		cell.background = qRgb(background.rgb.red, background.rgb.green, background.rgb.blue);
		cell.flags = flags;
		return cell;
	}

	static bool isBlank(const TerminalCell &cell)
	{
		return !cell.chars[0] && cell.width == 1 && (cell.flags & TerminalCell::DefaultBackground) && !(cell.flags & TerminalCell::Reverse);
	}

	static Impl *of(void *user) { return static_cast<Terminal *>(user)->d.get(); }

	static void output(const char *bytes, size_t length, void *user)
	{
		emit static_cast<Terminal *>(user)->output(QByteArray(bytes, qsizetype(length)));
	}
	static int moveCursor(VTermPos position, VTermPos, int, void *user)
	{
		static_cast<Terminal *>(user)->m_cursor = QPoint(position.col, position.row);
		return 1;
	}
	static int setProperty(VTermProp property, VTermValue *value, void *user)
	{
		Terminal *q = static_cast<Terminal *>(user);
		switch (property) {
		case VTERM_PROP_CURSORVISIBLE:
			q->m_cursorVisible = value->boolean;
			break;
		case VTERM_PROP_ALTSCREEN:
			q->m_alternate = value->boolean;
			break;
		case VTERM_PROP_CURSORSHAPE:
			q->m_cursorShape = value->number == VTERM_PROP_CURSORSHAPE_UNDERLINE ? CursorShape::Underline
				: value->number == VTERM_PROP_CURSORSHAPE_BAR_LEFT ? CursorShape::Bar : CursorShape::Block;
			break;
		case VTERM_PROP_MOUSE:
			q->m_mouse = value->number;
			break;
		case VTERM_PROP_TITLE: {
			QByteArray &title = q->d->title;
			if (value->string.initial)
				title.clear();
			if (title.size() < 1024)
				title.append(value->string.str, qsizetype(value->string.len));
			if (value->string.final) {
				q->m_title = QString::fromUtf8(title);
				emit q->titleChanged(q->m_title);
			}
			break;
		}
		default:
			break;
		}
		return 1;
	}
	static int bell(void *user)
	{
		emit static_cast<Terminal *>(user)->bell();
		return 1;
	}
	// A line leaves the top of the screen: keep it, without the empty places at its end.
	static int pushLine(int columns, const VTermScreenCell *cells, void *user)
	{
		Terminal *q = static_cast<Terminal *>(user);
		QList<TerminalCell> line;
		line.reserve(columns);
		for (int i = 0; i < columns; ++i)
			line.append(q->d->convert(cells[i]));
		while (!line.isEmpty() && isBlank(line.last()))
			line.removeLast();
		line.squeeze();
		q->m_kept.push_back(std::move(line));
		if (q->m_kept.size() > kKeptLines)
			q->m_kept.pop_front();
		return 1;
	}
	// The screen grew: it takes the newest kept line back.
	static int popLine(int columns, VTermScreenCell *cells, void *user)
	{
		Terminal *q = static_cast<Terminal *>(user);
		if (q->m_kept.empty())
			return 0;
		const QList<TerminalCell> line = std::move(q->m_kept.back());
		q->m_kept.pop_back();
		for (int i = 0; i < columns; ++i) {
			VTermScreenCell &to = cells[i];
			memset(&to, 0, sizeof to);
			to.width = 1;
			vterm_color_rgb(&to.fg, 0, 0, 0);
			vterm_color_rgb(&to.bg, 0, 0, 0);
			to.fg.type |= VTERM_COLOR_DEFAULT_FG;
			to.bg.type |= VTERM_COLOR_DEFAULT_BG;
			if (i >= line.size())
				continue;
			const TerminalCell &from = line.at(i);
			if (from.width == 0) {
				to.chars[0] = uint32_t(-1);
			} else {
				for (int c = 0; c < 4 && from.chars[c]; ++c)
					to.chars[c] = from.chars[c];
				to.width = char(from.width);
			}
			to.attrs.bold = (from.flags & TerminalCell::Bold) != 0;
			to.attrs.italic = (from.flags & TerminalCell::Italic) != 0;
			to.attrs.underline = (from.flags & TerminalCell::Underline) ? 1 : 0;
			to.attrs.strike = (from.flags & TerminalCell::Strike) != 0;
			to.attrs.reverse = (from.flags & TerminalCell::Reverse) != 0;
			to.attrs.conceal = (from.flags & TerminalCell::Conceal) != 0;
			if (!(from.flags & TerminalCell::DefaultForeground))
				vterm_color_rgb(&to.fg, uint8_t(qRed(from.foreground)), uint8_t(qGreen(from.foreground)), uint8_t(qBlue(from.foreground)));
			if (!(from.flags & TerminalCell::DefaultBackground))
				vterm_color_rgb(&to.bg, uint8_t(qRed(from.background)), uint8_t(qGreen(from.background)), uint8_t(qBlue(from.background)));
		}
		return 1;
	}
	static int clearKept(void *user)
	{
		static_cast<Terminal *>(user)->m_kept.clear();
		return 1;
	}

	void raw(const QByteArray &bytes) { emit q->output(bytes); }
};

Terminal::Terminal(QObject *parent) : QObject(parent), d(std::make_unique<Impl>())
{
	d->q = this;
	d->vt = vterm_new(m_rows, m_columns);
	vterm_set_utf8(d->vt, 1);
	vterm_output_set_callback(d->vt, &Impl::output, this);
	d->state = vterm_obtain_state(d->vt);
	d->screen = vterm_obtain_screen(d->vt);
	static const VTermScreenCallbacks callbacks = {
		nullptr, nullptr, &Impl::moveCursor, &Impl::setProperty, &Impl::bell, nullptr,
		&Impl::pushLine, &Impl::popLine, &Impl::clearKept,
	};
	vterm_screen_set_callbacks(d->screen, &callbacks, this);
	vterm_screen_enable_altscreen(d->screen, 1);
	vterm_screen_enable_reflow(d->screen, true);
	vterm_screen_reset(d->screen, 1);
	for (int i = 0; i < 16; ++i) {
		VTermColor colour;
		vterm_color_rgb(&colour, uint8_t(qRed(kPalette[i])), uint8_t(qGreen(kPalette[i])), uint8_t(qBlue(kPalette[i])));
		vterm_state_set_palette_color(d->state, i, &colour);
	}
}

Terminal::~Terminal()
{
	vterm_free(d->vt);
}

void Terminal::resize(int columns, int rows)
{
	columns = qBound(2, columns, kMaxColumns);
	rows = qBound(1, rows, kMaxRows);
	if (columns == m_columns && rows == m_rows)
		return;
	m_columns = columns;
	m_rows = rows;
	vterm_set_size(d->vt, rows, columns);
	vterm_screen_flush_damage(d->screen);
	emit sizeChanged(columns, rows);
	emit changed();
}

void Terminal::write(const QByteArray &bytes)
{
	if (bytes.isEmpty())
		return;
	vterm_input_write(d->vt, bytes.constData(), size_t(bytes.size()));
	vterm_screen_flush_damage(d->screen);
	emit changed();
}

void Terminal::reset()
{
	vterm_screen_reset(d->screen, 1);
	m_kept.clear();
	m_title.clear();
	emit changed();
}

QList<TerminalCell> Terminal::line(int row) const
{
	if (row < 0) {
		const qsizetype index = qsizetype(m_kept.size()) + row;
		return index >= 0 ? m_kept[size_t(index)] : QList<TerminalCell>();
	}
	QList<TerminalCell> cells;
	if (row >= m_rows)
		return cells;
	cells.reserve(m_columns);
	for (int column = 0; column < m_columns; ++column) {
		VTermScreenCell cell;
		vterm_screen_get_cell(d->screen, VTermPos{row, column}, &cell);
		cells.append(d->convert(cell));
	}
	return cells;
}

QString Terminal::lineText(int row) const
{
	QString text;
	const QList<TerminalCell> cells = line(row);
	for (const TerminalCell &cell : cells) {
		if (cell.width == 0)
			continue;
		text += cell.chars[0] ? cell.text() : QStringLiteral(" ");
	}
	qsizetype end = text.size();
	while (end > 0 && text.at(end - 1) == QLatin1Char(' '))
		--end;
	text.truncate(end);
	return text;
}

QString Terminal::text(int firstRow, int lastRow) const
{
	firstRow = qMax(firstRow, -keptLines());
	lastRow = qMin(lastRow, m_rows - 1);
	QStringList lines;
	for (int row = firstRow; row <= lastRow; ++row)
		lines.append(lineText(row));
	return lines.join(QLatin1Char('\n'));
}

bool Terminal::lineContinues(int row) const
{
	if (row >= m_rows - 1)
		return false;
	if (row >= -1) {
		const VTermLineInfo *next = vterm_state_get_lineinfo(d->state, row + 1);
		return next && next->continuation;
	}
	// A kept line does not say; one that fills the screen's width most likely went on.
	return line(row).size() >= m_columns;
}

void Terminal::key(int key, Qt::KeyboardModifiers modifiers, const QString &text)
{
	const bool control = modifiers & Qt::ControlModifier, alt = modifiers & Qt::AltModifier;
	VTermKey named = VTERM_KEY_NONE;
	// libvterm writes these keys with Shift or Control in a newer notation that shells do not
	// read (they print it), so those two are left off where the plain key is what is meant.
	Qt::KeyboardModifiers passed = modifiers;
	switch (key) {
	case Qt::Key_Return:
	case Qt::Key_Enter: named = VTERM_KEY_ENTER; passed &= Qt::AltModifier; break;
	case Qt::Key_Backspace: named = VTERM_KEY_BACKSPACE; passed &= Qt::AltModifier; break;
	case Qt::Key_Escape: named = VTERM_KEY_ESCAPE; passed &= Qt::AltModifier; break;
	case Qt::Key_Tab: named = VTERM_KEY_TAB; passed &= Qt::ShiftModifier; break;
	case Qt::Key_Backtab: named = VTERM_KEY_TAB; passed = Qt::ShiftModifier; break;
	case Qt::Key_Up: named = VTERM_KEY_UP; break;
	case Qt::Key_Down: named = VTERM_KEY_DOWN; break;
	case Qt::Key_Left: named = VTERM_KEY_LEFT; break;
	case Qt::Key_Right: named = VTERM_KEY_RIGHT; break;
	case Qt::Key_Insert: named = VTERM_KEY_INS; break;
	case Qt::Key_Delete: named = VTERM_KEY_DEL; break;
	case Qt::Key_Home: named = VTERM_KEY_HOME; break;
	case Qt::Key_End: named = VTERM_KEY_END; break;
	case Qt::Key_PageUp: named = VTERM_KEY_PAGEUP; break;
	case Qt::Key_PageDown: named = VTERM_KEY_PAGEDOWN; break;
	default:
		if (key >= Qt::Key_F1 && key <= Qt::Key_F35)
			named = VTermKey(VTERM_KEY_FUNCTION(key - Qt::Key_F1 + 1));
		break;
	}
	if (named != VTERM_KEY_NONE) {
		vterm_keyboard_key(d->vt, named, modifiersOf(passed));
		return;
	}

	// The keys that type. With Control they are the control characters, as every terminal
	// sends them. Control and Alt together with a printable character is AltGr on Windows,
	// which types that character.
	const bool printable = !text.isEmpty() && text.at(0).unicode() >= 0x20 && text.at(0).unicode() != 0x7f;
#ifdef Q_OS_MACOS
	const bool meta = false; // Option types characters of its own on a Mac
#else
	const bool meta = alt && !control;
#endif
	if (control && !(alt && printable)) {
		int code = -1;
		if (key >= Qt::Key_A && key <= Qt::Key_Z)
			code = key - Qt::Key_A + 1;
		else if (key == Qt::Key_Space || key == Qt::Key_At || key == Qt::Key_2)
			code = 0;
		else if (key == Qt::Key_BracketLeft)
			code = 0x1b;
		else if (key == Qt::Key_Backslash)
			code = 0x1c;
		else if (key == Qt::Key_BracketRight)
			code = 0x1d;
		else if (key == Qt::Key_AsciiCircum || key == Qt::Key_6)
			code = 0x1e;
		else if (key == Qt::Key_Underscore || key == Qt::Key_Minus || key == Qt::Key_Slash)
			code = 0x1f;
		else if (key == Qt::Key_Question)
			code = 0x7f;
		if (code >= 0) {
			QByteArray bytes;
			if (alt)
				bytes.append('\x1b');
			bytes.append(char(code));
			d->raw(bytes);
		}
		return;
	}
	if (!printable)
		return;
	QByteArray bytes = text.toUtf8();
	if (meta)
		bytes.prepend('\x1b');
	d->raw(bytes);
}

void Terminal::paste(const QString &text)
{
	if (text.isEmpty())
		return;
	// A terminal's Enter is a carriage return, whatever the text's line ends are.
	QString typed = text;
	typed.replace(QStringLiteral("\r\n"), QStringLiteral("\r"));
	typed.replace(QLatin1Char('\n'), QLatin1Char('\r'));
	vterm_keyboard_start_paste(d->vt);
	d->raw(typed.toUtf8());
	vterm_keyboard_end_paste(d->vt);
}

void Terminal::send(const QByteArray &bytes)
{
	if (!bytes.isEmpty())
		d->raw(bytes);
}

void Terminal::mouseMove(int column, int row, Qt::KeyboardModifiers modifiers)
{
	vterm_mouse_move(d->vt, row, column, modifiersOf(modifiers));
}

void Terminal::mouseButton(int button, bool pressed, Qt::KeyboardModifiers modifiers)
{
	vterm_mouse_button(d->vt, button, pressed, modifiersOf(modifiers));
}

void Terminal::setFocused(bool focused)
{
	if (focused)
		vterm_state_focus_in(d->state);
	else
		vterm_state_focus_out(d->state);
}

} // namespace kvmux
