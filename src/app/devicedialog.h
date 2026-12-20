// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/types.h"

#include <QDialog>
#include <QHash>

class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;

// Adds or edits one saved device. The fields follow the chosen type: each driver names the
// settings of its own (DriverRegistry::Field).
class DeviceDialog : public QDialog {
	Q_OBJECT
public:
	// config with an empty id: a new device.
	explicit DeviceDialog(const kvmux::DeviceConfig &config, QWidget *parent = nullptr);

	kvmux::DeviceConfig config() const;
	// The password typed. Empty when editing means "keep the one stored".
	QString password() const;

	void accept() override;

private:
	void driverChanged();
	void showActionCount();
	static QString fieldValue(const QWidget *field);

	kvmux::DeviceConfig m_config;
	QFormLayout *m_form = nullptr;
	QLineEdit *m_name = nullptr;
	QComboBox *m_driver = nullptr;
	QLineEdit *m_url = nullptr;
	QLineEdit *m_user = nullptr;
	QLabel *m_userHint = nullptr;
	QLineEdit *m_password = nullptr;
	QLabel *m_actions = nullptr;
	QHash<QString, QWidget *> m_fields; // the driver's own settings, by key: a line or a list of choices
	QString m_defaultUser;                // of the type chosen before, to tell an untouched field
};
