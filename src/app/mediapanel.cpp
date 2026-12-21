// SPDX-License-Identifier: Apache-2.0
#include "mediapanel.h"

#include "core/device.h"

#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include "noticebar.h"
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>

using namespace kvmux;

namespace {

// What a file in the store can be for the machine, by its name: a CD, a flash drive's
// content, or nothing that mounts by itself.
enum class Kind { Cd, Flash, Other };

Kind kindOf(const QString &name)
{
	if (name.endsWith(QLatin1String(".iso"), Qt::CaseInsensitive))
		return Kind::Cd;
	if (name.endsWith(QLatin1String(".img"), Qt::CaseInsensitive))
		return Kind::Flash;
	return Kind::Other;
}

} // namespace

MediaPanel::MediaPanel(Device *device, QWidget *parent) : QWidget(parent), m_device(device)
{
	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(14, 12, 14, 12);
	layout->setSpacing(10);

	m_drive = new QLabel(this);
	m_drive->setObjectName(QStringLiteral("mediaDrive"));
	m_drive->setWordWrap(true);
	layout->addWidget(m_drive);

	m_images = new QListWidget(this);
	m_images->setObjectName(QStringLiteral("mediaImages"));
	m_images->setAccessibleName(tr("Files on the device"));
	m_images->setSpacing(2);
	m_images->setMinimumHeight(180);
	layout->addWidget(m_images, 1);

	m_store = new QLabel(this);
	m_store->setObjectName(QStringLiteral("hint"));
	m_store->setAccessibleName(tr("Room on the device"));
	layout->addWidget(m_store);

	const auto button = [this](const QString &text, const char *name) {
		auto *made = new QPushButton(text, this);
		made->setObjectName(QLatin1String(name));
		made->setAutoDefault(false);
		return made;
	};
	m_insert = button(tr("Mount as CD"), "mediaInsert");
	m_insert->setProperty("role", "primary");
	m_eject = button(tr("Disconnect"), "mediaEject");
	m_share = button(tr("Share All Files as USB Drive"), "mediaShare");
	m_share->setToolTip(tr("The machine gets all the files here as a USB flash drive, and may change them."));
	m_upload = button(tr("Upload..."), "mediaUpload");
	m_remove = button(tr("Delete"), "mediaRemove");
	m_remove->setProperty("role", "danger");
	auto *first = new QHBoxLayout;
	first->addWidget(m_insert);
	first->addWidget(m_eject);
	first->addStretch(1);
	layout->addLayout(first);
	layout->addWidget(m_share, 0, Qt::AlignLeft);
	auto *files = new QHBoxLayout;
	files->addWidget(m_upload);
	files->addWidget(m_remove);
	files->addStretch(1);
	layout->addLayout(files);

	auto *uploading = new QHBoxLayout;
	m_progress = new QProgressBar(this);
	m_progress->setObjectName(QStringLiteral("mediaProgress"));
	m_cancelUpload = button(tr("Cancel"), "mediaCancelUpload");
	uploading->addWidget(m_progress, 1);
	uploading->addWidget(m_cancelUpload);
	layout->addLayout(uploading);

	// What went wrong, here and not in a window of its own.
	m_problem = new QLabel(this);
	m_problem->setObjectName(QStringLiteral("problem"));
	m_problem->setWordWrap(true);
	m_problem->hide();
	layout->addWidget(m_problem);

	connect(m_insert, &QPushButton::clicked, this, [this] {
		m_problem->hide();
		if (m_device && !selectedImage().isEmpty())
			m_device->insertMedia(selectedImage());
	});
	connect(m_share, &QPushButton::clicked, this, [this] {
		m_problem->hide();
		if (m_device)
			m_device->shareMediaStore();
	});
	connect(m_eject, &QPushButton::clicked, this, [this] {
		m_problem->hide();
		if (m_device)
			m_device->ejectMedia();
	});
	connect(m_upload, &QPushButton::clicked, this, &MediaPanel::upload);
	connect(m_remove, &QPushButton::clicked, this, &MediaPanel::remove);
	connect(m_cancelUpload, &QPushButton::clicked, this, [this] { if (m_device) m_device->cancelMediaUpload(); });
	connect(m_images, &QListWidget::currentItemChanged, this, &MediaPanel::showState);

	connect(device, &Device::mediaChanged, this, &MediaPanel::showState);
	connect(device, &Device::mediaFailed, this, [this](const QString &message) {
		m_problem->setText(message);
		m_problem->show();
	});
	connect(device, &Device::stateChanged, this, [this] {
		if (m_device && m_device->state() == Device::State::Connected && isVisible())
			m_device->refreshMedia();
	});

	m_again.setInterval(3000);
	connect(&m_again, &QTimer::timeout, this, [this] {
		if (m_device && !m_device->mediaState().working)
			m_device->refreshMedia();
	});
	showState();
}

void MediaPanel::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	m_again.start();
	if (m_device)
		m_device->refreshMedia();
}

void MediaPanel::hideEvent(QHideEvent *event)
{
	QWidget::hideEvent(event);
	m_again.stop();
}

QString MediaPanel::selectedImage() const
{
	const QListWidgetItem *item = m_images->currentItem();
	return item ? item->data(Qt::UserRole).toString() : QString();
}

void MediaPanel::showState()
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
		m_drive->setText(media.cdrom ? tr("The machine sees %1 as a CD.").arg(media.image) : tr("The machine sees %1 as a USB drive.").arg(media.image));
	else
		m_drive->setText(tr("The machine sees no drive from this device."));
	m_store->setText(media.known && !media.shared ? tr("%1 free of %2 on the device").arg(locale.formattedDataSize(media.storeFree), locale.formattedDataSize(media.storeSize)) : QString());

	// The list, keeping the selection; rebuilt only when it differs, so it does not flicker.
	QStringList rows;
	for (const MediaImage &image : media.images) {
		QString second = locale.formattedDataSize(image.size);
		if (!image.complete)
			second += tr(", incomplete");
		if (media.connected && image.name == media.image)
			second += media.cdrom ? tr("  -  the machine has it as a CD") : tr("  -  the machine has it as a USB drive");
		rows.append(image.name + QLatin1Char('\n') + second);
	}
	QStringList shown;
	for (int row = 0; row < m_images->count(); ++row)
		shown.append(m_images->item(row)->text());
	if (rows != shown) {
		const QString selected = selectedImage().isEmpty() ? media.image : selectedImage();
		const QSignalBlocker blocker(m_images);
		m_images->clear();
		const int rowHeight = m_images->fontMetrics().lineSpacing() * 2 + 14; // two lines, whatever the display's scale
		for (int row = 0; row < rows.size(); ++row) {
			auto *item = new QListWidgetItem(rows.at(row), m_images);
			item->setSizeHint(QSize(0, rowHeight));
			item->setData(Qt::UserRole, media.images.at(row).name);
			item->setToolTip(media.images.at(row).name);
			if (media.images.at(row).name == selected)
				m_images->setCurrentItem(item);
		}
	}

	const bool idle = media.known && media.available && !media.working && !media.busy;
	const QString selected = selectedImage();
	const Kind kind = kindOf(selected);
	const bool mounted = media.connected && selected == media.image;
	// Only what the device has; before it has told, neither.
	m_insert->setVisible(media.canInsert);
	m_share->setVisible(media.canShare);
	m_insert->setText(kind == Kind::Flash ? tr("Mount as USB Drive") : tr("Mount as CD"));
	m_insert->setEnabled(idle && !selected.isEmpty() && kind != Kind::Other && !mounted);
	m_insert->setToolTip(selected.isEmpty() ? tr("Choose a disk image in the list first.")
		: kind == Kind::Cd ? tr("The machine gets %1 as a CD.").arg(selected)
		: kind == Kind::Flash ? tr("The machine gets %1 as a USB flash drive it cannot write to.").arg(selected)
		: tr("Only disk images mount by themselves: .iso as a CD, .img as a USB drive. For other files, share all files as a USB drive."));
	m_share->setEnabled(idle && !media.shared);
	m_eject->setEnabled(idle && (media.connected || media.shared));
	// While the machine has the store, the device cannot touch it.
	m_upload->setEnabled(idle && !media.shared);
	// The image the machine sees cannot go.
	m_remove->setEnabled(idle && !selected.isEmpty() && !mounted);

	const bool uploading = !media.uploading.isEmpty();
	m_progress->setVisible(uploading);
	m_cancelUpload->setVisible(uploading);
	if (uploading) {
		m_progress->setRange(0, 1000);
		m_progress->setValue(media.uploadTotal > 0 ? int(media.uploadDone * 1000 / media.uploadTotal) : 0);
		m_progress->setFormat(tr("%1: %p%").arg(media.uploading));
	}
}

void MediaPanel::upload()
{
	const QString file = QFileDialog::getOpenFileName(window(), tr("Upload a File"), {}, tr("All files (*);;Disk images (*.iso *.img)"));
	if (file.isEmpty() || !m_device)
		return;
	m_problem->hide();
	m_device->uploadMedia(file);
}

void MediaPanel::remove()
{
	const QString image = selectedImage();
	if (image.isEmpty() || !m_device)
		return;
	const auto remove = [this, image] {
		m_problem->hide();
		if (m_device)
			m_device->removeMedia(image);
	};
	const QString question = tr("Delete %1 from the device?").arg(image);
	if (NoticeBar *bar = NoticeBar::of(this))
		bar->ask(question, {{tr("Cancel"), {}, {}, true}, {tr("Delete"), QStringLiteral("danger"), remove}});
	else if (QMessageBox::question(window(), tr("Virtual Media"), question) == QMessageBox::Yes)
		remove();
}
