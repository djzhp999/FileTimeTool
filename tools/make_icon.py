#!/usr/bin/env python3
"""Generate assets/app.ico (a simple clock icon) without any third-party deps.

Usage:
    python3 tools/make_icon.py [--preview OUT.png]
"""
import argparse
import math
import os
import struct
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SIZES = [16, 24, 32, 48, 64, 128]

BG_TOP = (59, 130, 246)
BG_BOT = (29, 78, 216)
WHITE = (255, 255, 255)
HAND = (30, 64, 175)
ORANGE = (251, 146, 60)


def clamp01(t):
    return 0.0 if t < 0.0 else (1.0 if t > 1.0 else t)


def mix(c1, c2, t):
    t = clamp01(t)
    return tuple(c1[i] + (c2[i] - c1[i]) * t for i in range(3))


def in_rrect(x, y, half=0.47, r=0.12):
    qx = abs(x) - (half - r)
    qy = abs(y) - (half - r)
    if qx <= 0.0 and qy <= 0.0:
        return True
    dx = max(qx, 0.0)
    dy = max(qy, 0.0)
    return dx * dx + dy * dy <= r * r


def in_circle(x, y, cx, cy, r):
    dx = x - cx
    dy = y - cy
    return dx * dx + dy * dy <= r * r


def in_capsule(x, y, x0, y0, x1, y1, hw):
    vx = x1 - x0
    vy = y1 - y0
    wx = x - x0
    wy = y - y0
    l2 = vx * vx + vy * vy
    t = 0.0 if l2 == 0.0 else clamp01((wx * vx + wy * vy) / l2)
    dx = wx - vx * t
    dy = wy - vy * t
    return dx * dx + dy * dy <= hw * hw


def in_arc(x, y, r, a0, a1, hw):
    d = math.hypot(x, y)
    if abs(d - r) > hw:
        return False
    ang = math.degrees(math.atan2(y, x))
    while ang < a0:
        ang += 360.0
    return a0 <= ang <= a1


def in_tri(x, y, ax, ay, bx, by, cx, cy):
    def sign(px, py, qx, qy, rx, ry):
        return (px - rx) * (qy - ry) - (qx - rx) * (py - ry)

    d1 = sign(x, y, ax, ay, bx, by)
    d2 = sign(x, y, bx, by, cx, cy)
    d3 = sign(x, y, cx, cy, ax, ay)
    neg = d1 < 0 or d2 < 0 or d3 < 0
    pos = d1 > 0 or d2 > 0 or d3 > 0
    return not (neg and pos)


def color_at(x, y):
    """Color of the icon at (x, y), both in [-0.5, 0.5], y down. None = transparent."""
    if not in_rrect(x, y):
        return None

    # 背景渐变
    t = y + 0.5
    col = mix(BG_TOP, BG_BOT, t)

    # 时钟外圈的橙色弧线箭头（约 260 度）
    if in_arc(x, y, 0.405, 160.0, 400.0, 0.030):
        col = ORANGE
    # 箭头头部
    if in_tri(x, y, 0.256, 0.352, 0.303, 0.288, 0.388, 0.176):
        col = ORANGE

    # 白色表盘
    if in_circle(x, y, 0.0, 0.0, 0.300):
        col = WHITE
        # 时针（约 10 点方向）
        if in_capsule(x, y, 0.0, 0.0, -0.068, -0.145, 0.034):
            col = HAND
        # 分针（约 2 点方向）
        if in_capsule(x, y, 0.0, 0.0, 0.196, 0.110, 0.028):
            col = HAND
        # 轴心
        if in_circle(x, y, 0.0, 0.0, 0.052):
            col = ORANGE

    return col


def render_rgba(size, ss=4):
    """Return a list of rows (top-down), each a bytearray of RGBA."""
    rows = []
    inv = 1.0 / size
    sub = 1.0 / ss
    for py in range(size):
        row = bytearray()
        for px in range(size):
            sr = sg = sb = 0.0
            cov = 0
            for sy in range(ss):
                fy = (py + (sy + 0.5) * sub) * inv - 0.5
                for sx in range(ss):
                    fx = (px + (sx + 0.5) * sub) * inv - 0.5
                    c = color_at(fx, fy)
                    if c is None:
                        continue
                    sr += c[0]
                    sg += c[1]
                    sb += c[2]
                    cov += 1
            total = ss * ss
            if cov == 0:
                row += b"\x00\x00\x00\x00"
            else:
                row += bytes((
                    int(round(sr / cov)),
                    int(round(sg / cov)),
                    int(round(sb / cov)),
                    int(round(255.0 * cov / total)),
                ))
        rows.append(row)
    return rows


def ico_dib(rows, size):
    """Build one ICO image entry as a 32bpp BMP DIB (BGRA bottom-up + AND mask)."""
    pix = bytearray()
    for row in reversed(rows):  # top-down -> bottom-up
        for i in range(0, len(row), 4):
            r, g, b, a = row[i], row[i + 1], row[i + 2], row[i + 3]
            pix += bytes((b, g, r, a))
    mask_stride = ((size + 31) // 32) * 4
    and_mask = bytes(mask_stride * size)
    bih = struct.pack(
        "<IiiHHIIiiII",
        40, size, size * 2, 1, 32, 0,
        len(pix) + len(and_mask), 0, 0, 0, 0,
    )
    return bih + bytes(pix) + and_mask


def build_ico(sizes):
    images = []
    for size in sizes:
        rows = render_rgba(size)
        images.append((size, ico_dib(rows, size)))

    header = struct.pack("<HHH", 0, 1, len(images))
    offset = len(header) + 16 * len(images)
    entries = b""
    data = b""
    for size, img in images:
        entries += struct.pack(
            "<BBBBHHII",
            size if size < 256 else 0, size if size < 256 else 0,
            0, 0, 1, 32, len(img), offset,
        )
        offset += len(img)
        data += img
    return header + entries + data


def png_chunk(tag, payload):
    return (
        struct.pack(">I", len(payload))
        + tag
        + payload
        + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF)
    )


def encode_png(rows, size):
    raw = bytearray()
    for row in rows:
        raw.append(0)
        raw += row
    return (
        b"\x89PNG\r\n\x1a\n"
        + png_chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0))
        + png_chunk(b"IDAT", zlib.compress(bytes(raw), 9))
        + png_chunk(b"IEND", b"")
    )


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--preview", help="write a 256px PNG preview to this path")
    args = ap.parse_args()

    out_path = os.path.join(ROOT, "assets", "app.ico")
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "wb") as f:
        f.write(build_ico(SIZES))
    print(f"wrote {out_path} ({os.path.getsize(out_path)} bytes, sizes {SIZES})")

    if args.preview:
        rows = render_rgba(256, ss=2)
        with open(args.preview, "wb") as f:
            f.write(encode_png(rows, 256))
        print(f"wrote preview {args.preview}")


if __name__ == "__main__":
    main()
