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
"""Unit checks of rows_compat.py: python3 -I parity/test_rows_compat.py.

They need no reference host: the transforms of the scenes (Transform,
CornerPin2D and Card3D, output to source in pixels) are checked against
points mapped by hand and against one another, the source expressions
against numpy, and the render step through a fake $REFHOST_RUN. All but the
render step need numpy, and are skipped without it.
"""

import contextlib
import io
import json
import os
import stat
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rows_compat as rc  # pylint: disable=wrong-import-position

try:
    import numpy as np
except ImportError:
    np = None


def apply(h, x, y):
    """The point (x, y) mapped through the homography h."""
    p = np.asarray(h, float) @ np.array([x, y, 1.])
    return p[0] / p[2], p[1] / p[2]


@unittest.skipIf(np is None, 'numpy is missing')
class TransformTest(unittest.TestCase):
    """transform_h(): the Transform's inverse, on points mapped by hand."""

    def check(self, knobs, par, mapped):
        h = rc.transform_h(knobs, par)
        for (x, y), (u, v) in mapped:
            np.testing.assert_allclose(apply(h, x, y), (u, v), atol=1e-12)

    def test_translate(self):
        # in pixels, whatever the pixel aspect ratio
        for par in (1., 2.):
            self.check({'translate': [3, -2]}, par,
                       [((0, 0), (-3, 2)), ((10, 5), (7, 7))])

    def test_scale(self):
        # a scale of 2 about (16, 8): the output pixel (20, 10) comes from
        # half as far from the centre
        self.check({'scale': 2, 'center': [16, 8]}, 1.,
                   [((16, 8), (16, 8)), ((20, 10), (18, 9))])
        self.check({'scale': [2, .5], 'center': [0, 0]}, 1.,
                   [((4, 4), (2, 8))])

    def test_rotate(self):
        # 90 degrees counterclockwise (y up) about (16, 16): the output
        # point above the centre comes from its right
        self.check({'rotate': 90, 'center': [16, 16]}, 1.,
                   [((16, 16), (16, 16)), ((16, 20), (20, 16)),
                    ((12, 16), (16, 20))])


@unittest.skipIf(np is None, 'numpy is missing')
class HomographyTest(unittest.TestCase):
    """homography(): four point pairs, and the inverse."""

    H = (np.array([[1.2, .1, 3.], [-.2, .9, 1.], [.01, -.02, 1.]])
         if np is not None else None)
    SRC = [(0, 0), (64, 0), (64, 48), (0, 48)]

    def test_pairs(self):
        dst = [apply(self.H, x, y) for x, y in self.SRC]
        h = rc.homography(self.SRC, dst)
        np.testing.assert_allclose(h, self.H, rtol=1e-9, atol=1e-12)
        for (x, y), (u, v) in zip(self.SRC, dst):
            np.testing.assert_allclose(apply(h, x, y), (u, v), atol=1e-9)

    def test_inverse(self):
        dst = [apply(self.H, x, y) for x, y in self.SRC]
        hi = np.linalg.inv(self.H)
        np.testing.assert_allclose(rc.homography(dst, self.SRC),
                                   hi / hi[2, 2], rtol=1e-9, atol=1e-12)


@unittest.skipIf(np is None, 'numpy is missing')
class Card3DTest(unittest.TestCase):
    """card3d_h(): the card at its defaults, turned, pushed back, tilted."""

    def test_defaults(self):
        # the card at Z = -1 with a lens of aperture / focal 1 fills the
        # format exactly: the identity, whatever the pixel aspect ratio
        for par in (1., rc.PAR1615):
            np.testing.assert_allclose(rc.card3d_h({}, 32, 24, par),
                                       np.eye(3), atol=1e-12)

    def test_rotate_z(self):
        # a turn of the card in its plane is a Transform's rotation about
        # the format's centre, exact at the quarter turns
        for th in (30, 90, 180):
            np.testing.assert_allclose(
                rc.card3d_h({'rotate': [0, 0, th]}, 32, 32, 1.),
                rc.transform_h({'rotate': th, 'center': [16, 16]}, 1.),
                atol=1e-12)
        self.assertEqual(rc.card3d_h({'rotate': [0, 0, 90]}, 32, 32, 1.)
                         .tolist()[2], [0., 0., 1.])

    def test_depth(self):
        # twice as far, half as large, about the centre
        np.testing.assert_allclose(
            rc.card3d_h({'translate': [0, 0, -2]}, 32, 32, 1.),
            rc.transform_h({'scale': .5, 'center': [16, 16]}, 1.),
            atol=1e-12)

    def test_rotate_y(self):
        # a tilt about the vertical axis is a perspective that keeps the
        # centre and the horizontal line through it
        h = rc.card3d_h({'rotate': [0, 20, 0]}, 32, 32, 1.)
        self.assertGreater(abs(h[2, 0]), 1e-3)
        np.testing.assert_allclose(apply(h, 16, 16), (16, 16), atol=1e-12)
        for x in (0, 8, 24, 32):
            self.assertAlmostEqual(apply(h, x, 16)[1], 16, places=12)


@unittest.skipIf(np is None, 'numpy is missing')
class ExpressionTest(unittest.TestCase):
    """_npexpr(): the jobs' source expressions, against numpy."""

    def test_expressions(self):
        ys, xs = np.mgrid[0:24, 0:20].astype(float)
        env = {'fmod': np.fmod, 'floor': np.floor, 'x': xs, 'y': ys,
               'inf': np.inf, 'nan': np.nan, 'np': np}
        check = np.fmod(np.floor(xs / 4) + np.floor(ys / 4), 2)
        at = (xs == 13) & (ys == 13)
        nxt = (xs == 14) & (ys == 13)
        cases = [
            ('(x + 0.5) / 32', (xs + .5) / 32),
            ('x == 7 ? 1 : 0', (xs == 7).astype(float)),
            ('(x == 16 && y == 16) ? 1 : 0',
             ((xs == 16) & (ys == 16)).astype(float)),
            (rc.CHECK, check),
            ('-0.25 + 1.75 * ' + rc.CHECK, -.25 + 1.75 * check),
            ('0.5', np.full(xs.shape, .5)),
            # the job inf's sources: inf and nan, three operands of &&, a
            # ternary in parentheses
            (rc.INF_SOURCES[0][1], np.where(at, np.inf, 0.)),
            (rc.INF_SOURCES[1][1], np.where(at | nxt, np.inf, 0.)),
            (rc.INF_SOURCES[4][1],
             np.where(at, np.inf, np.where(nxt, -np.inf, 0.))),
            (rc.INF_SOURCES[5][1], np.where(at, np.nan, 0.)),
        ]
        for e, want in cases:
            with self.subTest(e=e):
                # pylint: disable-next=eval-used
                got = np.broadcast_to(eval(rc._npexpr(e), env), xs.shape)
                np.testing.assert_array_equal(got, want)

    def test_inf_job(self):
        sc = rc.inf_scenes()
        self.assertEqual(len(sc), len(rc.INF_SOURCES)
                         * (len(rc.INF_TRANSFORMS) * len(rc.INF_FILTERS) + 1))
        self.assertEqual(len({s['name'] for s in sc}), len(sc))
        self.assertTrue(all(s['noexr'] and s['sample'] == list(rc.INF_WINDOW)
                            for s in sc))
        self.assertEqual([s['name'] for s in sc if s['knobs']['clamp']],
                         [n + '/s2/cubic/clamp' for n, _ in rc.INF_SOURCES])

    def test_reach_job(self):
        sc = rc.reach_scenes()
        self.assertEqual(len(sc), sum(len(c[3]) for c in rc.REACH_CASES))
        self.assertEqual(len({s['name'] for s in sc}), len(sc))
        windows = [list(c[4]) if len(c) > 4 else list(rc.REACH_WINDOW)
                   for c in rc.REACH_CASES for _ in c[3]]
        self.assertEqual([s['sample'] for s in sc], windows)
        self.assertTrue(all(s['noexr'] for s in sc))
        # Black Outside, unless the case turns it off
        self.assertEqual([s['name'] for s in sc
                          if not s['knobs']['black_outside']],
                         ['code/ky0.5/impulse'])
        # every source has its kind in rows_compat_inf.inc
        self.assertLessEqual(set(rc.REACH_SOURCES), set(rc.INF_KINDS))


class SameTest(unittest.TestCase):
    """_same, the twin of sameValue in functional_rows_compat."""

    def test_same(self):
        nan, inf = float('nan'), float('inf')
        self.assertTrue(rc._same(nan, nan))
        self.assertFalse(rc._same(nan, 0.))
        self.assertFalse(rc._same(0., nan))
        self.assertTrue(rc._same(inf, inf))
        self.assertFalse(rc._same(-inf, inf))
        self.assertFalse(rc._same(1e30, inf))
        # absolute up to 1, relative beyond
        self.assertTrue(rc._same(0.5 + 0.9e-5, 0.5))
        self.assertFalse(rc._same(0.5 + 1.1e-5, 0.5))
        self.assertTrue(rc._same(1e30 * (1. + 0.9e-5), 1e30))
        self.assertFalse(rc._same(1e30 * (1. + 1.1e-5), 1e30))
        self.assertFalse(rc._same(1e30, 1e30 - 1e26))


@unittest.skipIf(np is None, 'numpy is missing')
class WriteInfIncTest(unittest.TestCase):
    """write_infinc on a fake work directory of one scene per job."""

    def _work(self, d, compat):
        """Writes the jobs inf and reach, reference 0 and inf, compat's
        values compat for both paths."""
        os.makedirs(os.path.join(d, 'measure'))
        rc._REFS.clear()
        rc._RENDERS.clear()
        for job, name in (('inf', 'pinf0/t'), ('reach', 'big0/t')):
            sc = {'name': name, 'sample': [3, 4, 5, 5],
                  'knobs': {'filter': 'cubic', 'clamp': False},
                  'values': [[[0., 0., 0., 0.], [float('inf'), 0., 0., 0.]]]}
            with open(os.path.join(d, job + '.json'), 'w',
                      encoding='utf-8') as f:
                json.dump({'scenes': [sc]}, f)
            with open(os.path.join(d, 'measure', job + '.meta.json'), 'w',
                      encoding='utf-8') as f:
                json.dump([{'name': name, 'H': [1, 0, 0, 0, 1, 0, 0, 0, 1]}],
                          f)
            with open(os.path.join(d, 'measure', job + '.out'), 'w',
                      encoding='utf-8') as f:
                for m in ('compat pixel', 'compat buffer'):
                    f.write('render %s %s\n' % (name, m))
                    f.write(' '.join(repr(v) for c in compat
                                     for v in (c, 0., 0., 0.)) + '\n')

    def test_writes(self):
        with tempfile.TemporaryDirectory() as d:
            self._work(d, [0., float('inf')])
            out = os.path.join(d, 'inf.inc')
            with contextlib.redirect_stdout(io.StringIO()):
                rc.write_infinc(d, out)
            with open(out, encoding='utf-8') as f:
                text = f.read()
            self.assertIn('{ "pinf0/t", kRowsCompatInfPlus, OFX::eFilterCubic,'
                          ' false, true,', text)
            self.assertIn('{ "big0/t", kRowsCompatInfLarge,', text)
            self.assertEqual(text.count('    0.f, kInf,\n'), 2)

    def test_refuses(self):
        with tempfile.TemporaryDirectory() as d:
            self._work(d, [0., float('nan')])
            with self.assertRaisesRegex(ValueError,
                                        r'pinf0/t: .* at \(4, 4\)'):
                rc.write_infinc(d, os.path.join(d, 'inf.inc'))


class RenderTest(unittest.TestCase):
    """The render step, through a fake $REFHOST_RUN."""

    def setUp(self):
        self.saved = os.environ.get('REFHOST_RUN')
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = self.tmp.name
        os.makedirs(os.path.join(self.dir, 'jobs'))

    def tearDown(self):
        self.tmp.cleanup()
        if self.saved is None:
            os.environ.pop('REFHOST_RUN', None)
        else:
            os.environ['REFHOST_RUN'] = self.saved

    def runner(self, body):
        """A fake $REFHOST_RUN of body, a shell script of $1 and $2."""
        path = os.path.join(self.dir, 'run')
        with open(path, 'w', encoding='utf-8') as f:
            f.write('#!/bin/sh\n' + body)
        os.chmod(path, stat.S_IRWXU)
        os.environ['REFHOST_RUN'] = path

    def test_ok(self):
        self.runner('echo "DONE $REFHOST_TIMEOUT" > "$2"\n')
        rc.render(self.dir, ['a', 'b'], timeout=42)
        for job in ('a', 'b'):
            with open(os.path.join(self.dir, 'render_%s.log' % job),
                      encoding='utf-8') as f:
                self.assertEqual(f.read(), 'DONE 42\n')
            with open(os.path.join(self.dir, 'render_%s.py' % job),
                      encoding='utf-8') as f:
                loader = f.read()
            job_path = os.path.join(os.path.abspath(self.dir), 'jobs',
                                    job + '.json')
            self.assertIn('rows_compat.capture(%r)' % job_path, loader)
            compile(loader, 'render_%s.py' % job, 'exec')

    def test_failures(self):
        for body in ('echo DONE > "$2"\nexit 3\n', 'echo crashed > "$2"\n'):
            with self.subTest(body=body):
                self.runner(body)
                with self.assertRaises(SystemExit) as cm:
                    rc.render(self.dir, ['a'], timeout=1)
                self.assertIn(os.path.join(self.dir, 'render_a.log'),
                              str(cm.exception.code))

    def test_unset(self):
        os.environ.pop('REFHOST_RUN', None)
        with self.assertRaises(SystemExit) as cm:
            rc.render(self.dir, ['a'])
        self.assertIn('REFHOST_RUN', str(cm.exception.code))

    def test_main(self):
        self.runner('echo DONE > "$2"\n')
        self.assertEqual(rc.main(['render', self.dir, 'a']), 0)


if __name__ == '__main__':
    unittest.main()
