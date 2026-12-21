// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QFrame>
#include <QList>
#include <QString>
#include <functional>

class QCheckBox;
class QHBoxLayout;
class QLineEdit;
class QLabel;

// A question or a warning at the top of a window, in place of a dialog. A window has one bar;
// a new notice replaces the one showing.
class NoticeBar : public QFrame
{
	Q_OBJECT

public:
	struct Choice
	{
		QString text;
		QString role; // "primary", "danger" or none
		std::function<void()> run; // may be empty
		bool cancel = false; // the choice Escape stands for
	};

	// overlay: the bar lies over the top of its parent instead of taking a place in a layout.
	explicit NoticeBar(QWidget *parent, bool overlay = false);

	// The bar of the window a widget is in, or null.
	static NoticeBar *of(QWidget *widget);
	// Shows a warning in the widget's window: in its bar, or as a dialog where it has none.
	static void warn(QWidget *from, const QString &text);
	static void tell(QWidget *from, const QString &text);

	void ask(const QString &text, const QList<Choice> &choices, bool warning = false);
	// A question with a field to type in, and a check box where checkText is not empty.
	// accept gets what was typed and the check box's state.
	void askInput(const QString &text, bool password, const QString &initial, const QString &checkText,
		const QString &acceptText, std::function<void(const QString &typed, bool checked)> accept);
	// A widget around the bar that shows and hides with it.
	void setHolder(QWidget *holder) { m_holder = holder; }
	void dismiss(); // as Escape: runs the cancel choice

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	void place();
	void finish(const std::function<void()> &run);

	bool m_overlay = false;
	QWidget *m_holder = nullptr;
	bool m_inputWanted = false;
	QLabel *m_text = nullptr;
	QLineEdit *m_edit = nullptr;
	QCheckBox *m_check = nullptr;
	QHBoxLayout *m_buttons = nullptr;
	std::function<void()> m_cancel;
};
