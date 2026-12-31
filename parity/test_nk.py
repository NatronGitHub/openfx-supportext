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
"""Unit checks of nk.py on synthetic nodes: python3 -I parity/test_nk.py.

The context here is the smallest one that nk.py's interface needs: constant
parameter values, given per node, with no host behind them.
"""

import math
import os
import re
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import nk  # pylint: disable=wrong-import-position


class DictCtx:
    """A context of constant parameters: {node: (plug-in ID, params, inputs)}.

    params maps a parameter name to its values, one per dimension, or to
    ('option', label) for a choice; inputs maps an input label to its source.
    masks maps a node to its mask channel, planes (node, input label or None)
    to a plane, which is its own reference layer; par is the pixel aspect
    ratio, which the context applies to canonical_xy().
    """

    def __init__(
        self, nodes, par=1.0, non_commercial=False, masks=None, planes=None
    ):
        self.nodes = nodes
        self.par = par
        self.non_commercial = non_commercial
        self.masks = masks or {}
        self.planes = planes or {}
        self.converters = {}
        self.planes_handled = set()
        self.used = {}
        self.layers = {}
        self.placeholders = []

    def p(self, node, name):
        self.used.setdefault(node, set()).add(name)
        return self.nodes[node][1].get(name)

    def _scale(self, node, name, dim):
        canonical = nk.canonical_xy(self.plugin(node), self.version(node))
        return 1.0 / self.par if dim == 0 and name in canonical else 1.0

    def v(self, node, name, dim=0):
        e = self.p(node, name)
        if e is None or e[0] == 'option':
            return None
        if isinstance(e[dim], (str, bool)):
            return e[dim]
        return e[dim] * self._scale(node, name, dim)

    def opt(self, node, name):
        e = self.p(node, name)
        return e[1] if e and e[0] == 'option' else None

    def animated(self, node, name, dim=0):
        return False

    def value_script(self, node, name, dim=0, scale=1.0, offset=0.0):
        return nk.fmt(self.v(node, name, dim) * scale + offset)

    def scalar(self, node, name, dim=0):
        return self.value_script(node, name, dim)

    def vec(self, node, name, n, scale=1.0):
        vals = [self.value_script(node, name, d, scale) for d in range(n)]
        if len(set(vals)) == 1 and n > 1:
            return vals[0]
        return '{%s}' % ' '.join(vals)

    def process_channels(self, node, default='rgba'):
        return default

    def inputs(self, node):
        return dict(self.nodes[node][2])

    def input_slots(self, node):
        return [
            (i, lab, src)
            for i, (lab, src) in enumerate(self.nodes[node][2].items())
        ]

    def plugin(self, node):
        return self.nodes[node][0]

    def saved_plugin(self, node):
        return self.nodes[node][0]

    def version(self, node):
        return 1

    def curves(self, node, name):
        return None

    def mask(self, node):
        return self.masks.get(node)

    def plane(self, node, label):
        return self.planes.get((node, label))

    def layer(self, plane):
        return 'rgba' if plane is None else plane

    def note(self, node):
        return None

    def one_channel_note(self, plane):
        return None


def assert_refused(test, ctx, node, regex):
    """Checks that nk.convert() makes node a placeholder that says why.

    The converter refuses a value (Refused) with a message matching regex:
    the node becomes a labelled NoOp, and the reason is in its mapping row and
    in ctx.placeholders.
    """
    cls, knobs, _, rows = nk.convert(ctx, node)
    test.assertEqual(cls, 'NoOp')
    test.assertEqual(rows[-1], 'not converted')
    test.assertRegex(rows[0], 'refused it: .*' + regex)
    test.assertRegex(knobs['label'], 'PLACEHOLDER: .* refused')
    test.assertEqual(ctx.placeholders[-1][0], node)
    test.assertRegex(ctx.placeholders[-1][1], 'refused .*' + regex)


TRANSFORM = {
    'translate': [0.0, 0.0],
    'center': [320.0, 240.0],
    'scale': [1.0, 1.0],
    'rotate': [0.0],
    'skewX': [0.0],
    'skewY': [0.0],
    'skewOrder': ('option', 'XY'),
    'filter': ('option', 'cubic'),
    'clamp': [False],
    'invert': [False],
    'motionBlur': [0.0],
    'transformAmount': [1.0],
}


def transform_ctx(par=1.0, **params):
    """A context with one Transform, with the given parameters changed."""
    p = dict(TRANSFORM, **params)
    return DictCtx(
        {'Transform1': ('net.sf.openfx.TransformPlugin', p, {})}, par=par
    )


class TransformTest(unittest.TestCase):

    def test_filters(self):
        # the plug-in's option IDs (ofxsFilter.h) and the reference's names
        expected = {
            'impulse': 'impulse', 'bilinear': 'linear', 'cubic': 'cubic',
            'keys': 'Keys', 'simon': 'Simon', 'rifman': 'Rifman',
            'mitchell': 'Mitchell', 'parzen': 'Parzen', 'notch': 'notch',
            'lanczos4': 'Lanczos4', 'lanczos6': 'Lanczos6', 'sinc4': 'Sinc4',
        }
        for fid, name in expected.items():
            with self.subTest(filter=fid):
                ctx = transform_ctx(filter=('option', fid))
                self.assertEqual(
                    nk.conv_transform(ctx, 'Transform1')[1]['filter'], name)
        with self.assertRaisesRegex(ValueError, 'filter box not converted'):
            nk.conv_transform(transform_ctx(filter=('option', 'box')),
                              'Transform1')

    def test_center_x_in_pixels(self):
        # 320 canonical is 300 pixels at a pixel aspect ratio of 16/15
        knobs = nk.conv_transform(transform_ctx(16 / 15), 'Transform1')[1]
        self.assertEqual(knobs['center'], '{300 240}')

    def test_downscale_table(self):
        # Rows and Rows (compat) read the reference's table: no note on the
        # exact positions of the other options
        for option, noted in (('exact', True), ('rows', False),
                              ('rowsCompat', False)):
            with self.subTest(downscale=option):
                ctx = transform_ctx(scale=[0.7, 0.7],
                                    downscaleFiltering=('option', option))
                rows = nk.conv_transform(ctx, 'Transform1')[3]
                self.assertEqual(
                    any('exact positions' in r for r in rows), noted)

    def test_downscale_options(self):
        # where the transform scales down, only Exact widens the filter as the
        # reference does; a plug-in without the parameter supersamples
        for option in ('exact', 'supersampling', 'feline', 'none', None):
            for scale, invert, down in ((0.5, False, True), (2.0, True, True),
                                        (1.0, False, False),
                                        (2.0, False, False)):
                with self.subTest(downscale=option, scale=scale,
                                  invert=invert):
                    params = dict(scale=[scale, scale], invert=[invert])
                    if option:
                        params['downscaleFiltering'] = ('option', option)
                    ctx = transform_ctx(**params)
                    rows = nk.conv_transform(ctx, 'Transform1')[3]
                    name = option or 'supersampling'
                    if down and name != 'exact':
                        self.assertIn('downscale filtering %s' % name, rows[1])
                        self.assertEqual(
                            rows[-1], 'approximate (downscale filtering %s,'
                            ' which the reference doesn\'t have, scales down)'
                            % name)
                    else:
                        # on the reference's table entries
                        self.assertEqual(rows[-1], 'exact')

    def test_scales_down(self):
        # a scale of 2 scales nothing down, unless it is skewed or animated
        # (an animated rotation included): the values then change
        for change, down in (({}, False), ({'skewX': [0.2]}, True),
                             ({'skewY': [0.2]}, True), ('scale', True),
                             ('rotate', True)):
            with self.subTest(change=change):
                params = dict(scale=[2.0, 2.0])
                if isinstance(change, dict):
                    params.update(change)
                ctx = transform_ctx(**params)
                if isinstance(change, str):
                    ctx.animated = lambda node, name, dim=0, c=change: (
                        name == c)
                self.assertEqual(nk.transform_scales_down(ctx, 'Transform1'),
                                 down)

    def test_border_pixels(self):
        # a sub-pixel translation with black outside: the reference repeats
        # the edge, as Rows (compat) does, not the other options
        for option, noted in (('exact', True), ('rows', True),
                              ('rowsCompat', False)):
            with self.subTest(downscale=option):
                ctx = transform_ctx(translate=[0.5, 0.25],
                                    black_outside=[True],
                                    downscaleFiltering=('option', option))
                rows = nk.conv_transform(ctx, 'Transform1')[3]
                self.assertEqual(
                    any('border pixels' in r for r in rows), noted)

    def test_table_exact_downscale(self):
        # scale 0.5: an offset of 1/64 pixel is half a table entry, off the
        # table
        ctx = transform_ctx(scale=[0.5, 0.5], translate=[0.2421875, 0.0])
        self.assertFalse(nk.table_exact(ctx, 'Transform1'))
        ctx = transform_ctx(scale=[0.5, 0.5])
        self.assertTrue(nk.table_exact(ctx, 'Transform1'))


def curve_keys(curve):
    """The (x, y) keys of a '{curve L x.. y ..}' lookup curve."""
    tokens = curve.strip('{}').split()[2:]
    return [
        (float(tokens[i][1:]), float(tokens[i + 1]))
        for i in range(0, len(tokens), 2)
    ]


class QuantileCurveTest(unittest.TestCase):

    def test_identity(self):
        q = [0.1, 0.3, 0.5, 0.7, 0.9]
        for x, y in curve_keys(nk.quantile_curve(q, q)):
            self.assertAlmostEqual(x, y, places=5)

    def test_monotone(self):
        for ref, senoise in nk.SENOISE_QUANTILES.values():
            keys = curve_keys(nk.quantile_curve(ref, senoise))
            self.assertTrue(
                all(
                    b[0] > a[0] and b[1] >= a[1] for a, b in zip(keys, keys[1:])
                )
            )
            # the end keys continue the end segments
            self.assertLess(keys[0][0], ref[0] - 9)
            self.assertGreater(keys[-1][0], ref[-1] + 9)

    def test_not_increasing_refused(self):
        with self.assertRaises(ValueError):
            nk.quantile_curve([0.1, 0.1, 0.5], [0.2, 0.3, 0.4])


def senoise_ctx(rotate, y_rotate=None, version=1):
    """A context with one fBm SeNoise (10 octaves, gain 0.32) at X/Y Rotate.

    y_rotate defaults to rotate.
    """
    params = {
        'noiseType': ('option', 'fbm'),
        'noiseColored': [False],
        'noiseSize': [9.0, 9.0],
        'noiseZ': [0.0],
        'fbmOctaves': [10],
        'fbmGain': [0.32],
        'fbmLacunarity': [2.0],
        'XRotate': [rotate],
        'YRotate': [rotate if y_rotate is None else y_rotate],
        'transformTranslate': [0.0, 0.0],
        'transformRotate': [0.0],
        'transformScale': [1.0, 1.0],
        'transformCenter': [0.0, 0.0],
    }
    return DefaultsCtx({'SeNoise1': ('net.sf.openfx.SeNoise', params, {})},
                       {'SeNoise1': version}, {})


def senoise_rotation(version, x_rotate, y_rotate):
    """The rotation of SeNoise's noise lattice (rows), as openfx-io SeNoise.cpp.

    Version 1: rotY rotX; version 2: SupportExt's noisePlane(), applied to the
    unit vectors.
    """
    ax, ay = math.radians(x_rotate), math.radians(y_rotate)
    if version < 2:
        sx, cx, sy, cy = math.sin(ax), math.cos(ax), math.sin(ay), math.cos(ay)
        rot_x = ((1, 0, 0), (0, cx, sx), (0, -sx, cx))
        rot_y = ((0, 1, 0), (sy, 0, cy), (cy, 0, -sy))
        return [[sum(rot_y[i][k] * rot_x[k][j] for k in range(3))
                 for j in range(3)] for i in range(3)]
    sy, cy = math.sin(-ay), math.cos(-ay)
    sx, cx = math.sin(-ax), math.cos(-ax)
    cols = []
    for x, y, z in ((1, 0, 0), (0, 1, 0), (0, 0, 1)):
        x1, z1 = cy * x + sy * z, -sy * x + cy * z
        cols.append((x1, cx * y - sx * z1, sx * y + cx * z1))
    return [[cols[j][i] for j in range(3)] for i in range(3)]


class SeNoiseTest(unittest.TestCase):
    """The histogram table is used only at the parameters it was measured at."""

    def classes(self, rotate, y_rotate=None, version=1):
        knobs = nk.conv_senoise(senoise_ctx(rotate, y_rotate, version),
                                'SeNoise1')[1]
        return [cls for _, cls, _, _ in knobs['_g'].nodes]

    def test_plane_normal(self):
        # the image of the z axis by each version's rotation
        for version in (1, 2):
            for xr, yr in ((27, 27), (117, -27), (10, 70)):
                with self.subTest(version=version, rotate=(xr, yr)):
                    rot = senoise_rotation(version, xr, yr)
                    normal = nk.senoise_plane_normal(version, xr, yr)
                    for i in range(3):
                        self.assertAlmostEqual(normal[i], rot[i][2], places=12)

    def test_version_2_rotations_of_the_table(self):
        # version 2's X Rotate 117 and Y Rotate -27 sample version 1's plane of
        # 27 and 27 (the Natron 2.6 upgrade of Natron-Tests' BayMax): the
        # table, with the reference's Noise at its measured rotations
        self.assertEqual(self.classes(117.0, -27.0, 2),
                         ['Noise', 'ColorLookup'])
        knobs = nk.conv_senoise(senoise_ctx(117.0, -27.0, 2), 'SeNoise1')[1]
        noise = knobs['_g'].nodes[0][2]
        self.assertEqual((noise['xrotate'], noise['yrotate']), ('27', '27'))
        # version 2 at 27 and 27 is another plane: the Grade
        self.assertEqual(self.classes(27.0, 27.0, 2), ['Noise', 'Grade'])
        # version 1 at the table's rotations keeps them
        noise = nk.conv_senoise(senoise_ctx(27.0), 'SeNoise1')[1][
            '_g'].nodes[0][2]
        self.assertEqual((noise['xrotate'], noise['yrotate']), ('27', '27'))
        # an animated X or Y Rotate is refused; an animated gain matches no
        # entry
        for name in ('XRotate', 'YRotate', 'fbmGain'):
            with self.subTest(animated=name):
                ctx = senoise_ctx(117.0, -27.0, 2)
                ctx.animated = lambda node, n, dim=0, a=name: n == a
                if name == 'fbmGain':
                    self.assertIsNone(nk.senoise_quantiles_key(
                        ctx, 'SeNoise1', 'fbm'))
                else:
                    assert_refused(self, ctx, 'SeNoise1', name)

    def test_measured_rotation_uses_the_table(self):
        self.assertEqual(self.classes(27.0), ['Noise', 'ColorLookup'])

    def test_other_rotation_keeps_the_grade(self):
        self.assertEqual(self.classes(45.0), ['Noise', 'Grade'])


_TOKEN = re.compile(
    r'\s*(\d+\.?\d*(?:e[-+]?\d+)?|[A-Za-z_]\w*|<=|>=|\|\||&&|.)')


def eval_expr(expr, env):
    """The value of a reference Expression (the subset that nk.py writes).

    Numbers, the names of env, + - * /, comparisons, || and &&, the ternary
    c ? a : b and the functions pow, sqrt, abs, max, min and clamp (to
    [0, 1]); evaluated in double. Both branches of a ternary are evaluated, so
    a division by 0 gives an infinity (or NaN for 0 / 0), as in the reference.
    """
    tokens = [t for t in _TOKEN.findall(expr) if t.strip()]

    def divide(a, b):
        if b:
            return a / b
        if not a:
            return math.nan
        return math.copysign(math.inf, a) * math.copysign(1, b)
    pos = [0]
    funcs = {'pow': math.pow, 'sqrt': math.sqrt, 'abs': abs, 'max': max,
             'min': min, 'clamp': lambda v: min(max(v, 0.0), 1.0)}
    binary = [('||', '&&'), ('<', '<=', '>', '>='), ('+', '-'), ('*', '/')]
    ops = {'||': lambda a, b: a or b, '&&': lambda a, b: a and b,
           '<': lambda a, b: a < b, '<=': lambda a, b: a <= b,
           '>': lambda a, b: a > b, '>=': lambda a, b: a >= b,
           '+': lambda a, b: a + b, '-': lambda a, b: a - b,
           '*': lambda a, b: a * b, '/': divide}

    def peek():
        return tokens[pos[0]] if pos[0] < len(tokens) else None

    def take(expected=None):
        tok = tokens[pos[0]]
        assert expected is None or tok == expected, (tok, expected)
        pos[0] += 1
        return tok

    def ternary():
        cond = level(0)
        if peek() != '?':
            return cond
        take('?')
        a = ternary()
        take(':')
        b = ternary()
        return a if cond else b

    def level(i):
        if i == len(binary):
            return unary()
        v = level(i + 1)
        while peek() in binary[i]:
            op = take()
            v = ops[op](v, level(i + 1))
        return v

    def unary():
        tok = take()
        if tok == '-':
            return -unary()
        if tok == '(':
            v = ternary()
            take(')')
            return v
        if tok in funcs:
            take('(')
            args = [ternary()]
            while peek() == ',':
                take(',')
                args.append(ternary())
            take(')')
            return float(funcs[tok](*args))
        if tok in env:
            return float(env[tok])
        return float(tok)

    v = ternary()
    assert pos[0] == len(tokens), expr
    return v


def expression_pixel(knobs, x, y):
    """The four channels of an Expression node's knobs at the pixel (x, y)."""
    env = {'x': x, 'y': y}
    i = 0
    while 'temp_name%d' % i in knobs:
        env[knobs['temp_name%d' % i]] = eval_expr(
            knobs['temp_expr%d' % i].strip('"'), env)
        i += 1
    return [eval_expr(knobs['expr%d' % c].strip('"'), env) for c in range(4)]


def radial_ctx(version, inputs=None, **params):
    """A context with one Radial of the given version, params changed."""
    _, _, base, _ = DEFAULTS['net.sf.openfx.Radial']
    nodes = {src: ('host.Read', {}, {}) for src in (inputs or {}).values()}
    nodes['R'] = ('net.sf.openfx.Radial', dict(base, **params), inputs or {})
    return DefaultsCtx(nodes, {'R': version}, {})


def radial_v3(x, y, c, r, softness, curve, plinear, c0, c1):
    """openfx-misc Radial.cpp, version 3, no angle, at the pixel (x, y).

    c and r are the centre and radius in pixels (c from toPixelSub, so the
    pixel x is centred on x); softness of at least a pixel.
    """
    d = math.hypot((x - c[0]) / r[0], (y - c[1]) / r[1])
    t = (1 - d) / softness
    w = 0.0 if not t > 0 else 1.0 if t >= 1 else curve(t)
    if plinear:
        w = w * w * w
    return [a * (1 - w) + b * w for a, b in zip(c0, c1)]


def radial_corner(x, y, c, r, softness, curve, plinear, c0, c1):
    """openfx-misc Radial.cpp's corner path, no angle, at the pixel (x, y).

    Before version 3, and in version 3 with a softness narrower than a pixel
    (then softness 0): the falloff at the pixel corner closest to the centre,
    antialiased between it and the farthest one. A coordinate moves to a
    corner only when it is half a pixel from the centre or more.
    """
    closer, farther = [x, y], [x, y]
    for i in range(2):
        if closer[i] <= c[i] - 0.5:
            closer[i] += 0.5
            farther[i] -= 0.5
        elif closer[i] >= c[i] + 0.5:
            closer[i] -= 0.5
            farther[i] += 0.5
    dxc, dyc = [(closer[i] - c[i]) / r[i] for i in range(2)]
    dxf, dyf = [(farther[i] - c[i]) / r[i] for i in range(2)]
    dsq_c, dsq_f = dxc * dxc + dyc * dyc, dxf * dxf + dyf * dyf
    if dxc >= 1 or dyc >= 1 or dsq_c >= 1:
        return list(c0)
    t = 1.0
    if dsq_c > 0 and softness != 0:
        t = (1 - math.sqrt(dsq_c)) / softness
        t = 1.0 if t >= 1 else curve(t)
        if plinear:
            t = t * t * t
    inside = [a * (1 - t) + b * t for a, b in zip(c0, c1)]
    a = 1.0
    if dsq_f > 1:
        a = (1 - math.sqrt(dsq_c)) / (math.sqrt(dsq_f) - math.sqrt(dsq_c))
    return [p * (1 - a) + q * a for p, q in zip(c0, inside)]


class RadialTest(unittest.TestCase):
    """Radial 3 off the reference's smoothstep: an Expression of Radial.cpp."""

    CURVES = {
        'quadratic': lambda t: 2 * t * t if t < 0.5 else 1 - 2 * (1 - t) ** 2,
        'linear': lambda t: t,
        'smooth0': lambda t: t * t * (2 - t),
        'smooth1': lambda t: t * (1 + t * (1 - t)),
        'smooth': lambda t: t * t * (3 - 2 * t),
    }

    def test_smooth_black_is_the_reference_radial(self):
        self.assertEqual(nk.conv_radial(radial_ctx(3), 'R')[0], 'Radial')

    def test_version_3_expression_at_pixel_centres(self):
        c0, c1 = [0.25, 0.0, 0.5, 1.0], [1.0, 0.5, 0.0, 1.0]
        for falloff, plinear, color0 in (
                ('quadratic', False, rgba(0.0)), ('linear', True, rgba(0.0)),
                ('smooth0', False, c0), ('smooth1', False, c0),
                ('smooth', False, c0)):
            with self.subTest(falloff=falloff, plinear=plinear):
                ctx = radial_ctx(
                    3, bottomLeft=[10.0, 20.0], size=[40.0, 30.0],
                    softness=[0.6], plinear=[plinear],
                    falloff=('option', falloff), color0=color0, color1=c1)
                cls, knobs, inmap, rows = nk.convert(ctx, 'R')
                self.assertEqual((cls, inmap), ('GroupBody', {}))
                self.assertIn('at the pixel centres', rows[0])
                self.assertEqual(rows[-1], 'exact up to float rounding')
                (_, ccls, cknobs, _), = [
                    e for e in knobs['_g'].nodes if e[0] == 'color']
                self.assertEqual(ccls, 'Expression')
                for x, y in ((0, 0), (29, 34), (36, 27), (15, 22), (45, 40),
                             (29.5, 34.5)):
                    got = expression_pixel(cknobs, x, y)
                    want = radial_v3(x, y, (29.5, 34.5), (20.0, 15.0), 0.6,
                                     self.CURVES[falloff], plinear, color0, c1)
                    for g, e in zip(got, want):
                        self.assertAlmostEqual(g, e, places=12)

    def test_corner_path(self):
        # version 2, and version 3 with a softness narrower than a pixel
        # (0.01 x 8.5 < 1, drawn as softness 0). At a centre off the pixel
        # grid (13.3, 12.6), the pixels within half a pixel of the centre's
        # row or column keep their own coordinate; at a centre on a pixel
        # corner (an even size at a whole position: 22.5, 19.5), the
        # pixels next to it are exactly half a pixel from it
        c0, c1 = [0.25, 0.0, 0.5, 1.0], [1.0, 0.5, 0.0, 1.0]
        for version, softness, falloff, plinear, shape in (
                (2, 0.3, 'quadratic', False, 'off'),
                (2, 1.0, 'linear', True, 'off'),
                (3, 0.01, 'quadratic', False, 'off'),
                (2, 0.3, 'quadratic', False, 'corner'),
                (3, 0.01, 'quadratic', False, 'corner')):
            bottom_left, size, c, r = {
                'off': ([3.3, 4.6], [21.0, 17.0], (13.3, 12.6), (10.5, 8.5)),
                'corner': ([10.0, 10.0], [26.0, 20.0], (22.5, 19.5),
                           (13.0, 10.0)),
            }[shape]
            with self.subTest(version=version, softness=softness,
                              shape=shape):
                ctx = radial_ctx(
                    version, bottomLeft=bottom_left, size=size,
                    softness=[softness], plinear=[plinear],
                    falloff=('option', falloff), color0=c0, color1=c1)
                cls, knobs, _, rows = nk.convert(ctx, 'R')
                self.assertEqual(cls, 'GroupBody')
                self.assertIn('corner closest to the centre', rows[0])
                (_, _, cknobs, _), = [
                    e for e in knobs['_g'].nodes if e[0] == 'color']
                drawn = softness if version < 3 else 0.0
                for y in range(int(c[1] - r[1]) - 2, int(c[1] + r[1]) + 3):
                    for x in range(int(c[0] - r[0]) - 2,
                                   int(c[0] + r[0]) + 3):
                        got = expression_pixel(cknobs, x, y)
                        want = radial_corner(
                            x, y, c, r, drawn,
                            self.CURVES[falloff], plinear, c0, c1)
                        for g, e in zip(got, want):
                            # Radial.cpp computes the falloff in float
                            self.assertAlmostEqual(g, e, delta=1e-6,
                                                   msg=(x, y))

    def test_pixel_centre_threshold(self):
        # version 3 draws the softness at the pixel centres from a softness
        # of one pixel (0.1 x 10), and as softness 0 just below
        for softness, where in ((0.1, 'version 3: at the pixel centres'),
                                (0.0999, 'version 3: at the pixel corner')):
            with self.subTest(softness=softness):
                ctx = radial_ctx(3, size=[40.0, 20.0], softness=[softness],
                                 falloff=('option', 'quadratic'))
                self.assertIn(where, nk.convert(ctx, 'R')[3][0])

    def test_rotated_ellipse_refused(self):
        # the plug-in's Angle; neither conversion rotates the ellipse
        for version, falloff in ((3, 'smooth'), (3, 'quadratic'),
                                 (2, 'quadratic')):
            with self.subTest(version=version, falloff=falloff):
                ctx = radial_ctx(version, rectangleAngle=[30.0],
                                 falloff=('option', falloff))
                assert_refused(self, ctx, 'R', 'rectangleAngle')

    def test_version_3_with_an_input_refused(self):
        ctx = radial_ctx(3, inputs={'Source': 'S'},
                         falloff=('option', 'quadratic'))
        with self.assertRaisesRegex(ValueError, 'with an input'):
            nk.conv_radial(ctx, 'R')


class EmitTest(unittest.TestCase):
    """The writer: inputs wired by label, and a host's own node registered."""

    def test_registered_node_and_placeholder(self):
        def conv_source(ctx, node):
            return ('Constant', {}, {}, ['a host node', 'exact'])

        ctx = DictCtx({
            'Src': ('host.Source', {}, {}),
            'Op': ('host.Unknown', {}, {'Source': 'Src'}),
        })
        ctx.converters = {'host.Source': conv_source}
        text, conv, order = nk.emit(ctx, ['Op', 'Src'])
        self.assertEqual(order, ['Src', 'Op'])
        self.assertEqual(conv['Op'][0], 'NoOp')
        self.assertEqual(ctx.placeholders, [('Op', 'host.Unknown')])
        self.assertEqual(
            text,
            'Constant {\n inputs 0\n name Src\n}\nset NSrc [stack 0]\n'
            'push $NSrc\nNoOp {\n tile_color 0xff0000ff\n'
            ' label "PLACEHOLDER: no conversion of host.Unknown"\n name Op\n}\n'
            'set NOp [stack 0]\n',
        )

    def test_refused_node_becomes_a_placeholder(self):
        # a converter that refuses a value no longer ends the conversion: the
        # node is a placeholder on its input, the nodes after it are converted,
        # and its row and ctx.placeholders give the reason
        def conv_source(ctx, node):
            return ('Constant', {}, {}, ['a host node', 'exact'])

        def conv_refusing(ctx, node):
            raise nk.Refused('Op falloff quadratic not converted: %s' % node)

        ctx = DictCtx({
            'Src': ('host.Source', {}, {}),
            'Op': ('host.Refusing', {}, {'Source': 'Src'}),
            'Out': ('host.Source', {}, {'Source': 'Op'}),
        })
        ctx.converters = {'host.Source': conv_source,
                          'host.Refusing': conv_refusing}
        text, conv, order = nk.emit(ctx, ['Src', 'Op', 'Out'])
        self.assertEqual([conv[n][0] for n in order],
                         ['Constant', 'NoOp', 'Constant'])
        reason = 'Op falloff quadratic not converted: Op'
        self.assertEqual(ctx.placeholders,
                         [('Op', 'host.Refusing refused (%s)' % reason)])
        self.assertIn('label "PLACEHOLDER: host.Refusing refused (%s)"'
                      % reason, text)
        table = nk.mapping_table(ctx, conv, order)
        self.assertIn('| Op | host.Refusing | NoOp | PLACEHOLDER: the converter'
                      ' of host.Refusing refused it: %s; a NoOp passes its'
                      ' first input through | not converted |' % reason, table)

    def test_converter_error_stops_the_conversion(self):
        # only a Refused value makes a placeholder: another error, a bug of
        # the converter, propagates
        def conv_failing(ctx, node):
            return float('not a number')

        ctx = DictCtx({'Op': ('host.Failing', {}, {})})
        ctx.converters = {'host.Failing': conv_failing}
        with self.assertRaises(ValueError) as cm:
            nk.emit(ctx, ['Op'])
        self.assertNotIsInstance(cm.exception, nk.Refused)
        self.assertEqual(ctx.placeholders, [])

    def test_layout_keeps_positions(self):
        text = 'Dot {\n name D\n}\n'
        gui = {'D': {'x': 0, 'y': 0, 'w': 104, 'h': 30}}
        out = nk.layout(text, gui, {}, 104)
        self.assertIn(' xpos 34\n ypos 6\n', out)


GRADE = {
    name: [value] * 4
    for name, value in (
        ('blackPoint', 0.0),
        ('whitePoint', 1.0),
        ('black', 0.0),
        ('white', 1.0),
        ('multiply', 2.0),
        ('offset', 0.0),
        ('gamma', 1.0),
    )
}
GRADE.update(clampBlack=[True], clampWhite=[False], premult=[False])


def grade_ctx(**kw):
    """A Grade (multiply 2) on a Read, masked by a third node through 'Mask'."""
    return DictCtx(
        {
            'Src': ('host.Read', {}, {}),
            'Matte': ('host.Read', {}, {}),
            'Grade1': (
                'net.sf.openfx.GradePlugin',
                dict(GRADE),
                {'Source': 'Src', 'Mask': 'Matte'},
            ),
        },
        **kw
    )


def with_reads(ctx):
    ctx.converters = {
        'host.Read': lambda c, n: ('Constant', {}, {}, ['a host Read', 'exact'])
    }
    return ctx


class FormatTest(unittest.TestCase):
    """fmt() keeps every value; tcl_quote() quotes what TCL would read."""

    def test_fmt(self):
        self.assertEqual(nk.fmt(3.0), '3')
        self.assertEqual(nk.fmt(-0.0), '0')
        self.assertEqual(nk.fmt(1e-13), '1e-13')
        self.assertEqual(nk.fmt(3.0000000000001), '3.0000000000001')
        self.assertEqual(nk.fmt(0.1), '0.1')
        self.assertEqual(nk.fmt(1e300), '1e+300')
        self.assertEqual(nk.fmt(True), 'true')
        for x in (float('nan'), float('inf')):
            with self.assertRaises(ValueError):
                nk.fmt(x)

    def test_tcl_quote(self):
        self.assertEqual(nk.tcl_quote('scene_linear'), 'scene_linear')
        self.assertEqual(nk.tcl_quote('ACES - ACEScg'), '"ACES - ACEScg"')
        self.assertEqual(nk.tcl_quote('Linear', always=True), '"Linear"')
        self.assertEqual(
            nk.tcl_quote('a "b" [c] $d \\'), '"a \\"b\\" \\[c\\] \\$d \\\\"'
        )

    def test_ocio_names_quoted(self):
        params = {
            'ocioInputSpace': ['ACES - ACEScg'],
            'ocioOutputSpace': ['Utility - sRGB'],
            'lookChoice': ('option', 'my [look]'),
            'lookCombination': [''],
            'direction': ('option', 'forward'),
        }
        ctx = DictCtx({'L': ('fr.inria.openfx.OCIOLookTransform', params, {})})
        knobs = nk.conv_ocio_look(ctx, 'L')[1]
        self.assertEqual(knobs['in_colorspace'], '"ACES - ACEScg"')
        self.assertEqual(knobs['look'], '"my \\[look\\]"')

    def test_bad_node_name_refused(self):
        ctx = DictCtx({'a b': ('host.Unknown', {}, {})})
        with self.assertRaises(ValueError):
            nk.emit(ctx, ['a b'])


class CanonicalXYTest(unittest.TestCase):
    """canonical_xy() takes the entry of the plug-in's major, else its ID's."""

    def test_by_major(self):
        dirblur = 'net.sf.openfx.DirBlur'
        self.assertEqual(nk.canonical_xy(dirblur, 1), {'translate', 'center'})
        # DirBlur 2 has other parameters, which version 1's must not scale
        self.assertEqual(nk.canonical_xy(dirblur, 2), frozenset())
        transform = 'net.sf.openfx.TransformPlugin'
        for major in (1, 2):
            self.assertEqual(
                nk.canonical_xy(transform, major), {'translate', 'center'}
            )
        self.assertEqual(nk.canonical_xy('host.Unknown', 1), frozenset())

    def test_context_by_major(self):
        nodes = {'D': ('net.sf.openfx.DirBlur', {'center': [4.0, 6.0]}, {})}
        for major, x in ((1, 2.0), (2, 4.0)):
            ctx = DefaultsCtx(nodes, {'D': major}, {})
            ctx.par = 2.0
            self.assertEqual(ctx.v('D', 'center', 0), x)
            self.assertEqual(ctx.v('D', 'center', 1), 6.0)


class MaskTest(unittest.TestCase):
    """A masked node: the mask input, or a Keymix group in the free edition."""

    def test_mask_input(self):
        ctx = with_reads(grade_ctx(masks={'Grade1': 'G'}))
        text, conv, _ = nk.emit(ctx, ['Src', 'Matte', 'Grade1'])
        self.assertIn('Grade {\n inputs 1+1\n', text)
        self.assertIn(' maskChannelInput rgba.green\n', text)
        self.assertIn('mask channel rgba.green', conv['Grade1'][3][-2])

    def test_free_edition_keymix(self):
        ctx = with_reads(grade_ctx(masks={'Grade1': 'A'}, non_commercial=True))
        text, _, _ = nk.emit(ctx, ['Src', 'Matte', 'Grade1'])
        self.assertIn('Group {\n inputs 2\n name Grade1\n}\n', text)
        self.assertIn('  maskChannel rgba.alpha\n  name Grade1_mask\n', text)
        self.assertNotIn('maskChannelInput', text)

    def test_mask_off(self):
        ctx = with_reads(grade_ctx(non_commercial=True))
        text, conv, _ = nk.emit(ctx, ['Src', 'Matte', 'Grade1'])
        self.assertNotIn('maskChannelInput', conv['Grade1'][1])
        self.assertNotIn('Keymix', text)
        self.assertIn('Grade {\n channels rgb\n', text)
        self.assertEqual(
            conv['Grade1'][3][0], 'mask input Matte not used (the mask is off)'
        )

    def test_mask_not_converted(self):
        ctx = with_reads(
            DictCtx(
                {
                    'Src': ('host.Read', {}, {}),
                    'Matte': ('host.Read', {}, {}),
                    'R': (
                        'net.sf.openfx.Ramp',
                        {},
                        {'Source': 'Src', 'Mask': 'Matte'},
                    ),
                },
                masks={'R': 'A'},
            )
        )
        ctx.converters['net.sf.openfx.Ramp'] = lambda c, n: (
            'Ramp',
            {},
            {0: 'Source', 'mask': 'Mask'},
            ['a ramp', 'exact'],
        )
        # the node becomes a placeholder, and the conversion goes on
        _, conv, _ = nk.emit(ctx, ['Src', 'Matte', 'R'])
        self.assertEqual(conv['R'][0], 'NoOp')
        self.assertEqual(ctx.placeholders,
                         [('R', 'net.sf.openfx.Ramp refused (mask not'
                                ' converted: R)')])

        # so does a mask that the context itself refuses, which the converter
        # never read
        def refused_mask(node):
            raise nk.Refused('mask channel Z of %s' % node)

        ctx.placeholders = []
        ctx.mask = refused_mask
        _, conv, _ = nk.emit(ctx, ['Src', 'Matte', 'R'])
        self.assertEqual(conv['R'][0], 'NoOp')
        self.assertEqual(ctx.placeholders,
                         [('R', 'net.sf.openfx.Ramp refused (mask channel Z of'
                                ' R)')])


class PlaneTest(unittest.TestCase):
    """A node on a layer: an Expression reads it into rgba, a Copy writes it."""

    def test_layer_in_and_out(self):
        ctx = grade_ctx(
            planes={('Grade1', 'Source'): 'Diff', ('Grade1', None): 'Diff'}
        )
        ctx.layers = {'Diff': ['red', 'green', 'blue']}
        cls, knobs, _, rows = nk.convert(ctx, 'Grade1')
        self.assertEqual(cls, 'GroupBody')
        nodes = [(label, c) for label, c, _, _ in knobs['_g'].nodes]
        self.assertEqual(
            nodes, [('plane', 'Expression'), ('op', 'Grade'), ('back', 'Copy')]
        )
        self.assertEqual(knobs['_g'].nodes[0][2]['expr3'], '"1"')
        self.assertTrue(any('input plane Diff' in r for r in rows))


class PremultTest(unittest.TestCase):
    """A Grade with premult on: unpremult, the node, premult, in a group."""

    def test_premult_group(self):
        ctx = with_reads(grade_ctx())
        ctx.nodes['Grade1'][1].update(premult=[True], mix=[0.5])
        del ctx.nodes['Grade1'][2]['Mask']
        text, conv, _ = nk.emit(ctx, ['Src', 'Matte', 'Grade1'])
        cls, knobs = conv['Grade1'][:2]
        self.assertEqual(cls, 'GroupBody')
        self.assertEqual(
            [(n, c) for n, c, _, _ in knobs['_g'].nodes],
            [
                ('unpremult', 'Expression'),
                ('op', 'Grade'),
                ('premult', 'Expression'),
                ('mix', 'Merge2'),
            ],
        )
        self.assertNotIn('unpremult rgba.alpha', text)
        self.assertIn('Group {\n inputs 1\n name Grade1\n}\n', text)
        self.assertIn('end_group\n', text)


def merge_ctx(**params):
    """A Merge (over) of two Reads, with the given parameters added."""
    base = {'operation': ('option', 'over'), 'mix': [1.0]}
    base.update(params)
    return DictCtx({
        'M': ('net.sf.openfx.MergePlugin', base, {'A': 'R1', 'B': 'R2'}),
    })


class MergeOperatorTest(unittest.TestCase):
    """Merge 1 and 2's operators against Merge 3's, the reference's."""

    def test_formulas_by_version(self):
        for op in ('soft-light', 'screen'):
            for version, cls in ((1, 'MergeExpression'), (2, 'MergeExpression'),
                                 (3, 'Merge2')):
                with self.subTest(operation=op, version=version):
                    ctx = DefaultsCtx(merge_ctx(
                        operation=('option', op)).nodes, {'M': version}, {})
                    got, knobs, _, rows = nk.convert(ctx, 'M')
                    self.assertEqual(got, cls)
                    self.assertEqual(rows[-1], 'exact')
                    if cls == 'Merge2':
                        self.assertEqual(knobs['operation'], op)
                        self.assertIn('is the reference\'s', rows[1])

    def test_merge_1_and_2_differences(self):
        # Merge 3 follows the reference where Merge 1 and 2 differ: outside
        # [0, 1], at divide's B <= 0, and with alpha masking
        in_unit = 'approximate (exact with colours and alphas in [0, 1])'
        for op, masking, exact in (
                ('over', False, in_unit), ('overlay', False, in_unit),
                ('divide', False, 'approximate'), ('plus', False, 'exact'),
                ('plus', True, 'approximate')):
            for version in (2, 3):
                with self.subTest(operation=op, masking=masking,
                                  version=version):
                    ctx = DefaultsCtx(merge_ctx(
                        operation=('option', op),
                        screenAlpha=[masking]).nodes, {'M': version}, {})
                    _, _, _, rows = nk.convert(ctx, 'M')
                    self.assertEqual(rows[-1],
                                     exact if version < 3 else 'exact')
                    self.assertEqual(
                        any('Merge 1 and 2 differ' in r for r in rows),
                        version < 3 and exact != 'exact')

    def test_operators_not_in_the_reference_refused(self):
        # the plug-in's operators that the reference's Merge2 lacks
        # (openfx-misc tests/nuke/cases/Merge.py lists the reference's)
        for op in ('freeze', 'grain-extract', 'grain-merge', 'pinlight',
                   'reflect', 'hue', 'saturation', 'color', 'luminosity'):
            with self.subTest(operation=op):
                assert_refused(self, merge_ctx(operation=('option', op)), 'M',
                               'operation %s' % op)
        self.assertEqual(len(nk.MERGE_REFERENCE_OPERATORS), 30)
        for op in ('over', 'plus', 'difference', 'hypot', 'xor'):
            with self.subTest(operation=op):
                self.assertEqual(
                    nk.convert(merge_ctx(operation=('option', op)), 'M')[0],
                    'Merge2')


class MergeChannelsTest(unittest.TestCase):
    """Unchecked channels: zeroed by an Expression, or refused."""

    def test_unchecked_a(self):
        cls, knobs, _, rows = nk.convert(merge_ctx(AChannelsA=[False]), 'M')
        self.assertEqual(cls, 'GroupBody')
        self.assertEqual(
            [(n, c) for n, c, _, _ in knobs['_g'].nodes],
            [('planeA', 'Expression'), ('op', 'Merge2')],
        )
        self.assertTrue(any('channels RGB only' in r for r in rows))

    def test_unchecked_b_and_output(self):
        ctx = merge_ctx(BChannelsR=[False], OutputChannelsR=[False])
        assert_refused(self, ctx, 'M', '')

    def test_unchecked_b_with_mix(self):
        assert_refused(self, merge_ctx(BChannelsR=[False], mix=[0.5]), 'M',
                       '')


class MappingTableTest(unittest.TestCase):

    def test_rows(self):
        ctx = with_reads(grade_ctx())
        _, conv, order = nk.emit(ctx, ['Src', 'Matte', 'Grade1'])
        table = nk.mapping_table(ctx, conv, order).splitlines()
        self.assertTrue(table[0].startswith('| node | plug-in |'))
        self.assertEqual(len(table), 2 + 3)
        start = '| Grade1 | net.sf.openfx.GradePlugin | Grade |'
        self.assertTrue(table[-1].startswith(start))
        self.assertTrue(table[-1].endswith('| exact | {diff:Grade1} |'))


# The plug-ins at their defaults (openfx-misc and openfx-io master, the latest
# major of each), in a 640x480 project: the normalised defaults (centres,
# rectangles, corners) are given in canonical coordinates. A choice is the
# plug-in's option ID, from the context's opt(). Each row is (major version,
# the reference node class, parameters, input labels); the context connects
# each input to a Read of its own.
W, H = 640.0, 480.0
COLOUR = 'uk.co.thefoundry.OfxImagePlaneColour'
MASK_MIX = {'mix': [1.0], 'maskInvert': [False]}
PREMULT = {'premult': [False], 'premultChannel': ('option', 'a')}


def rgba(*v):
    """An RGBA parameter: one value for all four, or four values."""
    return list(v) * 4 if len(v) == 1 else list(v)


TRANSFORM_2D = {  # ofxsTransformInteract, Transform3x3
    'translate': [0.0, 0.0],
    'rotate': [0.0],
    'scale': [1.0, 1.0],
    'uniform': [False],
    'skewX': [0.0],
    'skewY': [0.0],
    'skewOrder': ('option', 'XY'),
    'center': [W / 2, H / 2],
    'invert': [False],
    'filter': ('option', 'cubic'),
    'clamp': [False],
    'black_outside': [True],
}
TONE_RANGES = [  # ColorCorrect's default shadow and highlight curves
    [(0.0, 1.0, 'horizontal', 0, 0), (0.09, 0.0, 'horizontal', 0, 0)],
    [(0.5, 0.0, 'horizontal', 0, 0), (1.0, 1.0, 'horizontal', 0, 0)],
]
IDENTITY = [(0.0, 0.0, 'linear', 1.0, 1.0), (1.0, 1.0, 'linear', 1.0, 1.0)]
DEFAULTS = {
    'net.sf.openfx.MergePlugin': (3, 'Merge2', dict(
        MASK_MIX, operation=('option', 'over'), screenAlpha=[False],
        bbox=('option', 'union'),
        **{p + c: [True] for p in ('AChannels', 'BChannels', 'OutputChannels')
           for c in 'RGBA'}), ('A', 'B', 'Mask')),
    'net.sf.openfx.GradePlugin': (3, 'Grade', dict(
        MASK_MIX, **PREMULT, blackPoint=rgba(0.0), whitePoint=rgba(1.0),
        black=rgba(0.0), white=rgba(1.0), multiply=rgba(1.0),
        offset=rgba(0.0), gamma=rgba(1.0), reverse=[False],
        clampBlack=[True], clampWhite=[False]), ('Source', 'Mask')),
    'net.sf.openfx.ColorCorrectPlugin': (3, 'ColorCorrect', dict(
        MASK_MIX, **PREMULT, range=[0.0, 1.0], clampBlack=[False],
        clampWhite=[False],
        **{r + n: rgba(0.0 if n == 'Offset' else 1.0)
           for r in ('Master', 'Shadows', 'Midtones', 'Highlights')
           for n in ('Saturation', 'Contrast', 'Gamma', 'Gain', 'Offset')}),
        ('Source', 'Mask')),
    'net.sf.cimg.CImgBlur': (5, 'GroupBody', dict(
        MASK_MIX, **PREMULT, size=[0.0, 0.0], uniform=[False],
        boundary=('option', 'black'), filter=('option', 'firgaussian'),
        cropToFormat=[True]),
        ('Source', 'Mask')),
    'net.sf.cimg.CImgDilate': (3, 'Dilate', dict(MASK_MIX, size=[0, 0]),
                               ('Source', 'Mask')),
    'net.sf.cimg.CImgNoise': (3, 'Expression', dict(
        MASK_MIX, **PREMULT, premultInvert=[False], sigma=[0.01],
        type=('option', 'gaussian')), ('Source', 'Mask')),
    'net.sf.openfx.TransformPlugin': (2, 'Transform', dict(
        TRANSFORM_2D, downscaleFiltering=('option', 'exact'),
        motionBlur=[0.0], shutter=[0.5], shutterOffset=('option', 'start'),
        transformAmount=[1.0]), ('Source',)),
    'net.sf.openfx.CornerPinPlugin': (2, 'CornerPin2D', dict(
        filter=('option', 'cubic'), black_outside=[True],
        **{'%s%d' % (s, i + 1): [x * W, y * H] for s in ('to', 'from')
           for i, (x, y) in enumerate(((0, 0), (1, 0), (1, 1), (0, 1)))},
        **{'enable%d' % i: [True] for i in range(1, 5)}), ('Source',)),
    'net.sf.openfx.CropPlugin': (2, 'Crop', {
        'bottomLeft': [0.0, 0.0], 'size': [W, H], 'softness': [0.0],
        'reformat': [False], 'intersect': [False], 'blackOutside': [True],
    }, ('Source',)),
    'net.sf.openfx.Ramp': (3, 'Ramp', dict(
        MASK_MIX, point0=[100.0, 100.0], point1=[100.0, 200.0],
        type=('option', 'linear'), color0=rgba(0.0), color1=rgba(1.0)),
        ('Source', 'Mask')),
    'net.sf.openfx.Radial': (3, 'Radial', {
        'bottomLeft': [0.0, 0.0], 'size': [W, H], 'softness': [1.0],
        'plinear': [False], 'falloff': ('option', 'smooth'),
        'color0': rgba(0.0), 'color1': rgba(1.0), 'rectangleAngle': [0.0],
    }, ('Source',)),
    'net.sf.openfx.ConstantPlugin': (1, 'Constant', {
        'color': rgba(0.0), 'size': [W, H]}, ()),
    'net.sf.openfx.ShufflePlugin': (4, 'Shuffle2', {
        'output' + c: ('option', 'B.%s.%s' % (COLOUR, c)) for c in 'RGBA'
    }, ('A', 'B')),
    'net.sf.openfx.Premult': (2, 'Premult', {}, ('Source',)),
    'net.sf.openfx.Invert': (2, 'Invert', dict(MASK_MIX, clamp=[False]),
                             ('Source', 'Mask')),
    'fr.inria.openfx.OCIOLookTransform': (1, 'OCIOLookTransform', {
        # the config's reference role, and its first look
        'ocioInputSpace': ['linear'], 'ocioOutputSpace': ['linear'],
        'singleLook': [True], 'lookChoice': ('option', 'look1'),
        'lookCombination': [''], 'direction': ('option', 'forward'),
        'premult': [False], 'mix': [1.0],
    }, ('Source', 'Mask')),
    'net.sf.openfx.ColorLookupPlugin': (2, 'ColorLookup', dict(
        MASK_MIX, premult=[False]), ('Source', 'Mask')),
    'net.sf.openfx.TrackerPM': (1, 'Tracker4', {}, ('Source',)),
    'net.sf.openfx.HSVToolPlugin': (2, 'HSVTool', dict(
        **PREMULT, srcColor=[0.0] * 3, dstColor=[0.0] * 3,
        enableRectangle=[False], hueRange=[0.0, 360.0], hueRotation=[0.0],
        hueRotationGain=[1.0], hueRangeRolloff=[0.0],
        saturationRange=[0.0, 1.0], saturationAdjustment=[0.0],
        saturationAdjustmentGain=[1.0], saturationRangeRolloff=[0.0],
        setSaturation=[False], brightnessRange=[0.0, 1.0],
        brightnessAdjustment=[0.0], brightnessAdjustmentGain=[1.0],
        brightnessRangeRolloff=[0.0], setBrightness=[False],
        clampBlack=[False], outputAlpha=('option', 'hue'),
        outputAlphaInvert=[False]),
        ('Source', 'Mask')),
    'net.sf.openfx.Clamp': (2, 'Clamp', dict(
        MASK_MIX, **PREMULT, minimum=rgba(0.0), minimumEnable=[True],
        maximum=rgba(1.0), maximumEnable=[True], minClampTo=rgba(0.0),
        minClampToEnable=[False], maxClampTo=rgba(1.0),
        maxClampToEnable=[False]), ('Source', 'Mask')),
    'net.sf.openfx.MultiplyPlugin': (3, 'Multiply', dict(
        MASK_MIX, **PREMULT, premultInvert=[False], value=rgba(1.0)),
        ('Source', 'Mask')),
    'net.sf.openfx.GodRays': (2, 'GodRays', dict(
        TRANSFORM_2D, **MASK_MIX, fromColor=rgba(1.0), toColor=rgba(1.0),
        gamma=rgba(1.0), steps=[5], max=[False], deringing=[False]),
        ('Source', 'Mask')),
    'net.sf.openfx.LensDistortion': (5, 'GroupBody', {
        'model': ('option', 'nuke'), 'outputMode': ('option', 'Image'),
        'direction': ('option', 'Undistort'), 'k1': [0.0], 'k2': [0.0],
        'center': [0.0, 0.0], 'lens': ('option', 'spherical'),
        'anamorphicSqueeze': [1.0], 'anamorphicTwist': [0.0],
        'anamorphicScale': [1.0, 1.0], 'asymmetricDistortion': [0.0, 0.0],
        'filter': ('option', 'cubic'), 'useRoD': [False],
    }, ('Source',)),
    'net.sf.openfx.SeNoise': (1, 'GroupBody', {
        'noiseType': ('option', 'fbm'), 'noiseColored': [False],
        'noiseSize': [350.0, 350.0], 'noiseZ': [0.0], 'noiseZSlope': [0.0],
        'fbmOctaves': [6], 'fbmLacunarity': [2.0], 'fbmGain': [0.5],
        'XRotate': [27.0], 'YRotate': [27.0], 'mix': [1.0],
        'replace': [False], 'rampType': ('option', 'none'),
        'rampColor1': rgba(1.0), 'transformTranslate': [0.0, 0.0],
        'transformRotate': [0.0], 'transformScale': [1.0, 1.0],
        'transformScaleUniform': [False],
        'transformSkewX': [0.0], 'transformSkewY': [0.0],
        'transformCenter': [W / 2, H / 2], 'transformAmount': [1.0],
    }, ()),
    'net.sf.openfx.NoisePlugin': (1, 'Noise', {
        **{'premult' + c: [False] for c in 'RGBA'},
        'cliptype': ('option', 'format'), 'replace': [False],
        'invert': [False], 'opacity': [1.0],
        'maskChannelMask': ('option', 'a'),
        'maskChannelInput': ('option', 'none'), 'maskInvert': [False],
        'inject': [False], 'type': ('option', 'fbm'),
        'noiseSize': [350.0, 350.0],
        'zoffset': [0.0], 'period': [0, 0, 0], 'octaves': [10],
        'nyquist': [True], 'lacunarity': [2.0], 'gain': [0.5],
        'gamma': [0.5], 'transformTranslate': [0.0, 0.0],
        'transformRotate': [0.0], 'transformScale': [1.0, 1.0],
        'transformScaleUniform': [False], 'transformSkewX': [0.0],
        'transformSkewY': [0.0], 'transformSkewOrder': ('option', 'XY'),
        'transformCenter': [0.0, 0.0], 'invertMatrix': [False],
        'xrotate': [30.0], 'yrotate': [30.0],
        'extent': ('option', 'default'), 'ramp': ('option', 'none'),
        'color': rgba(1.0), 'p1': [100.0, 400.0], 'color0': rgba(0.0),
        'p0': [100.0, 100.0],
    }, ('Source', 'Mask')),
    'net.sf.openfx.GrainPlugin': (1, 'Grain2', {
        'seed': [134], 'presets': ('option', 'kodak5248'),
        **{c + 'Size': [s, s] for c, s in
           zip(nk.GRAIN_CHANNELS, (3.3, 2.9, 2.5))},
        **{c + 'Irregularity': [0.6] for c in nk.GRAIN_CHANNELS},
        **{c + 'Intensity': [m] for c, m in
           zip(nk.GRAIN_CHANNELS, (0.416, 0.46, 0.85))},
        'black': [0.0] * 3, 'minimum': [0.0] * 3, 'maskGrain': [True],
        'maskInvert': [False],
    }, ('Source',)),
    'net.sf.openfx.Solid': (1, 'Constant', {'color': [0.0] * 3}, ()),
    'net.sf.openfx.switchPlugin': (1, 'Switch', {'which': [0]}, ('0', '1')),
}
CURVES = {
    'net.sf.openfx.ColorCorrectPlugin': {'toneRanges': TONE_RANGES},
    'net.sf.openfx.ColorLookupPlugin': {'lookupTable': [IDENTITY] * 5},
}


class DefaultsCtx(DictCtx):
    """DictCtx with plug-in versions, saved curves and the colour plane."""

    def __init__(self, nodes, versions, curves):
        super().__init__(nodes)
        self.versions, self.saved_curves = versions, curves

    def version(self, node):
        return self.versions.get(node, 1)

    def curves(self, node, name):
        return self.saved_curves.get(node, {}).get(name)

    def layer(self, plane):
        return 'rgba' if plane in (None, COLOUR) else plane


def balanced(text):
    """True if the braces of the .nk text are balanced."""
    depth = 0
    for c in text:
        depth += {'{': 1, '}': -1}.get(c, 0)
        if depth < 0:
            return False
    return depth == 0


class ConvertersAtDefaultsTest(unittest.TestCase):
    """Every converter, on its plug-in at its defaults.

    The node converts to the row's reference class, its rows are text, its .nk
    braces balance, the mapping table has its row, and every parameter that
    the converter reads is in the table.
    """

    def test_every_converter_has_defaults(self):
        self.assertEqual(set(DEFAULTS), set(nk.CONVERTERS))

    def test_defaults(self):
        for plugin, (version, ref_cls, params, labels) in sorted(
                DEFAULTS.items()):
            with self.subTest(plugin=plugin):
                inputs = {lab: 'Src%d' % i for i, lab in enumerate(labels)}
                nodes = {src: ('host.Read', {}, {}) for src in inputs.values()}
                nodes['N'] = (plugin, params, inputs)
                ctx = with_reads(DefaultsCtx(nodes, {'N': version},
                                             {'N': CURVES.get(plugin, {})}))
                order = sorted(inputs.values()) + ['N']
                text, conv, order = nk.emit(ctx, order)
                cls, knobs, _, rows = conv['N']
                self.assertEqual(cls, ref_cls)
                self.assertIsInstance(knobs, dict)
                self.assertTrue(all(isinstance(r, str) and r for r in rows))
                self.assertGreaterEqual(len(rows), 2)
                self.assertTrue(balanced(text), text)
                self.assertTrue(text.endswith('set NN [stack 0]\n'))
                # every parameter that the converter reads is in the table
                self.assertLessEqual(ctx.used.get('N', set()),
                                     set(params) | set(CURVES.get(plugin, {})))
                table = nk.mapping_table(ctx, conv, order)
                self.assertIn('| N | %s |' % plugin, table)


def at_defaults(plugin, **params):
    """The conversion of a lone plug-in at its defaults, params changed."""
    version, _, base, _ = DEFAULTS[plugin]
    ctx = DefaultsCtx({'N': (plugin, dict(base, **params), {})},
                      {'N': version}, {})
    return nk.convert(ctx, 'N')


def godrays_rows(version, **params):
    """The mapping rows of a GodRays, Black Outside on, params changed."""
    plugin = 'net.sf.openfx.GodRays'
    base = {**DEFAULTS[plugin][2], 'black_outside': [True], **params}
    ctx = DefaultsCtx({'N': (plugin, base, {})}, {'N': version}, {})
    return nk.convert(ctx, 'N')[3]


def refused_at_defaults(test, regex, plugin, **params):
    """Checks that at_defaults() refuses the values: a placeholder (regex)."""
    version, _, base, _ = DEFAULTS[plugin]
    ctx = DefaultsCtx({'N': (plugin, dict(base, **params), {})},
                      {'N': version}, {})
    assert_refused(test, ctx, 'N', regex)


class ParametersKeptTest(unittest.TestCase):
    """Parameters that a converter once left out: kept, or refused."""

    def test_godrays_translate(self):
        plugin = 'net.sf.openfx.GodRays'
        self.assertNotIn('translate', at_defaults(plugin)[1])
        knobs = at_defaults(plugin, translate=[3.0, -2.0])[1]
        self.assertEqual(knobs['translate'], '{3 -2}')
        self.assertEqual(list(knobs)[:2], ['channels', 'translate'])

    def test_godrays_black_outside_off(self):
        # Black Outside off (version 1's default, kept by the upgrade to
        # version 2): converted the same way in both versions, with a row for
        # the frame edges; Clamp and Deringing are refused by name from
        # version 2
        plugin = 'net.sf.openfx.GodRays'
        _, _, base, _ = DEFAULTS[plugin]
        off = dict(base, black_outside=[False])
        convs = []
        for version in (1, 2):
            with self.subTest(version=version):
                ctx = DefaultsCtx({'N': (plugin, off, {})}, {'N': version}, {})
                cls, knobs, _, rows = nk.convert(ctx, 'N')
                self.assertEqual(cls, 'GodRays')
                self.assertIn('approximate at the frame edges', rows[1])
                self.assertEqual(rows[-1], 'approximate (sampling)')
                convs.append((knobs, rows))
        self.assertEqual(convs[0], convs[1])
        self.assertNotIn('frame edges', ' '.join(at_defaults(plugin)[3]))
        refused_at_defaults(self, 'GodRays clamp', plugin, clamp=[True])
        refused_at_defaults(self, 'GodRays deringing', plugin,
                            deringing=[True])

    def test_godrays_version_1_colours(self):
        # version 1's colours are the reference's at Gamma 1, and for equal
        # colours above the floors, 0.001 and 0.001^(1/Gamma)
        for version, gamma, start, end, differs in (
            (1, 2.0, 1.0, 0.5, True),
            (1, 1.0, 1.0, 0.5, False),
            (1, 2.0, 1.0, 1.0, False),
            (1, 2.0, 0.0, 0.0, True),
            (1, 2.0, 0.02, 0.02, True),
            (1, 1.0, 0.0, 0.0, False),
            (1, 0.0, 0.5, 0.5, False),
            (1, 0.0, 0.0, 0.0, True),
            (2, 2.0, 1.0, 0.5, False),
        ):
            with self.subTest(version=version, gamma=gamma, start=start,
                              end=end):
                rows = godrays_rows(version, gamma=[gamma] * 4,
                                    fromColor=[start] * 4, toColor=[end] * 4)
                self.assertEqual('power mean' in ' '.join(rows), differs)
                self.assertEqual(
                    rows[-1],
                    'approximate (colours, sampling)' if differs
                    else 'approximate (sampling)')

        # each component counts, and so does an animated Gamma, even one that
        # is 1 at the converted frame
        rows = godrays_rows(1, gamma=[1.0, 1.0, 2.0, 1.0], toColor=[0.5] * 4)
        self.assertIn('power mean', ' '.join(rows))
        plugin = 'net.sf.openfx.GodRays'
        params = dict(DEFAULTS[plugin][2], toColor=[0.5] * 4)
        ctx = DefaultsCtx({'N': (plugin, params, {})}, {'N': 1}, {})
        ctx.animated = lambda node, name, dim=0: name == 'gamma'
        self.assertIn('power mean', ' '.join(nk.convert(ctx, 'N')[3]))

    def test_godrays_version_1_scale(self):
        # version 1's rays flip through the centre at a scale of 0 or less; a
        # y scale that Uniform ignores doesn't count
        for version, scale, uniform, differs in (
            (1, [-0.5, 1.0], False, True),
            (1, [1.0, 0.0], False, True),
            (1, [0.5, -1.0], True, False),
            (1, [0.5, 0.5], False, False),
            (2, [-0.5, 1.0], False, False),
        ):
            with self.subTest(version=version, scale=scale, uniform=uniform):
                rows = godrays_rows(version, scale=scale, uniform=[uniform])
                self.assertEqual('flip through' in ' '.join(rows), differs)

    def test_uniform_scale(self):
        # Uniform: the x scale for both, whatever the y scale is
        for plugin in ('net.sf.openfx.TransformPlugin',
                       'net.sf.openfx.GodRays'):
            for on, expected in ((True, '2'), (False, '{2 0.5}')):
                with self.subTest(plugin=plugin, uniform=on):
                    knobs = at_defaults(plugin, scale=[2.0, 0.5],
                                        uniform=[on])[1]
                    self.assertEqual(knobs['scale'], expected)
                with self.subTest(plugin='SeNoise', uniform=on):
                    group = at_defaults(
                        'net.sf.openfx.SeNoise', transformScale=[2.0, 0.5],
                        transformScaleUniform=[on])[1]['_g']
                    self.assertEqual(group.nodes[0][2]['scale'], expected)
        # Blur's size is canonical: x in pixels is divided by the pixel aspect
        # ratio, y is not
        plugin = 'net.sf.cimg.CImgBlur'
        for par, on, expected in (
            (1.0, True, '4'),
            (1.0, False, '{4 1}'),
            (2.0, True, '{2 4}'),
            (2.0, False, '{2 1}'),
        ):
            with self.subTest(plugin=plugin, par=par, uniform=on):
                params = dict(DEFAULTS[plugin][2], size=[4.0, 1.0],
                              uniform=[on], filter=('option', 'box'),
                              cropToFormat=[False],
                              boundary=('option', 'nearest'))
                ctx = DefaultsCtx({'N': (plugin, params, {})}, {'N': 5}, {})
                ctx.par = par
                self.assertEqual(nk.convert(ctx, 'N')[1]['size'], expected)
        # the y scale that Uniform ignores scales nothing down
        ctx = DefaultsCtx({'N': ('net.sf.openfx.TransformPlugin', dict(
            TRANSFORM_2D, scale=[2.0, 0.5], uniform=[True]), {})}, {}, {})
        self.assertFalse(nk.transform_scales_down(ctx, 'N'))
        self.assertTrue(nk.table_exact(ctx, 'N'))

    def test_hsvtool_output_alpha(self):
        # each Output Alpha option, as the reference cases of openfx-misc
        # set the reference HSVTool (tests/nuke/cases/HSVTool.py)
        plugin = 'net.sf.openfx.HSVToolPlugin'
        expected = {
            'source': ('output', 'none'),
            'hue': None,
            'saturation': ('Conversion', 'saturation'),
            'brightness': ('Conversion', 'brightness'),
            'minhuesaturation': ('Conversion', '"min(hue,sat)"'),
            'minhuebrightness': ('Conversion', '"min(hue,brt)"'),
            'minsaturationbrightness': ('Conversion', '"min(sat,brt)"'),
            'min': ('Conversion', 'all'),
        }
        for option, knob in sorted(expected.items()):
            with self.subTest(option=option):
                cls, knobs, _, rows = at_defaults(
                    plugin, outputAlpha=('option', option))
                self.assertEqual(cls, 'HSVTool')
                self.assertNotIn('output', set(knobs) - {knob and knob[0]})
                self.assertNotIn(
                    'Conversion', set(knobs) - {knob and knob[0]})
                if knob:
                    self.assertEqual(knobs[knob[0]], knob[1])
                self.assertIn('output alpha %s -> ' % option, rows[0])
        # with premult, the plug-in premultiplies only with Source: with a
        # matte alpha, the colour stays unpremultiplied
        for option, expr in (('source', '"r*max(a, 0)"'), ('hue', '"r"')):
            knobs = at_defaults(plugin, premult=[True],
                                outputAlpha=('option', option))[1]
            premult = [kn for n, _, kn, _ in knobs['_g'].nodes
                       if n == 'premult']
            self.assertEqual(premult[0]['expr0'], expr)
        refused_at_defaults(self, 'HSVTool outputAlphaInvert not converted',
                            plugin, outputAlphaInvert=[True])
        # no effect with Source: converted
        self.assertEqual(at_defaults(
            plugin, outputAlphaInvert=[True],
            outputAlpha=('option', 'source'))[0], 'HSVTool')

    def test_hsvtool_component_masks(self):
        # a connected HMask, SMask or BMask input (version 2) has no
        # reference input: the mapping row says so
        plugin = 'net.sf.openfx.HSVToolPlugin'
        _, _, base, _ = DEFAULTS[plugin]
        for lab in ('HMask', 'SMask', 'BMask'):
            with self.subTest(input=lab):
                nodes = {'Src': ('host.Read', {}, {}),
                         'M': ('host.Read', {}, {}),
                         'N': (plugin, base, {'Source': 'Src', lab: 'M'})}
                ctx = with_reads(DefaultsCtx(nodes, {'N': 2}, {}))
                _, conv, _ = nk.emit(ctx, ['M', 'Src', 'N'])
                self.assertIn('input %s (M) not connected in the reference'
                              % lab, conv['N'][3])

    def test_hsvtool_set_and_version_1(self):
        plugin = 'net.sf.openfx.HSVToolPlugin'
        knobs, _, rows = at_defaults(
            plugin, setSaturation=[True], setBrightness=[True],
            saturationRangeRolloff=[0.2])[1:]
        self.assertEqual(knobs['setsaturation'], 'true')
        self.assertEqual(knobs['setbrightness'], 'true')
        self.assertIn('adjustment 0.0 (set), rolloff 0.2', rows[0])
        self.assertNotIn('version 1', ' '.join(rows))
        # version 1: weighted by min(all), its brightness offset unclamped
        _, _, base, _ = DEFAULTS[plugin]
        for params, unclamped in (({}, False),
                                  ({'brightnessAdjustment': [-0.2]}, True)):
            ctx = DefaultsCtx(
                {'N': (plugin, dict(base, clampBlack=[True], **params), {})},
                {'N': 1}, {})
            rows = nk.convert(ctx, 'N')[3]
            self.assertIn('version 1: the adjustments are weighted by'
                          ' min(all)', rows[1])
            self.assertEqual('not clamped at 0' in rows[1], unclamped)

    def test_cimg_noise_mix_and_premult(self):
        plugin = 'net.sf.cimg.CImgNoise'
        self.assertNotIn('mix', at_defaults(plugin)[1])
        self.assertEqual(at_defaults(plugin, mix=[0.5])[1]['mix'], '0.5')
        cls, knobs = at_defaults(plugin, premult=[True], mix=[0.5])[:2]
        self.assertEqual(cls, 'GroupBody')
        self.assertEqual(
            [(n, c) for n, c, _, _ in knobs['_g'].nodes],
            [('unpremult', 'Expression'), ('op', 'Expression'),
             ('premult', 'Expression'), ('mix', 'Merge2')],
        )
        refused_at_defaults(self, 'CImgNoise premult on r: N', plugin,
                            premult=[True], premultChannel=('option', 'r'))

    def test_multiply_versions(self):
        # version 3: A on by default, and the reference's own unpremult (it
        # leaves the alpha out and premultiplies by the input's alpha);
        # version 2: A off by default, and the premult group
        plugin = 'net.sf.openfx.MultiplyPlugin'
        _, _, base, _ = DEFAULTS[plugin]
        cls, knobs, _, rows = at_defaults(plugin)
        self.assertEqual((cls, knobs['channels']), ('Multiply', 'rgba'))
        self.assertNotIn('unpremult', knobs)
        self.assertNotIn('version 3', ' '.join(rows))
        cls, knobs, _, rows = at_defaults(plugin, premult=[True],
                                          value=rgba(0.5), mix=[0.5])
        self.assertEqual(cls, 'Multiply')
        self.assertEqual(
            (knobs['channels'], knobs['unpremult'], knobs['mix']),
            ('rgba', 'rgba.alpha', '0.5'))
        self.assertIn('version 3: the reference\'s own unpremult', rows[1])
        self.assertTrue(rows[-1].startswith(
            'exact (measured on the reference host'))
        self.assertIn('edges of the (un)premult rule', rows[-1])
        self.assertIn('not measured', rows[-1])
        # Invert is refused with (Un)premult on, premultChannel is ignored
        for version in (3, 2):
            ctx = DefaultsCtx(
                {'N': (plugin, dict(base, premult=[True],
                                    premultInvert=[True]), {})},
                {'N': version}, {})
            assert_refused(self, ctx, 'N', 'Multiply premult on')
        self.assertEqual(
            at_defaults(plugin, premult=[True],
                        premultChannel=('option', 'r'))[1]['unpremult'],
            'rgba.alpha')
        self.assertEqual(
            at_defaults(plugin, premultInvert=[True])[1]['channels'], 'rgba')
        for premult, expected in ((False, 'Multiply'), (True, 'GroupBody')):
            ctx = DefaultsCtx(
                {'N': (plugin, dict(base, premult=[premult]), {})},
                {'N': 2}, {})
            cls, knobs, _, rows = nk.convert(ctx, 'N')
            self.assertEqual(cls, expected)
            self.assertNotIn('version 3', ' '.join(rows))
            if premult:
                self.assertEqual(
                    [(n, c) for n, c, _, _ in knobs['_g'].nodes],
                    [('unpremult', 'Expression'), ('op', 'Multiply'),
                     ('premult', 'Expression')])
                self.assertEqual(knobs['_g'].nodes[1][2]['channels'], 'rgb')
            else:
                self.assertEqual(knobs['channels'], 'rgb')

    def test_cimg_noise_mask(self):
        plugin = 'net.sf.cimg.CImgNoise'
        version, _, base, _ = DEFAULTS[plugin]
        ctx = DefaultsCtx({'N': (plugin, dict(base, maskInvert=[True]), {})},
                          {'N': version}, {})
        ctx.masks = {'N': 'A'}
        knobs = nk.convert(ctx, 'N')[1]
        self.assertEqual(knobs['maskChannelInput'], 'rgba.alpha')
        self.assertEqual(knobs['invert_mask'], 'true')


# One other option for each choice parameter of the table
OFF_CHOICES = {
    ('net.sf.openfx.GrainPlugin', 'presets'): 'other',
    ('fr.inria.openfx.OCIOLookTransform', 'direction'): 'inverse',
    ('fr.inria.openfx.OCIOLookTransform', 'lookChoice'): 'look2',
    ('net.sf.cimg.CImgBlur', 'boundary'): 'nearest',
    ('net.sf.cimg.CImgBlur', 'filter'): 'box',
    ('net.sf.cimg.CImgNoise', 'type'): 'uniform',
    ('net.sf.openfx.CornerPinPlugin', 'filter'): 'impulse',
    ('net.sf.openfx.GodRays', 'filter'): 'impulse',
    ('net.sf.openfx.HSVToolPlugin', 'outputAlpha'): 'saturation',
    ('net.sf.openfx.LensDistortion', 'direction'): 'Distort',
    ('net.sf.openfx.LensDistortion', 'filter'): 'impulse',
    ('net.sf.openfx.LensDistortion', 'lens'): 'anamorphic',
    ('net.sf.openfx.LensDistortion', 'model'): 'pfbarrel',
    ('net.sf.openfx.LensDistortion', 'outputMode'): 'STMap',
    ('net.sf.openfx.MergePlugin', 'bbox'): 'intersection',
    ('net.sf.openfx.MergePlugin', 'operation'): 'plus',
    ('net.sf.openfx.Radial', 'falloff'): 'linear',
    ('net.sf.openfx.NoisePlugin', 'cliptype'): 'bbox',
    ('net.sf.openfx.NoisePlugin', 'extent'): 'size',
    ('net.sf.openfx.NoisePlugin', 'maskChannelInput'): 'a',
    ('net.sf.openfx.NoisePlugin', 'maskChannelMask'): 'r',
    ('net.sf.openfx.NoisePlugin', 'ramp'): 'linear',
    ('net.sf.openfx.NoisePlugin', 'transformSkewOrder'): 'YX',
    ('net.sf.openfx.NoisePlugin', 'type'): 'turbulence',
    ('net.sf.openfx.Ramp', 'type'): 'smooth',
    ('net.sf.openfx.SeNoise', 'noiseType'): 'turbulence',
    ('net.sf.openfx.SeNoise', 'rampType'): 'linear',
    ('net.sf.openfx.ShufflePlugin', 'outputA'): 'A.%s.A' % COLOUR,
    ('net.sf.openfx.ShufflePlugin', 'outputB'): 'B.%s.R' % COLOUR,
    ('net.sf.openfx.ShufflePlugin', 'outputG'): 'B.%s.R' % COLOUR,
    ('net.sf.openfx.ShufflePlugin', 'outputR'): 'B.%s.G' % COLOUR,
    ('net.sf.openfx.TransformPlugin', 'filter'): 'impulse',
}


def off_default(plugin, name, values):
    """The values moved off a default: booleans flipped, numbers and strings
    changed, a choice set to its OFF_CHOICES option (None if it has none)."""
    if isinstance(values, tuple):
        option = OFF_CHOICES.get((plugin, name))
        return None if option is None else ('option', option)
    return [
        (not v) if isinstance(v, bool)
        else v + 1 if isinstance(v, int)
        else v + 0.5 if isinstance(v, float)
        else v + 'X'
        for v in values
    ]


def plain(text):
    """Text without case, spaces or punctuation, to find a name in it."""
    return re.sub(r'\W', '', text.lower())


# The parameters of the table that do not change a conversion on their own,
# and why: (plug-in, parameter), or the parameter for every plug-in
IGNORED = {
    'maskInvert': 'only with a mask (MaskTest, test_cimg_noise_mask)',
    'premultChannel': 'only with premult on',
    'premultInvert': 'only with premult on',
    'skewOrder': 'only with a skew',
    'uniform': 'only with different scales (test_uniform_scale)',
    'transformScaleUniform':
        'only with different scales (test_uniform_scale)',
    'shutter': 'only with motion blur',
    ('net.sf.openfx.TransformPlugin', 'shutterOffset'):
        'only with motion blur',
    ('net.sf.openfx.TransformPlugin', 'downscaleFiltering'):
        'only when the transform scales down',
    ('net.sf.openfx.NoisePlugin', 'color0'): 'only with a ramp',
    ('net.sf.openfx.NoisePlugin', 'p0'): 'only with a ramp',
    ('net.sf.openfx.NoisePlugin', 'p1'): 'only with a ramp',
    ('net.sf.openfx.LensDistortion', 'anamorphicSqueeze'):
        'only with an anamorphic lens (LensDistortionTest)',
    ('net.sf.openfx.LensDistortion', 'anamorphicTwist'):
        'only with an anamorphic lens (LensDistortionTest)',
    ('net.sf.openfx.LensDistortion', 'anamorphicScale'):
        'only with an anamorphic lens (LensDistortionTest)',
    ('net.sf.openfx.LensDistortion', 'asymmetricDistortion'):
        'only with an anamorphic lens (LensDistortionTest)',
    ('fr.inria.openfx.OCIOLookTransform', 'lookCombination'):
        'ignored with a single look (singleLook on)',
}


class OffDefaultsTest(unittest.TestCase):
    """Each parameter of the DEFAULTS table, moved off its default.

    Booleans, numbers and strings are moved by off_default(), choices to
    their OFF_CHOICES option; IGNORED lists the parameters left out, with
    why. A moved parameter changes the .nk text, or the mapping rows that
    name it (a known difference), or the converter refuses it with a reason
    that names it (the node is a placeholder). Parameters that are not in the
    table are not checked.
    """

    @staticmethod
    def emit(plugin, params):
        """The .nk text and the mapping rows of the plug-in with params."""
        version, _, _, labels = DEFAULTS[plugin]
        inputs = {lab: 'Src%d' % i for i, lab in enumerate(labels)}
        nodes = {src: ('host.Read', {}, {}) for src in inputs.values()}
        nodes['N'] = (plugin, params, inputs)
        ctx = with_reads(DefaultsCtx(nodes, {'N': version},
                                     {'N': CURVES.get(plugin, {})}))
        text, conv, _ = nk.emit(ctx, sorted(inputs.values()) + ['N'])
        return text, ' '.join(conv['N'][3]), ctx.used.get('N', set())

    def test_off_defaults(self):
        for plugin, (_, _, params, _) in sorted(DEFAULTS.items()):
            text, rows, _ = self.emit(plugin, params)
            for name in sorted(params):
                if name in IGNORED or (plugin, name) in IGNORED:
                    continue
                values = off_default(plugin, name, params[name])
                self.assertIsNotNone(
                    values, 'no OFF_CHOICES option: %s %s' % (plugin, name))
                with self.subTest(plugin=plugin, parameter=name):
                    text2, rows2, _ = self.emit(
                        plugin, dict(params, **{name: values}))
                    if rows2.startswith('PLACEHOLDER'):
                        # refused: the reason names the parameter
                        self.assertIn(plain(name), plain(rows2))
                        continue
                    self.assertTrue(
                        text2 != text
                        or (rows2 != rows and plain(name) in plain(rows2)),
                        'ignored: %s' % name)


class RowsNameNoProductTest(unittest.TestCase):
    """The mapping rows say "the reference host", never its product's name.

    They go into the committed MAPPING.md files, text about the parity checks;
    paths such as tests/nuke/ may stay.
    """

    def test_rows(self):
        product = re.compile(r'\bnuke(x)?\b', re.I)
        for plugin, (_, _, params, _) in sorted(DEFAULTS.items()):
            variants = [params] + [
                dict(params, **{name: off_default(plugin, name, value)})
                for name, value in sorted(params.items())
                if off_default(plugin, name, value) is not None
            ]
            for variant in variants:
                rows = OffDefaultsTest.emit(plugin, variant)[1]
                with self.subTest(plugin=plugin):
                    self.assertIsNone(
                        product.search(re.sub(r'tests/nuke/\S*', '', rows)),
                        rows)


NOISE = 'net.sf.openfx.NoisePlugin'


def noise_conv(par=1.0, inputs=None, **params):
    """The context and conversion of a NoiseOFX at its defaults, changed.

    inputs maps NoiseOFX's input labels to their sources (host Reads).
    """
    inputs = inputs or {}
    _, _, base, _ = DEFAULTS[NOISE]
    nodes = {src: ('host.Read', {}, {}) for src in inputs.values()}
    nodes['N'] = (NOISE, dict(base, **params), inputs)
    ctx = DefaultsCtx(nodes, {'N': 1}, {})
    ctx.par = par
    return ctx, nk.convert(ctx, 'N')


class NoiseOFXTest(unittest.TestCase):
    """NoiseOFX: its noise size, its Period, its mask and premult channels."""

    def test_size_is_the_noise_size(self):
        # the reference's size is noiseSize, x in pixels (120 canonical is 60
        # pixels at a pixel aspect ratio of 2); NoiseOFX's size, its area, is
        # not read
        ctx, (cls, knobs, _, rows) = noise_conv(2.0, noiseSize=[120.0, 50.0])
        self.assertEqual(cls, 'Noise')
        self.assertEqual(knobs['size'], '{60 50}')
        self.assertNotIn('size', ctx.used['N'])
        self.assertIn('size {60 50} (noiseSize', rows[0])

    def test_pixel_aspect(self):
        # x of the points, the translation and the centre in pixels; the
        # reference applies Rotate and the skews in canonical coordinates,
        # as NoiseOFX does: unchanged
        knobs, _, rows = noise_conv(
            2.0, ramp=('option', 'linear'), p0=[20.0, 30.0],
            p1=[100.0, 40.0], transformTranslate=[10.0, 3.0],
            transformCenter=[8.0, 6.0], transformSkewX=[1.0],
            transformSkewY=[0.25], transformRotate=[30.0])[1][1:]
        self.assertEqual(knobs['p0'], '{10 30}')
        self.assertEqual(knobs['p1'], '{50 40}')
        self.assertEqual(knobs['translate'], '{5 3}')
        self.assertEqual(knobs['center'], '{4 6}')
        self.assertEqual((knobs['skewX'], knobs['skewY'], knobs['rotate']),
                         ('1', '0.25', '30'))
        self.assertEqual(rows[-1], 'approximate (another gradient hash: the'
                         ' same statistics, not the same pattern)')
        self.assertNotIn('pixel aspect', ' '.join(rows))

    def test_period(self):
        for period in ([0, 0, 16], [0, 0, 32], [0, 0, 48]):
            with self.subTest(period=period):
                rows = noise_conv(period=period)[1][3]
                self.assertIn(": the reference's lattice", rows[1])
        for period, contrast in (([0, 0, 0], True), ([0, 0, 8], False),
                                 ([4, 0, 16], False)):
            with self.subTest(period=period):
                rows = noise_conv(period=period)[1][3]
                self.assertIn(': the reference has no period', rows[1])
                self.assertEqual('more contrast' in rows[1], contrast)

    def test_mask_channels(self):
        mask = {'Mask': 'M'}
        for option, channel in (('r', 'rgba.red'),
                                (nk.COLOUR_PLANE + '.G', 'rgba.green'),
                                ('none', 'none')):
            with self.subTest(option=option):
                knobs = noise_conv(inputs=mask, maskChannelMask=(
                    'option', option))[1][1]
                self.assertEqual(knobs['maskChannelMask'], channel)
        # without the Mask input: no mask channel
        self.assertNotIn('maskChannelMask', noise_conv()[1][1])
        knobs = noise_conv(maskChannelInput=('option', 'a'),
                           maskInvert=[True])[1][1]
        self.assertEqual(knobs['maskChannelInput'], 'rgba.alpha')
        self.assertEqual(knobs['invert_mask'], 'true')
        ctx, _ = noise_conv(inputs=mask, maskChannelMask=(
            'option', 'Backward.Motion.U'))
        assert_refused(self, ctx, 'N',
                       'maskChannelMask Backward.Motion.U not converted')

    def test_mask_on_another_plane_refused(self):
        # plane_wrap() would take invert_mask off the Noise: refused
        _, _, base, _ = DEFAULTS[NOISE]
        for label in ('Source', None):
            with self.subTest(plane=label):
                nodes = {'M': ('host.Read', {}, {}),
                         'N': (NOISE, dict(base, maskInvert=[True]),
                               {'Mask': 'M'})}
                ctx = DefaultsCtx(nodes, {'N': 1}, {})
                ctx.planes = {('N', label): 'depth'}
                assert_refused(self, ctx, 'N', 'NoiseOFX mask with planes')

    def test_inject(self):
        knobs, _, rows = noise_conv(inputs={'Mask': 'M'},
                                    inject=[True])[1][1:]
        self.assertEqual(knobs['inject'], 'true')
        self.assertIn('inject', rows[2])
        # without a mask, nothing is written into mask.a: no inject
        self.assertNotIn('inject', noise_conv(inject=[True])[1][1])
        self.assertNotIn('inject', noise_conv()[1][1])

    def test_premult_channels(self):
        for chans, value in (('RGBA', 'rgba'), ('RGB', 'rgb'), ('A', 'alpha'),
                             ('RG', '{rgba.red rgba.green}')):
            with self.subTest(premult=chans):
                params = {'premult' + c: [True] for c in chans}
                self.assertEqual(noise_conv(**params)[1][1]['premult'], value)
        self.assertNotIn('premult', noise_conv()[1][1])

    def test_uniform_scale(self):
        knobs = noise_conv(transformScale=[2.0, 0.5],
                           transformScaleUniform=[True])[1][1]
        self.assertEqual(knobs['scale'], '2')

    def test_mask_wiring(self):
        # the Mask is the reference Noise's input 1, which it applies itself,
        # in the free edition too: "inputs 2", no Keymix group
        _, _, base, _ = DEFAULTS[NOISE]
        for inputs, pushes in (({'Source': 'S', 'Mask': 'M'},
                                'push $NM\npush $NS\n'),
                               ({'Mask': 'M'}, 'push $NM\npush 0\n')):
            with self.subTest(inputs=sorted(inputs)):
                nodes = {src: ('host.Read', {}, {}) for src in inputs.values()}
                nodes['N'] = (NOISE, base, inputs)
                ctx = with_reads(DefaultsCtx(nodes, {'N': 1}, {}))
                ctx.non_commercial = True
                text = nk.emit(ctx, sorted(inputs.values()) + ['N'])[0]
                self.assertIn(pushes + 'Noise {\n inputs 2\n', text)
                self.assertNotIn('Group', text)
                self.assertNotIn('Keymix', text)


GRAIN = 'net.sf.openfx.GrainPlugin'


def grain_conv(par=1.0, **params):
    """The context and conversion of a GrainOFX at its defaults, changed."""
    _, _, base, _ = DEFAULTS[GRAIN]
    ctx = DefaultsCtx({'N': (GRAIN, dict(base, **params), {})}, {'N': 1}, {})
    ctx.par = par
    return ctx, nk.convert(ctx, 'N')


class GrainTest(unittest.TestCase):
    """GrainOFX: the reference's Grain2, its knobs one to one."""

    def test_knobs(self):
        params = dict(seed=[7], black=[0.01, 0.02, 0.03],
                      minimum=[0.0, 0.0, 0.001], maskGrain=[False],
                      maskInvert=[True])
        for c, size, irregularity, intensity in (
                ('red', [1.0, 1.5], 0.1, 0.2), ('green', [2.0, 2.5], 0.2, 0.3),
                ('blue', [3.0, 3.5], 0.3, 0.4)):
            params['%sSize' % c] = size
            params['%sIrregularity' % c] = [irregularity]
            params['%sIntensity' % c] = [intensity]
        knobs = grain_conv(**params)[1][1]
        self.assertEqual(knobs['seed'], '7')
        self.assertEqual(
            [(knobs[c + '_size'], knobs[c + '_i'], knobs[c + '_m'])
             for c in ('red', 'green', 'blue')],
            [('{1 1.5}', '0.1', '0.2'), ('{2 2.5}', '0.2', '0.3'),
             ('{3 3.5}', '0.3', '0.4')])
        self.assertEqual(knobs['black'], '{0.01 0.02 0.03}')
        self.assertEqual(knobs['minimum'], '{0 0 0.001}')
        self.assertEqual((knobs['maskgrain'], knobs['maskinvert']),
                         ('false', 'true'))
        self.assertNotIn('presets', knobs)

    def test_anamorphic_size(self):
        # the width in pixels is the canonical width over the pixel aspect
        # ratio (8 canonical is 4 pixels at 2); the height is unchanged
        _, (cls, knobs, labels, rows) = grain_conv(
            2.0, redSize=[8.0, 3.0], greenSize=[2.0, 2.0],
            blueSize=[-6.0, 4.0])
        self.assertEqual((cls, labels), ('Grain2', {0: 'Source'}))
        self.assertEqual(knobs['red_size'], '{4 3}')
        self.assertEqual(knobs['green_size'], '{1 2}')
        self.assertEqual(knobs['blue_size'], '{-3 4}')
        self.assertIn('size {4 3} {1 2} {-3 4} (x in pixels)', rows[0])
        # at a pixel aspect ratio of 1, the sizes as they are
        knobs = grain_conv(redSize=[8.0, 3.0])[1][1]
        self.assertEqual(knobs['red_size'], '{8 3}')
        self.assertEqual(knobs['green_size'], '2.9')

    def test_presets_row(self):
        rows = grain_conv(presets=('option', 'kodak5279'))[1][3]
        self.assertIn('presets kodak5279: not written', rows[1])


class FilterNamesTest(unittest.TestCase):
    """The filter of CornerPin and LensDistortion, by its reference name."""

    def test_cornerpin(self):
        plugin = 'net.sf.openfx.CornerPinPlugin'
        for fid, name in nk.REF_FILTERS.items():
            with self.subTest(filter=fid):
                knobs = at_defaults(plugin, filter=('option', fid))[1]
                self.assertEqual(knobs['filter'], name)
        refused_at_defaults(self, 'filter box not converted', plugin,
                            filter=('option', 'box'))

    def test_lensdistortion_default_only(self):
        # version 5 leaves the reference's default filter, version 4 names it
        plugin = 'net.sf.openfx.LensDistortion'
        self.assertNotIn('filter', lens_knobs(at_defaults(plugin)))
        _, _, base, _ = DEFAULTS[plugin]
        ctx = DefaultsCtx({'N': (plugin, base, {})}, {'N': 4}, {})
        self.assertEqual(lens_knobs(nk.convert(ctx, 'N'))['filter'], 'cubic')
        refused_at_defaults(self, 'filter keys not converted', plugin,
                            filter=('option', 'keys'))


def lens_knobs(conv):
    """The knobs of the reference node in a converted LensDistortion."""
    (_, _, knobs, _), = [e for e in conv[1]['_g'].nodes if e[0] == 'lens']
    return knobs


class LensDistortionTest(unittest.TestCase):
    """Version 5 as the reference's LensDistortion2; each version's domain."""

    @staticmethod
    def conv(version, **params):
        plugin = 'net.sf.openfx.LensDistortion'
        _, _, base, _ = DEFAULTS[plugin]
        nodes = {'S': ('host.Read', {}, {}),
                 'N': (plugin, dict(base, **params), {'Source': 'S'})}
        ctx = DefaultsCtx(nodes, {'N': version}, {})
        return nk.convert(ctx, 'N')

    def test_version_5_knobs(self):
        # the knobs of openfx-misc's parity cases (tests/nuke/cases)
        anamorphic = dict(lens=('option', 'anamorphic'), k1=[0.1], k2=[0.05],
                          center=[0.1, 0.2], anamorphicSqueeze=[2.0],
                          anamorphicTwist=[20.0], anamorphicScale=[1.2, 0.9],
                          asymmetricDistortion=[0.1, 0.05],
                          direction=('option', 'Distort'))
        conv = self.conv(5, **anamorphic)
        knobs, rows = lens_knobs(conv), conv[3]
        self.assertEqual(knobs, {
            'output': 'Redistort', 'distortionDenominator0': '0.1',
            'distortionDenominator1': '0.05', 'centre': '{0.1 0.2}',
            'lens': 'Anamorphic', 'anamorphicSqueeze': '2',
            'anamorphicTwist': '20', 'anamorphicScale': '{1.2 0.9}',
            'distortionDenominatorX00': '0.1',
            'distortionDenominatorY00': '0.05'})
        self.assertIn('input format', rows[1])
        # a spherical lens ignores the anamorphic parameters, as in the plug-in
        anamorphic['lens'] = ('option', 'spherical')
        knobs = lens_knobs(self.conv(5, **anamorphic))
        self.assertEqual(knobs['lens'], 'Spherical')
        self.assertNotIn('anamorphicSqueeze', knobs)

    def test_domain(self):
        # a Reformat to the project format first, in every case: the region of
        # definition (version 2, or Use Source RoD on), or the input format,
        # which below a TiledRead is the last tile's in the reference
        for version, use_rod, domain in (
                (5, True, 'Use Source RoD (useRoD) on: '),
                (5, False, 'version 5, Use Source RoD (useRoD) off: both'),
                (4, True, 'Use Source RoD (useRoD) on: '),
                (4, False, 'version 4, Use Source RoD (useRoD) off: both'),
                (2, False, 'version 2: ')):
            with self.subTest(version=version, useRoD=use_rod):
                got, knobs, _, rows = self.conv(version, useRoD=[use_rod])
                self.assertEqual(got, 'GroupBody')
                self.assertEqual(
                    [c for _, c, _, _ in knobs['_g'].nodes],
                    ['Reformat',
                     'LensDistortion2' if version >= 5 else 'LensDistortion'])
                self.assertIn('Reformat to the project format', rows[-2])
                self.assertTrue(rows[-2].startswith(domain), rows[-2])


if __name__ == '__main__':
    unittest.main()
