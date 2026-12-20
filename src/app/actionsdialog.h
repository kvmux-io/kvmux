// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/types.h"

#include <QDialog>

#include <functional>

class QListWidget;
class QPushButton;

// The actions of one device (kvmux::DeviceAction): add, change, remove, and try one. The
// caller saves what actions() gives when the dialog is accepted.
class ActionsDialog : public QDialog {
	Q_OBJECT
public:
	explicit ActionsDialog(const kvmux::DeviceConfig &device, QWidget *parent = nullptr);

	QList<kvmux::DeviceAction> actions() const { return m_device.actions; }

private:
	void showList();
	void edit(int row); // -1: a new one

	kvmux::DeviceConfig m_device;
	QListWidget *m_list = nullptr;
	QPushButton *m_edit = nullptr, *m_remove = nullptr, *m_run = nullptr;
};

// Runs one action for a person at window: asks first when the action wants that, and tells
// the outcome through say (a status line); a failure also gets a message box.
void runDeviceAction(QWidget *window, const kvmux::DeviceConfig &device, const kvmux::DeviceAction &action,
	std::function<void(const QString &message)> say);
