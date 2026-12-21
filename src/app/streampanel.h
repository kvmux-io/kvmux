// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QHash>
#include <QPointer>
#include <QWidget>

class QFormLayout;
class QSpinBox;
namespace kvmux {
class Device;
}

// The stream settings of one device (Capability::StreamSettings), in the session's pane: a
// number field for each. A change goes to the device a moment after the last edit; the fields
// then show what the device made of it. The settings are the device's own, so they hold for
// everyone who watches it, and stay after this session.
class StreamPanel : public QWidget {
	Q_OBJECT
public:
	explicit StreamPanel(kvmux::Device *device, QWidget *parent = nullptr);

protected:
	void hideEvent(QHideEvent *event) override;

private:
	void showSettings();
	void sendWaiting();

	QPointer<kvmux::Device> m_device;
	QFormLayout *m_form = nullptr;
	QHash<QString, QSpinBox *> m_fields;
	QHash<QString, int> m_waiting; // edited, not yet sent
};
