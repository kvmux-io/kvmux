// SPDX-License-Identifier: Apache-2.0
#include "videosurface.h"

#include <QFile>
#include <QLoggingCategory>
#include <QMatrix4x4>

Q_LOGGING_CATEGORY(lcSurface, "kvmux.surface")

using kvmux::VideoFrame;

namespace {

// std140: two mat4, a vec2, an int.
struct Settings {
	float placement[16];
	float colour[16];
	float used[2];
	qint32 mode;
	qint32 padding;
};

QShader shader(const QString &name)
{
	QFile file(name);
	if (!file.open(QIODevice::ReadOnly))
		qFatal("shader %s is missing", qPrintable(name));
	return QShader::fromSerialized(file.readAll());
}

// 8-bit YUV, as sampled (0..1), to RGB. BT.709: what screens and KVM encoders use.
QMatrix4x4 colourMatrix(bool fullRange)
{
	const float lumaScale = fullRange ? 1.0f : 255.0f / 219.0f;
	const float chromaScale = fullRange ? 1.0f : 255.0f / 224.0f;
	const float lumaOffset = fullRange ? 0.0f : 16.0f / 255.0f;
	const float chromaOffset = 128.0f / 255.0f;
	const float rv = 1.5748f * chromaScale;
	const float gu = -0.1873f * chromaScale, gv = -0.4681f * chromaScale;
	const float bu = 1.8556f * chromaScale;
	const float y = -lumaScale * lumaOffset;
	return QMatrix4x4(
		lumaScale, 0, rv, y - rv * chromaOffset,
		lumaScale, gu, gv, y - (gu + gv) * chromaOffset,
		lumaScale, bu, 0, y - bu * chromaOffset,
		0, 0, 0, 1);
}

} // namespace

VideoSurface::VideoSurface(QWidget *parent) : QRhiWidget(parent)
{
	// The widget around it takes the mouse and the keys.
	setAttribute(Qt::WA_TransparentForMouseEvents);
	setFocusPolicy(Qt::NoFocus);
}

VideoSurface::~VideoSurface() = default;

void VideoSurface::setFrame(const VideoFrame &frame)
{
	m_frame = frame;
	m_frameChanged = true;
	update();
}

void VideoSurface::releaseResources()
{
	m_import.reset();
	m_pipeline.reset();
	m_bindings.reset();
	for (auto &plane : m_planes)
		plane.reset();
	m_bound = {};
	m_blank.reset();
	m_sampler.reset();
	m_settings.reset();
	m_vertices.reset();
	m_rhi = nullptr;
	m_ready = false;
	m_frameChanged = m_frame.isValid(); // draw it again on the next device
}

void VideoSurface::initialize(QRhiCommandBuffer *commands)
{
	if (m_rhi == rhi())
		return; // only the size changed
	releaseResources();
	m_rhi = rhi();
	qCInfo(lcSurface) << "drawing with" << m_rhi->backendName() << m_rhi->driverInfo().deviceName;

	// Position, then texture coordinate; the picture's first row is at the top.
	static const float corners[] = {
		-1, -1, 0, 1,
		1, -1, 1, 1,
		-1, 1, 0, 0,
		1, 1, 1, 0,
	};
	m_vertices.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, sizeof(corners)));
	m_vertices->create();
	m_settings.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(Settings)));
	m_settings->create();
	m_sampler.reset(m_rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
		QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
	m_sampler->create();
	// Stands in for the planes a layout does not have.
	m_blank.reset(m_rhi->newTexture(QRhiTexture::RGBA8, QSize(1, 1)));
	m_blank->create();

	QRhiResourceUpdateBatch *updates = m_rhi->nextResourceUpdateBatch();
	updates->uploadStaticBuffer(m_vertices.get(), corners);
	const quint32 black = 0xff000000;
	updates->uploadTexture(m_blank.get(), QRhiTextureUploadEntry(0, 0,
		QRhiTextureSubresourceUploadDescription(&black, sizeof(black))));
	commands->resourceUpdate(updates);

	bind(m_blank.get(), m_blank.get(), m_blank.get());

	m_pipeline.reset(m_rhi->newGraphicsPipeline());
	m_pipeline->setTopology(QRhiGraphicsPipeline::TriangleStrip);
	m_pipeline->setShaderStages({
		{QRhiShaderStage::Vertex, shader(QStringLiteral(":/shaders/picture.vert.qsb"))},
		{QRhiShaderStage::Fragment, shader(QStringLiteral(":/shaders/picture.frag.qsb"))},
	});
	QRhiVertexInputLayout layout;
	layout.setBindings({{4 * sizeof(float)}});
	layout.setAttributes({
		{0, 0, QRhiVertexInputAttribute::Float2, 0},
		{0, 1, QRhiVertexInputAttribute::Float2, 2 * sizeof(float)},
	});
	m_pipeline->setVertexInputLayout(layout);
	m_pipeline->setSampleCount(renderTarget()->sampleCount());
	m_pipeline->setShaderResourceBindings(m_bindings.get());
	m_pipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
	m_pipeline->create();

	m_import = GpuImport::create(m_rhi);
	m_gpuFailed = false;
}

void VideoSurface::bind(QRhiTexture *first, QRhiTexture *second, QRhiTexture *third)
{
	const std::array<QRhiTexture *, 3> wanted = {first, second, third};
	if (m_bindings && wanted == m_bound)
		return;
	m_bound = wanted;
	const auto stage = QRhiShaderResourceBinding::FragmentStage;
	// Every set of bindings has the same layout, so the one pipeline takes them all.
	m_bindings.reset(m_rhi->newShaderResourceBindings());
	m_bindings->setBindings({
		QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::VertexStage | stage, m_settings.get()),
		QRhiShaderResourceBinding::sampledTexture(1, stage, first, m_sampler.get()),
		QRhiShaderResourceBinding::sampledTexture(2, stage, second, m_sampler.get()),
		QRhiShaderResourceBinding::sampledTexture(3, stage, third, m_sampler.get()),
	});
	m_bindings->create();
}

// One of the surface's own textures, made anew when the picture's size or layout changes.
QRhiTexture *VideoSurface::plane(int index, QRhiTexture::Format format, const QSize &size)
{
	auto &texture = m_planes[size_t(index)];
	if (!texture || texture->format() != format || texture->pixelSize() != size) {
		texture.reset(m_rhi->newTexture(format, size));
		texture->create();
	}
	return texture.get();
}

bool VideoSurface::prepareFromMemory(const VideoFrame &frame, QRhiResourceUpdateBatch *updates)
{
	const QSize size(frame.width(), frame.height());
	const QSize half((size.width() + 1) / 2, (size.height() + 1) / 2);
	// The planes' memory stays where it is until the frame is drawn: m_frame keeps it alive.
	const auto upload = [&](QRhiTexture *texture, int index) {
		QRhiTextureSubresourceUploadDescription rows(QByteArray::fromRawData(
			reinterpret_cast<const char *>(frame.plane(index)), qsizetype(frame.stride(index)) * frame.planeHeight(index)));
		rows.setDataStride(quint32(frame.stride(index)));
		updates->uploadTexture(texture, QRhiTextureUploadEntry(0, 0, rows));
	};

	switch (frame.layout()) {
	case VideoFrame::Layout::BGRX: {
		if (!m_rhi->isTextureFormatSupported(QRhiTexture::BGRA8)) {
			const QImage image = frame.toImage().convertToFormat(QImage::Format_RGBX8888);
			QRhiTexture *texture = plane(0, QRhiTexture::RGBA8, size);
			updates->uploadTexture(texture, image);
			bind(texture, m_blank.get(), m_blank.get());
		} else {
			QRhiTexture *texture = plane(0, QRhiTexture::BGRA8, size);
			upload(texture, 0);
			bind(texture, m_blank.get(), m_blank.get());
		}
		m_mode = 0;
		break;
	}
	case VideoFrame::Layout::NV12: {
		QRhiTexture *luma = plane(0, QRhiTexture::R8, size);
		QRhiTexture *chroma = plane(1, QRhiTexture::RG8, half);
		upload(luma, 0);
		upload(chroma, 1);
		bind(luma, chroma, m_blank.get());
		m_mode = 1;
		break;
	}
	case VideoFrame::Layout::I420: {
		QRhiTexture *luma = plane(0, QRhiTexture::R8, size);
		QRhiTexture *u = plane(1, QRhiTexture::R8, half);
		QRhiTexture *v = plane(2, QRhiTexture::R8, half);
		upload(luma, 0);
		upload(u, 1);
		upload(v, 2);
		bind(luma, u, v);
		m_mode = 2;
		break;
	}
	default:
		return false;
	}
	m_used = QSizeF(1, 1);
	return true;
}

// Brings m_frame into textures. False: there is nothing to draw.
bool VideoSurface::prepare(QRhiResourceUpdateBatch *updates)
{
	if (!m_frame.isValid())
		return false;
	VideoFrame frame = m_frame;
	m_fromGpu = false;
	if (frame.layout() == VideoFrame::Layout::Gpu) {
		GpuImport::Planes planes;
		if (m_import && !m_gpuFailed && m_import->import(frame, &planes)) {
			bind(planes.luma, planes.chroma, m_blank.get());
			m_mode = 1;
			m_used = QSizeF(qreal(frame.width()) / planes.textureSize.width(),
				qreal(frame.height()) / planes.textureSize.height());
			m_fromGpu = true;
		} else {
			if (!m_gpuFailed) {
				m_gpuFailed = true;
				qCInfo(lcSurface) << "pictures cannot be drawn from the decoder's GPU memory; copying them";
				// Not from inside the drawing.
				QMetaObject::invokeMethod(this, &VideoSurface::gpuPicturesUnusable, Qt::QueuedConnection);
			}
			frame = frame.downloaded();
			m_frame = frame; // its memory must outlive the upload
		}
	}
	if (!m_fromGpu && !prepareFromMemory(frame, updates))
		return false;
	m_pictureSize = QSize(frame.width(), frame.height());
	m_fullRange = frame.fullRange();
	return true;
}

void VideoSurface::render(QRhiCommandBuffer *commands)
{
	if (!m_rhi || !m_pipeline)
		return;
	QRhiResourceUpdateBatch *updates = m_rhi->nextResourceUpdateBatch();
	if (m_frameChanged) {
		m_frameChanged = false;
		m_ready = prepare(updates);
	}

	if (m_ready) {
		const QSize target = renderTarget()->pixelSize();
		const QSizeF fitted = QSizeF(m_pictureSize).scaled(target, Qt::KeepAspectRatio);
		QMatrix4x4 placement = m_rhi->clipSpaceCorrMatrix();
		placement.scale(float(fitted.width() / target.width()), float(fitted.height() / target.height()));

		Settings settings = {};
		memcpy(settings.placement, placement.constData(), sizeof(settings.placement));
		memcpy(settings.colour, colourMatrix(m_fullRange).constData(), sizeof(settings.colour));
		settings.used[0] = float(m_used.width());
		settings.used[1] = float(m_used.height());
		settings.mode = m_mode;
		updates->updateDynamicBuffer(m_settings.get(), 0, sizeof(settings), &settings);
	}

	commands->beginPass(renderTarget(), Qt::black, {1.0f, 0}, updates);
	if (m_ready) {
		const QSize target = renderTarget()->pixelSize();
		commands->setGraphicsPipeline(m_pipeline.get());
		commands->setViewport(QRhiViewport(0, 0, float(target.width()), float(target.height())));
		commands->setShaderResources(m_bindings.get());
		const QRhiCommandBuffer::VertexInput input(m_vertices.get(), 0);
		commands->setVertexInput(0, 1, &input);
		commands->draw(4);
	}
	commands->endPass();
}
