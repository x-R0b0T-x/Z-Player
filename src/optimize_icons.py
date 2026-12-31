import os, struct, io
from PIL import Image

ROOT = os.path.dirname(os.path.abspath(__file__))

def optimize_ico(path):
    data = open(path, "rb").read()
    reserved, typ, count = struct.unpack_from("<HHH", data, 0)
    if reserved != 0 or typ != 1 or count == 0:
        raise ValueError(f"Not a valid ICO: {path}")

    entries = []
    for i in range(count):
        w, h, cc, res, pl, bpp, sz, off = struct.unpack_from("<BBBBHHII", data, 6 + i * 16)
        dim_w = w or 256
        dim_h = h or 256
        chunk = data[off:off + sz]
        if chunk[:4] == b"\x89PNG":
            im = Image.open(io.BytesIO(chunk)).convert("RGBA")
        else:
            # 32bpp bottom-up BGRA DIB
            hdr_sz, bw, bh, bpl, bbp = struct.unpack_from("<IiiHH", chunk, 0)
            if bbp == 32:
                raw = chunk[hdr_sz:hdr_sz + dim_w * dim_h * 4]
                im = Image.frombytes("RGBA", (dim_w, dim_h), raw, "raw", "BGRA", 0, -1)
            else:
                # Fallback: keep original chunk untouched
                entries.append((dim_w, dim_h, bpp, chunk))
                continue

        # Lossless optimized RGBA PNG
        buf_lossless = io.BytesIO()
        im.save(buf_lossless, format="PNG", optimize=True, compress_level=9)
        best = buf_lossless.getvalue()

        # For 32px+ icons, test 256-color RGBA palette PNG (visually indistinguishable on gradients)
        if dim_w >= 32:
            imq = im.quantize(colors=256, method=Image.Quantize.FASTOCTREE, dither=Image.Dither.NONE)
            buf_pal = io.BytesIO()
            imq.save(buf_pal, format="PNG", optimize=True, compress_level=9)
            pal = buf_pal.getvalue()
            if len(pal) < len(best):
                best = pal

        entries.append((dim_w, dim_h, 32, best))

    # Sort ascending by size for clean Windows Shell lookup
    entries.sort(key=lambda e: e[0])

    out = bytearray()
    out.extend(struct.pack("<HHH", 0, 1, len(entries)))
    offset = 6 + 16 * len(entries)
    for dim_w, dim_h, bpp, blob in entries:
        bw = 0 if dim_w >= 256 else dim_w
        bh = 0 if dim_h >= 256 else dim_h
        out.extend(struct.pack("<BBBBHHII", bw, bh, 0, 0, 1, bpp, len(blob), offset))
        offset += len(blob)
    for _, _, _, blob in entries:
        out.extend(blob)

    if len(out) < len(data):
        open(path, "wb").write(out)
        return len(data), len(out)
    return len(data), len(data)

def main():
    before_tot = 0
    after_tot = 0
    targets = [os.path.join(ROOT, "ZPlayer.ico")]
    icons_dir = os.path.join(ROOT, "icons")
    for fn in sorted(os.listdir(icons_dir)):
        if fn.lower().endswith(".ico"):
            targets.append(os.path.join(icons_dir, fn))
    for p in targets:
        b, a = optimize_ico(p)
        before_tot += b
        after_tot += a
    saved = before_tot - after_tot
    pct = (100.0 * saved / before_tot) if before_tot else 0.0
    print(f"Optimized {len(targets)} ICO files: {before_tot:,} B -> {after_tot:,} B (saved {saved:,} B / {saved/1e6:.2f} MB, -{pct:.1f}%)")

if __name__ == "__main__":
    main()
