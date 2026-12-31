// Z-Player 60 FPS GPU Engine - Precompiled HLSL Shaders (SM 5.0)
// Zero runtime d3dcompiler dependency, instant <1ms startup!

// ---------------------------------------------------------------------------
// 1. 4x4 tent Gaussian downsample for 5-level Luma pyramid (L0 -> L4)
// ---------------------------------------------------------------------------
cbuffer CBDownsample : register(b0) {
    uint2 gSrcDim;
    uint2 gDstDim;
};

Texture2D<float>   gDownSrc : register(t0);
RWTexture2D<float> gDownDst : register(u0);

[numthreads(8, 8, 1)]
void CS_Downsample(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= gDstDim.x || tid.y >= gDstDim.y) return;

    int2 base = int2(tid.xy) * 2;
    int2 maxP = int2(gSrcDim) - 1;

    float sum = 0.0;
    float wsum = 0.0;
    [unroll]
    for (int dy = -1; dy <= 2; ++dy) {
        float wy = (dy == 0 || dy == 1) ? 3.0 : 1.0;
        int sy = clamp(base.y + dy, 0, maxP.y);
        [unroll]
        for (int dx = -1; dx <= 2; ++dx) {
            float wx = (dx == 0 || dx == 1) ? 3.0 : 1.0;
            int sx = clamp(base.x + dx, 0, maxP.x);
            float w = wx * wy;
            sum += gDownSrc.Load(int3(sx, sy, 0)) * w;
            wsum += w;
        }
    }
    gDownDst[tid.xy] = sum / wsum;
}

// ---------------------------------------------------------------------------
// 2. Atomic GPU scene-cut detector (on L3)
// ---------------------------------------------------------------------------
cbuffer CBScene : register(b0) {
    uint2 gSceneDim;
    uint2 gScenePad;
};

Texture2D<float>       gSceneA     : register(t0);
Texture2D<float>       gSceneB     : register(t1);
RWStructuredBuffer<uint> gSceneStats : register(u0); // [0]=sumAbs255, [1]=bigDiffCount, [2]=pixelCount

groupshared uint sSumAbs;
groupshared uint sBigCnt;
groupshared uint sPixCnt;

[numthreads(8, 8, 1)]
void CS_SceneDiff(uint3 tid : SV_DispatchThreadID, uint gidx : SV_GroupIndex) {
    if (gidx == 0) {
        sSumAbs = 0;
        sBigCnt = 0;
        sPixCnt = 0;
    }
    GroupMemoryBarrierWithGroupSync();

    if (tid.x < gSceneDim.x && tid.y < gSceneDim.y) {
        float a = gSceneA.Load(int3(tid.xy, 0));
        float b = gSceneB.Load(int3(tid.xy, 0));
        float d = abs(a - b);
        InterlockedAdd(sSumAbs, (uint)(d * 255.0 + 0.5));
        if (d > 0.14) InterlockedAdd(sBigCnt, 1);
        InterlockedAdd(sPixCnt, 1);
    }

    GroupMemoryBarrierWithGroupSync();
    if (gidx == 0) {
        InterlockedAdd(gSceneStats[0], sSumAbs);
        InterlockedAdd(gSceneStats[1], sBigCnt);
        InterlockedAdd(gSceneStats[2], sPixCnt);
    }
}

// ---------------------------------------------------------------------------
// 3. Coarse-to-fine bidirectional optical flow (5x5 Census + SAD + Subpixel)
// ---------------------------------------------------------------------------
cbuffer CBFlow : register(b0) {
    uint2  gFlowDim;
    uint2  gCoarseDim;
    float  gFlowScale;
    float  gZeroBias;
    float  gSearchRadius;
    uint   gDoSubpixel;
    float2 gInvFlowDim;
    float2 gFlowPad;
};

Texture2D<float>    gFlowA      : register(t0);
Texture2D<float>    gFlowB      : register(t1);
Texture2D<float2>   gCoarseFlow : register(t2);
SamplerState        gLinear     : register(s0);
RWTexture2D<float2> gFlowOut    : register(u0);

float SampleFlowLuma(Texture2D<float> tex, float2 p) {
    return tex.SampleLevel(gLinear, (p + 0.5) * gInvFlowDim, 0);
}

float PatchCost(float2 pA, float2 pB) {
    float cA = SampleFlowLuma(gFlowA, pA);
    float cB = SampleFlowLuma(gFlowB, pB);
    float sad = 0.0;
    float cen = 0.0;

    [unroll]
    for (int dy = -2; dy <= 2; dy += 2) {
        [unroll]
        for (int dx = -2; dx <= 2; dx += 2) {
            float2 o = float2(dx, dy);
            float va = SampleFlowLuma(gFlowA, pA + o);
            float vb = SampleFlowLuma(gFlowB, pB + o);
            sad += abs(va - vb);
            float sa = (va - cA) / (abs(va - cA) + 0.04);
            float sb = (vb - cB) / (abs(vb - cB) + 0.04);
            cen += abs(sa - sb);
        }
    }
    static const float2 inner[4] = {
        float2(-1, 0), float2(1, 0), float2(0, -1), float2(0, 1)
    };
    [unroll]
    for (int i = 0; i < 4; ++i) {
        float va = SampleFlowLuma(gFlowA, pA + inner[i]);
        float vb = SampleFlowLuma(gFlowB, pB + inner[i]);
        sad += abs(va - vb) * 1.2;
        float sa = (va - cA) / (abs(va - cA) + 0.04);
        float sb = (vb - cB) / (abs(vb - cB) + 0.04);
        cen += abs(sa - sb) * 0.6;
    }
    return (sad / 13.8) + 0.08 * (cen / 11.4);
}

[numthreads(8, 8, 1)]
void CS_FlowCoarse(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= gFlowDim.x || tid.y >= gFlowDim.y) return;

    float2 p = float2(tid.xy);
    float2 bestV = float2(0.0, 0.0);
    float bestCost = PatchCost(p, p);

    int R = (int)gSearchRadius;
    for (int dy = -R; dy <= R; ++dy) {
        for (int dx = -R; dx <= R; ++dx) {
            if (dx == 0 && dy == 0) continue;
            float2 v = float2(dx, dy);
            float c = PatchCost(p, p + v) + gZeroBias * length(v);
            if (c < bestCost) {
                bestCost = c;
                bestV = v;
            }
        }
    }
    gFlowOut[tid.xy] = bestV;
}

float2 LoadCoarse(int2 cp) {
    cp = clamp(cp, int2(0, 0), int2(gCoarseDim) - 1);
    return gCoarseFlow.Load(int3(cp, 0)) * gFlowScale;
}

[numthreads(8, 8, 1)]
void CS_FlowRefine(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= gFlowDim.x || tid.y >= gFlowDim.y) return;

    float2 p = float2(tid.xy);
    int2 cp = int2(tid.xy) / 2;

    float2 candidates[6];
    candidates[0] = LoadCoarse(cp);
    candidates[1] = LoadCoarse(cp + int2(-1, 0));
    candidates[2] = LoadCoarse(cp + int2( 1, 0));
    candidates[3] = LoadCoarse(cp + int2( 0,-1));
    candidates[4] = LoadCoarse(cp + int2( 0, 1));
    candidates[5] = float2(0.0, 0.0);

    float2 bestV = candidates[0];
    float bestCost = PatchCost(p, p + bestV) + gZeroBias * length(bestV);

    [unroll]
    for (int i = 1; i < 6; ++i) {
        float2 v = candidates[i];
        float c = PatchCost(p, p + v) + gZeroBias * length(v);
        if (c < bestCost) {
            bestCost = c;
            bestV = v;
        }
    }

    float2 baseV = round(bestV);
    [unroll]
    for (int dy = -2; dy <= 2; ++dy) {
        [unroll]
        for (int dx = -2; dx <= 2; ++dx) {
            float2 v = baseV + float2(dx, dy);
            float c = PatchCost(p, p + v) + gZeroBias * length(v);
            if (c < bestCost) {
                bestCost = c;
                bestV = v;
            }
        }
    }

    if (gDoSubpixel != 0) {
        float cC = PatchCost(p, p + bestV);
        float cL = PatchCost(p, p + bestV + float2(-1, 0));
        float cR = PatchCost(p, p + bestV + float2( 1, 0));
        float dX = cL - 2.0 * cC + cR;
        float subX = (dX > 1e-4) ? clamp(0.5 * (cL - cR) / dX, -0.5, 0.5) : 0.0;

        float cU = PatchCost(p, p + bestV + float2(0, -1));
        float cD = PatchCost(p, p + bestV + float2(0,  1));
        float dY = cU - 2.0 * cC + cD;
        float subY = (dY > 1e-4) ? clamp(0.5 * (cU - cD) / dY, -0.5, 0.5) : 0.0;

        bestV += float2(subX, subY);
    }

    float maxLen = max((float)gFlowDim.x, (float)gFlowDim.y) * 0.4;
    float len = length(bestV);
    if (len > maxLen) bestV *= (maxLen / len);
    gFlowOut[tid.xy] = bestV;
}

[numthreads(8, 8, 1)]
void CS_FlowSmooth(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= gFlowDim.x || tid.y >= gFlowDim.y) return;

    int2 p = int2(tid.xy);
    int2 maxP = int2(gFlowDim) - 1;
    float cLuma = gFlowA.Load(int3(p, 0));
    float2 cFlow = gCoarseFlow.Load(int3(p, 0));

    float2 sumV = float2(0.0, 0.0);
    float sumW = 0.0;
    [unroll]
    for (int dy = -1; dy <= 1; ++dy) {
        [unroll]
        for (int dx = -1; dx <= 1; ++dx) {
            int2 q = clamp(p + int2(dx, dy), int2(0, 0), maxP);
            float qLuma = gFlowA.Load(int3(q, 0));
            float2 qFlow = gCoarseFlow.Load(int3(q, 0));

            float dl = abs(qLuma - cLuma);
            float dv = length(qFlow - cFlow);
            float ws = (dx == 0 && dy == 0) ? 2.0 : ((dx == 0 || dy == 0) ? 1.2 : 0.7);
            float wl = exp(-dl * dl / (2.0 * 0.06 * 0.06));
            float wv = exp(-dv * dv / (2.0 * 3.0 * 3.0));
            float w = ws * wl * wv;
            sumV += qFlow * w;
            sumW += w;
        }
    }
    gFlowOut[tid.xy] = (sumW > 1e-5) ? (sumV / sumW) : cFlow;
}

// ---------------------------------------------------------------------------
// 4. Bidirectional occlusion-aware NV12 warp synthesis (Y & UV)
// ---------------------------------------------------------------------------
cbuffer CBWarp : register(b0) {
    uint2  gOutDim;
    uint2  gFullDim;
    float2 gWarpFlowScale;
    float  gPhase;
    uint   gBlendOnly;
};

Texture2D<float>    gAY       : register(t0);
Texture2D<float>    gBY       : register(t1);
Texture2D<float2>   gWFlowAB  : register(t2);
Texture2D<float2>   gWFlowBA  : register(t3);
RWTexture2D<float>  gOutY     : register(u0);

Texture2D<float2>   gAUV      : register(t0);
Texture2D<float2>   gBUV      : register(t1);
RWTexture2D<float2> gOutUV    : register(u0);

void ComputeBidirectionalWarp(float2 uv, out float2 uvA, out float2 uvB, out float wA, out float wB, out float confidence) {
    float2 invFull = 1.0 / float2(gFullDim);
    float t = gPhase;
    float omt = 1.0 - t;

    float2 fAB = gWFlowAB.SampleLevel(gLinear, uv, 0) * gWarpFlowScale;
    float2 fBA = gWFlowBA.SampleLevel(gLinear, uv, 0) * gWarpFlowScale;

    float2 v1 = fAB;
    float2 checkB1 = gWFlowBA.SampleLevel(gLinear, uv + v1 * omt * invFull, 0) * gWarpFlowScale;
    float err1 = length(v1 + checkB1);

    float2 v2 = -fBA;
    float2 checkF2 = gWFlowAB.SampleLevel(gLinear, uv - v2 * t * invFull, 0) * gWarpFlowScale;
    float err2 = length(checkF2 - v2);

    float2 vAvg = 0.5 * (v1 + v2);
    float errSym = length(v1 - v2);

    float2 v;
    if (errSym < 1.5) {
        v = vAvg;
        confidence = 1.0;
    } else if (err1 < err2) {
        v = v1;
        confidence = saturate(1.0 - (err1 - 1.5) / 10.0);
    } else {
        v = v2;
        confidence = saturate(1.0 - (err2 - 1.5) / 10.0);
    }

    uvA = clamp(uv - v * t * invFull, 0.0, 1.0);
    uvB = clamp(uv + v * omt * invFull, 0.0, 1.0);

    float occA = exp(-err1 * 0.25);
    float occB = exp(-err2 * 0.25);
    float a = omt * lerp(0.5, occA, 0.7);
    float b = t   * lerp(0.5, occB, 0.7);
    float s = a + b;
    if (s > 1e-5) { wA = a / s; wB = b / s; }
    else { wA = omt; wB = t; }
}

[numthreads(8, 8, 1)]
void CS_WarpY(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= gOutDim.x || tid.y >= gOutDim.y) return;

    float2 uv = (float2(tid.xy) + 0.5) / float2(gOutDim);
    float yA0 = gAY.SampleLevel(gLinear, uv, 0);
    float yB0 = gBY.SampleLevel(gLinear, uv, 0);
    float blend = lerp(yA0, yB0, gPhase);

    if (gBlendOnly != 0) {
        gOutY[tid.xy] = blend;
        return;
    }

    float2 uvA, uvB;
    float wA, wB, conf;
    ComputeBidirectionalWarp(uv, uvA, uvB, wA, wB, conf);

    float yA = gAY.SampleLevel(gLinear, uvA, 0);
    float yB = gBY.SampleLevel(gLinear, uvB, 0);
    float warped = yA * wA + yB * wB;

    float diff = abs(yA - yB);
    float photoConf = saturate(1.0 - max(0.0, diff - 0.12) / 0.35);
    float alpha = conf * lerp(0.35, 1.0, photoConf);

    gOutY[tid.xy] = lerp(blend, warped, alpha);
}

[numthreads(8, 8, 1)]
void CS_WarpUV(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= gOutDim.x || tid.y >= gOutDim.y) return;

    float2 uv = (float2(tid.xy) + 0.5) / float2(gOutDim);
    float2 cA0 = gAUV.SampleLevel(gLinear, uv, 0);
    float2 cB0 = gBUV.SampleLevel(gLinear, uv, 0);
    float2 blend = lerp(cA0, cB0, gPhase);

    if (gBlendOnly != 0) {
        gOutUV[tid.xy] = blend;
        return;
    }

    float2 uvA, uvB;
    float wA, wB, conf;
    ComputeBidirectionalWarp(uv, uvA, uvB, wA, wB, conf);

    float2 cA = gAUV.SampleLevel(gLinear, uvA, 0);
    float2 cB = gBUV.SampleLevel(gLinear, uvB, 0);
    float2 warped = cA * wA + cB * wB;

    float diff = length(cA - cB);
    float photoConf = saturate(1.0 - max(0.0, diff - 0.10) / 0.30);
    float alpha = conf * lerp(0.4, 1.0, photoConf);

    gOutUV[tid.xy] = lerp(blend, warped, alpha);
}

// ---------------------------------------------------------------------------
// 5. Zero-readback GPU NV12 -> BGRA BT.709 presentation pass
// ---------------------------------------------------------------------------
struct VSOut {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};

cbuffer CBBlit : register(b0) {
    float2 gUvScale;
    float2 gUvBias;
};

VSOut VS_FullscreenQuad(uint vid : SV_VertexID) {
    VSOut o;
    float2 pos = float2((vid == 1) ? 3.0 : -1.0, (vid == 2) ? 3.0 : -1.0);
    float2 uv  = float2((vid == 1) ? 2.0 :  0.0, (vid == 2) ? -1.0 : 1.0);
    o.pos = float4(pos, 0.0, 1.0);
    o.uv  = uv * gUvScale + gUvBias;
    return o;
}

Texture2D<float>  gBlitY  : register(t0);
Texture2D<float2> gBlitUV : register(t1);

float4 PS_NV12ToRGB(VSOut input) : SV_Target {
    float y  = gBlitY.SampleLevel(gLinear, input.uv, 0);
    float2 c = gBlitUV.SampleLevel(gLinear, input.uv, 0);

    // BT.709 limited-range (16..235 / 16..240) -> full-range sRGB
    float Y = max(0.0, (y - 16.0 / 255.0) * (255.0 / 219.0));
    float U = (c.x - 128.0 / 255.0) * (255.0 / 224.0);
    float V = (c.y - 128.0 / 255.0) * (255.0 / 224.0);

    float R = Y + 1.5748 * V;
    float G = Y - 0.1873 * U - 0.4681 * V;
    float B = Y + 1.8556 * U;

    return float4(saturate(float3(R, G, B)), 1.0);
}

Texture2D<float4> gBlitRgb : register(t0);

float4 PS_RGBBlit(VSOut input) : SV_Target {
    return float4(gBlitRgb.SampleLevel(gLinear, input.uv, 0).rgb, 1.0);
}
