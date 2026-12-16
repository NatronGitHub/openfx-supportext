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

#include <algorithm>
#include <cmath>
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
    std::vector<double> integral(index(w1 * (height + 1) * 3), 0.), counts(integral.size(), 0.);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            for (int c = 0; c < 3; ++c) {
                const double v = image[index( (std::ptrdiff_t(y) * width + x) * 3 + c )];
                const std::size_t i = index( ( (y + 1) * w1 + x + 1 ) * 3 + c ), above = index( (y * w1 + x + 1) * 3 + c );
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

// The covariance of the mixed noise at lag 0, M diag(V) M^T, and A_ck = M_ck^2 V_k.
struct NoiseCov
{
    Matrix3 cov{}, a{};
};

NoiseCov
noiseCov(const Model& model,
         double mix)
{
    NoiseCov result;
    Matrix3& cov = result.cov;
    Matrix3& a = result.a;
    const Matrix3 m = mixMatrix(model, mix);
    for (int c = 0; c < 3; ++c) {
        for (int d = 0; d < 3; ++d) {
            double sum = 0.;
            for (int k = 0; k < 3; ++k) {
                sum += m[c][k] * model.planes[k].variance * m[d][k];
            }
            cov[c][d] = sum;
        }
        for (int k = 0; k < 3; ++k) {
            a[c][k] = m[c][k] * m[c][k] * model.planes[k].variance;
        }
    }

    return result;
}

double
corrMisfit(const Model& model,
           double mix,
           const Matrix3& measured)
{
    const Matrix3 cov = noiseCov(model, mix).cov;
    double sum = 0.;
    for (int c = 0; c < 3; ++c) {
        for (int d = c + 1; d < 3; ++d) {
            const double e = cov[c][d] / std::sqrt(cov[c][c] * cov[d][d]) - measured[c][d];
            sum += e * e;
        }
    }

    return sum;
}

// The inverse of a 3x3 matrix, by its adjugate. Throws std::invalid_argument if it is singular.
Matrix3
inverse(const Matrix3& a)
{
    Matrix3 adj{};
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            const int r0 = (j + 1) % 3, r1 = (j + 2) % 3, c0 = (i + 1) % 3, c1 = (i + 2) % 3;
            adj[i][j] = a[r0][c0] * a[r1][c1] - a[r0][c1] * a[r1][c0];
        }
    }
    const double det = a[0][0] * adj[0][0] + a[0][1] * adj[1][0] + a[0][2] * adj[2][0];
    if ( !(std::fabs(det) > 0.) ) {
        throw std::invalid_argument("GrainFit: singular mix matrix");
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
    double sum = 0., weight = 0.;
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

// The pixels of a sample, (frame, y, x) and 3 channels: the grain, the source level, and the bin of each pixel (-1
// for a pixel left out).
struct Pixels
{
    std::vector<double> grain, levels;
    std::vector<int> label;
};

// The equal-width bins of the measured pixels' mean levels (the mean of their 3 channels).
std::vector<int>
binLabels(const std::vector<double>& levels,
          const std::vector<char>& valid,
          int bins)
{
    const std::size_t total = valid.size();
    std::vector<double> value(total);
    double lo = kInfinity, hi = -kInfinity;
    for (std::size_t i = 0; i < total; ++i) {
        value[i] = (levels[i * 3] + levels[i * 3 + 1] + levels[i * 3 + 2]) / 3.;
        if (valid[i]) {
            lo = std::min(lo, value[i]);
            hi = std::max(hi, value[i]);
        }
    }
    const bool oneBin = hi - lo <= 1e-12 * std::max( 1., std::fabs(hi) );
    std::vector<int> label(total, -1);
    for (std::size_t i = 0; i < total; ++i) {
        if (valid[i]) {
            label[i] = oneBin ? 0 : std::min(static_cast<int>( std::floor( (value[i] - lo) / (hi - lo) * bins ) ), bins - 1);
        }
    }

    return label;
}

Pixels
readPixels(const float* const* frames,
           int frameCount,
           const float* source,
           int width,
           int height,
           std::ptrdiff_t rowFloats,
           int nComponents,
           const MeasureOptions& options)
{
    const std::ptrdiff_t plane = std::ptrdiff_t(width) * height;
    Pixels pixels;
    pixels.grain.resize(index(plane * frameCount * 3));
    pixels.levels.resize(pixels.grain.size());
    std::vector<char> valid(index(plane * frameCount));
    const std::vector<double> sourceRGB = source ? readRGB(source, width, height, rowFloats, nComponents) : std::vector<double>();
    for (int f = 0; f < frameCount; ++f) {
        const std::vector<double> frame = readRGB(frames[f], width, height, rowFloats, nComponents);
        const std::vector<double> level = source ? sourceRGB : boxMean(frame, width, height, options.localMeanRadius);
        for (std::ptrdiff_t p = 0; p < plane; ++p) {
            bool ok = true;
            for (int c = 0; c < 3; ++c) {
                const std::size_t i = index( (f * plane + p) * 3 + c );
                const double value = frame[index(p * 3 + c)], clean = level[index(p * 3 + c)];
                pixels.grain[i] = value - clean;
                pixels.levels[i] = clean;
                ok = ok && std::isfinite(value) && std::isfinite(clean) && value > options.minimum[c];
            }
            valid[index(f * plane + p)] = ok;
        }
    }
    pixels.label = binLabels(pixels.levels, valid, options.levelBins);

    return pixels;
}

// The LevelStats of the bins of at least kMinBinPixels pixels, with their level and pixel count; relabels the pixels
// with the index of their LevelStats (-1 for the bins left out).
SampleStats
keptLevels(Pixels& pixels,
           int bins)
{
    std::vector<std::int64_t> counts(index(bins), 0);
    for (int l : pixels.label) {
        if (l >= 0) {
            ++counts[index(l)];
        }
    }
    std::vector<int> kept(index(bins), -1);
    SampleStats stats;
    for (int b = 0; b < bins; ++b) {
        if (counts[index(b)] >= kMinBinPixels) {
            kept[index(b)] = int( stats.levels.size() );
            stats.levels.emplace_back();
            stats.levels.back().pixelCount = counts[index(b)];
        }
    }
    for (int& l : pixels.label) {
        l = (l >= 0) ? kept[index(l)] : -1;
    }
    for (std::size_t i = 0; i < pixels.label.size(); ++i) {
        if (pixels.label[i] >= 0) {
            LevelStats& s = stats.levels[index(pixels.label[i])];
            for (std::size_t c = 0; c < 3; ++c) {
                s.level[c] += pixels.levels[i * 3 + c];
            }
        }
    }
    for (LevelStats& s : stats.levels) {
        for (double& v : s.level) {
            v /= double(s.pixelCount);
        }
    }

    return stats;
}

// Centres the grain on its bin's mean (0 outside the bins), and sets sigma, the skew and the lag-0 correlations.
void
centreAndMoments(Pixels& pixels,
                 SampleStats& stats)
{
    const std::size_t nLevels = stats.levels.size();
    std::vector<std::array<double, 3>> mean(nLevels, std::array<double, 3>{});
    for (std::size_t i = 0; i < pixels.label.size(); ++i) {
        if (pixels.label[i] >= 0) {
            for (std::size_t c = 0; c < 3; ++c) {
                mean[index(pixels.label[i])][c] += pixels.grain[i * 3 + c];
            }
        }
    }
    for (std::size_t l = 0; l < nLevels; ++l) {
        for (double& m : mean[l]) {
            m /= double(stats.levels[l].pixelCount);
        }
    }
    std::vector<Matrix3> cov(nLevels, Matrix3{});
    std::vector<std::array<double, 3>> third(nLevels, std::array<double, 3>{});
    for (std::size_t i = 0; i < pixels.label.size(); ++i) {
        const int l = pixels.label[i];
        double* g = &pixels.grain[i * 3];
        for (std::size_t c = 0; c < 3; ++c) {
            g[c] = (l >= 0) ? g[c] - mean[index(l)][c] : 0.;
        }
        if (l < 0) {
            continue;
        }
        for (std::size_t c = 0; c < 3; ++c) {
            third[index(l)][c] += g[c] * g[c] * g[c];
            for (std::size_t d = 0; d < 3; ++d) {
                cov[index(l)][c][d] += g[c] * g[d];
            }
        }
    }
    for (std::size_t l = 0; l < nLevels; ++l) {
        LevelStats& s = stats.levels[l];
        const double n = double(s.pixelCount);
        for (std::size_t c = 0; c < 3; ++c) {
            s.sigma[c] = std::sqrt(cov[l][c][c] / n);
        }
        for (std::size_t c = 0; c < 3; ++c) {
            const double safe = (s.sigma[c] > 0.) ? s.sigma[c] : 1.;
            s.skew[c] = third[l][c] / n / (safe * safe * safe);
            for (std::size_t d = 0; d < 3; ++d) {
                const double safeD = (s.sigma[d] > 0.) ? s.sigma[d] : 1.;
                s.corr[c][d] = cov[l][c][d] / n / (safe * safeD);
            }
        }
    }
}

// The autocovariances at the lags 1..maxLag along x and y: the mean product of the pixel pairs of the same bin and
// frame at each lag.
void
autocovariances(const Pixels& pixels,
                int frameCount,
                int width,
                int height,
                int maxLag,
                SampleStats& stats)
{
    const std::size_t nLevels = stats.levels.size();
    const std::size_t lags = index(maxLag);
    std::vector<double> pairsX(nLevels * lags, 0.), pairsY(nLevels * lags, 0.);
    std::vector<double> sumX(nLevels * lags * 3, 0.), sumY(nLevels * lags * 3, 0.);
    for (int f = 0; f < frameCount; ++f) {
        for (int y = 0; y < height; ++y) {
            const std::ptrdiff_t row = (std::ptrdiff_t(f) * height + y) * width;
            for (int x = 0; x < width; ++x) {
                const std::ptrdiff_t i = row + x;
                const int l = pixels.label[index(i)];
                if (l < 0) {
                    continue;
                }
                const double* g = &pixels.grain[index(i * 3)];
                const int lagsX = std::min(maxLag, width - 1 - x);
                for (int d = 1; d <= lagsX; ++d) {
                    if (pixels.label[index(i + d)] == l) {
                        const double* h = &pixels.grain[index( (i + d) * 3 )];
                        const std::size_t k = index(l) * lags + index(d - 1);
                        pairsX[k] += 1.;
                        for (std::size_t c = 0; c < 3; ++c) {
                            sumX[k * 3 + c] += g[c] * h[c];
                        }
                    }
                }
                const int lagsY = std::min(maxLag, height - 1 - y);
                for (int d = 1; d <= lagsY; ++d) {
                    const std::ptrdiff_t j = i + std::ptrdiff_t(d) * width;
                    if (pixels.label[index(j)] == l) {
                        const double* h = &pixels.grain[index(j * 3)];
                        const std::size_t k = index(l) * lags + index(d - 1);
                        pairsY[k] += 1.;
                        for (std::size_t c = 0; c < 3; ++c) {
                            sumY[k * 3 + c] += g[c] * h[c];
                        }
                    }
                }
            }
        }
    }
    for (std::size_t l = 0; l < nLevels; ++l) {
        for (std::size_t c = 0; c < 3; ++c) {
            stats.levels[l].acovX[c].assign(lags, 0.);
            stats.levels[l].acovY[c].assign(lags, 0.);
            for (std::size_t d = 0; d < lags; ++d) {
                const std::size_t k = l * lags + d;
                stats.levels[l].acovX[c][d] = sumX[k * 3 + c] / std::max(pairsX[k], 1.);
                stats.levels[l].acovY[c][d] = sumY[k * 3 + c] / std::max(pairsY[k], 1.);
            }
        }
    }
}

// The correlations of the pixels of each bin in the frames f and f + lag, at the frame lags (NaN without a pair).
void
frameCorrelations(const Pixels& pixels,
                  int frameCount,
                  std::ptrdiff_t plane,
                  const std::vector<int>& frameLags,
                  SampleStats& stats)
{
    const std::size_t nLevels = stats.levels.size();
    for (LevelStats& s : stats.levels) {
        for (std::vector<double>& v : s.frameCorr) {
            v.assign(frameLags.size(), kNaN);
        }
    }
    const std::ptrdiff_t total = plane * frameCount;
    for (std::size_t j = 0; j < frameLags.size(); ++j) {
        const int lag = frameLags[j];
        if (lag <= 0 || lag >= frameCount) {
            continue;
        }
        const std::ptrdiff_t offset = lag * plane;
        std::vector<double> pairs(nLevels, 0.), sums(nLevels * 3, 0.);
        for (std::ptrdiff_t i = 0; i + offset < total; ++i) {
            const int l = pixels.label[index(i)];
            if (l >= 0 && pixels.label[index(i + offset)] == l) {
                pairs[index(l)] += 1.;
                for (std::size_t c = 0; c < 3; ++c) {
                    sums[index(l) * 3 + c] += pixels.grain[index(i * 3) + c] * pixels.grain[index( (i + offset) * 3 ) + c];
                }
            }
        }
        for (std::size_t l = 0; l < nLevels; ++l) {
            if (pairs[l] > 0.) {
                for (std::size_t c = 0; c < 3; ++c) {
                    const double safe = (stats.levels[l].sigma[c] > 0.) ? stats.levels[l].sigma[c] : 1.;
                    stats.levels[l].frameCorr[c][j] = sums[l * 3 + c] / pairs[l] / (safe * safe);
                }
            }
        }
    }
}
} // namespace

SampleStats
measure(const float* const* frames,
        int frameCount,
        const float* source,
        int width,
        int height,
        std::ptrdiff_t rowFloats,
        int nComponents,
        const MeasureOptions& options)
{
    if ( !frames || frameCount < 1 || width < 2 || height < 2 || nComponents < 3 || std::abs(rowFloats) < std::ptrdiff_t(width) * nComponents ) {
        throw std::invalid_argument("GrainFit::measure: needs at least one frame of 2 x 2 pixels of 3 or more components");
    }
    if (!source && options.localMeanRadius <= 0) {
        throw std::invalid_argument("GrainFit::measure: without a source, set localMeanRadius");
    }
    if (options.levelBins < 1) {
        throw std::invalid_argument("GrainFit::measure: levelBins must be at least 1");
    }
    Pixels pixels = readPixels(frames, frameCount, source, width, height, rowFloats, nComponents, options);
    SampleStats stats = keptLevels(pixels, options.levelBins);
    centreAndMoments(pixels, stats);
    const int maxLag = std::min( { (options.maxLag > 0) ? options.maxLag : std::max(1, std::min(width, height) / 4), width - 1, height - 1 } );
    autocovariances(pixels, frameCount, width, height, maxLag, stats);
    frameCorrelations(pixels, frameCount, std::ptrdiff_t(width) * height, options.frameLags, stats);

    return stats;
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
    const int lags = std::min(static_cast<int>(kPlaneMaxLag / step) + 1, samples);
    stats.rhoX.assign(index(lags), 0.);
    stats.rhoY.assign(index(lags), 0.);
    const std::size_t n = index(samples);
    for (int j = 0; j < lags; ++j) {
        const std::size_t lag = index(j);
        double sx = 0., sy = 0.;
        for (std::size_t y = 0; y < n; ++y) {
            const double* row = &grid[y * n];
            for (std::size_t x = 0; x + lag < n; ++x) {
                sx += row[x] * row[x + lag];
            }
            if (y + lag < n) {
                const double* next = &grid[(y + lag) * n];
                for (std::size_t x = 0; x < n; ++x) {
                    sy += row[x] * next[x];
                }
            }
        }
        const double pairs = double(n) * double(n - lag);
        stats.rhoX[lag] = sx / pairs / variance;
        stats.rhoY[lag] = sy / pairs / variance;
    }

    return stats;
}

double
gaussianSoftness(double lag1)
{
    if ( !(lag1 > 0. && lag1 < 1.) ) {
        return kNaN;
    }

    return 1. / ( 2. * std::sqrt( -std::log(lag1) ) );
}

namespace {
// The steps of fit(), in its order (doc/film-grain.md, section 8.3).

bool
hasGrain(const LevelStats& s,
         int c)
{
    return s.sigma[c] > 0.;
}

// 1. The mix: the lookup of the model's lag-0 correlations between the channels on the measured ones, pooled over the
// levels where both channels have grain.
double
fitMix(const SampleStats& stats,
       const Model& model)
{
    Matrix3 measured{};
    for (int c = 0; c < 3; ++c) {
        for (int d = c + 1; d < 3; ++d) {
            measured[c][d] = pooledWhere(stats, [&](const LevelStats& s) { return hasGrain(s, c) && hasGrain(s, d); },
                                         [&](const LevelStats& s) { return s.corr[c][d]; });
        }
    }

    return lookup(-1., kMixMax, kMixCandidates + 1, [&](double mix) { return corrMisfit(model, mix, measured); });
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

// 2 and 3. The amplitudes a_c^2 = sigma^2 / Var(n_c) and the un-mixing: the fields' autocorrelations
// A^-1 (Var(n_c) rho_c), [axis][field][lag - 1].
std::array<std::array<std::vector<double>, 3>, 2>
unmix(const ChannelRho& channels,
      const NoiseCov& noise)
{
    const Matrix3 aInv = inverse(noise.a);
    std::array<std::array<std::vector<double>, 3>, 2> fields;
    for (int axis = 0; axis < 2; ++axis) {
        const std::size_t maxLag = channels.rho[axis][0].size();
        for (int k = 0; k < 3; ++k) {
            fields[axis][k].assign(maxLag, 0.);
            for (std::size_t d = 0; d < maxLag; ++d) {
                for (int c = 0; c < 3; ++c) {
                    fields[axis][k][d] += aInv[k][c] * noise.cov[c][c] * channels.rho[axis][c][d];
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

// The RMS misfit of the channels' measured normalised autocorrelations against the model's at the fitted lengths.
double
residual(const Model& model,
         const NoiseCov& noise,
         const ChannelRho& channels,
         const std::array<std::array<double, 3>, 2>& lengths)
{
    const std::size_t maxLag = channels.rho[0][0].size();
    double squares = 0.;
    for (int axis = 0; axis < 2; ++axis) {
        for (std::size_t d = 0; d < maxLag; ++d) {
            std::array<double, 3> field{};
            for (int k = 0; k < 3; ++k) {
                const PlaneStats& plane = model.planes[k];
                field[k] = tableRho( (axis == 0) ? plane.rhoX : plane.rhoY, plane.step, double(d + 1) / lengths[axis][k] );
            }
            for (int c = 0; c < 3; ++c) {
                const double predicted = (noise.a[c][0] * field[0] + noise.a[c][1] * field[1] + noise.a[c][2] * field[2]) / noise.cov[c][c];
                const double e = predicted - channels.rho[axis][c][d];
                squares += e * e;
            }
        }
    }

    return std::sqrt( squares / double(2 * 3 * std::max<std::size_t>(maxLag, 1)) );
}

// 5. The intensity and the black: a weighted line fit of the amplitude against the level; with the black fixed (by
// the options, or because a channel's levels don't spread), the intensity alone.
void
fitLine(const SampleStats& stats,
        const NoiseCov& noise,
        const FitOptions& options,
        Fit& result)
{
    std::array<double, 3> meanL{}, spread{};
    result.blackFixed = options.fixedBlack.has_value();
    for (int c = 0; c < 3; ++c) {
        meanL[c] = pooled(stats, [&](const LevelStats& s) { return s.level[c]; });
        spread[c] = pooled(stats, [&](const LevelStats& s) { return (s.level[c] - meanL[c]) * (s.level[c] - meanL[c]); });
        result.blackFixed = result.blackFixed || spread[c] <= 1e-12 * std::max(1., meanL[c] * meanL[c]);
    }
    for (int c = 0; c < 3; ++c) {
        auto amplitude = [&](const LevelStats& s) { return std::sqrt(s.sigma[c] * s.sigma[c] / noise.cov[c][c]); };
        if (result.blackFixed) {
            const double b = options.fixedBlack.value_or(0.);
            result.black[c] = b;
            result.intensity[c] = pooled(stats, [&](const LevelStats& s) { return s.level[c] * (amplitude(s) - b); })
                                  / pooled(stats, [&](const LevelStats& s) { return s.level[c] * s.level[c]; });
        } else {
            const double meanA = pooled(stats, amplitude);
            result.intensity[c] = pooled(stats, [&](const LevelStats& s) { return (s.level[c] - meanL[c]) * (amplitude(s) - meanA); }) / spread[c];
            result.black[c] = meanA - result.intensity[c] * meanL[c];
        }
    }
}
} // namespace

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
    Fit result;
    if (!model.hasMix || options.fixedMix) {
        result.mix = model.hasMix ? *options.fixedMix : 0.;
        result.mixFixed = true;
    } else {
        result.mix = fitMix(stats, model);
    }
    const NoiseCov noise = noiseCov(model, result.mix);
    const std::size_t maxLag = stats.levels.front().acovX[0].size();
    const ChannelRho channels = channelRho(stats, maxLag);
    const std::array<std::array<std::vector<double>, 3>, 2> fields = unmix(channels, noise);
    double pixels = 0.;
    for (const LevelStats& s : stats.levels) {
        pixels += double(s.pixelCount);
    }
    const double zeroBound = kBelowLimitStandardErrors / std::sqrt(pixels); // of a lag-1 correlation
    std::array<std::array<double, 3>, 2> lengths{};
    for (int k = 0; k < 3; ++k) {
        const PlaneStats& plane = model.planes[k];
        for (int axis = 0; axis < 2; ++axis) {
            lengths[axis][k] = fitLength(plane, (axis == 0) ? plane.rhoX : plane.rhoY, fields[axis][k], zeroBound, result.belowLimit[k]);
        }
        result.sizeX[k] = lengths[0][k] / (model.pixelsPerSize * options.renderScale[0]);
        result.sizeY[k] = lengths[1][k] / (model.pixelsPerSize * options.renderScale[1]);
    }
    result.residual = residual(model, noise, channels, lengths);
    // the softness of the channels below the limit
    const double rootScale = std::sqrt(options.renderScale[0] * options.renderScale[1]);
    for (int c = 0; c < 3; ++c) {
        result.softness[c] = (result.belowLimit[c] && maxLag > 0) ? gaussianSoftness( 0.5 * (channels.rho[0][c][0] + channels.rho[1][c][0]) ) / rootScale : kNaN;
    }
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
    double sx = 0., sy = 0.;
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
        std::array<double, 3> areaE{}, areaA{}, nE{}, nA{};
        for (int c = 0; c < 3; ++c) {
            areaE[c] = correlationArea(le, c);
            areaA[c] = correlationArea(la, c);
            nE[c] = double(le.pixelCount) / areaE[c];
            nA[c] = double(la.pixelCount) / areaA[c];
        }
        for (int c = 0; c < 3; ++c) {
            const std::string where = "level " + std::to_string(i) + ", channel " + std::to_string(c);
            const double se = le.sigma[c], sa = la.sigma[c];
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
                const double re = le.corr[c][j], ra = la.corr[c][j];
                const double ne = double(le.pixelCount) / std::sqrt(areaE[c] * areaE[j]);
                const double na = double(la.pixelCount) / std::sqrt(areaA[c] * areaA[j]);
                check(where + ", correlation with channel " + std::to_string(j), re, ra, std::fabs(ra - re), tolerances.corrAbs,
                      std::sqrt( (1. - re * re) * (1. - re * re) / ne + (1. - ra * ra) * (1. - ra * ra) / na ));
            }
            const std::size_t frameLags = std::min( le.frameCorr[c].size(), la.frameCorr[c].size() );
            for (std::size_t j = 0; j < frameLags; ++j) {
                const double re = le.frameCorr[c][j], ra = la.frameCorr[c][j];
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
