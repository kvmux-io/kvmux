// SPDX-License-Identifier: Apache-2.0
#include "streamdialog.h"

#include "core/device.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

using namespace kvmux;

StreamDialog::StreamDialog(Device *device, QWidget *parent) : QDialog(parent), m_device(device)
{
	setWindowTitle(tr("Stream Settings: %1").arg(device->config().name));
	auto *layout = new QVBoxLayout(this);
	auto *note = new QLabel(tr("These are settings of the device itself: they hold for everyone who watches it, and they stay."));
	note->setWordWrap(true);
	layout->addWidget(note);
	m_form = new QFormLayout;
	layout->addLayout(m_form);
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
	// Enter in a number field ends the number, not the dialog.
	for (QAbstractButton *button : buttons->buttons()) {
		if (auto *push = qobject_cast<QPushButton *>(button)) {
			push->setAutoDefault(false);
			push->setDefault(false);
		}
	}
	connect(this, &QDialog::finished, this, &StreamDialog::sendWaiting); // a change made just before closing
	layout->addWidget(buttons);
	connect(device, &Device::streamSettingsChanged, this, &StreamDialog::showSettings);
	showSettings();
}

void StreamDialog::sendWaiting()
{
	const QHash<QString, int> waiting = std::exchange(m_waiting, {});
	for (auto it = waiting.cbegin(); m_device && it != waiting.cend(); ++it)
		m_device->setStreamSetting(it.key(), it.value());
}

void StreamDialog::showSettings()
{
	if (!m_device)
		return;
	for (const StreamSetting &setting : m_device->streamSettings()) {
		QSpinBox *field = m_fields.value(setting.id);
		if (!field) {
			field = new QSpinBox;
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
			connect(wait, &QTimer::timeout, this, &StreamDialog::sendWaiting);
			auto *label = new QLabel(setting.name);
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
