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
 * Grain parameter fitting (see ofxsGrainFit.h). parity/grainfit.py is its numpy twin: a change here is made there
 * too.
 */

#include "ofxsGrainFit.h"

// pocketfft without its thread pool (no threads, no thread-local storage: the plug-ins stay unloadable). The GRAINFIT
// component defines it for its whole target, so that another inclusion of pocketfft there is configured alike.
#ifndef POCKETFFT_NO_MULTITHREADING
#define POCKETFFT_NO_MULTITHREADING
#endif
#include "pocketfft_hdronly.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib> // std::abs
#include <stdexcept>

namespace OFX {
namespace GrainFit {
namespace {
using Matrix3 = std::array<std::array<double, 3>, 3>;

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

// the size lookup: candidate sizes, in pixels of the sample per noise unit
constexpr double kSizeMin = 0.1;
constexpr double kSizeMax = 100.;
constexpr int kSizeCandidates = 2000;
// the mix lookup: kMixCandidates + 1 candidates from -1 to kMixMax
constexpr int kMixCandidates = 2000;

std::size_t
index(std::ptrdiff_t i)
{
    return static_cast<std::size_t>(i);
}

// The mean of each channel of one frame (width x height x 3) over its finite values in the (2 radius + 1)^2 box around
// each pixel, clipped to the frame (NaN without one), through the cumulative sums along y and then along x of the
// values and of their count (parity/grainfit.py's order).
std::vector<double>
boxMean(const std::vector<double>& image,
        int width,
        int height,
        int radius)
{
    const std::ptrdiff_t w1 = width + 1;
    std::vector<double> integral(index(w1 * (height + 1) * 3), 0.);
    std::vector<double> counts(integral.size(), 0.);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            for (int c = 0; c < 3; ++c) {
                const double v = image[index( (std::ptrdiff_t(y) * width + x) * 3 + c )];
                const std::size_t i = index( ( (y + 1) * w1 + x + 1 ) * 3 + c );
                const std::size_t above = index( (y * w1 + x + 1) * 3 + c );
                integral[i] = integral[above] + (std::isfinite(v) ? v : 0.);
                counts[i] = counts[above] + (std::isfinite(v) ? 1. : 0.);
            }
        }
    }
    for (int y = 1; y <= height; ++y) {
        for (int x = 1; x <= width; ++x) {
            for (int c = 0; c < 3; ++c) {
                integral[index( (y * w1 + x) * 3 + c )] += integral[index( (y * w1 + x - 1) * 3 + c )];
                counts[index( (y * w1 + x) * 3 + c )] += counts[index( (y * w1 + x - 1) * 3 + c )];
            }
        }
    }
    auto box = [&](const std::vector<double>& sums, int x0, int x1, int y0, int y1, int c) {
        return sums[index( (y1 * w1 + x1) * 3 + c )] - sums[index( (y0 * w1 + x1) * 3 + c )]
               - sums[index( (y1 * w1 + x0) * 3 + c )] + sums[index( (y0 * w1 + x0) * 3 + c )];
    };
    std::vector<double> mean(image.size());
    for (int y = 0; y < height; ++y) {
        const int y0 = std::clamp(y - radius, 0, height);
        const int y1 = std::clamp(y + radius + 1, 0, height);
        for (int x = 0; x < width; ++x) {
            const int x0 = std::clamp(x - radius, 0, width);
            const int x1 = std::clamp(x + radius + 1, 0, width);
            for (int c = 0; c < 3; ++c) {
                const double count = box(counts, x0, x1, y0, y1, c);
                mean[index( (std::ptrdiff_t(y) * width + x) * 3 + c )] = (count > 0.) ? box(integral, x0, x1, y0, y1, c) / count : kNaN;
            }
        }
    }

    return mean;
}

// The tabulated autocorrelation at the lag u (linear between the entries, 0 past the last).
double
tableRho(const std::vector<double>& table,
         double step,
         double u)
{
    const double x = std::fabs(u) / step;
    const double last = double(table.size() - 1);
    if ( !(x <= last) ) {
        return 0.;
    }
    if (x == last) {
        return table.back();
    }
    const std::size_t j = static_cast<std::size_t>(x);
    const double t = x - double(j);

    return table[j] + t * (table[j + 1] - table[j]);
}

Matrix3
mixMatrix(const Model& model,
          double mix)
{
    Matrix3 m{};
    for (int c = 0; c < 3; ++c) {
        for (int k = 0; k < 3; ++k) {
            m[c][k] = (c == k ? 1. - mix : 0.) + mix * model.mixWeights[k];
        }
    }

    return m;
}

// The covariance of the mixed noise at lag 0, M diag(V) M^T, and A_ck = M_ck^2 V_k, for the fields' variances V_k
// (the planes', times the variance factor of a blur).
struct NoiseCov
{
    Matrix3 cov{}, a{};
};

NoiseCov
noiseCov(const Model& model,
         double mix,
         const std::array<double, 3>& variance)
{
    NoiseCov result;
    Matrix3& cov = result.cov;
    Matrix3& a = result.a;
    const Matrix3 m = mixMatrix(model, mix);
    for (int c = 0; c < 3; ++c) {
        for (int d = 0; d < 3; ++d) {
            double sum = 0.;
            for (int k = 0; k < 3; ++k) {
                sum += m[c][k] * variance[k] * m[d][k];
            }
            cov[c][d] = sum;
        }
        for (int k = 0; k < 3; ++k) {
            a[c][k] = m[c][k] * m[c][k] * variance[k];
        }
    }

    return result;
}

// The squared misfit of the model's lag-0 correlations between the channels against the measured ones, over the
// pairs of channels c < d where paired[c][d] holds.
double
corrMisfit(const Model& model,
           double mix,
           const std::array<double, 3>& variance,
           const Matrix3& measured,
           const std::array<std::array<bool, 3>, 3>& paired)
{
    const Matrix3 cov = noiseCov(model, mix, variance).cov;
    double sum = 0.;
    for (int c = 0; c < 3; ++c) {
        for (int d = c + 1; d < 3; ++d) {
            if (paired[c][d]) {
                const double e = cov[c][d] / std::sqrt(cov[c][c] * cov[d][d]) - measured[c][d];
                sum += e * e;
            }
        }
    }

    return sum;
}

// The inverse of a 3x3 matrix, by its adjugate. Throws SampleError if it is singular: only the un-mixing inverts, and
// its matrix is singular only where a field's variance is 0, or for mix weights other than Rec. 709's (with which it
// is regular over the mixes [-1, kMixMax]).
Matrix3
inverse(const Matrix3& a)
{
    Matrix3 adj{};
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            const int r0 = (j + 1) % 3;
            const int r1 = (j + 2) % 3;
            const int c0 = (i + 1) % 3;
            const int c1 = (i + 2) % 3;
            adj[i][j] = a[r0][c0] * a[r1][c1] - a[r0][c1] * a[r1][c0];
        }
    }
    const double det = a[0][0] * adj[0][0] + a[0][1] * adj[1][0] + a[0][2] * adj[2][0];
    if ( !(std::fabs(det) > 0.) ) {
        throw SampleError("the grain of the three channels could not be told apart: analyze another sample");
    }
    for (auto& row : adj) {
        for (double& v : row) {
            v /= det;
        }
    }

    return adj;
}

// The abscissa of the vertex of the parabola through (x[i], e[i]), within [x[0], x[2]]; x[1] if it has none.
double
parabolaVertex(const double (&x)[3],
               const double (&e)[3])
{
    const double den = (x[0] - x[1]) * (x[0] - x[2]) * (x[1] - x[2]);
    const double a = x[2] * (e[1] - e[0]) + x[1] * (e[0] - e[2]) + x[0] * (e[2] - e[1]);
    if (den == 0. || !(a / den > 0.)) {
        return x[1];
    }
    const double b = x[2] * x[2] * (e[0] - e[1]) + x[1] * x[1] * (e[2] - e[0]) + x[0] * x[0] * (e[1] - e[2]);

    return std::min(std::max(-b / (2. * a), x[0]), x[2]);
}

// The candidate start + i (stop - start) / (count - 1) of least misfit, refined by the parabola through its
// neighbours.
template <class Misfit>
double
lookup(double start,
       double stop,
       int count,
       Misfit misfit)
{
    auto candidate = [&](int i) {
        return (i == count - 1) ? stop : start + i * ( (stop - start) / (count - 1) );
    };
    std::vector<double> errors(index(count));
    int best = 0;
    for (int i = 0; i < count; ++i) {
        errors[index(i)] = misfit( candidate(i) );
        if (errors[index(i)] < errors[index(best)]) {
            best = i;
        }
    }
    if (best == 0 || best == count - 1) {
        return candidate(best);
    }
    const double x[3] = { candidate(best - 1), candidate(best), candidate(best + 1) };
    const double e[3] = { errors[index(best - 1)], errors[index(best)], errors[index(best + 1)] };

    return parabolaVertex(x, e);
}

// The size limit and the smallest candidate of a field's lookup, in pixels per noise unit: 1 over the first zero of
// its autocorrelation (linearly interpolated), the size whose one-pixel lag falls on it, and 1 over the lag of the
// minimum of the negative lobe that follows that zero (up to where the autocorrelation is positive again, not into
// the estimation noise of the tail). Between them the lag-1 correlation is negative, and finer sizes give its values
// again: the lookup keeps to the sizes above the second. Without a zero, 1 over the table's last lag for both.
struct SizeLimits
{
    double limit, lowest;
};

SizeLimits
sizeLimits(const std::vector<double>& table,
           double step)
{
    std::size_t j = 0;
    while (j < table.size() && table[j] > 0.) {
        ++j;
    }
    if ( j == table.size() ) {
        const double end = 1. / ( double(table.size() - 1) * step );

        return { end, end };
    }
    const double u0 = ( double(j - 1) + table[j - 1] / (table[j - 1] - table[j]) ) * step;
    std::size_t end = j;
    while (end < table.size() && table[end] <= 0.) {
        ++end;
    }
    const std::size_t jMin = index( std::min_element(table.begin() + std::ptrdiff_t(j), table.begin() + std::ptrdiff_t(end)) - table.begin() );

    return { 1. / u0, 1. / (double(jMin) * step) };
}

// The pixel-weighted mean of f(level) over the levels where use(level) holds, 0 without such a level.
template <class Use, class F>
double
pooledWhere(const SampleStats& stats,
            Use use,
            F f)
{
    double sum = 0.;
    double weight = 0.;
    for (const LevelStats& s : stats.levels) {
        if ( use(s) ) {
            sum += double(s.pixelCount) * f(s);
            weight += double(s.pixelCount);
        }
    }

    return (weight > 0.) ? sum / weight : 0.;
}

// The pixel-weighted mean of f(level) over the levels.
template <class F>
double
pooled(const SampleStats& stats,
       F f)
{
    return pooledWhere(stats, [](const LevelStats&) { return true; }, f);
}

// The first 3 channels of an image of nComponents floats per pixel, rows rowFloats apart, as width x height x 3
// doubles.
std::vector<double>
readRGB(const float* image,
        int width,
        int height,
        std::ptrdiff_t rowFloats,
        int nComponents)
{
    std::vector<double> rgb(index(std::ptrdiff_t(width) * height * 3));
    for (int y = 0; y < height; ++y) {
        const float* row = image + y * rowFloats;
        for (int x = 0; x < width; ++x) {
            for (int c = 0; c < 3; ++c) {
                rgb[index( (std::ptrdiff_t(y) * width + x) * 3 + c )] = row[std::ptrdiff_t(x) * nComponents + c];
            }
        }
    }

    return rgb;
}

// One frame of a sample, read: per pixel (y, x) and channel, the grain (the frame minus its level) and the level (its
// source, or its box mean), and per pixel whether it is measured (all its channels and levels finite, and above
// options.minimum). A frame without an image (nullptr, or no source where the sample has sources) has no pixels.
struct FrameRead
{
    std::vector<double> grain;
    std::vector<double> levels;
    std::vector<char> valid;
};

FrameRead
readFrame(const float* frame,
          const float* source,
          bool withSource,
          int width,
          int height,
          std::ptrdiff_t rowFloats,
          int nComponents,
          const MeasureOptions& options)
{
    FrameRead read;
    if ( !frame || (withSource && !source) ) {
        return read;
    }
    const std::ptrdiff_t plane = std::ptrdiff_t(width) * height;
    std::vector<double> values = readRGB(frame, width, height, rowFloats, nComponents);
    read.levels = withSource ? readRGB(source, width, height, rowFloats, nComponents) : boxMean(values, width, height, options.localMeanRadius);
    read.valid.resize( index(plane) );
    for (std::ptrdiff_t p = 0; p < plane; ++p) {
        bool ok = true;
        for (int c = 0; c < 3; ++c) {
            const std::size_t i = index(p * 3 + c);
            const double value = values[i];
            const double clean = read.levels[i];
            values[i] = value - clean; // (the grain, in place)
            ok = ok && std::isfinite(value) && std::isfinite(clean) && value > options.minimum[c];
        }
        read.valid[index(p)] = ok;
    }
    read.grain = std::move(values);

    return read;
}

// The value that bins pixel p: the mean of its 3 levels.
double
binValue(const std::vector<double>& levels,
         std::size_t p)
{
    return (levels[p * 3] + levels[p * 3 + 1] + levels[p * 3 + 2]) / 3.;
}

// The difference of two means, per channel.
std::array<double, 3>
minus(const std::array<double, 3>& x,
      const std::array<double, 3>& y)
{
    return { { x[0] - y[0], x[1] - y[1], x[2] - y[2] } };
}
} // namespace

MeasureAccumulator::MeasureAccumulator(int width,
                                       int height,
                                       std::ptrdiff_t rowFloats,
                                       int nComponents,
                                       bool withSource,
                                       const MeasureOptions& options)
    : _width(width)
    , _height(height)
    , _rowFloats(rowFloats)
    , _nComponents(nComponents)
    , _withSource(withSource)
    , _options(options)
    , _grid( kLevelCellsPerBin * std::clamp(options.levelBins, 1, kMaxLevelCells / kLevelCellsPerBin) )
{
    if ( width < 2 || height < 2 || nComponents < 3 || std::abs(rowFloats) < std::ptrdiff_t(width) * nComponents ) {
        throw std::invalid_argument("GrainFit::measure: needs at least one frame of 2 x 2 pixels of 3 or more components");
    }
    if (!withSource && options.localMeanRadius <= 0) {
        throw std::invalid_argument("GrainFit::measure: without a source, set localMeanRadius");
    }
    if (options.levelBins < 1) {
        throw std::invalid_argument("GrainFit::measure: levelBins must be at least 1");
    }
    _maxLag = std::min( { (options.maxLag > 0) ? options.maxLag : std::max(1, std::min(width, height) / 4), width - 1, height - 1 } );
    for (int lag : options.frameLags) {
        _frameLagMax = std::max(_frameLagMax, lag);
    }
    const int cells = _grid.cells();
    _cells.resize( index(cells) );
    _lags.resize(2 * index(_maxLag));
    _frameLags.resize( options.frameLags.size() );
    for (std::vector<PairTable>* tables : { &_lags, &_frameLags }) {
        for (PairTable& t : *tables) {
            t.slot.assign(index(cells) * index(cells), 0);
        }
    }
    _recent.resize( index(_frameLagMax) );
}

// Adds from, whose sides are centred on means that are eI and eJ above those of to, to to: for a' = a + eI and
// b' = b + eJ, sum a'b' = sum ab + eJ sum a + eI sum b + pairs eI eJ.
void
MeasureAccumulator::addShifted(PairCell& to,
                               const PairCell& from,
                               const std::array<double, 3>& eI,
                               const std::array<double, 3>& eJ)
{
    to.pairs += from.pairs;
    for (std::size_t c = 0; c < 3; ++c) {
        to.ab[c] += from.ab[c] + eJ[c] * from.a[c] + eI[c] * from.b[c] + from.pairs * eI[c] * eJ[c];
        to.a[c] += from.a[c] + from.pairs * eI[c];
        to.b[c] += from.b[c] + from.pairs * eJ[c];
    }
}

MeasureAccumulator::PairCell&
MeasureAccumulator::pairCell(PairTable& table,
                             int i,
                             int j) const
{
    const std::uint32_t key = std::uint32_t(i) * std::uint32_t( _grid.cells() ) + std::uint32_t(j);
    std::uint16_t& slot = table.slot[key];
    if (slot == 0) {
        table.pairs.emplace_back();
        table.key.push_back(key);
        slot = static_cast<std::uint16_t>( table.pairs.size() ); // (at most cells (cells + 1) / 2 <= 32896)
    }

    return table.pairs[slot - 1u];
}

// Adds a pair of pixels in cells i and j, of grains a and b (3 channels, centred on their cells' references).
void
MeasureAccumulator::addPair(PairTable& table,
                            int i,
                            int j,
                            const double* a,
                            const double* b) const
{
    const bool swapped = j < i; // (selects, not a branch that the cells' random order would mispredict)
    pairCell(table, swapped ? j : i, swapped ? i : j).add(swapped ? b : a, swapped ? a : b);
}

// Merges the moments of the pixels of part (count, mean level and grain, centred sums) into total: Chan, Golub and
// LeVeque's update of the mean and of the sum of squares, with Schubert and Gertz's for the co-moments and Terriberry's
// for the third moment. The references are not changed.
void
MeasureAccumulator::mergeMoments(Cell& total,
                                 const Cell& part)
{
    if (part.count == 0) {
        return;
    }
    const double na = double(total.count);
    const double nb = double(part.count);
    const double n = na + nb;
    std::array<double, 3> delta{};
    for (std::size_t c = 0; c < 3; ++c) {
        delta[c] = part.mean[c] - total.mean[c];
    }
    for (std::size_t c = 0; c < 3; ++c) {
        total.m3[c] += part.m3[c] + delta[c] * delta[c] * delta[c] * na * nb * (na - nb) / (n * n) +
                       3. * delta[c] * (na * part.m2[c][c] - nb * total.m2[c][c]) / n;
    }
    for (std::size_t c = 0; c < 3; ++c) {
        for (std::size_t d = 0; d < 3; ++d) {
            total.m2[c][d] += part.m2[c][d] + delta[c] * delta[d] * na * nb / n;
        }
        total.mean[c] = (na * total.mean[c] + nb * part.mean[c]) / n;
        total.level[c] = (na * total.level[c] + nb * part.level[c]) / n;
    }
    total.count += part.count;
}

// Moves the cells and the pair cells from the grid before to the current one: the cells that fall into one merge, and
// their pair sums move to the merged cell's mean, its new reference.
void
MeasureAccumulator::regrid(const LevelGrid& before)
{
    const int cells = _grid.cells();
    std::vector<int> to( index(cells), -1 );
    std::vector<Cell> merged( index(cells) );
    for (int i = 0; i < cells; ++i) {
        if (_cells[index(i)].count > 0) {
            to[index(i)] = _grid.map(before, i);
            mergeMoments(merged[index(to[index(i)])], _cells[index(i)]);
        }
    }
    for (Cell& c : merged) {
        c.ref = c.mean;
    }
    for (std::vector<PairTable>* tables : { &_lags, &_frameLags }) {
        for (PairTable& table : *tables) {
            PairTable moved;
            moved.slot.assign(table.slot.size(), 0);
            for (std::size_t k = 0; k < table.pairs.size(); ++k) {
                const int i = int(table.key[k] / std::uint32_t(cells));
                const int j = int(table.key[k] % std::uint32_t(cells));
                const int ni = to[index(i)];
                const int nj = to[index(j)]; // (map() keeps the order: ni <= nj)
                addShifted( pairCell(moved, ni, nj), table.pairs[k], minus(_cells[index(i)].ref, merged[index(ni)].ref),
                            minus(_cells[index(j)].ref, merged[index(nj)].ref) );
            }
            table = std::move(moved);
        }
    }
    _cells = std::move(merged);
}

// Merges this frame's moments of each cell, centred on the cell's mean in this frame, into the cells' (a new cell's
// reference: its mean in this frame).
void
MeasureAccumulator::addMoments(const std::vector<int>& cell,
                               const std::vector<double>& grain,
                               const std::vector<double>& levels)
{
    const std::size_t plane = cell.size();
    std::vector<Cell> sums( _cells.size() );
    for (std::size_t p = 0; p < plane; ++p) {
        if (cell[p] >= 0) {
            Cell& s = sums[index(cell[p])];
            ++s.count;
            for (std::size_t c = 0; c < 3; ++c) {
                s.level[c] += levels[p * 3 + c];
                s.mean[c] += grain[p * 3 + c];
            }
        }
    }
    for (Cell& s : sums) {
        if (s.count > 0) {
            for (std::size_t c = 0; c < 3; ++c) {
                s.level[c] /= double(s.count);
                s.mean[c] /= double(s.count);
            }
        }
    }
    for (std::size_t p = 0; p < plane; ++p) {
        if (cell[p] < 0) {
            continue;
        }
        Cell& s = sums[index(cell[p])];
        double g[3];
        for (std::size_t c = 0; c < 3; ++c) {
            g[c] = grain[p * 3 + c] - s.mean[c];
        }
        for (std::size_t c = 0; c < 3; ++c) {
            s.m3[c] += g[c] * g[c] * g[c];
            for (std::size_t d = 0; d < 3; ++d) {
                s.m2[c][d] += g[c] * g[d];
            }
        }
    }
    for (std::size_t i = 0; i < sums.size(); ++i) {
        if (sums[i].count > 0) {
            if (_cells[i].count == 0) {
                _cells[i].ref = sums[i].mean;
            }
            mergeMoments(_cells[i], sums[i]);
        }
    }
}

// The pairs of pair table table (a lag along x, then along y), both pixels measured, their grains centred on their
// cells' references. The pairs of a row are summed in a run while they stay in the same pair of cells, as they often
// do, and each run is added to its pair cell, so that the sums of successive pairs don't wait on each other through
// memory.
void
MeasureAccumulator::addLagPairs(std::size_t table,
                                const std::vector<int>& cell,
                                const std::vector<double>& centred)
{
    const bool alongY = table >= index(_maxLag);
    const int d = int( alongY ? table - index(_maxLag) : table ) + 1;
    const std::size_t step = alongY ? index(_width) : 1;
    PairTable& pairs = _lags[table];
    for (int y = 0; y < _height - (alongY ? d : 0); ++y) {
        PairCell run;
        int runI = -1;
        int runJ = -1;
        const auto flush = [&]() {
            if (runI >= 0) {
                pairCell(pairs, runI, runJ).add(run);
            }
        };
        const std::size_t row = index(std::ptrdiff_t(y) * _width);
        for (int x = 0; x < _width - (alongY ? 0 : d); ++x) {
            const std::size_t p = row + index(x);
            const std::size_t q = p + index(d) * step;
            const int cp = cell[p];
            const int cq = cell[q];
            if ( (cp | cq) < 0 ) {
                continue;
            }
            // (selects, not a branch that the cells' random order would mispredict)
            const bool swapped = cq < cp;
            const int i = swapped ? cq : cp;
            const int j = swapped ? cp : cq;
            const double* a = &centred[(swapped ? q : p) * 3];
            const double* b = &centred[(swapped ? p : q) * 3];
            if (i != runI || j != runJ) {
                flush();
                run = PairCell();
                runI = i;
                runJ = j;
            }
            run.add(a, b);
        }
        flush();
    }
}

// The pairs of the same pixel in the frame options.frameLags[k] frames before and in this one, both measured, centred
// on the cells' references (the frames before keep their level values, which the current grid bins).
void
MeasureAccumulator::addFrameLagPairs(std::size_t k,
                                     std::size_t frameIndex,
                                     const std::vector<int>& cell,
                                     const std::vector<double>& centred)
{
    const int lag = _options.frameLags[k];
    if ( lag <= 0 || frameIndex < index(lag) ) {
        return;
    }
    const Recent& before = _recent[(frameIndex - index(lag)) % _recent.size()];
    if ( before.value.empty() ) {
        return;
    }
    for (std::size_t p = 0; p < cell.size(); ++p) {
        if ( cell[p] >= 0 && !std::isnan(before.value[p]) ) {
            const int cb = _grid.cell(before.value[p]);
            const std::array<double, 3>& ref = _cells[index(cb)].ref;
            const double b[3] = { before.grain[p * 3] - ref[0], before.grain[p * 3 + 1] - ref[1],
                                  before.grain[p * 3 + 2] - ref[2] };
            addPair(_frameLags[k], cb, cell[p], b, &centred[p * 3]);
        }
    }
}

void
MeasureAccumulator::addFrame(const float* frame,
                             const float* source)
{
    const std::size_t frameIndex = _frames++;
    FrameRead read = readFrame(frame, source, _withSource, _width, _height, _rowFloats, _nComponents, _options);
    const std::size_t plane = read.valid.size();
    Recent current;
    current.value.assign(plane, kNaN);
    double lo = kInfinity;
    double hi = -kInfinity;
    for (std::size_t p = 0; p < plane; ++p) {
        if (read.valid[p]) {
            current.value[p] = binValue(read.levels, p);
            lo = std::min(lo, current.value[p]);
            hi = std::max(hi, current.value[p]);
        }
    }
    if (lo <= hi) {
        const LevelGrid before = _grid;
        if ( _grid.include(lo, hi) && !before.empty() ) {
            regrid(before);
        }
        std::vector<int> cell(plane, -1);
        for (std::size_t p = 0; p < plane; ++p) {
            if (read.valid[p]) {
                cell[p] = _grid.cell(current.value[p]);
            }
        }
        addMoments(cell, read.grain, read.levels);
        // the grain centred on its cell's reference, for the pairs
        std::vector<double> centred(plane * 3, 0.);
        for (std::size_t p = 0; p < plane; ++p) {
            if (cell[p] >= 0) {
                const std::array<double, 3>& ref = _cells[index(cell[p])].ref;
                for (std::size_t c = 0; c < 3; ++c) {
                    centred[p * 3 + c] = read.grain[p * 3 + c] - ref[c];
                }
            }
        }
        // one task per pair table, each written by its task alone
        const std::size_t lagTables = _lags.size();
        const auto task = [&](int t) {
            const std::size_t k = index(t);
            if (k < lagTables) {
                addLagPairs(k, cell, centred);
            } else {
                addFrameLagPairs(k - lagTables, frameIndex, cell, centred);
            }
        };
        const int tasks = int( lagTables + _frameLags.size() );
        if (_runTasks) {
            _runTasks(tasks, task);
        } else {
            for (int t = 0; t < tasks; ++t) {
                task(t);
            }
        }
        current.grain = std::move(read.grain);
    } else {
        current = Recent(); // (no pixels)
    }
    if (_frameLagMax > 0) {
        _recent[frameIndex % _recent.size()] = std::move(current);
    }
}

SampleStats
MeasureAccumulator::stats() const
{
    SampleStats stats;
    if ( _grid.empty() ) {
        return stats;
    }
    const int cells = _grid.cells();
    const int nBins = _options.levelBins;
    const std::vector<int> bin = _grid.bins(nBins);
    std::vector<Cell> bins( index(nBins) );
    for (int i = 0; i < cells; ++i) {
        mergeMoments(bins[index(bin[index(i)])], _cells[index(i)]);
    }
    // each bin's pair sums, centred on the bin's mean
    const auto binPairs = [&](const PairTable& table, std::vector<PairCell>& out) {
        out.assign( index(nBins), PairCell() );
        for (std::size_t k = 0; k < table.pairs.size(); ++k) {
            const int i = int(table.key[k] / std::uint32_t(cells));
            const int j = int(table.key[k] % std::uint32_t(cells));
            const int b = bin[index(i)];
            if (bin[index(j)] == b) {
                addShifted( out[index(b)], table.pairs[k], minus(_cells[index(i)].ref, bins[index(b)].mean),
                            minus(_cells[index(j)].ref, bins[index(b)].mean) );
            }
        }
    };
    std::vector<std::vector<PairCell> > lagPairs( _lags.size() );
    for (std::size_t k = 0; k < _lags.size(); ++k) {
        binPairs(_lags[k], lagPairs[k]);
    }
    std::vector<std::vector<PairCell> > framePairs( _frameLags.size() );
    for (std::size_t k = 0; k < _frameLags.size(); ++k) {
        binPairs(_frameLags[k], framePairs[k]);
    }
    const std::size_t lags = index(_maxLag);
    for (int b = 0; b < nBins; ++b) {
        const Cell& sum = bins[index(b)];
        if (sum.count < kMinBinPixels) {
            continue;
        }
        stats.levels.emplace_back();
        LevelStats& s = stats.levels.back();
        const double n = double(sum.count);
        s.level = sum.level;
        s.pixelCount = sum.count;
        for (std::size_t c = 0; c < 3; ++c) {
            s.sigma[c] = std::sqrt(sum.m2[c][c] / n);
        }
        for (std::size_t c = 0; c < 3; ++c) {
            const double safe = (s.sigma[c] > 0.) ? s.sigma[c] : 1.;
            s.skew[c] = sum.m3[c] / n / (safe * safe * safe);
            for (std::size_t d = 0; d < 3; ++d) {
                const double safeD = (s.sigma[d] > 0.) ? s.sigma[d] : 1.;
                s.corr[c][d] = sum.m2[c][d] / n / (safe * safeD);
            }
            s.acovX[c].assign(lags, 0.);
            s.acovY[c].assign(lags, 0.);
            for (std::size_t d = 0; d < lags; ++d) {
                const PairCell& x = lagPairs[d][index(b)];
                const PairCell& y = lagPairs[lags + d][index(b)];
                s.acovX[c][d] = x.ab[c] / std::max(x.pairs, 1.);
                s.acovY[c][d] = y.ab[c] / std::max(y.pairs, 1.);
            }
            s.frameCorr[c].assign(_options.frameLags.size(), kNaN);
            for (std::size_t k = 0; k < _options.frameLags.size(); ++k) {
                const PairCell& f = framePairs[k][index(b)];
                if (f.pairs > 0.) {
                    s.frameCorr[c][k] = f.ab[c] / f.pairs / (safe * safe);
                }
            }
        }
    }

    return stats;
}

SampleStats
measure(const float* const* frames,
        int frameCount,
        const float* const* sources,
        int width,
        int height,
        std::ptrdiff_t rowFloats,
        int nComponents,
        const MeasureOptions& options)
{
    if (!frames || frameCount < 1) {
        throw std::invalid_argument("GrainFit::measure: needs at least one frame of 2 x 2 pixels of 3 or more components");
    }
    MeasureAccumulator accumulator(width, height, rowFloats, nComponents, sources != nullptr, options);
    for (int f = 0; f < frameCount; ++f) {
        accumulator.addFrame( frames[f], sources ? sources[f] : nullptr );
    }

    return accumulator.stats();
}

LevelGrid::LevelGrid(int cells)
    : _cells(cells)
{
    if (cells < 2 || cells % 2 != 0) {
        throw std::invalid_argument("GrainFit::LevelGrid: needs an even number of cells, at least 2");
    }
}

double
LevelGrid::span(int exponent) const
{
    return std::floor( std::ldexp(_hi, -exponent) ) - std::floor( std::ldexp(_lo, -exponent) );
}

bool
LevelGrid::include(double lo,
                   double hi)
{
    if ( !(std::isfinite(lo) && std::isfinite(hi) && lo <= hi) ) {
        throw std::invalid_argument("GrainFit::LevelGrid::include: needs finite values, lo <= hi");
    }
    const bool first = empty();
    if (!first && lo >= _lo && hi <= _hi) {
        return false;
    }
    _lo = first ? lo : std::min(_lo, lo);
    _hi = first ? hi : std::max(_hi, hi);
    const int exponent = _exponent;
    const std::int64_t origin = _origin;
    if (first) {
        // the finest width at which the range can fit, at least 2^-40 times the values' magnitude (a range of one
        // value gets cells that a later, wider range coarsens): at 2^ilogb(range / cells), range / width >= cells, so
        // the range spans at least cells cells
        const int finest = std::ilogb( std::max( { std::fabs(_lo), std::fabs(_hi), 1. } ) ) - 40;
        const double range = _hi - _lo;
        _exponent = (range > 0.) ? std::max(finest, std::ilogb(range / _cells) + 1) : finest;
    }
    while ( span(_exponent) >= double(_cells) ) {
        ++_exponent;
    }
    _origin = static_cast<std::int64_t>( std::floor( std::ldexp(_lo, -_exponent) ) );

    return first || _exponent != exponent || _origin != origin;
}

int
LevelGrid::cell(double v) const
{
    return static_cast<int>( static_cast<std::int64_t>( std::floor( std::ldexp(v, -_exponent) ) ) - _origin );
}

int
LevelGrid::map(const LevelGrid& before,
               int i) const
{
    const double m = double(before._origin + i);

    return static_cast<int>( static_cast<std::int64_t>( std::floor( std::ldexp(m, before._exponent - _exponent) ) ) - _origin );
}

double
LevelGrid::width() const
{
    return std::ldexp(1., _exponent);
}

std::vector<int>
LevelGrid::bins(int bins) const
{
    std::vector<int> bin(index(_cells), 0);
    if ( empty() || bins <= 1 || _hi - _lo <= 1e-12 * std::max( 1., std::fabs(_hi) ) ) {
        return bin;
    }
    // the edges lo + k (hi - lo) / bins, k = 1..bins - 1, at their nearest cell boundary
    std::vector<double> edge( index(bins - 1) );
    for (int k = 1; k < bins; ++k) {
        edge[index(k - 1)] = std::round( std::ldexp(_lo + k * (_hi - _lo) / bins, -_exponent) );
    }
    for (int i = 0; i < _cells; ++i) {
        const double m = double(_origin + i);
        bin[index(i)] = int( std::upper_bound(edge.begin(), edge.end(), m) - edge.begin() );
    }

    return bin;
}

PlaneStats
planeStatsOfGrid(std::vector<double> grid,
                 int samples,
                 double step)
{
    if ( samples < 2 || grid.size() != index(samples) * index(samples) || !(step > 0.) ) {
        throw std::invalid_argument("GrainFit::planeStatsOfGrid: needs a samples x samples grid and a step > 0");
    }
    const double count = double( grid.size() );
    double mean = 0.;
    for (double v : grid) {
        mean += v;
    }
    mean /= count;
    double variance = 0.;
    for (double& v : grid) {
        v -= mean;
        variance += v * v;
    }
    variance /= count;
    if ( !(std::isfinite(variance) && variance > 0.) ) {
        throw std::invalid_argument("GrainFit::planeStatsOfGrid: the noise is constant or not finite");
    }
    PlaneStats stats;
    stats.variance = variance;
    stats.step = step;
    const int half = std::min(static_cast<int>(kPlaneMaxLag / step), samples - 1);
    stats.half = half;
    // the sums of the products at every lag, by the transform of the grid padded with half zeros (so that the
    // lags up to half don't wrap), its squared magnitude, and the inverse transform
    const std::size_t n = index(samples);
    const std::size_t m = n + index(half);
    std::vector<double> padded(m * m, 0.);
    for (std::size_t y = 0; y < n; ++y) {
        std::copy_n(&grid[y * n], n, &padded[y * m]);
    }
    grid = std::vector<double>();
    const std::size_t mc = m / 2 + 1;
    std::vector<std::complex<double>> spectrum(m * mc);
    const pocketfft::shape_t shape = { m, m };
    const pocketfft::stride_t realStride = { std::ptrdiff_t(m * sizeof(double)), std::ptrdiff_t( sizeof(double) ) };
    const pocketfft::stride_t complexStride = { std::ptrdiff_t( mc * sizeof(std::complex<double>) ), std::ptrdiff_t( sizeof(std::complex<double>) ) };
    const pocketfft::shape_t axes = { 0, 1 };
    pocketfft::r2c(shape, realStride, complexStride, axes, pocketfft::FORWARD, padded.data(), spectrum.data(), 1.);
    for (std::complex<double>& c : spectrum) {
        c = std::norm(c);
    }
    pocketfft::c2r(shape, complexStride, realStride, axes, pocketfft::BACKWARD, spectrum.data(), padded.data(), 1. / double(m * m));
    const std::size_t side = 2 * index(half) + 1;
    stats.rho.assign(side * side, 0.);
    for (int jy = -half; jy <= half; ++jy) {
        const std::size_t row = index( (jy + std::ptrdiff_t(m)) % std::ptrdiff_t(m) );
        for (int jx = -half; jx <= half; ++jx) {
            const std::size_t column = index( (jx + std::ptrdiff_t(m)) % std::ptrdiff_t(m) );
            const double pairs = double( n - index( std::abs(jx) ) ) * double( n - index( std::abs(jy) ) );
            stats.rho[index(jy + half) * side + index(jx + half)] = padded[row * m + column] / pairs / variance;
        }
    }
    stats.rhoX.assign(stats.rho.begin() + std::ptrdiff_t(index(half) * side + index(half)), stats.rho.begin() + std::ptrdiff_t( (index(half) + 1) * side ));
    stats.rhoY.resize(index(half) + 1);
    for (int j = 0; j <= half; ++j) {
        stats.rhoY[index(j)] = stats.rho[index(j + half) * side + index(half)];
    }

    return stats;
}

namespace {
// The steps of fit(), in its order (doc/film-grain.md, section 8.3).

// Whether channel c of a level has grain: a sigma above kMinGrainSigma times max(1, |level|), not float rounding.
bool
hasGrain(const LevelStats& s,
         int c)
{
    return s.sigma[c] > kMinGrainSigma * std::max( 1., std::fabs(s.level[c]) );
}

// 1. The mix: the lookup of the model's lag-0 correlations between the channels on the measured ones, pooled over the
// levels where both channels have grain, for the fields' variances. A pair of channels without a level where both have
// grain is left out; without such a pair (grain in one channel only), the mix can't be identified: nullopt.
std::optional<double>
fitMix(const SampleStats& stats,
       const Model& model,
       const std::array<double, 3>& variance)
{
    Matrix3 measured{};
    std::array<std::array<bool, 3>, 3> paired{};
    bool anyPair = false;
    for (int c = 0; c < 3; ++c) {
        for (int d = c + 1; d < 3; ++d) {
            auto both = [&](const LevelStats& s) { return hasGrain(s, c) && hasGrain(s, d); };
            paired[c][d] = std::any_of(stats.levels.begin(), stats.levels.end(), both);
            anyPair = anyPair || paired[c][d];
            measured[c][d] = pooledWhere(stats, both, [&](const LevelStats& s) { return s.corr[c][d]; });
        }
    }
    if (!anyPair) {
        return std::nullopt;
    }

    return lookup(-1., kMixMax, kMixCandidates + 1, [&](double mix) { return corrMisfit(model, mix, variance, measured, paired); });
}

// The channels' normalised autocorrelations along both axes, acov / sigma^2, pooled over the levels where the channel
// has grain (0 for a channel without grain). Every such level weighs by its pixels, as the estimation noise of a
// normalised autocorrelation doesn't depend on the amplitude: weighing by sum n sigma^2 instead lets the brightest
// level dominate, and the sizes on strips of 64 pixels come out 1.7 times as far off.
struct ChannelRho
{
    std::array<std::array<std::vector<double>, 3>, 2> rho; // [axis][channel][lag - 1]
};

ChannelRho
channelRho(const SampleStats& stats,
           std::size_t maxLag)
{
    ChannelRho result;
    for (int c = 0; c < 3; ++c) {
        for (int axis = 0; axis < 2; ++axis) {
            std::vector<double>& rho = result.rho[axis][c];
            rho.assign(maxLag, 0.);
            for (std::size_t d = 0; d < maxLag; ++d) {
                rho[d] = pooledWhere(stats, [&](const LevelStats& s) { return hasGrain(s, c); },
                                     [&](const LevelStats& s) { return ( (axis == 0) ? s.acovX : s.acovY )[c][d] / (s.sigma[c] * s.sigma[c]); });
            }
        }
    }

    return result;
}

// The fields' autocorrelations, [axis][field][lag - 1].
using Fields = std::array<std::array<std::vector<double>, 3>, 2>;

// The un-mixing matrix: A, with the row of each channel without grain replaced by that of the identity, inverted. Such
// a channel measures nothing, so its equation is that its field's autocorrelation is the assumed one (see unmix()).
Matrix3
unmixing(const NoiseCov& noise,
         const std::array<bool, 3>& noGrain)
{
    Matrix3 a = noise.a;
    for (int k = 0; k < 3; ++k) {
        if (noGrain[k]) {
            a[k] = {};
            a[k][k] = 1.;
        }
    }

    return inverse(a);
}

// 2 and 3. The amplitudes a_c^2 = sigma^2 / Var(n_c) and the un-mixing: the fields' autocorrelations
// A^-1 (Var(n_c) rho_c), where A and the right side have, for each channel without grain, the equation that its
// field's autocorrelation is assumed[axis][field] (a channel without grain can't tell its own field's, which still
// enters the others' through the mix).
Fields
unmix(const ChannelRho& channels,
      const NoiseCov& noise,
      const std::array<bool, 3>& noGrain,
      const Fields& assumed)
{
    const Matrix3 aInv = unmixing(noise, noGrain);
    Fields fields;
    for (int axis = 0; axis < 2; ++axis) {
        const std::size_t maxLag = channels.rho[axis][0].size();
        for (int k = 0; k < 3; ++k) {
            fields[axis][k].assign(maxLag, 0.);
            for (std::size_t d = 0; d < maxLag; ++d) {
                for (int c = 0; c < 3; ++c) {
                    fields[axis][k][d] += noGrain[c] ? aInv[k][c] * assumed[axis][c][d]
                                          : aInv[k][c] * noise.cov[c][c] * channels.rho[axis][c][d];
                }
            }
        }
    }

    return fields;
}

// 4. The size of a field along one axis, in sample pixels per noise unit: the lookup of its tabulated
// autocorrelation on the measured one, on the branch of its first lobe; the limit if it is below it.
double
fitLength(const PlaneStats& plane,
          const std::vector<double>& table,
          const std::vector<double>& measured,
          double zeroBound,
          bool& belowLimit)
{
    const SizeLimits limits = sizeLimits(table, plane.step);
    auto misfit = [&](double logLength) {
        const double length = std::exp(logLength);
        double sum = 0.;
        for (std::size_t d = 0; d < measured.size(); ++d) {
            const double e = tableRho(table, plane.step, double(d + 1) / length) - measured[d];
            sum += e * e;
        }

        return sum;
    };
    const double length = std::exp( lookup(std::log( std::max(limits.lowest, kSizeMin) ), std::log(kSizeMax), kSizeCandidates, misfit) );
    if ( measured.empty() || measured[0] <= zeroBound || length < limits.limit ) {
        belowLimit = true;

        return limits.limit;
    }

    return length;
}

// The blur: the autocorrelation of the sampled Gaussian kernel of standard deviation sigma pixels (radius
// ceil(4 sigma), normalised), K2 = K * K, at the lags -r .. r (the delta at sigma = 0).
std::vector<double>
blurKernel2(double sigma)
{
    if ( !(sigma > 0.) ) {
        return { 1. };
    }
    const int radius = static_cast<int>( std::ceil(4. * sigma) );
    std::vector<double> k( index(2 * radius + 1) );
    double sum = 0.;
    for (int i = -radius; i <= radius; ++i) {
        k[index(i + radius)] = std::exp( -double(i * i) / (2. * sigma * sigma) );
        sum += k[index(i + radius)];
    }
    for (double& v : k) {
        v /= sum;
    }
    std::vector<double> k2(2 * k.size() - 1, 0.);
    for (std::size_t i = 0; i < k.size(); ++i) {
        for (std::size_t j = 0; j < k.size(); ++j) {
            k2[i + k.size() - 1 - j] += k[i] * k[j];
        }
    }

    return k2;
}

// The plane's 2-D autocorrelation at the lag (ux, uy) in noise units: bilinear between the entries, 0 outside.
double
tableRho2(const PlaneStats& plane,
          double ux,
          double uy)
{
    const double x = ux / plane.step + plane.half;
    const double y = uy / plane.step + plane.half;
    const double last = 2. * plane.half;
    if ( !(x >= 0. && x <= last && y >= 0. && y <= last) ) {
        return 0.;
    }
    const std::size_t side = index(2 * plane.half + 1);
    const std::size_t i = std::min( static_cast<std::size_t>(x), side - 2 );
    const std::size_t j = std::min( static_cast<std::size_t>(y), side - 2 );
    const double tx = x - double(i);
    const double ty = y - double(j);
    const double* row = &plane.rho[j * side + i];

    return (1. - ty) * ( (1. - tx) * row[0] + tx * row[1] ) + ty * ( (1. - tx) * row[side] + tx * row[side + 1] );
}

// The plane's autocorrelation on the pixel lags (e, f), e = 0 .. lags + radius along the axis, f = -radius ..
// radius across it, of a field of the lengths along and across (sample pixels per noise unit; along = 0: white
// noise, the delta), [(f + radius) * (lags + radius + 1) + e].
struct LagGrid
{
    int lags = 0;
    int radius = 0;
    std::vector<double> rho;
};

LagGrid
lagGrid(const PlaneStats& plane,
        int axis,
        double along,
        double across,
        int lags,
        int radius)
{
    LagGrid grid{ lags, radius, std::vector<double>( index(2 * radius + 1) * index(lags + radius + 1), 0. ) };
    const std::size_t width = index(lags + radius + 1);
    for (int f = -radius; f <= radius; ++f) {
        for (int e = 0; e <= lags + radius; ++e) {
            double& v = grid.rho[index(f + radius) * width + index(e)];
            if (along == 0.) {
                v = (e == 0 && f == 0) ? 1. : 0.;
            } else {
                const double u = e / along;
                const double w = f / across;
                v = (axis == 0) ? tableRho2(plane, u, w) : tableRho2(plane, w, u);
            }
        }
    }

    return grid;
}

// The autocovariance, at the lags 0 .. grid.lags along the axis, of the field of grid blurred by the kernel of k2
// (whose radius is at most grid.radius), in units of the unblurred field's variance: sum_e rho(e) K2(d - e) over the
// 2-D lags e, the blur across first. Its lag 0 is the blur's variance factor r = sum_e rho(e) K2(e).
std::vector<double>
blurredAcov(const LagGrid& grid,
            const std::vector<double>& k2)
{
    const int r = static_cast<int>(k2.size() / 2);
    const std::size_t width = index(grid.lags + grid.radius + 1);
    const std::size_t n = index(grid.lags + r + 1);
    std::vector<double> across(n, 0.); // even in e
    for (int f = -r; f <= r; ++f) {
        const double weight = k2[index(f + r)];
        const double* row = &grid.rho[index(f + grid.radius) * width];
        for (std::size_t e = 0; e < n; ++e) {
            across[e] += weight * row[e];
        }
    }
    // along: K2 is even, so sum_e K2(e) across(d - e) = K2(0) across(d) + sum_{e > 0} K2(e) (across(|d - e|) +
    // across(d + e))
    std::vector<double> acov( index(grid.lags + 1), 0. );
    for (int d = 0; d <= grid.lags; ++d) {
        double sum = k2[index(r)] * across[index(d)];
        for (int e = 1; e <= r; ++e) {
            sum += k2[index(r + e)] * ( across[index( std::abs(d - e) )] + across[index(d + e)] );
        }
        acov[index(d)] = sum;
    }

    return acov;
}

// The normalised autocorrelation of the blurred field at the lags 1 .. grid.lags: blurredAcov() over its lag 0.
std::vector<double>
blurredRho(const LagGrid& grid,
           const std::vector<double>& k2)
{
    std::vector<double> rho = blurredAcov(grid, k2);
    const double zero = rho[0];
    rho.erase( rho.begin() );
    for (double& v : rho) {
        v /= zero;
    }

    return rho;
}

double
squaredMisfit(const std::vector<double>& predicted,
              const std::vector<double>& measured,
              std::size_t lags)
{
    double sum = 0.;
    for (std::size_t d = 0; d < lags; ++d) {
        const double e = predicted[d] - measured[d];
        sum += e * e;
    }

    return sum;
}

// 4b. The blur, one for the three fields (a lens, a scanner or a Blur node blurs every channel alike), and the fields'
// sizes under it. A field's misfit at a blur is that of its blurred autocorrelations along x and y at its best lengths
// among the candidates: white noise along both axes (a length of 0, below the limit), or kBlurLengths lengths from the
// limit to twice the unblurred fit's (a blurred field is finer than its unblurred fit), the same across as along. Each
// field's misfit is over the variance of the estimation noise of a lag correlation: the square of its un-mixing gain
// (sum_c |A^-1_kc| Var(n_c), 1 without a mix) times its correlation area (the separable (1 + 2 sum rho_x^2) (1 + 2 sum
// rho_y^2) of the measured autocorrelations), over the pixels of the levels where its channel has grain. Their sum is
// looked up over the blurs 0, kBlurStep, ... kBlurSigmaMax and refined by a parabola; the evidence is its drop from no
// blur to the best blur of at least kBlurIdentifiable.
constexpr int kBlurLengths = 60;
constexpr int kBlurRefinements = 21;

// A field's input to the blur fit; noise = 0: no grain, left out.
struct BlurField
{
    const PlaneStats* plane = nullptr;
    std::array<const std::vector<double>*, 2> measured{}; // along x and y
    double longest = 0.; // the longest candidate length
    double noise = 0.; // the variance of the estimation noise of a lag correlation
};

// White noise (0), then kBlurLengths lengths, log-spaced from the limit to field.longest: under a blur, the lengths
// between the lowest of the size lookup and the limit alias those above it, and white noise stands for the grain
// below the limit.
std::vector<double>
blurCandidates(const BlurField& field)
{
    const PlaneStats& plane = *field.plane;
    const double lowest = std::max( std::min( sizeLimits(plane.rhoX, plane.step).limit, sizeLimits(plane.rhoY, plane.step).limit ), kSizeMin );
    const double logLow = std::log(lowest);
    const double logHigh = std::log( std::max(field.longest, lowest) );
    std::vector<double> lengths(1, 0.);
    for (int i = 0; i < kBlurLengths; ++i) {
        lengths.push_back( std::exp( logLow + i * (logHigh - logLow) / (kBlurLengths - 1) ) );
    }

    return lengths;
}

// The misfits of a field at each kernel and candidate length, [axis][kernel * lengths.size() + length].
std::array<std::vector<double>, 2>
misfitTable(const BlurField& field,
            const std::vector<double>& lengths,
            const std::vector<std::vector<double>>& kernels,
            int lags)
{
    const int radius = static_cast<int>(kernels.back().size() / 2);
    std::array<std::vector<double>, 2> table;
    for (int axis = 0; axis < 2; ++axis) {
        table[axis].assign(kernels.size() * lengths.size(), 0.);
        for (std::size_t l = 0; l < lengths.size(); ++l) {
            const LagGrid grid = lagGrid(*field.plane, axis, lengths[l], lengths[l], lags, radius);
            for (std::size_t i = 0; i < kernels.size(); ++i) {
                table[axis][i * lengths.size() + l] = squaredMisfit(blurredRho(grid, kernels[i]), *field.measured[axis], index(lags));
            }
        }
    }

    return table;
}

// The misfit at the best lengths of a kernel's row: white noise along both axes, or the best length along each, its
// misfit the vertex of the parabola through it and its neighbours (the candidates are equally spaced in log length),
// so that the spacing of the candidates doesn't count as a misfit that a blur could take up.
struct BestLengths
{
    double misfit = 0.;
    std::array<std::size_t, 2> length{}; // indices among the candidates
};

BestLengths
bestLengths(const std::array<std::vector<double>, 2>& table,
            std::size_t row,
            std::size_t count)
{
    double white = 0.;
    double sized = 0.;
    std::array<std::size_t, 2> l{};
    for (int axis = 0; axis < 2; ++axis) {
        const auto first = table[axis].begin() + std::ptrdiff_t(row * count);
        l[axis] = index( std::min_element( first + 1, first + std::ptrdiff_t(count) ) - first );
        white += first[0];
        double least = first[std::ptrdiff_t(l[axis])];
        if (l[axis] > 1 && l[axis] + 1 < count) {
            const double below = first[std::ptrdiff_t(l[axis] - 1)];
            const double above = first[std::ptrdiff_t(l[axis] + 1)];
            const double curvature = below - 2. * least + above;
            if (curvature > 0.) {
                least = std::max(0., least - (above - below) * (above - below) / (8. * curvature));
            }
        }
        sized += least;
    }

    return (white < sized) ? BestLengths{ white, { 0, 0 } } : BestLengths{ sized, l };
}

// A field's lengths at the blur sigma: its best candidates, each refined among kBlurRefinements between its
// neighbours, the other axis's as the length across (0: white noise).
std::array<double, 2>
blurLengths(const BlurField& field,
            double sigma,
            int lags)
{
    const std::vector<double> lengths = blurCandidates(field);
    const std::vector<double> k2 = blurKernel2(sigma);
    const BestLengths best = bestLengths(misfitTable(field, lengths, { k2 }, lags), 0, lengths.size());
    std::array<double, 2> result{};
    for (int axis = 0; axis < 2; ++axis) {
        const std::size_t l = best.length[axis];
        if (l == 0) {
            continue;
        }
        const double across = lengths[best.length[1 - axis]];
        const double low = std::log( lengths[std::max<std::size_t>(l - 1, 1)] );
        const double high = std::log( lengths[std::min(l + 1, lengths.size() - 1)] );
        const int r = static_cast<int>(k2.size() / 2);
        result[axis] = std::exp( lookup(low, high, kBlurRefinements, [&](double logLength) {
            return squaredMisfit(blurredRho(lagGrid(*field.plane, axis, std::exp(logLength), across, lags, r), k2), *field.measured[axis], index(lags));
        }) );
    }

    return result;
}

struct Blur
{
    double sigma = 0.;
    double evidence = 0.;
    bool atTop = false; // the best blur is the grid's last, kBlurSigmaMax: only a lower bound of the blur
    std::array<std::array<double, 2>, 3> length{}; // each field's best candidates at the grid's best blur
};

Blur
fitBlur(const std::array<BlurField, 3>& fields,
        int lags)
{
    const int sigmas = static_cast<int>( std::lround(kBlurSigmaMax / kBlurStep) ) + 1;
    std::vector<std::vector<double>> kernels( index(sigmas) );
    for (int i = 0; i < sigmas; ++i) {
        kernels[index(i)] = blurKernel2(i * kBlurStep);
    }
    std::vector<double> total(index(sigmas), 0.);
    std::array<std::vector<double>, 3> lengths;
    std::array<std::vector<BestLengths>, 3> best;
    for (std::size_t k = 0; k < 3; ++k) {
        if ( !(fields[k].noise > 0.) ) {
            continue;
        }
        lengths[k] = blurCandidates(fields[k]);
        const std::array<std::vector<double>, 2> table = misfitTable(fields[k], lengths[k], kernels, lags);
        for (std::size_t i = 0; i < index(sigmas); ++i) {
            best[k].push_back( bestLengths(table, i, lengths[k].size()) );
            total[i] += best[k].back().misfit / fields[k].noise;
        }
    }
    const int i = static_cast<int>( std::min_element( total.begin(), total.end() ) - total.begin() );
    Blur result;
    result.sigma = i * kBlurStep;
    const int identifiable = static_cast<int>( std::ceil(kBlurIdentifiable / kBlurStep - 1e-9) );
    result.evidence = total[0] - *std::min_element(total.begin() + identifiable, total.end());
    result.atTop = (i == sigmas - 1);
    if (i > 0 && i < sigmas - 1) {
        const double x[3] = { (i - 1) * kBlurStep, i * kBlurStep, (i + 1) * kBlurStep };
        const double e[3] = { total[index(i - 1)], total[index(i)], total[index(i + 1)] };
        result.sigma = parabolaVertex(x, e);
    }
    for (std::size_t k = 0; k < 3; ++k) {
        if ( !best[k].empty() ) {
            for (int axis = 0; axis < 2; ++axis) {
                result.length[k][axis] = lengths[k][best[k][index(i)].length[axis]];
            }
        }
    }

    return result;
}

// The blur's variance factor of a field of the lengths [x, y] (0: white noise): sum_e rho(e) K2(e_x) K2(e_y).
double
blurVariance(const PlaneStats& plane,
             const std::array<double, 2>& length,
             double sigma)
{
    const std::vector<double> k2 = blurKernel2(sigma);
    const int r = static_cast<int>(k2.size() / 2);

    return blurredAcov(lagGrid(plane, 0, length[0], length[1], 0, r), k2)[0];
}

// The model's normalised autocorrelation of a field at the lags 1 .. lags along an axis.
std::vector<double>
fieldRho(const PlaneStats& plane,
         int axis,
         const std::array<double, 2>& length,
         double sigma,
         std::size_t lags)
{
    if (sigma > 0.) {
        const std::vector<double> k2 = blurKernel2(sigma);
        const int r = static_cast<int>(k2.size() / 2);

        return blurredRho(lagGrid(plane, axis, length[axis], length[1 - axis], static_cast<int>(lags), r), k2);
    }
    std::vector<double> rho(lags);
    for (std::size_t d = 0; d < lags; ++d) {
        rho[d] = tableRho( (axis == 0) ? plane.rhoX : plane.rhoY, plane.step, double(d + 1) / length[axis] );
    }

    return rho;
}

// The RMS misfit of the channels' measured normalised autocorrelations against the model's, from the fields'
// (predicted[axis][field][lag - 1]), over the channels with grain.
double
residual(const NoiseCov& noise,
         const ChannelRho& channels,
         const Fields& predicted,
         const std::array<bool, 3>& noGrain)
{
    const std::size_t maxLag = channels.rho[0][0].size();
    const int measured = int( std::count(noGrain.begin(), noGrain.end(), false) );
    double squares = 0.;
    for (int axis = 0; axis < 2; ++axis) {
        for (std::size_t d = 0; d < maxLag; ++d) {
            const auto& field = predicted[axis];
            for (int c = 0; c < 3; ++c) {
                if (noGrain[c]) {
                    continue;
                }
                const double rho = (noise.a[c][0] * field[0][d] + noise.a[c][1] * field[1][d] + noise.a[c][2] * field[2][d]) / noise.cov[c][c];
                const double e = rho - channels.rho[axis][c][d];
                squares += e * e;
            }
        }
    }

    return std::sqrt( squares / double(2 * measured * std::max<std::size_t>(maxLag, 1)) );
}

// 5. The intensity and the black, per channel: a weighted line fit of the amplitude against the level. A channel whose
// levels don't spread can't tell the two apart: at a level L != 0 (a single level), its black is fixed, at 0, and its
// intensity fitted; at the level 0 (no signal, as the green of a red plate), a = b + I 0 gives its black, the mean
// amplitude, and its intensity, which any value fits as well, is the smallest, 0. FitOptions::fixedBlack fixes the
// black of every channel. With FitOptions::nonNegativeIntensity, a negative intensity is the least-squares line under
// the bound Intensity >= 0: Intensity 0, and the black, unless FitOptions::fixedBlack fixes it, the pixel-weighted
// mean amplitude, also at a single level L < 0 (a float plate), where the bound tells the two apart. With
// FitOptions::nonNegativeAmplitude, the line is free, then bounded (boundAmplitude()) where its amplitude L Intensity +
// Black is negative at the lowest or highest level, over the same points and weights.
void
fitLine(const SampleStats& stats,
        const NoiseCov& noise,
        const FitOptions& options,
        Fit& result)
{
    for (int c = 0; c < 3; ++c) {
        auto amplitude = [&](const LevelStats& s) { return hasGrain(s, c) ? std::sqrt(s.sigma[c] * s.sigma[c] / noise.cov[c][c]) : 0.; };
        const double meanL = pooled(stats, [&](const LevelStats& s) { return s.level[c]; });
        const double spread = pooled(stats, [&](const LevelStats& s) { return (s.level[c] - meanL) * (s.level[c] - meanL); });
        const double meanA = pooled(stats, amplitude);
        const bool flat = spread <= 1e-12 * std::max(1., meanL * meanL);
        result.noSignal[c] = flat && meanL * meanL <= 1e-12; // (the spread's tolerance: a level within 1e-6 of 0)
        result.blackFixed[c] = options.fixedBlack.has_value() || (flat && !result.noSignal[c]);
        if (result.blackFixed[c]) {
            const double b = options.fixedBlack.value_or(0.);
            const double power = pooled(stats, [&](const LevelStats& s) { return s.level[c] * s.level[c]; });
            result.black[c] = b;
            result.intensity[c] = 0.;
            if (power > 0. && !result.noGrain[c]) { // (a channel without grain has none, whatever its black)
                result.intensity[c] = pooled(stats, [&](const LevelStats& s) { return s.level[c] * (amplitude(s) - b); })
                                      / power;
            }
        } else if (result.noSignal[c]) {
            result.black[c] = meanA;
            result.intensity[c] = 0.;
        } else {
            result.intensity[c] = pooled(stats, [&](const LevelStats& s) { return (s.level[c] - meanL) * (amplitude(s) - meanA); })
                                  / spread;
            result.black[c] = meanA - result.intensity[c] * meanL;
        }
        if (options.nonNegativeAmplitude) {
            LinePoints points;
            for (const LevelStats& s : stats.levels) {
                points.level.push_back(s.level[c]);
                points.amplitude.push_back( amplitude(s) );
                points.weight.push_back( double(s.pixelCount) );
            }
            result.amplitudeBounded[c] = boundAmplitude(points, result.blackFixed[c], result.intensity[c], result.black[c]);
            result.intensityAtZero[c] = result.amplitudeBounded[c] && (result.intensity[c] == 0.);
        }
        if (options.nonNegativeIntensity && result.intensity[c] < 0.) {
            result.intensity[c] = 0.;
            // (a single level fixed the black at 0 only to tell it from the intensity, which the bound now fixes)
            if (!options.fixedBlack) {
                result.black[c] = meanA;
                result.blackFixed[c] = false;
            }
            result.intensityAtZero[c] = true;
        }
    }
}
} // namespace

bool
boundAmplitude(const LinePoints& points,
               bool blackFixed,
               double& intensity,
               double& black)
{
    const std::size_t n = (std::min)( points.level.size(), (std::min)( points.amplitude.size(), points.weight.size() ) );
    double lo = kInfinity;
    double hi = -kInfinity;
    for (std::size_t i = 0; i < n; ++i) {
        if (points.weight[i] > 0.) {
            lo = (std::min)(lo, points.level[i]);
            hi = (std::max)(hi, points.level[i]);
        }
    }
    if ( !(lo <= hi) || ( (lo * intensity + black >= 0.) && (hi * intensity + black >= 0.) ) ) {
        return false; // (no point, or within the bound)
    }
    bool grain = false;
    for (std::size_t i = 0; i < n; ++i) {
        grain = grain || (points.weight[i] > 0. && points.amplitude[i] != 0.);
    }
    if (!grain) {
        return false; // (no grain, as Fit::noGrain: a fixed black below 0 would otherwise get an intensity)
    }
    if (blackFixed) {
        // one parameter: the interval of the intensities that satisfy black + L intensity >= 0 at lo and hi, into which
        // the least-squares intensity (a convex quadratic) is clamped
        double iMin = -kInfinity;
        double iMax = kInfinity;
        for (double L : { lo, hi }) {
            if (L > 0.) {
                iMin = (std::max)(iMin, -black / L);
            } else if (L < 0.) {
                iMax = (std::min)(iMax, -black / L);
            } else if (black < 0.) {
                return false; // (no intensity gives a level 0 an amplitude of at least 0)
            }
        }
        if (iMin > iMax) {
            return false;
        }
        intensity = (std::max)( iMin, (std::min)(intensity, iMax) );

        return true;
    }
    if ( !(hi > lo) ) {
        return false; // (a single level, whose black fit() fixes)
    }
    // the KKT points other than the free line (which is outside the bound): the bound at lo active, black = -lo I,
    // feasible at hi if I >= 0; at hi, black = -hi I, feasible at lo if I <= 0; both, I = black = 0
    const auto squares = [&](double I, double B) {
        double sum = 0.;
        for (std::size_t i = 0; i < n; ++i) {
            const double e = points.amplitude[i] - B - I * points.level[i];
            sum += points.weight[i] * e * e;
        }

        return sum;
    };
    const auto through = [&](double L0) { // the least-squares line through (L0, 0)
        double num = 0.;
        double den = 0.;
        for (std::size_t i = 0; i < n; ++i) {
            const double d = points.level[i] - L0;
            num += points.weight[i] * d * points.amplitude[i];
            den += points.weight[i] * d * d;
        }

        return num / den; // (den > 0: the levels spread)
    };
    double bestI = 0.;
    double bestB = 0.;
    double best = squares(0., 0.);
    const double iLo = through(lo);
    if (iLo >= 0.) {
        const double e = squares(iLo, -lo * iLo);
        if (e < best) {
            best = e;
            bestI = iLo;
            bestB = -lo * iLo;
        }
    }
    const double iHi = through(hi);
    if (iHi <= 0.) {
        const double e = squares(iHi, -hi * iHi);
        if (e < best) {
            best = e;
            bestI = iHi;
            bestB = -hi * iHi;
        }
    }
    intensity = bestI;
    black = bestB;

    return true;
} // boundAmplitude

Fit
fit(const SampleStats& stats,
    const Model& model,
    const FitOptions& options)
{
    if ( stats.levels.empty() ) {
        throw std::invalid_argument("GrainFit::fit: no level to fit");
    }
    for (double scale : options.renderScale) {
        if ( !(std::isfinite(scale) && scale > 0.) ) {
            throw std::invalid_argument("GrainFit::fit: the render scale must be finite and positive");
        }
    }
    if ( options.fixedMix && !(*options.fixedMix >= -1. && *options.fixedMix <= kMixMax) ) {
        throw std::invalid_argument("GrainFit::fit: the fixed mix must be in [-1, kMixMax]");
    }
    if (options.nonNegativeIntensity && options.nonNegativeAmplitude) {
        throw std::invalid_argument("GrainFit::fit: nonNegativeIntensity and nonNegativeAmplitude exclude each other");
    }
    for (const std::optional<std::array<double, 2>>& size : options.noGrainSize) {
        if ( size && !( std::isfinite( (*size)[0] ) && std::isfinite( (*size)[1] ) && (*size)[0] >= 0. && (*size)[1] >= 0. ) ) {
            throw std::invalid_argument("GrainFit::fit: a noGrainSize must be finite and at least 0");
        }
    }
    Fit result;
    // per field, the pixels of the levels where its channel has grain; a channel without any (noGrain) measures
    // nothing, but its field still enters the others through the mix, and is assumed
    std::array<double, 3> pixels{};
    for (const LevelStats& s : stats.levels) {
        for (int k = 0; k < 3; ++k) {
            pixels[k] += hasGrain(s, k) ? double(s.pixelCount) : 0.;
        }
    }
    std::array<bool, 3>& noGrain = result.noGrain;
    // the lengths of the fields of the channels without grain, in sample pixels per noise unit: those that
    // FitOptions::noGrainSize gives, and under a blur the mean of the measured fields' for the others (see below);
    // a noGrainSize of 0 along either axis is no field at all (absent), of variance 0
    std::array<std::optional<std::array<double, 2>>, 3> hiddenLength;
    std::array<bool, 3> absent{};
    for (int k = 0; k < 3; ++k) {
        noGrain[k] = !(pixels[k] > 0.);
        if (noGrain[k] && options.noGrainSize[k]) {
            const std::array<double, 2>& size = *options.noGrainSize[k];
            absent[k] = (size[0] == 0. || size[1] == 0.); // (-0 too)
            hiddenLength[k] = { { std::fabs(size[0]) * model.pixelsPerSize * options.renderScale[0],
                                  std::fabs(size[1]) * model.pixelsPerSize * options.renderScale[1] } };
        }
    }
    const double measuredChannels = double( std::count(noGrain.begin(), noGrain.end(), false) );
    if ( std::all_of(noGrain.begin(), noGrain.end(), [](bool b) { return b; }) ) {
        // (else the sizes would be those of white noise, the limit, and the intensities 0)
        throw SampleError("the sample has no grain (it is the same as the clean plate, or flat): draw the rectangle over a "
                          "grainy area of the plate and, if a clean plate is connected, check that it is the degrained "
                          "version of the sample");
    }
    // the fields' variances before a blur: the planes', 0 for an absent field
    auto fieldVariance = [&](int k) { return absent[k] ? 0. : model.planes[k].variance; };
    std::array<double, 3> variance{}; // the fields', V_k, times r_k under a blur
    for (int k = 0; k < 3; ++k) {
        variance[k] = fieldVariance(k);
    }
    result.mixFixed = !model.hasMix || options.fixedMix;
    if (result.mixFixed) {
        result.mix = model.hasMix ? *options.fixedMix : 0.;
    } else {
        const std::optional<double> mix = fitMix(stats, model, variance);
        result.mixFixed = !mix; // (grain in one channel only)
        result.mix = mix.value_or(0.);
    }
    NoiseCov noise = noiseCov(model, result.mix, variance);
    const std::size_t maxLag = stats.levels.front().acovX[0].size();
    const ChannelRho channels = channelRho(stats, maxLag);
    // the assumed autocorrelations of the fields of the channels without grain, under the blur sigma: those of their
    // lengths, else (without a blur) the mean of the measured channels' autocorrelations, the field's when every field
    // has one size
    auto assumedFields = [&](double sigma) {
        Fields assumed;
        for (int k = 0; k < 3; ++k) {
            if (!noGrain[k]) {
                continue;
            }
            for (int axis = 0; axis < 2; ++axis) {
                std::vector<double>& rho = assumed[axis][k];
                if (absent[k]) { // (no field: it enters nothing, and its 0 length has no autocorrelation)
                    rho.assign(maxLag, 0.);
                    continue;
                }
                if (hiddenLength[k]) {
                    rho = fieldRho(model.planes[k], axis, *hiddenLength[k], sigma, maxLag);
                    continue;
                }
                rho.assign(maxLag, 0.);
                for (int c = 0; c < 3; ++c) {
                    if (noGrain[c]) {
                        continue;
                    }
                    for (std::size_t d = 0; d < maxLag; ++d) {
                        rho[d] += channels.rho[axis][c][d] / measuredChannels;
                    }
                }
            }
        }

        return assumed;
    };
    Fields assumed = assumedFields(0.);
    Fields fields = unmix(channels, noise, noGrain, assumed);
    // Reported, and those of the model's autocorrelation:
    std::array<std::array<double, 2>, 3> length{};
    std::array<std::array<double, 2>, 3> modelled{};
    for (int k = 0; k < 3; ++k) {
        const PlaneStats& plane = model.planes[k];
        if (hiddenLength[k]) {
            length[k] = *hiddenLength[k];
            continue;
        }
        // of a lag-1 correlation; without grain, the size of the assumed field, never below the limit
        const double zeroBound = noGrain[k] ? -kInfinity : kBelowLimitStandardErrors / std::sqrt(pixels[k]);
        for (int axis = 0; axis < 2; ++axis) {
            bool below = false;
            length[k][axis] = fitLength(plane, (axis == 0) ? plane.rhoX : plane.rhoY, fields[axis][k], zeroBound, below);
            result.belowLimit[k] = result.belowLimit[k] || (below && !noGrain[k]);
        }
    }
    modelled = length;
    double sigma = 0.;
    result.blurSigma = (maxLag > 0) ? 0. : kNaN;
    if (maxLag > 0) {
        const int lags = static_cast<int>( std::min<std::size_t>(maxLag, kBlurLags) );
        // the fields' inputs to the blur fit, un-mixed with the noise covariance cov: the un-mixing scales the
        // estimation noise of field k by its gain sum_c |A^-1_kc| Var(n_c) at most (1 without a mix)
        auto blurFields = [&](const NoiseCov& cov) {
            const Matrix3 aInv = unmixing(cov, noGrain);
            std::array<BlurField, 3> in;
            for (std::size_t k = 0; k < 3; ++k) {
                in[k].plane = &model.planes[k];
                in[k].measured = { &fields[0][k], &fields[1][k] };
                in[k].longest = 2. * std::max(length[k][0], length[k][1]);
                double area = 1.;
                for (const std::vector<double>* rho : in[k].measured) {
                    double sum = 1.;
                    for (int d = 0; d < lags; ++d) {
                        sum += 2. * (*rho)[index(d)] * (*rho)[index(d)];
                    }
                    area *= sum;
                }
                double gain = 0.;
                for (int c = 0; c < 3; ++c) {
                    gain += std::fabs(aInv[k][c]) * cov.cov[c][c];
                }
                in[k].noise = (pixels[k] > 0.) ? gain * gain * area / pixels[k] : 0.;
            }

            return in;
        };
        const Blur blur = fitBlur(blurFields(noise), lags);
        result.blurEvidence = blur.evidence;
        result.blurIdentified = options.identifyBlur && blur.sigma >= kBlurIdentifiable && blur.evidence >= kBlurEvidence &&
                                !blur.atTop;
        result.blurAmbiguous = options.identifyBlur && !result.blurIdentified && blur.evidence >= kBlurAmbiguous;
        if (result.blurIdentified) {
            // the fields' variances under the blur, then the mix, the un-mixing and the sizes again, at that blur; a
            // field without grain and without a given length has the mean of the measured fields' lengths (so that its
            // variance factor and its autocorrelation are those of a blurred field too)
            sigma = blur.sigma;
            result.blurSigma = sigma / std::sqrt(options.renderScale[0] * options.renderScale[1]);
            for (int k = 0; k < 3; ++k) {
                if (!noGrain[k] || hiddenLength[k]) {
                    continue;
                }
                std::array<double, 2> mean{};
                for (int c = 0; c < 3; ++c) {
                    if (noGrain[c]) {
                        continue;
                    }
                    for (int axis = 0; axis < 2; ++axis) {
                        mean[axis] += blur.length[c][axis] / measuredChannels;
                    }
                }
                hiddenLength[k] = mean;
                length[k] = modelled[k] = mean;
            }
            for (int k = 0; k < 3; ++k) {
                variance[k] = absent[k] ? 0. : model.planes[k].variance *
                              blurVariance(model.planes[k], hiddenLength[k].value_or(blur.length[k]), sigma);
            }
            if (!result.mixFixed) {
                result.mix = fitMix(stats, model, variance).value_or(result.mix);
            }
            const NoiseCov blurred = noiseCov(model, result.mix, variance);
            assumed = assumedFields(sigma);
            fields = unmix(channels, blurred, noGrain, assumed);
            const std::array<BlurField, 3> in = blurFields(blurred);
            for (int k = 0; k < 3; ++k) {
                if ( !(pixels[k] > 0.) ) {
                    continue;
                }
                const PlaneStats& plane = model.planes[k];
                modelled[k] = blurLengths(in[k], sigma, lags);
                variance[k] = fieldVariance(k) * blurVariance(plane, modelled[k], sigma);
                result.belowLimit[k] = false;
                for (int axis = 0; axis < 2; ++axis) {
                    const double limit = sizeLimits( (axis == 0) ? plane.rhoX : plane.rhoY, plane.step ).limit;
                    result.belowLimit[k] = result.belowLimit[k] || modelled[k][axis] < limit;
                    length[k][axis] = std::max(modelled[k][axis], limit);
                }
            }
            noise = noiseCov(model, result.mix, variance);
        }
    }
    Fields predicted;
    for (int k = 0; k < 3; ++k) {
        for (int axis = 0; axis < 2; ++axis) {
            predicted[axis][k] = noGrain[k] ? assumed[axis][k] : fieldRho(model.planes[k], axis, modelled[k], sigma, maxLag);
        }
        result.sizeX[k] = length[k][0] / (model.pixelsPerSize * options.renderScale[0]);
        result.sizeY[k] = length[k][1] / (model.pixelsPerSize * options.renderScale[1]);
        // (the lookup's last candidate is exp(log(kSizeMax)), within rounding of kSizeMax)
        result.aboveLimit[k] = !noGrain[k] && std::max(length[k][0], length[k][1]) >= kSizeMax * (1. - 1e-9);
    }
    result.residual = residual(noise, channels, predicted, noGrain);
    fitLine(stats, noise, options, result);
    for (int c = 0; c < 3; ++c) {
        result.skew[c] = pooledWhere(stats, [&](const LevelStats& s) { return hasGrain(s, c); }, [&](const LevelStats& s) { return s.skew[c]; });
    }

    return result;
}

namespace {
// %.6g of v
std::string
shortNumber(double v)
{
    char text[32]; // the longest, "-1.23457e+308", has 13 characters

    std::snprintf(text, sizeof(text), "%.6g", v);

    return text;
}
} // namespace

double
correlationArea(const LevelStats& level,
                int c)
{
    const double var = level.sigma[c] * level.sigma[c];
    if ( !(var > 0.) ) {
        return 1.;
    }
    const std::size_t n = std::min(index(kAreaLag), level.acovX[c].size());
    double sx = 0.;
    double sy = 0.;
    for (std::size_t d = 0; d < n; ++d) {
        sx += (level.acovX[c][d] / var) * (level.acovX[c][d] / var);
        sy += (level.acovY[c][d] / var) * (level.acovY[c][d] / var);
    }

    return std::max( 1., (1. + 2. * sx) * (1. + 2. * sy) );
}

Comparison
compare(const SampleStats& expected,
        const SampleStats& actual,
        const CompareTolerances& tolerances)
{
    Comparison result;
    auto fail = [&](const std::string& where, double e, double a, double difference, double bound) {
        result.failures.push_back(where + ": expected " + shortNumber(e) + ", actual " + shortNumber(a) + ", difference "
                                  + shortNumber(difference) + " > bound " + shortNumber(bound));
    };
    auto check = [&](const std::string& where, double e, double a, double difference, double least, double se) {
        const double bound = std::max(least, tolerances.standardErrors * se);
        ++result.statistics;
        if ( !(difference <= bound) ) {
            fail(where, e, a, difference, bound);
        }
    };
    if ( expected.levels.size() != actual.levels.size() ) {
        result.failures.push_back( "levels: expected " + std::to_string( expected.levels.size() ) + ", actual "
                                   + std::to_string( actual.levels.size() ) );
        result.pass = false;

        return result;
    }
    for (std::size_t i = 0; i < expected.levels.size(); ++i) {
        const LevelStats& le = expected.levels[i];
        const LevelStats& la = actual.levels[i];
        std::array<double, 3> areaE{};
        std::array<double, 3> areaA{};
        std::array<double, 3> nE{};
        std::array<double, 3> nA{};
        for (int c = 0; c < 3; ++c) {
            areaE[c] = correlationArea(le, c);
            areaA[c] = correlationArea(la, c);
            nE[c] = double(le.pixelCount) / areaE[c];
            nA[c] = double(la.pixelCount) / areaA[c];
        }
        for (int c = 0; c < 3; ++c) {
            const std::string where = "level " + std::to_string(i) + ", channel " + std::to_string(c);
            const double se = le.sigma[c];
            const double sa = la.sigma[c];
            check(where + ", sigma", se, sa, (se > 0.) ? std::fabs(sa / se - 1.) : kInfinity, tolerances.sigmaRel,
                  std::sqrt(0.5 / nE[c] + 0.5 / nA[c]));
            const double lagSE = std::sqrt(1. / nE[c] + 1. / nA[c]);
            const std::size_t lags = std::min( { le.acovX[c].size(), la.acovX[c].size(), std::size_t(kAreaLag) } );
            for (int axis = 0; axis < 2; ++axis) {
                const std::vector<double>& ae = (axis == 0) ? le.acovX[c] : le.acovY[c];
                const std::vector<double>& aa = (axis == 0) ? la.acovX[c] : la.acovY[c];
                for (std::size_t d = 0; d < lags; ++d) {
                    const double re = (se > 0.) ? ae[d] / (se * se) : 0.;
                    const double ra = (sa > 0.) ? aa[d] / (sa * sa) : 0.;
                    check(where + ", lag " + (axis == 0 ? "x " : "y ") + std::to_string(d + 1), re, ra, std::fabs(ra - re),
                          tolerances.acfAbs, lagSE);
                }
            }
            for (int j = c + 1; j < 3; ++j) {
                const double re = le.corr[c][j];
                const double ra = la.corr[c][j];
                const double ne = double(le.pixelCount) / std::sqrt(areaE[c] * areaE[j]);
                const double na = double(la.pixelCount) / std::sqrt(areaA[c] * areaA[j]);
                check(where + ", correlation with channel " + std::to_string(j), re, ra, std::fabs(ra - re), tolerances.corrAbs,
                      std::sqrt( (1. - re * re) * (1. - re * re) / ne + (1. - ra * ra) * (1. - ra * ra) / na ));
            }
            const std::size_t frameLags = std::min( le.frameCorr[c].size(), la.frameCorr[c].size() );
            for (std::size_t j = 0; j < frameLags; ++j) {
                const double re = le.frameCorr[c][j];
                const double ra = la.frameCorr[c][j];
                if ( std::isnan(re) && std::isnan(ra) ) {
                    continue;
                }
                check(where + ", frame lag #" + std::to_string(j), re, ra,
                      ( std::isnan(re) || std::isnan(ra) ) ? kInfinity : std::fabs(ra - re), tolerances.frameCorrAbs, lagSE);
            }
        }
    }
    result.pass = result.failures.empty();

    return result;
}
} // namespace GrainFit
} // namespace OFX
