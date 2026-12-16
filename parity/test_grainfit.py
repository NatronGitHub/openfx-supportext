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
"""Unit checks of grainfit.py: python3 -I parity/test_grainfit.py.

The reference generator is the one of tests/cmake/functional/grain_fit.cpp:
SeGrain's model on the 2-octave fBm of ofxsNoise.h, ported to numpy here
(its recorded values are checked). The checks:
- fit() recovers the sizes, the mix, the intensities and the blacks of a
  sample within the C++ test's accuracy at its size, and reports the sizes
  finer than the limit as below it;
- a black strip without grain leaves the fit unchanged, and measure()
  leaves out the pixels that aren't finite;
- gaussian_softness() inverts the lag-1 correlation of a Gaussian blur;
- measure() gives grainstats.py's sigma, lag correlations and channel
  correlations on the same pixels (the same quantities);
- compare() passes two seeds and fails a 10 % size change;
- with GRAINFIT_CPP set to the functional_grain_fit program (ctest's
  functional_grain_fit_twin sets it), the numpy
  twin gives the C++ results on the samples that the program writes: the
  plane statistics, the measured statistics and the fit within 1e-9
  (relative to the scale of each statistic: its largest magnitude, 1 for
  the autocorrelations, the mix and the residual), compare()'s verdicts
  exactly.
They need numpy, and are skipped without it.
"""

import json
import math
import os
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

try:
    import numpy as np
    import grainfit as gf  # pylint: disable=wrong-import-position
    import grainstats as gs  # pylint: disable=wrong-import-position
except ImportError:
    np = gf = gs = None

# ofxsNoise.h's 3-D gradients (Perlin's 12 edge vectors, 4 repeated)
GRADIENTS = ((1, 1, 0), (-1, 1, 0), (1, -1, 0), (-1, -1, 0),
             (1, 0, 1), (-1, 0, 1), (0, 1, 1), (0, -1, 1),
             (1, 0, -1), (-1, 0, -1), (0, 1, -1), (0, -1, -1),
             (1, 1, 0), (-1, 1, 0), (0, -1, 1), (0, -1, -1))
# recorded values of ofxsNoise.h's 3-D noise (tests/cmake/functional/noise.cpp)
RECORDED = ((-23.3603515625, 19.7578125, -1.9716796875, 0.05694414949464371),
            (33.177734375, -31.2822265625, 24.556640625, -0.11129960656972146),
            (63.25, 54.78125, 50.4482421875, -0.39085120080467456),
            (0.3, 0.7, 0.1, 0.04415738880000011),
            (12.25, -3.5, 0.75, -0.111083984375))
LEVELS = (.1, .25, .5, 1.)
INTENSITY = (.5, .55, 1.)
BLACK = (.02, .01, 0.)
SEED = 134.
# the agreement of the numpy twin with the C++
AGREEMENT = 1e-9


def _hash32(v, seed):
    """lowbias32 of v ^ seed, on uint64 arrays holding 32-bit values."""
    mask = np.uint64(0xffffffff)
    v = (v ^ seed) & mask
    v ^= v >> np.uint64(16)
    v = (v * np.uint64(0x7feb352d)) & mask
    v ^= v >> np.uint64(15)
    v = (v * np.uint64(0x846ca68b)) & mask
    v ^= v >> np.uint64(16)
    return v


def noise3(x, y, z, seed=0):
    """ofxsNoise.h's 3-D gradient noise (no period), vectorized."""
    p = [np.asarray(a, np.float64) for a in np.broadcast_arrays(x, y, z)]
    inside = np.all([np.abs(a) < 1e15 for a in p], axis=0)
    p = [np.where(inside, a, 0.) for a in p]
    floors = [np.floor(a) for a in p]
    offsets = [a - f for a, f in zip(p, floors)]
    mask = np.uint64(0xffffffff)
    cells = [f.astype(np.int64).astype(np.uint64) & mask for f in floors]
    lattice = [(c, (c + np.uint64(1)) & mask) for c in cells]
    # the chained hash of the corners, from z to x; bit k of a corner is
    # its side along axis k
    chain_z = [_hash32(lattice[2][b], np.uint64(seed)) for b in range(2)]
    chain_y = [_hash32(lattice[1][j & 1], chain_z[j >> 1]) for j in range(4)]
    hashes = [_hash32(lattice[0][j & 1], chain_y[j >> 1]) for j in range(8)]
    table = np.asarray(GRADIENTS, np.float64)
    values = []
    for c in range(8):
        g = table[(hashes[c] % np.uint64(16)).astype(np.int64)]
        dot = g[..., 0] * (offsets[0] - (c & 1))
        dot = dot + g[..., 1] * (offsets[1] - ((c >> 1) & 1))
        dot = dot + g[..., 2] * (offsets[2] - ((c >> 2) & 1))
        values.append(dot)
    for k in range(3):
        t = offsets[k]
        fade = t * t * (3. - 2. * t)
        values = [values[2 * c] + fade * (values[2 * c + 1] - values[2 * c])
                  for c in range(len(values) // 2)]
    return np.where(inside, values[0], 0.)


def fbm3(x, y, z):
    """ofxsNoise.h's fbm<3, 1>: 2 octaves, lacunarity 2, gain 0.5."""
    return noise3(x, y, z) + .5 * noise3(2. * x, 2. * y, 2. * z)


def field(irregularity, k, seed=SEED, frame=0.):
    """The reference noise of channel k on its plane, f(X, Y), vectorized."""
    a = irregularity * 45. * math.pi / 180.
    ca, sa = math.cos(a), math.sin(a)
    z = frame + (1 + k) * seed + irregularity / 2.

    def f(x, y):
        # Rx(-a) Ry(-a) (X, Y, z), as SeGrain's version 2
        x0 = x * ca - z * sa
        z0 = x * sa + z * ca
        return fbm3(x0, y * ca + z0 * sa, -y * sa + z0 * ca)
    return f


def model(irregularity, seed=SEED):
    """The grainfit.Model of the reference generator."""
    return gf.Model([gf.plane_stats(field(irregularity, k, seed))
                     for k in range(3)])


def render(sizes_x, sizes_y, mix, irregularity, side, seed=SEED,
           levels=LEVELS, intensity=INTENSITY, black=BLACK):
    """A sample of the reference generator, (h, w, 3), and its source."""
    y, x = np.mgrid[0:side * len(levels), 0:side].astype(np.float64)
    noise = np.stack([field(irregularity, k, seed)(x / sizes_x[k],
                                                   y / sizes_y[k])
                      for k in range(3)], -1)
    luminance = noise @ np.asarray(gf.REC709)
    mixed = noise * (1. - mix) + luminance[..., None] * mix
    source = np.repeat(np.asarray(levels, np.float64), side)[:, None, None]
    source = np.broadcast_to(source, mixed.shape)
    sample = source + mixed * (source * np.asarray(intensity)
                               + np.asarray(black))
    # float32, as the C++ test's images
    return sample.astype(np.float32), np.array(source, np.float32)


@unittest.skipIf(np is None, "numpy is missing")
class NoiseTest(unittest.TestCase):
    """The numpy port of ofxsNoise.h's noise."""

    def test_recorded_values(self):
        for x, y, z, expected in RECORDED:
            self.assertAlmostEqual(float(noise3(x, y, z)), expected,
                                   delta=1e-12)


@unittest.skipIf(np is None, "numpy is missing")
class FitTest(unittest.TestCase):
    """fit() on samples of the reference generator."""

    @classmethod
    def setUpClass(cls):
        cls.model = model(.6)

    def test_recovers_the_parameters(self):
        # within the C++ test's accuracy on strips of 128 pixels
        sizes_x, sizes_y = (2., 6., 12.), (4., 3., 6.)
        sample, source = render(sizes_x, sizes_y, .4, .6, 128)
        fit = gf.fit(gf.measure(sample, source), self.model)
        np.testing.assert_allclose(fit.size_x, sizes_x, rtol=.15)
        np.testing.assert_allclose(fit.size_y, sizes_y, rtol=.15)
        self.assertAlmostEqual(fit.mix, .4, delta=.05)
        np.testing.assert_allclose(fit.intensity, INTENSITY, rtol=.13)
        np.testing.assert_allclose(fit.black, BLACK, atol=.04)
        self.assertEqual(fit.below_limit, [False] * 3)
        self.assertFalse(fit.mix_fixed or fit.black_fixed)

    def test_below_limit(self):
        sizes = (.5, .8, 1.)
        sample, source = render(sizes, sizes, 0., .6, 128)
        stats = gf.measure(sample, source)
        fit = gf.fit(stats, self.model)
        self.assertEqual(fit.below_limit, [True] * 3)
        for c in range(3):
            # the limit, where the one-pixel lag reaches the first zero of
            # the field's autocorrelation
            self.assertTrue(1. < fit.size_x[c] < 1.3, fit.size_x)
            lag1 = sum(s.pixel_count * .5 * (s.acov_x[c, 0] + s.acov_y[c, 0])
                       / s.sigma[c] ** 2 for s in stats.levels) / sum(
                           s.pixel_count for s in stats.levels)
            expected = gf.gaussian_softness(lag1)
            if math.isnan(expected):
                self.assertTrue(math.isnan(fit.softness[c]))
            else:
                self.assertAlmostEqual(fit.softness[c], expected, delta=1e-12)

    def test_one_level_fixes_the_black(self):
        sizes = (3.34, 2.94, 2.55)
        sample, source = render(sizes, sizes, 0., .6, 128, levels=(.5,))
        stats = gf.measure(sample, source)
        fit = gf.fit(stats, self.model)
        self.assertTrue(fit.black_fixed)
        self.assertEqual(list(fit.black), [0.] * 3)
        fit = gf.fit(stats, self.model, gf.FitOptions(fixed_black=.01,
                                                      fixed_mix=.25))
        self.assertEqual(list(fit.black), [.01] * 3)
        self.assertTrue(fit.mix_fixed)
        self.assertEqual(fit.mix, .25)


@unittest.skipIf(np is None, "numpy is missing")
class NoGrainTest(unittest.TestCase):
    """A level without grain, and pixels that aren't finite."""

    @classmethod
    def setUpClass(cls):
        cls.model = model(.6)

    def test_black_strip(self):
        # a black strip with a black of 0 has no grain: it weighs nothing in
        # the mix and the autocorrelations
        sizes = (3.34, 2.94, 2.55)
        sample, source = render(sizes, sizes, .4, .6, 128,
                                levels=(0., .25, .5, 1.), black=(0., 0., 0.))
        stats = gf.measure(sample, source)
        self.assertEqual(len(stats.levels), 4)
        self.assertEqual(list(stats.levels[0].sigma), [0.] * 3)
        with np.errstate(all="raise"):
            fit = gf.fit(stats, self.model)
        self.assertAlmostEqual(fit.mix, .4, delta=.05)
        self.assertEqual(fit.below_limit, [False] * 3)
        np.testing.assert_allclose(fit.size_x, sizes, rtol=.1)
        np.testing.assert_allclose(fit.size_y, sizes, rtol=.1)
        np.testing.assert_allclose(fit.intensity, INTENSITY, rtol=.1)
        np.testing.assert_allclose(fit.black, 0., atol=.02)
        self.assertTrue(np.all(np.isfinite(fit.skew)))

    def test_non_finite_pixels(self):
        sizes = (3.34, 2.94, 2.55)
        sample, source = render(sizes, sizes, 0., .6, 64, levels=(.5,))
        sample[20, 30, 0] = np.nan
        sample[40, 10, 1] = np.inf
        for options, src in ((gf.MeasureOptions(), source),
                             (gf.MeasureOptions(local_mean_radius=4,
                                                level_bins=1), None)):
            with np.errstate(all="raise"):
                stats = gf.measure(sample, src, options)
            self.assertEqual(sum(s.pixel_count for s in stats.levels),
                             64 * 64 - 2)
            for s in stats.levels:
                self.assertTrue(np.all(np.isfinite(s.sigma)))
                self.assertTrue(np.all(np.isfinite(s.acov_x)))


@unittest.skipIf(np is None, "numpy is missing")
class SoftnessTest(unittest.TestCase):
    """gaussian_softness()."""

    def test_inverts_the_gaussian_lag1(self):
        # white noise through a Gaussian of s pixels has the autocorrelation
        # exp(-d^2 / (4 s^2))
        for s in (.25, .5, 1., 2., 5.):
            self.assertAlmostEqual(
                gf.gaussian_softness(math.exp(-1. / (4. * s * s))), s,
                delta=1e-12 * s)

    def test_nan_outside(self):
        for lag1 in (0., 1., -.2, 1.5, math.nan):
            self.assertTrue(math.isnan(gf.gaussian_softness(lag1)))


@unittest.skipIf(np is None, "numpy is missing")
class SameQuantitiesTest(unittest.TestCase):
    """measure() and grainstats.py measure the same sigma and correlations."""

    def test_grainstats(self):
        sizes = (3.34, 2.94, 2.55)
        sample, source = render(sizes, sizes, .4, .6, 64, levels=(.25, .5))
        stats = gf.measure(sample, source, gf.MeasureOptions(max_lag=4))
        grain = sample.astype(np.float64) - source
        for i, level in enumerate(stats.levels):
            mask = np.isclose(source[..., 0], (.25, .5)[i])
            for c in range(3):
                ref = gs.grain_statistics(grain[..., c], ((1, 0), (0, 3)),
                                          mask)
                self.assertAlmostEqual(level.sigma[c], ref["sigma"],
                                       delta=1e-12)
                self.assertAlmostEqual(level.acov_x[c, 0] / level.sigma[c] ** 2,
                                       ref["lags"][0], delta=1e-12)
                self.assertAlmostEqual(level.acov_y[c, 2] / level.sigma[c] ** 2,
                                       ref["lags"][1], delta=1e-12)
            np.testing.assert_allclose(
                level.corr, gs.channel_correlation(grain, mask), atol=1e-12)


@unittest.skipIf(np is None, "numpy is missing")
class CompareTest(unittest.TestCase):
    """compare() on samples of the reference generator."""

    def test_seeds_pass_and_size_fails(self):
        sizes = (3.34, 2.94, 2.55)
        options = gf.MeasureOptions()
        expected = gf.measure(*render(sizes, sizes, 0., .6, 256), options)
        other = gf.measure(*render(sizes, sizes, 0., .6, 256, seed=271.),
                           options)
        result = gf.compare(expected, other)
        self.assertTrue(result.passed, result.failures[:3])
        larger = tuple(1.1 * s for s in sizes)
        result = gf.compare(expected, gf.measure(
            *render(larger, larger, 0., .6, 256, seed=271.), options))
        self.assertFalse(result.passed)


@unittest.skipIf(np is None, "numpy is missing")
class ErrorTest(unittest.TestCase):
    """The errors of measure() and fit()."""

    def test_errors(self):
        image = np.full((4, 4, 4), .5, np.float32)
        with self.assertRaises(ValueError):
            gf.measure(image)
        with self.assertRaises(ValueError):
            gf.measure(image[..., :2], image)
        with self.assertRaises(ValueError):
            gf.measure(image[:1], image[:1])
        with self.assertRaises(ValueError):
            gf.measure(image, image, gf.MeasureOptions(level_bins=0))
        with self.assertRaises(ValueError):
            gf.measure(image, image[:2])
        with self.assertRaises(ValueError):
            gf.fit(gf.SampleStats([]), gf.Model([]))
        with self.assertRaises(ValueError):
            gf.plane_stats(lambda x, y: np.full(x.shape, .25), 4, .25)
        sizes = (3., 3., 3.)
        stats = gf.measure(*render(sizes, sizes, 0., .6, 64, levels=(.5,)))
        m = gf.Model([gf.plane_stats(field(.6, k), 256) for k in range(3)])
        gf.fit(stats, m)
        for scale in (0., -1., math.nan):
            with self.assertRaises(ValueError):
                gf.fit(stats, m, gf.FitOptions(render_scale=(1., scale)))
        for mix in (1., -1.5):
            with self.assertRaises(ValueError):
                gf.fit(stats, m, gf.FitOptions(fixed_mix=mix))


def _load_case(directory, name):
    """The C++ dump of one case: its description and its frames, source."""
    with open(os.path.join(directory, name + ".json"),
              encoding="utf-8") as f:
        case = json.load(f)
    raw = np.fromfile(os.path.join(directory, name + ".f32"), np.float32)
    shape = (case["height"], case["width"], 4)
    images = raw.reshape((case["frames"] + 1,) + shape)
    return case, images[:-1], images[-1]


@unittest.skipIf(np is None or not os.environ.get("GRAINFIT_CPP"),
                 "needs numpy and GRAINFIT_CPP (ctest's"
                 " functional_grain_fit_twin sets it)")
class CppTwinTest(unittest.TestCase):
    """The numpy twin gives the C++ results on the C++ test's samples."""

    def close(self, got, expected, what, scale=None):
        """got within AGREEMENT of expected, relative to scale (by default,
        the largest finite magnitude in expected)."""
        got = np.asarray(got, np.float64)
        expected = np.asarray(expected, np.float64)
        if scale is None:
            finite = np.abs(expected[np.isfinite(expected)])
            scale = float(finite.max()) if finite.size else 1.
        np.testing.assert_allclose(
            got, expected, rtol=AGREEMENT, atol=AGREEMENT * scale,
            equal_nan=True, err_msg=what)

    @staticmethod
    def normalised(acov, sigma):
        """acov / sigma^2 per channel, 0 for a channel without grain."""
        power = np.asarray(sigma, np.float64) ** 2
        return np.where((power > 0.)[:, None], acov, 0.) / np.where(
            power > 0., power, 1.)[:, None]

    def test_twin(self):
        with tempfile.TemporaryDirectory() as directory:
            subprocess.run([os.environ["GRAINFIT_CPP"], "--dump", directory],
                           check=True, timeout=600)
            with open(os.path.join(directory, "cases.txt"),
                      encoding="utf-8") as f:
                names = f.read().split()
            self.assertEqual(len(names), 5)
            first = None
            for name in names:
                with self.subTest(case=name):
                    first = self.check_case(directory, name, first)

    def check_case(self, directory, name, first):
        case, frames, source = _load_case(directory, name)
        m = model(case["irregularity"], case["seed"])
        for k, plane in enumerate(m.planes):
            pre = "plane%d_" % k
            self.close(plane.variance, case[pre + "variance"], pre)
            self.close(plane.rho_x, case[pre + "rho_x"], pre + "rho_x")
            self.close(plane.rho_y, case[pre + "rho_y"], pre + "rho_y")
        options = gf.MeasureOptions(
            local_mean_radius=case["local_mean_radius"],
            frame_lags=case["frame_lags"])
        stats = gf.measure(frames, source if case["with_source"] else None,
                           options)
        self.assertEqual(len(stats.levels), len(case["levels"]))
        for level, expected in zip(stats.levels, case["levels"]):
            self.assertEqual(level.pixel_count, expected["pixel_count"])
            for key in ("level", "sigma", "skew", "corr", "frame_corr"):
                self.close(np.ravel(getattr(level, key)), expected[key],
                           name + " " + key)
            # the autocovariances relative to sigma^2: the autocorrelations
            for key in ("acov_x", "acov_y"):
                self.close(self.normalised(getattr(level, key), level.sigma),
                           self.normalised(np.reshape(expected[key], (3, -1)),
                                           np.asarray(expected["sigma"])),
                           name + " " + key, 1.)
        fit = gf.fit(stats, m)
        for key in ("size_x", "size_y", "softness", "intensity", "black",
                    "skew"):
            self.close(getattr(fit, key), case[key], name + " " + key)
        self.assertEqual([float(b) for b in fit.below_limit],
                         case["below_limit"])
        self.close(fit.mix, case["mix"], name + " mix", 1.)
        self.close(fit.residual, case["residual"], name + " residual", 1.)
        self.assertEqual(fit.mix_fixed, case["mix_fixed"])
        self.assertEqual(fit.black_fixed, case["black_fixed"])
        first = first or stats
        comparison = gf.compare(first, stats)
        self.assertEqual(comparison.passed, case["compare_first"]["pass"])
        self.assertEqual(len(comparison.failures),
                         case["compare_first"]["failures"])
        return first


if __name__ == "__main__":
    unittest.main()
