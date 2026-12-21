// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QFrame>
#include <QStringList>

class QPropertyAnimation;
class QStackedWidget;
class QTabBar;

// The pane that slides in over the right of a session's picture, with what used to be windows
// of their own: virtual media, stream settings, recording, the device's actions. It is part of
// the session window, so it is there in full screen too. While it has the keyboard, no key
// and no click in it reaches the device. A click on the picture beside it closes it, and that
// click does not reach the device either.
class SidePane : public QFrame {
	Q_OBJECT
public:
	explicit SidePane(QWidget *over);

	void addSection(const QString &id, const QString &title, QWidget *content);
	bool hasSection(const QString &id) const { return m_ids.contains(id); }
	// Slides in, showing that section; an empty id keeps the one shown last.
	void open(const QString &id = {});
	void close();
	void toggle();
	bool isOpen() const { return m_open; }
	void place(); // after the picture changed its size

signals:
	void closed(); // the keyboard goes back to the picture

protected:
	void keyPressEvent(QKeyEvent *event) override;
	void keyReleaseEvent(QKeyEvent *event) override;
	void wheelEvent(QWheelEvent *event) override;
	bool focusNextPrevChild(bool next) override; // Tab stays in the pane
	bool eventFilter(QObject *watched, QEvent *event) override; // a click beside the pane closes it

private:
	int paneWidth() const;

	QStringList m_ids;
	QTabBar *m_tabs = nullptr;
	QStackedWidget *m_stack = nullptr;
	QPropertyAnimation *m_slide = nullptr;
	bool m_open = false;
	bool m_swallowRelease = false;
};
