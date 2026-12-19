#!/usr/bin/env python3
"""Compare two rendered images and print a JSON verdict.

Reads binary PPM (P6) without extra packages, and PNG when Pillow is
installed. Used to compare Gallium output against llvmpipe/softpipe here,
and against Dolphin's OpenGL / Vulkan output on real hardware.

  compare_images.py A.ppm B.ppm [--tol 2] [--max-bad 0.001] [--diff out.ppm]
                    [--png-out a.png]

Exit 0 when the images match within tolerance:
  a pixel is "bad" when any channel differs by more than --tol,
  the images match when bad_pixels / total <= --max-bad.
"""
import argparse
import json
import math
import struct
import sys
import zlib


def read_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    parts = []
    i = 0
    while len(parts) < 4:
        while data[i:i + 1].isspace():
            i += 1
        if data[i:i + 1] == b"#":
            while data[i:i + 1] not in (b"\n", b""):
                i += 1
            continue
        j = i
        while not data[j:j + 1].isspace():
            j += 1
        parts.append(data[i:j])
        i = j
    if parts[0] != b"P6" or int(parts[3]) != 255:
        raise ValueError(f"{path}: only 8-bit P6 PPM is supported")
    w, h = int(parts[1]), int(parts[2])
    px = data[i + 1:i + 1 + w * h * 3]
    return w, h, px


def read_image(path):
    if path.lower().endswith(".ppm"):
        return read_ppm(path)
    try:
        from PIL import Image  # optional
    except ImportError:
        sys.exit(f"{path}: install Pillow to read non-PPM images")
    im = Image.open(path).convert("RGB")
    return im.width, im.height, im.tobytes()


def write_png(path, w, h, rgb):
    raw = b"".join(b"\x00" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))

    def chunk(tag, payload):
        c = struct.pack(">I", len(payload)) + tag + payload
        return c + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF)

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)))
        f.write(chunk(b"IDAT", zlib.compress(raw, 9)))
        f.write(chunk(b"IEND", b""))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("--tol", type=int, default=2)
    ap.add_argument("--max-bad", type=float, default=0.001)
    ap.add_argument("--diff")
    ap.add_argument("--png-out", help="also save image A as PNG")
    args = ap.parse_args()

    wa, ha, pa = read_image(args.a)
    wb, hb, pb = read_image(args.b)
    if (wa, ha) != (wb, hb):
        print(json.dumps({"match": False, "reason": "size", "a": [wa, ha], "b": [wb, hb]}))
        return 1

    n = wa * ha
    bad = 0
    max_d = 0
    sq = 0
    diff = bytearray(n * 3)
    for p in range(n):
        o = p * 3
        d0 = abs(pa[o] - pb[o])
        d1 = abs(pa[o + 1] - pb[o + 1])
        d2 = abs(pa[o + 2] - pb[o + 2])
        m = max(d0, d1, d2)
        sq += d0 * d0 + d1 * d1 + d2 * d2
        if m > max_d:
            max_d = m
        if m > args.tol:
            bad += 1
            diff[o:o + 3] = b"\xff\x00\xff"
        else:
            g = pa[o] // 4
            diff[o:o + 3] = bytes((g, g, g))
    mse = sq / (n * 3)
    psnr = float("inf") if mse == 0 else 10 * math.log10(255 * 255 / mse)
    result = {
        "match": bad / n <= args.max_bad,
        "width": wa,
        "height": ha,
        "bad_pixels": bad,
        "bad_ratio": round(bad / n, 6),
        "max_channel_diff": max_d,
        "psnr_db": None if math.isinf(psnr) else round(psnr, 2),
        "tol": args.tol,
    }
    if args.diff:
        with open(args.diff, "wb") as f:
            f.write(b"P6\n%d %d\n255\n" % (wa, ha))
            f.write(bytes(diff))
    if args.png_out:
        write_png(args.png_out, wa, ha, pa)
    print(json.dumps(result))
    return 0 if result["match"] else 1


if __name__ == "__main__":
    sys.exit(main())
