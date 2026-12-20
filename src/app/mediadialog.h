#pragma once

#include <QDialog>
#include <QPointer>

class QCheckBox;
class QLabel;
class QListWidget;
class QProgressBar;
class QPushButton;
class QRadioButton;
namespace kvmux {
class Device;
}

// Virtual media of one device (Capability::VirtualMedia): the images in the device's store,
// and the drive that shows one of them to the machine as a CD or a flash drive.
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
	QRadioButton *m_asCd = nullptr;
	QRadioButton *m_asFlash = nullptr;
	QCheckBox *m_writable = nullptr;
	QPushButton *m_insert = nullptr;
	QPushButton *m_eject = nullptr;
	QPushButton *m_upload = nullptr;
	QPushButton *m_remove = nullptr;
	QProgressBar *m_progress = nullptr;
	QPushButton *m_cancelUpload = nullptr;
};
