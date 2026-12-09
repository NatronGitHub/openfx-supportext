#!/usr/bin/env python3
"""Writes tests/cmake/functional/transform3x3_clamp_parity.h.

From the reference host's Clamp parity scenes, recorded by
clamp_parity_probe.py into PROBE.json:

    clamp_parity_header.py PROBE.json OUT.h
"""
import json
import sys
import textwrap

FILT = {"Lanczos6": "Lanczos6", "cubic": "Cubic", "Keys": "Keys"}
SOURCE = {"neg": "eClampSourceNeg", "negy": "eClampSourceNegY",
          "pos": "eClampSourcePos",
          "box": "eClampSourceBox"}
XFORM = {"rot30": "eClampRotate30", "tr0.3": "eClampTranslate",
         "scale0.5": "eClampScale"}
COMMENT = (
    "The reference host's Clamp parity scenes (openfx-supportext#367), "
    "recorded once by tests/cmake/tools/clamp_parity_probe.py (whose "
    "docstring describes them) and written by clamp_parity_header.py: its "
    "Transform of a source of steps (ClampSource), rotated, translated or "
    "scaled (ClampTransform) about centre, with the filter, Clamp off or on, "
    "Mix (a TransformMasked where it is not 1), and Black Outside with the "
    "box source only. values: R, G, B and A at "
    "the centres of the window's pixels (x1, y1, x2, y2), row by row, to 9 "
    "significant digits.")
STRUCT = """enum ClampSource
{
    eClampSourceNeg, // R -1 -> 0, G -0.5 -> 1.5, B 2 -> 3, A -0.5 -> 1.5, steps along x at 300
    eClampSourceNegY, // the same, but R, G and A along y
    eClampSourcePos, // R 0 -> 1 along x, G -0.3, B 0 -> 1 along y, A 0 -> 1 along x, at 300
    eClampSourceBox, // the box [250, 350)^2: R 0.5, G -0.3, B 2 -> 3 along x at 300, A 1; black outside
};

enum ClampTransform
{
    eClampRotate30, // rotated by 30 degrees about the centre
    eClampTranslate, // translated by (0.3, 0.3)
    eClampScale, // scaled by 0.5 about the centre
};

struct ClampParityScene
{
    const char* id;
    ClampSource source;
    OFX::FilterEnum filter;
    ClampTransform transform;
    bool clamp;
    double mix; // the Mix of a TransformMasked (1: a Transform)
    double centre[2];
    int window[4];
    const float (*values)[4];
};
"""


def lit(v):
    """A C++ float literal of v, 9 significant digits."""
    t = "%.9g" % v
    if "e" not in t and "." not in t:
        t += "."
    return t + "f"


def main(argv):
    with open(argv[1]) as f:
        probe = json.load(f)
    out = [textwrap.fill(COMMENT, 120, initial_indent="// ",
                         subsequent_indent="// ") + "\n", STRUCT]
    scenes = []
    for i, (name, sc) in enumerate(probe["scenes"].items()):
        v = sc["v"]
        x1, y1, x2, y2 = sc["window"]
        assert len(v) == (x2 - x1) * (y2 - y1) * 4
        out.append("const float kClampParity%d[][4] = {\n" % i)
        for k in range(0, len(v), 8):
            out.append("    " + " ".join(
                "{ %s }," % ", ".join(lit(c) for c in v[j:j + 4])
                for j in range(k, min(k + 8, len(v)), 4)) + "\n")
        out.append("};\n")
        scenes.append(
            '    { "%s", %s, OFX::eFilter%s, %s, %s, %g, { %g, %g }, '
            "{ %d, %d, %d, %d }, kClampParity%d },\n" % (
                name, SOURCE[sc["source"]], FILT[sc["filter"]],
                XFORM[sc["xform"]], "true" if sc["clamp"] else "false",
                sc.get("mix", 1.), sc["center"][0], sc["center"][1],
                x1, y1, x2, y2, i))
    out.append("const ClampParityScene kClampParityScenes[] = {\n")
    out.extend(scenes)
    out.append("};\n")
    with open(argv[2], "w") as f:
        f.write("".join(out))
    print(len(scenes), "scenes")


if __name__ == "__main__":
    main(sys.argv)
