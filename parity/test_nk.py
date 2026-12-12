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
"""Unit checks of nk.py on synthetic nodes: python3 -I parity/test_nk.py.

The context here is the smallest one that nk.py's interface needs: constant
parameter values, given per node, with no host behind them.
"""

import os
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
    ratio, which the context applies to CANONICAL_XY.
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
        canonical = nk.CANONICAL_XY.get(self.plugin(node), ())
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


TRANSFORM = {
    'translate': [0.0, 0.0],
    'center': [320.0, 240.0],
    'scale': [1.0, 1.0],
    'rotate': [0.0],
    'skewX': [0.0],
    'skewY': [0.0],
    'skewOrder': ('option', 'XY'),
    'filter': ('option', 'Cubic'),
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

    def test_center_x_in_pixels(self):
        # 320 canonical is 300 pixels at a pixel aspect ratio of 16/15
        knobs = nk.conv_transform(transform_ctx(16 / 15), 'Transform1')[1]
        self.assertEqual(knobs['center'], '{300 240}')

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


def senoise_ctx(rotate):
    """A context with one fBm SeNoise (10 octaves, gain 0.32) at X/Y Rotate."""
    params = {
        'noiseType': ('option', 'fbm'),
        'noiseColored': [False],
        'noiseSize': [9.0, 9.0],
        'noiseZ': [0.0],
        'fbmOctaves': [10],
        'fbmGain': [0.32],
        'fbmLacunarity': [2.0],
        'XRotate': [rotate],
        'YRotate': [rotate],
        'transformTranslate': [0.0, 0.0],
        'transformRotate': [0.0],
        'transformScale': [1.0, 1.0],
        'transformCenter': [0.0, 0.0],
    }
    return DictCtx({'SeNoise1': ('net.sf.openfx.SeNoise', params, {})})


class SeNoiseTest(unittest.TestCase):
    """The histogram table is used only at the parameters it was measured at."""

    def classes(self, rotate):
        group = nk.conv_senoise(senoise_ctx(rotate), 'SeNoise1')[1]['_g']
        return [cls for _, cls, _, _ in group.nodes]

    def test_measured_rotation_uses_the_table(self):
        self.assertEqual(self.classes(27.0), ['Noise', 'ColorLookup'])

    def test_other_rotation_keeps_the_grade(self):
        self.assertEqual(self.classes(45.0), ['Noise', 'Grade'])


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
        with self.assertRaisesRegex(ValueError, 'mask not converted: R'):
            nk.emit(ctx, ['Src', 'Matte', 'R'])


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
        with self.assertRaises(ValueError):
            nk.convert(ctx, 'M')

    def test_unchecked_b_with_mix(self):
        with self.assertRaises(ValueError):
            nk.convert(merge_ctx(BChannelsR=[False], mix=[0.5]), 'M')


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


if __name__ == '__main__':
    unittest.main()
