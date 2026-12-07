"""Records the reference host's Extend Edges parity scenes.

They make tests/cmake/functional/transform3x3_extend_parity.h, written by
extend_parity_header.py. Run with the reference host's Python, headless
(Nuke: nuke -t extend_parity_probe.py GROUP OUT.json), once per GROUP:
par1 (the 100 x 100 source at PAR 1, with the CornerPin2D scenes), par2,
par0.5, w1 (a 1 x 100 source), w3 (a 3 x 3 source) and step (the step
source, for Clamp); a group creates few nodes, under the non-commercial
mode's limit.

Each scene is a Transform (TransformMasked for Mix, CornerPin2D for pins) of
a ramp source whose red and green are the source position (x + 0.5,
y + 0.5) and whose alpha is 1, with Black Outside off unless said, sampled
at every pixel centre of its output bbox (a CornerPin2D's within
[-30, 140]^2): red, green, alpha. In the step group the source is a step
instead: red is 1 right of the source's centre and green above it, else 0,
so that Lanczos6 rings at the step (by about 10% of it) and Clamp shows.
"""
import json
import sys

import nuke

O = 200  # the source is at [O, O + w] x [O, O + h] of a 600 x 600 format
FILTERS = ["impulse", "linear", "cubic", "Keys", "Simon", "Rifman",
           "Mitchell", "Parzen", "notch", "Lanczos4", "Lanczos6", "sinc4"]
PINS = {
    "horizon": ((23., 98.), (65., 57.), (88., 23.), (33., 25.)),
    "cornerpin": ((10., 5.), (90., 20.), (70., 80.), (25., 95.)),
    "far": ((0., 0.), (100., 40.), (70., 100.), (40., 45.)),
}


def scenes(group):
    """The scenes: (name, node, filter, rotate, (sx, sy), pins, knobs)."""
    out = []

    def add(name, f, a=30., sc=(1., 1.), node="Transform", pins=None,
            knobs=None):
        out.append((name, node, f, a, sc, pins, knobs or {}))

    if group == "par1":
        for f in FILTERS:
            for a in (10., 30., 45., 75.):
                for k in (0.4, 1., 2.):
                    add("%s_%g_%g" % (f, a, k), f, a, (k, k))
        for f in ("impulse", "cubic", "Keys", "Lanczos4", "Lanczos6"):
            for a in (10., 30., 45., 75.):
                add("%s_%g_0.2" % (f, a), f, a, (0.2, 0.2))
        for f in ("impulse", "cubic", "Lanczos6"):
            for a in (-20., 120.):
                for k in (1., 0.4):
                    add("%s_%g_%g" % (f, a, k), f, a, (k, k))
        add("cubic_aniso_30", "cubic", sc=(2., 1.))
        add("cubic_flip_30", "cubic", sc=(-1., 1.))
        add("Lanczos6_flip_30", "Lanczos6", sc=(-1., 1.))
        add("cubic_blackoutside_30", "cubic", knobs={"black_outside": True})
        add("cubic_mix0.5_30", "cubic", node="TransformMasked",
            knobs={"mix": 0.5})
        for name, to in PINS.items():
            for f in ("impulse", "cubic", "Lanczos6"):
                add("%s_%s" % (name, f), f, 0., node="CornerPin2D", pins=to)
    elif group == "par2":
        add("cubic_par2_30", "cubic")
        add("Lanczos6_par2_30", "Lanczos6")
    elif group == "par0.5":
        add("cubic_par0.5_30", "cubic")
    elif group == "w1":
        add("cubic_1px_30", "cubic")
        add("Lanczos6_1px_30", "Lanczos6")
    elif group == "w3":
        add("cubic_3px_30", "cubic")
        add("Lanczos6_3px_30", "Lanczos6")
    elif group == "step":
        add("Lanczos6_step_30", "Lanczos6")
        add("Lanczos6_step_clamp_30", "Lanczos6", knobs={"clamp": True})
    return out


def grid(node):
    """Red, green and alpha at every pixel centre of node's bbox."""
    b = node.bbox()
    x1, y1 = int(b.x()), int(b.y())
    x2, y2 = int(b.x() + b.w()), int(b.y() + b.h())
    r, g, a = [], [], []
    for y in range(y1, y2):
        for x in range(x1, x2):
            for ch, v in (("rgba.red", r), ("rgba.green", g),
                          ("rgba.alpha", a)):
                v.append(round(nuke.sample(node, ch, x + 0.5, y + 0.5), 3))
    return {"bbox": [x1 - O, y1 - O, x2 - O, y2 - O], "r": r, "g": g, "a": a}


def main(argv):
    group, out_path = argv[1], argv[2]
    par = {"par2": 2., "par0.5": 0.5}.get(group, 1.)
    w, h = {"w1": (1, 100), "w3": (3, 3)}.get(group, (100, 100))
    source_kind = "step" if group == "step" else "ramp"
    fmt = "xe359p%g" % par
    nuke.addFormat("600 600 0 0 600 600 %g %s" % (par, fmt))
    nuke.root()["format"].setValue(fmt)
    constant = nuke.nodes.Constant(format=fmt)
    ramp = nuke.nodes.Expression()
    ramp.setInput(0, constant)
    if source_kind == "step":
        exprs = ("x>=%d" % (O + w // 2), "y>=%d" % (O + h // 2))
    else:
        exprs = ("x+0.5-%d" % O, "y+0.5-%d" % O)
    for i, e in enumerate(exprs + ("0", "1")):
        ramp["expr%d" % i].setValue(e)
    source = nuke.nodes.Crop()
    source.setInput(0, ramp)
    source["box"].setValue([O, O, O + w, O + h])
    source["crop"].setValue(False)
    source["reformat"].setValue(False)
    nodes = {}
    out = {}
    for name, kind, f, a, sc, pins, knobs in scenes(group):
        if kind not in nodes:
            nodes[kind] = getattr(nuke.nodes, kind)()
            nodes[kind].setInput(0, source)
        t = nodes[kind]
        t["black_outside"].setValue(bool(knobs.get("black_outside", False)))
        t["filter"].setValue(f)
        assert t["filter"].value() == f, (f, t["filter"].value())
        if kind == "CornerPin2D":
            for i in range(4):
                t["from%d" % (i + 1)].setValue(
                    [O + (0., w, w, 0.)[i], O + (0., 0., h, h)[i]])
                t["to%d" % (i + 1)].setValue([O + pins[i][0], O + pins[i][1]])
            # its bbox is unbounded near the horizon: sampled within
            # [-30, 140]^2 of the source's coordinates
            if "Crop" not in nodes:
                nodes["Crop"] = nuke.nodes.Crop()
                nodes["Crop"]["box"].setValue([O - 30, O - 30, O + 140,
                                               O + 140])
                nodes["Crop"]["crop"].setValue(False)
                nodes["Crop"]["reformat"].setValue(False)
            nodes["Crop"].setInput(0, t)
            t = nodes["Crop"]
        else:
            t["clamp"].setValue(bool(knobs.get("clamp", False)))
            if "mix" in t.knobs():
                t["mix"].setValue(knobs.get("mix", 1.))
            t["center"].setValue([O + w / 2., O + h / 2.])
            t["rotate"].setValue(a)
            t["scale"].setValue(list(sc))
        out[name] = dict(grid(t), filter=f, rot=a, scale=list(sc), par=par,
                         w=w, h=h, pins=pins, extra=knobs,
                         source=source_kind)
        print("DONE", name, out[name]["bbox"])
        sys.stdout.flush()
    with open(out_path, "w") as stream:
        json.dump(out, stream)


if __name__ == "__main__":
    main(sys.argv)
