// Z-Player RIFE v4.6 Neural Frame Interpolation Compute Shaders (SM 5.0)
// Runs official MIT-licensed rife-v4.6 weights natively on D3D11 with C4-packed FP16 weights.
// Zero external DLLs, zero CPU readback!

SamplerState gLinear : register(s0);

// ---------------------------------------------------------------------------
// 1. NV12 -> BT.709 RGB [0, 1] into C4 buffer (workW x workH)
// ---------------------------------------------------------------------------
cbuffer CBPrepIn : register(b0) {
    uint2 gWorkDim;
    uint2 gSrcDim;
};
Texture2D<float>    gInY   : register(t0);
Texture2D<float2>   gInUV  : register(t1);
RWStructuredBuffer<float4> gOutRgb : register(u0);

float3 Nv12ToRgb(float y, float2 uvC) {
    float Y = max(0.0, (y - 16.0 / 255.0) * (255.0 / 219.0));
    float U = (uvC.x - 128.0 / 255.0) * (255.0 / 224.0);
    float V = (uvC.y - 128.0 / 255.0) * (255.0 / 224.0);
    return saturate(float3(
        Y + 1.5748 * V,
        Y - 0.1873 * U - 0.4681 * V,
        Y + 1.8556 * U
    ));
}

[numthreads(8, 8, 1)]
void CS_RifePrepInput(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= gWorkDim.x || tid.y >= gWorkDim.y) return;
    float2 uv = (float2(tid.xy) + 0.5) / float2(gWorkDim);
    float y = gInY.SampleLevel(gLinear, uv, 0);
    float2 c = gInUV.SampleLevel(gLinear, uv, 0);
    gOutRgb[tid.y * gWorkDim.x + tid.x] = float4(Nv12ToRgb(y, c), 0.0);
}

// ---------------------------------------------------------------------------
// 2. Build Block 0 input: [img0.rgb, img1.rgb, t, 0] resized by 1/8
//    C4 layout: pixel-major per C4 slice -> [c4 * (H*W) + y*W + x]
// ---------------------------------------------------------------------------
cbuffer CBPrepBlock : register(b0) {
    uint2  gOutDim;     // resized block input dim (e.g. workW/scale, workH/scale)
    uint2  gFullDim;    // workW, workH
    float  gTimestep;   // t in (0, 1)
    float  gScale;      // 8, 4, 2, 1
    uint2  gPrepPad;
};

StructuredBuffer<float4> gImg0     : register(t0);
StructuredBuffer<float4> gImg1     : register(t1);
StructuredBuffer<float4> gFlowFull : register(t2);
StructuredBuffer<float>  gMaskFull : register(t3);
RWStructuredBuffer<float4> gBlockOut : register(u0);

float3 SampleRgbWork(StructuredBuffer<float4> buf, float2 pos) {
    int maxX = (int)gFullDim.x - 1;
    int maxY = (int)gFullDim.y - 1;
    float sx = clamp(pos.x, 0.0, (float)maxX);
    float sy = clamp(pos.y, 0.0, (float)maxY);
    int x0 = (int)floor(sx);
    int y0 = (int)floor(sy);
    int x1 = min(x0 + 1, maxX);
    int y1 = min(y0 + 1, maxY);
    float a = sx - (float)x0;
    float b = sy - (float)y0;
    float3 v0 = buf[y0 * gFullDim.x + x0].xyz;
    float3 v1 = buf[y0 * gFullDim.x + x1].xyz;
    float3 v2 = buf[y1 * gFullDim.x + x0].xyz;
    float3 v3 = buf[y1 * gFullDim.x + x1].xyz;
    return lerp(lerp(v0, v1, a), lerp(v2, v3, a), b);
}

float4 SampleFlowWork(float2 pos) {
    int maxX = (int)gFullDim.x - 1;
    int maxY = (int)gFullDim.y - 1;
    float sx = clamp(pos.x, 0.0, (float)maxX);
    float sy = clamp(pos.y, 0.0, (float)maxY);
    int x0 = (int)floor(sx);
    int y0 = (int)floor(sy);
    int x1 = min(x0 + 1, maxX);
    int y1 = min(y0 + 1, maxY);
    float a = sx - (float)x0;
    float b = sy - (float)y0;
    float4 v0 = gFlowFull[y0 * gFullDim.x + x0];
    float4 v1 = gFlowFull[y0 * gFullDim.x + x1];
    float4 v2 = gFlowFull[y1 * gFullDim.x + x0];
    float4 v3 = gFlowFull[y1 * gFullDim.x + x1];
    return lerp(lerp(v0, v1, a), lerp(v2, v3, a), b);
}

float SampleMaskWork(float2 pos) {
    int maxX = (int)gFullDim.x - 1;
    int maxY = (int)gFullDim.y - 1;
    float sx = clamp(pos.x, 0.0, (float)maxX);
    float sy = clamp(pos.y, 0.0, (float)maxY);
    int x0 = (int)floor(sx);
    int y0 = (int)floor(sy);
    int x1 = min(x0 + 1, maxX);
    int y1 = min(y0 + 1, maxY);
    float a = sx - (float)x0;
    float b = sy - (float)y0;
    float v0 = gMaskFull[y0 * gFullDim.x + x0];
    float v1 = gMaskFull[y0 * gFullDim.x + x1];
    float v2 = gMaskFull[y1 * gFullDim.x + x0];
    float v3 = gMaskFull[y1 * gFullDim.x + x1];
    return lerp(lerp(v0, v1, a), lerp(v2, v3, a), b);
}

[numthreads(8, 8, 1)]
void CS_RifePrepBlock0(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= gOutDim.x || tid.y >= gOutDim.y) return;
    // align_corners = false: src = (dst + 0.5) * (in/out) - 0.5
    float2 srcP = (float2(tid.xy) + 0.5) * (float2(gFullDim) / float2(gOutDim)) - 0.5;
    float3 c0 = SampleRgbWork(gImg0, srcP);
    float3 c1 = SampleRgbWork(gImg1, srcP);
    uint plane = gOutDim.x * gOutDim.y;
    uint idx = tid.y * gOutDim.x + tid.x;
    // Channels 0..2 = img0.rgb, 3..5 = img1.rgb, 6 = timestep, 7 = 0
    gBlockOut[0 * plane + idx] = float4(c0.x, c0.y, c0.z, c1.x);
    gBlockOut[1 * plane + idx] = float4(c1.y, c1.z, gTimestep, 0.0);
}

// ---------------------------------------------------------------------------
// 3. Build Block 1/2/3 input:
//    Channels: 0..2=warp(img0, flow01), 3..5=warp(img1, flow10), 6=t, 7=mask, 8..11=flow/scale
// ---------------------------------------------------------------------------
[numthreads(8, 8, 1)]
void CS_RifePrepBlockN(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= gOutDim.x || tid.y >= gOutDim.y) return;
    float2 srcP = (float2(tid.xy) + 0.5) * (float2(gFullDim) / float2(gOutDim)) - 0.5;
    float4 fl = SampleFlowWork(srcP);
    float mk = SampleMaskWork(srcP);
    float3 w0 = SampleRgbWork(gImg0, srcP + fl.xy);
    float3 w1 = SampleRgbWork(gImg1, srcP + fl.zw);
    float4 fs = fl / gScale;

    uint plane = gOutDim.x * gOutDim.y;
    uint idx = tid.y * gOutDim.x + tid.x;
    gBlockOut[0 * plane + idx] = float4(w0.x, w0.y, w0.z, w1.x);
    gBlockOut[1 * plane + idx] = float4(w1.y, w1.z, gTimestep, mk);
    gBlockOut[2 * plane + idx] = fs;
}

// ---------------------------------------------------------------------------
// 4. General C4-packed 3x3 Conv2d with FP16 weights, bias, optional residual & LeakyReLU(0.2)
// ---------------------------------------------------------------------------
cbuffer CBConv : register(b0) {
    uint2 gInDim;
    uint2 gConvOutDim;
    uint  gInC4;
    uint  gOutC4;
    uint  gStride;
    uint  gPad;
    uint  gWOffsetU32;
    uint  gBOffsetF32;
    uint  gDoLeaky;     // 1 = LeakyReLU(0.2)
    uint  gDoResidual;  // 1 = add gResIn before LeakyReLU
};

StructuredBuffer<float4> gConvIn  : register(t0);
StructuredBuffer<uint>   gWeights : register(t1);
StructuredBuffer<float>  gBiases  : register(t2);
StructuredBuffer<float4> gResIn   : register(t3);
RWStructuredBuffer<float4> gConvOut : register(u0);

float4 UnpackFP16x4(uint u0, uint u1) {
    return float4(
        f16tof32(u0 & 0xFFFFu),
        f16tof32(u0 >> 16),
        f16tof32(u1 & 0xFFFFu),
        f16tof32(u1 >> 16)
    );
}

[numthreads(8, 8, 1)]
void CS_RifeConv3x3(uint3 tid : SV_DispatchThreadID) {
    uint ox = tid.x, oy = tid.y, oc4 = tid.z;
    if (ox >= gConvOutDim.x || oy >= gConvOutDim.y || oc4 >= gOutC4) return;

    uint baseOc = oc4 * 4u;
    float4 acc = float4(
        gBiases[gBOffsetF32 + baseOc + 0u],
        gBiases[gBOffsetF32 + baseOc + 1u],
        gBiases[gBOffsetF32 + baseOc + 2u],
        gBiases[gBOffsetF32 + baseOc + 3u]
    );

    uint inPlane = gInDim.x * gInDim.y;
    uint wStrideOc = gInC4 * 9u * 2u; // 9 taps * 2 uint32 per float4

    int baseY = (int)(oy * gStride) - (int)gPad;
    int baseX = (int)(ox * gStride) - (int)gPad;

    for (uint ky = 0; ky < 3u; ++ky) {
        int iy = baseY + (int)ky;
        if (iy < 0 || iy >= (int)gInDim.y) continue;
        uint rowOff = (uint)iy * gInDim.x;
        for (uint kx = 0; kx < 3u; ++kx) {
            int ix = baseX + (int)kx;
            if (ix < 0 || ix >= (int)gInDim.x) continue;
            uint pOff = rowOff + (uint)ix;
            uint tapOff = (ky * 3u + kx) * 2u;

            for (uint ic4 = 0; ic4 < gInC4; ++ic4) {
                float4 x = gConvIn[ic4 * inPlane + pOff];
                uint wBase0 = gWOffsetU32 + (baseOc + 0u) * wStrideOc + ic4 * 18u + tapOff;
                uint wBase1 = wBase0 + wStrideOc;
                uint wBase2 = wBase1 + wStrideOc;
                uint wBase3 = wBase2 + wStrideOc;

                acc.x += dot(x, UnpackFP16x4(gWeights[wBase0], gWeights[wBase0 + 1u]));
                acc.y += dot(x, UnpackFP16x4(gWeights[wBase1], gWeights[wBase1 + 1u]));
                acc.z += dot(x, UnpackFP16x4(gWeights[wBase2], gWeights[wBase2 + 1u]));
                acc.w += dot(x, UnpackFP16x4(gWeights[wBase3], gWeights[wBase3 + 1u]));
            }
        }
    }

    uint outPlane = gConvOutDim.x * gConvOutDim.y;
    uint outIdx = oc4 * outPlane + oy * gConvOutDim.x + ox;
    if (gDoResidual != 0u) {
        acc += gResIn[outIdx];
    }
    if (gDoLeaky != 0u) {
        acc = (acc >= 0.0) ? acc : (acc * 0.2);
    }
    gConvOut[outIdx] = acc;
}

// ---------------------------------------------------------------------------
// 5. Fused 4x4 stride-2 pad-1 Deconvolution (c -> 24) + 2x PixelShuffle (24 -> 6)
//    Outputs float4 flowDelta (ch 0..3) and float maskDelta (ch 4) at 4x spatial res!
// ---------------------------------------------------------------------------
RWStructuredBuffer<float4> gDeconvFlow : register(u0);
RWStructuredBuffer<float>  gDeconvMask : register(u1);

[numthreads(8, 8, 1)]
void CS_RifeDeconv4x4_PS2(uint3 tid : SV_DispatchThreadID) {
    // gConvOutDim = PixelShuffled output dim = (gInDim * 4)
    uint px = tid.x, py = tid.y;
    if (px >= gConvOutDim.x || py >= gConvOutDim.y) return;

    // Pre-shuffle spatial coord (dy, dx) at 2x gInDim, and PixelShuffle subpixel (sy, sx) in {0,1}
    uint dx = px >> 1;
    uint dy = py >> 1;
    uint sx = px & 1u;
    uint sy = py & 1u;
    uint sub = sy * 2u + sx; // CRD PixelShuffle order (ch = out_ch * 4 + sub)

    // In Deconv(k=4, stride=2, pad=1): oy = iy*2 - 1 + ky  =>  ky = (oy + 1) - iy*2
    // Which input indices iy satisfy 0 <= ky < 4?
    //   for dy even: ky in {1, 3} -> iy = (dy + 1 - ky) / 2
    //   for dy odd:  ky in {0, 2} -> iy = (dy + 1 - ky) / 2
    uint inPlane = gInDim.x * gInDim.y;
    uint wStrideOc = gInC4 * 16u * 2u;

    uint ocFlow[5] = { 0u * 4u + sub, 1u * 4u + sub, 2u * 4u + sub, 3u * 4u + sub, 4u * 4u + sub };
    float vals[5];
    [unroll]
    for (int c = 0; c < 5; ++c) vals[c] = gBiases[gBOffsetF32 + ocFlow[c]];

    uint kyStart = (dy & 1u) ? 0u : 1u;
    uint kxStart = (dx & 1u) ? 0u : 1u;

    for (uint ky = kyStart; ky < 4u; ky += 2u) {
        int iy = ((int)dy + 1 - (int)ky) / 2;
        if (iy < 0 || iy >= (int)gInDim.y) continue;
        uint rowOff = (uint)iy * gInDim.x;
        for (uint kx = kxStart; kx < 4u; kx += 2u) {
            int ix = ((int)dx + 1 - (int)kx) / 2;
            if (ix < 0 || ix >= (int)gInDim.x) continue;
            uint pOff = rowOff + (uint)ix;
            uint tapOff = (ky * 4u + kx) * 2u;

            for (uint ic4 = 0; ic4 < gInC4; ++ic4) {
                float4 x = gConvIn[ic4 * inPlane + pOff];
                [unroll]
                for (int c = 0; c < 5; ++c) {
                    uint wBase = gWOffsetU32 + ocFlow[c] * wStrideOc + ic4 * 32u + tapOff;
                    vals[c] += dot(x, UnpackFP16x4(gWeights[wBase], gWeights[wBase + 1u]));
                }
            }
        }
    }

    uint outIdx = py * gConvOutDim.x + px;
    gDeconvFlow[outIdx] = float4(vals[0], vals[1], vals[2], vals[3]);
    gDeconvMask[outIdx] = vals[4];
}

// ---------------------------------------------------------------------------
// 6. Upsample delta flow/mask by block scale and accumulate into full work-res flow/mask
// ---------------------------------------------------------------------------
cbuffer CBAccum : register(b0) {
    uint2 gDeltaDim;
    uint2 gAccFullDim;
    float gAccScale;
    uint  gFirstBlock; // 1 = overwrite (block 0), 0 = add (blocks 1..3)
    uint2 gAccPad;
};
StructuredBuffer<float4> gDeltaFlow : register(t0);
StructuredBuffer<float>  gDeltaMask : register(t1);
RWStructuredBuffer<float4> gAccFlow : register(u0);
RWStructuredBuffer<float>  gAccMask : register(u1);

[numthreads(8, 8, 1)]
void CS_RifeAccumFlow(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= gAccFullDim.x || tid.y >= gAccFullDim.y) return;
    float2 sp = (float2(tid.xy) + 0.5) * (float2(gDeltaDim) / float2(gAccFullDim)) - 0.5;
    int maxX = (int)gDeltaDim.x - 1;
    int maxY = (int)gDeltaDim.y - 1;
    float sx = clamp(sp.x, 0.0, (float)maxX);
    float sy = clamp(sp.y, 0.0, (float)maxY);
    int x0 = (int)floor(sx), y0 = (int)floor(sy);
    int x1 = min(x0 + 1, maxX), y1 = min(y0 + 1, maxY);
    float a = sx - (float)x0, b = sy - (float)y0;

    float4 df = lerp(
        lerp(gDeltaFlow[y0 * gDeltaDim.x + x0], gDeltaFlow[y0 * gDeltaDim.x + x1], a),
        lerp(gDeltaFlow[y1 * gDeltaDim.x + x0], gDeltaFlow[y1 * gDeltaDim.x + x1], a), b);
    float dm = lerp(
        lerp(gDeltaMask[y0 * gDeltaDim.x + x0], gDeltaMask[y0 * gDeltaDim.x + x1], a),
        lerp(gDeltaMask[y1 * gDeltaDim.x + x0], gDeltaMask[y1 * gDeltaDim.x + x1], a), b);

    uint idx = tid.y * gAccFullDim.x + tid.x;
    if (gFirstBlock != 0u) {
        gAccFlow[idx] = df * gAccScale;
        gAccMask[idx] = dm;
    } else {
        gAccFlow[idx] += df * gAccScale;
        gAccMask[idx] += dm;
    }
}

// ---------------------------------------------------------------------------
// 7. Full-native-resolution NV12 warp + Sigmoid mask blend -> RGBA8 GPU texture
// ---------------------------------------------------------------------------
cbuffer CBFinal : register(b0) {
    uint2  gFinSrcDim;
    uint2  gFinWorkDim;
    float2 gFinFlowScale; // srcDim / workDim
    uint2  gFinPad;
};
Texture2D<float>    gFinY0   : register(t0);
Texture2D<float2>   gFinUV0  : register(t1);
Texture2D<float>    gFinY1   : register(t2);
Texture2D<float2>   gFinUV1  : register(t3);
StructuredBuffer<float4> gFinFlow : register(t4);
StructuredBuffer<float>  gFinMask : register(t5);
RWTexture2D<float4> gFinOut  : register(u0);

[numthreads(8, 8, 1)]
void CS_RifeFinalRender(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= gFinSrcDim.x || tid.y >= gFinSrcDim.y) return;

    float2 wp = (float2(tid.xy) + 0.5) * (float2(gFinWorkDim) / float2(gFinSrcDim)) - 0.5;
    int maxX = (int)gFinWorkDim.x - 1;
    int maxY = (int)gFinWorkDim.y - 1;
    float sx = clamp(wp.x, 0.0, (float)maxX);
    float sy = clamp(wp.y, 0.0, (float)maxY);
    int x0 = (int)floor(sx), y0 = (int)floor(sy);
    int x1 = min(x0 + 1, maxX), y1 = min(y0 + 1, maxY);
    float a = sx - (float)x0, b = sy - (float)y0;

    float4 fl = lerp(
        lerp(gFinFlow[y0 * gFinWorkDim.x + x0], gFinFlow[y0 * gFinWorkDim.x + x1], a),
        lerp(gFinFlow[y1 * gFinWorkDim.x + x0], gFinFlow[y1 * gFinWorkDim.x + x1], a), b);
    float mkRaw = lerp(
        lerp(gFinMask[y0 * gFinWorkDim.x + x0], gFinMask[y0 * gFinWorkDim.x + x1], a),
        lerp(gFinMask[y1 * gFinWorkDim.x + x0], gFinMask[y1 * gFinWorkDim.x + x1], a), b);

    float m = 1.0 / (1.0 + exp(-mkRaw)); // Sigmoid
    float2 invSrc = 1.0 / float2(gFinSrcDim);
    float2 baseUv = (float2(tid.xy) + 0.5) * invSrc;
    float2 uv0 = clamp(baseUv + fl.xy * gFinFlowScale * invSrc, 0.0, 1.0);
    float2 uv1 = clamp(baseUv + fl.zw * gFinFlowScale * invSrc, 0.0, 1.0);

    float3 rgb0 = Nv12ToRgb(gFinY0.SampleLevel(gLinear, uv0, 0), gFinUV0.SampleLevel(gLinear, uv0, 0));
    float3 rgb1 = Nv12ToRgb(gFinY1.SampleLevel(gLinear, uv1, 0), gFinUV1.SampleLevel(gLinear, uv1, 0));
    float3 outRgb = rgb0 * m + rgb1 * (1.0 - m);
    gFinOut[tid.xy] = float4(saturate(outRgb), 1.0);
}
