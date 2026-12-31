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
"""Unit checks of refhost_diff.py and refhost.py: python3 -I
parity/test_refhost_diff.py.

They need neither the reference host nor OpenImageIO: the .nk parsers, the
bake of the Roto curves, the summaries of the differences and the runner are
checked on synthetic input. The check of diff_row() needs numpy, and that of
same_pixels() numpy and OpenImageIO: they are skipped without them.
"""

import argparse
import contextlib
import io
import json
import math
import os
import stat
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import refhost  # pylint: disable=wrong-import-position
import refhost_diff as rd  # pylint: disable=wrong-import-position

try:
    import numpy as np
except ImportError:
    np = None
try:
    import OpenImageIO as oiio
except ImportError:
    oiio = None

NK = '''Root {
 inputs 0
 name /tmp/x.nk
}
Read {
 inputs 0
 file "@NK_DIR@/a.exr"
 name Read1
 xpos 10
 ypos -20
}
Group {
 name Grade1
 xpos 10
 ypos 40
}
 Input {
  inputs 0
  name Input1
 }
 Read {
  inputs 0
  name Inner
 }
 Roto {
  name InnerRoto
 }
end_group
Roto {
 output alpha
 name Roto1
}
Roto {
 curves {{baked}}
 name Roto2
}
'''


class ParserTest(unittest.TestCase):
    """The .nk parsers see the top-level nodes, not those in a Group."""

    def test_parse_frames(self):
        self.assertEqual(rd.parse_frames('1-3,7'), [1, 2, 3, 7])
        self.assertEqual(rd.parse_frames('5'), [5])

    def test_node_classes(self):
        self.assertEqual(
            rd.node_classes(NK),
            {
                'Read1': 'Read',
                'Grade1': 'Group',
                'Roto1': 'Roto',
                'Roto2': 'Roto',
            },
        )

    def test_node_positions(self):
        self.assertEqual(
            rd.node_positions(NK), {'Read1': (10, -20), 'Grade1': (10, 40)}
        )

    def test_read_nodes(self):
        self.assertEqual(rd.read_nodes(NK), ['Read1', 'Grade1'])

    def test_rotos(self):
        names = [n for n, _, _ in rd.roto_blocks(NK)]
        self.assertEqual(names, ['InnerRoto', 'Roto1', 'Roto2'])
        self.assertEqual(rd.baked_rotos(NK), ['Roto2'])

    def test_bake_curves(self):
        out = rd.bake_curves(NK, {'Roto1': '{new}', 'Roto2': '{other}'})
        self.assertIn(' output alpha\n curves {{new}}\n name Roto1\n', out)
        self.assertIn(' curves {{baked}}\n name Roto2\n', out)
        self.assertNotIn('{other}', out)
        with self.assertRaises(refhost.RefhostError):
            rd.bake_curves(NK, {'Nope': '{}'})


def row(frame, mean, top, nonfinite=(0, 0, 0, 0)):
    return {
        'frame': frame,
        'mean': list(mean),
        'max': list(top),
        'nonfinite': list(nonfinite),
    }


class SummaryTest(unittest.TestCase):
    """worst(), extra_note() and the measured column of MAPPING.md."""

    def test_worst(self):
        rows = [
            row(1, (1e-3, 0, 0, 0), (2e-3, 0, 0, 0)),
            row(2, (0, 0, 4e-3, 1e-4), (0, 0, 5e-3, 3e-4), (0, 2, 0, 1)),
            {'frame': 3, 'missing': 'test'},
        ]
        self.assertEqual(rd.worst(rows), (4e-3, 5e-3, 1e-4, 3e-4, 3))
        self.assertIsNone(rd.worst([{'frame': 1, 'missing': 'ref'}]))
        self.assertEqual(rd.missing_frames(rows), [3])

    def test_worst_nan(self):
        w = rd.worst([row(1, (math.nan, 0, 0, 0), (1, 0, 0, 0))])
        self.assertTrue(math.isnan(w[0]))
        self.assertEqual(w[1], 1)

    def test_extra_note(self):
        self.assertEqual(rd.extra_note(0, []), '')
        self.assertEqual(rd.extra_note(2, []), ' (2 non-finite mismatches)')
        self.assertEqual(
            rd.extra_note(1, [3, 4]),
            ' (1 non-finite mismatches; frames 3, 4 missing)',
        )

    def test_fill_mapping(self):
        with tempfile.TemporaryDirectory() as work:
            mapping = os.path.join(work, 'in.md')
            with open(mapping, 'w', encoding='utf-8') as f:
                f.write(
                    '| node | class | difference |\n'
                    '| --- | --- | --- |\n'
                    '| A | Grade | {diff:A} |\n'
                    '| B | Blur | {diff:B} |\n'
                    '| C | Roto | {diff:C} |\n'
                )
            args = argparse.Namespace(mapping=mapping, work=work)
            rd.fill_mapping(
                args,
                {
                    'A': [row(1, (1e-3, 0, 0, 0), (2e-3, 0, 0, 0))],
                    'B': [
                        row(1, (0, 0, 0, 0), (0, 0, 0, 0), (1, 0, 0, 0)),
                        {'frame': 2, 'missing': 'ref'},
                    ],
                },
            )
            with open(os.path.join(work, 'MAPPING.md'), encoding='utf-8') as f:
                lines = f.read().splitlines()
        self.assertEqual(
            lines[2],
            '| A | Grade | RGB 1.0e-03 / 2.0e-03, A 0.0e+00 / 0.0e+00 |',
        )
        self.assertEqual(
            lines[3],
            '| B | Blur | RGB 0.0e+00 / 0.0e+00, A 0.0e+00 / 0.0e+00'
            ' (1 non-finite mismatches; frame 2 missing) |',
        )
        self.assertEqual(lines[4], '| C | Roto | {diff:C} |')


@unittest.skipIf(np is None, 'numpy is not installed')
class DiffRowTest(unittest.TestCase):
    """diff_row() keeps the non-finite pixels out of the differences."""

    def test_nonfinite(self):
        a = np.zeros((1, 3, 4), np.float32)
        b = np.zeros((1, 3, 4), np.float32)
        a[0, 0, 0], b[0, 0, 0] = np.nan, np.nan  # equal
        a[0, 1, 0] = np.inf  # mismatch
        a[0, 2, 1], b[0, 2, 1] = 0.5, 0.25
        r = rd.diff_row(1, 'test', (a, True), (b, True))
        self.assertEqual(r['nonfinite'], [1, 0, 0, 0])
        self.assertEqual(r['max'], [0.0, 0.25, 0.0, 0.0])
        self.assertAlmostEqual(r['mean'][1], 0.25 / 3)
        self.assertEqual(r['alpha'], [True, True])


class RunnerTest(unittest.TestCase):
    """refhost.run() and run_checked() through a fake $REFHOST_RUN."""

    def setUp(self):
        self.saved = os.environ.get('REFHOST_RUN')

    def tearDown(self):
        if self.saved is None:
            os.environ.pop('REFHOST_RUN', None)
        else:
            os.environ['REFHOST_RUN'] = self.saved

    def test_unset(self):
        os.environ.pop('REFHOST_RUN', None)
        with self.assertRaises(refhost.RefhostError):
            refhost.run('x.py', 'x.log', 10)

    def test_run(self):
        with tempfile.TemporaryDirectory() as d:
            runner = os.path.join(d, 'run')
            with open(runner, 'w', encoding='utf-8') as f:
                f.write(
                    '#!/bin/sh\necho "$1 $REFHOST_TIMEOUT" > "$2"\nexit 3\n'
                )
            os.chmod(runner, stat.S_IRWXU)
            os.environ['REFHOST_RUN'] = runner
            log = os.path.join(d, 'log')
            self.assertEqual(refhost.run('s.py', log, 42), 3)
            with open(log, encoding='utf-8') as f:
                self.assertEqual(f.read(), 's.py 42\n')

    def runner(self, d, body):
        """Makes d/run the fake $REFHOST_RUN, a shell script of body."""
        runner = os.path.join(d, 'run')
        with open(runner, 'w', encoding='utf-8') as f:
            f.write('#!/bin/sh\n' + body)
        os.chmod(runner, stat.S_IRWXU)
        os.environ['REFHOST_RUN'] = runner

    def test_checked(self):
        with tempfile.TemporaryDirectory() as d:
            log = os.path.join(d, 'log')
            self.runner(d, 'echo DONE > "$2"\n')
            refhost.run_checked('s.py', log, 10, 'tool', 'it')
            for body in ('echo DONE > "$2"\nexit 3\n',
                         'echo crashed > "$2"\n'):
                self.runner(d, body)
                with self.assertRaises(SystemExit) as e:
                    refhost.run_checked('s.py', log, 10, 'tool', 'it')
                self.assertIn('tool: the reference render of it failed',
                              str(e.exception))
                self.assertIn(log, str(e.exception))
            os.environ.pop('REFHOST_RUN', None)
            with self.assertRaises(SystemExit) as e:
                refhost.run_checked('s.py', log, 10, 'tool', 'it')
            self.assertIn('tool: set REFHOST_RUN', str(e.exception))


class ProbeImagesTest(unittest.TestCase):
    """A probe run first removes the images that it will write."""

    def test_stale_images_removed(self):
        with tempfile.TemporaryDirectory() as d:
            nk, out = os.path.join(d, 'x.nk'), os.path.join(d, 'out')
            with open(nk, 'w', encoding='utf-8') as f:
                f.write(NK)
            os.makedirs(out)
            stale = ['ref_Read1.0001.exr', 'ref_Grade1.0002.exr']
            kept = ['ref_Roto1.0001.exr', 'ref_Read1.0003.exr']
            for name in stale + kept:
                with open(os.path.join(out, name), 'w', encoding='utf-8'):
                    pass
            args = argparse.Namespace(
                work=d, nk=nk, nknc=None, roto=os.path.join(d, 'r.json'),
                tiles='t.json', ocio='c.ocio', project_dir=d, width=8,
                height=8, non_commercial=True, timeout=10)
            # a reference run whose probes all fail: they write nothing
            runner = os.path.join(d, 'run')
            with open(runner, 'w', encoding='utf-8') as f:
                f.write('#!/bin/sh\necho LOADER DONE > "$2"\n')
            os.chmod(runner, stat.S_IRWXU)
            # no tiles or OCIO copy to make
            prepared = {'key': (d, 't.json', 'c.ocio'), 'inputs': (d, 'c.ocio')}
            with mock.patch.dict(os.environ, {'REFHOST_RUN': runner}), \
                    mock.patch.dict(rd._PREPARED, prepared, clear=True), \
                    contextlib.redirect_stdout(io.StringIO()):
                rc = rd.run_loader(args, 'probe', ['Read1', 'Grade1'],
                                   [1, 2], 'ref.log')
            self.assertEqual(rc, 0)
            self.assertEqual(sorted(os.listdir(out)), sorted(kept))


def text_same(path_a, path_b, width, height):
    """same_pixels() for images written as text: the same text."""
    del width, height
    if not (os.path.exists(path_a) and os.path.exists(path_b)):
        return False
    with open(path_a, encoding='utf-8') as fa:
        with open(path_b, encoding='utf-8') as fb:
            return fa.read() == fb.read()


class ReprobeTest(unittest.TestCase):
    """A probe whose first image is the previous probe's last: probed alone."""

    # Blur's frame 1 is Glow's frame 2 (stale); NoOp is a pass-through of
    # Blur, whose frame 2 it legitimately repeats; Grade's frame 1 differs
    # from NoOp's frame 2
    BATCH = {'Glow': ['g1', 'g2'], 'Blur': ['g2', 'b2'], 'NoOp': ['b2', 'b2'],
             'Grade': ['x1', 'x2']}
    ALONE = {'Blur': 'b1', 'NoOp': 'b2'}

    def run_probes(self, work, step):
        """Runs step() with a fake reference host that writes text images.

        The first loader run writes BATCH, the next ones ALONE's image of the
        node they probe. Returns the loader calls and the printed text.
        """
        out = os.path.join(work, 'out')
        os.makedirs(out, exist_ok=True)

        def write(name, fr, text):
            path = os.path.join(out, 'ref_%s.%04d.exr' % (name, fr))
            with open(path, 'w', encoding='utf-8') as f:
                f.write(text)

        calls = []

        def fake_run_loader(args, mode, nodes, frames, log):
            del args
            calls.append((nodes, frames, log))
            if len(calls) == 1:
                for name in nodes:
                    for fr, text in zip(frames, self.BATCH[name]):
                        write(name, fr, text)
            else:
                write(nodes[0], frames[0], self.ALONE[nodes[0]])
            return 0

        with mock.patch.object(rd, 'run_loader', fake_run_loader), \
                mock.patch.object(rd, 'same_pixels', text_same), \
                contextlib.redirect_stdout(io.StringIO()) as log:
            step()
        return calls, log.getvalue()

    def read(self, work, name, fr):
        path = os.path.join(work, 'out', 'ref_%s.%04d.exr' % (name, fr))
        with open(path, encoding='utf-8') as f:
            return f.read()

    def test_stale_first_frame_reprobed(self):
        with tempfile.TemporaryDirectory() as d:
            args = argparse.Namespace(work=d, width=8, height=8)
            result = {}

            def step():
                rd.run_loader(args, 'open', list(self.BATCH), [1, 2], 'r.log')
                result['retries'] = rd.reprobe_stale(
                    args, 'open', list(self.BATCH), [1, 2])

            calls, log = self.run_probes(d, step)
            # Grade, whose frame 1 differs from NoOp's frame 2, is left alone
            self.assertEqual(calls[1:], [
                (['Blur'], [1], 'ref_retry_Blur.log'),
                (['NoOp'], [1], 'ref_retry_NoOp.log'),
            ])
            self.assertEqual(result['retries'], {
                'Blur': {'previous': 'Glow', 'frame': 1, 'alone': 'differs'},
                'NoOp': {'previous': 'Blur', 'frame': 1, 'alone': 'same'},
            })
            self.assertIn('RETRY Blur', log)
            self.assertNotIn('RETRY Grade', log)
            # both new images are kept, the same one included
            self.assertEqual(self.read(d, 'Blur', 1), 'b1')
            self.assertEqual(self.read(d, 'NoOp', 1), 'b2')
            self.assertEqual(self.read(d, 'Grade', 1), 'x1')

    def test_retries_recorded(self):
        # the ref step writes retries.json, and the cmp step's MAPPING.md
        # notes the retry in the node's row
        with tempfile.TemporaryDirectory() as d:
            nk, roto = os.path.join(d, 'x.nk'), os.path.join(d, 'r.json')
            mapping = os.path.join(d, 'in.md')
            for path, text in ((nk, NK), (roto, '{}'), (mapping, (
                    '| node | class | difference |\n'
                    '| --- | --- | --- |\n'
                    '| Blur | Blur | {diff:Blur} |\n'
                    '| Grade | Grade | {diff:Grade} |\n'))):
                with open(path, 'w', encoding='utf-8') as f:
                    f.write(text)
            args = argparse.Namespace(
                work=d, nk=nk, nknc=None, roto=roto, non_commercial=False,
                mapping=mapping, width=8, height=8)
            self.run_probes(d, lambda: rd.run_ref(args, list(self.BATCH),
                                                   [1, 2]))
            with open(os.path.join(d, 'retries.json'), encoding='utf-8') as f:
                self.assertEqual(sorted(json.load(f)), ['Blur', 'NoOp'])
            same = row(1, (0, 0, 0, 0), (0, 0, 0, 0))
            rd.fill_mapping(args, {'Blur': [same], 'Grade': [same]})
            with open(os.path.join(d, 'MAPPING.md'), encoding='utf-8') as f:
                lines = f.read().splitlines()
        self.assertIn('(frame 1 probed again alone: the batch gave the pixels'
                      ' of Glow; alone, another image, kept)', lines[2])
        self.assertNotIn('probed again', lines[3])


@unittest.skipIf(np is None or oiio is None, 'needs numpy and OpenImageIO')
class SamePixelsTest(unittest.TestCase):
    """same_pixels() on EXR files: NaN equal, any other difference not."""

    def write(self, path, pixels):
        spec = oiio.ImageSpec(4, 3, pixels.shape[2], 'float')
        buf = oiio.ImageBuf(spec)
        buf.set_pixels(oiio.ROI(), np.ascontiguousarray(pixels))
        self.assertTrue(buf.write(path), buf.geterror())

    def test_same_pixels(self):
        base = np.full((3, 4, 4), 0.5, np.float32)
        base[0, 0, 0] = np.nan
        changed = base.copy()
        changed[2, 3, 1] += 1e-6
        rgb_a0 = base.copy()
        rgb_a0[:, :, 3] = 0.0
        with tempfile.TemporaryDirectory() as d:
            paths = {}
            for name, pixels in (('a', base), ('b', base.copy()),
                                 ('changed', changed), ('alpha0', rgb_a0),
                                 ('rgb', rgb_a0[:, :, :3].copy())):
                paths[name] = os.path.join(d, name + '.exr')
                self.write(paths[name], pixels)
            missing = os.path.join(d, 'missing.exr')
            for other, same in (('b', True), ('changed', False)):
                with self.subTest(other=other):
                    self.assertEqual(
                        rd.same_pixels(paths['a'], paths[other], 4, 3), same)
            # an RGBA image with alpha 0 is not an RGB image
            self.assertFalse(
                rd.same_pixels(paths['alpha0'], paths['rgb'], 4, 3))
            self.assertFalse(rd.same_pixels(paths['a'], missing, 4, 3))


if __name__ == '__main__':
    unittest.main()
