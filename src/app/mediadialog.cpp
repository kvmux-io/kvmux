// SPDX-License-Identifier: Apache-2.0
#include "mediadialog.h"

#include "core/device.h"

#include <QDialogButtonBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

using namespace kvmux;

MediaDialog::MediaDialog(Device *device, QWidget *parent) : QDialog(parent), m_device(device)
{
	setWindowTitle(tr("Virtual Media - %1").arg(device->config().name));
	resize(520, 480);

	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(20, 18, 20, 16);
	layout->setSpacing(10);

	m_drive = new QLabel(this);
	m_drive->setObjectName(QStringLiteral("mediaDrive"));
	m_drive->setWordWrap(true);
	layout->addWidget(m_drive);

	m_images = new QListWidget(this);
	m_images->setObjectName(QStringLiteral("mediaImages"));
	m_images->setAccessibleName(tr("Files on the device"));
	m_images->setSpacing(3);
	layout->addWidget(m_images, 1);

	m_store = new QLabel(this);
	m_store->setObjectName(QStringLiteral("mediaStore"));
	layout->addWidget(m_store);

	auto *actions = new QHBoxLayout;
	m_insert = new QPushButton(tr("Mount Image as CD"), this);
	m_insert->setObjectName(QStringLiteral("mediaInsert"));
	m_insert->setProperty("role", "primary");
	m_insert->setToolTip(tr("The machine gets the selected image as a CD."));
	m_share = new QPushButton(tr("Share Files as USB Drive"), this);
	m_share->setObjectName(QStringLiteral("mediaShare"));
	m_share->setToolTip(tr("The machine gets all the files here as a USB flash drive, and may change them."));
	m_eject = new QPushButton(tr("Disconnect"), this);
	m_eject->setObjectName(QStringLiteral("mediaEject"));
	m_upload = new QPushButton(tr("Upload..."), this);
	m_upload->setObjectName(QStringLiteral("mediaUpload"));
	m_remove = new QPushButton(tr("Delete"), this);
	m_remove->setObjectName(QStringLiteral("mediaRemove"));
	m_remove->setProperty("role", "danger");
	actions->addWidget(m_insert);
	actions->addWidget(m_share);
	actions->addWidget(m_eject);
	actions->addStretch(1);
	actions->addWidget(m_upload);
	actions->addWidget(m_remove);
	layout->addLayout(actions);

	auto *uploading = new QHBoxLayout;
	m_progress = new QProgressBar(this);
	m_progress->setObjectName(QStringLiteral("mediaProgress"));
	m_cancelUpload = new QPushButton(tr("Cancel Upload"), this);
	uploading->addWidget(m_progress, 1);
	uploading->addWidget(m_cancelUpload);
	layout->addLayout(uploading);

	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
	layout->addWidget(buttons);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

	connect(m_insert, &QPushButton::clicked, this, &MediaDialog::insert);
	connect(m_share, &QPushButton::clicked, this, [this] { if (m_device) m_device->shareMediaStore(); });
	connect(m_eject, &QPushButton::clicked, this, [this] { if (m_device) m_device->ejectMedia(); });
	connect(m_upload, &QPushButton::clicked, this, &MediaDialog::upload);
	connect(m_remove, &QPushButton::clicked, this, &MediaDialog::remove);
	connect(m_cancelUpload, &QPushButton::clicked, this, [this] { if (m_device) m_device->cancelMediaUpload(); });
	connect(m_images, &QListWidget::currentItemChanged, this, &MediaDialog::showState);

	connect(device, &Device::mediaChanged, this, &MediaDialog::showState);
	connect(device, &Device::mediaFailed, this, [this](const QString &message) { QMessageBox::warning(this, windowTitle(), message); });
	connect(device, &QObject::destroyed, this, &QDialog::reject);

	// Others change the drive too (the device's own web page): look again now and then.
	auto *again = new QTimer(this);
	again->setInterval(3000);
	connect(again, &QTimer::timeout, this, [this] {
		if (m_device && !m_device->mediaState().working)
			m_device->refreshMedia();
	});
	again->start();

	showState();
	device->refreshMedia();
}

QString MediaDialog::selectedImage() const
{
	const QListWidgetItem *item = m_images->currentItem();
	return item ? item->data(Qt::UserRole).toString() : QString();
}

void MediaDialog::showState()
{
	if (!m_device)
		return;
	const MediaState media = m_device->mediaState();
	const QLocale locale;

	if (!media.known)
		m_drive->setText(tr("Asking the device..."));
	else if (!media.available)
		m_drive->setText(tr("This device offers no virtual drive now."));
	else if (media.shared)
		m_drive->setText(tr("The machine has the device's files as a USB drive. They are listed again after Disconnect."));
	else if (media.connected)
		m_drive->setText(tr("The machine sees %1 as a CD.").arg(media.image));
	else
		m_drive->setText(tr("The machine sees no drive from this device."));
	m_store->setText(media.known && !media.shared ? tr("%1 free of %2 on the device").arg(locale.formattedDataSize(media.storeFree), locale.formattedDataSize(media.storeSize)) : QString());

	// The list, keeping the selection; rebuilt only when it differs, so it does not flicker.
	QStringList rows;
	for (const MediaImage &image : media.images)
		rows.append(QStringLiteral("%1\n%2%3").arg(image.name, locale.formattedDataSize(image.size), image.complete ? QString() : tr(", incomplete")));
	QStringList shown;
	for (int row = 0; row < m_images->count(); ++row)
		shown.append(m_images->item(row)->text());
	if (rows != shown) {
		const QString selected = selectedImage().isEmpty() ? media.image : selectedImage();
		const QSignalBlocker blocker(m_images);
		m_images->clear();
		for (int row = 0; row < rows.size(); ++row) {
			auto *item = new QListWidgetItem(rows.at(row), m_images);
			item->setData(Qt::UserRole, media.images.at(row).name);
			if (media.images.at(row).name == selected)
				m_images->setCurrentItem(item);
		}
	}

	const bool idle = media.known && media.available && !media.working && !media.busy;
	const QString selected = selectedImage();
	// Only what the device has; before it has told, neither.
	m_insert->setVisible(media.canInsert);
	m_share->setVisible(media.canShare);
	m_insert->setEnabled(idle && !selected.isEmpty() && !(media.connected && selected == media.image));
	m_share->setEnabled(idle && !media.shared);
	m_eject->setEnabled(idle && (media.connected || media.shared));
	// While the machine has the store, the device cannot touch it.
	m_upload->setEnabled(idle && !media.shared);
	// The image the machine sees cannot go.
	m_remove->setEnabled(idle && !selected.isEmpty() && !(media.connected && selected == media.image));

	const bool uploading = !media.uploading.isEmpty();
	m_progress->setVisible(uploading);
	m_cancelUpload->setVisible(uploading);
	if (uploading) {
		m_progress->setRange(0, 1000);
		m_progress->setValue(media.uploadTotal > 0 ? int(media.uploadDone * 1000 / media.uploadTotal) : 0);
		m_progress->setFormat(tr("%1: %p%").arg(media.uploading));
	}
}

void MediaDialog::insert()
{
	if (m_device && !selectedImage().isEmpty())
		m_device->insertMedia(selectedImage());
}

void MediaDialog::upload()
{
	const QString file = QFileDialog::getOpenFileName(this, tr("Upload a File"), {}, tr("All files (*);;Disk images (*.iso *.img)"));
	if (file.isEmpty() || !m_device)
		return;
	m_device->uploadMedia(file);
}

void MediaDialog::remove()
{
	const QString image = selectedImage();
	if (image.isEmpty() || !m_device)
		return;
	if (QMessageBox::question(this, windowTitle(), tr("Delete %1 from the device?").arg(image)) == QMessageBox::Yes)
		m_device->removeMedia(image);
}
