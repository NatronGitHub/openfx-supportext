#!/usr/bin/env python3
"""Writes tests/cmake/functional/transform3x3_extend_parity.h.

From the reference host's parity scenes, recorded by extend_parity_probe.py
into PROBE_DIR/parity5_GROUP.json:

    extend_parity_header.py PROBE_DIR OUT.h [TEST_LOG]

Without TEST_LOG every scene is recorded and not checked. With the output of
functional_transform3x3_roi run on such a header, each scene's thresholds are
set from its measured counts: at least the ends (values) within a pixel less
3% (and at least one), and at most the sum of the ends' errors (each at most
8 pixels) plus 3% and one pixel. A scene with nothing to compare stays
recorded, not checked.

The step scenes (Clamp) list every pixel where the reference host's step
without Clamp undershoots by more than STEP_TOL, the ringing that its Clamp
removes, at the same pixels with and without Clamp.
"""
import json
import math
import re
import sys
import textwrap

FILT = {"impulse": "Impulse", "linear": "Bilinear", "cubic": "Cubic",
        "Keys": "Keys", "Simon": "Simon", "Rifman": "Rifman",
        "Mitchell": "Mitchell", "Parzen": "Parzen", "notch": "Notch",
        "Lanczos4": "Lanczos4", "Lanczos6": "Lanczos6", "sinc4": "Sinc4"}
PINS = {"horizon": "Horizon", "cornerpin": "CornerPin", "far": "Far"}
GROUPS = ("par1", "par2", "par0.5", "w1", "w3", "step")
# the step scenes' tolerance (red, green), as in transform3x3_roi.cpp
STEP_TOL = 0.02
# the header's comment: (bullet, paragraph), wrapped to 120 columns
COMMENT = [
    ("", "The reference host's Extend Edges parity scenes "
         "(openfx-supportext#359), recorded once by "
         "tests/cmake/tools/extend_parity_probe.py and written by "
         "extend_parity_header.py: its Transform (TransformMasked for Mix) "
         "with Black Outside off unless said, on a w x h ramp source whose "
         "red and green are the source position and whose alpha is 1 (with "
         "step, a step source: red 1 right of the source's centre and green "
         "above it, else 0), "
         "rotated by deg and scaled by (sx, sy) about the source's centre, "
         "or its CornerPin2D from the source's corners to pins, with the "
         "filter, at the pixel aspect ratio par, sampled over its bbox (box: "
         "x1, y1, x2, y2)."),
    ("- ", "spans: every 8th row's y and the first and last pixels of its "
           "span (the ends of the runs of the row's first and last pixel's "
           "value; -10000 where the row's end is not extended); the filters "
           "whose spans are the same share a table;"),
    ("- ", "values, where the spans can't be told from the pixels or don't "
           "show the setting (a source narrower than the filter, a flip, "
           "Black Outside, Mix): every 8th pixel of every 8th row, x, y, red, "
           "green, alpha; for Clamp, on the step source, every pixel where "
           "the step without Clamp rings below 0 by more than 0.02, with and "
           "without Clamp (the reference host's Clamp removes that "
           "undershoot, and keeps the overshoot above 1)."),
    ("", "The thresholds, from the measured counts: minShallow and minSteep, "
         "the row ends within a pixel of the reference host's, at least, "
         "where the row crosses the edge beyond the end at a shallow angle "
         "(below 45 degrees) and steeply; maxError, the sum of the ends' "
         "errors in pixels (each at most 8), at most; minValues, the values "
         "within a source pixel (0.02 on the step source), at least. "
         "maxError -1 and minValues 0: recorded, not checked."),
    ("", "Cubic on the 3 x 3 source matches the reference host better "
         "without Extend Edges (4 of 4 values, against 2 of 4 with it): the "
         "rule may not hold for sources smaller than the filter (a "
         "follow-up of openfx-supportext#359)."),
]
STRUCT = """struct ParityScene
{
    const char* id;
    OFX::FilterEnum filter;
    double deg, sx, sy, par;
    int w, h;
    const double (*pins)[2];
    bool clamp, blackOutside, step;
    double mix;
    int box[4];
    const int (*spans)[3];
    int nSpans;
    const float (*values)[5];
    int nValues;
    int minShallow, minSteep, maxError, minValues;
};
"""


def spans_of(g):
    """Per bbox row: (a, b, left end extended, right end extended), or None.

    The ends of the runs of the row's first and last pixel's value.
    """
    x1, y1, x2, y2 = g["bbox"]
    w = x2 - x1
    out = {}
    for y in range(y1, y2):
        row = slice((y - y1) * w, (y - y1 + 1) * w)
        v = list(zip(g["r"][row], g["g"][row], g["a"][row]))
        i = 0
        while i + 1 < w and v[i + 1] == v[0]:
            i += 1
        j = w - 1
        while j - 1 >= 0 and v[j - 1] == v[w - 1]:
            j -= 1
        out[y] = None if i >= j else (x1 + i, x1 + j, i > 0, j < w - 1)
    return out


def scene_list(probes):
    """The scenes: (id, probe key, 'spans' or 'values')."""
    out = []
    for f in ("impulse", "linear", "cubic", "Keys", "Simon", "Rifman",
              "Mitchell", "Parzen", "notch", "Lanczos4", "sinc4",
              "Lanczos6"):
        for a in (10, 30, 45, 75):
            for k in ("0.4", "1", "2"):
                out.append(("%s %d degrees, scaled by %s" % (f, a, k),
                            "%s_%d_%s" % (f, a, k), "spans"))
    for f in ("impulse", "cubic", "Keys", "Lanczos4", "Lanczos6"):
        for a in (10, 30, 45, 75):
            out.append(("%s %d degrees, scaled by 0.2" % (f, a),
                        "%s_%d_0.2" % (f, a), "spans"))
    for f in ("impulse", "cubic", "Lanczos6"):
        for k in ("1", "0.4"):
            for a in (-20, 120):
                out.append(("%s %d degrees, scaled by %s" % (f, a, k),
                            "%s_%d_%s" % (f, a, k), "spans"))
    for id_, key, kind in (
            ("cubic 30 degrees, PAR 2", "cubic_par2_30", "spans"),
            ("Lanczos6 30 degrees, PAR 2", "Lanczos6_par2_30", "spans"),
            ("cubic 30 degrees, PAR 0.5", "cubic_par0.5_30", "spans"),
            ("cubic 30 degrees, scaled by (2, 1)", "cubic_aniso_30", "spans"),
            ("cubic 30 degrees, flipped", "cubic_flip_30", "spans"),
            ("cubic 30 degrees, flipped, values", "cubic_flip_30", "values"),
            ("Lanczos6 30 degrees, flipped", "Lanczos6_flip_30", "spans"),
            ("Lanczos6 30 degrees, flipped, values", "Lanczos6_flip_30",
             "values"),
            ("Lanczos6 30 degrees, a step, values", "Lanczos6_step_30",
             "values"),
            ("Lanczos6 30 degrees, a step, Clamp, values",
             "Lanczos6_step_clamp_30", "values"),
            ("cubic 30 degrees, a 3 x 3 source", "cubic_3px_30", "values"),
            ("Lanczos6 30 degrees, a 3 x 3 source", "Lanczos6_3px_30",
             "values"),
            ("cubic 30 degrees, a 1 x 100 source", "cubic_1px_30", "values"),
            ("Lanczos6 30 degrees, a 1 x 100 source", "Lanczos6_1px_30",
             "values"),
            ("cubic 30 degrees, Black Outside", "cubic_blackoutside_30",
             "values"),
            ("cubic 30 degrees, masked, Mix 0.5", "cubic_mix0.5_30",
             "values")):
        out.append((id_, key, kind))
    for name in ("horizon", "cornerpin", "far"):
        for f in ("impulse", "cubic", "Lanczos6"):
            out.append(("CornerPin2D %s, %s" % (name, f),
                        "%s_%s" % (name, f), "spans"))
    assert all(key in probes for _, key, _ in out)
    return out


def measured_counts(log):
    """Per scene id, its counts in the test's output."""
    spans = re.compile(r"extend edges parity, (.*): shallow ends (\d+) of "
                       r"(\d+) within a pixel, steep (\d+) of (\d+), "
                       r"error (\d+)")
    values = re.compile(r"extend edges parity, (.*): (\d+) of (\d+) values "
                        r"within a source pixel")
    out = {}
    with open(log) as f:
        for line in f:
            m = spans.match(line.strip())
            if m:
                out[m.group(1)] = (("spans",) +
                                   tuple(int(v) for v in m.groups()[1:]))
                continue
            m = values.match(line.strip())
            if m:
                out[m.group(1)] = ("values", int(m.group(2)), int(m.group(3)))
    return out


def lower(good, total):
    """The measured count less 3% (and at least one); 0 for none."""
    if good == 0:
        return 0
    return max(0, good - max(1, int(math.ceil(0.03 * total))))


def lit(v, digits):
    """A C++ float literal of v with at most digits decimals."""
    t = ("%.*f" % (digits, v)).rstrip("0")
    return (t + "0" if t.endswith(".") else t) + "f"


def thresholds(m):
    """minShallow, minSteep, maxError, minValues from the counts m."""
    if m and m[0] == "spans" and m[2] + m[4] > 0:
        return [lower(m[1], m[2]), lower(m[3], m[4]),
                int(math.ceil(m[5] * 1.03)) + 1, 0]
    if m and m[0] == "values" and m[1] > 0:
        return [0, 0, -1, lower(m[1], m[2])]
    return [0, 0, -1, 0]


def value_pixels(probes, key):
    """The (x, y) of the values listed for the scene key."""
    g = probes[key]
    x1, y1, x2, y2 = g["bbox"]
    w = x2 - x1
    if g.get("source") != "step":
        return [(x, y) for y in range(y1, y2, 8) for x in range(x1, x2, 8)]
    s = probes["Lanczos6_step_30"]  # the step without Clamp
    assert s["bbox"] == g["bbox"]
    return [(x, y) for y in range(y1, y2) for x in range(x1, x2)
            if min(s["r"][(y - y1) * w + x - x1],
                   s["g"][(y - y1) * w + x - x1]) < -STEP_TOL]


def main(argv):
    probe_dir, out_path = argv[1], argv[2]
    log = argv[3] if len(argv) > 3 else None
    probes = {}
    for group in GROUPS:
        with open("%s/parity5_%s.json" % (probe_dir, group)) as f:
            probes.update(json.load(f))
    scenes = scene_list(probes)
    measured = measured_counts(log) if log else {}
    out = [textwrap.fill(text, 120, initial_indent="// " + bullet,
                         subsequent_indent="// " + " " * len(bullet)) + "\n"
           for bullet, text in COMMENT]
    out.append(STRUCT)
    tables = {}  # span rows: the table's name
    refs = []  # per scene: spans, nSpans, values, nValues
    for i, (id_, key, kind) in enumerate(scenes):
        g = probes[key]
        x1, y1, x2, y2 = g["bbox"]
        w = x2 - x1
        if kind == "spans":
            rows = []
            spans = spans_of(g)
            for y in sorted(spans)[::8]:
                if spans[y] is None:
                    continue
                a, b, left, right = spans[y]
                rows.append((y, a if left else -10000, b if right else -10000))
            rows = tuple(rows)
            if rows not in tables:
                tables[rows] = "kParitySpans%d" % i
                out.append("const int kParitySpans%d[][3] = {\n" % i)
                for k in range(0, len(rows), 5):
                    out.append("    " + " ".join(
                        "{ %d, %d, %d }," % r for r in rows[k:k + 5]) + "\n")
                out.append("};\n")
            refs.append("%s, %d, NULL, 0" % (tables[rows], len(rows)))
        else:
            vals = []
            for x, y in value_pixels(probes, key):
                j = (y - y1) * w + x - x1
                vals.append("{ %d, %d, %s, %s, %s }," % (
                    x, y, lit(g["r"][j], 3), lit(g["g"][j], 3),
                    lit(g["a"][j], 2)))
            out.append("const float kParityValues%d[][5] = {\n" % i)
            for k in range(0, len(vals), 3):
                out.append("    " + " ".join(vals[k:k + 3]) + "\n")
            out.append("};\n")
            refs.append("NULL, 0, kParityValues%d, %d" % (i, len(vals)))
    for name, label in PINS.items():
        pins = probes["%s_cubic" % name]["pins"]
        out.append("const double kParityPins%s[4][2] = { %s };\n" % (
            label, ", ".join("{ %g, %g }" % tuple(q) for q in pins)))
    out.append("const ParityScene kParityScenes[] = {\n")
    for (id_, key, kind), ref in zip(scenes, refs):
        g = probes[key]
        pins = "NULL"
        if g["pins"]:
            pins = "kParityPins%s" % PINS[key.split("_")[0]]
        knobs = g["extra"] or {}
        out.append('    { "%s", OFX::eFilter%s, %g, %g, %g, %g, %d, %d, %s,\n'
                   % (id_, FILT[g["filter"]], g["rot"], g["scale"][0],
                      g["scale"][1], g["par"], g["w"], g["h"], pins))
        out.append("      %s, %s, %s, %g, { %d, %d, %d, %d }, %s,\n" % (
            "true" if knobs.get("clamp") else "false",
            "true" if knobs.get("black_outside") else "false",
            "true" if g.get("source") == "step" else "false",
            knobs.get("mix", 1.), *g["bbox"], ref))
        out.append("      %d, %d, %d, %d },\n"
                   % tuple(thresholds(measured.get(id_))))
    out.append("};\n")
    with open(out_path, "w") as f:
        f.write("".join(out))
    print(len(scenes), "scenes,", len(measured), "measured")


if __name__ == "__main__":
    main(sys.argv)
