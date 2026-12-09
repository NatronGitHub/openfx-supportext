"""Records the reference host's Clamp parity scenes.

They make tests/cmake/functional/transform3x3_clamp_parity.h, written by
clamp_parity_header.py. Run with the reference host's Python, headless
(Nuke: nuke -t clamp_parity_probe.py OUT.json).

Each scene is a Transform of a source of steps, with Black Outside off unless
said, sampled at the pixel centres of a 12 x 12 window around the steps' centre
(x, y in [294, 306) of a 600 x 600 format), in R, G, B and A, to 9 significant
digits. The sources (an Expression; the steps at x = 300, or y = 300):
- "neg": R a step -1 -> 0, G -0.5 -> 1.5, B 2 -> 3, A -0.5 -> 1.5, along x;
- "negy": R a step -1 -> 0, G -0.5 -> 1.5, A -0.5 -> 1.5, along y, and B
  2 -> 3 along x (the steps of "neg" across the columns that Rows filters
  first, where the clip of the source and the clip after that pass differ);
- "pos": R a step 0 -> 1 along x, G uniform -0.3, B 0 -> 1 along y, A 0 -> 1
  along x;
- "box": a 100 x 100 Crop at (250, 250) of R uniform 0.5, G uniform -0.3,
  B a step 2 -> 3 along x at 300, A 1, with Black Outside on, sampled across
  the box's left edge (x in [244, 256), y in [294, 306), the same after the
  transform: a translation, or a rotation about the box's left edge's middle).
The transforms: a rotation by 30 degrees and a scale by 0.5 about (300, 300)
(the box: about (250, 300)), and a translation by (0.3, 0.3); the filters
Lanczos6, cubic and Keys (the box: Lanczos6); Clamp off and on. Then "neg",
Lanczos6, rotated, by a TransformMasked with Mix 0.5, Clamp off and on (where
the clip of negative values sits against Mix).
"""
import json
import sys

import nuke

FILTERS = ("Lanczos6", "cubic", "Keys")
XFORMS = ("rot30", "tr0.3", "scale0.5")
SOURCES = {
    "neg": ("x>=300 ? 0 : -1", "x>=300 ? 1.5 : -0.5", "x>=300 ? 3 : 2",
            "x>=300 ? 1.5 : -0.5"),
    "negy": ("y>=300 ? 0 : -1", "y>=300 ? 1.5 : -0.5", "x>=300 ? 3 : 2",
             "y>=300 ? 1.5 : -0.5"),
    "pos": ("x>=300 ? 1 : 0", "-0.3", "y>=300 ? 1 : 0", "x>=300 ? 1 : 0"),
    "box": ("0.5", "-0.3", "x>=300 ? 3 : 2", "1"),
}
BOX = (250, 250, 350, 350)


def window(src):
    """The sampled output pixels: x1, y1, x2, y2."""
    return (244, 294, 256, 306) if src == "box" else (294, 294, 306, 306)


def scene(node, src, f, xf, clamp, center, mix):
    """Sets node's knobs for the scene and samples its window."""
    node["filter"].setValue(f)
    assert node["filter"].value() == f, (f, node["filter"].value())
    node["black_outside"].setValue(src == "box")
    node["motionblur"].setValue(0)
    node["clamp"].setValue(clamp)
    node["center"].setValue(list(center))
    node["rotate"].setValue(30. if xf == "rot30" else 0.)
    node["translate"].setValue([0.3, 0.3] if xf == "tr0.3" else [0., 0.])
    node["scale"].setValue(0.5 if xf == "scale0.5" else 1.)
    if mix != 1.:
        node["mix"].setValue(mix)
    win = window(src)
    return {"source": src, "filter": f, "xform": xf, "clamp": clamp,
            "center": list(center), "window": win, "mix": mix,
            "v": samples(node, win)}


def samples(node, win):
    """R, G, B and A at every pixel centre of win, row by row.

    Outside the node's bbox (Black Outside), where nuke.sample refuses: 0.
    """
    out = []
    for y in range(win[1], win[3]):
        for x in range(win[0], win[2]):
            for ch in ("red", "green", "blue", "alpha"):
                try:
                    v = nuke.sample(node, "rgba." + ch, x + 0.5, y + 0.5)
                except ValueError:
                    v = 0.
                out.append(float("%.9g" % v))
    return out


def main(argv):
    out_path = argv[1]
    nuke.addFormat("600 600 0 0 600 600 1 cp367")
    nuke.root()["format"].setValue("cp367")
    expr = nuke.nodes.Expression()
    expr.setInput(0, nuke.nodes.Constant(format="cp367"))
    crop = nuke.nodes.Crop()
    crop.setInput(0, expr)
    crop["box"].setValue(list(BOX))
    crop["crop"].setValue(True)
    crop["reformat"].setValue(False)
    t = nuke.nodes.Transform()
    out = {"tooltip": t["clamp"].tooltip(),
           "version": nuke.NUKE_VERSION_STRING, "scenes": {}}
    for src, exprs in SOURCES.items():
        for i, e in enumerate(exprs):
            expr["expr%d" % i].setValue(e)
        box = src == "box"
        t.setInput(0, crop if box else expr)
        cx, cy = (250., 300.) if box else (300., 300.)
        for f in (("Lanczos6",) if box else FILTERS):
            for xf in (("rot30", "tr0.3") if box else XFORMS):
                for clamp in (False, True):
                    name = "%s_%s_%s_%s" % (src, f, xf,
                                            "clamp" if clamp else "noclamp")
                    out["scenes"][name] = scene(t, src, f, xf, clamp,
                                                (cx, cy), 1.)
                    print("DONE", name)
                    sys.stdout.flush()
    for i, e in enumerate(SOURCES["neg"]):
        expr["expr%d" % i].setValue(e)
    tm = nuke.nodes.TransformMasked()
    tm.setInput(0, expr)
    for clamp in (False, True):
        name = "neg_Lanczos6_rot30_%s_mix0.5" % ("clamp" if clamp
                                                 else "noclamp")
        out["scenes"][name] = scene(tm, "neg", "Lanczos6", "rot30", clamp,
                                    (300., 300.), 0.5)
        print("DONE", name)
        sys.stdout.flush()
    with open(out_path, "w") as stream:
        json.dump(out, stream)


if __name__ == "__main__":
    main(sys.argv)
