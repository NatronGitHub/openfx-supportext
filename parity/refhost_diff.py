#!/usr/bin/env python3
# ***** BEGIN LICENSE BLOCK *****
# This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
# (C) 2018-2027 The Natron developers
#
# openfx-supportext is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 2 of the License, or
# (at your option) any later version.
#
# openfx-supportext is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with openfx-supportext.  If not, see <http://www.gnu.org/licenses/gpl-2.0.html>
# ***** END LICENSE BLOCK *****
"""Renders a script in the reference host node by node, and compares.

The comparison is with the host under test's images.

The reference-host side of a node-by-node parity comparison, for any host under
test. For every node on the rendered path, the reference host writes the node's
output for each frame as a 32-bit float, linear (no colour conversion) OpenEXR
file cropped to the project format, WORK/out/ref_<node>.<frame>.exr; the host
under test writes WORK/out/<test>_<node>.<frame>.exr the same way (Natron-Tests'
node_diff.py does it for Natron). The images are then compared per node and per
frame (mean and max absolute difference per channel, with idiff for the nodes of
--idiff-nodes), and the mapping table of the script (--mapping) gets the
measured differences.

The reference host runs through a program named by $REFHOST_RUN, called as
`$REFHOST_RUN SCRIPT.py LOG`: it runs SCRIPT.py headless in the reference host's
Python, writes its output to LOG, stops it after $REFHOST_TIMEOUT seconds and
exits with the host's status. This module writes that loader script. Each probe
Write is preceded by a Crop to the project format. With --non-commercial (the
free edition, which limits every output to 1920x1080, opens only its own .nknc
format and gives Python 10 nodes per session), the loader pastes the .nk and the
probes as text, and the bake step also saves the .nknc; otherwise it opens the
.nk and makes the probes in Python. The Roto shapes of --roto (JSON: {node:
[{name, cps, fps, params}]}) are made through the reference's Python roto API.
The large inputs of --tiles are cut by make_tiles.py, and the OCIO configuration
(--ocio) is copied by ref_ocio.py, both next to this file, as is
TiledRead.gizmo.

Usage, once the host under test has written its images:
  refhost_diff.py --project-dir DIR --nk REFERENCE.nk --roto ROTO.json
                  --tiles TILES.json --ocio CONFIG --work /tmp/DIR
                  [--test PREFIX] [--frames 1-9] [--steps ref,cmp]
"""

import argparse
import json
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_tiles  # pylint: disable=wrong-import-position
import ref_ocio  # pylint: disable=wrong-import-position

NOT_RENDERED = ('Viewer', 'Write', 'Tracker', 'BackDrop', 'Backdrop')


def parse_frames(spec):
    """Parses '1-9' or '1,5,9' into a list of ints."""
    frames = []
    for part in spec.split(','):
        if '-' in part:
            a, b = part.split('-')
            frames.extend(range(int(a), int(b) + 1))
        else:
            frames.append(int(part))
    return frames


def node_classes(nk_text):
    """{name: class} for the top-level nodes, in file (topological) order.

    The nodes inside a Group (between its block and end_group) are not
    top-level.
    """
    out = {}
    cls = None
    depth = 0
    for line in nk_text.splitlines():
        if line.strip() == 'end_group':
            depth -= 1
            continue
        m = re.match(r'^\s*([A-Za-z0-9_]+) \{$', line)
        if m:
            cls = m.group(1)
            continue
        m = re.match(r'^\s*name (\S+)$', line)
        if m and cls:
            if depth == 0:
                out[m.group(1)] = cls
            if cls == 'Group':
                depth += 1
            cls = None
    return out


def node_positions(nk_text):
    """{name: (xpos, ypos)} for the top-level nodes that have a position."""
    out, depth, cls, pos = {}, 0, None, {}
    for line in nk_text.splitlines():
        s = line.strip()
        if s == 'end_group':
            depth -= 1
            continue
        m = re.match(r'^\s*([A-Za-z0-9_]+) \{$', line)
        if m:
            cls, pos, name = m.group(1), {}, None
            continue
        m = re.match(r'^\s*(name|xpos|ypos) (\S+)$', line)
        if m and cls:
            pos[m.group(1)] = m.group(2)
            continue
        if s == '}' and cls:
            if depth == 0 and 'xpos' in pos and 'name' in pos:
                out[pos['name']] = (int(pos['xpos']), int(pos['ypos']))
            if cls == 'Group':
                depth += 1
            cls = None
    return out


def probe_names(nk_text):
    classes = node_classes(nk_text)
    return [n for n, c in classes.items() if not c.startswith(NOT_RENDERED)]


# The reference-side script: its settings are one JSON line, then the code (no
# str.format).
LOADER_HEAD = 'CONFIG = %s\n'


LOADER = r'''
import json
import re
import nuke

globals().update(CONFIG)
FORMAT_NAME = 'ProjectFormat'
# the gizmos the scripts use (TiledRead), next to this script: in safe mode the
# reference host ignores its plug-in path variable
nuke.pluginAddPath(GIZMO_DIR)


def setup_root():
    """The defaults of a script without a Root block."""
    root = nuke.root()
    root['colorManagement'].setValue('OCIO')
    root['OCIO_config'].setValue('custom')
    root['customOCIOConfigPath'].setValue(OCIO_CONFIG)
    nuke.addFormat('%d %d 1 %s' % (WIDTH, HEIGHT, FORMAT_NAME))
    root['format'].setValue(FORMAT_NAME)
    root['first_frame'].setValue(FIRST)
    root['last_frame'].setValue(LAST)


def apply_root(text):
    """Applies the script's Root block to the session, and removes it.

    A paste ignores the Root block.
    """
    m = re.search(r'^Root \{\n(.*?)^\}\n', text, re.M | re.S)
    if not m:
        setup_root()
        return text
    for line in m.group(1).splitlines():
        knob, _, value = line.strip().partition(' ')
        if len(value) > 1 and value[0] == value[-1] == '"':
            value = value[
                1:-1
            ]  # one level of quoting, as when the script is read
        if knob and knob != 'inputs':
            nuke.root()[knob].fromScript(value)
    return text[: m.start()] + text[m.end() :]


def load_nk(path):
    """Pastes the .nk as if it were opened.

    The paths relative to it resolve, and the root is set.

    The non-commercial edition opens only its own .nknc format.
    """
    nuke.root()['name'].setValue(path)
    text = (
        open(path)
        .read()
        .replace('@PROJECT_DIR@', PROJECT_DIR)
        .replace('@TILES_DIR@', TILES_DIR)
    )
    text = apply_root(text)
    tmp = OUTDIR + '/loaded.nk'
    with open(tmp, 'w') as f:
        f.write(text)
    nuke.nodePaste(tmp)
    # the Roto shapes that the script does not contain yet
    for name, items in json.load(open(ROTO)).items():
        if name not in BAKED:
            add_roto(name, items)


REACHED = (
    set()
)  # the nodes Python has obtained in this session (the free edition allows 10)


def to_node(name):
    """nuke.toNode, counting the nodes reached."""
    n = nuke.toNode(name)
    if n is not None:
        REACHED.add(name)
    return n


def use_run_inputs():
    """Points the root and the TiledRead nodes at the work directory.

    They read the OCIO copy and the tiles there.

    Returns the texts of the knobs it changes, for restore_inputs().
    """
    saved = {'': nuke.root()['customOCIOConfigPath'].toScript()}
    nuke.root()['customOCIOConfigPath'].setValue(OCIO_CONFIG)
    for name in TILED:
        knob = to_node(name)['file']
        saved[name] = knob.toScript()  # the text, not its Tcl value
        knob.setValue(TILES_DIR + '/' + knob.value().rsplit('/', 1)[-1])
    return saved


def restore_inputs(saved):
    """Gives the root and the TiledRead nodes back their own paths.

    Their own paths are next to the script.
    """
    for name, text in saved.items():
        (
            to_node(name)['file']
            if name
            else nuke.root()['customOCIOConfigPath']
        ).fromScript(text)


def add_probes():
    """Adds one Crop and one float EXR Write per probed node.

    The Crop is to the project format (its box and format).

    In the non-commercial edition, Python reaches 10 nodes per session: the
    probes are pasted.
    """
    if NON_COMMERCIAL:
        tmp = OUTDIR + '/probes.nk'
        with open(tmp, 'w') as f:
            f.write(''.join(probe_text(n) for n in PROBES))
        nuke.nodePaste(tmp)
        return
    for name in PROBES:
        x, y = POSITIONS.get(name, (0, 0))
        crop = nuke.nodes.Crop(
            inputs=[nuke.toNode(name)],
            box='0 0 %d %d' % (WIDTH, HEIGHT),
            crop=False,
            reformat=True,
            name='probecrop_' + name,
            xpos=x + 100,
            ypos=y,
        )
        nuke.nodes.Write(
            inputs=[crop],
            file='%s/ref_%s.####.exr' % (OUTDIR, name),
            file_type='exr',
            datatype='32 bit float',
            raw=True,
            channels='rgba',
            name='probe_' + name,
            xpos=x + 100,
            ypos=y + 30,
        )


def probe_text(name):
    # the probe Crop and Write go to the right of their node; the Crop gives the
    # image the project format, which the node's format may not be (below a
    # TiledRead, the last tile's)
    x, y = POSITIONS.get(name, (0, 0))
    return (
        'push %s\nCrop {\n box {0 0 %d %d}\n crop false\n reformat true\n name'
        ' probecrop_%s\n xpos %d\n ypos %d\n}\nWrite {\n file'
        ' "%s/ref_%s.####.exr"\n file_type exr\n datatype "32 bit float"\n raw'
        ' true\n channels rgba\n name probe_%s\n xpos %d\n ypos %d\n}\n'
        % (
            name,
            WIDTH,
            HEIGHT,
            name,
            x + 100,
            y,
            OUTDIR,
            name,
            name,
            x + 100,
            y + 30,
        )
    )


def check():
    """The checks of a loaded script.

    They check the viewer, the Reads, and a few values on the first frame.

    The non-commercial edition gives Python 10 nodes per session: the viewer and
    its inputs are checked first, then the Reads until the limit. A node that
    can't be obtained is missing while fewer than 10 nodes have been reached,
    and not checked past the limit (the comparison then checks it in another
    session).
    """
    out = {
        'root': [
            nuke.root().name(),
            nuke.root()['format'].value().width(),
            nuke.root()['format'].value().height(),
            nuke.root().firstFrame(),
            nuke.root().lastFrame(),
            nuke.root()['customOCIOConfigPath'].evaluate(),
        ]
    }

    def absent():
        limited = NON_COMMERCIAL and len(REACHED) >= 10
        return (
            'not checked (the 10-node Python limit)' if limited else 'missing'
        )

    for name in VIEWERS:
        v = to_node(name)
        if v is None:
            out[name] = absent()
            continue
        ins = [v.input(i) for i in range(v.inputs())]
        REACHED.update(n.name() for n in ins if n is not None)
        out[name] = (
            [[i, n.name() if n else None] for i, n in enumerate(ins)]
            + [int(v['input_number'].value())]
        )
    for name in CHECK_NODES:
        n = to_node(name)
        if n is None:
            out[name] = absent()
            continue
        ent = {'error': n.hasError()}
        nuke.frame(FIRST_CHECK)
        for attempt in range(2):
            try:
                ent['rgba'] = [
                    nuke.sample(n, 'rgba.' + c, WIDTH / 2.0, HEIGHT / 2.0)
                    for c in ('red', 'green', 'blue', 'alpha')
                ]
                break
            except ValueError as e:
                ent['rgba'] = repr(e)
                # after scriptOpen in terminal mode, sampling a Read group can
                # fail until its Read is reloaded (rendering it works)
                reads = (
                    [n]
                    if n.Class() == 'Read'
                    else nuke.allNodes('Read', group=n)
                )
                REACHED.update(r.fullName() for r in reads)
                for r in reads:
                    r['reload'].execute()
                ent['reloaded'] = True
        out[name] = ent
    out['reached'] = len(REACHED)
    print('CHECK ' + json.dumps(out))


def add_roto(name, items):
    """Adds the Bezier shapes of --roto to the reference Roto of that name.

    Control points are absolute, tangents relative to their point, the feather
    point relative to its control point and the feather tangents relative to the
    feather point. The feather distance is the shape feather (fx, fy) and the
    falloff the shape falloff (ff). Linearly keyed points get a key at every
    frame, so the reference's interpolation does not matter.
    """
    import nuke.rotopaint as rp

    attr = rp.AnimAttributes
    node = nuke.toNode(name)
    curves = node['curves']
    for item in items:
        shape = rp.Shape(curves)
        times = key_times(item)
        for cp, fp in zip(item['cps'], item['fps']):
            p = rp.ShapeControlPoint()
            for t in times:
                cx, cy = value_at(cp['X'], t), value_at(cp['Y'], t)
                fx, fy = value_at(fp['X'], t), value_at(fp['Y'], t)
                p.center.addPositionKey(t, nuke.math.Vector2(cx, cy))
                p.leftTangent.addPositionKey(
                    t,
                    nuke.math.Vector2(
                        value_at(cp['Left_X'], t) - cx,
                        value_at(cp['Left_Y'], t) - cy,
                    ),
                )
                p.rightTangent.addPositionKey(
                    t,
                    nuke.math.Vector2(
                        value_at(cp['Right_X'], t) - cx,
                        value_at(cp['Right_Y'], t) - cy,
                    ),
                )
                p.featherCenter.addPositionKey(
                    t, nuke.math.Vector2(fx - cx, fy - cy)
                )
                p.featherLeftTangent.addPositionKey(
                    t,
                    nuke.math.Vector2(
                        value_at(fp['Left_X'], t) - fx,
                        value_at(fp['Left_Y'], t) - fy,
                    ),
                )
                p.featherRightTangent.addPositionKey(
                    t,
                    nuke.math.Vector2(
                        value_at(fp['Right_X'], t) - fx,
                        value_at(fp['Right_Y'], t) - fy,
                    ),
                )
            shape.append(p)
        prm = item['params']
        col = [float(e['v']) for e in prm['color']['dims']]
        feather = float(prm['feather']['dims'][0]['v'])
        a = shape.getAttributes()
        for key, val in (
            (attr.kRedAttribute, col[0]),
            (attr.kGreenAttribute, col[1]),
            (attr.kBlueAttribute, col[2]),
            (attr.kAlphaAttribute, 1.0),
            (attr.kOpacityAttribute, float(prm['opacity']['dims'][0]['v'])),
            (attr.kFeatherXAttribute, feather),
            (attr.kFeatherYAttribute, feather),
            (
                attr.kFeatherFallOffAttribute,
                float(prm['featherFallOff']['dims'][0]['v']),
            ),
        ):
            a.set(key, val)
        shape.name = item['name']
        curves.rootLayer.append(shape)
    curves.changed()


def key_times(item):
    ts = set()
    for pt in item['cps'] + item['fps']:
        for v in pt.values():
            if isinstance(v, list):
                ts.update(kf[0] for kf in v)
    if len(ts) <= 1:
        return [min(ts) if ts else 0.0]
    lo, hi = int(min(ts)), int(max(ts))
    return [float(t) for t in range(lo, hi + 1)]


def value_at(v, t):
    """A shape coordinate at time t.

    Keys are linear, held outside the key range.
    """
    if not isinstance(v, list):
        return v
    if t <= v[0][0]:
        return v[0][1]
    if t >= v[-1][0]:
        return v[-1][1]
    for a, b in zip(v, v[1:]):
        if a[0] <= t <= b[0]:
            return a[1] + (b[1] - a[1]) * (t - a[0]) / (b[0] - a[0])
    return v[-1][1]


def main():
    if MODE == 'open':
        nuke.scriptOpen(NKNC if NON_COMMERCIAL else NK)
    else:
        load_nk(NK)
        # the script opens on its first frame
        nuke.frame(nuke.root().firstFrame())
    if MODE == 'bake':
        # the curves of every Roto, to write them into the .nk
        curves = {}
        for name in json.load(open(ROTO)):
            s = nuke.toNode(name)['curves'].toScript()
            curves[name] = s[s.index('{') :]
        json.dump(curves, open(OUTDIR + '/curves.json', 'w'))
    saved = use_run_inputs()
    if MODE in ('save', 'open'):
        check()
    if MODE == 'save':
        # the script keeps its own paths (ocio/ and tiles/ next to it)
        restore_inputs(saved)
        nuke.scriptSaveAs(NKNC, overwrite=1)
        print('SAVED ' + nuke.root().name())
    if MODE in ('probe', 'open') and PROBES:
        add_probes()
        for name in PROBES:
            for frame in FRAMES:
                try:
                    nuke.execute('probe_' + name, frame, frame)
                except Exception as e:
                    print('PROBE_ERROR %s %d %r' % (name, frame, e))
    print('LOADER DONE')


main()
'''


def ref_ocio_config(args):
    """Writes the reference host's copy of the OCIO configuration.

    The copy goes into the work directory, made by ref_ocio.py, which refuses
    a missing file and the forms it does not rewrite.

    Returns:
        The path of the copy.
    """
    try:
        return ref_ocio.write_reference_config(
            args.ocio, os.path.join(args.work, 'ocio', 'config.ocio')
        )
    except (OSError, ValueError) as e:
        sys.exit('refhost_diff.py: %s' % e)


def cut_tiles(args):
    """Cuts the inputs too large for the reference host into tiles.

    The tiles go into the work directory.

    The tiles are exact copies, cut by make_tiles.py; the loader points the
    TiledRead nodes at them.
    """
    tiles_dir = os.path.join(args.work, 'tiles')
    oiiotool = make_tiles.find_oiiotool()
    for entry in json.load(open(args.tiles)):
        make_tiles.make_tiles(
            os.path.join(args.project_dir, entry['file']),
            tiles_dir,
            entry.get('frames'),
            name=entry['node'],
            oiiotool=oiiotool,
        )
    return tiles_dir


def read_nodes(nk_text):
    """The top-level nodes that are, or contain, a Read."""
    out, depth, top, cls = [], 0, None, None
    for line in nk_text.splitlines():
        s = line.strip()
        if s == 'end_group':
            depth -= 1
            continue
        m = re.match(r'^\s*([A-Za-z0-9_]+) \{$', line)
        if m:
            cls = m.group(1)
            continue
        m = re.match(r'^\s*name (\S+)$', line)
        if m and cls:
            if depth == 0:
                top = m.group(1)
            if cls in ('Read', 'TiledRead') and top not in out:
                out.append(top)
            if cls == 'Group':
                depth += 1
            cls = None
    return out


def roto_blocks(nk_text):
    """[(name, start, end)] of the Roto blocks.

    Each block is the lines from 'Roto {' to their closing '}'.
    """
    out, lines, start = [], nk_text.splitlines(True), None
    pos = 0
    for line in lines:
        if start is None and re.match(r'^\s*Roto \{$', line.rstrip('\n')):
            start, indent = pos, len(line) - len(line.lstrip())
        elif start is not None and line.rstrip('\n') == ' ' * indent + '}':
            block = nk_text[start : pos + len(line)]
            out.append((
                re.search(r'^\s*name (\S+)$', block, re.M).group(1),
                start,
                pos + len(line),
            ))
            start = None
        pos += len(line)
    return out


def baked_rotos(nk_text):
    """The Roto nodes whose shapes are in the script (a curves knob)."""
    return [
        n
        for n, a, b in roto_blocks(nk_text)
        if re.search(r'^\s*curves \{', nk_text[a:b], re.M)
    ]


def run_loader(args, mode, nodes, frames, log, check_nodes=None):
    """Writes the reference-side script for one mode and runs it.

    check_nodes: the Reads to check after loading (default all, and the
    viewers); a list checks only those.
    """
    outdir = os.path.join(args.work, 'out')
    os.makedirs(outdir, exist_ok=True)
    text = open(args.nk).read()
    cfg = {
        'PROJECT_DIR': args.project_dir,
        'NK': os.path.realpath(args.nk),
        'GIZMO_DIR': os.path.dirname(os.path.abspath(__file__)),
        'NKNC': os.path.realpath(args.nknc) if args.nknc else None,
        'ROTO': args.roto,
        'TILES_DIR': cut_tiles(args),
        'TILED': [n for n, c in node_classes(text).items() if c == 'TiledRead'],
        'OCIO_CONFIG': ref_ocio_config(args),
        'WIDTH': args.width,
        'HEIGHT': args.height,
        'FIRST': frames[0],
        'LAST': frames[-1],
        'FRAMES': frames,
        'PROBES': nodes,
        'OUTDIR': outdir,
        'POSITIONS': node_positions(text),
        'BAKED': baked_rotos(text),
        'MODE': mode,
        'CHECK_NODES': read_nodes(text) if check_nodes is None else check_nodes,
        'VIEWERS': (
            [n for n, c in node_classes(text).items() if c == 'Viewer']
            if check_nodes is None
            else []
        ),
        'FIRST_CHECK': frames[0],
        'NON_COMMERCIAL': args.non_commercial,
    }
    loader = os.path.join(args.work, 'ref_%s.py' % mode)
    with open(loader, 'w') as f:
        f.write(LOADER_HEAD % repr(cfg) + LOADER)
    reference_run = os.environ.get('REFHOST_RUN')
    if not reference_run:
        sys.exit(
            'refhost_diff.py: set REFHOST_RUN to the program that runs a Python'
            ' script in the reference host (see the module docstring)'
        )
    env = dict(os.environ)
    env['REFHOST_TIMEOUT'] = str(args.timeout)
    env['OCIO'] = cfg['OCIO_CONFIG']
    rc = subprocess.call(
        [reference_run, loader, os.path.join(args.work, log)], env=env
    )
    print('reference %s exit %d' % (mode, rc))
    return rc


def run_ref(args, nodes, frames):
    """Renders the probes from the script a user opens.

    That is the .nk, or in the non-commercial edition the .nknc. Before --steps
    bake (no .nknc, or Roto shapes missing from the .nk), the .nk is pasted and
    the shapes added from --roto.
    """
    text = open(args.nk).read()
    baked = set(baked_rotos(text)) >= set(json.load(open(args.roto)))
    if args.non_commercial:
        ready = bool(args.nknc and os.path.exists(args.nknc))
    else:
        ready = baked
    mode = 'open' if ready else 'probe'
    return run_loader(args, mode, nodes, frames, 'ref.log')


def checks(log):
    for line in open(log, errors='replace'):
        if line.startswith('CHECK '):
            return json.loads(line[6:])
    return None


def bake(args, frames):
    """Writes the Roto shapes into the .nk, then opens it and checks it.

    The shapes are made through the reference's Python roto API from the shapes
    of --roto, and their curves are written into the Roto nodes of the .nk, so
    the .nk holds the whole comp. With --non-commercial, the .nknc is the same
    script saved by the non-commercial edition, which only opens its own format:
    it is saved from the pasted .nk, then opened as a user would, and both are
    checked.
    """
    run_loader(args, 'bake', [], frames, 'bake.log')
    curves = json.load(open(os.path.join(args.work, 'out', 'curves.json')))
    text = open(args.nk).read()
    for name, body in curves.items():
        blocks = {n: (a, b) for n, a, b in roto_blocks(text)}
        if name not in blocks:
            sys.exit('no Roto %s in %s' % (name, args.nk))
        a, b = blocks[name]
        block = text[a:b]
        if re.search(r'^\s*curves \{', block, re.M):
            continue  # already in the script
        m = re.search(r'^(\s*)name %s$' % re.escape(name), block, re.M)
        block = (
            block[: m.start()]
            + '%scurves {%s}\n' % (m.group(1), body)
            + block[m.start() :]
        )
        text = text[:a] + block + text[b:]
    with open(args.nk, 'w') as f:
        f.write(text)
    saved = None
    if args.non_commercial:
        if not args.nknc:
            sys.exit('--non-commercial --steps bake needs --nknc')
        run_loader(args, 'save', [], frames, 'save.log')
        saved = checks(os.path.join(args.work, 'save.log'))
        print('loaded .nk: %s' % json.dumps(saved))
    run_loader(args, 'open', [], frames, 'open.log')
    opened = checks(os.path.join(args.work, 'open.log')) or {}
    # past the 10-node limit, the Reads left unchecked are checked in further
    # sessions
    for session in range(2, 20):
        left = [
            n
            for n, v in opened.items()
            if isinstance(v, str) and v.startswith('not checked')
        ]
        if not left:
            break
        log = 'open%d.log' % session
        run_loader(args, 'open', [], frames, log, check_nodes=left)
        more = checks(os.path.join(args.work, log)) or {}
        if all(more.get(n) == opened[n] for n in left):
            break  # no progress
        opened.update({n: more[n] for n in left if n in more})
    print(
        'opened %s: %s'
        % ('.nknc' if args.non_commercial else '.nk', json.dumps(opened))
    )
    bad = [
        n
        for n, v in opened.items()
        if v == 'missing'
        or isinstance(v, str)
        and v.startswith('not checked')
        or isinstance(v, dict)
        and (v.get('error') or isinstance(v.get('rgba'), str))
    ]
    if bad:
        sys.exit('the opened script fails its checks: %s' % ', '.join(bad))
    return saved, opened


def load(path, width, height):
    """An EXR as a y-up float array (height, width, 4) over the project format.

    Both hosts write y-down EXR files whose display window is a format (the host
    under test: the project format; the reference host: the node's format), with
    the data window flipped against it: row r of the file is y = full_y +
    full_height - 1 - r in y-up coordinates. Pixels outside the data window are
    0.
    """
    import numpy as np
    import OpenImageIO as oiio

    if not os.path.exists(path):
        return None
    buf = oiio.ImageBuf(path)
    spec = buf.spec()
    data = np.asarray(buf.get_pixels(oiio.FLOAT)).reshape(
        spec.height, spec.width, -1
    )
    names = list(spec.channelnames)
    arr = np.zeros((height, width, 4), np.float32)
    top = spec.full_y + spec.full_height - 1
    for r in range(spec.height):
        y_up = top - (spec.y + r)
        if not 0 <= y_up < height:
            continue
        x0, x1 = max(0, spec.x), min(width, spec.x + spec.width)
        if x0 >= x1:
            continue
        row = data[r, x0 - spec.x : x1 - spec.x]
        for i, c in enumerate(('R', 'G', 'B', 'A')):
            if c in names:
                arr[y_up, x0:x1, i] = row[:, names.index(c)]
    return arr, 'A' in names


def compare(args, nodes, frames, test='test'):
    """Compares both hosts' images of the nodes, frame by frame.

    The host under test's images are WORK/out/<test>_<node>.<frame>.exr, the
    reference host's WORK/out/ref_<node>.<frame>.exr. Writes compare.json and
    summary.txt, fills --mapping and runs idiff on --idiff-nodes.
    """
    import numpy as np

    outdir = os.path.join(args.work, 'out')
    results = {}
    for name in nodes:
        rows = []
        for fr in frames:
            a = load(
                '%s/%s_%s.%04d.exr' % (outdir, test, name, fr),
                args.width,
                args.height,
            )
            b = load(
                '%s/ref_%s.%04d.exr' % (outdir, name, fr),
                args.width,
                args.height,
            )
            if a is None or b is None:
                rows.append({'frame': fr, 'missing': [a is None, b is None]})
                continue
            (na, alpha_a), (rb, alpha_b) = a, b
            d = np.abs(na - rb)
            row = {
                'frame': fr,
                'mean': [float(d[..., c].mean()) for c in range(4)],
                'max': [float(d[..., c].max()) for c in range(4)],
                'alpha': [alpha_a, alpha_b],
                test + '_mean': [float(na[..., c].mean()) for c in range(4)],
            }
            rows.append(row)
        results[name] = rows
    with open(os.path.join(args.work, 'compare.json'), 'w') as f:
        json.dump(results, f, indent=1)
    # summary: per node, the worst mean and the worst max over the frames and
    # the channels (RGB, then A); the READMEs give the RGB means averaged over
    # the channels
    lines = [
        '# worst over the frames and the channels: rgb mean, rgb max | a mean,'
        ' a max'
    ]
    for name in nodes:
        rows = [r for r in results[name] if 'mean' in r]
        if not rows:
            lines.append('%-22s missing %s' % (name, results[name][:1]))
            continue
        mrgb = max(max(r['mean'][:3]) for r in rows)
        xrgb = max(max(r['max'][:3]) for r in rows)
        ma = max(r['mean'][3] for r in rows)
        xa = max(r['max'][3] for r in rows)
        lines.append(
            '%-22s rgb mean %.2e max %.2e | a mean %.2e max %.2e | alpha %s'
            % (name, mrgb, xrgb, ma, xa, rows[0]['alpha'])
        )
    with open(os.path.join(args.work, 'summary.txt'), 'w') as f:
        f.write('\n'.join(lines) + '\n')
    print('\n'.join(lines))
    if args.mapping:
        fill_mapping(args, results)
    if args.idiff_nodes:
        run_idiff(
            args,
            [n for n in args.idiff_nodes.split(',') if n in nodes],
            frames,
            test,
        )


def worst(rows):
    """Worst mean and max over the frames, RGB and alpha."""
    rows = [r for r in rows if 'mean' in r]
    if not rows:
        return None
    return (
        max(max(r['mean'][:3]) for r in rows),
        max(max(r['max'][:3]) for r in rows),
        max(r['mean'][3] for r in rows),
        max(r['max'][3] for r in rows),
    )


def fill_mapping(args, results):
    """Writes the mapping table with the measured per-node differences.

    The differences go into its last column.
    """
    out = []
    for line in open(args.mapping):
        cells = line.rstrip('\n').split(' | ')
        name = cells[0].lstrip('| ').strip()
        if line.startswith('| ') and name in results and len(cells) > 2:
            w = worst(results[name])
            cells[-1] = (
                'not compared'
                if w is None
                else 'RGB %.1e / %.1e, A %.1e / %.1e' % w
            ) + ' |'
            line = ' | '.join(cells) + '\n'
        out.append(line)
    with open(os.path.join(args.work, 'MAPPING.md'), 'w') as f:
        f.writelines(out)


def run_idiff(args, nodes, frames, test='test'):
    """Runs idiff on both hosts' images of the given nodes.

    It compares y-up, format-sized copies of the images.
    """
    import numpy as np
    import OpenImageIO as oiio

    outdir = os.path.join(args.work, 'out')
    norm = os.path.join(args.work, 'norm')
    os.makedirs(norm, exist_ok=True)
    lines = []
    for name in nodes:
        for fr in frames:
            paths = []
            for host in (test, 'ref'):
                image = load(
                    '%s/%s_%s.%04d.exr' % (outdir, host, name, fr),
                    args.width,
                    args.height,
                )
                if image is None:
                    break
                arr, _ = image
                path = '%s/%s_%s.%04d.exr' % (norm, host, name, fr)
                spec = oiio.ImageSpec(args.width, args.height, 4, 'float')
                buf = oiio.ImageBuf(spec)
                buf.set_pixels(oiio.ROI(), np.ascontiguousarray(arr[::-1]))
                buf.write(path)
                paths.append(path)
            if len(paths) < 2:
                lines.append(
                    '%s frame %d: idiff not run (missing)' % (name, fr)
                )
                continue
            out = subprocess.run(
                ['idiff', '-v', '-a', '-fail', '1', '-warn', '1'] + paths,
                capture_output=True,
                text=True,
            ).stdout
            mean = re.search(r'Mean error = ([0-9.e+-]+)', out)
            mx = re.search(r'Max error  = ([0-9.e+-]+)', out)
            lines.append(
                '%s frame %d: idiff mean %s max %s'
                % (
                    name,
                    fr,
                    mean.group(1) if mean else '?',
                    mx.group(1) if mx else '?',
                )
            )
    with open(os.path.join(args.work, 'idiff.txt'), 'w') as f:
        f.write('\n'.join(lines) + '\n')
    print('\n'.join(lines))


def add_arguments(ap):
    """Adds the options of the reference-host side to the argument parser ap."""
    ap.add_argument(
        '--project-dir',
        required=True,
        help='the directory that the script\'s @PROJECT_DIR@ paths name',
    )
    ap.add_argument('--nk', required=True)
    ap.add_argument(
        '--nknc',
        help=(
            'with --non-commercial: the .nknc saved from the .nk '
            '(--steps bake), rendered when present'
        ),
    )
    ap.add_argument(
        '--non-commercial',
        action='store_true',
        help='the reference host is the free non-commercial edition',
    )
    ap.add_argument('--roto', required=True)
    ap.add_argument('--tiles', required=True)
    ap.add_argument(
        '--mapping', help='mapping table with {diff:Node} placeholders to fill'
    )
    ap.add_argument(
        '--idiff-nodes',
        default='',
        help='nodes to compare with idiff per frame',
    )
    ap.add_argument('--work', required=True)
    ap.add_argument('--frames', default='1-9')
    ap.add_argument('--nodes', default='')
    ap.add_argument('--width', type=int, default=960)
    ap.add_argument('--height', type=int, default=540)
    ap.add_argument('--timeout', type=int, default=1800)


def probe_list(args):
    """The nodes to probe.

    They are those of the script that render, or the ones of --nodes.
    """
    nodes = probe_names(open(args.nk).read())
    if args.nodes:
        keep = args.nodes.split(',')
        nodes = [n for n in nodes if n in keep]
    return nodes


def main():
    """Runs the reference-host steps (bake, ref) and the comparison (cmp)."""
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    add_arguments(ap)
    ap.add_argument(
        '--ocio', required=True, help='the OCIO configuration of both hosts'
    )
    ap.add_argument(
        '--test',
        default='test',
        help='the prefix of the host under test\'s images',
    )
    ap.add_argument('--steps', default='ref,cmp')
    args = ap.parse_args()
    if not os.path.isabs(args.work):
        sys.exit('--work must be an absolute path')
    os.makedirs(args.work, exist_ok=True)
    frames = parse_frames(args.frames)
    nodes = probe_list(args)
    steps = args.steps.split(',')
    if 'bake' in steps:
        bake(args, frames)
    if 'ref' in steps:
        run_ref(args, nodes, frames)
    if 'cmp' in steps:
        compare(args, nodes, frames, args.test)


if __name__ == '__main__':
    main()
