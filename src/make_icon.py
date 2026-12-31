import math, io, struct, os
from PIL import Image, ImageDraw, ImageFilter

OUT_DIR = os.path.dirname(os.path.abspath(__file__))
S = 1024  # 4x supersampled canvas for razor-sharp anti-aliasing

def make_obsidian_icon():
    # Base RGBA
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))

    # Rounded squircle mask
    margin = int(S * 0.05)
    radius = int(S * 0.23)
    mask = Image.new("L", (S, S), 0)
    md = ImageDraw.Draw(mask)
    md.rounded_rectangle([margin, margin, S - margin, S - margin], radius=radius, fill=255)

    # Diagonal dark-chrome obsidian shield gradient (#273449 -> #111827 -> #090D14)
    grad = Image.new("RGBA", (S, S))
    px = grad.load()
    for y in range(S):
        fy = y / (S - 1)
        for x in range(S):
            fx = x / (S - 1)
            t = min(1.0, max(0.0, 0.55 * fx + 0.55 * fy - 0.05))
            if t < 0.45:
                u = t / 0.45
                r = int(0x27 + (0x11 - 0x27) * u)
                g = int(0x34 + (0x18 - 0x34) * u)
                b = int(0x49 + (0x27 - 0x49) * u)
            else:
                u = (t - 0.45) / 0.55
                r = int(0x11 + (0x09 - 0x11) * u)
                g = int(0x18 + (0x0d - 0x18) * u)
                b = int(0x27 + (0x14 - 0x27) * u)
            # Subtle radial electric-blue core sheen
            dx = fx - 0.52
            dy = fy - 0.48
            dist = math.sqrt(dx * dx + dy * dy)
            glow = max(0.0, 1.0 - dist / 0.52)
            glow = glow * glow * 0.18
            r = min(255, int(r + 56 * glow))
            g = min(255, int(g + 189 * glow))
            b = min(255, int(b + 248 * glow))
            px[x, y] = (r, g, b, 255)

    img.paste(grad, (0, 0), mask)

    # Crisp rim border (#BAE6FD @ ~30% alpha)
    border_layer = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    bd = ImageDraw.Draw(border_layer)
    bd.rounded_rectangle(
        [margin + 6, margin + 6, S - margin - 6, S - margin - 6],
        radius=radius - 6,
        outline=(186, 230, 253, 82),
        width=10
    )
    # Subtle top specular highlight
    bd.line([margin + radius, margin + 12, S - margin - radius, margin + 12],
            fill=(224, 242, 254, 95), width=6)
    img = Image.alpha_composite(img, border_layer)

    # Coordinate helper matching SVG viewBox 0..120 mapped into squircle
    def pt(x, y):
        return (x / 120.0 * S, y / 120.0 * S)

    # Sculpted silver-white upper & lower Z bars
    bars = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(bars)
    upper = [pt(26, 28), pt(94, 28), pt(83, 44), pt(26, 44)]
    lower = [pt(37, 76), pt(94, 76), pt(94, 92), pt(26, 92)]
    d.polygon(upper, fill=(226, 232, 240, 255))  # #E2E8F0
    d.polygon(lower, fill=(203, 213, 225, 255))  # #CBD5E1
    img = Image.alpha_composite(img, bars)

    # Electric ice-blue kinetic blade slash (#0284C7 -> #38BDF8 -> #BAE6FD)
    blade_mask = Image.new("L", (S, S), 0)
    bmd = ImageDraw.Draw(blade_mask)
    slash_poly = [pt(94, 28), pt(37, 92), pt(26, 92), pt(83, 28)]
    bmd.polygon(slash_poly, fill=255)

    # Soft glow behind blade
    glow_layer = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    gld = ImageDraw.Draw(glow_layer)
    gld.polygon(slash_poly, fill=(56, 189, 248, 175))
    glow_layer = glow_layer.filter(ImageFilter.GaussianBlur(radius=28))
    img = Image.alpha_composite(img, glow_layer)

    # Sharp gradient blade fill
    blade_grad = Image.new("RGBA", (S, S))
    bpx = blade_grad.load()
    for y in range(S):
        fy = y / (S - 1)
        for x in range(S):
            fx = x / (S - 1)
            t = min(1.0, max(0.0, (fx - 0.18 + (1.0 - fy) - 0.18) / 1.15))
            if t < 0.5:
                u = t / 0.5
                r = int(0x02 + (0x38 - 0x02) * u)
                g = int(0x84 + (0xbd - 0x84) * u)
                b = int(0xc7 + (0xf8 - 0xc7) * u)
            else:
                u = (t - 0.5) / 0.5
                r = int(0x38 + (0xba - 0x38) * u)
                g = int(0xbd + (0xe6 - 0xbd) * u)
                b = int(0xf8 + (0xfd - 0xf8) * u)
            bpx[x, y] = (r, g, b, 255)

    img.paste(blade_grad, (0, 0), blade_mask)

    # Thin razor highlight along diagonal center
    hl = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    hld = ImageDraw.Draw(hl)
    hld.line([pt(20, 99), pt(100, 21)], fill=(186, 230, 253, 120), width=5)
    hl_clip = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    hl_clip.paste(hl, (0, 0), mask)
    img = Image.alpha_composite(img, hl_clip)

    return img

def write_multi_ico(img_rgba, path):
    sizes = [256, 64, 48, 32, 24, 16]
    blobs = []
    for sz in sizes:
        r = img_rgba.resize((sz, sz), Image.Resampling.LANCZOS)
        if sz == 256:
            bio = io.BytesIO()
            r.save(bio, format="PNG")
            blobs.append((sz, bio.getvalue()))
        else:
            px = r.load()
            xor = bytearray()
            for y in range(sz - 1, -1, -1):
                for x in range(sz):
                    rr, gg, bb, aa = px[x, y]
                    xor.extend((bb, gg, rr, aa))
            and_stride = ((sz + 31) // 32) * 4
            and_mask = bytes(and_stride * sz)
            hdr = struct.pack('<IiiHHIIiiII',
                40, sz, sz * 2, 1, 32, 0, len(xor) + len(and_mask), 0, 0, 0, 0)
            blobs.append((sz, hdr + bytes(xor) + and_mask))

    out = bytearray(struct.pack('<HHH', 0, 1, len(blobs)))
    offset = 6 + 16 * len(blobs)
    for sz, data in blobs:
        bw = 0 if sz == 256 else sz
        bh = 0 if sz == 256 else sz
        out += struct.pack('<BBBBHHII', bw, bh, 0, 0, 1, 32, len(data), offset)
        offset += len(data)
    for _, data in blobs:
        out += data
    with open(path, "wb") as f:
        f.write(out)

if __name__ == "__main__":
    ic = make_obsidian_icon()
    ic.resize((256, 256), Image.Resampling.LANCZOS).save(os.path.join(OUT_DIR, "icon_preview.png"), "PNG")
    ico_path = os.path.join(OUT_DIR, "ZPlayer.ico")
    write_multi_ico(ic, ico_path)
    print(f"Generated {ico_path} ({os.path.getsize(ico_path)} bytes)")
