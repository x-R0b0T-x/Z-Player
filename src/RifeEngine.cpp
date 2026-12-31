#include "RifeEngine.h"
#include "RifeModelLayout.h"
#include "RifeShadersBytecode.h"
#include "lzma/7zTypes.h"
#include "lzma/Lzma2Dec.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <vector>

namespace {
    void* RifeSzAlloc(ISzAllocPtr, size_t sz) { return std::malloc(sz); }
    void RifeSzFree(ISzAllocPtr, void* p) { std::free(p); }
    const ISzAlloc g_RifeAlloc = { RifeSzAlloc, RifeSzFree };
}

namespace {
    struct alignas(16) CBPrepIn    { uint32_t workDim[2]; uint32_t srcDim[2]; };
    struct alignas(16) CBPrepBlock { uint32_t outDim[2]; uint32_t fullDim[2]; float timestep; float scale; uint32_t pad[2]; };
    struct alignas(16) CBConv {
        uint32_t inDim[2];
        uint32_t outDim[2];
        uint32_t inC4;
        uint32_t outC4;
        uint32_t stride;
        uint32_t pad;
        uint32_t wOffsetU32;
        uint32_t bOffsetF32;
        uint32_t doLeaky;
        uint32_t doResidual;
    };
    struct alignas(16) CBAccum { uint32_t deltaDim[2]; uint32_t fullDim[2]; float scale; uint32_t firstBlock; uint32_t pad[2]; };
    struct alignas(16) CBFinal { uint32_t srcDim[2]; uint32_t workDim[2]; float flowScale[2]; uint32_t pad[2]; };

    inline UINT Groups(int size) { return (UINT)((size + 7) / 8); }
    inline void UnbindCS(ID3D11DeviceContext* ctx, UINT nSrv, UINT nUav) {
        ID3D11ShaderResourceView* ns[8] = {};
        ID3D11UnorderedAccessView* nu[4] = {};
        if (nSrv > 0) ctx->CSSetShaderResources(0, std::min(8u, nSrv), ns);
        if (nUav > 0) ctx->CSSetUnorderedAccessViews(0, std::min(4u, nUav), nu, nullptr);
    }
}

RifeEngine::RifeEngine() {}
RifeEngine::~RifeEngine() { Shutdown(); }

void RifeEngine::Shutdown() {
    m_outUav.Reset(); m_outSrv.Reset(); m_outTex.Reset();
    m_img0 = {}; m_img1 = {};
    m_ping = {}; m_pong = {};
    m_deltaFlow = {}; m_deltaMask = {};
    m_flow = {}; m_mask = {};
    m_weightSrv.Reset(); m_weightBuf.Reset();
    m_biasSrv.Reset(); m_biasBuf.Reset();
    for (int i = 0; i < kQCount; ++i) {
        m_qDisjoint[i].Reset(); m_qStart[i].Reset(); m_qEnd[i].Reset();
        m_qHasData[i] = false;
    }
    m_cbPrepIn.Reset(); m_cbPrepBlock.Reset(); m_cbConv.Reset(); m_cbAccum.Reset(); m_cbFinal.Reset();
    m_csPrepInput.Reset(); m_csPrepBlock0.Reset(); m_csPrepBlockN.Reset();
    m_csConv3x3.Reset(); m_csDeconvPS2.Reset(); m_csAccumFlow.Reset(); m_csFinalRender.Reset();
    m_linearSampler.Reset();
    m_device = nullptr;
    m_ctx = nullptr;
    m_ready = false;
    m_srcW = m_srcH = m_workW = m_workH = 0;
}

bool RifeEngine::CreateConstBuffer(UINT size, ComPtr<ID3D11Buffer>& out) {
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = (size + 15u) & ~15u;
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    return SUCCEEDED(m_device->CreateBuffer(&bd, nullptr, &out));
}

void RifeEngine::UpdateCB(ID3D11Buffer* cb, const void* data, size_t size) {
    D3D11_MAPPED_SUBRESOURCE ms = {};
    if (SUCCEEDED(m_ctx->Map(cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        std::memcpy(ms.pData, data, size);
        m_ctx->Unmap(cb, 0);
    }
}

bool RifeEngine::CreateBuf(size_t elemSize, size_t elemCount, bool uav, ComPtr<ID3D11Buffer>& buf,
    ComPtr<ID3D11ShaderResourceView>& srv, ComPtr<ID3D11UnorderedAccessView>& uavOut)
{
    buf.Reset(); srv.Reset(); uavOut.Reset();
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = (UINT)(elemSize * elemCount);
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | (uav ? D3D11_BIND_UNORDERED_ACCESS : 0);
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = (UINT)elemSize;
    if (FAILED(m_device->CreateBuffer(&bd, nullptr, &buf))) return false;

    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = DXGI_FORMAT_UNKNOWN;
    sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    sd.Buffer.NumElements = (UINT)elemCount;
    if (FAILED(m_device->CreateShaderResourceView(buf.Get(), &sd, &srv))) return false;

    if (uav) {
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
        ud.Format = DXGI_FORMAT_UNKNOWN;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.NumElements = (UINT)elemCount;
        if (FAILED(m_device->CreateUnorderedAccessView(buf.Get(), &ud, &uavOut))) return false;
    }
    return true;
}

bool RifeEngine::LoadWeightsFromMemory(const uint8_t* data, size_t size) {
    if (!data || size < 16) return false;
    std::vector<uint8_t> decompBuf;
    if (std::memcmp(data, "ZRL2", 4) == 0) {
        uint32_t rawSize = 0;
        std::memcpy(&rawSize, data + 4, 4);
        Byte prop = data[8];
        if (rawSize < 16 || rawSize > 64u * 1024u * 1024u || (rawSize - 16) % 2 != 0) return false;
        std::vector<uint8_t> planar(rawSize);
        SizeT destLen = rawSize;
        SizeT srcLen = size - 12;
        ELzmaStatus status = LZMA_STATUS_NOT_SPECIFIED;
        if (Lzma2Decode(planar.data(), &destLen, data + 12, &srcLen, prop, LZMA_FINISH_END, &status, &g_RifeAlloc) != SZ_OK || destLen != rawSize) {
            return false;
        }
        decompBuf.resize(rawSize);
        std::memcpy(decompBuf.data(), planar.data(), 16);
        size_t body = rawSize - 16;
        size_t half = body / 2;
        const uint8_t* lo = planar.data() + 16;
        const uint8_t* hi = planar.data() + 16 + half;
        uint8_t* dst = decompBuf.data() + 16;
        for (size_t i = 0; i < half; ++i) {
            dst[i * 2] = lo[i];
            dst[i * 2 + 1] = hi[i];
        }
        data = decompBuf.data();
        size = decompBuf.size();
    }
    if (std::memcmp(data, "ZRFP", 4) != 0) return false;
    uint32_t ver = 0, wU32 = 0, bF32 = 0;
    std::memcpy(&ver, data + 4, 4);
    std::memcpy(&wU32, data + 8, 4);
    std::memcpy(&bF32, data + 12, 4);
    if (ver != 1 || wU32 != ZPRifeLayout::kTotalWeightU32 || bF32 != ZPRifeLayout::kTotalBiasF32) return false;
    size_t need = 16 + (size_t)wU32 * 4 + (size_t)bF32 * 4;
    if (size < need) return false;

    const uint8_t* wPtr = data + 16;
    const uint8_t* bPtr = wPtr + (size_t)wU32 * 4;

    D3D11_BUFFER_DESC wbd = {};
    wbd.ByteWidth = wU32 * 4;
    wbd.Usage = D3D11_USAGE_IMMUTABLE;
    wbd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    wbd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    wbd.StructureByteStride = 4;
    D3D11_SUBRESOURCE_DATA wsd = { wPtr, 0, 0 };
    if (FAILED(m_device->CreateBuffer(&wbd, &wsd, &m_weightBuf))) return false;

    D3D11_SHADER_RESOURCE_VIEW_DESC wsv = {};
    wsv.Format = DXGI_FORMAT_UNKNOWN;
    wsv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    wsv.Buffer.NumElements = wU32;
    if (FAILED(m_device->CreateShaderResourceView(m_weightBuf.Get(), &wsv, &m_weightSrv))) return false;

    D3D11_BUFFER_DESC bbd = {};
    bbd.ByteWidth = bF32 * 4;
    bbd.Usage = D3D11_USAGE_IMMUTABLE;
    bbd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    bbd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bbd.StructureByteStride = 4;
    D3D11_SUBRESOURCE_DATA bsd = { bPtr, 0, 0 };
    if (FAILED(m_device->CreateBuffer(&bbd, &bsd, &m_biasBuf))) return false;

    D3D11_SHADER_RESOURCE_VIEW_DESC bsv = {};
    bsv.Format = DXGI_FORMAT_UNKNOWN;
    bsv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    bsv.Buffer.NumElements = bF32;
    if (FAILED(m_device->CreateShaderResourceView(m_biasBuf.Get(), &bsv, &m_biasSrv))) return false;

    return true;
}

bool RifeEngine::Init(ID3D11Device* device, ID3D11DeviceContext* ctx, HMODULE hMod, const wchar_t* fallbackFile) {
    Shutdown();
    if (!device || !ctx) return false;
    m_device = device;
    m_ctx = ctx;

    // 1. Load embedded RCDATA resource 201 directly from Z-Player.exe (zero temp extraction!)
    bool loaded = false;
    HMODULE mod = hMod ? hMod : GetModuleHandleW(nullptr);
    HRSRC hr = FindResourceW(mod, MAKEINTRESOURCEW(201), MAKEINTRESOURCEW(10)); // RT_RCDATA
    if (hr) {
        DWORD sz = SizeofResource(mod, hr);
        HGLOBAL hg = LoadResource(mod, hr);
        if (hg && sz > 16) {
            const uint8_t* ptr = (const uint8_t*)LockResource(hg);
            loaded = LoadWeightsFromMemory(ptr, sz);
        }
    }
    if (!loaded && fallbackFile) {
        std::ifstream f(fallbackFile, std::ios::binary | std::ios::ate);
        if (f) {
            size_t sz = (size_t)f.tellg();
            f.seekg(0);
            std::vector<uint8_t> tmp(sz);
            if (f.read((char*)tmp.data(), sz)) {
                loaded = LoadWeightsFromMemory(tmp.data(), sz);
            }
        }
    }
    if (!loaded) return false;

    // 2. Load precompiled compute shaders
    bool ok = true;
    ok &= SUCCEEDED(device->CreateComputeShader(ZPRifeShaders::kCS_RifePrepInput,     ZPRifeShaders::kCS_RifePrepInputSize,     nullptr, &m_csPrepInput));
    ok &= SUCCEEDED(device->CreateComputeShader(ZPRifeShaders::kCS_RifePrepBlock0,    ZPRifeShaders::kCS_RifePrepBlock0Size,    nullptr, &m_csPrepBlock0));
    ok &= SUCCEEDED(device->CreateComputeShader(ZPRifeShaders::kCS_RifePrepBlockN,    ZPRifeShaders::kCS_RifePrepBlockNSize,    nullptr, &m_csPrepBlockN));
    ok &= SUCCEEDED(device->CreateComputeShader(ZPRifeShaders::kCS_RifeConv3x3,       ZPRifeShaders::kCS_RifeConv3x3Size,       nullptr, &m_csConv3x3));
    ok &= SUCCEEDED(device->CreateComputeShader(ZPRifeShaders::kCS_RifeDeconv4x4_PS2, ZPRifeShaders::kCS_RifeDeconv4x4_PS2Size, nullptr, &m_csDeconvPS2));
    ok &= SUCCEEDED(device->CreateComputeShader(ZPRifeShaders::kCS_RifeAccumFlow,     ZPRifeShaders::kCS_RifeAccumFlowSize,     nullptr, &m_csAccumFlow));
    ok &= SUCCEEDED(device->CreateComputeShader(ZPRifeShaders::kCS_RifeFinalRender,   ZPRifeShaders::kCS_RifeFinalRenderSize,   nullptr, &m_csFinalRender));
    if (!ok) return false;

    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(device->CreateSamplerState(&sd, &m_linearSampler))) return false;

    if (!CreateConstBuffer(sizeof(CBPrepIn), m_cbPrepIn) ||
        !CreateConstBuffer(sizeof(CBPrepBlock), m_cbPrepBlock) ||
        !CreateConstBuffer(sizeof(CBConv), m_cbConv) ||
        !CreateConstBuffer(sizeof(CBAccum), m_cbAccum) ||
        !CreateConstBuffer(sizeof(CBFinal), m_cbFinal)) {
        return false;
    }

    // GPU timestamp queries for real GPU timing without pipeline stalls
    for (int i = 0; i < kQCount; ++i) {
        D3D11_QUERY_DESC qd = {};
        qd.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
        device->CreateQuery(&qd, &m_qDisjoint[i]);
        qd.Query = D3D11_QUERY_TIMESTAMP;
        device->CreateQuery(&qd, &m_qStart[i]);
        device->CreateQuery(&qd, &m_qEnd[i]);
    }

    m_ready = true;
    return true;
}

bool RifeEngine::EnsureWorkBuffers(int srcW, int srcH) {
    if (m_srcW == srcW && m_srcH == srcH && m_outTex) return true;
    m_srcW = srcW;
    m_srcH = srcH;

    // Pick real-time working resolution (multiple of 32, max 640 on long side -> blistering fast 60fps on RTX 4080,
    // while warping FULL NATIVE srcW x srcH NV12 frames at output!)
    float maxLong = 640.0f;
    float s = std::min(1.0f, maxLong / (float)std::max(srcW, srcH));
    m_workW = std::max(128, (((int)(srcW * s) + 16) / 32) * 32);
    m_workH = std::max(128, (((int)(srcH * s) + 16) / 32) * 32);

    size_t pix = (size_t)m_workW * (size_t)m_workH;
    // Largest intermediate feature tensor: Block 3 input (workW*workH*3 float4) or Block 2 stem/res (workW/4*workH/4*24 float4)
    size_t maxFloat4 = std::max<size_t>(pix * 3, ((size_t)(m_workW / 4) * (size_t)(m_workH / 4)) * 24);
    maxFloat4 = std::max<size_t>(maxFloat4, ((size_t)(m_workW / 2) * (size_t)(m_workH / 2)) * 16);
    maxFloat4 = std::max<size_t>(maxFloat4, ((size_t)(m_workW / 8) * (size_t)(m_workH / 8)) * 48);

    bool ok = true;
    ok &= CreateBuf(16, pix, true, m_img0.buf, m_img0.srv, m_img0.uav);
    ok &= CreateBuf(16, pix, true, m_img1.buf, m_img1.srv, m_img1.uav);
    ok &= CreateBuf(16, maxFloat4, true, m_ping.buf, m_ping.srv, m_ping.uav);
    ok &= CreateBuf(16, maxFloat4, true, m_pong.buf, m_pong.srv, m_pong.uav);
    ok &= CreateBuf(16, pix, true, m_deltaFlow.buf, m_deltaFlow.srv, m_deltaFlow.uav);
    ok &= CreateBuf(4,  pix, true, m_deltaMask.buf, m_deltaMask.srv, m_deltaMask.uav);
    ok &= CreateBuf(16, pix, true, m_flow.buf, m_flow.srv, m_flow.uav);
    ok &= CreateBuf(4,  pix, true, m_mask.buf, m_mask.srv, m_mask.uav);

    m_outUav.Reset(); m_outSrv.Reset(); m_outTex.Reset();
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = (UINT)srcW;
    td.Height = (UINT)srcH;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    ok &= SUCCEEDED(m_device->CreateTexture2D(&td, nullptr, &m_outTex));
    ok &= SUCCEEDED(m_device->CreateShaderResourceView(m_outTex.Get(), nullptr, &m_outSrv));
    ok &= SUCCEEDED(m_device->CreateUnorderedAccessView(m_outTex.Get(), nullptr, &m_outUav));
    return ok;
}

void RifeEngine::RunConv(int layerIdx, int inW, int inH, ID3D11ShaderResourceView* inSrv,
    ID3D11ShaderResourceView* resSrv, ID3D11UnorderedAccessView* outUav, bool doResidual, bool doLeaky)
{
    const auto& ly = ZPRifeLayout::kLayers[layerIdx];
    int outW = (ly.stride == 2) ? (inW / 2) : inW;
    int outH = (ly.stride == 2) ? (inH / 2) : inH;

    CBConv cb = {};
    cb.inDim[0] = (UINT)inW; cb.inDim[1] = (UINT)inH;
    cb.outDim[0] = (UINT)outW; cb.outDim[1] = (UINT)outH;
    cb.inC4 = (UINT)ly.inC4;
    cb.outC4 = (UINT)ly.outC4;
    cb.stride = (UINT)ly.stride;
    cb.pad = (UINT)ly.pad;
    cb.wOffsetU32 = ly.wOffsetU32;
    cb.bOffsetF32 = ly.bOffsetF32;
    cb.doLeaky = doLeaky ? 1u : 0u;
    cb.doResidual = doResidual ? 1u : 0u;
    UpdateCB(m_cbConv.Get(), &cb, sizeof(cb));

    ID3D11ShaderResourceView* srvs[] = { inSrv, m_weightSrv.Get(), m_biasSrv.Get(), resSrv };
    ID3D11UnorderedAccessView* uavs[] = { outUav };
    m_ctx->CSSetShader(m_csConv3x3.Get(), nullptr, 0);
    m_ctx->CSSetConstantBuffers(0, 1, m_cbConv.GetAddressOf());
    m_ctx->CSSetShaderResources(0, 4, srvs);
    m_ctx->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);
    m_ctx->Dispatch(Groups(outW), Groups(outH), (UINT)ly.outC4);
    UnbindCS(m_ctx, 4, 1);
}

void RifeEngine::RunDeconv(int layerIdx, int inW, int inH, ID3D11ShaderResourceView* inSrv) {
    const auto& ly = ZPRifeLayout::kLayers[layerIdx];
    int outW = inW * 4;
    int outH = inH * 4;

    CBConv cb = {};
    cb.inDim[0] = (UINT)inW; cb.inDim[1] = (UINT)inH;
    cb.outDim[0] = (UINT)outW; cb.outDim[1] = (UINT)outH;
    cb.inC4 = (UINT)ly.inC4;
    cb.outC4 = (UINT)ly.outC4;
    cb.stride = 2; cb.pad = 1;
    cb.wOffsetU32 = ly.wOffsetU32;
    cb.bOffsetF32 = ly.bOffsetF32;
    UpdateCB(m_cbConv.Get(), &cb, sizeof(cb));

    ID3D11ShaderResourceView* srvs[] = { inSrv, m_weightSrv.Get(), m_biasSrv.Get() };
    ID3D11UnorderedAccessView* uavs[] = { m_deltaFlow.uav.Get(), m_deltaMask.uav.Get() };
    m_ctx->CSSetShader(m_csDeconvPS2.Get(), nullptr, 0);
    m_ctx->CSSetConstantBuffers(0, 1, m_cbConv.GetAddressOf());
    m_ctx->CSSetShaderResources(0, 3, srvs);
    m_ctx->CSSetUnorderedAccessViews(0, 2, uavs, nullptr);
    m_ctx->Dispatch(Groups(outW), Groups(outH), 1);
    UnbindCS(m_ctx, 3, 2);
}

void RifeEngine::RunAccum(int deltaW, int deltaH, float scale, bool firstBlock) {
    CBAccum cb = {};
    cb.deltaDim[0] = (UINT)deltaW; cb.deltaDim[1] = (UINT)deltaH;
    cb.fullDim[0] = (UINT)m_workW; cb.fullDim[1] = (UINT)m_workH;
    cb.scale = scale;
    cb.firstBlock = firstBlock ? 1u : 0u;
    UpdateCB(m_cbAccum.Get(), &cb, sizeof(cb));

    ID3D11ShaderResourceView* srvs[] = { m_deltaFlow.srv.Get(), m_deltaMask.srv.Get() };
    ID3D11UnorderedAccessView* uavs[] = { m_flow.uav.Get(), m_mask.uav.Get() };
    m_ctx->CSSetShader(m_csAccumFlow.Get(), nullptr, 0);
    m_ctx->CSSetConstantBuffers(0, 1, m_cbAccum.GetAddressOf());
    m_ctx->CSSetShaderResources(0, 2, srvs);
    m_ctx->CSSetUnorderedAccessViews(0, 2, uavs, nullptr);
    m_ctx->Dispatch(Groups(m_workW), Groups(m_workH), 1);
    UnbindCS(m_ctx, 2, 2);
}

bool RifeEngine::Run(
    ID3D11ShaderResourceView* yA, ID3D11ShaderResourceView* uvA,
    ID3D11ShaderResourceView* yB, ID3D11ShaderResourceView* uvB,
    int srcW, int srcH, float phase,
    ID3D11ShaderResourceView** outRgbSrv,
    double& outGpuMs)
{
    if (!m_ready || !yA || !uvA || !yB || !uvB || !outRgbSrv) return false;
    if (!EnsureWorkBuffers(srcW, srcH)) return false;

    // Poll oldest GPU timestamp query without stalling
    int prevQ = (m_qIdx + 1) % kQCount;
    if (m_qHasData[prevQ] && m_qDisjoint[prevQ] && m_qStart[prevQ] && m_qEnd[prevQ]) {
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disj = {};
        if (m_ctx->GetData(m_qDisjoint[prevQ].Get(), &disj, sizeof(disj), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && !disj.Disjoint && disj.Frequency > 0) {
            UINT64 t0 = 0, t1 = 0;
            if (m_ctx->GetData(m_qStart[prevQ].Get(), &t0, sizeof(t0), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
                m_ctx->GetData(m_qEnd[prevQ].Get(),   &t1, sizeof(t1), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && t1 > t0) {
                m_lastGpuMs = (double)(t1 - t0) * 1000.0 / (double)disj.Frequency;
            }
        }
    }

    int q = m_qIdx;
    if (m_qDisjoint[q]) {
        m_ctx->Begin(m_qDisjoint[q].Get());
        m_ctx->End(m_qStart[q].Get());
    }

    ID3D11SamplerState* sams[] = { m_linearSampler.Get() };
    m_ctx->CSSetSamplers(0, 1, sams);

    // 1. Prepare work-resolution RGB tensors img0, img1 from NV12
    CBPrepIn pIn = { { (UINT)m_workW, (UINT)m_workH }, { (UINT)srcW, (UINT)srcH } };
    UpdateCB(m_cbPrepIn.Get(), &pIn, sizeof(pIn));
    m_ctx->CSSetShader(m_csPrepInput.Get(), nullptr, 0);
    m_ctx->CSSetConstantBuffers(0, 1, m_cbPrepIn.GetAddressOf());
    {
        ID3D11ShaderResourceView* srvs[] = { yA, uvA };
        ID3D11UnorderedAccessView* uavs[] = { m_img0.uav.Get() };
        m_ctx->CSSetShaderResources(0, 2, srvs);
        m_ctx->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);
        m_ctx->Dispatch(Groups(m_workW), Groups(m_workH), 1);
        UnbindCS(m_ctx, 2, 1);
    }
    {
        ID3D11ShaderResourceView* srvs[] = { yB, uvB };
        ID3D11UnorderedAccessView* uavs[] = { m_img1.uav.Get() };
        m_ctx->CSSetShaderResources(0, 2, srvs);
        m_ctx->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);
        m_ctx->Dispatch(Groups(m_workW), Groups(m_workH), 1);
        UnbindCS(m_ctx, 2, 1);
    }

    // 2. Run 4 IFBlocks (scales: 8, 4, 2, 1)
    static const int kScales[4] = { 8, 4, 2, 1 };
    for (int b = 0; b < 4; ++b) {
        int sc = kScales[b];
        int bw = m_workW / sc;
        int bh = m_workH / sc;

        CBPrepBlock pb = {};
        pb.outDim[0] = (UINT)bw; pb.outDim[1] = (UINT)bh;
        pb.fullDim[0] = (UINT)m_workW; pb.fullDim[1] = (UINT)m_workH;
        pb.timestep = phase;
        pb.scale = (float)sc;
        UpdateCB(m_cbPrepBlock.Get(), &pb, sizeof(pb));

        m_ctx->CSSetConstantBuffers(0, 1, m_cbPrepBlock.GetAddressOf());
        if (b == 0) {
            ID3D11ShaderResourceView* srvs[] = { m_img0.srv.Get(), m_img1.srv.Get() };
            ID3D11UnorderedAccessView* uavs[] = { m_ping.uav.Get() };
            m_ctx->CSSetShader(m_csPrepBlock0.Get(), nullptr, 0);
            m_ctx->CSSetShaderResources(0, 2, srvs);
            m_ctx->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);
            m_ctx->Dispatch(Groups(bw), Groups(bh), 1);
            UnbindCS(m_ctx, 2, 1);
        } else {
            ID3D11ShaderResourceView* srvs[] = { m_img0.srv.Get(), m_img1.srv.Get(), m_flow.srv.Get(), m_mask.srv.Get() };
            ID3D11UnorderedAccessView* uavs[] = { m_ping.uav.Get() };
            m_ctx->CSSetShader(m_csPrepBlockN.Get(), nullptr, 0);
            m_ctx->CSSetShaderResources(0, 4, srvs);
            m_ctx->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);
            m_ctx->Dispatch(Groups(bw), Groups(bh), 1);
            UnbindCS(m_ctx, 4, 1);
        }

        // Stem: 2 stride-2 convs (LeakyReLU 0.2)
        RunConv(ZPRifeLayout::kBlockStem[b][0], bw, bh, m_ping.srv.Get(), nullptr, m_pong.uav.Get(), false, true);
        int mw = bw / 2, mh = bh / 2;
        RunConv(ZPRifeLayout::kBlockStem[b][1], mw, mh, m_pong.srv.Get(), nullptr, m_ping.uav.Get(), false, true);
        mw /= 2; mh /= 2;

        // 8 residual conv blocks (y = LeakyReLU(conv(x) + x, 0.2))
        GPUBuf* cur = &m_ping;
        GPUBuf* nxt = &m_pong;
        for (int r = 0; r < 8; ++r) {
            RunConv(ZPRifeLayout::kBlockRes[b][r], mw, mh, cur->srv.Get(), cur->srv.Get(), nxt->uav.Get(), true, true);
            std::swap(cur, nxt);
        }

        // Deconv 4x4 stride-2 + PixelShuffle 2x -> delta flow (4ch) & delta mask (1ch) at (bw x bh)
        RunDeconv(ZPRifeLayout::kBlockDeconv[b], mw, mh, cur->srv.Get());

        // Accumulate into full work-resolution flow & mask
        RunAccum(bw, bh, (float)sc, b == 0);
    }

    // 3. Final full-native-resolution NV12 warp + Sigmoid mask blend -> RGBA8 texture
    CBFinal fin = {};
    fin.srcDim[0] = (UINT)srcW; fin.srcDim[1] = (UINT)srcH;
    fin.workDim[0] = (UINT)m_workW; fin.workDim[1] = (UINT)m_workH;
    fin.flowScale[0] = (float)srcW / (float)m_workW;
    fin.flowScale[1] = (float)srcH / (float)m_workH;
    UpdateCB(m_cbFinal.Get(), &fin, sizeof(fin));

    ID3D11ShaderResourceView* fSrvs[] = { yA, uvA, yB, uvB, m_flow.srv.Get(), m_mask.srv.Get() };
    ID3D11UnorderedAccessView* fUavs[] = { m_outUav.Get() };
    m_ctx->CSSetShader(m_csFinalRender.Get(), nullptr, 0);
    m_ctx->CSSetConstantBuffers(0, 1, m_cbFinal.GetAddressOf());
    m_ctx->CSSetShaderResources(0, 6, fSrvs);
    m_ctx->CSSetUnorderedAccessViews(0, 1, fUavs, nullptr);
    m_ctx->Dispatch(Groups(srcW), Groups(srcH), 1);
    UnbindCS(m_ctx, 6, 1);

    if (m_qDisjoint[q]) {
        m_ctx->End(m_qEnd[q].Get());
        m_ctx->End(m_qDisjoint[q].Get());
        m_qHasData[q] = true;
    }
    m_qIdx = (m_qIdx + 1) % kQCount;

    *outRgbSrv = m_outSrv.Get();
    outGpuMs = m_lastGpuMs;
    return true;
}

bool RifeEngine::ReadbackOutputRgba(int& outW, int& outH, uint8_t* dstRgba, size_t dstPitch) {
    if (!m_outTex || !dstRgba) return false;
    D3D11_TEXTURE2D_DESC td = {};
    m_outTex->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> st;
    if (FAILED(m_device->CreateTexture2D(&td, nullptr, &st))) return false;
    m_ctx->CopyResource(st.Get(), m_outTex.Get());
    D3D11_MAPPED_SUBRESOURCE ms = {};
    if (FAILED(m_ctx->Map(st.Get(), 0, D3D11_MAP_READ, 0, &ms))) return false;
    for (UINT y = 0; y < td.Height; ++y) {
        std::memcpy(dstRgba + (size_t)y * dstPitch, (const uint8_t*)ms.pData + (size_t)y * ms.RowPitch, (size_t)td.Width * 4);
    }
    m_ctx->Unmap(st.Get(), 0);
    outW = (int)td.Width;
    outH = (int)td.Height;
    return true;
}
