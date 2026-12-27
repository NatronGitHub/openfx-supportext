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
"""The statistics of a grain, and their comparison between two grains.

A grain is random, so two renders of it are never compared pixel by pixel:
the statistics of the grain, the output minus the input, are, one channel
at a time:
- its histogram: the mean and the standard deviation sigma (the
  intensity), and the shape, the quantiles at RANKS of the grain minus its
  mean, divided by sigma;
- its power spectrum: the radial average of the squared modulus of its
  Fourier transform, in the rings of SPECTRUM_BINS, normalised to a sum
  of 1. Its centroid, the mean spatial frequency, gives the grain size,
  and the L1 distance between two normalised spectra the difference of
  their shapes;
- its autocorrelation at given (dx, dy) pixel lags, so that the
  correlation along x and along y are apart;
- its correlation area, the sum of its squared autocorrelation over the
  lags, which gives the effective number of independent samples, the
  pixel count divided by that area.
pair_correlation() correlates two grains: two channels of one render
(channel_correlation() gives the matrix), two frames, or two seeds,
optionally with the second shifted by a pixel lag; like grain_statistics(),
it refuses NaN and infinite values.

The input is numpy arrays: the grain of one channel, (h, w), or of several
frames, (frames, h, w), and optionally a mask of the pixels to measure (the
pixels of one source level, say). Nothing here depends on a host or a
plug-in.

compare() compares the statistics of two grains (expected and actual),
each given by one or more samples, such as the renders at several seeds.
Each statistic, averaged over the samples, may differ by a bound made of a
floor and a number of standard errors of the difference. TOLERANCES takes
the larger of the floor and the standard errors, computed from the
effective number of samples; SPREAD_TOLERANCES adds the floor to the
standard errors, computed from the spread of the samples. A paired
comparison compares the samples of the same rank (seed s with seed s),
within the floor plus a number of times the largest difference between two
samples of one side (sample_spread()). compare_repeat() checks that grains
that must repeat, two seeds or two frames, correlate at least REPEAT.

The two plug-in repositories each use one rule. openfx-misc's grain tests
take SPREAD_TOLERANCES (or their own floors) with compare() and
compare_correlation(), and compare_repeat() for their seed repeats.
openfx-io's SeGrain tests take a paired compare() with floors of 0 and twice
the spread, and bound its differences by their cases' own tolerances,
twice the spread that sample_spread() measures.
"""

import collections
import itertools
import math
import statistics

import numpy as np

# the ranks of the shape quantiles
RANKS = (.01, .05, .1, .25, .5, .75, .9, .95, .99)
# the radial frequency bins of the power spectrum, in cycles per pixel
SPECTRUM_BINS = (0., .5, 33)  # first edge, last edge, edges
# a standard deviation below this is no grain (a flat output)
FLAT = 1e-9
# the least correlation of two grains that must repeat (compare_repeat())
REPEAT = .99
# the largest lag, in pixels along x and y, of the correlation area
AREA_LAG = 32
# the statistics of one channel that compare() compares
STATISTICS = ("mean", "intensity", "shape", "size", "spectrum", "lag")

# One statistic of compare(): the element of the largest ratio of the
# difference to its bound (index; None for the spectrum, whose L1 distance
# is compared), the expected and actual values there (None for the
# spectrum), the difference, its bound, their ratio (infinite for a
# difference over a bound 0, 0 for both 0), and whether the difference is
# within the bound.
Check = collections.namedtuple(
    "Check", "statistic index expected actual difference bound ratio passed")

# The tolerances of compare(): floors, {statistic: the least bound};
# standard_errors, the number of standard errors of the difference in the
# bound (or, for a paired compare(), of the largest difference between two
# samples of one side); spread, False for the larger of the floor and the
# standard errors computed from each sample's effective number of samples,
# True for the floor plus the standard errors computed from the spread of
# the samples (which needs several samples on each side). compare() shows
# how to change them.
Tolerances = collections.namedtuple(
    "Tolerances", "floors standard_errors spread")

# The floors are: the mean in standard deviations, the intensity (sigma)
# and the size (the centroid) as the log of a ratio, the shape in standard
# deviations, the spectrum as an L1 distance, the correlations (the lags,
# the channels' "correlation" and the "pair" of two frames or two seeds)
# as differences.
TOLERANCES = Tolerances(
    floors={"mean": .005, "intensity": .05, "shape": .02, "size": .005,
            "spectrum": .03, "lag": .03, "correlation": .03, "pair": .05},
    standard_errors=4., spread=False)
SPREAD_TOLERANCES = Tolerances(
    floors={"mean": .005, "intensity": .005, "shape": .02, "size": .005,
            "spectrum": .03, "lag": .03, "correlation": .03, "pair": .03},
    standard_errors=4., spread=True)

# the standard error of each shape quantile, (q - mean) / sigma at the
# rank p, times the square root of the number of samples, for independent
# normal samples: the quantile's p (1 - p) / pd(z)^2, less what the
# fluctuations of the mean and of sigma take away, 1 + z^2 / 2
_NORMAL = statistics.NormalDist()
_SHAPE_ERRORS = tuple(
    math.sqrt(p * (1. - p) / _NORMAL.pdf(z) ** 2 - 1. - z * z / 2.)
    for p, z in ((p, _NORMAL.inv_cdf(p)) for p in RANKS))


def _frames(values, mask):
    """values as (frames, h, w) float64, and mask broadcast to it or None."""
    values = np.asarray(values, np.float64)
    if values.ndim == 2:
        values = values[None]
    if mask is not None:
        mask = np.broadcast_to(np.asarray(mask, bool), values.shape)
    return values, mask


def _shifted(array, dx, dy):
    """The two overlapping parts of array (..., h, w) at the lag (dx, dy).

    The pixel at an index of the second part is at (+dx, +dy) of the pixel
    at the same index of the first part.
    """
    h, w = array.shape[-2:]
    first = array[..., max(0, -dy):h - max(0, dy), max(0, -dx):w - max(0, dx)]
    second = array[..., max(0, dy):h - max(0, -dy), max(0, dx):w - max(0, -dx)]
    return first, second


def _autocorrelation(centred, mask, sigma, max_lag, lags):
    """The sums of the autocorrelation over the lags, and the lags' errors.

    The autocorrelation at the lags up to max_lag along x and y comes from
    the Fourier transform of the zero-padded grain, summed over the frames.
    Each estimated squared correlation exceeds the true one by about the
    correlation area over the number of pixel pairs at its lag (Bartlett's
    variance of an autocorrelation), so the sum of the squares is divided
    by 1 plus the sum of the inverses of those numbers. The variance of the
    autocorrelation at a lag d, times the pixel count, is Bartlett's
    sum over the lags k of (rho(k + d) + rho(k - d) - 2 rho(k) rho(d))^2 / 2,
    0 at d = 0 and the correlation area far from it.

    Args:
        centred: the grain minus its mean, (frames, h, w), 0 out of mask.
        mask: the measured pixels, (frames, h, w), or None for all.
        sigma: the standard deviation of the measured grain.
        max_lag: the largest lag along x and along y, in pixels (less on
            a small image or mask, so that the lags are at most half the
            measured pixels).
        lags: the (dx, dy) lags of the errors.

    Returns:
        (area, correlation sum, errors): the correlation area, the sum of
        the squared autocorrelation (at least 1), which sets the standard
        errors of sigma and of the correlations; the sum of the
        autocorrelation, corrected for the subtracted mean and at least the
        area, which sets the standard error of the mean, both in square
        pixels;
        and the variance of the autocorrelation at each lag times the pixel
        count (the area for a lag past max_lag).
    """
    _, h, w = centred.shape
    count = centred.size if mask is None else int(mask.sum())
    # keep the (2 reach + 1)^2 lags at most half the count
    reach = max(1, min(max_lag, h - 1, w - 1,
                       int((math.sqrt(count / 2.) - 1.) / 2.)))
    shape = (h + reach, w + reach)  # no wrapping of the lags up to reach
    # the lags -reach..reach, the index j for the lag j - reach
    rows = np.r_[shape[0] - reach:shape[0], 0:reach + 1]
    columns = np.r_[shape[1] - reach:shape[1], 0:reach + 1]

    def lag_sums(array):
        transform = np.fft.rfft2(array, shape)
        sums = np.fft.irfft2(transform.real ** 2 + transform.imag ** 2, shape)
        return sums.sum(axis=0)[np.ix_(rows, columns)]

    products = lag_sums(centred)
    if mask is None:
        lags_y = np.minimum(rows, shape[0] - rows)
        lags_x = np.minimum(columns, shape[1] - columns)
        pairs = (np.outer(h - lags_y, w - lags_x) * centred.shape[0]
                 ).astype(np.float64)
    else:
        pairs = np.rint(lag_sums(mask.astype(np.float64)))
    used = pairs > 0.
    rho = np.zeros(pairs.shape)
    rho[used] = products[used] / pairs[used] / sigma ** 2
    bias = float((1. / pairs[used]).sum() - 1. / pairs[reach, reach])
    # (at least 1, white noise's: rho(0) = 1 and the correction can't take
    # away more than the other lags)
    area = max(1., float((rho ** 2).sum()) / (1. + bias))
    # rho on the lags -2 reach..2 reach, 0 past reach
    padded = np.zeros((4 * reach + 1, 4 * reach + 1))
    padded[reach:3 * reach + 1, reach:3 * reach + 1] = rho
    errors = []
    for dx, dy in lags:
        if max(abs(dx), abs(dy)) > reach:
            errors.append(area)
            continue
        plus = padded[reach + dy:3 * reach + 1 + dy,
                      reach + dx:3 * reach + 1 + dx]
        minus = padded[reach - dy:3 * reach + 1 - dy,
                       reach - dx:3 * reach + 1 - dx]
        terms = plus + minus - 2. * rho * rho[reach + dy, reach + dx]
        errors.append(float((terms ** 2).sum()) / 2.)
    # The mean subtracted from the grain biases each rho by about minus the
    # sum of rho over the count, so the sum over the n lags used comes out
    # n / count too small; undone (at most 4 times), the sum is kept at
    # least the area: Sum rho >= Sum rho^2 for 0 <= rho <= 1, and that
    # bound is never tighter than the independent pixels of white noise.
    # Gradient noise has no power at frequency 0, so its true sum is 0 and
    # its estimate about 0 or negative: the area then bounds it.
    count = float(pairs[reach, reach])
    correlation_sum = float(rho.sum()) / max(1. - float(used.sum()) / count,
                                              .25)
    return area, max(area, correlation_sum), errors


def grain_statistics(values, lags=(), mask=None, area_lag=AREA_LAG):
    """The statistics of one channel of grain.

    Args:
        values: the grain (the output minus the input), (h, w) or (frames,
            h, w), for the pixels of one frame or of all the frames.
        lags: the (dx, dy) pixel lags of the autocorrelations, of any sign.
        mask: the measured pixels, a boolean array of the shape of values,
            or of one frame (the same for all), or None for all. The
            spectrum needs every pixel: with a mask, it is not measured.
        area_lag: the largest lag, in pixels along x and y, of the
            correlation area; the default suits grain up to about 20 pixels.

    Returns:
        {"mean", "sigma", "quantiles", "centroid", "spectrum", "lags",
        "count", "area", "errors"}: the quantiles at RANKS of the grain
        minus its mean, divided by sigma; the mean radial frequency in
        cycles per pixel, weighted by the power; the power in each ring of
        SPECTRUM_BINS, summed over the frames and normalised to a sum of 1
        (the frequencies above 0.5, the corners, left out; the centroid
        and the spectrum are None with a mask); the autocorrelation at each
        lag, the mean product of the pixel pairs at that lag divided by
        sigma squared; the number of measured pixels; the correlation area
        in square pixels (the sum of the squared autocorrelation over the
        lags up to area_lag); and {statistic of STATISTICS: list of the
        standard errors of compare()'s values}, from the effective number
        of samples, count / area (but the mean's, from count over the sum
        of the autocorrelation, and the spectrum's and the size's, from the
        number of frequencies in each ring, and the lags', from the
        autocorrelation up to area_lag).
        All 0 but the mean and the count for a flat grain.

    Raises:
        ValueError: no pixel is measured, a measured value is a NaN or an
            infinity (every statistic would be NaN, and a NaN difference is
            never larger than a bound, so it would slip past a search for
            the worst one), or a lag has no pair of measured pixels.
    """
    values, mask = _frames(values, mask)
    selected = values if mask is None else values[mask]
    if not selected.size:
        raise ValueError("no measured pixel")
    not_finite = selected.size - int(np.count_nonzero(np.isfinite(selected)))
    if not_finite:
        raise ValueError("%d measured %s NaN or infinite" % (
            not_finite, "value is" if not_finite == 1 else "values are"))
    for dx, dy in lags:
        if abs(dx) >= values.shape[2] or abs(dy) >= values.shape[1]:
            raise ValueError("no pair of measured pixels at the lag (%d, %d)"
                             % (dx, dy))
    mean = float(selected.mean())
    sigma = float(selected.std())
    count = int(selected.size)
    edges = np.linspace(*SPECTRUM_BINS)
    rings = len(edges) - 1
    if sigma < FLAT:
        spectrum = [0.] * rings if mask is None else None
        return {"mean": mean, "sigma": 0., "quantiles": [0.] * len(RANKS),
                "centroid": 0. if mask is None else None,
                "spectrum": spectrum, "lags": [0.] * len(lags),
                "count": count, "area": 0.,
                "errors": {"mean": [0.], "intensity": [0.],
                           "shape": [0.] * len(RANKS),
                           "size": None if mask is not None else [0.],
                           "spectrum": spectrum, "lag": [0.] * len(lags)}}
    centred = values - mean
    if mask is not None:
        centred[~mask] = 0.
    quantiles = np.quantile(selected, RANKS) - mean
    correlations = []
    for dx, dy in lags:
        first, second = _shifted(centred, dx, dy)
        if mask is None:
            correlations.append(float((first * second).mean() / sigma ** 2))
            continue
        pairs = np.count_nonzero(np.logical_and(*_shifted(mask, dx, dy)))
        if not pairs:
            raise ValueError("no pair of measured pixels at the lag (%d, %d)"
                             % (dx, dy))
        correlations.append(float((first * second).sum() / pairs
                                  / sigma ** 2))
    area, correlation_sum, lag_errors = _autocorrelation(
        centred, mask, sigma, area_lag, lags)
    root = math.sqrt(count / area)  # of the effective number of samples
    result = {"mean": mean, "sigma": sigma,
              "quantiles": [float(q / sigma) for q in quantiles],
              "centroid": None, "spectrum": None, "lags": correlations,
              "count": count, "area": area,
              "errors": {"mean": [math.sqrt(correlation_sum / count)],
                         "intensity": [1. / (math.sqrt(2.) * root)],
                         "shape": [e / root for e in _SHAPE_ERRORS],
                         "size": None, "spectrum": None,
                         "lag": [math.sqrt(e / count) for e in lag_errors]}}
    if mask is not None:
        return result
    # the power of each frame, and their sum
    powers = np.abs(np.fft.fft2(centred)) ** 2
    power = powers.sum(axis=0)
    fy = np.fft.fftfreq(values.shape[1])[:, None]
    fx = np.fft.fftfreq(values.shape[2])[None, :]
    radius = np.hypot(fx, fy)
    inside = radius < edges[-1]
    ring_power, _ = np.histogram(radius[inside], edges, weights=power[inside])
    total = float(ring_power.sum())
    centroid = float((radius[inside] * power[inside]).sum()) / total
    # The power P at a frequency is about exponentially distributed, its
    # standard deviation its mean, and equal at the opposite frequency: a
    # ring of n frequencies (in each frame) has a relative standard error
    # of sqrt(2 / n). The centroid is a sum of the powers weighted by
    # (radius - centroid) / total; over a pair of opposite frequencies,
    # which move together, its variance is 4 (radius - centroid)^2 E[P]^2
    # / total^2. Summed over both frequencies of each pair, the measured
    # P^2, whose expectation is 2 E[P]^2, gives the same: the square root
    # of the sum over the frequencies of those weights squared times P^2.
    frequencies, _ = np.histogram(radius[inside], edges)
    frequencies = frequencies * values.shape[0]
    ring_power = ring_power / total
    variance = (((radius - centroid) ** 2)[inside]
              * (powers ** 2).sum(axis=0)[inside]).sum()
    result.update({
        "centroid": centroid,
        "spectrum": [float(v) for v in ring_power],
        "errors": dict(result["errors"], size=[
            math.sqrt(variance) / total / centroid], spectrum=[
                float(v * math.sqrt(2. / n)) if n else 0.
                for v, n in zip(ring_power, frequencies)])})
    return result


def pair_correlation(first, second, mask=None, lag=(0, 0)):
    """The correlation of two grains (0 if either is flat).

    Args:
        first, second: the two grains, arrays of the same shape (with a
            lag, (h, w) or (frames, h, w)): two channels, two frames or
            two seeds.
        mask: the measured pixels, a boolean array of the shape of the
            grains, or None for all.
        lag: (dx, dy) in pixels: first(x, y) is paired with
            second(x + dx, y + dy), where both exist (and, with a mask,
            both are measured), such as a grain and its shifted repeat.

    Returns:
        The correlation of the two grains minus their means.

    Raises:
        ValueError: the lag or the mask leaves no pair of measured pixels,
            or a paired value is a NaN or an infinity (the correlation
            would be NaN, which compares as neither larger nor smaller
            than a bound), as grain_statistics() refuses them.
    """
    first, second = np.asarray(first), np.asarray(second)
    dx, dy = lag
    no_pair = "no pair of measured pixels at the lag (%d, %d)" % (dx, dy)
    if dx or dy:
        if abs(dx) >= first.shape[-1] or abs(dy) >= first.shape[-2]:
            raise ValueError(no_pair)
        first = _shifted(first, dx, dy)[0]
        second = _shifted(second, dx, dy)[1]
        if mask is not None:
            mask = np.logical_and(*_shifted(np.asarray(mask, bool), dx, dy))
    if mask is not None:
        first, second = first[mask], second[mask]
    if not first.size:
        raise ValueError(no_pair)
    not_finite = (int(np.count_nonzero(~np.isfinite(first)))
                  + int(np.count_nonzero(~np.isfinite(second))))
    if not_finite:
        raise ValueError("%d paired %s NaN or infinite" % (
            not_finite, "value is" if not_finite == 1 else "values are"))
    a, b = first - first.mean(), second - second.mean()
    norm = math.sqrt(float((a * a).sum()) * float((b * b).sum()))
    return float((a * b).sum()) / norm if norm else 0.


def channel_correlation(grain, mask=None):
    """The correlations between the channels of a grain.

    Args:
        grain: the grain, (h, w, channels) or (frames, h, w, channels).
        mask: the measured pixels, of the shape of one channel, or None.

    Returns:
        The channels x channels matrix of pair_correlation(), a list of
        rows.
    """
    grain = np.asarray(grain, np.float64)
    if mask is not None:
        mask = np.broadcast_to(np.asarray(mask, bool), grain.shape[:-1])
    n = grain.shape[-1]
    return [[1. if i == j else pair_correlation(grain[..., i], grain[..., j],
                                                mask)
             for j in range(n)] for i in range(n)]


def effective_count(first, second=None):
    """The effective number of samples of one or two grains.

    Args:
        first, second: grain_statistics() of a grain, and of a second one
            for a correlation between them.

    Returns:
        The pixel count divided by the correlation area; for two grains,
        the smaller count divided by the geometric mean of the areas. The
        variance of their correlation has the sum of the products of their
        autocorrelations instead, which by the Cauchy-Schwarz inequality is
        at most that geometric mean: the count is then a lower bound. 0 for
        a flat grain.
    """
    if second is None:
        second = first
    area = math.sqrt(first["area"] * second["area"])
    return min(first["count"], second["count"]) / area if area else 0.


def _mean_se(samples):
    """The mean of the samples (rows) and its standard error, per column."""
    values = np.asarray(samples, np.float64)
    count = values.shape[0]
    se = (values.std(axis=0, ddof=1) / math.sqrt(count) if count > 1
          else np.zeros(values.shape[1]))
    return values.mean(axis=0), se


def _make_check(statistic, index, expected, actual, difference, bound):
    """A Check, with its ratio and whether it passes (a NaN difference
    fails, with an infinite ratio, so that it is the worst Check)."""
    if difference <= bound:
        ratio = difference / bound if bound else 0.
    elif math.isnan(difference) or not bound:
        ratio = math.inf
    else:
        ratio = difference / bound
    return Check(statistic, index, expected, actual, difference, bound,
                 ratio, difference <= bound)


def _check(statistic, expected, actual, tolerances):
    """Compares one statistic of the samples of both sides, averaged.

    Args:
        statistic: the name of the statistic, a key of tolerances.floors.
        expected, actual: [(values, standard errors)] of each sample, two
            lists (the errors are not read with tolerances.spread).
        tolerances: the Tolerances.

    Returns:
        The Check of the statistic.
    """
    floor = tolerances.floors[statistic]
    sides = []
    for samples in (expected, actual):
        if tolerances.spread:
            sides.append(_mean_se([values for values, _ in samples]))
        else:
            errors = np.asarray([e for _, e in samples], np.float64)
            sides.append((np.asarray([v for v, _ in samples],
                                     np.float64).mean(axis=0),
                          np.sqrt((errors ** 2).sum(axis=0)) / len(samples)))
    (expected_m, expected_se), (actual_m, actual_se) = sides
    diff = np.abs(actual_m - expected_m)
    se = np.hypot(expected_se, actual_se)
    k = tolerances.standard_errors
    if statistic == "spectrum":
        value, errors = float(diff.sum()), float(se.sum())
        bound = floor + k * errors if tolerances.spread else max(
            floor, k * errors)
        return _make_check(statistic, None, None, None, value, bound)
    bounds = floor + k * se if tolerances.spread else np.maximum(floor, k * se)
    i = int(np.argmax(diff / bounds))
    return _make_check(statistic, i, float(expected_m[i]), float(actual_m[i]),
                       float(diff[i]), float(bounds[i]))


def _vectors(stats):
    """The compared values of one grain_statistics(), by statistic.

    They are the mean in standard deviations, the log of the standard
    deviation (intensity) and of the centroid (size), the shape quantiles,
    the spectrum rings and the lags (None where not measured).
    """
    return {"mean": [stats["mean"] / stats["sigma"]],
            "intensity": [math.log(stats["sigma"])],
            "shape": stats["quantiles"],
            "size": (None if stats["centroid"] is None
                     else [math.log(stats["centroid"])]),
            "spectrum": stats["spectrum"], "lag": stats["lags"]}


def _deviation(statistic, expected, actual):
    """The difference of one statistic between two samples.

    Args:
        statistic: the name of the statistic, of STATISTICS.
        expected, actual: grain_statistics() of the two samples.

    Returns:
        (difference, index): the absolute difference of the mean in
        standard deviations, of the log of the ratio of the standard
        deviations (intensity) or of the centroids (size), the largest one
        of the shape quantiles or the lags (and its index), or the L1
        distance of the spectra (index None).
    """
    if statistic == "mean":
        return abs(actual["mean"] / actual["sigma"]
                   - expected["mean"] / expected["sigma"]), 0
    if statistic == "intensity":
        return abs(math.log(actual["sigma"] / expected["sigma"])), 0
    if statistic == "size":
        return abs(math.log(actual["centroid"] / expected["centroid"])), 0
    if statistic == "spectrum":
        return sum(abs(a - b) for a, b in zip(actual["spectrum"],
                                             expected["spectrum"])), None
    key = "quantiles" if statistic == "shape" else "lags"
    differences = [abs(a - b) for a, b in zip(actual[key], expected[key])]
    index = max(range(len(differences)), key=differences.__getitem__)
    return differences[index], index


def sample_spread(sides, statistic):
    """The sampling spread of a statistic: how much its samples differ.

    Args:
        sides: the sides, each a list of the grain_statistics() of its
            samples (such as one per seed).
        statistic: the name of the statistic, of STATISTICS.

    Returns:
        The largest difference of the statistic between two samples of one
        side, over the sides, as a paired compare() measures a difference
        (0 for a side of one sample). 0 if a sample is flat: its statistics
        are not compared, so they have no spread.
    """
    sides = [list(side) for side in sides]
    if any(s["sigma"] < FLAT for side in sides for s in side):
        return 0.
    spread = 0.
    for side in sides:
        for i, first in enumerate(side):
            for second in side[i + 1:]:
                spread = max(spread, _deviation(statistic, first, second)[0])
    return spread


def _paired_check(statistic, expected, actual, tolerances):
    """Compares one statistic of the samples of both sides, paired.

    The difference is the largest over the pairs of samples of the same
    rank (seed s with seed s), the spread the largest between two samples
    of one side (sample_spread()), and the bound the floor plus
    tolerances.standard_errors times that spread.

    Args:
        statistic: the name of the statistic, of STATISTICS.
        expected, actual: grain_statistics() of each sample, two lists of
            the same length.
        tolerances: the Tolerances.

    Returns:
        The Check of the statistic.
    """
    worst = (-1., None, None, None)
    for e, a in zip(expected, actual):
        difference, index = _deviation(statistic, e, a)
        if difference > worst[0]:
            worst = (difference, index, e, a)
    spread = sample_spread((expected, actual), statistic)
    difference, index, e, a = worst
    values = _vectors(e)[statistic], _vectors(a)[statistic]
    if index is None:
        values = (None, None)
    else:
        values = (float(values[0][index]), float(values[1][index]))
    return _make_check(statistic, index, values[0], values[1], difference,
                       tolerances.floors[statistic]
                       + tolerances.standard_errors * spread)


def _measured(stats):
    """Which statistics of a grain_statistics() were measured: a key."""
    return (stats["centroid"] is None, stats["spectrum"] is None,
            len(stats["lags"]))


def _side(samples, names):
    """[(values, errors)] of each sample, by statistic, for _check()."""
    side = {k: [] for k in names}
    for stats in samples:
        values = _vectors(stats)
        for k in names:
            side[k].append((values[k], stats["errors"][k]))
    return side


def compare(expected, actual, tolerances=TOLERANCES, names=None,
            paired=False):
    """Compares the statistics of one channel of two grains.

    Each statistic, averaged over the samples of a side, may differ between
    the sides by a bound:
    - without tolerances.spread, the larger of the floor and
      tolerances.standard_errors standard errors of the difference, from
      the "errors" of the samples;
    - with tolerances.spread, the floor plus that many standard errors of
      the difference, from the spread of the samples of each side (with a
      single sample on a side, its standard error is 0);
    - paired (with tolerances.spread), each sample of one side is compared
      with the sample of the same rank of the other (seed s with seed s):
      the difference is the largest over those pairs, and the bound the
      floor plus tolerances.standard_errors times the largest difference
      between two samples of one side.
    The spectrum is compared by the L1 distance of the spectra, bounded by
    the floor and tolerances.standard_errors times the sum of the
    standard errors of its rings (paired, times the largest L1 distance
    between two samples of one side). A side with no grain (a flat sample)
    matches only another side with none and the same mean, within the
    mean's floor (in absolute value, the largest difference over all the
    pairs of samples of the two sides, paired over the pairs of the same
    rank); against a side with grain, every statistic fails, with an
    infinite difference and ratio and a bound 0.

    Args:
        expected, actual: the grain_statistics() of each sample of a side
            (such as one per seed), two lists, measured alike (the same
            lags, mask or none); of the same length when paired.
        tolerances: the Tolerances. A test that needs other floors or
            another number of standard errors replaces them, as in
            SPREAD_TOLERANCES._replace(floors=dict.fromkeys(STATISTICS, 0.),
            standard_errors=2.).
        names: the compared statistics, of STATISTICS; None for all those
            measured (the lags only if there are some, the size and the
            spectrum only without a mask).
        paired: compare the samples of the same rank, as above.

    Returns:
        A list of the Checks of the statistics.

    Raises:
        ValueError: a side has no sample, the samples were not measured
            alike, the sides of a paired comparison have different lengths,
            or a paired comparison is asked without tolerances.spread.
    """
    if not expected or not actual:
        raise ValueError("a side has no sample")
    if len({_measured(s) for s in list(expected) + list(actual)}) > 1:
        raise ValueError("the samples were not measured alike (the same"
                         " lags, mask or none)")
    if paired and not tolerances.spread:
        raise ValueError("a paired comparison needs tolerances.spread")
    if paired and len(expected) != len(actual):
        raise ValueError("the sides of a paired comparison have %d and %d"
                         " samples" % (len(expected), len(actual)))
    if names is None:
        names = [k for k in STATISTICS
                 if (k != "size" or expected[0]["centroid"] is not None)
                 and (k != "spectrum" or expected[0]["spectrum"] is not None)
                 and (k != "lag" or expected[0]["lags"])]
    flat_expected = [s["sigma"] < FLAT for s in expected]
    flat_actual = [s["sigma"] < FLAT for s in actual]
    if any(flat_expected) or any(flat_actual):
        if all(flat_expected) and all(flat_actual):
            pairs = (zip(expected, actual) if paired
                     else itertools.product(expected, actual))
            difference, mean_e, mean_a = max(
                (abs(a["mean"] - e["mean"]), e["mean"], a["mean"])
                for e, a in pairs)
            return [_make_check("mean", 0, mean_e, mean_a, difference,
                                tolerances.floors["mean"])]
        return [_make_check(k, None, None, None, math.inf, 0.)
                for k in names]
    if paired:
        return [_paired_check(k, expected, actual, tolerances)
                for k in names]
    expected_side = _side(expected, names)
    actual_side = _side(actual, names)
    return [_check(k, expected_side[k], actual_side[k], tolerances)
            for k in names]


def compare_correlation(statistic, expected, actual, tolerances=TOLERANCES,
                        effective=None):
    """Compares a correlation (pair_correlation()) of two grains.

    Args:
        statistic: "correlation" (two channels) or "pair" (two frames, two
            seeds), the key of the floor in tolerances.floors.
        expected, actual: the correlation of each sample of a side (such as
            one per seed for a frame pair, one per frame for a seed pair),
            two lists.
        tolerances: the Tolerances.
        effective: without tolerances.spread, the effective number of
            samples (effective_count()) of one sample of each side, a pair;
            the standard error of a correlation r is (1 - r^2) over its
            square root.

    Returns:
        The Check of the correlation.

    Raises:
        ValueError: effective is missing without tolerances.spread.
    """
    if tolerances.spread:
        effective = (0., 0.)  # (not read)
    elif effective is None:
        raise ValueError("effective is needed without tolerances.spread")

    def side(correlations, count):
        error = 1. / math.sqrt(count) if count else 0.
        return [([r], [(1. - r * r) * error]) for r in correlations]

    return _check(statistic, side(expected, effective[0]),
                  side(actual, effective[1]), tolerances)


def compare_repeat(correlation, least=REPEAT):
    """Checks that two grains that must repeat do (a seed or a frame repeat).

    Args:
        correlation: the pair_correlation() of the two grains, such as the
            renders of two seeds that the plug-in maps to one grain.
        least: the least correlation of a repeat.

    Returns:
        The Check "repeat": least (the expected value), the correlation, the
        difference 1 - correlation (0 above 1), the bound 1 - least, their
        ratio and whether it passes. A NaN correlation (a NaN in either
        grain) fails. A caller with several pairs keeps the worst Check.
    """
    correlation = float(correlation)
    difference = 1. - correlation
    if difference < 0.:  # (not max(0., difference), which drops a NaN)
        difference = 0.
    return _make_check("repeat", 0, least, correlation, difference,
                       1. - least)
