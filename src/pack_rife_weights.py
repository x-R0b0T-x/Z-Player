import urllib.request, struct, os, math
from array import array

DIR = os.path.dirname(os.path.abspath(__file__))
BASE_URL = "https://raw.githubusercontent.com/nihui/rife-ncnn-vulkan/master/models/rife-v4.6"
PARAM_PATH = os.path.join(DIR, "rife_v46.param")
BIN_PATH = os.path.join(DIR, "rife_v46.bin")
OUT_BIN = os.path.join(DIR, "rife_v46_fp16.bin")
OUT_HDR = os.path.join(DIR, "RifeModelLayout.h")

def download(url, path):
    if not os.path.exists(path):
        print(f"Downloading {url}...")
        req = urllib.request.Request(url, headers={"User-Agent": "ZPlayer-Builder/1.0"})
        data = urllib.request.urlopen(req, timeout=60).read()
        with open(path, "wb") as f:
            f.write(data)
        print(f"  Saved {path} ({len(data)} bytes)")
    else:
        print(f"Using cached {path} ({os.path.getsize(path)} bytes)")

def parse_kv(tokens):
    kv = {}
    for t in tokens:
        if "=" in t:
            k, v = t.split("=", 1)
            kv[k] = v
    return kv

def main():
    download(f"{BASE_URL}/flownet.param", PARAM_PATH)
    download(f"{BASE_URL}/flownet.bin", BIN_PATH)

    param_lines = [l.strip() for l in open(PARAM_PATH, "r", encoding="utf-8").read().splitlines() if l.strip()]
    raw = open(BIN_PATH, "rb").read()
    pos = 0

    layers = []
    for line in param_lines[2:]:
        parts = line.split()
        op, name = parts[0], parts[1]
        in_cnt, out_cnt = int(parts[2]), int(parts[3])
        kv = parse_kv(parts[4 + in_cnt + out_cnt:])

        if op in ("Convolution", "Deconvolution"):
            num_out = int(kv.get("0", 0))
            kh = int(kv.get("1", 3))
            kw = int(kv.get("11", kh))
            stride = int(kv.get("3", 1))
            pad = int(kv.get("4", 0))
            has_bias = int(kv.get("5", 0))
            weight_count = int(kv.get("6", 0))
            act_type = int(kv.get("9", 0))
            assert weight_count % (num_out * kh * kw) == 0, f"{name}: bad weight count"
            num_in = weight_count // (num_out * kh * kw)

            # ncnn binary format: 4-byte flag (0x00000000 = FP32, 0x01306B47 = FP16)
            tag = struct.unpack_from("<I", raw, pos)[0]
            pos += 4
            if tag == 0x01306B47:
                # FP16 weights (2 bytes per weight, padded to 4-byte boundary if odd)
                w_bytes = weight_count * 2
                w = array("f", struct.unpack_from(f"<{weight_count}e", raw, pos))
                pos += w_bytes
                if w_bytes & 3:
                    pos += 4 - (w_bytes & 3)
            elif tag == 0:
                w_bytes = weight_count * 4
                w = array("f")
                w.frombytes(raw[pos:pos + w_bytes])
                pos += w_bytes
            else:
                raise ValueError(f"{name}: unexpected quant tag {hex(tag)} at {pos - 4}")

            b = array("f")
            if has_bias:
                b.frombytes(raw[pos:pos + num_out * 4])
                pos += num_out * 4
            else:
                b.extend([0.0] * num_out)

            layers.append({
                "op": op, "name": name,
                "inC": num_in, "outC": num_out,
                "kh": kh, "kw": kw, "stride": stride, "pad": pad,
                "act": act_type,
                "weights": w, "bias": b
            })

    print(f"Parsed {len(layers)} weighted layers. Consumed {pos} / {len(raw)} bytes.")
    assert pos == len(raw), f"BYTE MISMATCH! Consumed {pos} != {len(raw)}"

    # Pack into C4-aligned FP16 weight buffer (stored as uint32 pairs of fp16) + FP32 bias buffer
    # For Convolution (3x3): layout [outC][inC4][kh][kw][4] (each float4 = 2 uint32)
    # For Deconvolution (4x4, stride 2, pad 1):
    #   ncnn stores Deconv weights as [outC][inC][kh][kw]!
    #   In transposed conv output pixel (oy, ox) receives input (iy, ix) where:
    #     oy = iy*2 - 1 + ky  =>  ky = (oy + 1) - iy*2
    #   For each output subpixel phase (sy, sx) in {0,1}x{0,1} -> 2x2 sub-kernels:
    #     if oy % 2 == 0 (sy=0): ky in {1, 3} -> 2 taps
    #     if oy % 2 == 1 (sy=1): ky in {0, 2} -> 2 taps
    #   Keep full [outC][inC4][4][4][4] FP16 layout so shader can gather directly with zero ambiguity!
    w_fp16_buf = bytearray()
    b_f32_buf = bytearray()
    w_offset_u32 = 0
    b_offset_f32 = 0
    meta_lines = []

    def f32_to_fp16_clamp(v):
        if v > 65504.0: return 65504.0
        if v < -65504.0: return -65504.0
        return v

    for idx, ly in enumerate(layers):
        inC, outC, kh, kw = ly["inC"], ly["outC"], ly["kh"], ly["kw"]
        inC4 = (inC + 3) // 4
        outC4 = (outC + 3) // 4
        outC_pad = outC4 * 4
        k2 = kh * kw
        w_src = ly["weights"]
        b_src = ly["bias"]

        # Layout: [outC_pad][inC4][kh*kw][4] packed as IEEE FP16 (4 fp16 = 2 uint32 = 8 bytes)
        layer_h = bytearray()
        in_stride = k2
        out_stride = inC * k2
        for oc in range(outC_pad):
            if oc >= outC:
                layer_h.extend(b"\x00" * (inC4 * k2 * 8))
                continue
            oc_base = oc * out_stride
            for ic4 in range(inC4):
                c0 = ic4 * 4
                for kk in range(k2):
                    v0 = f32_to_fp16_clamp(w_src[oc_base + (c0 + 0) * in_stride + kk]) if c0 + 0 < inC else 0.0
                    v1 = f32_to_fp16_clamp(w_src[oc_base + (c0 + 1) * in_stride + kk]) if c0 + 1 < inC else 0.0
                    v2 = f32_to_fp16_clamp(w_src[oc_base + (c0 + 2) * in_stride + kk]) if c0 + 2 < inC else 0.0
                    v3 = f32_to_fp16_clamp(w_src[oc_base + (c0 + 3) * in_stride + kk]) if c0 + 3 < inC else 0.0
                    layer_h.extend(struct.pack("<4e", v0, v1, v2, v3))

        layer_b = bytearray()
        for oc in range(outC_pad):
            layer_b.extend(struct.pack("<f", b_src[oc] if oc < outC else 0.0))

        w_u32_count = len(layer_h) // 4
        w_fp16_buf.extend(layer_h)
        b_f32_buf.extend(layer_b)

        is_deconv = 1 if ly["op"] == "Deconvolution" else 0
        meta_lines.append(
            f'    {{ "{ly["name"]}", {inC}, {outC}, {inC4}, {outC4}, {kh}, {ly["stride"]}, {ly["pad"]}, {ly["act"]}, {is_deconv}, {w_offset_u32}u, {b_offset_f32}u }},'
        )
        print(f"  [{idx:2d}] {ly['name']:12s} {ly['op'][:4]} {inC:3d}->{outC:3d} k={kh} s={ly['stride']} p={ly['pad']} act={ly['act']} wU32={w_u32_count}")
        w_offset_u32 += w_u32_count
        b_offset_f32 += outC_pad

    # Binary header: magic 'ZRFP', version=1, totalWeightU32, totalBiasF32
    with open(OUT_BIN, "wb") as f:
        f.write(struct.pack("<4sIII", b"ZRFP", 1, w_offset_u32, b_offset_f32))
        f.write(w_fp16_buf)
        f.write(b_f32_buf)

    print(f"Wrote {OUT_BIN}: {os.path.getsize(OUT_BIN):,} bytes (weights={len(w_fp16_buf):,} B, biases={len(b_f32_buf):,} B)")

    # Map layer names to indices for clean C++ calls
    idx_map = {ly["name"]: i for i, ly in enumerate(layers)}
    hdr = [
        "#pragma once",
        "#include <cstdint>",
        "",
        "namespace ZPRifeLayout {",
        "struct LayerDesc {",
        "    const char* name;",
        "    int inC, outC;",
        "    int inC4, outC4;",
        "    int k, stride, pad, act, isDeconv;",
        "    uint32_t wOffsetU32;",
        "    uint32_t bOffsetF32;",
        "};",
        "",
        f"static constexpr int kLayerCount = {len(layers)};",
        f"static constexpr uint32_t kTotalWeightU32 = {w_offset_u32}u;",
        f"static constexpr uint32_t kTotalBiasF32 = {b_offset_f32}u;",
        "",
        "static const LayerDesc kLayers[kLayerCount] = {",
        *meta_lines,
        "};",
        "",
        "// Block layer indices",
        f"static constexpr int kBlockStem[4][2] = {{",
        f"    {{ {idx_map['convrelu_0']}, {idx_map['convrelu_1']} }},",
        f"    {{ {idx_map['convrelu_2']}, {idx_map['convrelu_3']} }},",
        f"    {{ {idx_map['convrelu_4']}, {idx_map['convrelu_5']} }},",
        f"    {{ {idx_map['convrelu_6']}, {idx_map['convrelu_7']} }},",
        f"}};",
        f"static constexpr int kBlockRes[4][8] = {{",
        f"    {{ {','.join(str(idx_map[f'conv_{k}']) for k in range(22, 30))} }},",
        f"    {{ {','.join(str(idx_map[f'conv_{k}']) for k in range(32, 40))} }},",
        f"    {{ {','.join(str(idx_map[f'conv_{k}']) for k in range(42, 50))} }},",
        f"    {{ {','.join(str(idx_map[f'conv_{k}']) for k in range(52, 60))} }},",
        f"}};",
        f"static constexpr int kBlockDeconv[4] = {{ {idx_map['deconv_60']}, {idx_map['deconv_61']}, {idx_map['deconv_62']}, {idx_map['deconv_63']} }};",
        "} // namespace ZPRifeLayout",
        ""
    ]
    open(OUT_HDR, "w", encoding="utf-8").write("\n".join(hdr))
    print(f"Wrote {OUT_HDR}")

if __name__ == "__main__":
    main()
