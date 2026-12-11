"""Makes the app icons android/app/src/main/res/mipmap-*/ic_launcher.png from the project's icon
packaging/MyRecompAgents.ico. Plain Python (no Pillow): it reads the 32-bit images of the .ico,
takes the image of the same size or scales down a larger one, and writes PNG files.

    python3 -I android/make_icons.py
"""
import os
import struct
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ICO = os.path.join(ROOT, "packaging", "MyRecompAgents.ico")
RES = os.path.join(ROOT, "android", "app", "src", "main", "res")
SIZES = {"mdpi": 48, "hdpi": 72, "xhdpi": 96, "xxhdpi": 144, "xxxhdpi": 192}


def read_ico(path):
    """Returns {size: [(r, g, b, a), ...]} (rows from the top) for the square 32-bit images."""
    data = open(path, "rb").read()
    reserved, kind, count = struct.unpack_from("<HHH", data, 0)
    if reserved != 0 or kind != 1:
        sys.exit(f"{path}: not an .ico file")
    images = {}
    for i in range(count):
        _, _, _, _, _, _, size, offset = struct.unpack_from("<BBBBHHII", data, 6 + 16 * i)
        blob = data[offset:offset + size]
        if blob[:8] == b"\x89PNG\r\n\x1a\n":
            continue   # this script reads only the BMP images of the .ico
        hsize, w, h2, planes, bits, compression = struct.unpack_from("<IiiHHI", blob, 0)
        h = h2 // 2   # the height counts the colour image and the AND mask
        if bits != 32 or compression not in (0, 3) or w != h or w <= 0:
            continue
        stride = w * 4
        pixels = []
        for y in range(h):
            row = blob[hsize + (h - 1 - y) * stride:hsize + (h - y) * stride]   # rows from the bottom
            pixels.extend((row[x * 4 + 2], row[x * 4 + 1], row[x * 4], row[x * 4 + 3]) for x in range(w))
        if not any(p[3] for p in pixels):
            # no alpha in the colour image: the AND mask gives the transparency
            mstride = ((w + 31) // 32) * 4
            mask = blob[hsize + h * stride:]
            for y in range(h):
                mrow = mask[(h - 1 - y) * mstride:(h - y) * mstride]
                for x in range(w):
                    r, g, b, _ = pixels[y * w + x]
                    clear = (mrow[x // 8] >> (7 - x % 8)) & 1
                    pixels[y * w + x] = (r, g, b, 0 if clear else 255)
        images[w] = pixels
    return images


def weights(src, dst):
    """For each target pixel, the source pixels it covers and their part of the area."""
    scale = src / dst
    result = []
    for o in range(dst):
        start, end = o * scale, (o + 1) * scale
        row = []
        i = int(start)
        while i < end and i < src:
            part = min(end, i + 1) - max(start, i)
            if part > 0:
                row.append((i, part / scale))
            i += 1
        result.append(row)
    return result


def scale_down(pixels, src, dst):
    """Area average with premultiplied alpha, so transparent pixels do not darken the edges."""
    pre = [(r * a / 255, g * a / 255, b * a / 255, a) for r, g, b, a in pixels]
    wts = weights(src, dst)
    tmp = []   # horizontal pass: src rows x dst columns
    for y in range(src):
        line = pre[y * src:(y + 1) * src]
        for row in wts:
            acc = [0.0, 0.0, 0.0, 0.0]
            for i, f in row:
                p = line[i]
                for c in range(4):
                    acc[c] += p[c] * f
            tmp.append(acc)
    out = []
    for col in wts:   # vertical pass
        for x in range(dst):
            acc = [0.0, 0.0, 0.0, 0.0]
            for j, f in col:
                p = tmp[j * dst + x]
                for c in range(4):
                    acc[c] += p[c] * f
            a = acc[3]
            if a <= 0:
                out.append((0, 0, 0, 0))
            else:
                out.append(tuple(min(255, int(acc[c] * 255 / a + 0.5)) for c in range(3)) + (min(255, int(a + 0.5)),))
    return out


def write_png(path, pixels, size):
    raw = bytearray()
    for y in range(size):
        raw.append(0)   # no filter
        for r, g, b, a in pixels[y * size:(y + 1) * size]:
            raw += bytes((r, g, b, a))

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b"")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(png)


def main():
    images = read_ico(ICO)
    if not images:
        sys.exit(f"{ICO}: no square 32-bit BMP images")
    for density, size in SIZES.items():
        if size in images:
            pixels = images[size]
        else:
            larger = [s for s in images if s > size]
            if not larger:
                sys.exit(f"{ICO}: no image of {size} pixels or larger")
            src = min(larger)
            pixels = scale_down(images[src], src, size)
        out = os.path.join(RES, f"mipmap-{density}", "ic_launcher.png")
        write_png(out, pixels, size)
        print(f"{os.path.relpath(out, ROOT)}: {size} x {size}")


if __name__ == "__main__":
    main()
