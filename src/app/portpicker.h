// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "core/types.h"

#include <QDialog>

class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
namespace kvmux {
class Device;
}

// Lets a person choose one of the machines behind a device that has several and names none
// (DriverRegistry::Driver::portField): the guests of a hypervisor. It connects with a device of
// its own, which lists them and shows no picture.
class PortPicker : public QDialog {
	Q_OBJECT
public:
	// config: the saved device, with its password.
	explicit PortPicker(const kvmux::DeviceConfig &config, QWidget *parent = nullptr);
	~PortPicker() override;

	// The choice, once accepted.
	QString portId() const { return m_portId; }
	QString portName() const { return m_portName; }
	// Set when the person trusted a certificate here: save it with the device.
	QByteArray trustedFingerprint() const { return m_trusted; }

	void accept() override;

private:
	void showState();
	void showPorts();
	void applyFilter();
	void askAboutCertificate(const QByteArray &sha256, const QString &details);

	kvmux::Device *m_device = nullptr;
	QLabel *m_status = nullptr;
	QLineEdit *m_filter = nullptr;
	QListWidget *m_list = nullptr;
	QPushButton *m_ok = nullptr;
	QPushButton *m_refresh = nullptr;
	QString m_portId;
	QString m_portName;
	QByteArray m_trusted;
};
