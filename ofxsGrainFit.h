/* -*- mode: c++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4; -*- */
/* ***** BEGIN LICENSE BLOCK *****
 * This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
 * (C) 2018-2026 The Natron Developers
 *
 * openfx-supportext is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * openfx-supportext is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with openfx-supportext.  If not, see <http://www.gnu.org/licenses/gpl-2.0.html>
 * ***** END LICENSE BLOCK ***** */

/*
 * Grain parameter fitting: measure a grain sample, and fit a lattice-noise grain generator's parameters to it in
 * closed form (the GRAINFIT component, ofxsGrainFit.cpp). No OFX dependency.
 *
 * The generators (SeGrain, GrainOFX) add, in each channel c, a grain r_c = a_c(v) n_c to the source level v, with
 * the amplitude a_c(v) = v m_c + b_c (intensity m, black b), the mixed noise n = M f, where
 * M = (1 - rho) I + rho 1 w^T (mix rho, luminance weights w), and the independent noise fields f_k, each the
 * generator's noise on its own plane, at (x / s_x,k, y / s_y,k) for a size (s_x,k, s_y,k). The variance V_k and
 * the autocorrelation rho_k(u) of each field, in noise units, depend on neither the size, the mix nor the
 * amplitude, so the covariance of the grain at a pixel lag d is
 *     Cov(r_c(p), r_c'(p + d)) = a_c a_c' sum_k M_ck M_c'k V_k rho_k(d_x / s_x,k, d_y / s_y,k),
 * which fit() inverts without a search over the parameters or an FFT:
 *  1. the mix, from the lag-0 correlations between the channels (a 1-D lookup);
 *  2. the amplitude a_c at each level, from the variances;
 *  3. the fields' autocorrelations, by un-mixing the channels' with the 3x3 matrix A_ck = M_ck^2 V_k;
 *  4. each size, by a 1-D lookup on its field's autocorrelation, along x and along y;
 *  5. the intensity and the black, by a weighted line fit of a_c against the level.
 *
 * Use:
 *     // once per irregularity, seed and frame: the generator's noise on each channel's plane, in noise units
 *     Model model;
 *     for (int k = 0; k < 3; ++k) {
 *         model.planes[k] = planeStats([&](double X, double Y) { return myNoise(k, X, Y); });
 *     }
 *     const SampleStats stats = measure(frames, 1, source, width, height, rowFloats, 4);
 *     const Fit result = fit(stats, model);
 *
 * What the fit can't identify, and how it says so:
 * - Sizes finer than a limit set by the noise: the size whose one-pixel lag reaches the first zero u0 of the field's
 *   autocorrelation, 1 / u0 sample pixels per noise unit (for ofxsNoise.h's 2-octave fBm on SeGrain's planes: about
 *   1.0 to 1.25 at irregularities 0.3 to 1.3, up to 1.5 on the lattice planes of irregularities 0 and 2). Past u0,
 *   the autocorrelation of the plane dips below 0 before it vanishes, so a size whose one-pixel lag falls in that
 *   dip and a finer size whose one-pixel lag falls past it give the same lag-1 correlations. Below the limit (the
 *   lag-1 correlation of the field at most 3 standard errors, or the fitted size below the limit), belowLimit is
 *   set, the size is the limit, and softness is the width of the Gaussian blur of white noise that has the
 *   channel's measured lag-1 correlation, NaN when that correlation is 0 or negative, as it is for grain made by
 *   such a generator below its limit.
 * - Sizes coarser than 100 sample pixels per noise unit: they are reported as 100 / (pixelsPerSize renderScale).
 * - The irregularity (the fit uses the model's planes), and the sign of a size.
 * - The intensity and the black with a single level: the black is then fixed (FitOptions::fixedBlack, or 0) and
 *   blackFixed says so; likewise the mix with FitOptions::fixedMix or a model without a mix (mixFixed).
 * - The skew: measured and reported, never fitted.
 * - Levels without grain in a channel (a black area with a black of 0, a clipped highlight) give that channel no
 *   correlation: they weigh nothing in the mix, the autocorrelations and the skew, and count as an amplitude of 0 in
 *   the line fit.
 * - Clamped pixels (MeasureOptions::minimum) and pixels that aren't finite are left out. Leaving out the clamped
 *   pixels cuts the lower tail of the grain at the levels where the clamp acts: their sigma comes out low and their
 *   skew positive, so the caller should leave those levels out of the sample. Real plates need flat regions, a
 *   clean source (the same for every frame: a moving plate needs one region per frame), or the high-pass of
 *   MeasureOptions::localMeanRadius, which also takes away some of the grain of large sizes. The sample is meant to
 *   be a crop: measure() holds about 80 bytes per pixel and frame.
 *
 * The numpy twin is parity/grainfit.py, and doc/film-grain.md explains the method and its accuracy.
 */

#ifndef openfx_supportext_ofxsGrainFit_h
#define openfx_supportext_ofxsGrainFit_h

#include <array>
#include <cstddef> // std::ptrdiff_t
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility> // std::move
#include <vector>

namespace OFX {
namespace GrainFit {
constexpr double kInfinity = std::numeric_limits<double>::infinity();

// 1. Measurement

struct MeasureOptions
{
    int levelBins = 8; // equal-width bins of the source level (the mean of its 3 channels)
    int maxLag = 0; // the largest pixel lag along x and y; 0: a quarter of the region's smaller side
    std::vector<int> frameLags; // the frame lags whose correlation is measured, when several frames are given
    int localMeanRadius = 0; // without a source: the radius of the box mean that estimates it (required then)
    std::array<double, 3> minimum = { -kInfinity, -kInfinity, -kInfinity }; // pixels at or below it in a channel are left out
};

// The statistics of one source-level bin. The grain is the sample minus its source, minus its mean over the bin
// (per channel, over every frame).
struct LevelStats
{
    std::array<double, 3> level{}; // the mean source level of each channel
    std::int64_t pixelCount = 0; // over every frame
    std::array<double, 3> sigma{}, skew{};
    std::array<std::array<double, 3>, 3> corr{}; // at lag 0, between the channels
    // the autocovariance at the lags 1..maxLag: the mean product of the pixel pairs at the lag, in the same frame,
    // both in the bin
    std::array<std::vector<double>, 3> acovX, acovY;
    // the correlation of the pixels of the bin in the frames f and f + lag, at MeasureOptions::frameLags (NaN
    // without such a pair)
    std::array<std::vector<double>, 3> frameCorr;
};

// One LevelStats per bin of at least kMinBinPixels pixels, in increasing level.
struct SampleStats
{
    std::vector<LevelStats> levels;
};

constexpr int kMinBinPixels = 64;

// Measures a grain sample: frameCount frames of width x height pixels of nComponents floats (3 or more: the first
// 3 are measured), each pointer at its row y = 0, the rows rowFloats floats apart (negative for an image stored
// bottom-up), and their clean source (the same for every frame, of the same layout), or nullptr: the source is then
// each frame's box mean of radius options.localMeanRadius. The pixels are binned on the mean of the source's 3
// channels, and each LevelStats records each channel's own mean level, which the line fit of fit() uses.
// Throws std::invalid_argument on a size, a layout or options it can't measure.
SampleStats measure(const float* const* frames, int frameCount, const float* source, int width, int height,
                    std::ptrdiff_t rowFloats, int nComponents, const MeasureOptions& options = MeasureOptions());

// 2. A generator's model

// The largest lag of planeStats(), in noise units: lattice gradient noise has a compact support of 2 cells.
constexpr double kPlaneMaxLag = 4.;

// A noise's statistics on one plane, in noise units: its variance, and its autocorrelation along X and Y at the
// lags j * step, j = 0 .. kPlaneMaxLag / step (rhoX[0] = 1).
struct PlaneStats
{
    double variance = 0., step = 0.;
    std::vector<double> rhoX, rhoY;
};

// The PlaneStats of the samples grid[j * samples + i] of a noise at (X, Y) = (i, j) * step. Throws
// std::invalid_argument unless the grid's variance is finite and positive.
PlaneStats planeStatsOfGrid(std::vector<double> grid, int samples, double step);

// The PlaneStats of field, a double(double X, double Y) function: the generator's noise on its plane (its
// rotation, z offset and seed), in noise units, sampled on a samples x samples grid of the given step.
template <class Field>
PlaneStats
planeStats(Field field,
           int samples = 1024,
           double step = 1. / 16.)
{
    std::vector<double> grid(static_cast<std::size_t>(samples) * static_cast<std::size_t>(samples));
    for (int j = 0; j < samples; ++j) {
        for (int i = 0; i < samples; ++i) {
            grid[static_cast<std::size_t>(j) * static_cast<std::size_t>(samples) + static_cast<std::size_t>(i)] = field(i * step, j * step);
        }
    }

    return planeStatsOfGrid(std::move(grid), samples, step);
}

struct Model
{
    std::array<PlaneStats, 3> planes; // one per channel, on the generator's own plane
    std::array<double, 3> mixWeights = { 0.2126, 0.7152, 0.0722 }; // w (Rec. 709 by default)
    bool hasMix = true; // false: the mix is 0, not fitted
    double pixelsPerSize = 1.; // pixels per noise unit for a size of 1, at render scale 1
};

// 3. The fit

// The sizes are in the sample's pixels at render scale 1, along x and y. A generator whose sizes are in canonical
// coordinates folds the pixel aspect ratio into renderScale[0], so there is no separate pixel aspect ratio.
struct FitOptions
{
    std::array<double, 2> renderScale = { 1., 1. }; // the sample's, > 0; the sizes are reported at render scale 1
    std::optional<double> fixedBlack; // the black of every channel, e.g. 0 with a single level
    std::optional<double> fixedMix; // a known mix, in [-1, kMixMax]
};

// The largest mix that fit() looks up or accepts: at 1, every channel is the luminance and the un-mixing is singular.
constexpr double kMixMax = 0.999;

struct Fit
{
    std::array<double, 3> sizeX{}, sizeY{}; // |size|, at render scale 1 (the sign isn't identifiable)
    std::array<bool, 3> belowLimit{}; // the size along x or y is finer than the limit, and reported as the limit
    std::array<double, 3> softness{}; // below the limit, gaussianSoftness() of the lag-1 correlation; NaN otherwise
    double mix = 0.;
    bool mixFixed = false, blackFixed = false; // fixed by the options or the model, or the sample can't identify it
    std::array<double, 3> intensity{}, black{};
    double residual = 0.; // RMS misfit of the channels' autocorrelations at lags 1..maxLag along x and y
    std::array<double, 3> skew{}; // measured, reported, never fitted
};

// A size is below the limit when the lag-1 autocorrelation of its field is at most this many standard errors
// (1 / sqrt(pixel count)).
constexpr double kBelowLimitStandardErrors = 3.;

// Fits model's parameters to stats. Throws std::invalid_argument without a level, with a render scale that isn't
// finite and positive, or a fixed mix outside [-1, kMixMax].
Fit fit(const SampleStats& stats, const Model& model, const FitOptions& options = FitOptions());

// The standard deviation, in pixels, of the Gaussian blur of white noise whose lag-1 correlation is lag1. The
// blurred noise's autocorrelation is exp(-d^2 / (4 s^2)) (the blur's kernel convolved with itself is a Gaussian of
// variance 2 s^2), so s = 1 / (2 sqrt(-ln lag1)). NaN unless 0 < lag1 < 1.
double gaussianSoftness(double lag1);

// 4. Comparing two grain samples

struct CompareTolerances
{
    double sigmaRel = 0.05, acfAbs = 0.03, corrAbs = 0.03, frameCorrAbs = 0.05; // floors
    double standardErrors = 4.; // and at least this many standard errors of the difference
};

struct Comparison
{
    bool pass = true;
    std::vector<std::string> failures; // one line per statistic out of tolerance: level, channel, lag, values
};

// The largest lag of correlationArea(), in pixels.
constexpr int kAreaLag = 32;

// The correlation area of channel c of a level, in square pixels: the sum of the squared autocorrelation over the
// 2-D lags, taken as separable, (1 + 2 sum rho_x(d)^2) (1 + 2 sum rho_y(d)^2) over the lags 1 to kAreaLag, at
// least 1. The effective number of samples, which sets the standard errors of compare(), is the pixel count over
// it.
double correlationArea(const LevelStats& level, int c);

// Compares two samples measured alike, level by level (matched by rank) and channel by channel: sigma (relative,
// standard error 1 / sqrt(2 n)), the autocorrelation at each lag up to kAreaLag along x and y (1 / sqrt(n), the
// standard error of Bartlett's formula past the grain's support, larger than it nearer), the correlations
// between channels ((1 - r^2) / sqrt(n)) and the frame correlations (1 / sqrt(n)), each within the larger of its
// floor and tolerances.standardErrors standard errors of the difference, n being the effective number of samples
// of each side.
Comparison compare(const SampleStats& expected, const SampleStats& actual,
                   const CompareTolerances& tolerances = CompareTolerances());
} // namespace GrainFit
} // namespace OFX

#endif // openfx_supportext_ofxsGrainFit_h
