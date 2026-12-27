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
"""Grain parameter fitting: the numpy twin of ofxsGrainFit.h.

A lattice-noise grain generator (SeGrain, GrainOFX) adds, in each channel
c, a grain r_c = a_c(v) n_c to the source level v, with the amplitude
a_c(v) = v m_c + b_c (intensity m, black b), the mixed noise n = M f,
M = (1 - rho) I + rho 1 w^T (mix rho, luminance weights w), and the
independent noise fields f_k, each the generator's noise on its own plane,
scaled by a size in pixels. The variance V_k and the autocorrelation
rho_k(u) of each field, in noise units, depend on neither the size, the
mix nor the amplitude, so the covariance of the grain at a pixel lag d is
  Cov(r_c(p), r_c'(p + d)) = a_c a_c' sum_k M_ck M_c'k V_k rho_k(d / s_k),
and fit() inverts it in closed form: the mix from the lag-0 correlations
between the channels, the amplitude at each level from the variances, the
fields' autocorrelations by un-mixing with A_ck = M_ck^2 V_k, the sizes by
a 1-D lookup along x and along y, a Gaussian blur of the grain, one for
the three fields, by a lookup over a grid of blurs, each with the size
lookups (then the mix, the un-mixing and the sizes again with the fields'
variances under the blur), and the intensity and black, before the blur, by
a weighted line fit of the amplitude against the level.

- measure() measures a grain sample (one or more frames, and optionally
  their clean source): per source-level bin, the level, the pixel count,
  the standard deviation, skew, the 3x3 correlation at lag 0, the
  autocovariance along x and y and the correlation at frame lags.
- plane_stats() gives a generator's noise statistics on one plane, from
  its noise function, through a Fourier transform (numpy.fft); a Model
  holds three of them and the generator's conventions.
- fit() fits the generator's parameters to the statistics.
- compare() compares the statistics of two grain samples. With
  correlation_area() and CompareTolerances, it is the twin of the C++
  side of SeGrain's planned sample analysis. The consumers' parity tests
  use grainstats.py's compare() instead, whose correlation area sums the
  squared 2-D autocorrelation over every (dx, dy) lag, from the Fourier
  transform of the grain, each lag corrected for its estimation bias;
  correlation_area() here takes the autocorrelation as separable, from
  the lags along x and along y that measure() gives.

The C++ library is ofxsGrainFit.h; both give the same results within the
rounding (test_grainfit.py checks it on the C++ test program's samples).
The standard deviation and the lag correlations are the same quantities as
grainstats.py's grain_statistics() with a mask (the mean product of the
pixel pairs at a lag, both in the bin, over sigma squared). The article
doc/film-grain.md explains the method. Needs numpy.
"""

import dataclasses
import math
import typing

import numpy as np

# Rec. 709 luminance weights
REC709 = (0.2126, 0.7152, 0.0722)
# the largest lag of plane_stats(), in noise units: lattice gradient noise
# has a compact support of 2 lattice cells
PLANE_MAX_LAG = 4.
# a size is below the measurable limit when the lag-1 autocorrelation of
# its field is at most this many standard errors (1 / sqrt(pixel count))
BELOW_LIMIT_STANDARD_ERRORS = 3.
# the bins with fewer pixels than this are dropped by measure()
MIN_BIN_PIXELS = 64
# the largest lag of the correlation area, in pixels (as grainstats.py's
# AREA_LAG)
AREA_LAG = 32
# the size lookup: candidate sizes, in pixels of the sample per noise unit
_SIZE_MIN, _SIZE_MAX, _SIZE_CANDIDATES = 0.1, 100., 2000
# the largest mix that fit() looks up or accepts: at 1, every channel is the
# luminance and the un-mixing is singular
MIX_MAX = .999
# a level's channel whose sigma is at most this times max(1, |level|) has
# no grain (float rounding): fit() leaves it out, and refuses a sample
# without grain in any level and channel (ofxsGrainFit.h's kMinGrainSigma)
MIN_GRAIN_SIGMA = 1e-6
# the mix lookup: _MIX_CANDIDATES + 1 candidates from -1 to MIX_MAX
_MIX_CANDIDATES = 2000
# the blur fit (ofxsGrainFit.h's kBlur*): a blur is the Gaussian kernel of
# standard deviation sigma sampled at the pixels, radius ceil(4 sigma),
# normalised, the same along x and y and for the three fields, looked up on
# the lags 1 to BLUR_LAGS: sigma = 0, BLUR_STEP, ... BLUR_SIGMA_MAX pixels of
# the sample, refined by a parabola inside the grid (a best blur at
# BLUR_SIGMA_MAX is only a lower bound). A blur is identified from
# BLUR_IDENTIFIABLE pixels, below BLUR_SIGMA_MAX, with an evidence of at
# least BLUR_EVIDENCE, and otherwise ambiguous, unidentified, with an
# evidence of at least BLUR_AMBIGUOUS.
BLUR_STEP = .1
BLUR_SIGMA_MAX = 3.
BLUR_IDENTIFIABLE = .4
BLUR_EVIDENCE = 20.
BLUR_AMBIGUOUS = 15.
BLUR_LAGS = 32
# the blur fit's candidate lengths: white noise, then _BLUR_LENGTHS from the
# limit to twice the unblurred fit's; the refinement of a length takes
# _BLUR_REFINEMENTS between the neighbours of the grid's
_BLUR_LENGTHS = 60
_BLUR_REFINEMENTS = 21


@dataclasses.dataclass
class MeasureOptions:
    """The options of measure().

    Attributes:
        level_bins: the number of source-level bins.
        max_lag: the largest pixel lag along x and y; 0 (or below) for a
            quarter of the region's smaller side.
        frame_lags: the frame lags whose correlation is measured, when
            several frames are given.
        local_mean_radius: without a source, the radius of the box mean
            that estimates it (the grain is then a high-pass of the
            sample); required without a source.
        minimum: per channel, the pixels at or below this value in any
            channel (a generator's minimum clamp) are left out.
    """
    level_bins: int = 8
    max_lag: int = 0
    frame_lags: typing.Sequence[int] = ()
    local_mean_radius: int = 0
    minimum: typing.Sequence[float] = (-math.inf,) * 3


@dataclasses.dataclass
class LevelStats:
    """The statistics of one source-level bin (see measure()).

    Attributes:
        level: (3,) the mean source level of each channel.
        pixel_count: the pixels of the bin, over every frame.
        sigma: (3,) the standard deviation of the grain of each channel.
        skew: (3,) its skewness.
        corr: (3, 3) the correlation between the channels at lag 0.
        acov_x: (3, max_lag) the autocovariance at the lags 1..max_lag
            along x.
        acov_y: (3, max_lag) the same along y.
        frame_corr: (3, len(frame_lags)) the correlation at the frame
            lags, NaN without a pair.
    """
    level: np.ndarray
    pixel_count: int
    sigma: np.ndarray
    skew: np.ndarray
    corr: np.ndarray
    acov_x: np.ndarray
    acov_y: np.ndarray
    frame_corr: np.ndarray


@dataclasses.dataclass
class SampleStats:
    """The statistics of a grain sample.

    Attributes:
        levels: one LevelStats per bin, in increasing level.
    """
    levels: typing.List[LevelStats]


@dataclasses.dataclass
class PlaneStats:
    """A noise's statistics on one plane, in noise units (plane_stats()).

    Attributes:
        variance: the noise's variance.
        step: the step of the lags, in noise units.
        half: the largest lag, in steps (PLANE_MAX_LAG / step).
        rho: (2 half + 1, 2 half + 1) the 2-D autocorrelation at the lags
            (jx, jy) * step, rho[jy + half, jx + half] (1 at the lag 0).
        rho_x: its row along X at the lags 0 .. half.
        rho_y: the same along Y.
    """
    variance: float
    step: float
    half: int
    rho: np.ndarray
    rho_x: np.ndarray
    rho_y: np.ndarray


@dataclasses.dataclass
class Model:
    """A generator's model.

    Attributes:
        planes: one PlaneStats per channel, on the generator's own plane.
        mix_weights: the luminance weights w of the mix.
        has_mix: False if the generator has no mix (rho is then 0).
        pixels_per_size: pixels per noise unit for a size of 1, at render
            scale 1 (the generator's size convention).
    """
    planes: typing.Sequence[PlaneStats]
    mix_weights: typing.Sequence[float] = REC709
    has_mix: bool = True
    pixels_per_size: float = 1.


@dataclasses.dataclass
class FitOptions:
    """The options of fit().

    The sizes are in the sample's pixels at render scale 1, along x and y. A
    generator whose sizes are in canonical coordinates folds the pixel
    aspect ratio into render_scale[0].

    Attributes:
        render_scale: the sample's render scale (x, y), > 0; the sizes are
            reported at render scale 1.
        fixed_black: if not None, the black of every channel.
        fixed_mix: if not None, the mix, in [-1, MIX_MAX].
        identify_blur: False fits the grain without a blur: the blur is
            never identified nor ambiguous, and the sizes are those of the
            unblurred fit; blur_evidence is still measured, so that a caller
            sees the blur that the fit left out.
        non_negative_intensity: True bounds the intensity at 0, for a
            generator whose intensity can't be negative: a negative one is
            then 0, and the black, if fitted, the pixel-weighted mean
            amplitude (the least-squares line under that bound).
        non_negative_amplitude: True bounds the amplitude
            L intensity + black at 0, for a generator that renders that
            amplitude with either sign: the line is fitted per channel
            with no sign constraint, and where it is negative at the
            channel's lowest or highest level, the channel gets the
            weighted least-squares line under L intensity + black >= 0 at
            both (bound_amplitude(); Fit.amplitude_bounded). A fixed black
            stays, and only the intensity is bounded, unless none
            satisfies both (the line is then left free). Not with
            non_negative_intensity (a ValueError).
        no_grain_size: per channel, None or the size (x, y), at render
            scale 1 as Fit.size_x and size_y, finite and at least 0, of its
            field if the channel has no grain at any level of the sample
            (Fit.no_grain), ignored otherwise: the other channels'
            un-mixing assumes that field's autocorrelation (without it,
            the mean of the measured channels'), and it is the size
            reported for that channel. A size of 0 along either axis
            means no field (a variance of 0); a caller maps a NaN size
            to 0.
    """
    render_scale: typing.Sequence[float] = (1., 1.)
    fixed_black: typing.Optional[float] = None
    fixed_mix: typing.Optional[float] = None
    identify_blur: bool = True
    non_negative_intensity: bool = False
    non_negative_amplitude: bool = False
    no_grain_size: typing.Sequence[typing.Optional[typing.Sequence[float]]] = (
        None, None, None)


@dataclasses.dataclass
class Fit:
    """The result of fit().

    Attributes:
        size_x: (3,) the size of each field along x, at render scale 1
            (its absolute value: the sign isn't identifiable); for a channel
            without grain, not measured: its FitOptions.no_grain_size, else
            the size of the field assumed for it, neither below nor above
            the limit.
        size_y: (3,) the same along y.
        below_limit: per field, whether its size along x or y is finer than
            the limit, and reported as the limit.
        above_limit: per field, whether its size along x or y is at the
            coarse end of the lookup (_SIZE_MAX): image detail in the
            sample, or a clean plate that doesn't match it.
        blur_sigma: the standard deviation of the Gaussian blur of the
            grain, one for the three fields, in pixels at render scale 1
            (the sample's over the geometric mean of its render scales); 0
            unless identified, NaN with no lag.
        blur_identified: whether the blur is identified (BLUR_IDENTIFIABLE
            and BLUR_EVIDENCE, below BLUR_SIGMA_MAX): the sizes are those of
            the blurred fit then, else those of the unblurred one; the
            intensity and the black are those of the generator, before the
            blur. False with FitOptions.identify_blur False.
        blur_ambiguous: the blur is not identified, with an evidence of at
            least BLUR_AMBIGUOUS: the sample can't tell it from none. False
            with FitOptions.identify_blur False.
        blur_evidence: the drop of the misfit from no blur to the best blur
            of at least BLUR_IDENTIFIABLE, in variances of the estimation
            noise of a lag correlation.
        mix: the mix.
        mix_fixed: the mix was fixed by the options or the model, or the
            sample can't identify it (grain in one channel only: the mix is
            0).
        black_fixed: per channel, the black was fixed by the options, or
            because the sample can't identify it (a single level L != 0:
            the black is 0; not where non_negative_intensity sets a
            negative intensity to 0, as at a single L < 0: the black is
            then the mean amplitude).
        no_signal: per channel, its levels are all 0, so its intensity
            can't be identified: it is 0, and its black the mean
            amplitude (unless the options fix it).
        intensity: (3,) the intensity of each channel.
        black: (3,) the black of each channel.
        intensity_at_zero: per channel, whether the fitted intensity was
            negative and FitOptions.non_negative_intensity set it to 0;
            with FitOptions.non_negative_amplitude, whether the bound
            (amplitude_bounded) constrained the intensity to 0.
        no_grain: per channel, whether no level has grain
            (MIN_GRAIN_SIGMA): its intensity is 0 and its black 0 (unless
            the options fix the black), its size not measured (see size_x).
        residual: the RMS misfit of the autocorrelations of the channels
            with grain at the lags 1..max_lag along x and y.
        skew: (3,) the measured skew, never fitted.
        amplitude_bounded: per channel, with
            FitOptions.non_negative_amplitude, whether the free line's
            amplitude was negative at the lowest or highest level and a
            bound is active: the intensity and the black are the bounded
            least-squares line's.
    """
    size_x: np.ndarray
    size_y: np.ndarray
    below_limit: typing.List[bool]
    above_limit: typing.List[bool]
    blur_sigma: float
    blur_identified: bool
    blur_ambiguous: bool
    blur_evidence: float
    mix: float
    mix_fixed: bool
    black_fixed: typing.List[bool]
    no_signal: typing.List[bool]
    intensity: np.ndarray
    black: np.ndarray
    intensity_at_zero: typing.List[bool]
    no_grain: typing.List[bool]
    residual: float
    skew: np.ndarray
    amplitude_bounded: typing.List[bool] = dataclasses.field(
        default_factory=lambda: [False] * 3)


@dataclasses.dataclass
class CompareTolerances:
    """The tolerances of compare(): the larger of a floor and a number of
    standard errors of the difference.

    Attributes:
        sigma_rel: the floor of the relative difference of sigma.
        acf_abs: that of the autocorrelations.
        corr_abs: that of the correlations between the channels.
        frame_corr_abs: that of the frame correlations.
        standard_errors: the number of standard errors of the difference.
    """
    sigma_rel: float = .05
    acf_abs: float = .03
    corr_abs: float = .03
    frame_corr_abs: float = .05
    standard_errors: float = 4.


@dataclasses.dataclass
class Comparison:
    """The result of compare().

    Attributes:
        passed: every statistic is within its tolerance.
        failures: one line per statistic out of tolerance: its level,
            channel and lag, and the values.
        statistics: the number of statistics compared.
    """
    passed: bool
    failures: typing.List[str]
    statistics: int = 0


def _box_mean(image, radius):
    """The mean of image (h, w, c) over its finite values in the
    (2 radius + 1)^2 box, clipped (NaN without one)."""
    h, w = image.shape[:2]
    finite = np.isfinite(image)
    y0 = np.clip(np.arange(h) - radius, 0, h)
    y1 = np.clip(np.arange(h) + radius + 1, 0, h)
    x0 = np.clip(np.arange(w) - radius, 0, w)
    x1 = np.clip(np.arange(w) + radius + 1, 0, w)

    def box(values):
        integral = np.zeros((h + 1, w + 1) + image.shape[2:])
        integral[1:, 1:] = values.cumsum(0).cumsum(1)
        return (integral[y1][:, x1] - integral[y0][:, x1]
                - integral[y1][:, x0] + integral[y0][:, x0])

    count = box(finite.astype(np.float64))
    total = box(np.where(finite, image, 0.))
    with np.errstate(invalid="ignore", divide="ignore"):
        return np.where(count > 0., total / count, math.nan)


# the cells of the level grid per level bin, and at most (ofxsGrainFit.h's
# kLevelCellsPerBin and kMaxLevelCells)
LEVEL_CELLS_PER_BIN = 32
MAX_LEVEL_CELLS = 256


def _ilogb(x):
    """The exponent of x > 0, as C's ilogb()."""
    return math.frexp(x)[1] - 1


def _round(x):
    """x rounded half away from zero, as C's round()."""
    return math.copysign(math.floor(abs(x) + .5), x)


class LevelGrid:
    """The cells of the level value that measure() bins the pixels on.

    The twin of ofxsGrainFit.h's LevelGrid: cells of a width that is a
    power of 2, on the multiples of that width, covering the values
    included so far, the finest width that holds them (at least 2^-40
    times the first range's magnitude); a range that doesn't fit moves the
    cells and doubles their width, and a value keeps its cell. The bins
    are the equal-width bins of [lo, hi] with their edges snapped to the
    nearest cell boundary.
    """

    def __init__(self, cells):
        if cells < 2 or cells % 2:
            raise ValueError("an even number of cells, at least 2")
        self.cells = cells
        self.exponent = 0
        self.origin = 0
        self.lo = math.inf
        self.hi = -math.inf

    def empty(self):
        """No value included yet."""
        return not self.lo <= self.hi

    def _span(self, exponent):
        return (math.floor(math.ldexp(self.hi, -exponent))
                - math.floor(math.ldexp(self.lo, -exponent)))

    def include(self, lo, hi):
        """Includes the finite values from lo to hi (lo <= hi)."""
        if not (math.isfinite(lo) and math.isfinite(hi) and lo <= hi):
            raise ValueError("finite values, lo <= hi")
        first = self.empty()
        if not first and lo >= self.lo and hi <= self.hi:
            return
        self.lo = lo if first else min(self.lo, lo)
        self.hi = hi if first else max(self.hi, hi)
        if first:
            # the finest width at which the range can fit: at
            # 2^ilogb(span / cells), the range spans at least cells cells
            finest = _ilogb(max(abs(self.lo), abs(self.hi), 1.)) - 40
            span = self.hi - self.lo
            self.exponent = (max(finest, _ilogb(span / self.cells) + 1)
                             if span > 0. else finest)
        while self._span(self.exponent) >= self.cells:
            self.exponent += 1
        self.origin = math.floor(math.ldexp(self.lo, -self.exponent))

    def cell(self, values):
        """The cell of each value, values within the range included."""
        return (np.floor(np.ldexp(values, -self.exponent)).astype(np.int64)
                - self.origin)

    def bins(self, bins):
        """The bin of each cell among bins bins (all 0 for a range of one
        value, within 1e-12 relative)."""
        if (self.empty() or bins <= 1
                or self.hi - self.lo <= 1e-12 * max(1., abs(self.hi))):
            return np.zeros(self.cells, np.int64)
        edges = [_round(math.ldexp(self.lo + k * (self.hi - self.lo) / bins,
                                   -self.exponent)) for k in range(1, bins)]
        index = self.origin + np.arange(self.cells, dtype=np.float64)
        return np.searchsorted(np.asarray(edges), index,
                               side="right").astype(np.int64)


def _bin_labels(levels, valid, bins):
    """The bin of each pixel (-1 outside), from its channels' mean level,
    on the snapped edges of the LevelGrid of the frames read in order.

    levels and valid are (frames, h, w, 3) and (frames, h, w).
    """
    value = levels.mean(axis=-1)
    labels = np.full(value.shape, -1, np.int64)
    most_bins = MAX_LEVEL_CELLS // LEVEL_CELLS_PER_BIN
    grid = LevelGrid(LEVEL_CELLS_PER_BIN * min(max(bins, 1), most_bins))
    for f in range(value.shape[0]):
        if valid[f].any():
            v = value[f][valid[f]]
            grid.include(float(v.min()), float(v.max()))
    if grid.empty():
        return labels
    labels[valid] = grid.bins(bins)[grid.cell(value[valid])]
    return labels


def _lag_sums(centred, inside, axis, max_lag):
    """The mean products of the pixel pairs at the lags 1..max_lag along
    an axis of centred (frames, h, w, 3), both pixels inside, per channel.

    The sums come from the Fourier transform of the zero-padded rows (the
    same sums as the direct ones, within the rounding).
    """
    n = centred.shape[axis]
    size = 2 * n

    def sums(array):
        spectrum = np.fft.rfft(array, size, axis=axis)
        lagged = np.fft.irfft(spectrum.real ** 2 + spectrum.imag ** 2, size,
                              axis=axis)
        return np.take(lagged, np.arange(1, max_lag + 1), axis=axis)

    products = sums(centred).sum(axis=tuple(a for a in range(3) if a != axis))
    pairs = np.rint(sums(inside.astype(np.float64)).sum(
        axis=tuple(a for a in range(3) if a != axis)))
    return (products / np.maximum(pairs, 1.)[:, None]).T


def measure(frames, source=None, options=None):
    """Measures the statistics of a grain sample.

    Args:
        frames: the grainy region, (h, w, channels) or (frames, h, w,
            channels), with 3 or more channels (the first 3 are measured).
        source: its clean source, (h, w, channels), the same for every
            frame, or one per frame, (frames, h, w, channels), as the
            frames; or None: the source is then the box mean of each frame
            of radius options.local_mean_radius. The grain of a frame is
            the frame minus its source.
        options: the MeasureOptions.

    The pixels whose value or level isn't finite are left out (the box
    mean is that of the finite values), and so are the pixels at or below
    options.minimum.

    Returns:
        The SampleStats: one LevelStats per bin of options.level_bins
        equal-width bins of the source level (the mean of its 3 channels),
        their edges snapped to the cells of a LevelGrid that includes each
        frame's range in turn (as the C++ side, which reads the frames one
        at a time, bins them), that has at least MIN_BIN_PIXELS pixels, in
        increasing level. The
        grain is the frame minus the source, its mean taken per bin and
        channel over every frame; the autocovariance at a lag is the mean
        product of the pixel pairs at that lag in the same frame, both in
        the bin, and the frame correlation that of the pixels in the bin in
        frames f and f + lag, over sigma squared.

    Raises:
        ValueError: not 3 or 4 dimensions, fewer than 3 channels, less
            than 2 x 2 pixels, a source of another size, no source and no
            local_mean_radius, or fewer than 1 level bin.
    """
    options = options or MeasureOptions()
    frames = np.asarray(frames, np.float64)
    if frames.ndim == 3:
        frames = frames[None]
    if frames.ndim != 4 or frames.shape[-1] < 3 or min(frames.shape[1:3]) < 2:
        raise ValueError("the sample needs 2 x 2 pixels of 3 channels")
    if options.level_bins < 1:
        raise ValueError("level_bins must be at least 1")
    frames = frames[..., :3]
    count, h, w, _ = frames.shape
    if source is not None and (
            np.ndim(source) not in (3, 4)
            or np.shape(source)[-3:-1] != (h, w)
            or (np.ndim(source) == 4 and np.shape(source)[0] != count)):
        raise ValueError("the source must have the frames' size, and one"
                         " frame or as many as the frames")
    if source is not None:
        levels = np.broadcast_to(np.asarray(source, np.float64)[..., :3],
                                 frames.shape)
    elif options.local_mean_radius > 0:
        levels = np.stack([_box_mean(f, options.local_mean_radius)
                           for f in frames])
    else:
        raise ValueError("without a source, set local_mean_radius")
    with np.errstate(invalid="ignore"):
        grain = frames - levels
        valid = np.all(np.isfinite(frames) & np.isfinite(levels)
                       & (frames > np.asarray(options.minimum, np.float64)),
                       axis=-1)
    labels = _bin_labels(levels, valid, options.level_bins)
    # (as MeasureAccumulator: a max_lag below 1 is the default)
    max_lag = (options.max_lag if options.max_lag > 0
               else max(1, min(w, h) // 4))
    max_lag = min(max_lag, w - 1, h - 1)
    result = []
    for b in range(options.level_bins):
        inside = labels == b
        n = int(inside.sum())
        if n < MIN_BIN_PIXELS:
            continue
        level = levels[inside].mean(axis=0)
        mean = grain[inside].mean(axis=0)
        centred = np.where(inside[..., None], grain - mean, 0.)
        var = (centred ** 2).sum(axis=(0, 1, 2)) / n
        sigma = np.sqrt(var)
        safe = np.where(sigma > 0., sigma, 1.)
        skew = (centred ** 3).sum(axis=(0, 1, 2)) / n / safe ** 3
        cov = np.einsum("fyxc,fyxd->cd", centred, centred) / n
        corr = cov / np.outer(safe, safe)
        acov_x = _lag_sums(centred, inside, 2, max_lag)
        acov_y = _lag_sums(centred, inside, 1, max_lag)
        frame_corr = np.full((3, len(options.frame_lags)), math.nan)
        for i, lag in enumerate(options.frame_lags):
            if not 0 < lag < count:
                continue
            pairs = np.logical_and(inside[:-lag], inside[lag:]).sum()
            if pairs:
                frame_corr[:, i] = ((centred[:-lag] * centred[lag:])
                                    .sum(axis=(0, 1, 2)) / pairs / safe ** 2)
        result.append(LevelStats(level, n, sigma, skew, corr, acov_x, acov_y,
                                 frame_corr))
    return SampleStats(result)


# the rows of the grid per evaluation of the field in plane_stats()
_PLANE_ROWS = 16


def plane_stats(field, samples=2048, step=1. / 16.):
    """A noise's statistics on one plane, in noise units.

    Args:
        field: the generator's noise on its plane, a function of the plane
            coordinates (X, Y) in noise units (numpy arrays), vectorized.
        samples: the samples per side of the square grid (the default's
            estimation noise is below the difference between a blurred and
            an unblurred grain's autocorrelation).
        step: the grid step, in noise units.

    Returns:
        The PlaneStats: the variance of the field on the grid, and its 2-D
        autocorrelation at the lags up to PLANE_MAX_LAG, each the mean
        product of the sample pairs at the lag over the variance, through
        the transform of the grid padded with half zeros.

    Raises:
        ValueError: the field is constant or not finite.
    """
    # by blocks of rows, whose temporaries stay in the cache (on the whole
    # grid at once, the noise takes many times longer on some machines)
    x = np.arange(samples, dtype=np.float64) * step
    f = np.empty((samples, samples))
    for row in range(0, samples, _PLANE_ROWS):
        y = x[row:row + _PLANE_ROWS, None]
        f[row:row + _PLANE_ROWS] = np.broadcast_to(
            np.asarray(field(np.broadcast_to(x, (len(y), samples)),
                             np.broadcast_to(y, (len(y), samples))),
                       np.float64), (len(y), samples))
    f = f - f.mean()
    variance = float((f * f).mean())
    if not (math.isfinite(variance) and variance > 0.):
        raise ValueError("the noise is constant or not finite")
    half = min(int(PLANE_MAX_LAG / step), samples - 1)
    m = samples + half
    sums = np.fft.irfft2(np.abs(np.fft.rfft2(f, (m, m))) ** 2, (m, m))
    lags = np.arange(-half, half + 1)
    pairs = samples - np.abs(lags)
    rho = (sums[np.ix_(lags % m, lags % m)] / np.outer(pairs, pairs)
           / variance)
    return PlaneStats(variance, step, half, rho, rho[half, half:].copy(),
                      rho[half:, half].copy())


def _rho(table, step, u):
    """The tabulated autocorrelation at the lags u (linear, 0 past the end)."""
    return np.interp(np.abs(u) / step, np.arange(len(table)), table, right=0.)


def _mix_matrix(model, mix):
    w = np.asarray(model.mix_weights, np.float64)
    return (1. - mix) * np.eye(3) + mix * np.outer(np.ones(3), w)


def _noise_cov(model, mix, variance):
    """The covariance of the mixed noise n at lag 0, and A_ck = M_ck^2 V_k,
    for the fields' variances V_k (the planes', times the variance factor of
    a blur)."""
    v = np.asarray(variance, np.float64)
    m = _mix_matrix(model, mix)
    return m @ np.diag(v) @ m.T, m ** 2 * v[None, :]


def _corr_misfit(model, mix, variance, measured, paired):
    """The squared misfit of the model's lag-0 correlations between the
    channels against the measured ones, over the pairs c < d where
    paired[c, d]."""
    cov, _ = _noise_cov(model, mix, variance)
    d = np.sqrt(np.diag(cov))
    corr = cov / np.outer(d, d)
    iu = np.triu_indices(3, 1)
    return float((((corr[iu] - measured[iu]) ** 2)[paired[iu]]).sum())


def _limits(table, step):
    """The size limit and the smallest candidate size of a field's lookup.

    Args:
        table: the field's tabulated autocorrelation along an axis.
        step: its step, in noise units.

    Returns:
        (limit, lowest), in pixels per noise unit: 1 over the first zero u0
        of the autocorrelation (linearly interpolated), the size whose
        one-pixel lag falls on it, and 1 over the lag of the minimum of the
        negative lobe past u0 (up to where the autocorrelation is positive
        again, not into the estimation noise of the tail). Between them the
        lag-1 correlation is negative, and finer sizes give its values
        again: the lookup keeps to the sizes above lowest.
        Without a zero, 1 / PLANE_MAX_LAG for both.
    """
    negative = np.nonzero(table <= 0.)[0]
    if not len(negative):
        end = (len(table) - 1) * step
        return 1. / end, 1. / end
    j = int(negative[0])
    u0 = (j - 1 + table[j - 1] / (table[j - 1] - table[j])) * step
    positive = np.nonzero(table[j:] > 0.)[0]
    end = j + int(positive[0]) if len(positive) else len(table)
    u_min = (j + int(np.argmin(table[j:end]))) * step
    return 1. / u0, 1. / u_min


def _parabola_vertex(x, e):
    """The abscissa of the vertex of the parabola through 3 points, if any."""
    den = (x[0] - x[1]) * (x[0] - x[2]) * (x[1] - x[2])
    a = (x[2] * (e[1] - e[0]) + x[1] * (e[0] - e[2]) + x[0] * (e[2] - e[1]))
    if den == 0. or not a / den > 0.:
        return x[1]
    b = (x[2] ** 2 * (e[0] - e[1]) + x[1] ** 2 * (e[2] - e[0])
         + x[0] ** 2 * (e[1] - e[2]))
    return min(max(-b / (2. * a), x[0]), x[2])


def _lookup(candidates, misfit):
    """The candidate of least misfit, refined by a parabola through its
    neighbours: the first of the least misfits, skipping NaN misfits, or the
    first candidate if its misfit is NaN (as the C++ scan)."""
    errors = [misfit(c) for c in candidates]
    i = 0 if math.isnan(errors[0]) else int(np.nanargmin(errors))
    if 0 < i < len(candidates) - 1:
        return _parabola_vertex(candidates[i - 1:i + 2], errors[i - 1:i + 2])
    return candidates[i]


def _pooled(stats, value, use=None):
    """The pixel-weighted mean of value(level) over the levels where
    use(level) holds (every level by default), 0 without such a level."""
    levels = [s for s in stats.levels if use is None or use(s)]
    total = sum(s.pixel_count for s in levels)
    if not total:
        return 0.
    return sum(s.pixel_count * np.asarray(value(s), np.float64)
               for s in levels) / total


# The steps of fit(), in its order (doc/film-grain.md, section 8.3).


def _has_grain(s, c):
    """Whether channel c of a level has grain: a sigma above
    MIN_GRAIN_SIGMA times max(1, |level|), not float rounding."""
    return bool(s.sigma[c] > MIN_GRAIN_SIGMA * max(1., abs(s.level[c])))


def _fit_mix(stats, model, variance):
    """1. The mix: the lookup of the model's lag-0 correlations between the
    channels on the measured ones, pooled over the levels where both
    channels have grain, for the fields' variances. A pair of channels
    without a level where both have grain is left out; without such a pair
    (grain in one channel only), the mix can't be identified: None."""
    measured = np.zeros((3, 3))
    paired = np.zeros((3, 3), bool)
    for c in range(3):
        for d in range(c + 1, 3):
            def both(s, c=c, d=d):
                return _has_grain(s, c) and _has_grain(s, d)
            paired[c, d] = any(both(s) for s in stats.levels)
            measured[c, d] = _pooled(
                stats, lambda s, c=c, d=d: s.corr[c, d], both)
    if not paired.any():
        return None
    candidates = np.linspace(-1., MIX_MAX, _MIX_CANDIDATES + 1)
    return float(_lookup(candidates,
                         lambda r: _corr_misfit(model, r, variance,
                                                measured, paired)))


def _channel_rho(stats):
    """The channels' normalised autocorrelations along x and along y,
    (2, 3, max_lag): acov / sigma^2, pooled over the levels where the
    channel has grain (0 for a channel without grain), each weighing by its
    pixels."""
    max_lag = stats.levels[0].acov_x.shape[1]
    result = np.zeros((2, 3, max_lag))
    for axis, key in enumerate(("acov_x", "acov_y")):
        for c in range(3):
            result[axis, c] = _pooled(
                stats,
                lambda s, c=c, key=key: getattr(s, key)[c] / s.sigma[c] ** 2,
                lambda s, c=c: _has_grain(s, c))
    return result


class SampleError(ValueError):
    """The error of a sample that fit() can't fit, whatever its options
    (ofxsGrainFit.h's SampleError): its message is for the user."""


def _inverse(a_mat):
    """The inverse of the un-mixing matrix; SampleError if it is singular."""
    try:
        return np.linalg.inv(a_mat)
    except np.linalg.LinAlgError:
        raise SampleError("the grain of the three channels could not be told"
                          " apart: analyze another sample") from None


def _unmixing(a_mat, no_grain):
    """The un-mixing matrix: A, with the row of each channel without grain
    replaced by that of the identity, inverted."""
    a_mat = a_mat.copy()
    a_mat[no_grain] = np.eye(3)[no_grain]
    return _inverse(a_mat)


def _unmix(channels, cov, a_mat, no_grain, assumed):
    """2 and 3. The amplitudes a_c^2 = sigma^2 / Var(n_c) and the
    un-mixing: the fields' autocorrelations A^-1 (Var(n_c) rho_c),
    (2, 3, max_lag), where A and the right side have, for each channel
    without grain, the equation that its field's autocorrelation is
    assumed[axis, field]."""
    a_inv = _unmixing(a_mat, no_grain)
    right = np.diag(cov)[None, :, None] * channels
    right[:, no_grain] = assumed[:, no_grain]
    return np.array([a_inv @ r for r in right])


def _fit_length(plane, table, measured, zero_bound):
    """4. The size of a field along one axis, in sample pixels per noise
    unit: the lookup of its tabulated autocorrelation on the measured one,
    on the branch of its first lobe. Returns (length, below the limit); the
    length is then the limit."""
    limit, lowest = _limits(table, plane.step)
    lags = np.arange(1, len(measured) + 1, dtype=np.float64)
    log_candidates = np.linspace(math.log(max(lowest, _SIZE_MIN)),
                                 math.log(_SIZE_MAX), _SIZE_CANDIDATES)

    def misfit(log_l):
        model_rho = _rho(table, plane.step, lags / math.exp(log_l))
        return float(((model_rho - measured) ** 2).sum())
    length = math.exp(_lookup(log_candidates, misfit))
    if not len(measured) or measured[0] <= zero_bound or length < limit:
        return limit, True
    return length, False


def _blur_kernel2(sigma):
    """The autocorrelation K2 = K * K of the sampled Gaussian kernel of
    standard deviation sigma pixels (radius ceil(4 sigma), normalised), at
    the lags -r .. r (the delta at sigma = 0)."""
    if not sigma > 0.:
        return np.ones(1)
    radius = int(math.ceil(4. * sigma))
    k = np.exp(-np.arange(-radius, radius + 1, dtype=np.float64) ** 2
               / (2. * sigma * sigma))
    k /= k.sum()
    return np.convolve(k, k[::-1])


def _rho2(plane, ux, uy):
    """The plane's 2-D autocorrelation at the lags (ux, uy) in noise units:
    bilinear between the entries, 0 outside."""
    x = ux / plane.step + plane.half
    y = uy / plane.step + plane.half
    last = 2. * plane.half
    inside = (x >= 0.) & (x <= last) & (y >= 0.) & (y <= last)
    x = np.where(inside, x, 0.)
    y = np.where(inside, y, 0.)
    i = np.minimum(x.astype(int), 2 * plane.half - 1)
    j = np.minimum(y.astype(int), 2 * plane.half - 1)
    tx, ty = x - i, y - j
    t = plane.rho
    v = ((1. - ty) * ((1. - tx) * t[j, i] + tx * t[j, i + 1])
         + ty * ((1. - tx) * t[j + 1, i] + tx * t[j + 1, i + 1]))
    return np.where(inside, v, 0.)


def _lag_grid(plane, axis, along, across, lags, radius):
    """The plane's autocorrelation on the pixel lags e = 0 .. lags + radius
    along the axis and f = -radius .. radius across it, [f + radius, e], of
    a field of the lengths along and across (along = 0: white noise)."""
    f, e = np.mgrid[-radius:radius + 1, 0:lags + radius + 1].astype(
        np.float64)
    if along == 0.:
        return ((e == 0.) & (f == 0.)).astype(np.float64)
    u, w = e / along, f / across
    return _rho2(plane, u, w) if axis == 0 else _rho2(plane, w, u)


def _blurred_acov(grid, k2, lags):
    """The autocovariance at the lags 0 .. lags along the axis of the field
    of grid (_lag_grid) blurred by the kernel of k2, in units of the
    unblurred field's variance: across first, then along (K2 is even). Its
    lag 0 is the blur's variance factor r."""
    r = len(k2) // 2
    radius = grid.shape[0] // 2
    across = k2 @ grid[radius - r:radius + r + 1, :lags + r + 1]
    # across is even: its lags -r .. lags + r, then the blur along
    return np.convolve(np.concatenate((across[r:0:-1], across)), k2, "valid")


def _blurred_rho(grid, k2, lags):
    """The normalised autocorrelation of the blurred field at the lags
    1 .. lags: _blurred_acov() over its lag 0."""
    acov = _blurred_acov(grid, k2, lags)
    return acov[1:] / acov[0]


class BlurField(typing.NamedTuple):
    """A field's input to the blur fit (ofxsGrainFit.cpp's BlurField);
    noise 0: no grain, left out."""
    plane: PlaneStats
    measured: tuple  # its measured autocorrelations along x and y
    longest: float  # the longest candidate length
    noise: float  # the variance of the estimation noise of a lag correlation


def _blur_candidates(plane, longest):
    """White noise (0), then _BLUR_LENGTHS lengths, log-spaced from the
    limit to longest (the lengths between the lowest of the size lookup and
    the limit alias those above it under a blur)."""
    low = max(min(_limits(plane.rho_x, plane.step)[0],
                  _limits(plane.rho_y, plane.step)[0]), _SIZE_MIN)
    log_low = math.log(low)
    log_high = math.log(max(longest, low))
    return [0.] + [math.exp(log_low + i * (log_high - log_low)
                            / (_BLUR_LENGTHS - 1))
                   for i in range(_BLUR_LENGTHS)]


def _misfit_table(field, lengths, kernels, lags):
    """The misfits of a BlurField at each kernel and candidate length,
    (2, kernels, lengths): every kernel at once, padded to the largest
    radius."""
    plane, measured = field.plane, field.measured
    radius = len(kernels[-1]) // 2
    padded = np.zeros((len(kernels), 2 * radius + 1))
    for i, k2 in enumerate(kernels):
        r = len(k2) // 2
        padded[i, radius - r:radius + r + 1] = k2
    # the along sum over the even extension: across(|d - e|)
    folded = np.abs(np.arange(lags + 1)[:, None]
                    - np.arange(-radius, radius + 1)[None, :])
    table = np.zeros((2, len(kernels), len(lengths)))
    for axis in range(2):
        target = np.asarray(measured[axis][:lags], np.float64)
        for l, length in enumerate(lengths):
            grid = _lag_grid(plane, axis, length, length, lags, radius)
            across = padded @ grid  # (kernels, lags + radius + 1)
            acov = np.einsum("se,sde->sd", padded, across[:, folded])
            rho = acov[:, 1:] / acov[:, :1]
            table[axis, :, l] = ((rho - target) ** 2).sum(axis=1)
    return table


def _best_lengths(row):
    """The misfit at the best lengths of a kernel's row (2, lengths): white
    noise along both axes, or the best length along each, its misfit the
    vertex of the parabola through it and its neighbours. Returns (misfit,
    [index x, index y])."""
    count = row.shape[1]
    white = float(row[0, 0] + row[1, 0])
    sized = 0.
    best = [0, 0]
    for axis in range(2):
        l = 1 + int(np.argmin(row[axis, 1:]))
        best[axis] = l
        least = float(row[axis, l])
        if 1 < l < count - 1:
            below, above = float(row[axis, l - 1]), float(row[axis, l + 1])
            curvature = below - 2. * least + above
            if curvature > 0.:
                least = max(0., least - (above - below) ** 2
                            / (8. * curvature))
        sized += least
    if white < sized:
        return white, [0, 0]
    return sized, best


def _blur_lengths(field, sigma, lags):
    """A field's lengths at the blur sigma: its best candidates, each
    refined among _BLUR_REFINEMENTS between its neighbours, the other
    axis's as the length across (0: white noise)."""
    plane, measured = field.plane, field.measured
    lengths = _blur_candidates(plane, field.longest)
    k2 = _blur_kernel2(sigma)
    r = len(k2) // 2
    _, best = _best_lengths(_misfit_table(field, lengths, [k2], lags)[:, 0])
    result = [0., 0.]
    for axis in range(2):
        l = best[axis]
        if l == 0:
            continue
        across = lengths[best[1 - axis]]
        low = math.log(lengths[max(l - 1, 1)])
        high = math.log(lengths[min(l + 1, len(lengths) - 1)])
        result[axis] = math.exp(_lookup(
            [low + j * ((high - low) / (_BLUR_REFINEMENTS - 1))
             if j < _BLUR_REFINEMENTS - 1 else high
             for j in range(_BLUR_REFINEMENTS)],
            lambda log_l, axis=axis, across=across: float(((_blurred_rho(
                _lag_grid(plane, axis, math.exp(log_l), across, lags, r),
                k2, lags) - measured[axis][:lags]) ** 2).sum())))
    return result


def _fit_blur(fields, lags):
    """4b. The blur, one for the three fields, and the fields' best
    candidate lengths at it (ofxsGrainFit.cpp's fitBlur): the sum of the
    fields' misfits (each at its best lengths, over its noise; a field of
    noise 0 is left out), looked up over the blurs and refined by a
    parabola. Returns (sigma, evidence, at_top, [[length x, length y]] * 3),
    at_top when the best blur is the grid's last, BLUR_SIGMA_MAX: only a
    lower bound of the blur."""
    sigmas = int(round(BLUR_SIGMA_MAX / BLUR_STEP)) + 1
    kernels = [_blur_kernel2(i * BLUR_STEP) for i in range(sigmas)]
    total = np.zeros(sigmas)
    lengths = [None] * 3
    best = [None] * 3
    for k, field in enumerate(fields):
        if not field.noise > 0.:
            continue
        lengths[k] = _blur_candidates(field.plane, field.longest)
        table = _misfit_table(field, lengths[k], kernels, lags)
        best[k] = [_best_lengths(table[:, i]) for i in range(sigmas)]
        total += np.array([b[0] for b in best[k]]) / field.noise
    i = int(np.argmin(total))
    sigma = i * BLUR_STEP
    identifiable = int(math.ceil(BLUR_IDENTIFIABLE / BLUR_STEP - 1e-9))
    evidence = float(total[0] - total[identifiable:].min())
    if 0 < i < sigmas - 1:
        sigma = _parabola_vertex([(i - 1) * BLUR_STEP, i * BLUR_STEP,
                                  (i + 1) * BLUR_STEP], total[i - 1:i + 2])
    result = [[0., 0.] for _ in range(3)]
    for k in range(3):
        if best[k] is not None:
            result[k] = [lengths[k][j] for j in best[k][i][1]]
    return sigma, evidence, i == sigmas - 1, result


def _blur_variance(plane, length, sigma):
    """The blur's variance factor of a field of the lengths [x, y] (0: white
    noise): sum_e rho(e) K2(e_x) K2(e_y)."""
    k2 = _blur_kernel2(sigma)
    r = len(k2) // 2
    return float(_blurred_acov(_lag_grid(plane, 0, length[0], length[1], 0,
                                         r), k2, 0)[0])


def _field_rho(plane, axis, length, sigma, lags):
    """The model's normalised autocorrelation of a field at the lags
    1 .. lags along an axis, for its lengths [x, y] and blur sigma."""
    if sigma > 0.:
        k2 = _blur_kernel2(sigma)
        r = len(k2) // 2
        return _blurred_rho(_lag_grid(plane, axis, length[axis],
                                      length[1 - axis], lags, r), k2, lags)
    table = plane.rho_x if axis == 0 else plane.rho_y
    return _rho(table, plane.step,
                np.arange(1, lags + 1, dtype=np.float64) / length[axis])


def _residual(cov, a_mat, channels, predicted, no_grain):
    """The RMS misfit of the measured normalised autocorrelations of the
    channels with grain against the model's, from the fields'
    (predicted[axis][field])."""
    max_lag = channels.shape[2]
    grain = ~no_grain
    squares = 0.
    for axis, measured in enumerate(channels):
        fields = np.array(predicted[axis]).reshape(3, max_lag)
        # (the channels with grain only: an absent field's channel can have a
        # variance of 0)
        model_rho = (a_mat[grain] @ fields) / np.diag(cov)[grain, None]
        squares += float(((model_rho - measured[grain]) ** 2).sum())
    return math.sqrt(squares / (2 * int(grain.sum()) * max(max_lag, 1)))


def bound_amplitude(level, amplitude, weight, black_fixed, intensity,
                    black):
    """FitOptions.non_negative_amplitude's bound on the line (intensity,
    black), the free fit of the points (level, amplitude, weight) (with
    black_fixed, the fit of the intensity alone at that black): if
    L intensity + black is negative at the lowest or highest level, the
    weighted least-squares line under L intensity + black >= 0 at both
    (the feasible KKT point of least weighted squares: the bound at the
    lowest level active, at the highest, both, or intensity = black = 0);
    with black_fixed, the intensity clamped into the interval that
    satisfies both (unchanged if it is empty). With the black free, the
    levels must spread (else unchanged), as fit() calls it. Points without
    grain (every amplitude of weight above 0 is 0, Fit.no_grain) are left
    unchanged.

    Returns (intensity, black, whether a bound is active)."""
    level = np.asarray(level, np.float64)
    amplitude = np.asarray(amplitude, np.float64)
    weight = np.asarray(weight, np.float64)
    used = level[weight > 0.]
    if not used.size:
        return intensity, black, False
    lo, hi = float(used.min()), float(used.max())
    if lo * intensity + black >= 0. and hi * intensity + black >= 0.:
        return intensity, black, False
    if not np.any(amplitude[weight > 0.] != 0.):
        # no grain, as Fit.no_grain: a fixed black below 0 would otherwise
        # get an intensity
        return intensity, black, False
    if black_fixed:
        i_min, i_max = -math.inf, math.inf
        for edge in (lo, hi):
            if edge > 0.:
                i_min = max(i_min, -black / edge)
            elif edge < 0.:
                i_max = min(i_max, -black / edge)
            elif black < 0.:
                return intensity, black, False
        if i_min > i_max:
            return intensity, black, False
        return max(i_min, min(intensity, i_max)), black, True
    if not hi > lo:
        return intensity, black, False

    def squares(i, b):
        return float((weight * (amplitude - b - i * level) ** 2).sum())

    def through(edge):
        d = level - edge
        return float((weight * d * amplitude).sum()) / float(
            (weight * d * d).sum())

    best_i, best_b, best = 0., 0., squares(0., 0.)
    i_lo = through(lo)
    if i_lo >= 0.:
        e = squares(i_lo, -lo * i_lo)
        if e < best:
            best_i, best_b, best = i_lo, -lo * i_lo, e
    i_hi = through(hi)
    if i_hi <= 0.:
        e = squares(i_hi, -hi * i_hi)
        if e < best:
            best_i, best_b, best = i_hi, -hi * i_hi, e
    return best_i, best_b, True


def _fit_line(stats, cov, options, no_grain):
    """5. The intensity and the black, per channel: a weighted line fit of
    the amplitude against the level. A channel whose levels don't spread
    can't tell the two apart: at a level L != 0, its black is fixed at 0;
    at the level 0 (no signal), its black is the mean amplitude and its
    intensity 0. options.fixed_black, if not None, fixes every channel's
    black. With options.non_negative_intensity, a negative intensity is
    0, and the black, unless options.fixed_black fixes it, the mean
    amplitude, also at a single level L < 0, where the bound tells the
    two apart. With options.non_negative_amplitude, the line is free,
    then bounded (bound_amplitude()) where its amplitude is negative at the
    lowest or highest level. A channel without grain (no_grain) has
    intensity 0. Returns (intensity, black, black fixed, no signal,
    intensity at zero, amplitude bounded)."""
    fixed_black = options.fixed_black
    weights = np.array([s.pixel_count for s in stats.levels], np.float64)
    level = np.array([s.level for s in stats.levels])
    amplitude = np.array([[math.sqrt(s.sigma[c] ** 2 / cov[c, c])
                           if _has_grain(s, c) else 0. for c in range(3)]
                          for s in stats.levels])
    intensity = np.zeros(3)
    black = np.zeros(3)
    black_fixed = [False] * 3
    no_signal = [False] * 3
    at_zero = [False] * 3
    bounded = [False] * 3
    for c in range(3):
        lv, a = level[:, c], amplitude[:, c]
        mean_l = (weights * lv).sum() / weights.sum()
        spread = (weights * (lv - mean_l) ** 2).sum() / weights.sum()
        mean_a = (weights * a).sum() / weights.sum()
        flat = bool(spread <= 1e-12 * max(1., mean_l * mean_l))
        # (the spread's tolerance: a level within 1e-6 of 0)
        no_signal[c] = flat and bool(mean_l * mean_l <= 1e-12)
        black_fixed[c] = fixed_black is not None or (flat
                                                     and not no_signal[c])
        if black_fixed[c]:
            b = 0. if fixed_black is None else fixed_black
            black[c] = b
            power = (weights * lv * lv).sum()
            # (a channel without grain has none, whatever its black)
            intensity[c] = ((weights * lv * (a - b)).sum() / power
                            if power > 0. and not no_grain[c] else 0.)
        elif no_signal[c]:
            black[c] = mean_a
        else:
            intensity[c] = ((weights * (lv - mean_l) * (a - mean_a)).sum()
                            / weights.sum() / spread)
            black[c] = mean_a - intensity[c] * mean_l
        if options.non_negative_amplitude:
            i, b, bounded[c] = bound_amplitude(lv, a, weights, black_fixed[c],
                                               float(intensity[c]),
                                               float(black[c]))
            intensity[c], black[c] = i, b
            at_zero[c] = bounded[c] and i == 0.
        if options.non_negative_intensity and intensity[c] < 0.:
            intensity[c] = 0.
            # (a single level fixed the black at 0 only to tell it from the
            # intensity, which the bound now fixes)
            if fixed_black is None:
                black[c] = mean_a
                black_fixed[c] = False
            at_zero[c] = True
    return intensity, black, black_fixed, no_signal, at_zero, bounded


def fit(stats, model, options=None):
    """Fits a generator's parameters to the statistics of a grain sample.

    Args:
        stats: the SampleStats of measure().
        model: the generator's Model.
        options: the FitOptions.

    Returns:
        The Fit.

    Raises:
        ValueError: stats has no level, a render scale isn't finite and
            positive, the fixed mix is outside [-1, MIX_MAX], or a
            no_grain_size isn't finite and at least 0, or both
            non_negative_intensity and non_negative_amplitude are set (the
            caller's errors).
        SampleError: the sample has no grain (MIN_GRAIN_SIGMA), or its
            channels' grain can't be un-mixed.
    """
    options = options or FitOptions()
    if not stats.levels:
        raise ValueError("no level to fit")
    scale = np.asarray(options.render_scale, np.float64)
    if not np.all(np.isfinite(scale) & (scale > 0.)):
        raise ValueError("the render scale must be finite and positive")
    if (options.fixed_mix is not None
            and not -1. <= options.fixed_mix <= MIX_MAX):
        raise ValueError("the fixed mix must be in [-1, MIX_MAX]")
    if options.non_negative_intensity and options.non_negative_amplitude:
        raise ValueError("non_negative_intensity and non_negative_amplitude"
                         " exclude each other")
    for size in options.no_grain_size:
        if size is not None and not (np.shape(size) == (2,)
                                     and np.all(np.isfinite(size))
                                     and np.all(np.asarray(size) >= 0.)):
            raise ValueError("a no_grain_size must be 2 sizes, finite and"
                             " at least 0")
    # per field, the pixels of the levels where its channel has grain; a
    # channel without any measures nothing, but its field still enters the
    # others through the mix, and is assumed
    pixels = [sum(s.pixel_count for s in stats.levels if _has_grain(s, k))
              for k in range(3)]
    no_grain = np.array([not p for p in pixels])
    if no_grain.all():
        raise SampleError("the sample has no grain (it is the same as the"
                          " clean plate, or flat): draw the rectangle over a"
                          " grainy area of the plate and, if a clean plate is"
                          " connected, check that it is the degrained version"
                          " of the sample")
    # the lengths of the fields of the channels without grain, in sample
    # pixels per noise unit: those that options.no_grain_size gives, and
    # under a blur the mean of the measured fields' for the others; a size
    # of 0 along either axis is no field at all (absent), of variance 0
    hidden = [np.abs(np.asarray(size, np.float64)) * model.pixels_per_size
              * scale if no_grain[k] and size is not None else None
              for k, size in enumerate(options.no_grain_size)]
    absent = [h is not None and bool(np.any(h == 0.)) for h in hidden]
    plane_variance = np.array([0. if absent[k] else p.variance
                               for k, p in enumerate(model.planes)])
    variance = plane_variance.copy()
    mix_fixed = not model.has_mix or options.fixed_mix is not None
    if mix_fixed:
        mix = 0. if not model.has_mix else float(options.fixed_mix)
    else:
        mix = _fit_mix(stats, model, variance)
        mix_fixed = mix is None  # (grain in one channel only)
        mix = 0. if mix is None else mix
    cov, a_mat = _noise_cov(model, mix, variance)
    channels = _channel_rho(stats)
    max_lag = channels.shape[2]

    def assumed_fields(sigma):
        # the assumed autocorrelations of the fields of the channels without
        # grain: those of their lengths, else (without a blur) the mean of
        # the measured channels' autocorrelations; 0 for an absent field,
        # which enters nothing
        assumed = np.zeros_like(channels)
        for k in np.nonzero(no_grain & ~np.array(absent))[0]:
            for axis in range(2):
                assumed[axis, k] = (
                    _field_rho(model.planes[k], axis, hidden[k], sigma,
                               max_lag) if hidden[k] is not None
                    else channels[axis, ~no_grain].mean(axis=0))
        return assumed
    assumed = assumed_fields(0.)
    fields = _unmix(channels, cov, a_mat, no_grain, assumed)
    lengths = np.zeros((3, 2))
    below = [False] * 3
    for k, plane in enumerate(model.planes):
        if hidden[k] is not None:
            lengths[k] = hidden[k]
            continue
        # without grain, the size of the assumed field, never below the limit
        zero_bound = (-math.inf if no_grain[k] else
                      BELOW_LIMIT_STANDARD_ERRORS / math.sqrt(pixels[k]))
        for axis, table in enumerate((plane.rho_x, plane.rho_y)):
            lengths[k, axis], under = _fit_length(plane, table,
                                                  fields[axis, k], zero_bound)
            below[k] = below[k] or (under and not no_grain[k])
    modelled = lengths.copy()
    sigma = 0.
    blur_sigma = 0. if max_lag > 0 else math.nan
    identified = ambiguous = False
    evidence = 0.
    if max_lag > 0:
        lags = min(max_lag, BLUR_LAGS)

        def blur_fields(fields, cov, a_mat):
            # the un-mixing scales the estimation noise of field k by its
            # gain sum_c |A^-1_kc| Var(n_c) at most (1 without a mix)
            gain = np.abs(_unmixing(a_mat, no_grain)) @ np.diag(cov)
            result = []
            for k, plane in enumerate(model.planes):
                measured = (fields[0, k], fields[1, k])
                area = 1.
                for rho in measured:
                    area *= 1. + 2. * float((rho[:lags] ** 2).sum())
                noise = (gain[k] ** 2 * area / pixels[k] if pixels[k]
                         else 0.)
                result.append(BlurField(plane, measured,
                                        2. * max(lengths[k]), noise))
            return result
        blur, evidence, at_top, blurred = _fit_blur(
            blur_fields(fields, cov, a_mat), lags)
        identified = (options.identify_blur and blur >= BLUR_IDENTIFIABLE
                      and evidence >= BLUR_EVIDENCE and not at_top)
        ambiguous = (options.identify_blur and not identified
                     and evidence >= BLUR_AMBIGUOUS)
        if identified:
            # the fields' variances under the blur, then the mix, the
            # un-mixing and the sizes again, at that blur; a field without
            # grain and without a given length has the mean of the measured
            # fields' lengths
            sigma = blur
            blur_sigma = sigma / math.sqrt(scale[0] * scale[1])
            for k in np.nonzero(no_grain)[0]:
                if hidden[k] is None:
                    hidden[k] = np.asarray(blurred, np.float64)[
                        ~no_grain].mean(axis=0)
                    lengths[k] = modelled[k] = hidden[k]
            for k, plane in enumerate(model.planes):
                variance[k] = 0. if absent[k] else (
                    plane_variance[k] * _blur_variance(
                        plane, blurred[k] if hidden[k] is None else hidden[k],
                        sigma))
            if not mix_fixed:
                mix = _fit_mix(stats, model, variance)
            cov, a_mat = _noise_cov(model, mix, variance)
            assumed = assumed_fields(sigma)
            fields = _unmix(channels, cov, a_mat, no_grain, assumed)
            inputs = blur_fields(fields, cov, a_mat)
            for k, plane in enumerate(model.planes):
                if not pixels[k]:
                    continue
                modelled[k] = _blur_lengths(inputs[k], sigma, lags)
                variance[k] = plane_variance[k] * _blur_variance(
                    plane, modelled[k], sigma)
                below[k] = False
                for axis, table in enumerate((plane.rho_x, plane.rho_y)):
                    limit = _limits(table, plane.step)[0]
                    below[k] = below[k] or modelled[k, axis] < limit
                    lengths[k, axis] = max(modelled[k, axis], limit)
            cov, a_mat = _noise_cov(model, mix, variance)
    predicted = [[None] * 3, [None] * 3]
    for k, plane in enumerate(model.planes):
        for axis in range(2):
            predicted[axis][k] = (
                assumed[axis, k] if no_grain[k] else
                _field_rho(plane, axis, modelled[k], sigma, max_lag))
    sizes = lengths.T / (model.pixels_per_size * scale[:, None])
    # (the lookup's last candidate is exp(log(_SIZE_MAX)), within rounding)
    above = [bool(not no_grain[k]
                  and max(lengths[k]) >= _SIZE_MAX * (1. - 1e-9))
             for k in range(3)]
    residual = _residual(cov, a_mat, channels, predicted, no_grain)
    intensity, black, black_fixed, no_signal, at_zero, bounded = _fit_line(
        stats, cov, options, no_grain)
    skew = np.array([_pooled(stats, lambda s, c=c: s.skew[c],
                             lambda s, c=c: _has_grain(s, c))
                     for c in range(3)])
    return Fit(sizes[0], sizes[1], below, above, blur_sigma, identified,
               ambiguous, evidence, mix, mix_fixed, black_fixed, no_signal,
               intensity, black, at_zero, [bool(b) for b in no_grain],
               residual, skew, [bool(b) for b in bounded])


def correlation_area(level, c, area_lag=AREA_LAG):
    """The correlation area of channel c of a LevelStats, in square pixels.

    The sum of the squared autocorrelation over the 2-D lags, taken as
    separable: (1 + 2 sum rho_x(d)^2) (1 + 2 sum rho_y(d)^2) over the lags
    1 to area_lag, at least 1.
    """
    var = level.sigma[c] ** 2
    if var <= 0.:
        return 1.
    n = min(area_lag, level.acov_x.shape[1])
    sx = 1. + 2. * float(((level.acov_x[c, :n] / var) ** 2).sum())
    sy = 1. + 2. * float(((level.acov_y[c, :n] / var) ** 2).sum())
    return max(1., sx * sy)


def compare(expected, actual, tolerances=None):
    """Compares the statistics of two grain samples.

    Each statistic, per level (matched by rank) and channel, may differ by
    the larger of its floor and tolerances.standard_errors standard errors
    of the difference, from the effective number of samples of each side,
    the pixel count over the correlation area: sigma (relative, standard
    error 1 / sqrt(2 n)), the autocorrelation at each lag up to AREA_LAG
    along x and y (1 / sqrt(n)), the correlations between channels
    ((1 - r^2) / sqrt(n),
    n from the geometric mean of the two channels' areas) and the frame
    correlations (1 / sqrt(n)).

    Args:
        expected: the SampleStats of the reference sample.
        actual: the SampleStats of the other sample, measured alike.
        tolerances: the CompareTolerances.

    Returns:
        The Comparison.
    """
    tolerances = tolerances or CompareTolerances()
    k = tolerances.standard_errors
    failures = []
    statistics = 0
    if len(expected.levels) != len(actual.levels):
        return Comparison(False, ["levels: expected %d, actual %d"
                                  % (len(expected.levels),
                                     len(actual.levels))])

    def check(where, e, a, difference, floor, se):
        nonlocal statistics
        statistics += 1
        bound = max(floor, k * se)
        if not difference <= bound:
            failures.append("%s: expected %.6g, actual %.6g, difference"
                            " %.6g > bound %.6g" % (where, e, a, difference,
                                                    bound))

    for i, (le, la) in enumerate(zip(expected.levels, actual.levels)):
        area_e = [correlation_area(le, c) for c in range(3)]
        area_a = [correlation_area(la, c) for c in range(3)]
        n_e = [le.pixel_count / area_e[c] for c in range(3)]
        n_a = [la.pixel_count / area_a[c] for c in range(3)]
        for c in range(3):
            where = "level %d, channel %d" % (i, c)
            se, sa = le.sigma[c], la.sigma[c]
            check(where + ", sigma", se, sa,
                  abs(sa / se - 1.) if se > 0. else math.inf,
                  tolerances.sigma_rel,
                  math.sqrt(.5 / n_e[c] + .5 / n_a[c]))
            lag_se = math.sqrt(1. / n_e[c] + 1. / n_a[c])
            lags = min(le.acov_x.shape[1], la.acov_x.shape[1], AREA_LAG)
            for name, ae, aa in (("x", le.acov_x, la.acov_x),
                                 ("y", le.acov_y, la.acov_y)):
                for d in range(lags):
                    re = ae[c, d] / se ** 2 if se > 0. else 0.
                    ra = aa[c, d] / sa ** 2 if sa > 0. else 0.
                    check("%s, lag %s %d" % (where, name, d + 1), re, ra,
                          abs(ra - re), tolerances.acf_abs, lag_se)
            for j in range(c + 1, 3):
                re, ra = le.corr[c, j], la.corr[c, j]
                ne = le.pixel_count / math.sqrt(area_e[c] * area_e[j])
                na = la.pixel_count / math.sqrt(area_a[c] * area_a[j])
                check("%s, correlation with channel %d" % (where, j), re, ra,
                      abs(ra - re), tolerances.corr_abs,
                      math.sqrt((1. - re * re) ** 2 / ne
                                + (1. - ra * ra) ** 2 / na))
            lags = min(le.frame_corr.shape[1], la.frame_corr.shape[1])
            for j in range(lags):
                re, ra = le.frame_corr[c, j], la.frame_corr[c, j]
                if math.isnan(re) and math.isnan(ra):
                    continue
                check("%s, frame lag #%d" % (where, j), re, ra,
                      abs(ra - re) if not (math.isnan(re) or math.isnan(ra))
                      else math.inf, tolerances.frame_corr_abs, lag_se)
    return Comparison(not failures, failures, statistics)
