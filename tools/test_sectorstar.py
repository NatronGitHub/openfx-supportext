#!/usr/bin/env python3
# ***** BEGIN LICENSE BLOCK *****
# This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
# (C) 2026 The Natron developers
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
"""Unit checks of sectorstar.py: python3 -I tools/test_sectorstar.py.

- the exact properties of the box mean: a footprint inside the centre disc
  is `inner`, one outside r_max is `outer`, a binary footprint in the middle
  of a light (dark) sector is mean + (-) amplitude, a square containing the
  whole star averages the levels by area, a square is the mean of its four
  quarters, a rotation by psi is a phase of N psi, an affine homography is
  the parallelogram, a perspective box is the mean of its sub-boxes;
- a far, smooth footprint, and the worst footprints of the tensor fast path
  at its largest span (N = 1, 7 and 144, squares and a thin tangential
  parallelogram), against a 40 x 40 tensor Gauss-Legendre rule of value()
  (nodes computed here, independently of the twin's tables);
- mean_over_box_homography: a zero-area box is the value at the preimage of
  its centre, and a denominator that is not positive at the centre or at a
  corner gives NaN;
- mean_over_row is mean_over_parallelogram per pixel, value() and
  local_frequency() give their definitions;
- with SECTORSTAR_CPP set to the functional_sector_star program (ctest's
  functional_sector_star_twin sets it), the twin
  gives the C++ results on the cases that the program writes with --dump
  (every footprint family of its brute-force test, through each function
  of the API), within the tolerance that it writes with each: 5e-12, or
  5e-10 near the vanishing line of a perspective view.
Standard library only. The accuracy against a brute-force quadrature is
checked on the C++ side (tests/cmake/functional/sector_star.cpp).
"""

import math
import os
import subprocess
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True  # no __pycache__ next to the tool
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import sectorstar as ss  # pylint: disable=wrong-import-position

def gauss_legendre(n):
    """The n-point Gauss-Legendre nodes and weights, by Newton's method on
    the Legendre polynomial."""
    nodes, weights = [], []
    for i in range(n):
        x = math.cos(math.pi * (i + 0.75) / (n + 0.5))
        for _ in range(100):
            p0, p1 = 1.0, x
            for k in range(2, n + 1):
                p0, p1 = p1, ((2 * k - 1) * x * p1 - (k - 1) * p0) / k
            dp = n * (x * p1 - p0) / (x * x - 1.0)
            dx = p1 / dp
            x -= dx
            if abs(dx) < 1e-16:
                break
        nodes.append(x)
        weights.append(2.0 / ((1.0 - x * x) * dp * dp))
    return nodes, weights


def star(**kw):
    values = dict(cycles=36, phase=0.4, mean=0.5, amplitude=0.4, r_min=5.0,
                  inner=0.1, r_max=50.0, outer=0.9, cx=1.25, cy=-0.5)
    values.update(kw)
    return ss.Params(**values)


class ExactTest(unittest.TestCase):
    """The properties that hold exactly, up to rounding."""

    def test_levels(self):
        p = star()
        u1, u2 = (1.0, 0.0), (0.0, 1.0)
        self.assertAlmostEqual(ss.mean_over_parallelogram(
            p, p.cx + 2.0, p.cy - 1.0, u1, u2), p.inner, delta=1e-15)
        self.assertAlmostEqual(ss.mean_over_parallelogram(
            p, p.cx + 60.0, p.cy, u1, u2), p.outer, delta=1e-15)
        side = 120.0
        r2max, r2min = p.r_max ** 2, p.r_min ** 2
        expected = (p.outer * (side * side - math.pi * r2max)
                    + p.inner * math.pi * r2min
                    + p.mean * math.pi * (r2max - r2min)) / (side * side)
        self.assertAlmostEqual(ss.mean_over_parallelogram(
            p, p.cx + 3.0, p.cy - 2.0, (side, 0.0), (0.0, side)), expected,
                               delta=1e-13)

    def test_binary_sectors(self):
        p = star(binary=True)
        small = ((0.05, 0.0), (0.0, 0.05))
        for angle, expected in ((-p.phase / p.cycles, p.mean + p.amplitude),
                                ((math.pi - p.phase) / p.cycles,
                                 p.mean - p.amplitude)):
            self.assertAlmostEqual(ss.mean_over_parallelogram(
                p, p.cx + 30.0 * math.cos(angle),
                p.cy + 30.0 * math.sin(angle), *small), expected, delta=1e-13)

    def test_quarters_and_rotation(self):
        psi = 0.3
        cs, sn = math.cos(psi), math.sin(psi)
        for binary in (False, True):
            p = star(binary=binary)
            for cx, cy in ((0.2, -0.3), (5.1, 0.2), (0.0, 49.7), (30.0, 20.0),
                           (-0.5, -0.5)):
                with self.subTest(binary=binary, at=(cx, cy)):
                    x, y = p.cx + cx, p.cy + cy
                    whole = ss.mean_over_parallelogram(p, x, y, (1, 0), (0, 1))
                    quarters = sum(ss.mean_over_parallelogram(
                        p, x + dx, y + dy, (0.5, 0), (0, 0.5))
                                   for dx in (-0.25, 0.25)
                                   for dy in (-0.25, 0.25)) / 4.0
                    self.assertAlmostEqual(whole, quarters, delta=1e-12)
                    shifted = star(binary=binary,
                                   phase=p.phase + p.cycles * psi)
                    rotated = ss.mean_over_parallelogram(
                        p, p.cx + cs * cx - sn * cy, p.cy + sn * cx + cs * cy,
                        (cs, sn), (-sn, cs))
                    self.assertAlmostEqual(rotated, ss.mean_over_parallelogram(
                        shifted, x, y, (1, 0), (0, 1)), delta=1e-12)

    def test_homography(self):
        p = star()
        # affine: the parallelogram of the inverse's columns
        a, b, c, d, e, f = 1.5, 0.4, 100.0, -0.3, 0.8, 50.0
        H = ((a, b, c), (d, e, f), (0.0, 0.0, 1.0))
        det = a * e - b * d
        c1, c2 = (e / det, -d / det), (-b / det, a / det)
        for binary in (False, True):
            q = star(binary=binary)
            for X, Y in ((101.0, 50.0), (104.0, 47.0), (160.0, 30.0)):
                xc, yc = X + 0.5 - c, Y + 0.5 - f
                centre = ((e * xc - b * yc) / det, (-d * xc + a * yc) / det)
                self.assertAlmostEqual(
                    ss.mean_over_box_homography(q, H, X, Y, X + 1.0, Y + 1.0),
                    ss.mean_over_parallelogram(q, centre[0], centre[1], c1,
                                               c2),
                    delta=1e-13)
        # perspective: the box is the mean of its sub-boxes
        H = ((1.0, 0.2, 300.0), (-0.1, 0.9, 200.0), (1e-3, -8e-4, 1.0))
        for x0, y0 in ((300.0, 199.0), (305.0, 201.0), (330.0, 230.0)):
            whole = ss.mean_over_box_homography(p, H, x0, y0, x0 + 4, y0 + 4)
            sub = sum(ss.mean_over_box_homography(p, H, x, y, x + 2, y + 2)
                      for x in (x0, x0 + 2) for y in (y0, y0 + 2)) / 4.0
            self.assertAlmostEqual(whole, sub, delta=1e-12)
        self.assertTrue(math.isnan(ss.mean_over_box_homography(
            star(binary=True), H, 300.0, 200.0, 301.0, 201.0)))

    def test_homography_edge_cases(self):
        p = star()
        H = ((1.0, 0.2, 300.0), (-0.1, 0.9, 200.0), (1e-3, -8e-4, 1.0))
        # a zero-area box: the value at the preimage of its centre
        a, b, c = H[0]
        d, e, f = H[1]
        g, h, i = H[2]
        X, Y = 310.0, 205.5
        w = (d * h - e * g) * X + (b * g - a * h) * Y + (a * e - b * d)
        q = (((e * i - f * h) * X + (c * h - b * i) * Y + (b * f - c * e)) / w,
             ((f * g - d * i) * X + (a * i - c * g) * Y + (c * d - a * f)) / w)
        self.assertAlmostEqual(ss.mean_over_box_homography(
            p, H, 310.0, 205.0, 310.0, 206.0), ss.value(p, *q), delta=1e-13)
        Ha = ((2.0, 0.0, 10.0), (0.0, 2.0, 20.0), (0.0, 0.0, 1.0))
        self.assertAlmostEqual(ss.mean_over_box_homography(
            p, Ha, 40.0, 20.0, 41.0, 20.0), ss.value(p, 15.25, 0.0),
                               delta=1e-15)
        # the precondition: the denominator positive at the centre and at the
        # preimage corners, else NaN
        Hc = ((1.0, 0.0, 0.0), (0.0, 1.0, 0.0),
              (1e-3, 0.0, -1e-3 * p.cx - 1e-9))
        self.assertTrue(math.isnan(ss.mean_over_box_homography(
            p, Hc, 5.0, 5.0, 6.0, 6.0)))
        Hh = ((1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (1e-3, 0.0, 1.0))
        for x0 in (999.0, 999.5, 1001.0):  # 999: corners on the line
            self.assertTrue(math.isnan(ss.mean_over_box_homography(
                p, Hh, x0, 0.0, x0 + 1.0, 1.0)))

    def test_tensor_threshold(self):
        """The worst footprints of the tensor rule, at its largest span."""
        nodes, weights = gauss_legendre(40)
        c45 = math.sqrt(0.5)
        for cycles in (1, 7, 144):
            for shape in range(3):
                theta = 0.4 + shape
                t = (-math.sin(theta), math.cos(theta))
                n = (math.cos(theta), math.sin(theta))
                e1, e2 = (((1.0, 0.0), (0.0, 1.0)), ((c45, c45), (-c45, c45)),
                          ((2 * t[0], 2 * t[1]),
                           (0.05 * n[0], 0.05 * n[1])))[shape]
                rad = 0.5 * math.hypot(abs(e1[0]) + abs(e2[0]),
                                       abs(e1[1]) + abs(e2[1]))
                for side in (1.0 - 1e-9, 1.0 + 1e-9):
                    p = ss.Params(cycles=cycles, phase=0.3 * shape)
                    dist = rad / math.sin(
                        side * ss.TENSOR_SPAN
                        / (2 * max(cycles, ss.TENSOR_MIN_CYCLES)))
                    x, y = dist * n[0], dist * n[1]
                    acc = 0.0
                    for xi, wi in zip(nodes, weights):
                        for xj, wj in zip(nodes, weights):
                            acc += wi * wj * ss.value(
                                p, x + 0.5 * xi * e1[0] + 0.5 * xj * e2[0],
                                y + 0.5 * xi * e1[1] + 0.5 * xj * e2[1])
                    with self.subTest(cycles=cycles, shape=shape, side=side):
                        self.assertAlmostEqual(ss.mean_over_parallelogram(
                            p, x, y, e1, e2), acc / 4.0, delta=5e-12)

    def test_smooth_footprint(self):
        nodes, weights = gauss_legendre(40)
        p = ss.Params(cycles=144, phase=-1.0, amplitude=0.45)
        for x, y, e1, e2 in ((600.0, 300.0, (1.0, 0.0), (0.0, 1.0)),
                             (-150.0, 220.0, (1.3, 0.4), (-0.2, 0.8))):
            acc = 0.0
            for xi, wi in zip(nodes, weights):
                for xj, wj in zip(nodes, weights):
                    acc += wi * wj * ss.value(
                        p, x + 0.5 * xi * e1[0] + 0.5 * xj * e2[0],
                        y + 0.5 * xi * e1[1] + 0.5 * xj * e2[1])
            self.assertAlmostEqual(ss.mean_over_parallelogram(p, x, y, e1, e2),
                                   acc / 4.0, delta=1e-12)
            pts = [(x - 0.5 * (e1[0] + e2[0]), y - 0.5 * (e1[1] + e2[1])),
                   (x + 0.5 * (e1[0] - e2[0]), y + 0.5 * (e1[1] - e2[1])),
                   (x + 0.5 * (e1[0] + e2[0]), y + 0.5 * (e1[1] + e2[1])),
                   (x - 0.5 * (e1[0] - e2[0]), y - 0.5 * (e1[1] - e2[1]))]
            self.assertAlmostEqual(ss.mean_over_polygon(p, pts), acc / 4.0,
                                   delta=1e-12)

    def test_row_value_frequency(self):
        p = star()
        A = ((0.7, 0.2, -40.0), (-0.1, 0.9, -30.0))
        row = ss.mean_over_row(p, A, 33, 0, 20, 0.8)
        e1, e2 = (0.7 * 0.8, -0.1 * 0.8), (0.2 * 0.8, 0.9 * 0.8)
        for x, got in enumerate(row):
            xc, yc = x + 0.5, 33.5
            self.assertEqual(got, ss.mean_over_parallelogram(
                p, 0.7 * xc + 0.2 * yc - 40.0, -0.1 * xc + 0.9 * yc - 30.0,
                e1, e2))
        x, y = p.cx + 20.0 * math.cos(0.7), p.cy + 20.0 * math.sin(0.7)
        self.assertAlmostEqual(
            ss.value(p, x, y),
            p.mean + p.amplitude * math.cos(p.cycles * 0.7 + p.phase),
            delta=1e-14)
        self.assertEqual(ss.value(p, p.cx + 1.0, p.cy), p.inner)
        self.assertEqual(ss.value(p, p.cx + 51.0, p.cy), p.outer)
        f, fx, fy = ss.local_frequency(p, x, y)
        self.assertAlmostEqual(f, p.cycles / (2 * math.pi * 20.0), delta=1e-15)
        self.assertAlmostEqual(fx, -f * math.sin(0.7), delta=1e-15)
        self.assertAlmostEqual(fy, f * math.cos(0.7), delta=1e-15)
        self.assertTrue(math.isinf(ss.local_frequency(p, p.cx, p.cy)[0]))


def _params(fields):
    return ss.Params(cycles=int(fields[0]), phase=float(fields[1]),
                     mean=float(fields[2]), amplitude=float(fields[3]),
                     r_min=float(fields[4]), r_max=float(fields[5]),
                     inner=float(fields[6]), outer=float(fields[7]),
                     binary=fields[8] == "1", cx=float(fields[9]),
                     cy=float(fields[10]))


@unittest.skipIf(not os.environ.get("SECTORSTAR_CPP"),
                 "needs SECTORSTAR_CPP (ctest's functional_sector_star_twin"
                 " sets it)")
class CppTwinTest(unittest.TestCase):
    """The twin gives the C++ results on the C++ test's cases."""

    def test_twin(self):
        with tempfile.TemporaryDirectory() as directory:
            subprocess.run([os.environ["SECTORSTAR_CPP"], "--dump", directory],
                           check=True, timeout=600)
            with open(os.path.join(directory, "cases.txt"),
                      encoding="utf-8") as f:
                lines = f.read().splitlines()
        counts = {}
        worst = {}
        for line in lines:
            kind, tolerance, *fields = line.split()
            tolerance = float(tolerance)
            p = _params(fields[:11])
            v = [float(s) for s in fields[11:]]
            if kind == "G":
                got = [ss.mean_over_parallelogram(p, v[0], v[1], v[2:4],
                                                  v[4:6])]
                expected = v[6:]
            elif kind == "P":
                n = int(v[0])
                pts = [(v[1 + 2 * k], v[2 + 2 * k]) for k in range(n)]
                got = [ss.mean_over_polygon(p, pts)]
                expected = v[1 + 2 * n:]
            elif kind == "H":
                H = (v[0:3], v[3:6], v[6:9])
                got = [ss.mean_over_box_homography(p, H, *v[9:13])]
                expected = v[13:]
            else:
                self.assertEqual(kind, "R")
                A = (v[0:3], v[3:6])
                got = ss.mean_over_row(p, A, int(v[6]), int(v[7]), int(v[8]),
                                       v[9])
                expected = v[10:]
            self.assertEqual(len(got), len(expected), line[:40])
            for g, e in zip(got, expected):
                worst[tolerance] = max(worst.get(tolerance, 0.0), abs(g - e))
                self.assertLessEqual(abs(g - e), tolerance, line[:60])
            counts[kind] = counts.get(kind, 0) + 1
        self.assertEqual(sorted(counts), ["G", "H", "P", "R"])
        print("\nC++/Python: %s cases, max |difference| %s"
              % (sum(counts.values()), ", ".join(
                  "%.2e (tolerance %g)" % (worst[t], t)
                  for t in sorted(worst))),
              file=sys.stderr)


if __name__ == '__main__':
    unittest.main()
