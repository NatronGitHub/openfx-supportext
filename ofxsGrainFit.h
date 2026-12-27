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
 * which fit() inverts with 1-D lookups, and a grid over one more parameter for a blur:
 *  1. the mix, from the lag-0 correlations between the channels (a 1-D lookup);
 *  2. the amplitude a_c at each level, from the variances;
 *  3. the fields' autocorrelations, by un-mixing the channels' with the 3x3 matrix A_ck = M_ck^2 V_k;
 *  4. each size, by a 1-D lookup on its field's autocorrelation, along x and along y; and a Gaussian blur of the
 *     grain, one for the three fields (a lens, a scanner, a Blur node after the generator), by a lookup over a grid
 *     of blurs, each with the sizes looked up on the fields' autocorrelations blurred by it. A blur lowers V_k by
 *     its variance factor r_k = sum_e rho_k(e) K2(e_x) K2(e_y) (K2 the autocorrelation of the blur's kernel), so
 *     under an identified blur steps 1, 3 and 4 run again once, at that blur, with V_k r_k;
 *  5. the intensity and the black, by a weighted line fit of a_c against the level: those of the generator, before
 *     the blur.
 *
 * Use:
 *     // once per irregularity, seed and frame: the generator's noise on each channel's plane, in noise units
 *     Model model;
 *     for (int k = 0; k < 3; ++k) {
 *         model.planes[k] = planeStats([&](double X, double Y) { return myNoise(k, X, Y); });
 *     }
 *     const float* sources[1] = { source }; // one clean source per frame, or nullptr
 *     const SampleStats stats = measure(frames, 1, sources, width, height, rowFloats, 4);
 *     const Fit result = fit(stats, model);
 *
 * What the fit can't identify, and how it says so:
 * - Sizes finer than a limit set by the noise: the size whose one-pixel lag reaches the first zero u0 of the field's
 *   autocorrelation, 1 / u0 sample pixels per noise unit (for ofxsNoise.h's 2-octave fBm on SeGrain's planes: about
 *   1.06 to 1.2 at irregularities 0.3 to 1.3, up to 1.5 on the lattice planes of irregularities 0 and 2). Past u0,
 *   the autocorrelation of the plane dips below 0 before it vanishes, so a size whose one-pixel lag falls in that
 *   dip and a finer size whose one-pixel lag falls past it give the same lag-1 correlations. Below the limit (the
 *   lag-1 correlation of the field at most 3 standard errors, or the fitted size below the limit), belowLimit is
 *   set and the size is the limit; a blur of such grain is still identified (blurSigma).
 * - A blur finer than kBlurIdentifiable pixels, one with less evidence than kBlurEvidence, or one whose best
 *   lookup is the grid's top, kBlurSigmaMax (only a lower bound of the blur): blurIdentified is false, blurSigma 0,
 *   and the sizes are those of the unblurred fit, coarser than the grain's under a blur. blurAmbiguous says that
 *   the sample can't tell such a blur from none: when the evidence is from kBlurAmbiguous to kBlurEvidence, when
 *   it is higher but the best blur is finer than kBlurIdentifiable, or when it is higher at the grid's top. A blur
 *   comparable to the size or wider leaves the size and the intensity poorly identified; with a mix, channels
 *   blurred differently are fitted with one blur (doc/film-grain.md, section 8.6, measures all of them).
 * - Sizes coarser than 100 sample pixels per noise unit, the end of the lookup: they are reported at that end, or
 *   beyond it after a blur refit, and aboveLimit is set. Real grain is much finer: such a size comes from image detail
 *   in the sample, or from a clean plate that doesn't match it. The three channels share one mix and one un-mixing,
 *   so such a sample corrupts the fit of the others too, even where their sizes aren't flagged (the residual is then
 *   high, about 0.12, against 0.004 to 0.03 on real grain): when any channel has aboveLimit, a plug-in should warn
 *   and set no parameter from the fit.
 * - The irregularity (the fit uses the model's planes), and the sign of a size.
 * - The intensity and the black of a channel whose levels don't spread: at a single level L != 0, the black is fixed
 *   (FitOptions::fixedBlack, or 0) and blackFixed says so for that channel (except where nonNegativeIntensity sets a
 *   negative intensity to 0, as at a single L < 0: the black is then fitted); at the level 0 (no signal, as the green
 *   and blue of a red plate), the amplitude is the black, and the intensity, which can't be identified, is 0
 *   (noSignal).
 * - The mix with FitOptions::fixedMix or a model without a mix (mixFixed), and the blur with FitOptions::identifyBlur
 *   false (for a generator that can't render one): fixed, not fitted.
 * - The skew: measured and reported, never fitted.
 * - Levels without grain in a channel (a black area with a black of 0, a clipped highlight, or float rounding:
 *   kMinGrainSigma) give that channel no correlation: they weigh nothing in the mix, the autocorrelations, the
 *   residual and the skew, and count as an amplitude of 0 in the line fit. A pair of channels without a level where
 *   both have grain is left out of the mix fit (with grain in one channel only, the mix is 0 and mixFixed). A channel
 *   without grain at any level (noGrain, intensity 0) measures nothing of its field, which under a mix still enters
 *   the other channels: their un-mixing assumes its autocorrelation, that of FitOptions::noGrainSize, or else the
 *   mean of the measured channels' (their sizes are then approximate where the hidden field's size differs from
 *   theirs).
 * - A negative intensity (grain about as strong at every level, or stronger in the shadows) is a valid line; a
 *   generator whose Intensity can't be negative sets FitOptions::nonNegativeIntensity, and intensityAtZero says
 *   which channels the bound set to 0. A generator that renders the amplitude L Intensity + Black with either sign
 *   sets FitOptions::nonNegativeAmplitude instead, and amplitudeBounded says which channels' line would have been
 *   negative at the edge of the sampled levels, and got the least-squares line that is 0 there.
 * - Clamped pixels (MeasureOptions::minimum) and pixels that aren't finite are left out. Leaving out the clamped
 *   pixels cuts the lower tail of the grain at the levels where the clamp acts: their sigma comes out low and their
 *   skew positive, so the caller should leave those levels out of the sample. Real plates need flat regions, a
 *   clean source (one per frame, so that a moving plate has its own), or the high-pass of
 *   MeasureOptions::localMeanRadius, which also takes away some of the grain of large sizes. The sample is meant to
 *   be a crop: measure() reads the frames one at a time (MeasureAccumulator), and holds one frame's buffers, the
 *   frames of the largest frame lag and its pair tables, whatever the number of frames.
 *
 * The numpy twin is parity/grainfit.py, and doc/film-grain.md explains the method and its accuracy. The OFX side,
 * ofxsGrainAnalyze.h, fetches a sample from a clip (a rectangle over a frame range, at any render scale and depth) and
 * runs measure() and fit() on it, for a generator's "Analyze Sample" button.
 */

#ifndef openfx_supportext_ofxsGrainFit_h
#define openfx_supportext_ofxsGrainFit_h

#include <array>
#include <cstddef> // std::ptrdiff_t
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <stdexcept>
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
    int maxLag = 0; // the largest pixel lag along x and y; 0 (or below): a quarter of the region's smaller side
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
    std::array<double, 3> sigma{};
    std::array<double, 3> skew{};
    std::array<std::array<double, 3>, 3> corr{}; // at lag 0, between the channels
    // the autocovariance at the lags 1..maxLag: the mean product of the pixel pairs at the lag, in the same frame,
    // both in the bin
    std::array<std::vector<double>, 3> acovX;
    std::array<std::vector<double>, 3> acovY;
    // the correlation of the pixels of the bin in the frames f and f + lag, at MeasureOptions::frameLags (NaN
    // without such a pair)
    std::array<std::vector<double>, 3> frameCorr;
};

// The cells of the level value that measure() bins the pixels on (the mean of a pixel's 3 source levels), so that it
// can bin them in one read of the frames: cells of a width that is a power of 2, on the multiples of that width, which
// cover the range of the values included so far. When a frame's values don't fit, the grid moves (its first cell is
// always that of the smallest value) and, while the range spans more cells than it has, doubles its width, each new
// cell the union of two old ones; the values keep their cell, since floor(v / 2w) = floor(floor(v / w) / 2) exactly.
// The bins are the equal-width bins of [lo, hi] with their edges snapped to the nearest cell boundary, so a bin is a
// union of whole cells and its edges are within half a cell of lo + k (hi - lo) / bins.
class LevelGrid
{
public:
    explicit LevelGrid(int cells);

    // Includes the finite values from lo to hi (lo <= hi); returns whether the cells changed (moved or coarser).
    bool include(double lo, double hi);
    bool empty() const { return !(_lo <= _hi); }
    int cells() const { return _cells; }
    // the cell of v, a value within the range included
    int cell(double v) const;
    // the cell in this grid of cell i of grid before, which this one includes (the same or a coarser width)
    int map(const LevelGrid& before, int i) const;
    double width() const; // a power of 2
    std::int64_t origin() const { return _origin; } // the index of cell 0 on the multiples of width()
    double lo() const { return _lo; }
    double hi() const { return _hi; }
    // the bin of each cell among bins bins (all 0 for a range of one value, within 1e-12 relative, as measure()'s)
    std::vector<int> bins(int bins) const;

private:
    // the cells from the cell of lo to that of hi at the width 2^exponent, minus 1
    double span(int exponent) const;

    int _cells;
    int _exponent = 0;
    std::int64_t _origin = 0;
    double _lo = kInfinity;
    double _hi = -kInfinity;
};

// One LevelStats per bin of at least kMinBinPixels pixels, in increasing level.
struct SampleStats
{
    std::vector<LevelStats> levels;
};

constexpr int kMinBinPixels = 64;

// Measures a grain sample: frameCount frames (frameCount non-null pointers) of width x height pixels of nComponents
// floats (3 or more: the first 3 are measured), each at its row y = 0, the rows rowFloats floats apart (negative for an
// image stored bottom-up), and sources, their clean sources (frameCount non-null pointers, one per frame, of the same
// layout: the same one repeated for a still plate), or nullptr: the source is then each frame's box mean of radius
// options.localMeanRadius.
// The grain of frame f is frames[f] minus sources[f]. The pixels are binned on the mean of the source's 3
// channels, and each LevelStats records each channel's own mean level, which the line fit of fit() uses.
// Throws std::invalid_argument on a size, a layout or options it can't measure.
// It runs a MeasureAccumulator over the frames (below): the bins' edges are snapped to its LevelGrid's cells.
SampleStats measure(const float* const* frames, int frameCount, const float* const* sources, int width, int height,
                    std::ptrdiff_t rowFloats, int nComponents, const MeasureOptions& options = MeasureOptions());

// the cells of MeasureAccumulator's LevelGrid per level bin, and at most
constexpr int kLevelCellsPerBin = 32;
constexpr int kMaxLevelCells = 256;

// measure(), one frame at a time, in one read of the frames, for a sample too long to hold: it bins each frame's pixels
// on a LevelGrid of cells (kLevelCellsPerBin per bin, at most kMaxLevelCells), and the bins are the equal-width bins of
// the whole range with their edges snapped to the cells (within half a cell, at most 1/32 of a bin up to 8 bins: the one
// difference from binning on the exact edges). Every statistic is computed per frame, then merged into the totals of the frames
// before, never summed as raw powers over the whole sample, against cancellation and the loss of small terms in large
// sums: per cell, the count, the mean level and grain, and the sums of the products of the grain centred on the frame's
// mean (of 2 channels, and the cubes of one), merged with the pairwise update of Chan, Golub and LeVeque ("Updating
// Formulae and a Pairwise Algorithm for Computing Sample Variances", Stanford STAN-CS-79-773, 1979) for the means and
// the sums of squares, Schubert and Gertz's ("Numerically Stable Parallel Computation of (Co-)Variance", SSDBM 2018)
// for the co-moments between the channels, and Terriberry's ("Computing Higher-Order Moments Online", 2008) for the
// third moments. Per pair of cells (i <= j) and lag (along x and y, and across frames), it adds the pairs of pixels in
// them, with the sums of the products of their grains and of each side's grain, centred on each cell's reference (its
// mean in its first frame); stats() merges the cells of each bin and moves the pair sums to the bin's mean exactly (for
// a' = a + e_i and b' = b + e_j: sum a'b' = sum ab + e_j sum a + e_i sum b + pairs e_i e_j). Each lag's pair cells
// are a vector, in the order of their first pair, and a cells x cells table of 16-bit indices into it (128 KB at 256
// cells), since a later, wider range can bring any two cells into one bin. The grain is a difference of floats, so its
// products and cubes stay within the range of a double (about 1e-135 to 1e117 for nonzero grain): no scaling is needed.
// Its memory is bounded, whatever the number of frames: one frame's buffers, about 85 bytes per pixel (100 without a
// source: the box mean), the level and grain of the frames of the largest positive frame lag before (32 bytes per pixel
// each), and per lag the table and 84 bytes per pair of cells that has pairs (at most cells (cells + 1) / 2). At 256 x
// 256 pixels, 32 lags, a frame lag of 1 and 8 bins, that is 15 to 100 MB, from a few distinct pairs of cells per lag (a
// source of a few levels) to tens of thousands (the box mean of a flat plate, whose cells change from pixel to pixel),
// and a frame takes about 5 to 20 ms on one thread (Apple M-series, clang -O2). The pairs, most of that time, are added
// one pair table at a time, each table a task of its own that setRunTasks() can run on several threads (2 to 5 ms a
// frame on 8): each table's sums are added in the same order whatever the threads, so the statistics are the same to
// the bit. A frame without an image (frame nullptr, or source nullptr where the sample has sources) is a frame
// without pixels, which keeps the frame lags in time.
class MeasureAccumulator
{
public:
    // Throws std::invalid_argument as measure() does (withSource: sources are given; else options.localMeanRadius).
    MeasureAccumulator(int width, int height, std::ptrdiff_t rowFloats, int nComponents, bool withSource,
                       const MeasureOptions& options = MeasureOptions());

    // Runs task(0) to task(count - 1), each once, in any order and on any threads, and returns when they have all
    // returned (rethrowing an exception of one of them). addFrame() gives it one task per pair table (each lag along
    // x and y, each frame lag): a task writes only its own table, so the sums are the same, to the bit, whatever the
    // threads and their order. Without one (the default, and measure()), the tasks run in turn on the calling thread.
    // The tasks call no host function (no OFX suite, no progress or abort callback), so that any thread may run them.
    using RunTasks = std::function<void(int count, const std::function<void(int)>& task)>;
    void setRunTasks(RunTasks runTasks) { _runTasks = std::move(runTasks); }

    // the next frame of the sample and its source
    void addFrame(const float* frame, const float* source);
    // the statistics of the frames added
    SampleStats stats() const;
    // the cells, for a reference that bins all the frames at once on the same edges
    const LevelGrid& grid() const { return _grid; }

private:
    // the pairs of pixels in a pair of cells (i <= j) at a lag, and the sums of the products of their grains and of
    // the grains in cell i and in cell j, each centred on a mean of its cell
    struct PairCell
    {
        double pairs = 0.;
        std::array<double, 3> ab{};
        std::array<double, 3> a{};
        std::array<double, 3> b{};

        // adds a pair of grains a (in cell i) and b (in cell j), 3 channels each
        void add(const double* ga,
                 const double* gb)
        {
            pairs += 1.;
            for (std::size_t c = 0; c < 3; ++c) {
                ab[c] += ga[c] * gb[c];
                a[c] += ga[c];
                b[c] += gb[c];
            }
        }

        // adds the pairs of other, centred on the same means
        void add(const PairCell& other)
        {
            pairs += other.pairs;
            for (std::size_t c = 0; c < 3; ++c) {
                ab[c] += other.ab[c];
                a[c] += other.a[c];
                b[c] += other.b[c];
            }
        }
    };
    // the pair cells of one lag that have pairs, in the order of their first pair, and where each pair of cells is
    // (at most cells (cells + 1) / 2 <= 32896 pair cells, so 16-bit indices)
    struct PairTable
    {
        std::vector<std::uint16_t> slot; // [i * cells + j], i <= j: 1 + the index of its pair cell, 0 for none
        std::vector<PairCell> pairs;
        std::vector<std::uint32_t> key; // i * cells + j of each pair cell
    };
    // the sums of one cell (or bin): its pixel count, its mean level and grain, the sums of the products of the grain
    // centred on that mean, and the reference mean of its pair sums
    struct Cell
    {
        std::int64_t count = 0;
        std::array<double, 3> level{};
        std::array<double, 3> mean{};
        std::array<std::array<double, 3>, 3> m2{};
        std::array<double, 3> m3{};
        std::array<double, 3> ref{};
    };
    // a frame before: the level value of each pixel (NaN outside the measured ones) and its grain
    struct Recent
    {
        std::vector<double> value;
        std::vector<double> grain;
    };

    PairCell& pairCell(PairTable& table, int i, int j) const;
    void addPair(PairTable& table, int i, int j, const double* a, const double* b) const;
    void regrid(const LevelGrid& before);
    void addMoments(const std::vector<int>& cell, const std::vector<double>& grain, const std::vector<double>& levels);
    void addLagPairs(std::size_t table, const std::vector<int>& cell, const std::vector<double>& centred);
    void addFrameLagPairs(std::size_t k, std::size_t frameIndex, const std::vector<int>& cell,
                          const std::vector<double>& centred);
    static void mergeMoments(Cell& total, const Cell& part);
    static void addShifted(PairCell& to, const PairCell& from, const std::array<double, 3>& eI,
                           const std::array<double, 3>& eJ);

    int _width;
    int _height;
    std::ptrdiff_t _rowFloats;
    int _nComponents;
    bool _withSource;
    MeasureOptions _options;
    int _maxLag = 1;
    int _frameLagMax = 0;
    LevelGrid _grid;
    std::size_t _frames = 0; // the frames added so far
    std::vector<Cell> _cells;
    std::vector<PairTable> _lags; // [axis * maxLag + lag - 1], axis 0 along x, 1 along y
    std::vector<PairTable> _frameLags; // [options.frameLags index]
    std::vector<Recent> _recent; // the last _frameLagMax frames, by frame modulo _frameLagMax
    RunTasks _runTasks;
};


// 2. A generator's model

// The largest lag of planeStats(), in noise units: lattice gradient noise has a compact support of 2 cells.
constexpr double kPlaneMaxLag = 4.;

// A noise's statistics on one plane, in noise units: its variance, and its 2-D autocorrelation at the lags
// (jx, jy) * step, |jx|, |jy| <= half = kPlaneMaxLag / step, each the mean product of the sample pairs at the lag
// over the variance (rho[(jy + half) * (2 half + 1) + jx + half], 1 at the lag 0), and its rows along X and Y
// (rhoX[j] and rhoY[j] at the lags 0 .. half).
struct PlaneStats
{
    double variance = 0.;
    double step = 0.;
    int half = 0;
    std::vector<double> rho;
    std::vector<double> rhoX;
    std::vector<double> rhoY;
};

// The PlaneStats of the samples grid[j * samples + i] of a noise at (X, Y) = (i, j) * step, through a Fourier
// transform (pocketfft). Throws std::invalid_argument unless the grid's variance is finite and positive.
PlaneStats planeStatsOfGrid(std::vector<double> grid, int samples, double step);

// The PlaneStats of field, a double(double X, double Y) function: the generator's noise on its plane (its rotation, z
// offset and seed), in noise units, sampled on a samples x samples grid of the given step. The 2048 x 2048 samples of
// the default (128 x 128 noise units) keep the tables' estimation noise below the difference between a blurred and an
// unblurred grain's autocorrelation: on 1024 x 1024, unblurred grain reads a blur evidence of up to 3 and its sizes 3 %
// off, against 0 and 2 % at the default. At the default, the transform takes about 70 MB at its peak and 0.05 s, and
// sampling ofxsNoise.h's 2-octave fBm about 0.15 s more, so a Model of three planes takes about 0.6 s.
template <class Field>
PlaneStats
planeStats(Field field,
           int samples = 2048,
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
    // false fits the grain without a blur: the blur is never identified nor ambiguous, and the sizes are those of the
    // unblurred fit; blurEvidence is still measured, so that a caller sees the blur that the fit left out
    bool identifyBlur = true;
    // true bounds the intensity at 0, for a generator whose Intensity can't be negative: grain of about the same
    // amplitude at every level (digital noise, or a scan whose grain is a bit stronger in the shadows) gives a negative
    // slope, which such a generator would clamp to 0 while keeping the line's black, rendering the grain too strong.
    // With it, a negative intensity is 0 and the black (if fitted) the pixel-weighted mean amplitude, the least-squares
    // line under that bound (Fit::intensityAtZero says which channels)
    bool nonNegativeIntensity = false;
    // true bounds the amplitude L Intensity + Black at 0, for a generator that renders that amplitude (its sign flips
    // the grain, which the sample can't tell) and whose Intensity param accepts negative values (the line, free or
    // bounded, may have one, and a host clamps a value below the param's range): Intensity and Black are fitted per
    // channel with no sign constraint, and where that line is negative at the channel's lowest or highest level (the
    // sampled levels' range: a line is negative somewhere in it only there), the channel gets the weighted
    // least-squares line under L Intensity + Black >= 0 at both, in the norm of the free fit (boundAmplitude();
    // Fit::amplitudeBounded says which channels). A fixed black stays as it is, and only Intensity is bounded, unless
    // no Intensity can satisfy both (a black below 0 with levels on both sides of 0, or at 0): the line is then left
    // free. Not with nonNegativeIntensity (an invalid argument). A channel without grain (Fit::noGrain) is not bounded.
    bool nonNegativeAmplitude = false;
    // per channel: the size (x, y, at render scale 1, as Fit::sizeX and sizeY, finite and at least 0) of its field if
    // the channel has no grain at any level of the sample (Fit::noGrain), ignored otherwise. Such a channel's field is
    // not measured, but under a mix it still enters the other channels' grain, so their un-mixing assumes its
    // autocorrelation: that of this size, which a generator sets to the Size it will render that channel at (the Size
    // that it keeps), so that the other channels' sizes match the sample under it. A size of 0 along either axis (or
    // -0) is no field at all, of variance 0; a caller whose Size can be NaN maps it to 0 (NaN is an invalid argument).
    // Without it, the fit assumes the mean of the measured channels' autocorrelations (under an identified blur, the
    // mean of their blurred lengths), exact up to the estimation noise when the hidden field has their size, and
    // otherwise the other sizes are off by a fraction of the difference. On strips of 256 pixels at a mix of 0.3, with
    // a hidden size of 2.4 pixels beside sizes of 2.6 to 4, the other sizes come out within 0.6 % with this size and
    // within 2.5 % without it; under a blur of 1 pixel, on strips of 128 pixels, the blur's own limit dominates: within
    // 13 % with it or without it (doc/film-grain.md, section 8.3). Without a mix, it changes nothing but the size
    // reported for that channel.
    std::array<std::optional<std::array<double, 2>>, 3> noGrainSize;
};

// The largest mix that fit() looks up or accepts: at 1, every channel is the luminance and the un-mixing is singular.
constexpr double kMixMax = 0.999;

struct Fit
{
    // |size|, at render scale 1 (the sign isn't identifiable); for a channel without grain, not measured: its
    // FitOptions::noGrainSize, else the size of the field assumed for it, and neither below nor above the limit:
    std::array<double, 3> sizeX{};
    std::array<double, 3> sizeY{};
    std::array<bool, 3> belowLimit{}; // the size along x or y is finer than the limit, and reported as the limit
    std::array<bool, 3> aboveLimit{}; // the size along x or y is at or beyond the coarse end of the lookup (see above)
    // the blur of the grain, one for the three fields: its standard deviation in pixels at render scale 1 (the sample's
    // over the geometric mean of its render scales), 0 unless identified, NaN with no lag; whether it is identified (at
    // least kBlurIdentifiable pixels and below kBlurSigmaMax, with an evidence of at least kBlurEvidence: the sizes are
    // those of the blurred fit then, else those of the unblurred one); whether it is ambiguous (not identified, with an
    // evidence of at least kBlurAmbiguous; both are false with FitOptions::identifyBlur false); and the evidence: the
    // drop of the misfit from no blur to the best blur of at least kBlurIdentifiable, in variances of the estimation
    // noise of a lag correlation
    double blurSigma = 0.;
    bool blurIdentified = false;
    bool blurAmbiguous = false;
    double blurEvidence = 0.;
    double mix = 0.;
    // Fixed by the options or the model, or the sample can't identify it (grain in one channel only: the mix is 0):
    bool mixFixed = false;
    // per channel: by FitOptions::fixedBlack, or a single level L != 0 (black 0; with nonNegativeIntensity, not where
    // the bound sets a negative intensity to 0, as at a single L < 0: the black is then the mean amplitude)
    std::array<bool, 3> blackFixed{};
    // per channel: its levels are all 0 (no signal), so its intensity can't be identified: it is 0, and its black the
    // mean amplitude (unless fixedBlack fixes it)
    std::array<bool, 3> noSignal{};
    std::array<double, 3> intensity{};
    std::array<double, 3> black{};
    // per channel: the fitted intensity was negative, and FitOptions::nonNegativeIntensity set it to 0; with
    // FitOptions::nonNegativeAmplitude, the bound (amplitudeBounded) constrained the intensity to 0
    std::array<bool, 3> intensityAtZero{};
    // per channel, with FitOptions::nonNegativeAmplitude: the free line's amplitude was negative at the lowest or
    // highest level, and a bound is active (the amplitude is 0 there): the intensity and the black are the bounded
    // least-squares line's
    std::array<bool, 3> amplitudeBounded{};
    // per channel: no level has grain (kMinGrainSigma): its intensity is 0 and its black 0 (unless fixedBlack fixes
    // the black), its size not measured (see sizeX), and a generator keeps its own; a generator reads it rather than
    // inferring it from intensity == 0 && black == 0
    std::array<bool, 3> noGrain{};
    double residual = 0.; // RMS misfit of the autocorrelations of the channels with grain at lags 1..maxLag along x and y
    std::array<double, 3> skew{}; // measured, reported, never fitted
};

// A size is below the limit when the lag-1 autocorrelation of its field is at most this many standard errors
// (1 / sqrt(pixel count)).
constexpr double kBelowLimitStandardErrors = 3.;

// The error of a sample that fit() can't fit, whatever its options: its message is for the user, and says what to do
// (a plug-in shows it as it is). The other std::invalid_argument errors of measure(), planeStatsOfGrid() and fit()
// are wrong inputs or options of the caller, and their messages, which name the function, are for its developer.
struct SampleError
    : std::invalid_argument
{
    using std::invalid_argument::invalid_argument;
};

// A level's channel whose sigma is at most this times max(1, |level|) has no grain (as the noise of float rounding,
// about 1e-7 of the level, is not grain): fit() leaves it out (Fit::noGrain for a channel without grain at any level),
// and refuses a sample without grain in any level and channel (a copy of its clean source).
constexpr double kMinGrainSigma = 1e-6;

// Fits model's parameters to stats. Throws std::invalid_argument without a level, with a render scale that isn't
// finite and positive, a fixed mix outside [-1, kMixMax], a noGrainSize that isn't finite and at least 0, or both
// nonNegativeIntensity and nonNegativeAmplitude (the caller's errors), and SampleError on a sample without
// grain (kMinGrainSigma) or whose channels' grain can't be un-mixed.
Fit fit(const SampleStats& stats, const Model& model, const FitOptions& options = FitOptions());

// The points of a channel's line fit (fit()'s step 5): per level, its level L, its amplitude a and its weight (its
// pixel count), for the weighted least squares sum weight (a - Black - L Intensity)^2.
struct LinePoints
{
    std::vector<double> level;
    std::vector<double> amplitude;
    std::vector<double> weight;
};

// FitOptions::nonNegativeAmplitude's bound on the line (intensity, black), the free fit of points (or, with
// blackFixed, the fit of intensity alone at that black): if L intensity + black is negative at the lowest or
// highest level of points, replaces it with the weighted least-squares line under L Intensity + Black >= 0 at both,
// and returns true. That is the optimum of the convex problem among its KKT points (the line with the lowest bound
// active, with the highest one active, both, Intensity = Black = 0): the feasible one of least weighted squares;
// with blackFixed, the intensity clamped into the interval that satisfies both (unchanged and false if it is empty).
// With the black free, the levels must spread (else it returns false), as fit() calls it. Points without grain (every
// amplitude of weight above 0 is 0: Fit::noGrain) are left unchanged, and it returns false: the bound gives no grain.
bool boundAmplitude(const LinePoints& points, bool blackFixed, double& intensity, double& black);

// The blur fit: a blur of the sample's grain is the Gaussian kernel of standard deviation sigma sampled at the
// pixels, radius ceil(4 sigma), normalised, the same along x and y and for the three fields. The fit looks it up on
// the lags 1 to kBlurLags (doc/film-grain.md, section 8.6, measures the thresholds' margins).
// The step of the lookup over sigma, in sample pixels, refined by a parabola.
constexpr double kBlurStep = 0.1;
// The largest sigma looked up: a best blur there is only a lower bound, reported as not identified.
constexpr double kBlurSigmaMax = 3.;
// The finest blur identified: its kernel's weight at one pixel, e^(-1 / (2 * 0.4^2)) = 4 %, barely changes the grain.
constexpr double kBlurIdentifiable = 0.4;
// The evidence of an identified blur, at least.
constexpr double kBlurEvidence = 20.;
// The evidence of an ambiguous blur, at least (below kBlurEvidence): unblurred grain gives at most about 11.
constexpr double kBlurAmbiguous = 15.;
// The largest lag of the blur fit, in pixels.
constexpr int kBlurLags = 32;

// 4. Comparing two grain samples
//
// compare(), with CompareTolerances and correlationArea(), is the C++ side of SeGrain's planned sample analysis
// (the fitted grain's render compared with the sample); grain_fit.cpp's round trip uses it today. The consumers'
// parity tests compare grain with parity/grainstats.py's compare() instead, whose correlation area is the sum of
// the squared 2-D autocorrelation over every (dx, dy) lag up to its AREA_LAG, from the Fourier transform of the
// grain, with each squared lag corrected for its estimation bias (Bartlett's variance); correlationArea() below
// takes the autocorrelation as separable, from the lags along x and along y only, which measure() gives.

struct CompareTolerances
{
    // Floors:
    double sigmaRel = 0.05;
    double acfAbs = 0.03;
    double corrAbs = 0.03;
    double frameCorrAbs = 0.05;
    double standardErrors = 4.; // and at least this many standard errors of the difference
};

struct Comparison
{
    bool pass = true;
    std::vector<std::string> failures; // one line per statistic out of tolerance: level, channel, lag, values
    std::size_t statistics = 0; // the statistics compared
};

// The largest lag of correlationArea(), in pixels (inline: ofxsGrainAnalyze.h's inline functions odr-use it).
inline constexpr int kAreaLag = 32;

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
