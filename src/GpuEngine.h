#pragma once

#include <windows.h>
#include <d3d11.h>
#include <d3d11_4.h>
#include <dxgi1_4.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <cstdint>
#include <mutex>
#include <string>
#include "RifeEngine.h"

using Microsoft::WRL::ComPtr;

class GpuEngine {
public:
    GpuEngine();
    ~GpuEngine();

    bool Init(HWND hwnd, UINT width, UINT height);
    void Shutdown();
    bool Resize(UINT width, UINT height);

    ID3D11Device* GetD3DDevice() const { return m_device.Get(); }
    ID3D11DeviceContext* GetD3DContext() const { return m_ctx.Get(); }
    ID2D1DeviceContext* GetD2DContext() const { return m_d2dCtx.Get(); }
    IDWriteFactory* GetDWriteFactory() const { return m_dwrite.Get(); }
    std::mutex& GetDeviceMutex() { return m_ctxMutex; }

    UINT GetSwapWidth() const { return m_swapW; }
    UINT GetSwapHeight() const { return m_swapH; }
    float GetDpi() const { return m_dpi; }
    void SetDpi(float dpi);

    const WCHAR* GetGpuName() const { return m_gpuName; }
    uint64_t GetDedicatedVramMB() const { return m_dedicatedVramMB; }
    void QueryVramMB(uint64_t& usedMB, uint64_t& budgetMB);
    bool IsRifeReady() const { return m_rife.IsReady(); }
    double GetLastFlowMs() const { return m_lastFlowMs; }
    double GetLastWarpMs() const { return m_lastWarpMs; }
    double GetLastRifeMs() const { return m_lastRifeMs; }
    double GetLastTotalMs() const { return m_lastFlowMs + m_lastWarpMs; }
    int GetVideoWidth() const { return m_vidW; }
    int GetVideoHeight() const { return m_vidH; }

    // Ensure GPU MEMC frame resources exist for video dimensions (coded texture size + visible crop).
    bool EnsureVideoResources(int visW, int visH);

    // Upload NV12 frame into slot 0 or 1.
    // Supports BOTH zero-copy GPU-to-GPU from Media Foundation (dxgiTex != nullptr)
    // AND CPU staging upload (cpuBuf != nullptr).
    bool UploadFrame(
        ID3D11Texture2D* dxgiTex, UINT subIdx,
        const uint8_t* cpuBuf, int pitch, int planeH,
        int cropX, int cropY, int visW, int visH,
        int slot);

    // Run 5-level pyramid + atomic scene cut + coarse-to-fine bidirectional optical flow + bilateral smooth.
    bool EstimateFlow(int slotA, int slotB, float sceneCutThresh, bool& outSceneCut);

    // Begin frame: clears backbuffer to obsidian (#06080C).
    void BeginFrame();

    // Render video frame (either direct slot or GPU-warped MEMC frame at phase t) directly to backbuffer.
    // Zero CPU readback!
    void RenderVideo(int slotA, int slotB, float phase, int mode, bool sceneCut, bool useInterp, const D2D1_RECT_F& dstRect);

    // Render video frame via embedded RIFE v4.6 neural optical flow (zero CPU readback!).
    // Returns false if RIFE cannot run (caller falls back seamlessly to MEMC).
    bool RenderVideoRife(int slotA, int slotB, float phase, bool sceneCut, const D2D1_RECT_F& dstRect, double& outGpuMs);

    // Begin/End Direct2D overlay pass on top of video.
    void BeginOverlay();
    void EndOverlay();

    // Present swapchain (syncInterval 0 or 1).
    HRESULT Present(UINT syncInterval);

    // Capture current swapchain backbuffer to PNG via WIC (for automated visual verification).
    bool SaveBackbufferPng(const std::wstring& path);

private:
    static constexpr int kLevels = 5;

    struct Tex2D {
        ComPtr<ID3D11Texture2D> tex;
        ComPtr<ID3D11ShaderResourceView> srv;
        ComPtr<ID3D11UnorderedAccessView> uav;
        int w = 0;
        int h = 0;
    };

    bool CreateSwapChainAndTargets(HWND hwnd, UINT w, UINT h);
    void ReleaseRenderTargets();
    bool LoadPrecompiledShaders();
    bool CreateConstBuffer(UINT size, ComPtr<ID3D11Buffer>& out);
    void UpdateCB(ID3D11Buffer* cb, const void* data, size_t size);
    bool CreateTex(int w, int h, DXGI_FORMAT fmt, bool uav, bool srv, Tex2D& out);
    bool CreateStagingTex(int w, int h, DXGI_FORMAT fmt, bool cpuWrite, ComPtr<ID3D11Texture2D>& out);
    void ReleaseVideoResources();
    void BuildPyramid(int slot);
    void DispatchFlowLevel(int slotA, int slotB, int level, bool reverse);
    void DispatchFlowSmooth(int slotRef, const Tex2D& srcFlow, const Tex2D& dstFlow);

    HWND m_hwnd = nullptr;
    UINT m_swapW = 0;
    UINT m_swapH = 0;
    float m_dpi = 96.0f;
    WCHAR m_gpuName[128] = L"GPU D3D11";
    uint64_t m_dedicatedVramMB = 0;
    ComPtr<IDXGIAdapter3> m_adapter3;
    RifeEngine m_rife;

    std::mutex m_ctxMutex;
    LARGE_INTEGER m_qpcFreq = {};
    double m_lastFlowMs = 0.0;
    double m_lastWarpMs = 0.0;
    double m_lastRifeMs = 0.0;

    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11DeviceContext> m_ctx;
    ComPtr<IDXGISwapChain1> m_swapChain;
    ComPtr<ID3D11RenderTargetView> m_rtv;

    ComPtr<ID2D1Factory1> m_d2dFactory;
    ComPtr<ID2D1Device> m_d2dDevice;
    ComPtr<ID2D1DeviceContext> m_d2dCtx;
    ComPtr<ID2D1Bitmap1> m_d2dTarget;
    ComPtr<IDWriteFactory> m_dwrite;

    // Precompiled shaders
    ComPtr<ID3D11ComputeShader> m_csDownsample;
    ComPtr<ID3D11ComputeShader> m_csSceneDiff;
    ComPtr<ID3D11ComputeShader> m_csFlowCoarse;
    ComPtr<ID3D11ComputeShader> m_csFlowRefine;
    ComPtr<ID3D11ComputeShader> m_csFlowSmooth;
    ComPtr<ID3D11ComputeShader> m_csWarpY;
    ComPtr<ID3D11ComputeShader> m_csWarpUV;
    ComPtr<ID3D11VertexShader>  m_vsQuad;
    ComPtr<ID3D11PixelShader>   m_psNV12;
    ComPtr<ID3D11PixelShader>   m_psRgbBlit;
    ComPtr<ID3D11SamplerState>  m_linearSampler;
    ComPtr<ID3D11RasterizerState> m_rsNoCull;
    ComPtr<ID3D11DepthStencilState> m_dssNoDepth;

    // Constant & scene buffers
    ComPtr<ID3D11Buffer> m_cbDownsample;
    ComPtr<ID3D11Buffer> m_cbScene;
    ComPtr<ID3D11Buffer> m_cbFlow;
    ComPtr<ID3D11Buffer> m_cbWarp;
    ComPtr<ID3D11Buffer> m_cbBlit;
    ComPtr<ID3D11Buffer> m_sceneBuf;
    ComPtr<ID3D11UnorderedAccessView> m_sceneUav;
    ComPtr<ID3D11Buffer> m_sceneStaging;

    // Video frame resources
    int m_vidW = 0;
    int m_vidH = 0;
    Tex2D m_yPyr[2][kLevels];
    Tex2D m_uv[2];
    Tex2D m_flowAB[kLevels];
    Tex2D m_flowBA[kLevels];
    Tex2D m_flowABSmooth;
    Tex2D m_flowBASmooth;
    Tex2D m_outY;
    Tex2D m_outUV;

    // Temporary single-slice NV12 texture for zero-copy MF GPU unwrap
    ComPtr<ID3D11Texture2D> m_mfCopyTex;
    ComPtr<ID3D11ShaderResourceView> m_mfCopyY;
    ComPtr<ID3D11ShaderResourceView> m_mfCopyUV;
    int m_mfCopyW = 0;
    int m_mfCopyH = 0;

    // Staging textures for CPU fallback upload
    ComPtr<ID3D11Texture2D> m_uploadY;
    ComPtr<ID3D11Texture2D> m_uploadUV;
};
