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
"""Unit checks of grainstats.py: python3 -I parity/test_grainstats.py.

They run on synthetic grain, white noise through a Gaussian filter of a
given standard deviation in pixels (along x and y), whose correlation area
is known: 2 pi sx sy. They need numpy, and are skipped without it.
"""

import math
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

try:
    import numpy as np
    import grainstats as gs  # pylint: disable=wrong-import-position
except ImportError:
    np = gs = None

# The filter of the correlation-area test, s per grain size: the sizes and
# their areas are chosen near those measured on SeGrain's noise, about
# 0.31 size^2 above 3 pixels (openfx-supportext#442), so that 2 pi s^2 =
# 0.31 size^2. The test checks the Gaussian's 2 pi s^2, not SeGrain.
FILTER_PER_SIZE = math.sqrt(.31 / (2. * math.pi))


def noise(seed, sx, sy=None, shape=(256, 256)):
    """White noise of seed through a Gaussian filter (sx, sy), periodic."""
    sy = sx if sy is None else sy
    white = np.random.default_rng(seed).standard_normal(shape)
    fy = np.fft.fftfreq(shape[-2])[:, None]
    fx = np.fft.fftfreq(shape[-1])[None, :]
    gain = np.exp(-2. * math.pi ** 2 * ((sx * fx) ** 2 + (sy * fy) ** 2))
    return np.fft.ifft2(np.fft.fft2(white) * gain).real


def gradient_noise(seed, shape=(256, 256)):
    """White noise through a difference of Gaussians, as gradient noise.

    The Gaussians, of 1 and 2 pixels, have the same integral, so the noise
    has no power at frequency 0: its autocorrelation sums to 0.
    """
    white = np.random.default_rng(seed).standard_normal(shape)
    fy = np.fft.fftfreq(shape[-2])[:, None]
    fx = np.fft.fftfreq(shape[-1])[None, :]
    f2 = fx * fx + fy * fy
    gain = (np.exp(-2. * math.pi ** 2 * f2)
            - np.exp(-8. * math.pi ** 2 * f2))
    return np.fft.ifft2(np.fft.fft2(white) * gain).real


def failed(checks):
    """The statistics of the Checks that are out of their bounds."""
    return [c.statistic for c in checks if not c.passed]


@unittest.skipIf(np is None, "numpy is missing")
class CompareTest(unittest.TestCase):
    """compare() with both tolerance sets."""

    LAGS = ((1, 0), (0, 1), (2, 0), (0, 2))

    def stats(self, seeds, size):
        return [gs.grain_statistics(noise(s, size), self.LAGS) for s in seeds]

    def test_two_seeds_pass(self):
        for size in (1., 3.):
            first, second = self.stats((1,), size), self.stats((2,), size)
            self.assertEqual(failed(gs.compare(first, second)), [], size)
            first, second = (self.stats((1, 2, 3, 4), size),
                             self.stats((5, 6, 7, 8), size))
            self.assertEqual(
                failed(gs.compare(first, second, gs.SPREAD_TOLERANCES)), [],
                size)

    def test_small_and_masked_seeds_pass(self):
        # the mean's error stays right where the subtracted mean biases the
        # sum of the autocorrelation: small images and masks
        mask = np.zeros((256, 256), bool)
        mask[64:192, 96:160] = True
        small = np.zeros((256, 256), bool)
        small[112:144, 96:160] = True
        cases = [((64, 64), None, 1.), ((96, 96), None, 2.),
                 ((256, 256), mask, 2.), ((256, 256), small, 6.)]
        for shape, region, size in cases:
            first, second = (
                [gs.grain_statistics(noise(seed, size, shape=shape),
                                     self.LAGS, region)]
                for seed in (1, 2))
            self.assertEqual(failed(gs.compare(first, second)), [],
                             (shape, size))

    def test_gradient_noise_mean_error(self):
        # its autocorrelation, measured up to AREA_LAG, sums to about 0
        # (-0.21 at this seed), less than white noise's 1, but the mean's
        # error stays at least that of independent pixels
        values = gradient_noise(1)
        centred = values - values.mean()
        power = np.abs(np.fft.fft2(centred)) ** 2
        acf = np.fft.ifft2(power).real / centred.size / centred.var()
        lags = np.r_[0:gs.AREA_LAG + 1, -gs.AREA_LAG:0]
        self.assertLess(acf[np.ix_(lags, lags)].sum(), 1.)
        stats = gs.grain_statistics(values)
        self.assertGreaterEqual(stats["area"], 1.)
        self.assertGreaterEqual(stats["errors"]["mean"][0],
                                1. / math.sqrt(stats["count"]))

    def test_paired(self):
        tolerances = gs.SPREAD_TOLERANCES._replace(
            floors=dict.fromkeys(gs.STATISTICS, 0.), standard_errors=2.)
        first, second = (self.stats((1, 2, 3, 4), 1.),
                         self.stats((5, 6, 7, 8), 1.))
        deviation = gs._deviation  # pylint: disable=protected-access
        for check in gs.compare(first, second, tolerances, paired=True):
            spread = max(
                deviation(check.statistic, a, b)[0]
                for side in (first, second)
                for i, a in enumerate(side) for b in side[i + 1:])
            self.assertEqual(check.bound, 2. * spread)
            self.assertEqual(check.difference, max(
                deviation(check.statistic, a, b)[0]
                for a, b in zip(first, second)))
        self.assertIn("size", failed(gs.compare(
            first, self.stats((5, 6, 7, 8), 1.1), tolerances, paired=True)))
        with self.assertRaises(ValueError):
            gs.compare(first, second[:3], tolerances, paired=True)
        with self.assertRaises(ValueError):
            gs.compare(first, second, paired=True)

    def test_sample_spread(self):
        # openfx-io's rule: the spread is half the bound of a paired
        # compare() with floors of 0 and twice the spread, and 0 with a
        # flat sample, whose statistics are not compared
        tolerances = gs.SPREAD_TOLERANCES._replace(
            floors=dict.fromkeys(gs.STATISTICS, 0.), standard_errors=2.)
        first, second = (self.stats((1, 2, 3, 4), 1.),
                         self.stats((5, 6, 7, 8), 1.))
        for check in gs.compare(first, second, tolerances, paired=True):
            spread = gs.sample_spread((first, second), check.statistic)
            self.assertGreater(spread, 0.)
            self.assertEqual(spread, check.bound / tolerances.standard_errors)
        self.assertEqual(gs.sample_spread((first[:1], second[:1]), "size"),
                         0.)
        flat = gs.grain_statistics(np.full((256, 256), .25), self.LAGS)
        self.assertEqual(gs.sample_spread((first, [flat]), "size"), 0.)

    def test_repeat(self):
        # openfx-misc's seed repeats: a grain repeats, independent grain
        # doesn't, and the ratio is (1 - correlation) / (1 - REPEAT)
        grain = noise(1, 2.)
        same = gs.pair_correlation(grain, grain + 1e-3 * noise(2, 2.))
        other = gs.pair_correlation(grain, noise(3, 2.))
        check = gs.compare_repeat(same)
        self.assertTrue(check.passed)
        self.assertEqual(
            (check.statistic, check.index, check.expected, check.actual),
            ("repeat", 0, gs.REPEAT, same))
        self.assertEqual(check.ratio, (1. - same) / (1. - gs.REPEAT))
        check = gs.compare_repeat(other)
        self.assertFalse(check.passed)
        self.assertEqual(check.actual, other)
        self.assertEqual(check.ratio,
                         max(0., 1. - other) / (1. - gs.REPEAT))
        self.assertEqual(gs.compare_repeat(1.).ratio, 0.)
        self.assertFalse(gs.compare_repeat(same, least=1.).passed)
        # a NaN correlation (pair_correlation() refuses a NaN grain, but a
        # caller may compute one otherwise) fails, and is the worst Check
        check = gs.compare_repeat(math.nan)
        self.assertFalse(check.passed)
        self.assertEqual(check.ratio, math.inf)

    def test_inputs(self):
        grain = self.stats((1,), 1.)
        masked = [gs.grain_statistics(noise(2, 1.), self.LAGS,
                                      np.ones((256, 256), bool))]
        with self.assertRaises(ValueError):
            gs.compare(grain, masked)
        with self.assertRaises(ValueError):
            gs.compare(grain, [])
        with self.assertRaises(ValueError):
            gs.grain_statistics(noise(1, 1.), mask=np.zeros((256, 256), bool))
        with self.assertRaises(ValueError):
            gs.grain_statistics(noise(1, 1., shape=(40, 40)), ((50, 0),))
        with self.assertRaises(ValueError):
            gs.grain_statistics(noise(1, 1., shape=(1, 64)), ((0, 1),))
        mask = np.zeros((64, 64), bool)
        mask[::2] = True
        with self.assertRaises(ValueError):
            gs.grain_statistics(noise(1, 1., shape=(64, 64)), ((0, 1),), mask)

    def test_size_change_fails(self):
        # (a 256x256 sample has too few independent samples to tell a 10 %
        # change of larger grain apart from one seed: about 1000 at 3 px)
        for size in (.7, 1.):
            first = self.stats((1,), size)
            second = self.stats((2,), size * 1.1)
            self.assertIn("size", failed(gs.compare(first, second)), size)
            first = self.stats((1, 2, 3, 4), size)
            second = self.stats((5, 6, 7, 8), size * 1.1)
            self.assertIn(
                "size", failed(gs.compare(first, second,
                                          gs.SPREAD_TOLERANCES)), size)

    def test_checks(self):
        checks = gs.compare(self.stats((1,), 2.), self.stats((2,), 2.))
        self.assertEqual([c.statistic for c in checks], list(gs.STATISTICS))
        for c in checks:
            self.assertLessEqual(c.difference, c.bound)
            self.assertGreaterEqual(c.bound, gs.TOLERANCES.floors[c.statistic])
            self.assertEqual(c.ratio, c.difference / c.bound)

    def test_flat(self):
        flat = gs.grain_statistics(np.full((32, 32), .25), self.LAGS)
        self.assertEqual(flat["sigma"], 0.)
        self.assertEqual(flat["mean"], .25)
        self.assertEqual(flat["lags"], [0.] * len(self.LAGS))
        self.assertEqual(flat["spectrum"], [0.] * 32)
        self.assertEqual(failed(gs.compare([flat], [flat])), [])
        moved = gs.grain_statistics(np.full((32, 32), 1.), self.LAGS)
        self.assertEqual(failed(gs.compare([flat], [flat, moved])), ["mean"])
        grain = self.stats((1,), 2.)
        checks = gs.compare([flat], grain)
        self.assertEqual(failed(checks), list(gs.STATISTICS))
        self.assertEqual({c.ratio for c in checks}, {math.inf})

    def test_correlation(self):
        n = (1e5, 1e5)
        self.assertTrue(gs.compare_correlation(
            "pair", [.5], [.5], effective=n).passed)
        self.assertFalse(gs.compare_correlation(
            "pair", [.5], [.6], effective=n).passed)
        self.assertTrue(gs.compare_correlation(
            "correlation", [.5, .51], [.52, .5],
            gs.SPREAD_TOLERANCES).passed)
        with self.assertRaises(ValueError):
            gs.compare_correlation("pair", [.5], [.5])


@unittest.skipIf(np is None, "numpy is missing")
class StatisticsTest(unittest.TestCase):
    """grain_statistics(), pair_correlation() and channel_correlation()."""

    def test_centroid_of_known_spectrum(self):
        # a cosine along x at 30 cycles in 256 pixels: all its power is at
        # one radius, in the ring [7/64, 8/64) cycles per pixel
        x = np.arange(256.)
        values = np.tile(np.cos(2. * math.pi * 30. / 256. * x), (256, 1))
        stats = gs.grain_statistics(values)
        self.assertAlmostEqual(stats["centroid"], 30. / 256., 12)
        self.assertAlmostEqual(stats["spectrum"][7], 1., 12)
        self.assertAlmostEqual(sum(stats["spectrum"]), 1., 12)
        # along the diagonal, at sqrt(2) times 24 cycles in 256 pixels
        values = np.cos(2. * math.pi * 24. / 256. * (x[:, None] + x[None, :]))
        stats = gs.grain_statistics(values)
        self.assertAlmostEqual(stats["centroid"],
                               math.sqrt(2.) * 24. / 256., 12)

    def test_anisotropic_lags(self):
        lags = ((1, 0), (0, 1), (2, 0), (0, 2), (-1, 0), (0, -1))
        stats = gs.grain_statistics(noise(1, 3., 1.), lags)
        acf = dict(zip(lags, stats["lags"]))
        # exp(-d^2 / (4 s^2)): 0.97 and 0.78 along x, 0.78 and 0.37 along y
        self.assertGreater(acf[1, 0] - acf[0, 1], .1)
        self.assertGreater(acf[2, 0] - acf[0, 2], .3)
        self.assertAlmostEqual(acf[-1, 0], acf[1, 0], 12)
        self.assertAlmostEqual(acf[0, -1], acf[0, 1], 12)
        for lag, expected in (((1, 0), .97), ((0, 1), .78), ((0, 2), .37)):
            self.assertAlmostEqual(acf[lag], expected, delta=.03)

    def test_pair_correlation(self):
        first, second = noise(1, 2.), noise(2, 2.)
        self.assertAlmostEqual(gs.pair_correlation(first, first), 1., 12)
        self.assertAlmostEqual(gs.pair_correlation(first, -2. * first), -1.,
                               12)
        stats = gs.grain_statistics(first)
        self.assertLess(abs(gs.pair_correlation(first, second)),
                        4. / math.sqrt(gs.effective_count(stats)))
        self.assertEqual(gs.pair_correlation(first, np.zeros_like(first)),
                         0.)
        # (any shape without a lag, 1-D included)
        self.assertAlmostEqual(gs.pair_correlation(
            np.arange(10.), np.arange(10.)[::-1]), -1., 12)

    def test_pair_correlation_not_finite(self):
        first, second = noise(1, 2.), noise(2, 2.)
        for bad in (math.nan, math.inf, -math.inf):
            for a, b in ((first, second), (second, first)):
                b = b.copy()
                b[3, 4] = bad
                with self.assertRaisesRegex(ValueError, "1 paired value is"):
                    gs.pair_correlation(a, b)
        # a value that the mask or the lag leaves out doesn't count
        nan = second.copy()
        nan[0, 0] = math.nan
        mask = np.ones(first.shape, bool)
        mask[0, 0] = False
        self.assertTrue(math.isfinite(gs.pair_correlation(first, nan, mask)))
        self.assertTrue(math.isfinite(
            gs.pair_correlation(first, nan, lag=(1, 1))))
        both = first.copy()
        both[0, 0] = math.inf
        with self.assertRaisesRegex(ValueError, "2 paired values are"):
            gs.pair_correlation(both, nan)

    def test_pair_correlation_lag(self):
        first = noise(1, 2.)
        for dx, dy in ((13, -9), (-17, 0), (0, 15)):
            # second(x + dx, y + dy) = first(x, y), unrelated without the lag
            second = np.roll(first, (dy, dx), axis=(0, 1))
            self.assertAlmostEqual(
                gs.pair_correlation(first, second, lag=(dx, dy)), 1., 12)
            mask = np.ones(first.shape, bool)
            mask[:40, 100:] = False
            self.assertAlmostEqual(gs.pair_correlation(
                first, second, mask, lag=(dx, dy)), 1., 12)
            self.assertLess(abs(gs.pair_correlation(first, second)), .1)
        # no pair: a lag past the grain, or a mask with none at the lag
        h, w = first.shape
        for lag in ((w, 0), (0, -h), (-w - 3, 1)):
            with self.assertRaisesRegex(ValueError, "no pair"):
                gs.pair_correlation(first, first, lag=lag)
        mask = np.zeros(first.shape, bool)
        mask[:, 0] = True  # (no pair along x)
        with self.assertRaisesRegex(ValueError, "no pair"):
            gs.pair_correlation(first, first, mask, lag=(1, 0))
        with self.assertRaisesRegex(ValueError, "no pair"):
            gs.pair_correlation(first, first, np.zeros(first.shape, bool))

    def test_not_finite(self):
        grain = noise(1, 2.)
        grain[10, 20] = math.nan
        grain[30, 40] = math.inf
        with self.assertRaisesRegex(ValueError,
                                    "^2 measured values are NaN or infinite$"):
            gs.grain_statistics(grain)
        grain[30, 40] = 0.
        with self.assertRaisesRegex(ValueError,
                                    "^1 measured value is NaN or infinite$"):
            gs.grain_statistics(grain)
        grain[30, 40] = math.inf
        mask = np.ones(grain.shape, bool)
        mask[10, 20] = mask[30, 40] = False
        # (outside the mask: the statistics stay finite)
        stats = gs.grain_statistics(grain, ((1, 0), (0, 2)), mask)
        values = ([stats["mean"], stats["sigma"], stats["area"]]
                  + stats["quantiles"] + stats["lags"])
        self.assertTrue(all(math.isfinite(v) for v in values), values)

    def test_channel_correlation(self):
        # two independent fields and their normalised sum
        a, b = noise(1, 2.), noise(2, 2.)
        grain = np.stack([a, b, (a + b) / math.sqrt(2.)], axis=-1)
        matrix = gs.channel_correlation(grain)
        for i in range(3):
            self.assertEqual(matrix[i][i], 1.)
            for j in range(3):
                self.assertAlmostEqual(matrix[i][j], matrix[j][i], 12)
        # (about 4 standard errors of r at s = 2 on 256x256)
        self.assertAlmostEqual(matrix[0][2], math.sqrt(.5), delta=.08)
        self.assertAlmostEqual(matrix[0][1], 0., delta=.08)

    def test_correlation_area(self):
        # the Gaussian's 2 pi s^2, at s for the grain sizes 3.3, 6 and 12
        for size in (3.3, 6., 12.):
            s = FILTER_PER_SIZE * size
            stats = gs.grain_statistics(noise(1, s, shape=(512, 512)))
            self.assertAlmostEqual(stats["area"] / (2. * math.pi * s * s), 1.,
                                   delta=.1, msg=size)
            self.assertAlmostEqual(gs.effective_count(stats),
                                   512 * 512 / stats["area"])
        # white noise: 1
        white = np.random.default_rng(1).standard_normal((256, 256))
        self.assertAlmostEqual(gs.grain_statistics(white)["area"], 1.,
                               delta=.05)

    def test_frames(self):
        frames = np.stack([noise(1, 2.), noise(2, 2.)])
        one = gs.grain_statistics(frames[0])
        both = gs.grain_statistics(frames)
        self.assertEqual(both["count"], 2 * one["count"])
        self.assertAlmostEqual(both["area"] / one["area"], 1., delta=.1)
        self.assertAlmostEqual(both["errors"]["intensity"][0]
                               / one["errors"]["intensity"][0],
                               math.sqrt(.5), delta=.05)

    def test_mask(self):
        values = noise(1, 2.)
        mask = np.zeros(values.shape, bool)
        mask[:, :128] = True
        lags = ((1, 0), (0, 1))
        stats = gs.grain_statistics(values, lags, mask)
        half = gs.grain_statistics(values[:, :128], lags)
        self.assertEqual(stats["count"], half["count"])
        self.assertAlmostEqual(stats["mean"], half["mean"], 14)
        self.assertAlmostEqual(stats["sigma"], half["sigma"], 14)
        for got, expected in zip(stats["quantiles"] + stats["lags"],
                                 half["quantiles"] + half["lags"]):
            self.assertAlmostEqual(got, expected, 12)
        self.assertAlmostEqual(stats["area"], half["area"], 6)
        self.assertIsNone(stats["spectrum"])
        self.assertIsNone(stats["centroid"])
        checks = gs.compare([stats], [stats])
        self.assertEqual([c.statistic for c in checks],
                         ["mean", "intensity", "shape", "lag"])


if __name__ == '__main__':
    unittest.main()
