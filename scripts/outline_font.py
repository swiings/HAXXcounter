#!/usr/bin/env python3
"""Make outline variants of an lv_font_conv-generated LVGL 8 font (.c, 4bpp, uncompressed).

Usage: python3 scripts/outline_font.py src/font_counter.c [line_width] [edge_width]

Writes two fonts next to the input, with identical metrics so they stack exactly:
  <name>_line.c  — the white stroke, centred on the original glyph edge
  <name>_edge.c  — a wider stroke (line + edge on each side), drawn dark behind it

Widths are in pixels; defaults scale with the font size. Each glyph's advance grows
by 2*pad so the wider strokes are not clipped by the label's content area.
"""
import math
import os
import re
import sys

import numpy as np

SS = 3  # supersampling factor for anti-aliasing


def parse_font(path):
    src = open(path).read()
    bmp_txt = re.search(r"glyph_bitmap\[\] = \{(.*?)\n\};", src, re.S).group(1)
    bmp_txt = re.sub(r"/\*.*?\*/", "", bmp_txt)
    bitmap = bytes(int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", bmp_txt))
    glyphs = [dict(zip(("bitmap_index", "adv_w", "box_w", "box_h", "ofs_x", "ofs_y"),
                       map(int, m)))
              for m in re.findall(r"\{\.bitmap_index = (\d+), \.adv_w = (\d+), \.box_w = (\d+), "
                                  r"\.box_h = (\d+), \.ofs_x = (-?\d+), \.ofs_y = (-?\d+)\}", src)]
    size = int(re.search(r"Size: (\d+) px", src).group(1))
    return src, bitmap, glyphs, size


def decode(bitmap, g):
    n = g["box_w"] * g["box_h"]
    raw = bitmap[g["bitmap_index"]:g["bitmap_index"] + (n + 1) // 2]
    px = np.empty(len(raw) * 2, np.uint8)
    px[0::2] = np.frombuffer(raw, np.uint8) >> 4
    px[1::2] = np.frombuffer(raw, np.uint8) & 0x0F
    return px[:n].reshape(g["box_h"], g["box_w"]).astype(np.float32) / 15.0


def edt_sq(mask):
    """Exact squared Euclidean distance to the nearest True pixel (brute-force separable)."""
    h, w = mask.shape
    inf = np.float32(1e9)
    # Column pass: distance along each column
    idx = np.arange(h, dtype=np.float32)
    col = np.full((h, w), inf, np.float32)
    for x in range(w):
        ys = idx[mask[:, x]]
        if ys.size:
            col[:, x] = np.min((idx[:, None] - ys[None, :]) ** 2, axis=1)
    # Row pass: min over j of col[:, j] + (x - j)^2
    jx = np.arange(w, dtype=np.float32)
    out = np.empty((h, w), np.float32)
    d2 = (jx[:, None] - jx[None, :]) ** 2  # [x, j]
    for y in range(h):
        out[y] = np.min(col[y][None, :] + d2, axis=1)
    return out


def stroke(alpha, pad, half_widths):
    """Return one anti-aliased stroke bitmap per half-width, padded by `pad` px on all sides."""
    a = np.pad(alpha, pad)
    h, w = a.shape
    # Bilinear upsample to SS×, sampling at sub-pixel centres
    ys = (np.arange(h * SS) + 0.5) / SS - 0.5
    xs = (np.arange(w * SS) + 0.5) / SS - 0.5
    y0 = np.clip(np.floor(ys).astype(int), 0, h - 1); y1 = np.clip(y0 + 1, 0, h - 1)
    x0 = np.clip(np.floor(xs).astype(int), 0, w - 1); x1 = np.clip(x0 + 1, 0, w - 1)
    fy = np.clip(ys - np.floor(ys), 0, 1)[:, None]; fx = np.clip(xs - np.floor(xs), 0, 1)[None, :]
    hi = ((a[y0][:, x0] * (1 - fx) + a[y0][:, x1] * fx) * (1 - fy)
          + (a[y1][:, x0] * (1 - fx) + a[y1][:, x1] * fx) * fy)
    inside = hi >= 0.5
    # Distance (in output pixels) from each sub-pixel to the glyph boundary
    dist = np.where(inside, np.sqrt(edt_sq(~inside)), np.sqrt(edt_sq(inside))) / SS
    outs = []
    for hw in half_widths:
        cov = (dist <= hw).astype(np.float32)
        cov = cov.reshape(h, SS, w, SS).mean(axis=(1, 3))
        outs.append(np.rint(cov * 15).astype(np.uint8))
    return outs


def encode(q):
    flat = q.ravel()
    if flat.size % 2:
        flat = np.append(flat, 0).astype(np.uint8)
    return bytes((flat[0::2] << 4) | flat[1::2])


def write_font(src, path, orig, name, bitmaps, glyphs, pad, line_w, edge_w, role):
    data = bytearray()
    dsc = []
    for g, q in zip(glyphs, bitmaps):
        if g["box_w"] == 0:
            dsc.append("    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0} /* id = 0 reserved */")
            continue
        idx = len(data)
        data += encode(q)
        dsc.append(f"    {{.bitmap_index = {idx}, .adv_w = {g['adv_w'] + 2 * pad * 16}, "
                   f".box_w = {q.shape[1]}, .box_h = {q.shape[0]}, "
                   f".ofs_x = {g['ofs_x']}, .ofs_y = {g['ofs_y'] - pad}}}")

    rows = ["    " + ", ".join(f"0x{b:x}" for b in data[i:i + 16]) for i in range(0, len(data), 16)]
    out = re.sub(r"glyph_bitmap\[\] = \{.*?\n\};",
                 lambda _: "glyph_bitmap[] = {\n" + ",\n".join(rows) + "\n};", src, flags=re.S)
    out = re.sub(r"glyph_dsc\[\] = \{.*?\n\};",
                 lambda _: "glyph_dsc[] = {\n" + ",\n".join(dsc) + "\n};", out, flags=re.S)
    out = re.sub(r"\.line_height = (\d+)", lambda m: f".line_height = {int(m.group(1)) + 2 * pad}", out)
    out = re.sub(r"\.base_line = (\d+)", lambda m: f".base_line = {int(m.group(1)) + pad}", out)
    out = re.sub(rf"\b{orig}\b", name, out)
    out = re.sub(rf"\b{orig.upper()}\b", name.upper(), out)
    out = out.replace(" ******************************************************************************/",
                      f" * Outline {role}: generated by scripts/outline_font.py "
                      f"(line {line_w}px, edge {edge_w}px)\n"
                      " ******************************************************************************/", 1)
    with open(path, "w") as f:
        f.write(out)
    print(f"Wrote {path}: {len(data)} bytes")


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    path = sys.argv[1]
    src, bitmap, glyphs, size = parse_font(path)
    line_w = float(sys.argv[2]) if len(sys.argv) > 2 else max(3.0, round(size * 0.016, 1))
    edge_w = float(sys.argv[3]) if len(sys.argv) > 3 else max(2.0, round(line_w * 0.6, 1))
    half_line = line_w / 2
    half_edge = half_line + edge_w
    pad = math.ceil(half_edge) + 1

    lines, edges = [], []
    for g in glyphs:
        if g["box_w"] == 0:
            lines.append(None); edges.append(None)
            continue
        l, e = stroke(decode(bitmap, g), pad, (half_line, half_edge))
        lines.append(l); edges.append(e)

    stem = os.path.splitext(path)[0]
    name = os.path.basename(stem)
    write_font(src, f"{stem}_line.c", name, f"{name}_line", lines, glyphs, pad, line_w, edge_w, "line")
    write_font(src, f"{stem}_edge.c", name, f"{name}_edge", edges, glyphs, pad, line_w, edge_w, "edge")


if __name__ == "__main__":
    main()
