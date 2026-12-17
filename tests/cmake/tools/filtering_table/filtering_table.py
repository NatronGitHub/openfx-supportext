#!/usr/bin/env python3
"""The tables and figures of doc/filtering.md's "Choosing an option", from filtering_table's output.

Usage: filtering_table.py SPEED_CSV QUALITY_CSV [FIGDIR]

SPEED_CSV and QUALITY_CSV are the outputs of `filtering_table speed` and `filtering_table quality FIGDIR`. Prints
the Markdown tables; with FIGDIR, also writes the figures of doc/filtering/ there (star-*.png: the five options'
outputs of the sector star side by side, from the PGM files of the quality run), as grayscale PNG with the standard
library only.
"""

import csv
import os
import struct
import sys
import zlib

MODES = ["Exact", "Rows", "Feline", "Supersampling", "None"]
TABLE_CASES = ["scale 1/2", "scale 1/8", "scale 1/32", "rotated 30 at 1/8", "perspective about 1/3", "upscale x2"]
CASE_LABELS = {"rotated 30 at 1/8": "rotated 30°, 1/8", "perspective about 1/3": "perspective, about 1/3",
               "upscale x2": "upscale ×2"}
FIGURES = {"scale_1_8": "star-scale-1-8", "rotated_30_at_1_8": "star-rotated-30-1-8"}


def read(path, kind):
    """The rows of one kind ("speed", "quality") of a filtering_table CSV, as dicts."""
    rows, header = [], None
    with open(path, newline="") as f:
        for r in csv.reader(f, delimiter=";"):
            if not r or r[0] != kind:
                continue
            if r[1] == "case":
                header = r
                continue
            rows.append(dict(zip(header, r)))
    return rows


def num(r, key, digits):
    """The value r[key] with digits decimals, or a dash for NaN (not measured)."""
    v = float(r[key])
    return "—" if v != v else f"{v:.{digits}f}"


def per_pixel(speed, filt):
    """ns per output pixel per (case, option): on the window inside the source where the 512 one leaves it."""
    sp = {}
    for r in speed:
        if r["filter"] == filt and (r["window"] == "inside" or (r["case"], r["mode"]) not in sp):
            sp[(r["case"], r["mode"])] = float(r["ns_per_px"])
    return sp


def summary_table(speed, quality, filt):
    """Per representative case and option: ns per pixel, times None, MTF at 0.25 and 0.4, aliasing, far aliasing,
    SNR."""
    sp = per_pixel(speed, filt)
    q = {(r["case"], r["mode"]): r for r in quality if r["filter"] == filt}
    out = ["| Transform | Option | ns per pixel | × None | MTF(0.25) | MTF(0.4) | Aliasing | Far aliasing | SNR (dB) |",
           "|---|---|---|---|---|---|---|---|---|"]
    for c in TABLE_CASES:
        first = True
        for m in MODES:
            if (c, m) not in q:
                continue
            r = q[(c, m)]
            t, tn = sp[(c, m)], sp[(c, "None")]
            label = CASE_LABELS.get(c, c) if first else ""
            first = False
            out.append(f"| {label} | {m} | {t:.0f} | {t / tn:.1f} | {num(r, 'mtf_0.25', 2)} | {num(r, 'mtf_0.4', 2)} | "
                       f"{num(r, 'aliasing', 2)} | {num(r, 'alias_far', 3)} | {num(r, 'snr_db', 1)} |")
    return "\n".join(out)


def speed_table(speed, filt):
    """Every case: median ms (min-max) per option, and Exact / Supersampling."""
    d, keys = {}, []
    for r in speed:
        if r["filter"] != filt:
            continue
        k = (r["case"], r["W"])
        if k not in d:
            d[k] = {}
            keys.append(k)
        d[k][r["mode"]] = (float(r["median_ms"]), float(r["min_ms"]), float(r["max_ms"]))
    out = ["| Transform | Window | " + " | ".join(MODES) + " | Exact / Supersampling |",
           "|---" * (len(MODES) + 3) + "|"]
    for k in keys:
        v = d[k]
        cells = [f"{v[m][0]:.2f} ({v[m][1]:.2f}–{v[m][2]:.2f})" for m in MODES]
        out.append(f"| {k[0]} | {k[1]}² | " + " | ".join(cells) + f" | {v['Exact'][0] / v['Supersampling'][0]:.2f} |")
    return "\n".join(out)


def impulse_table(speed):
    """Every case with Impulse, the filter of draft renders: each option's median time relative to None's."""
    d, keys = {}, []
    for r in speed:
        if r["filter"] != "Impulse":
            continue
        k = (r["case"], r["W"])
        if k not in d:
            d[k] = {}
            keys.append(k)
        d[k][r["mode"]] = float(r["median_ms"])
    out = ["| Transform | Window | " + " | ".join(MODES) + " |", "|---" * (len(MODES) + 2) + "|"]
    for k in keys:
        out.append(f"| {k[0]} | {k[1]}² | " + " | ".join(f"{d[k][m] / d[k]['None']:.2f}" for m in MODES) + " |")
    return "\n".join(out)


def quality_table(quality):
    """Every case, filter and option: the star's measures."""
    out = ["| Transform | Filter | Option | MTF(0.125) | MTF(0.25) | MTF(0.4) | Aliasing | Far aliasing | Spurious | "
           "SNR (dB) |",
           "|---|---|---|---|---|---|---|---|---|---|"]
    for r in quality:
        out.append(f"| {r['case']} | {r['filter']} | {r['mode']} | {num(r, 'mtf_0.125', 3)} | {num(r, 'mtf_0.25', 3)} | "
                   f"{num(r, 'mtf_0.4', 3)} | {num(r, 'aliasing', 3)} | {num(r, 'alias_far', 3)} | "
                   f"{num(r, 'spurious', 3)} | {num(r, 'snr_db', 1)} |")
    return "\n".join(out)


def read_pgm(path):
    """The width, height and 8-bit pixels of a binary PGM file (P5, maxval 255, no comments)."""
    with open(path, "rb") as f:
        parts = f.read().split(b"\n", 3)
    w, h = map(int, parts[1].split())
    return w, h, parts[3]


def write_png(path, w, h, pix):
    """Writes the 8-bit grayscale pixels pix (w x h, top row first) as a PNG file, with the standard library."""
    raw = b"".join(b"\x00" + pix[y * w:(y + 1) * w] for y in range(h))

    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body) & 0xffffffff)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def montage(figdir, case, path, crop=96, zoom=2, gap=6):
    """Writes the PNG file path: the five options' outputs of one case side by side, in MODES order, gap white
    pixels apart, the central crop x crop pixels of each, enlarged zoom times (nearest pixel); returns path."""
    imgs = []
    for m in MODES:
        w, h, pix = read_pgm(os.path.join(figdir, f"{case}-{m}.pgm"))
        c = min(crop, w, h)
        x0, y0 = (w - c) // 2, (h - c) // 2
        rows = []
        for y in range(y0, y0 + c):
            r = bytes(b for b in pix[y * w + x0:y * w + x0 + c] for _ in range(zoom))
            rows += [r] * zoom
        imgs.append((c * zoom, b"".join(rows)))
    h = imgs[0][0]
    width = sum(i[0] for i in imgs) + gap * (len(imgs) - 1)
    lines = []
    for y in range(h):
        line = b""
        for k, (s, pix) in enumerate(imgs):
            line += pix[y * s:(y + 1) * s]
            if k + 1 < len(imgs):
                line += b"\xff" * gap
        lines.append(line)
    write_png(path, width, h, b"".join(lines))
    return path


def main():
    """Prints the tables, and writes the figures with FIGDIR."""
    speed = read(sys.argv[1], "speed")
    quality = read(sys.argv[2], "quality")
    for filt in ("Cubic", "Lanczos4"):
        print(f"\n{filt}\n\n" + summary_table(speed, quality, filt))
        print(f"\n{filt}, median ms (min–max)\n\n" + speed_table(speed, filt))
    print("\nImpulse (draft renders), time relative to None\n\n" + impulse_table(speed))
    print("\nEvery case\n\n" + quality_table(quality))
    if len(sys.argv) > 3:
        for case, name in FIGURES.items():
            print(montage(sys.argv[3], case, os.path.join(sys.argv[3], name + ".png")), file=sys.stderr)


if __name__ == "__main__":
    main()
