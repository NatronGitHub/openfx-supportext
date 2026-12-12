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
    """

    converters = {}
    planes_handled = set()

    def __init__(self, nodes, par=1.0, non_commercial=False):
        self.nodes = nodes
        self.par = par
        self.non_commercial = non_commercial
        self.used = {}
        self.layers = {}
        self.placeholders = []
        self.tiles = []

    def p(self, node, name):
        self.used.setdefault(node, set()).add(name)
        return self.nodes[node][1].get(name)

    def _scale(self, node, name, dim):
        canonical = nk.CANONICAL_XY.get(self.plugin(node), ())
        return 1.0 / self.par if dim == 0 and name in canonical else 1.0

    def v(self, node, name, dim=0):
        e = self.p(node, name)
        if e is None or isinstance(e[0], str):
            return None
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
        return None

    def plane(self, node, label):
        return None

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
        out = nk.layout(text, {'D': {'x': 0, 'y': 0, 'w': 104, 'h': 30}}, {}, 104)
        self.assertIn(' xpos 34\n ypos 6\n', out)


if __name__ == '__main__':
    unittest.main()
