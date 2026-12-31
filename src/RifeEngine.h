#pragma once

#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include <string>

using Microsoft::WRL::ComPtr;

// Native D3D11 compute-shader runtime for MIT-licensed RIFE v4.6 optical flow interpolation.
// Weights are loaded directly from embedded PE RCDATA resource 201 (zero temp extraction, zero DLLs).
class RifeEngine {
public:
    RifeEngine();
    ~RifeEngine();

    bool Init(ID3D11Device* device, ID3D11DeviceContext* ctx, HMODULE hMod = nullptr, const wchar_t* fallbackFile = nullptr);
    void Shutdown();

    bool IsReady() const { return m_ready; }
    int GetWorkWidth() const { return m_workW; }
    int GetWorkHeight() const { return m_workH; }

    // Runs full RIFE v4.6 4-block neural interpolation on two NV12 GPU SRVs at arbitrary phase t in (0, 1).
    // Returns SRV of native-resolution RGBA8 output texture and measured GPU time in milliseconds.
    bool Run(
        ID3D11ShaderResourceView* yA, ID3D11ShaderResourceView* uvA,
        ID3D11ShaderResourceView* yB, ID3D11ShaderResourceView* uvB,
        int srcW, int srcH, float phase,
        ID3D11ShaderResourceView** outRgbSrv,
        double& outGpuMs);

    // Optional: read back output RGBA texture to CPU vector (used by accuracy unit test).
    bool ReadbackOutputRgba(int& outW, int& outH, uint8_t* dstRgba, size_t dstPitch);

private:
    bool LoadWeightsFromMemory(const uint8_t* data, size_t size);
    bool EnsureWorkBuffers(int srcW, int srcH);
    bool CreateBuf(size_t elemSize, size_t elemCount, bool uav, ComPtr<ID3D11Buffer>& buf,
        ComPtr<ID3D11ShaderResourceView>& srv, ComPtr<ID3D11UnorderedAccessView>& uavOut);
    bool CreateConstBuffer(UINT size, ComPtr<ID3D11Buffer>& out);
    void UpdateCB(ID3D11Buffer* cb, const void* data, size_t size);
    void RunConv(int layerIdx, int inW, int inH, ID3D11ShaderResourceView* inSrv,
        ID3D11ShaderResourceView* resSrv, ID3D11UnorderedAccessView* outUav, bool doResidual, bool doLeaky);
    void RunDeconv(int layerIdx, int inW, int inH, ID3D11ShaderResourceView* inSrv);
    void RunAccum(int deltaW, int deltaH, float scale, bool firstBlock);

    bool m_ready = false;
    ID3D11Device* m_device = nullptr;
    ID3D11DeviceContext* m_ctx = nullptr;

    // Precompiled compute shaders
    ComPtr<ID3D11ComputeShader> m_csPrepInput;
    ComPtr<ID3D11ComputeShader> m_csPrepBlock0;
    ComPtr<ID3D11ComputeShader> m_csPrepBlockN;
    ComPtr<ID3D11ComputeShader> m_csConv3x3;
    ComPtr<ID3D11ComputeShader> m_csDeconvPS2;
    ComPtr<ID3D11ComputeShader> m_csAccumFlow;
    ComPtr<ID3D11ComputeShader> m_csFinalRender;
    ComPtr<ID3D11SamplerState>  m_linearSampler;

    // Constant buffers
    ComPtr<ID3D11Buffer> m_cbPrepIn;
    ComPtr<ID3D11Buffer> m_cbPrepBlock;
    ComPtr<ID3D11Buffer> m_cbConv;
    ComPtr<ID3D11Buffer> m_cbAccum;
    ComPtr<ID3D11Buffer> m_cbFinal;

    // Packed FP16 weights & FP32 biases (uploaded once)
    ComPtr<ID3D11Buffer> m_weightBuf;
    ComPtr<ID3D11ShaderResourceView> m_weightSrv;
    ComPtr<ID3D11Buffer> m_biasBuf;
    ComPtr<ID3D11ShaderResourceView> m_biasSrv;

    // GPU timestamp queries (3-slot ring for stall-free real GPU timing)
    static constexpr int kQCount = 3;
    ComPtr<ID3D11Query> m_qDisjoint[kQCount];
    ComPtr<ID3D11Query> m_qStart[kQCount];
    ComPtr<ID3D11Query> m_qEnd[kQCount];
    int m_qIdx = 0;
    bool m_qHasData[kQCount] = {};
    double m_lastGpuMs = 0.0;

    // Reusable resolution-dependent intermediate buffers
    int m_srcW = 0, m_srcH = 0;
    int m_workW = 0, m_workH = 0;

    struct GPUBuf {
        ComPtr<ID3D11Buffer> buf;
        ComPtr<ID3D11ShaderResourceView> srv;
        ComPtr<ID3D11UnorderedAccessView> uav;
    };
    GPUBuf m_img0, m_img1;
    GPUBuf m_ping, m_pong;
    GPUBuf m_deltaFlow, m_deltaMask;
    GPUBuf m_flow, m_mask;

    ComPtr<ID3D11Texture2D> m_outTex;
    ComPtr<ID3D11ShaderResourceView> m_outSrv;
    ComPtr<ID3D11UnorderedAccessView> m_outUav;
};
