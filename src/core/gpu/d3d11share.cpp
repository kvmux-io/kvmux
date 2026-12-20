// SPDX-License-Identifier: Apache-2.0
#include "core/gpu/d3d11share.h"

#include <QLoggingCategory>

// Before FFmpeg's header, which includes d3d11.h too: it must not end up inside extern "C".
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
}

using Microsoft::WRL::ComPtr;

Q_LOGGING_CATEGORY(lcShare, "kvmux.gpu")

namespace kvmux {

struct D3D11Share::Impl {
	ID3D11Device *device = nullptr; // whose texture `shared` is; not owned, only compared
	ComPtr<ID3D11Texture2D> shared;
	ComPtr<IDXGIKeyedMutex> mutex;
	HANDLE handle = nullptr;
	D3D11_TEXTURE2D_DESC description = {};
	quint64 generation = 0;

	void release()
	{
		mutex.Reset();
		shared.Reset();
		if (handle)
			CloseHandle(handle);
		handle = nullptr;
		device = nullptr;
	}

	bool create(ID3D11Device *onDevice, const D3D11_TEXTURE2D_DESC &source)
	{
		release();
		D3D11_TEXTURE2D_DESC wanted = {};
		wanted.Width = source.Width;
		wanted.Height = source.Height;
		wanted.MipLevels = 1;
		wanted.ArraySize = 1;
		wanted.Format = source.Format;
		wanted.SampleDesc.Count = 1;
		wanted.Usage = D3D11_USAGE_DEFAULT;
		wanted.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		wanted.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
		if (FAILED(onDevice->CreateTexture2D(&wanted, nullptr, &shared))) {
			qCWarning(lcShare) << "cannot create a shared texture" << wanted.Width << "x" << wanted.Height;
			return false;
		}
		ComPtr<IDXGIResource1> resource;
		if (FAILED(shared.As(&resource)) || FAILED(shared.As(&mutex))
			|| FAILED(resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ, nullptr, &handle))) {
			qCWarning(lcShare) << "cannot share a texture between Direct3D devices";
			release();
			return false;
		}
		device = onDevice;
		description = wanted;
		++generation;
		return true;
	}
};

D3D11Share::D3D11Share() : d(new Impl) {}

D3D11Share::~D3D11Share() { d->release(); }

D3D11Share::Picture D3D11Share::copy(const VideoFrame &frame)
{
	if (frame.gpuKind() != VideoFrame::GpuKind::D3D11)
		return {};
	const AVFrame *picture = frame.avFrame();
	if (!picture->hw_frames_ctx)
		return {};
	const auto *frames = reinterpret_cast<const AVHWFramesContext *>(picture->hw_frames_ctx->data);
	auto *hardware = static_cast<AVD3D11VADeviceContext *>(frames->device_ctx->hwctx);
	auto *source = reinterpret_cast<ID3D11Texture2D *>(picture->data[0]);
	const UINT slice = UINT(reinterpret_cast<intptr_t>(picture->data[1]));

	D3D11_TEXTURE2D_DESC sourceDescription;
	source->GetDesc(&sourceDescription);
	if (sourceDescription.Format != DXGI_FORMAT_NV12)
		return {};
	if (!d->shared || d->device != hardware->device || d->description.Width != sourceDescription.Width
		|| d->description.Height != sourceDescription.Height) {
		if (!d->create(hardware->device, sourceDescription))
			return {};
	}

	// The decoder uses the same device context from its own thread: FFmpeg's lock keeps the
	// two apart.
	bool copied = false;
	hardware->lock(hardware->lock_ctx);
	if (d->mutex->AcquireSync(0, 200) == S_OK) {
		hardware->device_context->CopySubresourceRegion(d->shared.Get(), 0, 0, 0, 0, source, slice, nullptr);
		d->mutex->ReleaseSync(0);
		copied = true;
	}
	hardware->unlock(hardware->lock_ctx);
	if (!copied)
		return {};
	return {d->handle, d->generation, QSize(int(d->description.Width), int(d->description.Height))};
}

} // namespace kvmux
