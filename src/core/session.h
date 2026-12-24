// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/device.h"
#include "core/recorder.h"
#include "core/terminal/terminal.h"
#include "core/videofeed.h"

#include <QObject>

namespace kvmux {

// One open device and its pictures, shared by everyone who uses it: a person's window, an agent
// (through the MCP server), or both at once.
//
// When both are there, exactly one of them has control: its keyboard and mouse go to the device,
// the other's do not. An agent has control until the person takes it; the person keeps it until
// they give it back or leave.
class Session : public QObject {
	Q_OBJECT
public:
	enum class Control { Person, Agent };
	Q_ENUM(Control)

	// Takes the device, starts its video and opens it.
	explicit Session(Device *device, QObject *parent = nullptr);
	~Session() override;

	Device *device() const { return m_device; }
	VideoFeed *feed() { return &m_feed; }
	// Records what the device shows, for whoever uses the session.
	Recorder *recorder() { return &m_recorder; }
	// The screen of a text console (Capability::Terminal), shared like the pictures: what a
	// person sees in a window is what an agent reads. Null for a device with pictures.
	Terminal *terminal() const { return m_terminal; }
	QString id() const { return m_device->config().id; }

	Control control() const { return m_control; }
	void setControl(Control control);

	// Who is there. A window attaches the person, the MCP server the agent.
	bool personAttached() const { return m_person; }
	bool agentAttached() const { return m_agent; }
	void setPersonAttached(bool attached);
	void setAgentAttached(bool attached);

	// True when the agent's input may go to the device now. It takes control when nobody else
	// has it.
	bool agentMayAct();

signals:
	void changed(); // control, or who is attached
	void unused();  // nobody is attached any more

private:
	void afterChange();

	Device *m_device = nullptr;
	VideoFeed m_feed;
	Recorder m_recorder;
	Terminal *m_terminal = nullptr;
	Control m_control = Control::Person;
	bool m_person = false;
	bool m_agent = false;
};

} // namespace kvmux
