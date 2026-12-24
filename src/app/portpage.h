// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "editpage.h"

#include "core/types.h"

class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
namespace kvmux {
class Device;
}

// A page of the main window that lets a person choose one of the machines behind a device that
// has several and names none (DriverRegistry::Driver::portField): the guests of a hypervisor.
// It connects with a device of its own, which lists them and shows no picture.
class PortPage : public EditPage {
	Q_OBJECT
public:
	// config: the saved device, with its password.
	explicit PortPage(const kvmux::DeviceConfig &config, QWidget *parent = nullptr);
	~PortPage() override;

signals:
	// settings: what goes with the machine (PortInfo::settings).
	void chosen(const QString &portId, const QString &portName, const QVariantMap &settings);
	// The person trusted a certificate here: save it with the device.
	void certificateTrusted(const QByteArray &sha256);

protected:
	bool isChanged() const override { return false; }
	bool save() override;

private:
	void showState();
	void showPorts();
	void applyFilter();
	void askAboutCertificate(const QByteArray &sha256, const QString &details);

	kvmux::Device *m_device = nullptr;
	QLabel *m_status = nullptr;
	QLineEdit *m_filter = nullptr;
	QListWidget *m_list = nullptr;
	QPushButton *m_refresh = nullptr;
};
