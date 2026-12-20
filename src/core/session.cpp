// SPDX-License-Identifier: Apache-2.0
#include "core/session.h"

namespace kvmux {

Session::Session(Device *device, QObject *parent) : QObject(parent), m_device(device), m_feed(device)
{
	device->setParent(this);
	device->startVideo();
	device->open();
}

Session::~Session()
{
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
