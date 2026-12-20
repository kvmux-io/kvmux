// SPDX-License-Identifier: Apache-2.0
#include "gpuimport.h"

#include <rhi/qrhi.h>

std::unique_ptr<GpuImport> createD3D11Import(QRhi *rhi);
std::unique_ptr<GpuImport> createMetalImport(QRhi *rhi);

std::unique_ptr<GpuImport> GpuImport::create(QRhi *rhi)
{
	switch (rhi->backend()) {
#if defined(Q_OS_WIN)
	case QRhi::D3D11: return createD3D11Import(rhi);
#elif defined(Q_OS_MACOS)
	case QRhi::Metal: return createMetalImport(rhi);
#endif
	default: return nullptr;
	}
}
