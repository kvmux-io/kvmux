// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QDialog>
#include <QPointer>

class QLabel;
class QListWidget;
class QProgressBar;
class QPushButton;
namespace kvmux {
class Device;
}

// Virtual media of one device (Capability::VirtualMedia): the files in the device's store, and
// the two ways the machine gets them, of which the dialog shows those the device has: one
// image as a CD, or the whole store as a flash drive.
class MediaDialog : public QDialog {
	Q_OBJECT
public:
	explicit MediaDialog(kvmux::Device *device, QWidget *parent = nullptr);

private:
	void showState();
	void insert();
	void upload();
	void remove();
	QString selectedImage() const;

	QPointer<kvmux::Device> m_device;
	QLabel *m_drive = nullptr;
	QLabel *m_store = nullptr;
	QListWidget *m_images = nullptr;
	QPushButton *m_insert = nullptr;
	QPushButton *m_share = nullptr;
	QPushButton *m_eject = nullptr;
	QPushButton *m_upload = nullptr;
	QPushButton *m_remove = nullptr;
	QProgressBar *m_progress = nullptr;
	QPushButton *m_cancelUpload = nullptr;
};
