#!/usr/bin/env python3
# ***** BEGIN LICENSE BLOCK *****
# This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
# (C) 2018-2026 The Natron developers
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

This is the reference-host side of a node-by-node parity comparison, for any
host under test. For every node on the rendered path, the reference host writes
the node's output for each frame as a 32-bit float, linear (no colour
conversion) OpenEXR file cropped to the project format,
WORK/out/ref_<node>.<frame>.exr (removed first, so that a failed probe leaves
no image of an earlier run; a probe whose first image has the pixels of the
previous probe's last one is probed again alone, see reprobe_stale()); the
host under test writes
WORK/out/<test>_<node>.<frame>.exr the same way (with that host's own tools).
The images are then compared per node and per frame (mean and
max absolute difference per channel, with idiff for the nodes of --idiff-nodes).
The mapping table of the script (--mapping, as nk.mapping_table() writes it) is
copied to WORK/MAPPING.md with the measured differences in its last column, and
--mapping is left as it is.

The reference host runs through refhost.py ($REFHOST_RUN, called as
`$REFHOST_RUN SCRIPT.py LOG` with the timeout in $REFHOST_TIMEOUT). This module
writes the loader script that it runs. Each probe Write is preceded by a Crop to
the project format. With --non-commercial (the free edition, which limits every
output to 1920x1080, opens only its own .nknc format and gives Python 10 nodes
per session), the loader pastes the .nk and the probes as text, and the bake
step also saves the .nknc; otherwise it opens the .nk and makes the probes in
Python.

The Roto shapes of --roto are made through the reference's Python roto API. The
JSON maps a Roto node's name to its shapes, each {name, cps, fps, params}: cps
and fps are the control and feather points, each a dict of X, Y, Left_X,
Left_Y, Right_X and Right_Y in pixels (y up, the tangents absolute), a number
or a list of [time, value] keys (linear); params has color (three dims),
opacity, feather (the feather distance in pixels) and featherFallOff, each
{'dims': [{'v': value}, ...]}.

The large inputs of --tiles are cut by make_tiles.py, and the OCIO configuration
(--ocio) is copied by ref_ocio.py, both next to this file, as is
TiledRead.gizmo. The script's @PROJECT_DIR@ paths name --project-dir.

The steps raise RefhostError when a reference run or a check fails; main()
reports it and exits with status 1, as it does when a reference run, or idiff,
fails during the ref and cmp steps.

Usage, once the host under test has written its images:
  refhost_diff.py --project-dir DIR --nk REFERENCE.nk --roto ROTO.json
                  --tiles TILES.json --ocio CONFIG --work /tmp/DIR
                  [--test PREFIX] [--frames 1-9] [--steps ref,cmp]
"""

import argparse
import json
import math
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_tiles  # pylint: disable=wrong-import-position
import ref_ocio  # pylint: disable=wrong-import-position
import refhost  # pylint: disable=wrong-import-position


def read_text(path):
    """The text of a UTF-8 file."""
    with open(path, encoding='utf-8') as f:
        return f.read()


def read_json(path):
    """The contents of a JSON file."""
    with open(path, encoding='utf-8') as f:
        return json.load(f)


def write_text(path, text):
    """Writes a UTF-8 file through a temporary file, so it is never cut."""
    tmp = path + '.tmp'
    with open(tmp, 'w', encoding='utf-8') as f:
        f.write(text)
    os.replace(tmp, path)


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
            if depth == 0 and cls != 'Root':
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
            cls, pos = m.group(1), {}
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
    """The top-level nodes of the script that render (not NOT_RENDERED)."""
    classes = node_classes(nk_text)
    return [n for n, c in classes.items() if not c.startswith(NOT_RENDERED)]


# The reference-side script: its settings are one Python literal (repr), then
# the code (no str.format).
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
    with open(path, encoding='utf-8') as f:
        text = f.read()
    text = text.replace('@PROJECT_DIR@', PROJECT_DIR).replace(
        '@TILES_DIR@', TILES_DIR
    )
    text = apply_root(text)
    tmp = OUTDIR + '/loaded.nk'
    with open(tmp, 'w', encoding='utf-8') as f:
        f.write(text)
    nuke.nodePaste(tmp)
    # the Roto shapes that the script does not contain yet
    with open(ROTO, encoding='utf-8') as f:
        rotos = json.load(f)
    for name, items in rotos.items():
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
        with open(tmp, 'w', encoding='utf-8') as f:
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


def tcl_quote(text):
    """A path in double quotes, with the characters TCL interprets escaped."""
    return '"%s"' % re.sub(r'[\\"$\[\]]', r'\\\g<0>', text)


def probe_text(name):
    # the probe Crop and Write go to the right of their node; the Crop gives the
    # image the project format, which the node's format may not be (below a
    # TiledRead, the last tile's)
    x, y = POSITIONS.get(name, (0, 0))
    return (
        'push %s\nCrop {\n box {0 0 %d %d}\n crop false\n reformat true\n name'
        ' probecrop_%s\n xpos %d\n ypos %d\n}\nWrite {\n file'
        ' %s\n file_type exr\n datatype "32 bit float"\n raw'
        ' true\n channels rgba\n name probe_%s\n xpos %d\n ypos %d\n}\n'
        % (
            name,
            WIDTH,
            HEIGHT,
            name,
            x + 100,
            y,
            tcl_quote('%s/ref_%s.####.exr' % (OUTDIR, name)),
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
        with open(ROTO, encoding='utf-8') as f:
            rotos = json.load(f)
        for name in rotos:
            s = nuke.toNode(name)['curves'].toScript()
            curves[name] = s[s.index('{') :]
        with open(OUTDIR + '/curves.json', 'w', encoding='utf-8') as f:
            json.dump(curves, f)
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
        raise refhost.RefhostError('the OCIO configuration: %s' % e) from e


def cut_tiles(args):
    """Cuts the inputs too large for the reference host into tiles.

    The tiles go into the work directory.

    The tiles are exact copies, cut by make_tiles.py; the loader points the
    TiledRead nodes at them.
    """
    tiles_dir = os.path.join(args.work, 'tiles')
    oiiotool = make_tiles.find_oiiotool()
    for entry in read_json(args.tiles):
        try:
            make_tiles.make_tiles(
                os.path.join(args.project_dir, entry['file']),
                tiles_dir,
                entry.get('frames'),
                name=entry['node'],
                oiiotool=oiiotool,
            )
        except (OSError, ValueError) as e:
            raise refhost.RefhostError(
                'the tiles of %s: %s' % (entry['node'], e)
            ) from e
    return tiles_dir


def prepared_inputs(args):
    """(tiles directory, OCIO copy) of the work directory, made once per run."""
    key = (args.work, args.tiles, args.ocio)
    if _PREPARED.get('key') != key:
        _PREPARED.update(
            key=key, inputs=(cut_tiles(args), ref_ocio_config(args))
        )
    return _PREPARED['inputs']


_PREPARED = {}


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


def remove_probe_images(outdir, nodes, frames):
    """Removes the reference images of the nodes and frames that will be probed.

    The images are outdir/ref_<node>.<frame>.exr, as the probe Writes name
    them.
    """
    for name in nodes:
        for fr in frames:
            path = '%s/ref_%s.%04d.exr' % (outdir, name, fr)
            if os.path.exists(path):
                os.remove(path)


def run_loader(args, mode, nodes, frames, log, check_nodes=None):
    """Writes the reference-side script for one mode and runs it.

    check_nodes: the Reads to check after loading (default all, and the
    viewers); a list checks only those.
    """
    outdir = os.path.join(args.work, 'out')
    os.makedirs(outdir, exist_ok=True)
    text = read_text(args.nk)
    tiles_dir, ocio_config = prepared_inputs(args)
    cfg = {
        'PROJECT_DIR': args.project_dir,
        'NK': os.path.realpath(args.nk),
        'GIZMO_DIR': os.path.dirname(os.path.abspath(__file__)),
        'NKNC': os.path.realpath(args.nknc) if args.nknc else None,
        'ROTO': args.roto,
        'TILES_DIR': tiles_dir,
        'TILED': [n for n, c in node_classes(text).items() if c == 'TiledRead'],
        'OCIO_CONFIG': ocio_config,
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
    # a probe that fails must leave no image of an earlier run to compare
    if mode in ('probe', 'open'):
        remove_probe_images(outdir, nodes, frames)
    loader = os.path.join(args.work, 'ref_%s.py' % mode)
    write_text(loader, LOADER_HEAD % repr(cfg) + LOADER)
    env = dict(os.environ)
    env['OCIO'] = cfg['OCIO_CONFIG']
    rc = refhost.run(loader, os.path.join(args.work, log), args.timeout, env)
    print('reference %s exit %d' % (mode, rc))
    return rc


def run_checked(args, mode, nodes, frames, log, check_nodes=None):
    """run_loader(), raising RefhostError when the reference run fails."""
    rc = run_loader(args, mode, nodes, frames, log, check_nodes)
    if rc != 0:
        raise refhost.RefhostError(
            'the reference %s run failed (exit %d), see %s'
            % (mode, rc, os.path.join(args.work, log))
        )


def run_ref(args, nodes, frames):
    """Renders the probes from the script a user opens.

    That is the .nk, or in the non-commercial edition the .nknc. Before --steps
    bake (no .nknc, or Roto shapes missing from the .nk), the .nk is pasted and
    the shapes added from --roto. Returns the reference run's exit status.
    """
    text = read_text(args.nk)
    baked = set(baked_rotos(text)) >= set(read_json(args.roto))
    if args.non_commercial:
        ready = bool(args.nknc and os.path.exists(args.nknc))
    else:
        ready = baked
    mode = 'open' if ready else 'probe'
    rc = run_loader(args, mode, nodes, frames, 'ref.log')
    retries = reprobe_stale(args, mode, nodes, frames)
    write_text(
        os.path.join(args.work, 'retries.json'), json.dumps(retries, indent=1)
    )
    return rc


def same_pixels(path_a, path_b, width, height):
    """Whether two EXR files exist and have the same pixels, NaN included."""
    import numpy as np

    a, b = load(path_a, width, height), load(path_b, width, height)
    return (
        a is not None
        and b is not None
        and a[1] == b[1]
        and np.array_equal(a[0], b[0], equal_nan=True)
    )


def reprobe_stale(args, mode, nodes, frames):
    """Probes again, alone, the nodes whose first frame may be stale.

    In a batched run, the reference host sometimes writes the image of the
    previous probe's last frame as a probe's first frame (an intermittent
    defect: the same run renders it correctly other times). A probe whose first
    image has the same pixels as the previous probe's last image is probed
    again, alone, on that frame; its new image is kept, even when it is the
    same (two nodes can legitimately give the same image).

    Args:
        args: the parsed options.
        mode: the batched run's loader mode.
        nodes: the probed nodes, in the batch's order.
        frames: their frames.

    Returns:
        {node: {'previous': node, 'frame': frame, 'alone': 'same', 'differs'
        or 'missing'}}, for the nodes probed again.
    """
    outdir = os.path.join(args.work, 'out')

    def path(name, fr):
        return '%s/ref_%s.%04d.exr' % (outdir, name, fr)

    first, last = frames[0], frames[-1]
    stale = [
        (prev, name)
        for prev, name in zip(nodes, nodes[1:])
        if same_pixels(
            path(name, first), path(prev, last), args.width, args.height
        )
    ]
    retries = {}
    for prev, name in stale:
        run_loader(args, mode, [name], [first], 'ref_retry_%s.log' % name)
        if not os.path.exists(path(name, first)):
            alone = 'missing'
        elif same_pixels(
            path(name, first), path(prev, last), args.width, args.height
        ):
            alone = 'same'
        else:
            alone = 'differs'
        retries[name] = {'previous': prev, 'frame': first, 'alone': alone}
        print(
            'RETRY %s: frame %d had the pixels of %s frame %d; probed alone: %s'
            % (name, first, prev, last, alone)
        )
    return retries


def checks(log):
    """The CHECK record that the loader printed into log, or None."""
    with open(log, encoding='utf-8', errors='replace') as f:
        for line in f:
            if line.startswith('CHECK '):
                return json.loads(line[6:])
    return None


def bake_curves(text, curves, path='the script'):
    """The .nk text with the Roto curves of the bake written into its Rotos.

    Args:
        text: the .nk text.
        curves: {Roto name: the text of its curves knob}.
        path: the script's name, for the errors.

    Raises:
        RefhostError: a Roto of curves is not in the text.
    """
    for name, body in curves.items():
        blocks = {n: (a, b) for n, a, b in roto_blocks(text)}
        if name not in blocks:
            raise refhost.RefhostError('no Roto %s in %s' % (name, path))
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
    return text


def bake(args, frames):
    """Writes the Roto shapes into the .nk, then opens it and checks it.

    The shapes are made through the reference's Python roto API from the shapes
    of --roto, and their curves are written into the Roto nodes of the .nk, so
    the .nk holds the whole comp. With --non-commercial, the .nknc is the same
    script saved by the non-commercial edition, which only opens its own format:
    it is saved from the pasted .nk, then opened as a user would, and both are
    checked.
    """
    run_checked(args, 'bake', [], frames, 'bake.log')
    curves = read_json(os.path.join(args.work, 'out', 'curves.json'))
    text = bake_curves(read_text(args.nk), curves, args.nk)
    write_text(args.nk, text)
    saved = None
    if args.non_commercial:
        if not args.nknc:
            raise refhost.RefhostError('--non-commercial --steps bake needs --nknc')
        run_checked(args, 'save', [], frames, 'save.log')
        saved = checks(os.path.join(args.work, 'save.log'))
        print('loaded .nk: %s' % json.dumps(saved))
    run_checked(args, 'open', [], frames, 'open.log')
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
        run_checked(args, 'open', [], frames, log, check_nodes=left)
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
        raise refhost.RefhostError(
            'the opened script fails its checks: %s' % ', '.join(bad)
        )
    return saved, opened


def load(path, width, height):
    """An EXR as a y-up float array (height, width, 4) over the project format.

    Both hosts write y-down EXR files whose display window is a format (the host
    under test: the project format; the reference host: the node's format), with
    the data window flipped against it: row r of the file is y = full_y +
    full_height - 1 - r in y-up coordinates, and x is counted from full_x.
    Pixels outside the data window are 0. Returns None when the file does not
    exist.

    Raises:
        RefhostError: the file can't be read.
    """
    import numpy as np
    import OpenImageIO as oiio

    if not os.path.exists(path):
        return None
    buf = oiio.ImageBuf(path)
    pixels = buf.get_pixels(oiio.FLOAT)
    if buf.has_error or pixels is None:
        raise refhost.RefhostError('%s: %s' % (path, buf.geterror()))
    spec = buf.spec()
    data = np.asarray(pixels).reshape(spec.height, spec.width, -1)
    names = list(spec.channelnames)
    arr = np.zeros((height, width, 4), np.float32)
    top = spec.full_y + spec.full_height - 1
    for r in range(spec.height):
        y_up = top - (spec.y + r)
        if not 0 <= y_up < height:
            continue
        dx = spec.x - spec.full_x
        x0, x1 = max(0, dx), min(width, dx + spec.width)
        if x0 >= x1:
            continue
        row = data[r, x0 - dx : x1 - dx]
        for i, c in enumerate(('R', 'G', 'B', 'A')):
            if c in names:
                arr[y_up, x0:x1, i] = row[:, names.index(c)]
    return arr, 'A' in names


def diff_row(fr, test, a, b):
    """The comparison of one frame of two images (load()'s results).

    The differences are those of the pixels finite in both images. A pixel
    whose channel is not finite in one image, or a different non-finite value
    in each (NaN in both is equal), is a non-finite mismatch, counted per
    channel and left out of the differences.
    """
    import numpy as np

    (na, alpha_a), (rb, alpha_b) = a, b
    na, rb = na.astype(np.float64), rb.astype(np.float64)
    fa, fb = np.isfinite(na), np.isfinite(rb)
    both = fa & fb
    same = (~fa & ~fb) & ((np.isnan(na) & np.isnan(rb)) | (na == rb))
    d = np.abs(np.where(both, na, 0) - np.where(both, rb, 0))
    means = [np.where(fa, na, 0)[..., c].mean() for c in range(4)]
    return {
        'frame': fr,
        'mean': [float(d[..., c].mean()) for c in range(4)],
        'max': [float(d[..., c].max()) for c in range(4)],
        'nonfinite': [int((~both & ~same)[..., c].sum()) for c in range(4)],
        'alpha': [alpha_a, alpha_b],
        test + '_mean': [float(m) for m in means],
    }


def missing_frames(rows):
    """The frames of a node's rows that one of the images is missing."""
    return [r['frame'] for r in rows if 'missing' in r]


def compare(args, nodes, frames, test='test'):
    """Compares both hosts' images of the nodes, frame by frame.

    The host under test's images are WORK/out/<test>_<node>.<frame>.exr, the
    reference host's WORK/out/ref_<node>.<frame>.exr. Writes compare.json and
    summary.txt, writes WORK/MAPPING.md from --mapping and runs idiff on
    --idiff-nodes.

    Returns:
        The number of idiff runs that failed (a tool error, not a difference).
    """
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
            rows.append(diff_row(fr, test, a, b))
        results[name] = rows
    with open(
        os.path.join(args.work, 'compare.json'), 'w', encoding='utf-8'
    ) as f:
        json.dump(results, f, indent=1)
    lines = summary_lines(results, nodes)
    write_text(os.path.join(args.work, 'summary.txt'), '\n'.join(lines) + '\n')
    print('\n'.join(lines))
    if args.mapping:
        fill_mapping(args, results)
    if args.idiff_nodes:
        return run_idiff(
            args,
            [n for n in args.idiff_nodes.split(',') if n in nodes],
            frames,
            test,
        )
    return 0


def summary_lines(results, nodes):
    """The lines of summary.txt: per node, the worst over frames and channels.

    The worst mean and the worst max (RGB, then A), the non-finite mismatches
    and the missing frames; the READMEs give the RGB means averaged over the
    channels.
    """
    lines = [
        '# worst over the frames and the channels: rgb mean, rgb max | a mean,'
        ' a max'
    ]
    for name in nodes:
        rows = [r for r in results[name] if 'mean' in r]
        if not rows:
            lines.append('%-22s missing %s' % (name, results[name][:1]))
            continue
        w = worst(results[name])
        lines.append(
            '%-22s rgb mean %.2e max %.2e | a mean %.2e max %.2e | alpha %s'
            % ((name,) + w[:4] + (rows[0]['alpha'],))
            + extra_note(w[4], missing_frames(results[name]))
        )
    return lines


def extra_note(nonfinite, missing):
    """The note on non-finite mismatches and missing frames, or ''."""
    notes = []
    if nonfinite:
        notes.append('%d non-finite mismatches' % nonfinite)
    if missing:
        notes.append(
            'frame%s %s missing'
            % ('s' if len(missing) > 1 else '', ', '.join(map(str, missing)))
        )
    return ' (%s)' % '; '.join(notes) if notes else ''


def retry_note(retry):
    """The note on a node probed again alone (see reprobe_stale()), or ''."""
    if not retry:
        return ''
    return (
        ' (frame %d probed again alone: the batch gave the pixels of %s; '
        'alone, %s)' % (retry['frame'], retry['previous'], {
            'same': 'the same image, kept',
            'differs': 'another image, kept',
            'missing': 'no image',
        }[retry['alone']])
    )


def worst(rows):
    """Worst mean and max over the frames, RGB and alpha, and the mismatches.

    Returns:
        (RGB mean, RGB max, A mean, A max, non-finite mismatches), or None
        when no frame was compared.
    """
    rows = [r for r in rows if 'mean' in r]
    if not rows:
        return None

    def top(values):
        # NaN-safe: a NaN difference is the worst
        values = list(values)
        return math.nan if any(math.isnan(v) for v in values) else max(values)

    return (
        top(v for r in rows for v in r['mean'][:3]),
        top(v for r in rows for v in r['max'][:3]),
        top(r['mean'][3] for r in rows),
        top(r['max'][3] for r in rows),
        sum(sum(r.get('nonfinite', ())) for r in rows),
    )


def fill_mapping(args, results):
    """Writes WORK/MAPPING.md: --mapping with the measured differences.

    The last cell of each row whose first cell is a compared node gets the
    worst differences (see worst()), with the non-finite mismatches and the
    missing frames.
    """
    path = os.path.join(args.work, 'retries.json')
    retries = read_json(path) if os.path.exists(path) else {}
    out = []
    with open(args.mapping, encoding='utf-8') as f:
        for line in f:
            cells = line.rstrip('\n').split(' | ')
            name = cells[0].lstrip('| ').strip()
            if line.startswith('| ') and name in results and len(cells) > 2:
                w = worst(results[name])
                cells[-1] = (
                    'not compared'
                    if w is None
                    else 'RGB %.1e / %.1e, A %.1e / %.1e' % w[:4]
                    + extra_note(w[4], missing_frames(results[name]))
                ) + retry_note(retries.get(name)) + ' |'
                line = ' | '.join(cells) + '\n'
            out.append(line)
    write_text(os.path.join(args.work, 'MAPPING.md'), ''.join(out))


def run_idiff(args, nodes, frames, test='test'):
    """Runs idiff on both hosts' images of the given nodes.

    It compares y-up, format-sized copies of the images, and writes
    WORK/idiff.txt.

    Returns:
        The number of idiff runs that failed (exit status above 2: idiff's
        0, 1 and 2 are match, warning and failure, all of them results).
    """
    import numpy as np
    import OpenImageIO as oiio

    outdir = os.path.join(args.work, 'out')
    norm = os.path.join(args.work, 'norm')
    os.makedirs(norm, exist_ok=True)
    lines = []
    errors = 0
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
            try:
                proc = subprocess.run(
                    ['idiff', '-v', '-a', '-fail', '1', '-warn', '1'] + paths,
                    capture_output=True,
                    text=True,
                    timeout=IDIFF_TIMEOUT,
                    check=False,
                )
            except (OSError, subprocess.TimeoutExpired) as e:
                errors += 1
                lines.append('%s frame %d: idiff error %s' % (name, fr, e))
                continue
            if proc.returncode > 2:
                errors += 1
                lines.append(
                    '%s frame %d: idiff error (exit %d) %s'
                    % (name, fr, proc.returncode, proc.stderr.strip())
                )
                continue
            out = proc.stdout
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
    write_text(os.path.join(args.work, 'idiff.txt'), '\n'.join(lines) + '\n')
    print('\n'.join(lines))
    return errors


# the seconds one idiff run may take
IDIFF_TIMEOUT = 300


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
        '--mapping',
        help=(
            'the mapping table (nk.mapping_table()); the cmp step writes it'
            ' with the measured differences as WORK/MAPPING.md'
        ),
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
    ap.add_argument(
        '--timeout',
        type=int,
        default=1800,
        help='seconds per reference-host run',
    )


def probe_list(args):
    """The nodes to probe.

    They are those of the script that render, or the ones of --nodes.
    """
    nodes = probe_names(read_text(args.nk))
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
    try:
        frames = parse_frames(args.frames)
    except ValueError as e:
        sys.exit('--frames %s: %s' % (args.frames, e))
    nodes = probe_list(args)
    steps = args.steps.split(',')
    try:
        sys.exit(1 if run_steps(args, steps, nodes, frames, args.test) else 0)
    except refhost.RefhostError as e:
        sys.exit('refhost_diff.py: %s' % e)


def run_steps(args, steps, nodes, frames, test, render_test=None):
    """Runs the steps of steps in order: bake, the host under test, ref, cmp.

    Args:
        args: the parsed options of add_arguments().
        steps: the step names; render_test runs for the step named test.
        nodes: the nodes to probe; frames: the frames.
        test: the prefix of the host under test's images.
        render_test: the function that renders the host under test's images,
            called as render_test(args, nodes, frames); it returns non-zero on
            a failure.

    Returns:
        The number of failed runs (the host under test, the reference host,
        idiff); bake raises RefhostError instead.
    """
    failed = 0
    if 'bake' in steps:
        bake(args, frames)
    if render_test and test in steps:
        failed += render_test(args, nodes, frames) != 0
    if 'ref' in steps:
        failed += run_ref(args, nodes, frames) != 0
    if 'cmp' in steps:
        failed += compare(args, nodes, frames, test)
    return failed


if __name__ == '__main__':
    main()
