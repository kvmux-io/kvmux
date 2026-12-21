// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QWidget>

class QLabel;
class QPushButton;
class QVBoxLayout;

// A page of the main window that edits one thing, in the place of the device list: a way back
// and a title on top, the fields below, in a column that scrolls when the window is small.
// Going back with something changed asks whether to keep it.
class EditPage : public QWidget {
	Q_OBJECT
public:
	// backText names where Back leads ("Devices"); saveText is the button that keeps the changes.
	EditPage(const QString &title, const QString &backText, const QString &saveText, QWidget *parent = nullptr);

	// Leaves the page, asking first when something was changed.
	void goBack();

signals:
	void closed(); // left without keeping anything; the owner shows what was there before

protected:
	QVBoxLayout *body() const { return m_body; } // the fields go here
	QPushButton *saveButton() const { return m_save; }
	virtual bool isChanged() const = 0;
	// Checks what was entered and hands it on (a signal of the page's own). False: something
	// is missing, the person was told, and the page stays.
	virtual bool save() = 0;
	void keyPressEvent(QKeyEvent *event) override;

private:
	QVBoxLayout *m_body = nullptr;
	QPushButton *m_save = nullptr;
};
