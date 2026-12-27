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
  finer than the limit as below it, without a blur;
- fit() identifies a blur of 1 pixel of grain of 1.5 pixels, with its size,
  within the C++ test's accuracy, and no blur in unblurred grain of 1.5 and
  3 pixels;
- a channel without grain beside two with grain under a mix gives the
  others' sizes and the mix with its size given (FitOptions.no_grain_size),
  as does a channel whose grain is only float rounding (Fit.no_grain), and
  grain in one channel only a mix of 0, not fitted;
- a black strip without grain leaves the fit unchanged, a plate whose
  green and blue are 0 gives them an intensity of 0 and their mean
  amplitude as the black, the bound of
  FitOptions.non_negative_intensity gives a falling amplitude an
  intensity of 0 (and its mean as the black, unless it is fixed), and
  measure() leaves out the pixels that aren't finite;
- measure() gives grainstats.py's sigma, lag correlations and channel
  correlations on the same pixels (the same quantities);
- compare() passes two seeds and fails a 10 % size change;
- with GRAINFIT_CPP set to the functional_grain_fit program (ctest's
  functional_grain_fit_twin sets it), the numpy
  twin gives the C++ results on the samples that the program writes: the
  plane statistics, the measured statistics and the fit (without and
  with non_negative_intensity, also with a fixed black, and with
  non_negative_amplitude, whose bound two cases make active, at the
  highest and the lowest level) within 1e-9
  (relative to the scale of each statistic: its largest magnitude, 1 for
  the autocorrelations, the mix and the residual), compare()'s verdicts
  exactly; also the fit with FitOptions.no_grain_size in green, and
  bound_amplitude() on the C++ test's random point sets (both bounds,
  each one, a fixed black);
- bound_amplitude() gives the least squares of a brute-force grid search
  under the bound, and fit() with non_negative_amplitude bounds green's
  line at the highest (lowest) level of a convexly falling (rising)
  amplitude and leaves the other channels.
They need numpy, and are skipped without it.
"""

import functools
import json
import math
import os
import subprocess
import sys
import tempfile
import unittest
import warnings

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
# fit()'s SampleError for a sample without grain
NO_GRAIN = ("the sample has no grain (it is the same as the clean plate,"
            " or flat): draw the rectangle over a grainy area of the plate"
            " and, if a clean plate is connected, check that it is the"
            " degrained version of the sample")
# the irregularity of every test's model: one Model of 2048 x 2048 samples
# per plane (about 1 s per plane in numpy), which the C++ dump's planes are
# checked against; the dump's planes of other irregularities are used as
# they are
IRREGULARITY = .6
# the largest errors of the mix and of the sizes allowed under a blur of 1
# pixel with green grainless and its size not given, just above those measured
# (0.015 and 0.125)
BLUR_MIX, BLUR_SIZE = .025, .14
# the black of a single level at -0.5 with non_negative_intensity against
# the rendered amplitude, at most this far apart (relative; just above the
# largest measured, 0.011)
SINGLE_NEGATIVE_BLACK = .015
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


@functools.lru_cache(maxsize=None)
def model(irregularity, seed=SEED):
    """The grainfit.Model of the reference generator (made once per
    irregularity and seed: 2048 x 2048 samples per plane)."""
    return gf.Model([gf.plane_stats(field(irregularity, k, seed))
                     for k in range(3)])


def render(sizes_x, sizes_y, mix, irregularity, side, seed=SEED,
           levels=LEVELS, intensity=INTENSITY, black=BLACK, blur=0.):
    """A sample of the reference generator, (h, w, 3), and its source; with
    a blur, its fields blurred in each strip by the sampled Gaussian kernel
    of that standard deviation (radius ceil(4 blur)), as the C++ test's."""
    pad = int(math.ceil(4. * blur)) if blur > 0. else 0
    kernel = np.exp(-np.arange(-pad, pad + 1, dtype=np.float64) ** 2
                    / (2. * blur * blur)) if pad else np.ones(1)
    kernel /= kernel.sum()
    strips = []
    for i in range(len(levels)):
        y, x = np.mgrid[i * side - pad:(i + 1) * side + pad,
                        -pad:side + pad].astype(np.float64)
        f = np.stack([field(irregularity, k, seed)(x / sizes_x[k],
                                                   y / sizes_y[k])
                      for k in range(3)], -1)
        f = sum(w * f[:, j:j + side] for j, w in enumerate(kernel))
        strips.append(sum(w * f[j:j + side] for j, w in enumerate(kernel)))
    noise = np.concatenate(strips)
    luminance = noise @ np.asarray(gf.REC709)
    mixed = noise * (1. - mix) + luminance[..., None] * mix
    source = np.repeat(np.asarray(levels, np.float64), side)[:, None, None]
    source = np.broadcast_to(source, mixed.shape)
    sample = source + mixed * (source * np.asarray(intensity)
                               + np.asarray(black))
    # float32, as the C++ test's images
    return sample.astype(np.float32), np.array(source, np.float32)


@unittest.skipIf(np is None, "numpy is missing")
class LevelGridTest(unittest.TestCase):
    """LevelGrid, as functional_grain_measure checks ofxsGrainFit.h's."""

    def test_grid(self):
        rng = np.random.default_rng(3)
        sequences = [[(.2, .3), (.25, .9), (.2, 1.7)],
                     [(.2, .3), (.1, .25), (-.4, .3)],
                     [(.5, .5), (.4, .6), (-1., 2.), (-30., 0.)],
                     [(1e-6, 2e-6), (0., 1e-5)],
                     [(1e30, 1.0001e30), (.9e30, 1.1e30)]]
        for s, sequence in enumerate(sequences):
            grid = gf.LevelGrid(256)
            values = np.empty(0)
            for r, (lo, hi) in enumerate(sequence):
                with self.subTest(sequence=s, range=r):
                    before = (grid.exponent, grid.origin)
                    old = grid.cell(values) if values.size else None
                    grid.include(lo, hi)
                    fresh = np.concatenate([[lo, hi],
                                            rng.uniform(lo, hi, 200)])
                    values = np.concatenate([values, fresh])
                    cell = grid.cell(values)
                    self.assertEqual(int(cell.min()), 0)
                    self.assertLess(int(cell.max()), 256)
                    if old is not None:
                        # a value keeps its cell: floor(v / 2w) is
                        # floor(floor(v / w) / 2)
                        shift = grid.exponent - before[0]
                        self.assertTrue(np.array_equal(
                            np.floor(np.ldexp(old + before[1], -shift))
                            - grid.origin, cell[:old.size]))
                    width = math.ldexp(1., grid.exponent)
                    for bins in (1, 3, 8):
                        bin_of = grid.bins(bins)
                        self.assertTrue(np.all(np.diff(bin_of) >= 0))
                        lo_, hi_ = grid.lo, grid.hi
                        if bins == 1 or hi_ - lo_ <= 1e-12 * max(1., abs(hi_)):
                            self.assertFalse(bin_of.any())
                            continue
                        for i in np.flatnonzero(np.diff(bin_of)) + 1:
                            edge = (grid.origin + i) * width
                            for k in range(bin_of[i - 1] + 1, bin_of[i] + 1):
                                exact = lo_ + k * (hi_ - lo_) / bins
                                self.assertLessEqual(abs(edge - exact),
                                                     width / 2.)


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
        cls.model = model(IRREGULARITY)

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
        self.assertFalse(fit.mix_fixed)
        self.assertEqual(fit.black_fixed, [False] * 3)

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
        self.assertFalse(fit.blur_identified or fit.blur_ambiguous)

    def test_blur(self):
        # SeGrain's grain of 1.5 pixels under a blur of 1 pixel on strips of
        # 128 pixels, without and with a mix, within bounds just above the
        # errors measured at this irregularity (the C++ test's cells measure
        # 0.3 and 1.3): the intensity and the black are the generator's,
        # before the blur
        sizes = (1.5, 1.5, 1.5)
        options = gf.MeasureOptions(max_lag=gf.BLUR_LAGS)
        for mix, size_error, intensity_error in ((0., .37, .24),
                                                 (.4, .38, .18)):
            sample, source = render(sizes, sizes, mix, IRREGULARITY, 128,
                                    blur=1.)
            stats = gf.measure(sample, source, options)
            fit = gf.fit(stats, self.model)
            self.assertTrue(fit.blur_identified)
            self.assertGreaterEqual(fit.blur_evidence, gf.BLUR_EVIDENCE)
            self.assertAlmostEqual(fit.blur_sigma, 1., delta=.05)
            np.testing.assert_allclose(fit.size_x, sizes, rtol=size_error)
            np.testing.assert_allclose(fit.size_y, sizes, rtol=size_error)
            np.testing.assert_allclose(fit.intensity, INTENSITY,
                                       rtol=intensity_error)
            np.testing.assert_allclose(fit.black, BLACK, atol=.0065)
            self.assertAlmostEqual(fit.mix, mix, delta=.05)
            # without the blur: the unblurred fit, the same evidence, its
            # sizes no finer
            unblurred = gf.fit(stats, self.model,
                               gf.FitOptions(identify_blur=False))
            self.assertFalse(unblurred.blur_identified
                             or unblurred.blur_ambiguous)
            self.assertEqual(unblurred.blur_sigma, 0.)
            self.assertEqual(unblurred.blur_evidence, fit.blur_evidence)
            self.assertTrue((unblurred.size_x >= fit.size_x).all())
            self.assertTrue((unblurred.size_y >= fit.size_y).all())
        # no blur in unblurred grain
        for size in (1.5, 3.):
            sizes = (size,) * 3
            sample, source = render(sizes, sizes, 0., IRREGULARITY, 128)
            fit = gf.fit(gf.measure(sample, source), self.model)
            self.assertFalse(fit.blur_identified or fit.blur_ambiguous)
            self.assertEqual(fit.blur_sigma, 0.)
            np.testing.assert_allclose(fit.size_x, sizes, rtol=.03)

    def test_one_level_fixes_the_black(self):
        sizes = (3.34, 2.94, 2.55)
        sample, source = render(sizes, sizes, 0., .6, 128, levels=(.5,))
        stats = gf.measure(sample, source)
        fit = gf.fit(stats, self.model)
        self.assertEqual(fit.black_fixed, [True] * 3)
        self.assertEqual(list(fit.black), [0.] * 3)
        fit = gf.fit(stats, self.model, gf.FitOptions(fixed_black=.01,
                                                      fixed_mix=.25))
        self.assertEqual(list(fit.black), [.01] * 3)
        self.assertTrue(fit.mix_fixed)
        self.assertEqual(fit.mix, .25)

    def test_grainless_channel(self):
        # green without grain beside red and blue under a mix of 0.3: with
        # its size given, the mix and the other sizes as the C++ test's on
        # strips of 128 pixels (measured: the mix 0.309, the sizes up to
        # 2.4 % off); before, the mix came out 0.04
        sizes_x, sizes_y = (3.2, 2.4, 4.), (2.6, 2.4, 3.4)
        sample, source = render(sizes_x, sizes_y, .3, .6, 128,
                                intensity=(.5, 0., 1.), black=(.02, 0., 0.))
        stats = gf.measure(sample, source)
        fit = gf.fit(stats, self.model, gf.FitOptions(
            no_grain_size=(None, (2.4, 2.4), None)))
        self.assertAlmostEqual(fit.mix, .3, delta=.015)
        self.assertFalse(fit.mix_fixed)
        np.testing.assert_allclose(fit.size_x, sizes_x, rtol=.03)
        np.testing.assert_allclose(fit.size_y, sizes_y, rtol=.03)
        self.assertEqual((fit.intensity[1], fit.black[1]), (0., 0.))
        self.assertEqual(fit.no_grain, [False, True, False])
        # a fixed black is not green's: its intensity stays 0
        black = gf.fit(stats, self.model, gf.FitOptions(fixed_black=.06))
        self.assertEqual((black.intensity[1], black.black[1]), (0., .06))
        # green's grain only float rounding: no grain, the same fit
        rounded, _ = render(sizes_x, sizes_y, .3, .6, 128,
                            intensity=(.5, 0., 1.), black=(.02, 2e-7, 0.))
        stats = gf.measure(rounded, source)
        self.assertTrue(0. < max(s.sigma[1] for s in stats.levels)
                        < gf.MIN_GRAIN_SIGMA)
        same = gf.fit(stats, self.model, gf.FitOptions(
            no_grain_size=(None, (2.4, 2.4), None)))
        self.assertEqual(same.no_grain, [False, True, False])
        np.testing.assert_array_equal(same.size_x, fit.size_x)
        self.assertEqual((same.mix, same.intensity[1], same.black[1]),
                         (fit.mix, 0., 0.))
        # under a blur of 1 pixel, without green's size: the hidden field
        # has the mean of the measured fields' lengths, blurred
        blurred, blurred_source = render(sizes_x, sizes_y, .3, .6, 128,
                                         intensity=(.5, 0., 1.),
                                         black=(.02, 0., 0.), blur=1.)
        fit = gf.fit(gf.measure(blurred, blurred_source,
                                gf.MeasureOptions(max_lag=gf.BLUR_LAGS)),
                     self.model)
        self.assertTrue(fit.blur_identified)
        self.assertAlmostEqual(fit.blur_sigma, 1., delta=.05)
        self.assertAlmostEqual(fit.mix, .3, delta=BLUR_MIX)
        np.testing.assert_allclose(fit.size_x[::2], sizes_x[::2],
                                   rtol=BLUR_SIZE)
        np.testing.assert_allclose(fit.size_y[::2], sizes_y[::2],
                                   rtol=BLUR_SIZE)
        # a noGrainSize of 0 along one axis is no field, as along both,
        # under the blur too (no autocorrelation of a 0 length, no warning)
        stats = gf.measure(blurred, blurred_source,
                           gf.MeasureOptions(max_lag=gf.BLUR_LAGS))
        with warnings.catch_warnings():
            warnings.simplefilter("error")
            fits = [gf.fit(stats, self.model, gf.FitOptions(
                no_grain_size=(None, size, None)))
                    for size in ((0., 0.), (0., 2.4))]
            # without a mix, the absent field's channel has a variance of 0
            unmixed = gf.fit(stats, self.model, gf.FitOptions(
                fixed_mix=0., no_grain_size=(None, (0., 0.), None)))
        self.assertTrue(math.isfinite(unmixed.residual))
        self.assertTrue(math.isfinite(fits[0].residual))
        self.assertEqual((fits[1].mix, fits[1].residual),
                         (fits[0].mix, fits[0].residual))
        np.testing.assert_array_equal(fits[1].size_y[::2],
                                      fits[0].size_y[::2])
        # grain in red only: the mix is 0, not fitted
        sample[..., 2] = source[..., 2]
        fit = gf.fit(gf.measure(sample, source), self.model)
        self.assertEqual((fit.mix, fit.mix_fixed), (0., True))

    def test_non_negative_intensity(self):
        # green's amplitude falls with the level: the bound sets its
        # intensity to 0 and its black to the mean amplitude
        sizes = (3.34, 2.94, 2.55)
        stats = gf.measure(*render(sizes, sizes, 0., .6, 128,
                                   intensity=(0., -.02, .5),
                                   black=(.05, .06, .01)))
        free = gf.fit(stats, self.model)
        self.assertLess(free.intensity[1], 0.)
        self.assertEqual(free.intensity_at_zero, [False] * 3)
        bound = gf.fit(stats, self.model,
                       gf.FitOptions(non_negative_intensity=True))
        weights = np.array([s.pixel_count for s in stats.levels], float)
        mean_level = (weights * np.array([s.level[1] for s in stats.levels])
                      ).sum() / weights.sum()
        self.assertEqual(bound.intensity[1], 0.)
        self.assertTrue(bound.intensity_at_zero[1])
        self.assertAlmostEqual(
            bound.black[1], free.black[1] + free.intensity[1] * mean_level,
            delta=1e-12)
        self.assertEqual(bound.intensity[2], free.intensity[2])
        self.assertEqual(bound.black[2], free.black[2])
        # with a fixed black above the amplitude, the bound keeps the black
        fixed = gf.fit(stats, self.model, gf.FitOptions(fixed_black=.06))
        bound = gf.fit(stats, self.model, gf.FitOptions(
            fixed_black=.06, non_negative_intensity=True))
        self.assertLess(fixed.intensity[1], 0.)
        self.assertEqual(list(bound.black), [.06] * 3)
        self.assertEqual(bound.intensity_at_zero,
                         [bool(i < 0.) for i in fixed.intensity])
        np.testing.assert_array_equal(bound.intensity,
                                      np.maximum(fixed.intensity, 0.))
        # a single level at -0.5 (a float plate), an amplitude of 0.23: the
        # bound tells the intensity from the black, which keeps the grain
        # (before, the black stayed fixed at 0 and the grain was lost)
        stats = gf.measure(*render(sizes, sizes, 0., .6, 128, levels=(-.5,),
                                   intensity=(0.,) * 3, black=(.23,) * 3))
        free = gf.fit(stats, self.model)
        self.assertTrue(all(i < 0. for i in free.intensity))
        self.assertEqual(free.black_fixed, [True] * 3)
        bound = gf.fit(stats, self.model,
                       gf.FitOptions(non_negative_intensity=True))
        self.assertEqual(list(bound.intensity), [0.] * 3)
        self.assertEqual(bound.intensity_at_zero, [True] * 3)
        self.assertEqual(bound.black_fixed, [False] * 3)
        np.testing.assert_allclose(bound.black, .23,
                                   rtol=SINGLE_NEGATIVE_BLACK)
        kept = gf.fit(stats, self.model, gf.FitOptions(
            fixed_black=.06, non_negative_intensity=True))
        self.assertEqual((list(kept.black), kept.black_fixed),
                         ([.06] * 3, [True] * 3))


    def test_non_negative_amplitude(self):
        # green's grain scaled per strip so that its amplitude falls (rises)
        # convexly with the level: the free line is negative at the highest
        # (lowest) level, and the bound gives green the line that is 0 there
        sizes = (3.34, 2.94, 2.55)
        sample, source = render(sizes, sizes, 0., .6, 128,
                                intensity=(.5, 0., 1.), black=(.02, .05, 0.))
        for factors, falling in (((4., 1., .2, .1), True),
                                 ((.01, .04, .2, 4.), False)):
            scaled = sample.copy()
            scale = np.repeat(np.asarray(factors, np.float64), 128)
            scaled[..., 1] = (source[..., 1] + (
                sample[..., 1].astype(np.float64) - source[..., 1])
                * scale[:, None]).astype(np.float32)
            stats = gf.measure(scaled, source)
            levels = [s.level[1] for s in stats.levels]
            edge, other = ((max(levels), min(levels)) if falling
                           else (min(levels), max(levels)))
            free = gf.fit(stats, self.model)
            bound = gf.fit(stats, self.model,
                           gf.FitOptions(non_negative_amplitude=True))
            self.assertLess(free.black[1] + free.intensity[1] * edge, 0.)
            self.assertEqual(free.amplitude_bounded, [False] * 3)
            self.assertEqual(bound.amplitude_bounded, [False, True, False])
            self.assertAlmostEqual(bound.black[1] + bound.intensity[1] * edge,
                                   0., delta=1e-15)
            self.assertGreater(bound.black[1] + bound.intensity[1] * other,
                               0.)
            self.assertEqual(bound.intensity[1] < 0., falling)
            self.assertEqual(bound.intensity_at_zero, [False] * 3)
            for k in (0, 2):
                self.assertEqual((bound.intensity[k], bound.black[k]),
                                 (free.intensity[k], free.black[k]))
        with self.assertRaises(ValueError):
            gf.fit(stats, self.model, gf.FitOptions(
                non_negative_amplitude=True, non_negative_intensity=True))


@unittest.skipIf(np is None, "numpy is missing")
class BoundAmplitudeTest(unittest.TestCase):
    """bound_amplitude() against a brute-force grid search."""

    @staticmethod
    def squares(level, amplitude, weight, i, b):
        """The weighted squares of the lines (i, b) (arrays)."""
        e = amplitude[None, :] - b[:, None] - i[:, None] * level[None, :]
        return (weight[None, :] * e * e).sum(1)

    def brute_force(self, level, amplitude, weight, fixed_black):
        """The least weighted squares over a feasible grid, refined twice
        around its best, and that line."""
        ci, cb = 0., 0. if fixed_black is None else fixed_black
        best = math.inf
        for step in (.2, .01, .001):
            offsets = np.arange(-100, 101) * step
            i = (ci if step != .2 else 0.) + offsets
            if fixed_black is None:
                b = (cb if step != .2 else 0.) + offsets
                i, b = np.meshgrid(i, b)
                i, b = i.ravel(), b.ravel()
            else:
                b = np.full_like(i, fixed_black)
            used = level[weight > 0.]  # (a point of weight 0 bounds nothing)
            feasible = np.all(b[:, None] + i[:, None] * used[None, :] >= 0.,
                              1)
            if not feasible.any():
                return math.inf, ci, cb
            e = np.where(feasible, self.squares(level, amplitude, weight,
                                                i, b), math.inf)
            j = int(np.argmin(e))
            best, ci, cb = float(e[j]), float(i[j]), float(b[j])
        return best, ci, cb

    def test_optimum(self):
        rng = np.random.default_rng(7)
        met = set()
        for t in range(200):
            n = int(rng.integers(3, 7))
            level = rng.uniform(-1., 2., n)
            amplitude = rng.uniform(-1., 1., n)
            weight = rng.uniform(.1, 3., n)
            if t % 2:
                # a point of weight 0 outside the levels must not move the
                # bounds
                level = np.append(level, -2.5 if t % 3 else 3.5)
                amplitude = np.append(amplitude, rng.uniform(-1., 1.))
                weight = np.append(weight, 0.)
            used = level[weight > 0.]
            fixed = (t % 4 == 3)
            if fixed:
                b0 = -.5 + (t % 7) / 6.
                i0 = float((weight * level * (amplitude - b0)).sum()
                           / (weight * level * level).sum())
            else:
                ml = (weight * level).sum() / weight.sum()
                ma = (weight * amplitude).sum() / weight.sum()
                i0 = float((weight * (level - ml) * (amplitude - ma)).sum()
                           / (weight * (level - ml) ** 2).sum())
                b0 = float(ma - i0 * ml)
            i, b, bounded = gf.bound_amplitude(level, amplitude, weight,
                                               fixed, i0, b0)
            with self.subTest(case=t):
                if np.all(b0 + i0 * used >= 0.):
                    self.assertEqual((i, b, bounded), (i0, b0, False))
                    met.add("unchanged")
                    continue
                brute, _, _ = self.brute_force(level, amplitude, weight,
                                               b0 if fixed else None)
                if fixed and math.isinf(brute):
                    self.assertEqual((i, b, bounded), (i0, b0, False))
                    met.add("refused")
                    continue
                self.assertTrue(bounded)
                self.assertTrue(np.all(b + i * used >= -1e-12))
                e = float(self.squares(level, amplitude, weight,
                                       np.array([i]), np.array([b]))[0])
                self.assertLessEqual(e, brute + 1e-12)
                self.assertLessEqual(brute - e, 1e-2 * (1. + brute))
                if fixed:
                    self.assertEqual(b, b0)
                    met.add("clamped")
                    continue
                at_lo = abs(b + i * used.min()) <= 1e-12
                at_hi = abs(b + i * used.max()) <= 1e-12
                self.assertTrue(at_lo or at_hi)
                met.add("both" if at_lo and at_hi else
                        "low" if at_lo else "high")
        self.assertEqual(met, {"unchanged", "refused", "clamped", "both",
                               "low", "high"})

    def test_black_below_zero_at_level_zero(self):
        # no intensity keeps a fixed black below 0 at 0 at a level exactly
        # 0 (random levels never are): the line is left as it is
        level = np.array([0., .5, 1.])
        self.assertEqual(
            gf.bound_amplitude(level, .4 * level, np.ones(3), True, .5, -.1),
            (.5, -.1, False))

    def test_no_grain(self):
        # no grain (Fit.no_grain: every amplitude of weight above 0 is 0) at
        # a fixed black below 0: no intensity, no bound; a point of weight 0
        # with an amplitude doesn't count as grain
        self.assertEqual(
            gf.bound_amplitude([.2, .5, .8], [0., 0., 1.], [100., 100., 0.],
                               True, 0., -.1),
            (0., -.1, False))


@unittest.skipIf(np is None, "numpy is missing")
class NoGrainTest(unittest.TestCase):
    """A level without grain, channels without signal, and pixels that
    aren't finite."""

    @classmethod
    def setUpClass(cls):
        cls.model = model(IRREGULARITY)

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

    def test_no_signal(self):
        # a plate whose green and blue are 0, with or without grain there:
        # their levels can't tell an intensity, which is 0, and their black
        # is their mean amplitude; red is fitted on its own
        sizes = (3.34, 2.94, 2.55)
        for keep_grain in (False, True):
            for levels in ((.3,), LEVELS):
                with self.subTest(keep_grain=keep_grain, levels=levels):
                    sample, source = render(sizes, sizes, 0., .6, 128,
                                            levels=levels,
                                            black=(0., .01, .01))
                    sample[..., 1:] = (sample[..., 1:] - source[..., 1:]
                                       if keep_grain else 0.)
                    source[..., 1:] = 0.
                    with np.errstate(all="raise"):
                        fit = gf.fit(gf.measure(sample, source), self.model)
                    self.assertEqual(fit.black_fixed,
                                     [len(levels) == 1, False, False])
                    self.assertEqual(fit.no_signal, [False, True, True])
                    self.assertEqual(list(fit.intensity[1:]), [0.] * 2)
                    # the grain's own amplitude, averaged over the levels
                    amplitude = (np.mean(levels) * np.asarray(INTENSITY[1:])
                                 + .01 if keep_grain else np.zeros(2))
                    np.testing.assert_allclose(fit.black[1:], amplitude,
                                               rtol=.1)
                    self.assertAlmostEqual(fit.intensity[0], INTENSITY[0],
                                           delta=.1 * INTENSITY[0])
                    self.assertAlmostEqual(fit.black[0], 0., delta=.02)
                    for value in (fit.size_x, fit.size_y, fit.skew):
                        self.assertTrue(np.all(np.isfinite(value)))
        # a green flat at 0.5 beside red and blue that spread: green's black
        # alone is fixed at 0, and its intensity is its amplitude over 0.5
        sample, source = render(sizes, sizes, 0., .6, 128,
                                black=(0., .01, .01))
        sample[..., 1] = sample[..., 1] - source[..., 1] + .5
        source = source.copy()
        source[..., 1] = .5
        fit = gf.fit(gf.measure(sample, source), self.model)
        self.assertEqual(fit.black_fixed, [False, True, False])
        self.assertEqual(fit.no_signal, [False] * 3)
        self.assertEqual(fit.above_limit, [False] * 3)
        self.assertEqual(fit.black[1], 0.)
        amplitude = .5 * INTENSITY[1] + .01
        self.assertAlmostEqual(fit.intensity[1], amplitude / .5,
                               delta=.1 * amplitude / .5)
        for k, black in ((0, 0.), (2, .01)):
            self.assertAlmostEqual(fit.intensity[k], INTENSITY[k],
                                   delta=.1 * INTENSITY[k])
            self.assertAlmostEqual(fit.black[k], black, delta=.02)

    def test_wrong_source(self):
        # a clean plate that doesn't match the sample (a constant red 0.3
        # under grey strips): the strips are taken for grain, and the sizes
        # of red and green come out at the lookup's coarse end (blue's,
        # un-mixed with the mix that the strips give, about 0.76, comes out
        # coarse but below it)
        sizes = (3.34, 2.94, 2.55)
        sample, source = render(sizes, sizes, 0., .6, 128)
        source = np.zeros_like(source)
        source[..., 0] = .3
        fit = gf.fit(gf.measure(sample, source), self.model)
        self.assertEqual(fit.above_limit[:2], [True] * 2)
        self.assertEqual(fit.black_fixed, [True, False, False])
        self.assertEqual(fit.no_signal, [False, True, True])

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
                power = level.sigma[c] ** 2
                self.assertAlmostEqual(level.acov_x[c, 0] / power,
                                       ref["lags"][0], delta=1e-12)
                self.assertAlmostEqual(level.acov_y[c, 2] / power,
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
        # one source per frame: as many as the frames
        frames = np.stack([image, image])
        gf.measure(frames, frames, gf.MeasureOptions(level_bins=1))
        with self.assertRaises(ValueError):
            gf.measure(frames, np.stack([image] * 3))
        with self.assertRaises(ValueError):
            gf.fit(gf.SampleStats([]), gf.Model([]))
        with self.assertRaises(ValueError):
            gf.plane_stats(lambda x, y: np.full(x.shape, .25), 4, .25)
        sizes = (3., 3., 3.)
        stats = gf.measure(*render(sizes, sizes, 0., .6, 64, levels=(.5,)))
        # a max_lag below 1 is the default, a quarter of the side, as in C++
        negative = gf.measure(*render(sizes, sizes, 0., .6, 64,
                                      levels=(.5,)),
                              gf.MeasureOptions(max_lag=-1))
        self.assertEqual(negative.levels[0].acov_x.shape, (3, 16))
        m = gf.Model([gf.plane_stats(field(.6, k), 256) for k in range(3)])
        gf.fit(stats, m)
        for scale in (0., -1., math.nan):
            with self.assertRaises(ValueError):
                gf.fit(stats, m, gf.FitOptions(render_scale=(1., scale)))
        for mix in (1., -1.5):
            with self.assertRaises(ValueError):
                gf.fit(stats, m, gf.FitOptions(fixed_mix=mix))
        for size in ((-1., 1.), (1., math.nan), 2.4, (2.4,), (1., 2., 3.)):
            with self.assertRaises(ValueError):
                gf.fit(stats, m, gf.FitOptions(
                    no_grain_size=(None, size, None)))
        # a sample without grain (its clean source): a SampleError, with
        # ofxsGrainFit.cpp's message
        source = render(sizes, sizes, 0., .6, 64, levels=(.5,))[1]
        with self.assertRaises(gf.SampleError) as caught:
            gf.fit(gf.measure(source, source), m)
        self.assertEqual(str(caught.exception), NO_GRAIN)
        # a float plate at the level 100 that differs from its clean plate by
        # 1 ulp up or down: no grain either, as the threshold scales with the
        # level
        plate = np.full((64, 64, 3), 100., np.float32)
        ulp = np.random.default_rng(1).integers(-1, 2, plate.shape)
        rounded = np.where(ulp < 0, np.nextafter(plate, np.float32(0.)),
                           np.where(ulp > 0,
                                    np.nextafter(plate, np.float32(200.)),
                                    plate))
        with self.assertRaises(gf.SampleError) as caught:
            gf.fit(gf.measure(rounded, plate), m)
        self.assertEqual(str(caught.exception), NO_GRAIN)


def _load_case(directory, name):
    """The C++ dump of one case: its description, its frames and sources."""
    with open(os.path.join(directory, name + ".json"),
              encoding="utf-8") as f:
        case = json.load(f)
    raw = np.fromfile(os.path.join(directory, name + ".f32"), np.float32)
    shape = (case["height"], case["width"], 4)
    images = raw.reshape((2 * case["frames"],) + shape)
    return case, images[:case["frames"]], images[case["frames"]:]


def _dump_model(case):
    """The Model of a C++ dump's planes (planeStats() at its defaults)."""
    planes = []
    for k in range(3):
        pre = "plane%d_" % k
        rho_x = np.asarray(case[pre + "rho_x"], np.float64)
        half = len(rho_x) - 1
        planes.append(gf.PlaneStats(
            case[pre + "variance"], 1. / 16., half,
            np.reshape(case[pre + "rho"], (2 * half + 1, 2 * half + 1)),
            rho_x, np.asarray(case[pre + "rho_y"], np.float64)))
    return gf.Model(planes)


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
            self.assertEqual(len(names), 20)
            first = None
            for name in names:
                with self.subTest(case=name):
                    first = self.check_case(directory, name, first)
            # bound_amplitude() on the C++ test's point sets
            with open(os.path.join(directory, "bounded_lines.json"),
                      encoding="utf-8") as f:
                lines = json.load(f)
            self.assertEqual(len(lines), 40)
            kinds = set()
            for t, line in enumerate(lines):
                with self.subTest(line=t):
                    i, b, bounded = gf.bound_amplitude(
                        line["level"], line["amplitude"], line["weight"],
                        line["black_fixed"], *line["free"])
                    expected = line["bounded_line"]
                    self.close([i, b], expected[:2], "bounded line %d" % t,
                               max(1., abs(expected[0]), abs(expected[1])))
                    self.assertEqual(float(bounded), expected[2])
                    kinds.add((line["black_fixed"], bool(bounded)))
            self.assertEqual(len(kinds), 4)

    def check_case(self, directory, name, first):
        case, frames, source = _load_case(directory, name)
        if (case["irregularity"], case["seed"]) == (IRREGULARITY, SEED):
            m = model(IRREGULARITY)
            for k, plane in enumerate(m.planes):
                pre = "plane%d_" % k
                self.close(plane.variance, case[pre + "variance"], pre)
                self.close(plane.rho_x, case[pre + "rho_x"], pre + "rho_x")
                self.close(plane.rho_y, case[pre + "rho_y"], pre + "rho_y")
                self.close(np.ravel(plane.rho), case[pre + "rho"],
                           pre + "rho")
        else:
            m = _dump_model(case)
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
        for key in ("size_x", "size_y", "intensity", "black", "skew"):
            self.close(getattr(fit, key), case[key], name + " " + key)
        blur_sigma, identified, ambiguous, evidence = case["blur"]
        self.close(fit.blur_sigma, blur_sigma, name + " blur sigma", 1.)
        self.assertEqual((fit.blur_identified, fit.blur_ambiguous),
                         (bool(identified), bool(ambiguous)))
        self.close(fit.blur_evidence, evidence, name + " blur evidence",
                   max(1., abs(evidence)))
        self.assertEqual([float(b) for b in fit.below_limit],
                         case["below_limit"])
        self.assertEqual([float(b) for b in fit.above_limit],
                         case["above_limit"])
        self.close(fit.mix, case["mix"], name + " mix", 1.)
        self.close(fit.residual, case["residual"], name + " residual", 1.)
        self.assertEqual(fit.mix_fixed, case["mix_fixed"])
        self.assertEqual([float(b) for b in fit.black_fixed],
                         case["black_fixed"])
        self.assertEqual([float(b) for b in fit.no_signal],
                         case["no_signal"])
        self.assertEqual([float(b) for b in fit.no_grain],
                         case["no_grain"])
        for key, options in (
                ("non_negative", gf.FitOptions(non_negative_intensity=True)),
                ("fixed_black_non_negative", gf.FitOptions(
                    fixed_black=.06, non_negative_intensity=True)),
                ("non_negative_amplitude", gf.FitOptions(
                    non_negative_amplitude=True))):
            bound = gf.fit(stats, m, options)
            self.close(bound.intensity, case[key + "_intensity"],
                       name + " " + key + " intensity")
            self.close(bound.black, case[key + "_black"],
                       name + " " + key + " black")
            self.assertEqual([float(z) for z in bound.intensity_at_zero],
                             case[key + "_at_zero"])
            self.assertEqual([float(z) for z in bound.amplitude_bounded],
                             case[key + "_bounded"])
        if name.startswith("amplitude_bound_"):
            self.assertEqual(case["non_negative_amplitude_bounded"],
                             [0., 1., 0.])
        # FitOptions.no_grain_size in green, ignored where green has grain
        given = gf.fit(stats, m, gf.FitOptions(
            no_grain_size=(None, case["given_size"], None)))
        for key in ("size_x", "size_y"):
            self.close(getattr(given, key), case["given_" + key],
                       name + " given " + key)
        mix, residual, blur_sigma, identified = case["given_fit"]
        self.close(given.mix, mix, name + " given mix", 1.)
        self.close(given.residual, residual, name + " given residual", 1.)
        self.close(given.blur_sigma, blur_sigma, name + " given blur", 1.)
        self.assertEqual(given.blur_identified, bool(identified))
        first = first or stats
        comparison = gf.compare(first, stats)
        self.assertEqual(comparison.passed, case["compare_first"]["pass"])
        self.assertEqual(len(comparison.failures),
                         case["compare_first"]["failures"])
        self.assertEqual(comparison.statistics,
                         case["compare_first"]["statistics"])
        return first


if __name__ == "__main__":
    unittest.main()
