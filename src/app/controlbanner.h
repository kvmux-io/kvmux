// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QFrame>

class QLabel;
class QPushButton;

// The notice over the picture while an agent uses the device too. While the agent has control
// it is large, with the one button that matters: Take Control. Once the person has control it
// shrinks to a small reminder with the way back.
class ControlBanner : public QFrame {
	Q_OBJECT
public:
	enum class State { Hidden, AgentHasControl, PersonHasControl };

	explicit ControlBanner(QWidget *parent);

	void setState(State state);
	void place(); // top centre of the parent; call when the parent's size changes

signals:
	void takeControlRequested();
	void giveControlRequested();

private:
	State m_state = State::Hidden;
	QLabel *m_text = nullptr;
	QPushButton *m_button = nullptr;
};
