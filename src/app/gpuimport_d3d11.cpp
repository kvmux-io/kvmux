// SPDX-License-Identifier: Apache-2.0
#include "gpuimport.h"

#include "core/gpu/d3d11share.h"

#include <rhi/qrhi.h>
#include <rhi/qrhi_platform.h>

#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace {

// The decoder has a Direct3D device of its own. Its picture comes over in a shared texture
// (kvmux::D3D11Share), and is copied once more, on Qt's device, into a texture Qt's renderer may
// keep: the shared one is only safe to read while its mutex is held, and Qt draws later.
// Both copies stay on the GPU.
class D3D11Import : public GpuImport {
public:
	explicit D3D11Import(QRhi *rhi) : m_rhi(rhi) {}

	bool import(const kvmux::VideoFrame &frame, Planes *planes) override
	{
		const kvmux::D3D11Share::Picture picture = m_share.copy(frame);
		if (!picture.handle)
			return false;
		const auto *native = static_cast<const QRhiD3D11NativeHandles *>(m_rhi->nativeHandles());
		auto *device = static_cast<ID3D11Device *>(native->dev);
		auto *context = static_cast<ID3D11DeviceContext *>(native->context);

		if (picture.generation != m_generation || !m_local) {
			m_luma.reset();
			m_chroma.reset();
			m_local.Reset();
			m_mutex.Reset();
			m_opened.Reset();
			ComPtr<ID3D11Device1> device1;
			if (FAILED(device->QueryInterface(IID_PPV_ARGS(&device1)))
				|| FAILED(device1->OpenSharedResource1(static_cast<HANDLE>(picture.handle), IID_PPV_ARGS(&m_opened)))
				|| FAILED(m_opened.As(&m_mutex)))
				return false;
			D3D11_TEXTURE2D_DESC description;
			m_opened->GetDesc(&description);
			description.MiscFlags = 0;
			description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			if (FAILED(device->CreateTexture2D(&description, nullptr, &m_local)))
				return false;
			// Two views of the one NV12 texture: its first plane, then its second.
			const QSize size = picture.textureSize;
			const quint64 object = quint64(reinterpret_cast<quintptr>(m_local.Get()));
			m_luma.reset(m_rhi->newTexture(QRhiTexture::R8, size));
			m_chroma.reset(m_rhi->newTexture(QRhiTexture::RG8, QSize(size.width() / 2, size.height() / 2)));
			if (!m_luma->createFrom({object, 0}) || !m_chroma->createFrom({object, 0}))
				return false;
			m_generation = picture.generation;
		}

		if (m_mutex->AcquireSync(0, 200) != S_OK)
			return false;
		context->CopyResource(m_local.Get(), m_opened.Get());
		m_mutex->ReleaseSync(0);

		planes->luma = m_luma.get();
		planes->chroma = m_chroma.get();
		planes->textureSize = picture.textureSize;
		return true;
	}

private:
	QRhi *m_rhi = nullptr;
	kvmux::D3D11Share m_share;
	quint64 m_generation = 0;
	ComPtr<ID3D11Texture2D> m_opened;
	ComPtr<IDXGIKeyedMutex> m_mutex;
	ComPtr<ID3D11Texture2D> m_local;
	std::unique_ptr<QRhiTexture> m_luma, m_chroma;
};

} // namespace

std::unique_ptr<GpuImport> createD3D11Import(QRhi *rhi) { return std::make_unique<D3D11Import>(rhi); }
