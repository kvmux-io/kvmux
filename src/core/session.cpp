// SPDX-License-Identifier: Apache-2.0
#include "core/session.h"

namespace kvmux {

Session::Session(Device *device, QObject *parent) : QObject(parent), m_device(device), m_feed(device), m_recorder(device, &m_feed)
{
	device->setParent(this);
	if (device->capabilities().testFlag(Capability::Terminal)) {
		m_terminal = new Terminal(this);
		connect(device, &Device::terminalOutput, m_terminal, &Terminal::write);
		connect(m_terminal, &Terminal::output, device, &Device::sendTerminalInput);
		connect(m_terminal, &Terminal::sizeChanged, device, &Device::setTerminalSize);
		device->setTerminalSize(m_terminal->columns(), m_terminal->rows());
	}
	device->startVideo();
	device->open();
}

Session::~Session()
{
	m_recorder.stop(); // the file is whole before the device goes
	// In silence: the last state change would reach listeners that are already going.
	m_device->blockSignals(true);
	m_device->close();
}

void Session::setControl(Control control)
{
	if (m_control == control)
		return;
	m_control = control;
	emit changed();
}

void Session::setPersonAttached(bool attached)
{
	if (m_person == attached)
		return;
	m_person = attached;
	// Whoever is alone has control: a person who arrives first, an agent the person leaves.
	if (attached && !m_agent)
		m_control = Control::Person;
	if (!attached && m_agent)
		m_control = Control::Agent;
	afterChange();
}

void Session::setAgentAttached(bool attached)
{
	if (m_agent == attached)
		return;
	m_agent = attached;
	if (attached && !m_person)
		m_control = Control::Agent;
	if (!attached)
		m_control = Control::Person;
	afterChange();
}

bool Session::agentMayAct()
{
	return m_agent && m_control == Control::Agent;
}

void Session::afterChange()
{
	emit changed();
	if (!m_person && !m_agent)
		emit unused();
}

} // namespace kvmux
