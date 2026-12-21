// SPDX-License-Identifier: Apache-2.0
#include "streampanel.h"

#include "core/device.h"

#include <QFormLayout>
#include <QLabel>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

using namespace kvmux;

StreamPanel::StreamPanel(Device *device, QWidget *parent) : QWidget(parent), m_device(device)
{
	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(14, 12, 14, 12);
	layout->setSpacing(12);
	auto *note = new QLabel(tr("These are settings of the device itself: they hold for everyone who watches it, and they stay."), this);
	note->setObjectName(QStringLiteral("hint"));
	note->setWordWrap(true);
	layout->addWidget(note);
	m_form = new QFormLayout;
	m_form->setHorizontalSpacing(14);
	m_form->setVerticalSpacing(10);
	layout->addLayout(m_form);
	layout->addStretch(1);
	connect(device, &Device::streamSettingsChanged, this, &StreamPanel::showSettings);
	showSettings();
}

void StreamPanel::hideEvent(QHideEvent *event)
{
	QWidget::hideEvent(event);
	sendWaiting(); // a change made just before the pane closed
}

void StreamPanel::sendWaiting()
{
	const QHash<QString, int> waiting = std::exchange(m_waiting, {});
	for (auto it = waiting.cbegin(); m_device && it != waiting.cend(); ++it)
		m_device->setStreamSetting(it.key(), it.value());
}

void StreamPanel::showSettings()
{
	if (!m_device)
		return;
	for (const StreamSetting &setting : m_device->streamSettings()) {
		QSpinBox *field = m_fields.value(setting.id);
		if (!field) {
			field = new QSpinBox(this);
			field->setObjectName(setting.id);
			field->setRange(setting.minimum, setting.maximum);
			field->setSingleStep(qMax(1, (setting.maximum - setting.minimum) / 40));
			if (!setting.unit.isEmpty())
				field->setSuffix(QLatin1Char(' ') + setting.unit);
			field->setToolTip(setting.hint);
			field->setKeyboardTracking(false); // a typed number counts when it is whole
			// A short wait, so that holding an arrow sends the last value and not every step.
			auto *wait = new QTimer(field);
			wait->setSingleShot(true);
			wait->setInterval(500);
			connect(field, &QSpinBox::valueChanged, wait, qOverload<>(&QTimer::start));
			connect(field, &QSpinBox::valueChanged, this, [this, id = setting.id](int value) { m_waiting.insert(id, value); });
			connect(wait, &QTimer::timeout, this, &StreamPanel::sendWaiting);
			auto *label = new QLabel(setting.name, this);
			label->setToolTip(setting.hint);
			m_form->addRow(label, field);
			m_fields.insert(setting.id, field);
		}
		if (!m_waiting.contains(setting.id)) { // not over a number on its way
			const QSignalBlocker quiet(field);
			field->setValue(setting.value);
		}
	}
}
