import os, struct, lzma, subprocess, sys

ROOT = os.path.dirname(os.path.abspath(__file__))
FF_BIN_DIR = sys.argv[1] if len(sys.argv) > 1 else r"D:\TMP\ffbuild\out\bin"
BCJ_TOOL = os.path.join(ROOT, "bcj_tool.exe")

def lzma2_prop_for_dict(dict_size):
    # Standard LZMA2 dictionary size property byte (matches liblzma / 7-Zip)
    for p in range(40):
        d = (2 | (p & 1)) << (p // 2 + 11)
        if d >= dict_size:
            return p, d
    return 40, 0xFFFFFFFF

def build_raw_ffmpeg_bundle(bin_dir):
    dlls = ["avutil-60.dll", "swresample-6.dll", "swscale-9.dll", "avcodec-62.dll", "avformat-62.dll"]
    buf = bytearray()
    buf.extend(b"ZPFF")
    buf.extend(struct.pack("<II", 1, len(dlls)))
    for name in dlls:
        path = os.path.join(bin_dir, name)
        data = open(path, "rb").read()
        nb = name.encode("ascii")
        buf.extend(struct.pack("<I", len(nb)))
        buf.extend(nb)
        buf.extend(struct.pack("<I", len(data)))
        buf.extend(data)
        print(f"  + {name}: {len(data):,} B ({len(data)/1e6:.2f} MB)")
    print(f"Total raw ZPFF: {len(buf):,} B ({len(buf)/1e6:.2f} MB)")
    return bytes(buf)

def compress_lzma2_raw(data, dict_size=32*1024*1024, lc=3, lp=0, pb=2, nice_len=128):
    prop, real_dict = lzma2_prop_for_dict(dict_size)
    filters = [{
        "id": lzma.FILTER_LZMA2,
        "dict_size": real_dict,
        "lc": lc,
        "lp": lp,
        "pb": pb,
        "mode": lzma.MODE_NORMAL,
        "nice_len": nice_len,
        "mf": lzma.MF_BT4,
    }]
    comp = lzma.compress(data, format=lzma.FORMAT_RAW, filters=filters)
    return prop, comp

def main():
    assert os.path.exists(BCJ_TOOL), f"Missing {BCJ_TOOL}"

    # 1. Pack & compress FFmpeg 8.1.4 slim DLLs (BCJ x86 + LZMA2 32MB dict)
    print("=== Packing FFmpeg 8.1.4 slim ===")
    raw_ff = build_raw_ffmpeg_bundle(FF_BIN_DIR)
    raw_ff_path = r"D:\TMP\ffbuild\raw_ff.bin"
    bcj_ff_path = r"D:\TMP\ffbuild\bcj_ff.bin"
    open(raw_ff_path, "wb").write(raw_ff)
    subprocess.run([BCJ_TOOL, "encode", raw_ff_path, bcj_ff_path], check=True)
    bcj_ff = open(bcj_ff_path, "rb").read()
    ff_dict = 32 * 1024 * 1024 if len(bcj_ff) > 16 * 1024 * 1024 else 16 * 1024 * 1024
    ff_prop, ff_comp = compress_lzma2_raw(bcj_ff, dict_size=ff_dict, lc=3, lp=0, pb=2, nice_len=128)
    ff_out = os.path.join(ROOT, "ffmpeg_lgpl_lzma.bin")
    with open(ff_out, "wb") as f:
        f.write(struct.pack("<4sIB3s", b"ZPL2", len(raw_ff), ff_prop, b"\x00\x00\x00"))
        f.write(ff_comp)
    print(f"Wrote {ff_out}: {os.path.getsize(ff_out):,} B ({os.path.getsize(ff_out)/1e6:.2f} MB), prop=0x{ff_prop:02X}")
    subprocess.run([BCJ_TOOL, "verify_ff", ff_out, raw_ff_path], check=True)

    # 2. Pack & compress RIFE v4.6 FP16 weights (2-byte plane transpose + LZMA2)
    print("=== Packing RIFE v4.6 FP16 ===")
    rife_src = os.path.join(ROOT, "rife_v46_fp16.bin")
    if not os.path.exists(rife_src):
        rife_src = r"D:\TMP\zplayer_backup_v10_62mb\rife_v46_fp16.bin"
    rife_raw = open(rife_src, "rb").read()
    hdr, body = rife_raw[:16], rife_raw[16:]
    assert len(body) % 2 == 0
    rife_t2 = hdr + body[0::2] + body[1::2]
    rife_prop, rife_comp = compress_lzma2_raw(rife_t2, dict_size=16 * 1024 * 1024, lc=3, lp=0, pb=2, nice_len=128)
    rife_out = os.path.join(ROOT, "rife_v46_fp16_lzma.bin")
    with open(rife_out, "wb") as f:
        f.write(struct.pack("<4sIB3s", b"ZRL2", len(rife_raw), rife_prop, b"\x00\x00\x00"))
        f.write(rife_comp)
    print(f"Wrote {rife_out}: {os.path.getsize(rife_out):,} B ({os.path.getsize(rife_out)/1e6:.2f} MB), prop=0x{rife_prop:02X}")
    subprocess.run([BCJ_TOOL, "verify_rife", rife_out, rife_src], check=True)

if __name__ == "__main__":
    main()
