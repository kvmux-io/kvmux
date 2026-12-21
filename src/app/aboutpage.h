// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "editpage.h"

class QLabel;

// What kvmux is, who made it, and what it is built from: a page of the main window, as the
// pages that edit a device are. Nothing here can be changed, so it has no button that saves.
class AboutPage : public EditPage {
	Q_OBJECT
public:
	explicit AboutPage(QWidget *parent = nullptr);

protected:
	bool isChanged() const override { return false; }
	bool save() override { return true; }

private:
	void showText();

	QLabel *m_text = nullptr;
};
