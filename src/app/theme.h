// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QColor>
#include <QObject>

class QApplication;

// kvmux's colours and style sheet, for the whole application: dark or light, following the
// system unless the person chose one. Widgets that paint themselves ask for the colours here.
class Theme : public QObject {
	Q_OBJECT
public:
	enum class Choice { System, Light, Dark };

	struct Colours {
		QColor window, surface, raised, hover, border;
		QColor text, secondary, faint;
		QColor accent, accentHover, onAccent;
		QColor ok, warning, danger, agent;
	};

	static Theme *instance();

	// Once, at start: sets the style, and applies the saved choice.
	void install(QApplication *app);

	Choice choice() const { return m_choice; }
	void setChoice(Choice choice); // saved for the next start
	bool isDark() const { return m_dark; }
	const Colours &colours() const { return m_colours; }

signals:
	void changed();

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	void apply();

	QApplication *m_app = nullptr;
	Choice m_choice = Choice::System;
	bool m_dark = true;
	Colours m_colours;
};
