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
"""The measured numbers of doc/film-grain.md: python3 -I doc/film-grain-numbers.py.

It prints, on the reference generator of parity/test_grainfit.py (SeGrain's
model on the numpy port of ofxsNoise.h's 2-octave fBm, seeds 134 and 271):
- section 6.2: the standard deviation of the noise at a size of 3.3
  pixels, on 512 x 512 pixels, per irregularity;
- section 6.3: the correlation between frames at the lags 1, 2 and 16, on
  256 x 256 pixels at the sizes 1.5 and 3.3, per irregularity;
- section 8.5: the size limit 1 / u0 of each channel's plane along x and
  along y, per irregularity;
- sections 8.4 and 8.8: the correlation area over the size squared, and the
  ratio of compare()'s separable area (grainfit.py) to the 2-D area of
  grainstats.py, from 1.5 to 12 pixels;
- section 8.6: the blur fit on unblurred grain with plane tables of 1024
  and 2048 samples a side.
The accuracy tables of sections 8.4 and 8.6, the evidence of the blurs,
the round trips under a blur and the run times are printed by the C++
functional test, tests/cmake/functional/grain_fit.cpp. Needs numpy; takes
about two minutes.
"""

import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                os.pardir, "parity"))

import numpy as np  # pylint: disable=wrong-import-position
import grainfit as gf  # pylint: disable=wrong-import-position
import grainstats as gs  # pylint: disable=wrong-import-position
import test_grainfit as ref  # pylint: disable=wrong-import-position

IRREGULARITIES = (0., .3, .6, 1., 1.3, 1.5, 2.)
SEEDS = (134., 271.)


def pixels(side):
    """The pixel coordinates (x, y) of a side x side region."""
    y, x = np.mgrid[0:side, 0:side].astype(np.float64)
    return x, y


def noise_std():
    """Section 6.2."""
    x, y = pixels(512)
    print("6.2: the standard deviation of the noise at 3.3 pixels, 512 x 512")
    for irr in IRREGULARITIES:
        std = [float(ref.field(irr, 0, seed)(x / 3.3, y / 3.3).std())
               for seed in SEEDS]
        print("  irregularity %.1f: %s" % (irr, ", ".join(
            "%.3f" % s for s in std)))


def frame_correlations():
    """Section 6.3."""
    x, y = pixels(256)
    print("6.3: the correlation between frames 0 and 1, 2, 16, 256 x 256")
    for irr in (0., .6, 1.3):
        for size in (1.5, 3.3):
            first = ref.field(irr, 0)(x / size, y / size).ravel()
            lags = []
            for lag in (1, 2, 16):
                other = ref.field(irr, 0, frame=float(lag))(x / size,
                                                            y / size).ravel()
                lags.append(float(np.corrcoef(first, other)[0, 1]))
            print("  irregularity %.1f, size %.1f: %s" % (irr, size, ", ".join(
                "%+.3f" % r for r in lags)))


def limits():
    """Section 8.5."""
    print("8.5: the size limit 1 / u0, over the 2 seeds, 3 channels, x and y")
    for irr in IRREGULARITIES:
        values = []
        for seed in SEEDS:
            for k in range(3):
                plane = gf.plane_stats(ref.field(irr, k, seed))
                for table in (plane.rho_x, plane.rho_y):
                    values.append(gf._limits(table, plane.step)[0])  # pylint: disable=protected-access
        print("  irregularity %.1f: %.3f to %.3f" % (irr, min(values),
                                                     max(values)))


def areas():
    """Sections 8.4 and 8.8."""
    print("8.4, 8.8: the correlation area / size^2, and separable / 2-D")
    for size in (1.5, 3.3, 6., 12.):
        sizes = (size,) * 3
        sample, source = ref.render(sizes, sizes, 0., .6, 512, levels=(.5,))
        stats = gf.measure(sample, source, gf.MeasureOptions(max_lag=64))
        grain = sample.astype(np.float64) - source
        for c in range(3):
            separable = gf.correlation_area(stats.levels[0], c)
            two_d = gs.grain_statistics(grain[..., c])["area"]
            print("  size %4.1f, channel %d: area %.3f s^2 (2-D: %.3f s^2),"
                  " separable / 2-D %.3f" % (size, c, separable / size ** 2,
                                              two_d / size ** 2,
                                              separable / two_d))


def table_samples():
    """Section 8.6: the blur fit on unblurred grain, with the plane tables
    of 1024 x 1024 and 2048 x 2048 samples."""
    print("8.6: unblurred grain of 1.5 and 3 pixels, 512 and 128 pixels,"
          " per table size: fits with a blur identified or ambiguous,"
          " largest evidence and size error")
    for samples in (1024, 2048):
        identified, ambiguous, total, evidence, error = 0, 0, 0, 0., 0.
        for irr in (.3, 1.3):
            for seed in SEEDS:
                model = gf.Model([gf.plane_stats(ref.field(irr, k, seed),
                                                 samples) for k in range(3)])
                for side in (512, 128):
                    for size in (1.5, 3.):
                        sizes = (size,) * 3
                        sample, source = ref.render(sizes, sizes, 0., irr,
                                                    side, seed)
                        options = gf.MeasureOptions(max_lag=gf.BLUR_LAGS)
                        fit = gf.fit(gf.measure(sample, source, options),
                                     model)
                        total += 1
                        identified += fit.blur_identified
                        ambiguous += fit.blur_ambiguous
                        evidence = max(evidence, fit.blur_evidence)
                        error = max(error, float(np.max(np.abs(
                            np.concatenate((fit.size_x, fit.size_y))
                            / size - 1.))))
        print("  %d x %d: identified %d/%d, ambiguous %d/%d, largest evidence"
              " %.1f, size error %.3f" % (samples, samples, identified, total,
                                          ambiguous, total, evidence, error))


def main():
    noise_std()
    frame_correlations()
    limits()
    areas()
    table_samples()


if __name__ == "__main__":
    main()
