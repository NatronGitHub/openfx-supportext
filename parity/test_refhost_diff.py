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
checked on synthetic input. The check of diff_row() needs numpy and is
skipped without it.
"""

import argparse
import contextlib
import io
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


if __name__ == '__main__':
    unittest.main()
