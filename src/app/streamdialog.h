// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QDialog>
#include <QHash>
#include <QPointer>

class QFormLayout;
class QSpinBox;
namespace kvmux {
class Device;
}

// The stream settings of one device (Capability::StreamSettings): a number field for each. A
// change goes to the device a moment after the last edit; the fields then show what the device
// made of it. The settings are the device's own, so they hold for everyone who watches it, and
// stay after this session.
class StreamDialog : public QDialog {
	Q_OBJECT
public:
	explicit StreamDialog(kvmux::Device *device, QWidget *parent = nullptr);

private:
	void showSettings();
	void sendWaiting();

	QPointer<kvmux::Device> m_device;
	QFormLayout *m_form = nullptr;
	QHash<QString, QSpinBox *> m_fields;
	QHash<QString, int> m_waiting; // edited, not yet sent
};
