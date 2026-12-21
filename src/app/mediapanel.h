// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QPointer>
#include <QTimer>
#include <QWidget>

class QLabel;
class QListWidget;
class QProgressBar;
class QPushButton;
namespace kvmux {
class Device;
}

// Virtual media of one device (Capability::VirtualMedia), in the session's pane: the files in
// the device's store, and the ways the machine gets them, of which the panel shows those the
// device has: one disk image as a CD or a flash drive, or the whole store as a flash drive.
class MediaPanel : public QWidget {
	Q_OBJECT
public:
	explicit MediaPanel(kvmux::Device *device, QWidget *parent = nullptr);

protected:
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;

private:
	void showState();
	void upload();
	void remove();
	QString selectedImage() const;

	QPointer<kvmux::Device> m_device;
	QLabel *m_drive = nullptr;
	QLabel *m_store = nullptr;
	QLabel *m_problem = nullptr;
	QListWidget *m_images = nullptr;
	QPushButton *m_insert = nullptr;
	QPushButton *m_share = nullptr;
	QPushButton *m_eject = nullptr;
	QPushButton *m_upload = nullptr;
	QPushButton *m_remove = nullptr;
	QProgressBar *m_progress = nullptr;
	QPushButton *m_cancelUpload = nullptr;
	QTimer m_again; // others change the drive too (the device's own web page)
};
