#include "GpuEngine.h"
#include "ShadersBytecode.h"
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
    struct alignas(16) CBDownsample { uint32_t srcDim[2]; uint32_t dstDim[2]; };
    struct alignas(16) CBScene      { uint32_t dim[2]; uint32_t pad[2]; };
    struct alignas(16) CBFlow {
        uint32_t dim[2];
        uint32_t coarseDim[2];
        float flowScale;
        float zeroBias;
        float searchRadius;
        uint32_t doSubpixel;
        float invDim[2];
        float pad[2];
    };
    struct alignas(16) CBWarp {
        uint32_t outDim[2];
        uint32_t fullDim[2];
        float flowScale[2];
        float phase;
        uint32_t blendOnly;
    };
    struct alignas(16) CBBlit {
        float uvScale[2];
        float uvBias[2];
    };

    inline UINT Groups(int size) { return (UINT)((size + 7) / 8); }
    inline double ElapsedMs(const LARGE_INTEGER& t0, const LARGE_INTEGER& t1, const LARGE_INTEGER& freq) {
        return freq.QuadPart > 0 ? (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart : 0.0;
    }
}

GpuEngine::GpuEngine() {
    QueryPerformanceFrequency(&m_qpcFreq);
}

GpuEngine::~GpuEngine() {
    Shutdown();
}

void GpuEngine::Shutdown() {
    std::lock_guard<std::mutex> lock(m_ctxMutex);
    m_rife.Shutdown();
    ReleaseVideoResources();
    ReleaseRenderTargets();
    m_adapter3.Reset();
    m_cbDownsample.Reset();
    m_cbScene.Reset();
    m_cbFlow.Reset();
    m_cbWarp.Reset();
    m_cbBlit.Reset();
    m_sceneBuf.Reset();
    m_sceneUav.Reset();
    m_sceneStaging.Reset();
    m_csDownsample.Reset();
    m_csSceneDiff.Reset();
    m_csFlowCoarse.Reset();
    m_csFlowRefine.Reset();
    m_csFlowSmooth.Reset();
    m_csWarpY.Reset();
    m_csWarpUV.Reset();
    m_vsQuad.Reset();
    m_psNV12.Reset();
    m_psRgbBlit.Reset();
    m_linearSampler.Reset();
    m_rsNoCull.Reset();
    m_dssNoDepth.Reset();
    m_d2dCtx.Reset();
    m_d2dDevice.Reset();
    m_d2dFactory.Reset();
    m_dwrite.Reset();
    m_swapChain.Reset();
    m_ctx.Reset();
    m_device.Reset();
}

void GpuEngine::ReleaseRenderTargets() {
    if (m_d2dCtx) m_d2dCtx->SetTarget(nullptr);
    m_d2dTarget.Reset();
    m_rtv.Reset();
}

bool GpuEngine::Init(HWND hwnd, UINT width, UINT height) {
    m_hwnd = hwnd;
    m_swapW = std::max(16u, width);
    m_swapH = std::max(16u, height);

    // Pick strongest hardware GPU (e.g., RTX 4080)
    ComPtr<IDXGIFactory2> factory;
    ComPtr<IDXGIAdapter1> bestAdapter;
    SIZE_T bestVram = 0;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        for (UINT i = 0; ; ++i) {
            ComPtr<IDXGIAdapter1> ad;
            if (factory->EnumAdapters1(i, &ad) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_ADAPTER_DESC1 desc = {};
            if (SUCCEEDED(ad->GetDesc1(&desc))) {
                if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
                if (!bestAdapter || desc.DedicatedVideoMemory > bestVram) {
                    bestAdapter = ad;
                    bestVram = desc.DedicatedVideoMemory;
                    m_dedicatedVramMB = (uint64_t)(bestVram / (1024 * 1024));
                    wcsncpy_s(m_gpuName, desc.Description, _TRUNCATE);
                }
            }
        }
    }

    D3D_FEATURE_LEVEL fls[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    D3D_FEATURE_LEVEL flOut = D3D_FEATURE_LEVEL_11_0;
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;

    HRESULT hr = E_FAIL;
    if (bestAdapter) {
        hr = D3D11CreateDevice(bestAdapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags,
            fls, (UINT)std::size(fls), D3D11_SDK_VERSION, &m_device, &flOut, &m_ctx);
        if (FAILED(hr)) {
            flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
            hr = D3D11CreateDevice(bestAdapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags,
                fls, (UINT)std::size(fls), D3D11_SDK_VERSION, &m_device, &flOut, &m_ctx);
        }
    }
    if (FAILED(hr)) {
        flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
            fls, (UINT)std::size(fls), D3D11_SDK_VERSION, &m_device, &flOut, &m_ctx);
        wcscpy_s(m_gpuName, L"GPU D3D11");
    }
    if (FAILED(hr)) return false;

    if (bestAdapter) {
        bestAdapter.As(&m_adapter3);
    }

    // Enable D3D11 multithread protection for Media Foundation DXGI sharing
    ComPtr<ID3D10Multithread> mt;
    if (SUCCEEDED(m_device.As(&mt)) && mt) {
        mt->SetMultithreadProtected(TRUE);
    }

    // Direct2D & DirectWrite
    D2D1_FACTORY_OPTIONS opts = {};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &opts, &m_d2dFactory))) {
        return false;
    }
    ComPtr<IDXGIDevice> dxgiDev;
    if (FAILED(m_device.As(&dxgiDev))) return false;
    if (FAILED(m_d2dFactory->CreateDevice(dxgiDev.Get(), &m_d2dDevice))) return false;
    if (FAILED(m_d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &m_d2dCtx))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &m_dwrite))) return false;

    if (!CreateSwapChainAndTargets(hwnd, m_swapW, m_swapH)) return false;
    if (!LoadPrecompiledShaders()) return false;

    // Sampler
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(m_device->CreateSamplerState(&sd, &m_linearSampler))) return false;

    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    if (FAILED(m_device->CreateRasterizerState(&rd, &m_rsNoCull))) return false;

    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dsd.DepthEnable = FALSE;
    dsd.StencilEnable = FALSE;
    if (FAILED(m_device->CreateDepthStencilState(&dsd, &m_dssNoDepth))) return false;

    // Constant buffers
    if (!CreateConstBuffer(sizeof(CBDownsample), m_cbDownsample) ||
        !CreateConstBuffer(sizeof(CBScene), m_cbScene) ||
        !CreateConstBuffer(sizeof(CBFlow), m_cbFlow) ||
        !CreateConstBuffer(sizeof(CBWarp), m_cbWarp) ||
        !CreateConstBuffer(sizeof(CBBlit), m_cbBlit)) {
        return false;
    }

    // Scene cut stats buffer
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = 3 * sizeof(uint32_t);
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = sizeof(uint32_t);
    if (FAILED(m_device->CreateBuffer(&bd, nullptr, &m_sceneBuf))) return false;

    D3D11_UNORDERED_ACCESS_VIEW_DESC uavd = {};
    uavd.Format = DXGI_FORMAT_UNKNOWN;
    uavd.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    uavd.Buffer.NumElements = 3;
    if (FAILED(m_device->CreateUnorderedAccessView(m_sceneBuf.Get(), &uavd, &m_sceneUav))) return false;

    D3D11_BUFFER_DESC sbd = {};
    sbd.ByteWidth = 3 * sizeof(uint32_t);
    sbd.Usage = D3D11_USAGE_STAGING;
    sbd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(m_device->CreateBuffer(&sbd, nullptr, &m_sceneStaging))) return false;

    // Initialize embedded MIT RIFE v4.6 neural engine (zero external files!)
    m_rife.Init(m_device.Get(), m_ctx.Get(), GetModuleHandleW(nullptr), nullptr);

    return true;
}

void GpuEngine::QueryVramMB(uint64_t& usedMB, uint64_t& budgetMB) {
    usedMB = 0;
    budgetMB = m_dedicatedVramMB;
    if (m_adapter3) {
        DXGI_QUERY_VIDEO_MEMORY_INFO info = {};
        if (SUCCEEDED(m_adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
            usedMB = info.CurrentUsage / (1024 * 1024);
            budgetMB = info.Budget / (1024 * 1024);
        }
    }
}

bool GpuEngine::CreateSwapChainAndTargets(HWND hwnd, UINT w, UINT h) {
    if (!m_swapChain) {
        ComPtr<IDXGIDevice> dxgiDev;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        if (FAILED(m_device.As(&dxgiDev))) return false;
        if (FAILED(dxgiDev->GetAdapter(&adapter))) return false;
        if (FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) return false;

        DXGI_SWAP_CHAIN_DESC1 scd = {};
        scd.Width = w;
        scd.Height = h;
        scd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        scd.SampleDesc.Count = 1;
        scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        scd.BufferCount = 2;
        scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        scd.Scaling = DXGI_SCALING_NONE;
        scd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

        HRESULT hr = factory->CreateSwapChainForHwnd(m_device.Get(), hwnd, &scd, nullptr, nullptr, &m_swapChain);
        if (FAILED(hr)) {
            scd.Scaling = DXGI_SCALING_STRETCH;
            hr = factory->CreateSwapChainForHwnd(m_device.Get(), hwnd, &scd, nullptr, nullptr, &m_swapChain);
        }
        if (FAILED(hr)) return false;
        factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    }

    ComPtr<ID3D11Texture2D> backBuf;
    if (FAILED(m_swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuf)))) return false;
    if (FAILED(m_device->CreateRenderTargetView(backBuf.Get(), nullptr, &m_rtv))) return false;

    ComPtr<IDXGISurface> surface;
    if (FAILED(backBuf.As(&surface))) return false;
    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        m_dpi, m_dpi);
    if (FAILED(m_d2dCtx->CreateBitmapFromDxgiSurface(surface.Get(), &bp, &m_d2dTarget))) return false;
    m_d2dCtx->SetDpi(m_dpi, m_dpi);
    return true;
}

bool GpuEngine::Resize(UINT width, UINT height) {
    if (!m_swapChain || width < 16 || height < 16) return false;
    if (width == m_swapW && height == m_swapH) return true;

    std::lock_guard<std::mutex> lock(m_ctxMutex);
    ReleaseRenderTargets();
    HRESULT hr = m_swapChain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0);
    if (FAILED(hr)) return false;
    m_swapW = width;
    m_swapH = height;
    return CreateSwapChainAndTargets(m_hwnd, width, height);
}

void GpuEngine::SetDpi(float dpi) {
    if (dpi < 72.0f) dpi = 96.0f;
    m_dpi = dpi;
    if (m_d2dCtx) {
        m_d2dCtx->SetDpi(dpi, dpi);
    }
}

bool GpuEngine::LoadPrecompiledShaders() {
    bool ok = true;
    ok &= SUCCEEDED(m_device->CreateComputeShader(ZPShaders::kCS_Downsample, ZPShaders::kCS_DownsampleSize, nullptr, &m_csDownsample));
    ok &= SUCCEEDED(m_device->CreateComputeShader(ZPShaders::kCS_SceneDiff,  ZPShaders::kCS_SceneDiffSize,  nullptr, &m_csSceneDiff));
    ok &= SUCCEEDED(m_device->CreateComputeShader(ZPShaders::kCS_FlowCoarse, ZPShaders::kCS_FlowCoarseSize, nullptr, &m_csFlowCoarse));
    ok &= SUCCEEDED(m_device->CreateComputeShader(ZPShaders::kCS_FlowRefine, ZPShaders::kCS_FlowRefineSize, nullptr, &m_csFlowRefine));
    ok &= SUCCEEDED(m_device->CreateComputeShader(ZPShaders::kCS_FlowSmooth, ZPShaders::kCS_FlowSmoothSize, nullptr, &m_csFlowSmooth));
    ok &= SUCCEEDED(m_device->CreateComputeShader(ZPShaders::kCS_WarpY,      ZPShaders::kCS_WarpYSize,      nullptr, &m_csWarpY));
    ok &= SUCCEEDED(m_device->CreateComputeShader(ZPShaders::kCS_WarpUV,     ZPShaders::kCS_WarpUVSize,     nullptr, &m_csWarpUV));
    ok &= SUCCEEDED(m_device->CreateVertexShader (ZPShaders::kVS_FullscreenQuad, ZPShaders::kVS_FullscreenQuadSize, nullptr, &m_vsQuad));
    ok &= SUCCEEDED(m_device->CreatePixelShader  (ZPShaders::kPS_NV12ToRGB,      ZPShaders::kPS_NV12ToRGBSize,      nullptr, &m_psNV12));
    ok &= SUCCEEDED(m_device->CreatePixelShader  (ZPShaders::kPS_RGBBlit,        ZPShaders::kPS_RGBBlitSize,        nullptr, &m_psRgbBlit));
    return ok;
}

bool GpuEngine::CreateConstBuffer(UINT size, ComPtr<ID3D11Buffer>& out) {
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = (size + 15u) & ~15u;
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    return SUCCEEDED(m_device->CreateBuffer(&bd, nullptr, &out));
}

void GpuEngine::UpdateCB(ID3D11Buffer* cb, const void* data, size_t size) {
    D3D11_MAPPED_SUBRESOURCE ms = {};
    if (SUCCEEDED(m_ctx->Map(cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        std::memcpy(ms.pData, data, size);
        m_ctx->Unmap(cb, 0);
    }
}

bool GpuEngine::CreateTex(int w, int h, DXGI_FORMAT fmt, bool uav, bool srv, Tex2D& out) {
    out = {};
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = (UINT)std::max(1, w);
    td.Height = (UINT)std::max(1, h);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = (uav ? D3D11_BIND_UNORDERED_ACCESS : 0) | (srv ? D3D11_BIND_SHADER_RESOURCE : 0);
    if (FAILED(m_device->CreateTexture2D(&td, nullptr, &out.tex))) return false;
    if (srv && FAILED(m_device->CreateShaderResourceView(out.tex.Get(), nullptr, &out.srv))) return false;
    if (uav && FAILED(m_device->CreateUnorderedAccessView(out.tex.Get(), nullptr, &out.uav))) return false;
    out.w = (int)td.Width;
    out.h = (int)td.Height;
    return true;
}

bool GpuEngine::CreateStagingTex(int w, int h, DXGI_FORMAT fmt, bool cpuWrite, ComPtr<ID3D11Texture2D>& out) {
    out.Reset();
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = (UINT)std::max(1, w);
    td.Height = (UINT)std::max(1, h);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = cpuWrite ? D3D11_CPU_ACCESS_WRITE : D3D11_CPU_ACCESS_READ;
    return SUCCEEDED(m_device->CreateTexture2D(&td, nullptr, &out));
}

void GpuEngine::ReleaseVideoResources() {
    for (int s = 0; s < 2; ++s) {
        for (int l = 0; l < kLevels; ++l) m_yPyr[s][l] = {};
        m_uv[s] = {};
    }
    for (int l = 0; l < kLevels; ++l) {
        m_flowAB[l] = {};
        m_flowBA[l] = {};
    }
    m_flowABSmooth = {};
    m_flowBASmooth = {};
    m_outY = {};
    m_outUV = {};
    m_mfCopyY.Reset();
    m_mfCopyUV.Reset();
    m_mfCopyTex.Reset();
    m_mfCopyW = m_mfCopyH = 0;
    m_uploadY.Reset();
    m_uploadUV.Reset();
    m_vidW = m_vidH = 0;
}

bool GpuEngine::EnsureVideoResources(int visW, int visH) {
    visW &= ~1;
    visH &= ~1;
    if (visW < 16 || visH < 16) return false;
    if (m_vidW == visW && m_vidH == visH && m_yPyr[0][0].tex) return true;

    ReleaseVideoResources();
    m_vidW = visW;
    m_vidH = visH;
    int uvW = visW / 2, uvH = visH / 2;

    int lw = visW, lh = visH;
    int lW[kLevels], lH[kLevels];
    for (int l = 0; l < kLevels; ++l) {
        lW[l] = lw;
        lH[l] = lh;
        lw = std::max(16, (lw + 1) / 2);
        lh = std::max(16, (lh + 1) / 2);
    }

    for (int s = 0; s < 2; ++s) {
        if (!CreateTex(visW, visH, DXGI_FORMAT_R8_UNORM, true, true, m_yPyr[s][0])) return false;
        for (int l = 1; l < kLevels; ++l) {
            if (!CreateTex(lW[l], lH[l], DXGI_FORMAT_R8_UNORM, true, true, m_yPyr[s][l])) return false;
        }
        if (!CreateTex(uvW, uvH, DXGI_FORMAT_R8G8_UNORM, true, true, m_uv[s])) return false;
    }

    for (int l = 1; l < kLevels; ++l) {
        if (!CreateTex(lW[l], lH[l], DXGI_FORMAT_R16G16_FLOAT, true, true, m_flowAB[l])) return false;
        if (!CreateTex(lW[l], lH[l], DXGI_FORMAT_R16G16_FLOAT, true, true, m_flowBA[l])) return false;
    }
    if (!CreateTex(lW[1], lH[1], DXGI_FORMAT_R16G16_FLOAT, true, true, m_flowABSmooth)) return false;
    if (!CreateTex(lW[1], lH[1], DXGI_FORMAT_R16G16_FLOAT, true, true, m_flowBASmooth)) return false;
    if (!CreateTex(visW, visH, DXGI_FORMAT_R8_UNORM, true, true, m_outY)) return false;
    if (!CreateTex(uvW, uvH, DXGI_FORMAT_R8G8_UNORM, true, true, m_outUV)) return false;
    if (!CreateStagingTex(visW, visH, DXGI_FORMAT_R8_UNORM, true, m_uploadY)) return false;
    if (!CreateStagingTex(uvW, uvH, DXGI_FORMAT_R8G8_UNORM, true, m_uploadUV)) return false;
    return true;
}

bool GpuEngine::UploadFrame(
    ID3D11Texture2D* dxgiTex, UINT subIdx,
    const uint8_t* cpuBuf, int pitch, int planeH,
    int cropX, int cropY, int visW, int visH,
    int slot)
{
    std::lock_guard<std::mutex> lock(m_ctxMutex);
    visW &= ~1;
    visH &= ~1;
    if (!EnsureVideoResources(visW, visH)) return false;
    int s = slot & 1;

    if (dxgiTex) {
        // Zero-copy GPU-to-GPU path from Media Foundation DXGI NV12 texture!
        D3D11_TEXTURE2D_DESC sd = {};
        dxgiTex->GetDesc(&sd);
        if (sd.Format == DXGI_FORMAT_NV12) {
            if (!m_mfCopyTex || m_mfCopyW != (int)sd.Width || m_mfCopyH != (int)sd.Height) {
                m_mfCopyY.Reset();
                m_mfCopyUV.Reset();
                m_mfCopyTex.Reset();
                D3D11_TEXTURE2D_DESC td = {};
                td.Width = sd.Width;
                td.Height = sd.Height;
                td.MipLevels = 1;
                td.ArraySize = 1;
                td.Format = DXGI_FORMAT_NV12;
                td.SampleDesc.Count = 1;
                td.Usage = D3D11_USAGE_DEFAULT;
                td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                if (SUCCEEDED(m_device->CreateTexture2D(&td, nullptr, &m_mfCopyTex))) {
                    D3D11_SHADER_RESOURCE_VIEW_DESC yDesc = {};
                    yDesc.Format = DXGI_FORMAT_R8_UNORM;
                    yDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                    yDesc.Texture2D.MipLevels = 1;
                    D3D11_SHADER_RESOURCE_VIEW_DESC uvDesc = {};
                    uvDesc.Format = DXGI_FORMAT_R8G8_UNORM;
                    uvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                    uvDesc.Texture2D.MipLevels = 1;
                    m_device->CreateShaderResourceView(m_mfCopyTex.Get(), &yDesc, &m_mfCopyY);
                    m_device->CreateShaderResourceView(m_mfCopyTex.Get(), &uvDesc, &m_mfCopyUV);
                    m_mfCopyW = (int)sd.Width;
                    m_mfCopyH = (int)sd.Height;
                }
            }

            if (m_mfCopyTex && m_mfCopyY && m_mfCopyUV) {
                m_ctx->CopySubresourceRegion(m_mfCopyTex.Get(), 0, 0, 0, 0, dxgiTex, subIdx, nullptr);

                // Extract Y and UV crops cleanly via GPU copy/blit into m_yPyr[s][0] and m_uv[s]
                // Simple CopySubresourceRegion works directly for exact top-left crop on R8? Wait: NV12 -> R8 can't copy directly,
                // so use CS_Downsample-style 1:1? Even simpler: reuse a tiny staging map? No! Copy from m_mfCopyY/UV via CS_WarpY/UV in blend mode or dedicated copy!
                // Reuse CS_WarpY/UV with gBlendOnly=1 and gPhase=0.0 -> samples gAY/gAUV directly into m_yPyr[s][0] / m_uv[s]!
                // Wait: if coded == vis, UV aligns 1:1; handle crop via gFullDim/gOutDim!
                ID3D11SamplerState* sams[] = { m_linearSampler.Get() };
                CBWarp cb = {};
                cb.outDim[0] = (UINT)visW;
                cb.outDim[1] = (UINT)visH;
                cb.fullDim[0] = (UINT)sd.Width;
                cb.fullDim[1] = (UINT)sd.Height;
                cb.phase = 0.0f;
                cb.blendOnly = 1;
                // Wait: if sd.Width/Height > visW/visH, (tid+0.5)/outDim maps full 0..1! To crop accurately, use CPU fallback if padded or map staging.
                if ((int)sd.Width == visW && (int)sd.Height == visH && cropX == 0 && cropY == 0) {
                    UpdateCB(m_cbWarp.Get(), &cb, sizeof(cb));
                    ID3D11Buffer* cbs[] = { m_cbWarp.Get() };
                    ID3D11ShaderResourceView* ySrvs[] = { m_mfCopyY.Get(), m_mfCopyY.Get(), nullptr, nullptr };
                    ID3D11UnorderedAccessView* yUavs[] = { m_yPyr[s][0].uav.Get() };
                    m_ctx->CSSetShader(m_csWarpY.Get(), nullptr, 0);
                    m_ctx->CSSetConstantBuffers(0, 1, cbs);
                    m_ctx->CSSetSamplers(0, 1, sams);
                    m_ctx->CSSetShaderResources(0, 4, ySrvs);
                    m_ctx->CSSetUnorderedAccessViews(0, 1, yUavs, nullptr);
                    m_ctx->Dispatch(Groups(visW), Groups(visH), 1);

                    int uvW = visW / 2, uvH = visH / 2;
                    cb.outDim[0] = (UINT)uvW;
                    cb.outDim[1] = (UINT)uvH;
                    UpdateCB(m_cbWarp.Get(), &cb, sizeof(cb));
                    ID3D11ShaderResourceView* uvSrvs[] = { m_mfCopyUV.Get(), m_mfCopyUV.Get(), nullptr, nullptr };
                    ID3D11UnorderedAccessView* uvUavs[] = { m_uv[s].uav.Get() };
                    m_ctx->CSSetShader(m_csWarpUV.Get(), nullptr, 0);
                    m_ctx->CSSetShaderResources(0, 4, uvSrvs);
                    m_ctx->CSSetUnorderedAccessViews(0, 1, uvUavs, nullptr);
                    m_ctx->Dispatch(Groups(uvW), Groups(uvH), 1);

                    ID3D11ShaderResourceView* ns[4] = {};
                    ID3D11UnorderedAccessView* nu[1] = {};
                    m_ctx->CSSetShaderResources(0, 4, ns);
                    m_ctx->CSSetUnorderedAccessViews(0, 1, nu, nullptr);

                    BuildPyramid(s);
                    return true;
                } else {
                    // Coded texture has macroblock padding (e.g. 1920x1088 for 1080p) -> copy via staging with exact crop
                    D3D11_TEXTURE2D_DESC stDesc = {};
                    m_mfCopyTex->GetDesc(&stDesc);
                    stDesc.Usage = D3D11_USAGE_STAGING;
                    stDesc.BindFlags = 0;
                    stDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    ComPtr<ID3D11Texture2D> stTex;
                    if (SUCCEEDED(m_device->CreateTexture2D(&stDesc, nullptr, &stTex))) {
                        m_ctx->CopyResource(stTex.Get(), m_mfCopyTex.Get());
                        D3D11_MAPPED_SUBRESOURCE sms = {};
                        if (SUCCEEDED(m_ctx->Map(stTex.Get(), 0, D3D11_MAP_READ, 0, &sms))) {
                            const uint8_t* base = (const uint8_t*)sms.pData;
                            int stPitch = (int)sms.RowPitch;
                            int stPlaneH = (int)sd.Height;
                            D3D11_MAPPED_SUBRESOURCE ms = {};
                            if (SUCCEEDED(m_ctx->Map(m_uploadY.Get(), 0, D3D11_MAP_WRITE, 0, &ms))) {
                                const uint8_t* src = base + (size_t)cropY * stPitch + cropX;
                                uint8_t* dst = (uint8_t*)ms.pData;
                                for (int y = 0; y < visH; ++y) std::memcpy(dst + (size_t)y * ms.RowPitch, src + (size_t)y * stPitch, (size_t)visW);
                                m_ctx->Unmap(m_uploadY.Get(), 0);
                                m_ctx->CopyResource(m_yPyr[s][0].tex.Get(), m_uploadY.Get());
                            }
                            if (SUCCEEDED(m_ctx->Map(m_uploadUV.Get(), 0, D3D11_MAP_WRITE, 0, &ms))) {
                                int uvH = visH / 2, uvBytes = (visW / 2) * 2;
                                const uint8_t* src = base + (size_t)stPitch * stPlaneH + (size_t)(cropY / 2) * stPitch + (cropX & ~1);
                                uint8_t* dst = (uint8_t*)ms.pData;
                                for (int y = 0; y < uvH; ++y) std::memcpy(dst + (size_t)y * ms.RowPitch, src + (size_t)y * stPitch, (size_t)uvBytes);
                                m_ctx->Unmap(m_uploadUV.Get(), 0);
                                m_ctx->CopyResource(m_uv[s].tex.Get(), m_uploadUV.Get());
                            }
                            m_ctx->Unmap(stTex.Get(), 0);
                            BuildPyramid(s);
                            return true;
                        }
                    }
                }
            }
        }
    }

    if (!cpuBuf) return false;

    D3D11_MAPPED_SUBRESOURCE ms = {};
    if (SUCCEEDED(m_ctx->Map(m_uploadY.Get(), 0, D3D11_MAP_WRITE, 0, &ms))) {
        const uint8_t* src = cpuBuf + (size_t)cropY * pitch + cropX;
        uint8_t* dst = (uint8_t*)ms.pData;
        for (int y = 0; y < visH; ++y) {
            std::memcpy(dst + (size_t)y * ms.RowPitch, src + (size_t)y * pitch, (size_t)visW);
        }
        m_ctx->Unmap(m_uploadY.Get(), 0);
        m_ctx->CopyResource(m_yPyr[s][0].tex.Get(), m_uploadY.Get());
    } else return false;

    if (SUCCEEDED(m_ctx->Map(m_uploadUV.Get(), 0, D3D11_MAP_WRITE, 0, &ms))) {
        int uvH = visH / 2;
        int uvBytes = (visW / 2) * 2;
        const uint8_t* src = cpuBuf + (size_t)pitch * planeH + (size_t)(cropY / 2) * pitch + (cropX & ~1);
        uint8_t* dst = (uint8_t*)ms.pData;
        for (int y = 0; y < uvH; ++y) {
            std::memcpy(dst + (size_t)y * ms.RowPitch, src + (size_t)y * pitch, (size_t)uvBytes);
        }
        m_ctx->Unmap(m_uploadUV.Get(), 0);
        m_ctx->CopyResource(m_uv[s].tex.Get(), m_uploadUV.Get());
    } else return false;

    BuildPyramid(s);
    return true;
}

void GpuEngine::BuildPyramid(int slot) {
    int s = slot & 1;
    for (int l = 1; l < kLevels; ++l) {
        CBDownsample cb = {
            { (UINT)m_yPyr[s][l - 1].w, (UINT)m_yPyr[s][l - 1].h },
            { (UINT)m_yPyr[s][l].w,     (UINT)m_yPyr[s][l].h }
        };
        UpdateCB(m_cbDownsample.Get(), &cb, sizeof(cb));
        ID3D11Buffer* cbs[] = { m_cbDownsample.Get() };
        ID3D11ShaderResourceView* srvs[] = { m_yPyr[s][l - 1].srv.Get() };
        ID3D11UnorderedAccessView* uavs[] = { m_yPyr[s][l].uav.Get() };
        m_ctx->CSSetShader(m_csDownsample.Get(), nullptr, 0);
        m_ctx->CSSetConstantBuffers(0, 1, cbs);
        m_ctx->CSSetShaderResources(0, 1, srvs);
        m_ctx->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);
        m_ctx->Dispatch(Groups(m_yPyr[s][l].w), Groups(m_yPyr[s][l].h), 1);

        ID3D11ShaderResourceView* ns[] = { nullptr };
        ID3D11UnorderedAccessView* nu[] = { nullptr };
        m_ctx->CSSetShaderResources(0, 1, ns);
        m_ctx->CSSetUnorderedAccessViews(0, 1, nu, nullptr);
    }
}

void GpuEngine::DispatchFlowLevel(int slotA, int slotB, int level, bool reverse) {
    int sSrc = reverse ? (slotB & 1) : (slotA & 1);
    int sDst = reverse ? (slotA & 1) : (slotB & 1);
    const Tex2D& dstFlow = reverse ? m_flowBA[level] : m_flowAB[level];
    const Tex2D& srcA = m_yPyr[sSrc][level];
    const Tex2D& srcB = m_yPyr[sDst][level];

    CBFlow cb = {};
    cb.dim[0] = (UINT)srcA.w;
    cb.dim[1] = (UINT)srcA.h;
    cb.invDim[0] = 1.0f / (float)srcA.w;
    cb.invDim[1] = 1.0f / (float)srcA.h;
    cb.zeroBias = 0.004f;

    ID3D11SamplerState* sams[] = { m_linearSampler.Get() };
    ID3D11Buffer* cbs[] = { m_cbFlow.Get() };
    ID3D11UnorderedAccessView* uavs[] = { dstFlow.uav.Get() };

    if (level == kLevels - 1) {
        cb.coarseDim[0] = cb.coarseDim[1] = 1;
        cb.flowScale = 1.0f;
        cb.searchRadius = 4.0f;
        UpdateCB(m_cbFlow.Get(), &cb, sizeof(cb));

        ID3D11ShaderResourceView* srvs[] = { srcA.srv.Get(), srcB.srv.Get(), nullptr };
        m_ctx->CSSetShader(m_csFlowCoarse.Get(), nullptr, 0);
        m_ctx->CSSetConstantBuffers(0, 1, cbs);
        m_ctx->CSSetSamplers(0, 1, sams);
        m_ctx->CSSetShaderResources(0, 3, srvs);
        m_ctx->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);
        m_ctx->Dispatch(Groups(dstFlow.w), Groups(dstFlow.h), 1);
    } else {
        const Tex2D& coarse = reverse ? m_flowBA[level + 1] : m_flowAB[level + 1];
        cb.coarseDim[0] = (UINT)coarse.w;
        cb.coarseDim[1] = (UINT)coarse.h;
        cb.flowScale = (float)srcA.w / (float)coarse.w;
        cb.searchRadius = 2.0f;
        cb.doSubpixel = (level == 1) ? 1u : 0u;
        UpdateCB(m_cbFlow.Get(), &cb, sizeof(cb));

        ID3D11ShaderResourceView* srvs[] = { srcA.srv.Get(), srcB.srv.Get(), coarse.srv.Get() };
        m_ctx->CSSetShader(m_csFlowRefine.Get(), nullptr, 0);
        m_ctx->CSSetConstantBuffers(0, 1, cbs);
        m_ctx->CSSetSamplers(0, 1, sams);
        m_ctx->CSSetShaderResources(0, 3, srvs);
        m_ctx->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);
        m_ctx->Dispatch(Groups(dstFlow.w), Groups(dstFlow.h), 1);
    }

    ID3D11ShaderResourceView* ns[3] = {};
    ID3D11UnorderedAccessView* nu[1] = {};
    m_ctx->CSSetShaderResources(0, 3, ns);
    m_ctx->CSSetUnorderedAccessViews(0, 1, nu, nullptr);
}

void GpuEngine::DispatchFlowSmooth(int slotRef, const Tex2D& srcFlow, const Tex2D& dstFlow) {
    const Tex2D& ref = m_yPyr[slotRef & 1][1];
    CBFlow cb = {};
    cb.dim[0] = (UINT)dstFlow.w;
    cb.dim[1] = (UINT)dstFlow.h;
    cb.invDim[0] = 1.0f / (float)dstFlow.w;
    cb.invDim[1] = 1.0f / (float)dstFlow.h;
    UpdateCB(m_cbFlow.Get(), &cb, sizeof(cb));

    ID3D11Buffer* cbs[] = { m_cbFlow.Get() };
    ID3D11ShaderResourceView* srvs[] = { ref.srv.Get(), nullptr, srcFlow.srv.Get() };
    ID3D11UnorderedAccessView* uavs[] = { dstFlow.uav.Get() };
    m_ctx->CSSetShader(m_csFlowSmooth.Get(), nullptr, 0);
    m_ctx->CSSetConstantBuffers(0, 1, cbs);
    m_ctx->CSSetShaderResources(0, 3, srvs);
    m_ctx->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);
    m_ctx->Dispatch(Groups(dstFlow.w), Groups(dstFlow.h), 1);

    ID3D11ShaderResourceView* ns[3] = {};
    ID3D11UnorderedAccessView* nu[1] = {};
    m_ctx->CSSetShaderResources(0, 3, ns);
    m_ctx->CSSetUnorderedAccessViews(0, 1, nu, nullptr);
}

bool GpuEngine::EstimateFlow(int slotA, int slotB, float sceneCutThresh, bool& outSceneCut) {
    std::lock_guard<std::mutex> lock(m_ctxMutex);
    outSceneCut = false;
    if (!m_yPyr[0][0].tex) return false;

    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);

    // Atomic GPU scene-cut detector on L3
    const Tex2D& aSc = m_yPyr[slotA & 1][3];
    const Tex2D& bSc = m_yPyr[slotB & 1][3];
    UINT zeros[4] = {};
    m_ctx->ClearUnorderedAccessViewUint(m_sceneUav.Get(), zeros);
    CBScene scb = { { (UINT)aSc.w, (UINT)aSc.h }, { 0, 0 } };
    UpdateCB(m_cbScene.Get(), &scb, sizeof(scb));
    ID3D11Buffer* cbs[] = { m_cbScene.Get() };
    ID3D11ShaderResourceView* srvs[] = { aSc.srv.Get(), bSc.srv.Get() };
    ID3D11UnorderedAccessView* uavs[] = { m_sceneUav.Get() };
    m_ctx->CSSetShader(m_csSceneDiff.Get(), nullptr, 0);
    m_ctx->CSSetConstantBuffers(0, 1, cbs);
    m_ctx->CSSetShaderResources(0, 2, srvs);
    m_ctx->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);
    m_ctx->Dispatch(Groups(aSc.w), Groups(aSc.h), 1);

    ID3D11ShaderResourceView* ns[2] = {};
    ID3D11UnorderedAccessView* nu[1] = {};
    m_ctx->CSSetShaderResources(0, 2, ns);
    m_ctx->CSSetUnorderedAccessViews(0, 1, nu, nullptr);

    m_ctx->CopyResource(m_sceneStaging.Get(), m_sceneBuf.Get());
    D3D11_MAPPED_SUBRESOURCE ms = {};
    if (SUCCEEDED(m_ctx->Map(m_sceneStaging.Get(), 0, D3D11_MAP_READ, 0, &ms))) {
        const uint32_t* st = (const uint32_t*)ms.pData;
        uint32_t sumAbs = st[0], bigCnt = st[1], pixCnt = st[2];
        m_ctx->Unmap(m_sceneStaging.Get(), 0);
        if (pixCnt > 0) {
            float mad = (float)sumAbs / ((float)pixCnt * 255.0f);
            float frac = (float)bigCnt / (float)pixCnt;
            if (mad > sceneCutThresh && frac > 0.42f) {
                outSceneCut = true;
                QueryPerformanceCounter(&t1);
                m_lastFlowMs = ElapsedMs(t0, t1, m_qpcFreq);
                return true;
            }
        }
    }

    for (int l = kLevels - 1; l >= 1; --l) {
        DispatchFlowLevel(slotA, slotB, l, false);
        DispatchFlowLevel(slotA, slotB, l, true);
    }
    DispatchFlowSmooth(slotA, m_flowAB[1], m_flowABSmooth);
    DispatchFlowSmooth(slotB, m_flowBA[1], m_flowBASmooth);

    QueryPerformanceCounter(&t1);
    m_lastFlowMs = ElapsedMs(t0, t1, m_qpcFreq);
    return true;
}

void GpuEngine::BeginFrame() {
    std::lock_guard<std::mutex> lock(m_ctxMutex);
    if (!m_rtv) return;
    const float bg[4] = { 0.024f, 0.031f, 0.047f, 1.0f }; // #06080C obsidian
    m_ctx->OMSetRenderTargets(1, m_rtv.GetAddressOf(), nullptr);
    m_ctx->ClearRenderTargetView(m_rtv.Get(), bg);
}

void GpuEngine::RenderVideo(int slotA, int slotB, float phase, int mode, bool sceneCut, bool useInterp, const D2D1_RECT_F& dstRect) {
    std::lock_guard<std::mutex> lock(m_ctxMutex);
    if (!m_rtv || !m_yPyr[0][0].tex) return;

    ID3D11ShaderResourceView* blitY = nullptr;
    ID3D11ShaderResourceView* blitUV = nullptr;

    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);

    if (!useInterp || mode == 0 || phase < 0.02f) {
        blitY  = m_yPyr[slotA & 1][0].srv.Get();
        blitUV = m_uv[slotA & 1].srv.Get();
        m_lastWarpMs = 0.0;
    } else if (phase > 0.98f) {
        blitY  = m_yPyr[slotB & 1][0].srv.Get();
        blitUV = m_uv[slotB & 1].srv.Get();
        m_lastWarpMs = 0.0;
    } else if (sceneCut) {
        int pick = (phase < 0.5f) ? (slotA & 1) : (slotB & 1);
        blitY  = m_yPyr[pick][0].srv.Get();
        blitUV = m_uv[pick].srv.Get();
        m_lastWarpMs = 0.0;
    } else {
        int sA = slotA & 1;
        int sB = slotB & 1;
        uint32_t blendOnly = (mode == 2) ? 1u : 0u;
        ID3D11SamplerState* sams[] = { m_linearSampler.Get() };

        CBWarp cb = {};
        cb.outDim[0] = (UINT)m_vidW;
        cb.outDim[1] = (UINT)m_vidH;
        cb.fullDim[0] = (UINT)m_vidW;
        cb.fullDim[1] = (UINT)m_vidH;
        cb.flowScale[0] = (float)m_vidW / (float)m_flowABSmooth.w;
        cb.flowScale[1] = (float)m_vidH / (float)m_flowABSmooth.h;
        cb.phase = std::clamp(phase, 0.0f, 1.0f);
        cb.blendOnly = blendOnly;
        UpdateCB(m_cbWarp.Get(), &cb, sizeof(cb));

        ID3D11Buffer* cbs[] = { m_cbWarp.Get() };
        ID3D11ShaderResourceView* ySrvs[] = { m_yPyr[sA][0].srv.Get(), m_yPyr[sB][0].srv.Get(), m_flowABSmooth.srv.Get(), m_flowBASmooth.srv.Get() };
        ID3D11UnorderedAccessView* yUavs[] = { m_outY.uav.Get() };
        m_ctx->CSSetShader(m_csWarpY.Get(), nullptr, 0);
        m_ctx->CSSetConstantBuffers(0, 1, cbs);
        m_ctx->CSSetSamplers(0, 1, sams);
        m_ctx->CSSetShaderResources(0, 4, ySrvs);
        m_ctx->CSSetUnorderedAccessViews(0, 1, yUavs, nullptr);
        m_ctx->Dispatch(Groups(m_vidW), Groups(m_vidH), 1);

        int uvW = m_vidW / 2, uvH = m_vidH / 2;
        cb.outDim[0] = (UINT)uvW;
        cb.outDim[1] = (UINT)uvH;
        UpdateCB(m_cbWarp.Get(), &cb, sizeof(cb));
        ID3D11ShaderResourceView* uvSrvs[] = { m_uv[sA].srv.Get(), m_uv[sB].srv.Get(), m_flowABSmooth.srv.Get(), m_flowBASmooth.srv.Get() };
        ID3D11UnorderedAccessView* uvUavs[] = { m_outUV.uav.Get() };
        m_ctx->CSSetShader(m_csWarpUV.Get(), nullptr, 0);
        m_ctx->CSSetShaderResources(0, 4, uvSrvs);
        m_ctx->CSSetUnorderedAccessViews(0, 1, uvUavs, nullptr);
        m_ctx->Dispatch(Groups(uvW), Groups(uvH), 1);

        ID3D11ShaderResourceView* ns[4] = {};
        ID3D11UnorderedAccessView* nu[1] = {};
        m_ctx->CSSetShaderResources(0, 4, ns);
        m_ctx->CSSetUnorderedAccessViews(0, 1, nu, nullptr);

        blitY  = m_outY.srv.Get();
        blitUV = m_outUV.srv.Get();
        QueryPerformanceCounter(&t1);
        m_lastWarpMs = ElapsedMs(t0, t1, m_qpcFreq);
    }

    // Zero-readback GPU NV12 -> BGRA BT.709 blit onto backbuffer
    float scaleDpi = m_dpi / 96.0f;
    D3D11_VIEWPORT vp = {};
    vp.TopLeftX = dstRect.left * scaleDpi;
    vp.TopLeftY = dstRect.top * scaleDpi;
    vp.Width    = std::max(1.0f, (dstRect.right - dstRect.left) * scaleDpi);
    vp.Height   = std::max(1.0f, (dstRect.bottom - dstRect.top) * scaleDpi);
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;

    CBBlit bcb = { { 1.0f, 1.0f }, { 0.0f, 0.0f } };
    UpdateCB(m_cbBlit.Get(), &bcb, sizeof(bcb));

    m_ctx->OMSetRenderTargets(1, m_rtv.GetAddressOf(), nullptr);
    m_ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    m_ctx->OMSetDepthStencilState(m_dssNoDepth.Get(), 0);
    m_ctx->RSSetState(m_rsNoCull.Get());
    m_ctx->RSSetViewports(1, &vp);
    m_ctx->IASetInputLayout(nullptr);
    m_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_ctx->VSSetShader(m_vsQuad.Get(), nullptr, 0);
    m_ctx->VSSetConstantBuffers(0, 1, m_cbBlit.GetAddressOf());
    m_ctx->PSSetShader(m_psNV12.Get(), nullptr, 0);
    ID3D11SamplerState* sams[] = { m_linearSampler.Get() };
    m_ctx->PSSetSamplers(0, 1, sams);
    ID3D11ShaderResourceView* srvs[] = { blitY, blitUV };
    m_ctx->PSSetShaderResources(0, 2, srvs);
    m_ctx->Draw(3, 0);

    ID3D11ShaderResourceView* ns[2] = {};
    m_ctx->PSSetShaderResources(0, 2, ns);
}

bool GpuEngine::RenderVideoRife(int slotA, int slotB, float phase, bool sceneCut, const D2D1_RECT_F& dstRect, double& outGpuMs) {
    std::lock_guard<std::mutex> lock(m_ctxMutex);
    outGpuMs = 0.0;
    if (!m_rtv || !m_yPyr[0][0].tex || !m_rife.IsReady()) return false;

    int sA = slotA & 1;
    int sB = slotB & 1;

    // Boundary frames or hard scene cuts skip neural net directly for zero ghosting & zero wasted GPU work
    if (sceneCut || phase < 0.02f || phase > 0.98f) {
        int pick = (phase > 0.98f || (sceneCut && phase >= 0.5f)) ? sB : sA;
        float scaleDpi = m_dpi / 96.0f;
        D3D11_VIEWPORT vp = {};
        vp.TopLeftX = dstRect.left * scaleDpi;
        vp.TopLeftY = dstRect.top * scaleDpi;
        vp.Width    = std::max(1.0f, (dstRect.right - dstRect.left) * scaleDpi);
        vp.Height   = std::max(1.0f, (dstRect.bottom - dstRect.top) * scaleDpi);
        vp.MaxDepth = 1.0f;
        CBBlit bcb = { { 1.0f, 1.0f }, { 0.0f, 0.0f } };
        UpdateCB(m_cbBlit.Get(), &bcb, sizeof(bcb));
        m_ctx->OMSetRenderTargets(1, m_rtv.GetAddressOf(), nullptr);
        m_ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
        m_ctx->OMSetDepthStencilState(m_dssNoDepth.Get(), 0);
        m_ctx->RSSetState(m_rsNoCull.Get());
        m_ctx->RSSetViewports(1, &vp);
        m_ctx->IASetInputLayout(nullptr);
        m_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_ctx->VSSetShader(m_vsQuad.Get(), nullptr, 0);
        m_ctx->VSSetConstantBuffers(0, 1, m_cbBlit.GetAddressOf());
        m_ctx->PSSetShader(m_psNV12.Get(), nullptr, 0);
        ID3D11SamplerState* sams[] = { m_linearSampler.Get() };
        m_ctx->PSSetSamplers(0, 1, sams);
        ID3D11ShaderResourceView* srvs[] = { m_yPyr[pick][0].srv.Get(), m_uv[pick].srv.Get() };
        m_ctx->PSSetShaderResources(0, 2, srvs);
        m_ctx->Draw(3, 0);
        ID3D11ShaderResourceView* ns[2] = {};
        m_ctx->PSSetShaderResources(0, 2, ns);
        return true;
    }

    ID3D11ShaderResourceView* outRgbSrv = nullptr;
    double gpuMs = 0.0;
    if (!m_rife.Run(m_yPyr[sA][0].srv.Get(), m_uv[sA].srv.Get(),
                    m_yPyr[sB][0].srv.Get(), m_uv[sB].srv.Get(),
                    m_vidW, m_vidH, std::clamp(phase, 0.0f, 1.0f),
                    &outRgbSrv, gpuMs) || !outRgbSrv) {
        return false;
    }
    m_lastRifeMs = gpuMs;
    outGpuMs = gpuMs;

    float scaleDpi = m_dpi / 96.0f;
    D3D11_VIEWPORT vp = {};
    vp.TopLeftX = dstRect.left * scaleDpi;
    vp.TopLeftY = dstRect.top * scaleDpi;
    vp.Width    = std::max(1.0f, (dstRect.right - dstRect.left) * scaleDpi);
    vp.Height   = std::max(1.0f, (dstRect.bottom - dstRect.top) * scaleDpi);
    vp.MaxDepth = 1.0f;

    CBBlit bcb = { { 1.0f, 1.0f }, { 0.0f, 0.0f } };
    UpdateCB(m_cbBlit.Get(), &bcb, sizeof(bcb));

    m_ctx->OMSetRenderTargets(1, m_rtv.GetAddressOf(), nullptr);
    m_ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    m_ctx->OMSetDepthStencilState(m_dssNoDepth.Get(), 0);
    m_ctx->RSSetState(m_rsNoCull.Get());
    m_ctx->RSSetViewports(1, &vp);
    m_ctx->IASetInputLayout(nullptr);
    m_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_ctx->VSSetShader(m_vsQuad.Get(), nullptr, 0);
    m_ctx->VSSetConstantBuffers(0, 1, m_cbBlit.GetAddressOf());
    m_ctx->PSSetShader(m_psRgbBlit.Get(), nullptr, 0);
    ID3D11SamplerState* sams[] = { m_linearSampler.Get() };
    m_ctx->PSSetSamplers(0, 1, sams);
    m_ctx->PSSetShaderResources(0, 1, &outRgbSrv);
    m_ctx->Draw(3, 0);
    ID3D11ShaderResourceView* ns[1] = {};
    m_ctx->PSSetShaderResources(0, 1, ns);
    return true;
}

void GpuEngine::BeginOverlay() {
    m_d2dCtx->SetTarget(m_d2dTarget.Get());
    m_d2dCtx->BeginDraw();
}

void GpuEngine::EndOverlay() {
    HRESULT hr = m_d2dCtx->EndDraw();
    (void)hr;
    m_d2dCtx->SetTarget(nullptr);
}

HRESULT GpuEngine::Present(UINT syncInterval) {
    if (!m_swapChain) return E_FAIL;
    std::lock_guard<std::mutex> lock(m_ctxMutex);
    return m_swapChain->Present(syncInterval, 0);
}

bool GpuEngine::SaveBackbufferPng(const std::wstring& path) {
    std::lock_guard<std::mutex> lock(m_ctxMutex);
    if (!m_swapChain) return false;

    ComPtr<ID3D11Texture2D> backBuf;
    if (FAILED(m_swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuf)))) return false;

    D3D11_TEXTURE2D_DESC td = {};
    backBuf->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    td.MiscFlags = 0;

    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(m_device->CreateTexture2D(&td, nullptr, &staging))) return false;
    m_ctx->CopyResource(staging.Get(), backBuf.Get());

    D3D11_MAPPED_SUBRESOURCE ms = {};
    if (FAILED(m_ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &ms))) return false;

    ComPtr<IWICImagingFactory> wic;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    if (FAILED(hr)) { m_ctx->Unmap(staging.Get(), 0); return false; }

    ComPtr<IWICStream> stream;
    hr = wic->CreateStream(&stream);
    if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);

    ComPtr<IWICBitmapEncoder> enc;
    if (SUCCEEDED(hr)) hr = wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc);
    if (SUCCEEDED(hr)) hr = enc->Initialize(stream.Get(), WICBitmapEncoderNoCache);

    ComPtr<IWICBitmapFrameEncode> frame;
    if (SUCCEEDED(hr)) hr = enc->CreateNewFrame(&frame, nullptr);
    if (SUCCEEDED(hr)) hr = frame->Initialize(nullptr);
    if (SUCCEEDED(hr)) hr = frame->SetSize(td.Width, td.Height);
    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&pf);
    if (SUCCEEDED(hr)) hr = frame->WritePixels(td.Height, ms.RowPitch, ms.RowPitch * td.Height, (BYTE*)ms.pData);
    if (SUCCEEDED(hr)) hr = frame->Commit();
    if (SUCCEEDED(hr)) hr = enc->Commit();

    m_ctx->Unmap(staging.Get(), 0);
    return SUCCEEDED(hr);
}
