#pragma once

#include "core/types.h"

#include <QDialog>

class QComboBox;
class QLineEdit;

// Adds or edits one saved device.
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
	kvmux::DeviceConfig m_config;
	QLineEdit *m_name = nullptr;
	QComboBox *m_driver = nullptr;
	QLineEdit *m_url = nullptr;
	QLineEdit *m_user = nullptr;
	QLineEdit *m_password = nullptr;
};
