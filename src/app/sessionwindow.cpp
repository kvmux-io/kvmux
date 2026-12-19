#include "sessionwindow.h"

#include <QKeyEvent>
#include <QLabel>
#include <QStatusBar>
#include <QTimer>
#include <QVideoFrame>
#include <QVideoFrameFormat>
#include <QVideoSink>
#include <QVideoWidget>

using namespace kvmux;

SessionWindow::SessionWindow(Device *device, QWidget *parent) : QMainWindow(parent), m_device(device)
{
	device->setParent(this);
	setWindowTitle(QStringLiteral("%1 - kvmux").arg(device->config().name));
	resize(1280, 760);

	m_video = new QVideoWidget(this);
	m_video->setAspectRatioMode(Qt::KeepAspectRatio);
	setCentralWidget(m_video);

	m_status = new QLabel(this);
	statusBar()->addWidget(m_status, 1);

	// Packets go straight to the decoder's queue; pictures come back coalesced.
	connect(device, &Device::videoPacket, &m_decoder, &VideoDecoder::push, Qt::DirectConnection);
	connect(device, &Device::videoReset, &m_decoder, &VideoDecoder::reset, Qt::DirectConnection);
	connect(&m_decoder, &VideoDecoder::frameReady, this, &SessionWindow::showFrame);
	connect(device, &Device::stateChanged, this, &SessionWindow::updateStatus);

	auto *timer = new QTimer(this);
	timer->setInterval(1000);
	connect(timer, &QTimer::timeout, this, &SessionWindow::updateStatus);
	timer->start();
	m_statusClock.start();

	device->startVideo();
	device->open();
}

// Hands the newest picture to Qt's video sink, which converts and scales it on the GPU.
void SessionWindow::showFrame()
{
	const VideoFrame frame = m_decoder.latestFrame();
	if (!frame.isValid() || frame.layout() == VideoFrame::Layout::Invalid)
		return;
	m_pictureSize = QSize(frame.width(), frame.height());

	QVideoFrameFormat format(m_pictureSize, frame.layout() == VideoFrame::Layout::NV12 ? QVideoFrameFormat::Format_NV12
																						: QVideoFrameFormat::Format_YUV420P);
	format.setColorSpace(QVideoFrameFormat::ColorSpace_BT709);
	format.setColorRange(frame.fullRange() ? QVideoFrameFormat::ColorRange_Full : QVideoFrameFormat::ColorRange_Video);
	QVideoFrame target(format);
	if (!target.map(QVideoFrame::WriteOnly))
		return;
	for (int plane = 0; plane < frame.planeCount() && plane < target.planeCount(); ++plane) {
		const uchar *from = frame.plane(plane);
		uchar *to = target.bits(plane);
		const int fromStride = frame.stride(plane), toStride = target.bytesPerLine(plane);
		const int bytes = qMin(fromStride, toStride);
		for (int row = 0; row < frame.planeHeight(plane); ++row)
			memcpy(to + qsizetype(row) * toStride, from + qsizetype(row) * fromStride, size_t(bytes));
	}
	target.unmap();
	m_video->videoSink()->setVideoFrame(target);
}

void SessionWindow::updateStatus()
{
	QString text;
	switch (m_device->state()) {
	case Device::State::Disconnected: text = tr("Disconnected"); break;
	case Device::State::Connecting: text = tr("Connecting"); break;
	case Device::State::Connected: text = tr("Connected"); break;
	case Device::State::Failed: text = tr("Failed"); break;
	}
	if (!m_device->stateMessage().isEmpty())
		text += QStringLiteral(": ") + m_device->stateMessage();

	const VideoDecoder::Stats stats = m_decoder.stats();
	const qint64 elapsed = m_statusClock.restart();
	if (m_device->state() == Device::State::Connected && m_pictureSize.isValid() && elapsed > 0) {
		const double rate = (stats.frames - m_lastFrames) * 1000.0 / elapsed;
		text += QStringLiteral("   %1x%2   %3 fps   %4").arg(m_pictureSize.width()).arg(m_pictureSize.height())
					.arg(rate, 0, 'f', 0).arg(m_decoder.decoderName());
		if (stats.dropped || stats.errors)
			text += tr("   dropped %1, errors %2").arg(stats.dropped).arg(stats.errors);
	}
	m_lastFrames = stats.frames;
	m_status->setText(text);
}

void SessionWindow::toggleFullScreen()
{
	if (isFullScreen()) {
		showNormal();
		statusBar()->show();
	} else {
		statusBar()->hide();
		showFullScreen();
	}
}

void SessionWindow::keyPressEvent(QKeyEvent *event)
{
	// Until keys go to the device, F11 is ours.
	if (event->key() == Qt::Key_F11) {
		toggleFullScreen();
		return;
	}
	QMainWindow::keyPressEvent(event);
}
