// The reference of the one-read measurement (MeasureAccumulator, ofxsGrainFit.h): GrainFit::measure() as it was
// before it measured frame by frame (openfx-supportext 29edbdc), all the frames at once, verbatim but for inline, this
// namespace and its bins: measureOnGrid() bins on the same snapped edges as the accumulator (its LevelGrid), measure()
// on the exact edges, as before. The tests compare the accumulator with them (functional_grain_measure,
// functional_grain_fit), with compareStats().
#ifndef SX_TEST_SXGRAINMEASUREREF_H
#define SX_TEST_SXGRAINMEASUREREF_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "ofxsGrainFit.h"

namespace SxGrainMeasureRef {
using namespace OFX::GrainFit;
using Matrix3 = std::array<std::array<double, 3>, 3>;
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

inline std::size_t
index(std::ptrdiff_t i)
{
    return static_cast<std::size_t>(i);
}

// The mean of each channel of one frame (width x height x 3) over its finite values in the (2 radius + 1)^2 box around
// each pixel, clipped to the frame (NaN without one), through the cumulative sums along y and then along x of the
// values and of their count (parity/grainfit.py's order).
inline std::vector<double>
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

// The first 3 channels of an image of nComponents floats per pixel, rows rowFloats apart, as width x height x 3
// doubles.
inline std::vector<double>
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
    std::vector<double> grain;
    std::vector<double> levels;
    std::vector<int> label;
};

// The equal-width bins of the measured pixels' mean levels (the mean of their 3 channels).
inline std::vector<int>
binLabels(const std::vector<double>& levels,
          const std::vector<char>& valid,
          int bins,
          const LevelGrid* grid)
{
    const std::size_t total = valid.size();
    std::vector<double> value(total);
    double lo = kInfinity;
    double hi = -kInfinity;
    for (std::size_t i = 0; i < total; ++i) {
        value[i] = (levels[i * 3] + levels[i * 3 + 1] + levels[i * 3 + 2]) / 3.;
        if (valid[i]) {
            lo = std::min(lo, value[i]);
            hi = std::max(hi, value[i]);
        }
    }
    const bool oneBin = hi - lo <= 1e-12 * std::max( 1., std::fabs(hi) );
    std::vector<int> label(total, -1);
    if (grid) {
        // the accumulator's bins: its cells' bins, on edges snapped to the cells
        const std::vector<int> cellBin = grid->bins(bins);
        for (std::size_t i = 0; i < total; ++i) {
            if (valid[i]) {
                label[i] = cellBin[index( grid->cell(value[i]) )];
            }
        }

        return label;
    }
    for (std::size_t i = 0; i < total; ++i) {
        if (valid[i]) {
            label[i] = oneBin ? 0 : std::min(static_cast<int>( std::floor( (value[i] - lo) / (hi - lo) * bins ) ), bins - 1);
        }
    }

    return label;
}

inline Pixels
readPixels(const float* const* frames,
           int frameCount,
           const float* const* sources,
           int width,
           int height,
           std::ptrdiff_t rowFloats,
           int nComponents,
           const MeasureOptions& options,
           const LevelGrid* grid)
{
    const std::ptrdiff_t plane = std::ptrdiff_t(width) * height;
    Pixels pixels;
    pixels.grain.resize(index(plane * frameCount * 3));
    pixels.levels.resize(pixels.grain.size());
    std::vector<char> valid(index(plane * frameCount));
    for (int f = 0; f < frameCount; ++f) {
        const std::vector<double> frame = readRGB(frames[f], width, height, rowFloats, nComponents);
        const std::vector<double> level = sources ? readRGB(sources[f], width, height, rowFloats, nComponents) : boxMean(frame, width, height, options.localMeanRadius);
        for (std::ptrdiff_t p = 0; p < plane; ++p) {
            bool ok = true;
            for (int c = 0; c < 3; ++c) {
                const std::size_t i = index( (f * plane + p) * 3 + c );
                const double value = frame[index(p * 3 + c)];
                const double clean = level[index(p * 3 + c)];
                pixels.grain[i] = value - clean;
                pixels.levels[i] = clean;
                ok = ok && std::isfinite(value) && std::isfinite(clean) && value > options.minimum[c];
            }
            valid[index(f * plane + p)] = ok;
        }
    }
    pixels.label = binLabels(pixels.levels, valid, options.levelBins, grid);

    return pixels;
}

// The LevelStats of the bins of at least kMinBinPixels pixels, with their level and pixel count; relabels the pixels
// with the index of their LevelStats (-1 for the bins left out).
inline SampleStats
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
inline void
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
inline void
autocovariances(const Pixels& pixels,
                int frameCount,
                int width,
                int height,
                int maxLag,
                SampleStats& stats)
{
    const std::size_t nLevels = stats.levels.size();
    const std::size_t lags = index(maxLag);
    std::vector<double> pairsX(nLevels * lags, 0.);
    std::vector<double> pairsY(nLevels * lags, 0.);
    std::vector<double> sumX(nLevels * lags * 3, 0.);
    std::vector<double> sumY(nLevels * lags * 3, 0.);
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
inline void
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
        std::vector<double> pairs(nLevels, 0.);
        std::vector<double> sums(nLevels * 3, 0.);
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

inline SampleStats
measureWith(const LevelGrid* grid,
            const float* const* frames,
            int frameCount,
            const float* const* sources,
            int width,
            int height,
            std::ptrdiff_t rowFloats,
            int nComponents,
            const MeasureOptions& options)
{
    if ( !frames || frameCount < 1 || width < 2 || height < 2 || nComponents < 3 || std::abs(rowFloats) < std::ptrdiff_t(width) * nComponents ) {
        throw std::invalid_argument("GrainFit::measure: needs at least one frame of 2 x 2 pixels of 3 or more components");
    }
    if (!sources && options.localMeanRadius <= 0) {
        throw std::invalid_argument("GrainFit::measure: without a source, set localMeanRadius");
    }
    if (options.levelBins < 1) {
        throw std::invalid_argument("GrainFit::measure: levelBins must be at least 1");
    }
    Pixels pixels = readPixels(frames, frameCount, sources, width, height, rowFloats, nComponents, options, grid);
    SampleStats stats = keptLevels(pixels, options.levelBins);
    centreAndMoments(pixels, stats);
    const int maxLag = std::min( { (options.maxLag > 0) ? options.maxLag : std::max(1, std::min(width, height) / 4), width - 1, height - 1 } );
    autocovariances(pixels, frameCount, width, height, maxLag, stats);
    frameCorrelations(pixels, frameCount, std::ptrdiff_t(width) * height, options.frameLags, stats);

    return stats;
}

// all the frames at once, on the exact edges lo + k (hi - lo) / bins
inline SampleStats
measure(const float* const* frames,
        int frameCount,
        const float* const* sources,
        int width,
        int height,
        std::ptrdiff_t rowFloats,
        int nComponents,
        const MeasureOptions& options)
{
    return measureWith(nullptr, frames, frameCount, sources, width, height, rowFloats, nComponents, options);
}

// all the frames at once, on the edges of grid (a MeasureAccumulator's on the same frames)
inline SampleStats
measureOnGrid(const LevelGrid& grid,
              const float* const* frames,
              int frameCount,
              const float* const* sources,
              int width,
              int height,
              std::ptrdiff_t rowFloats,
              int nComponents,
              const MeasureOptions& options)
{
    return measureWith(&grid, frames, frameCount, sources, width, height, rowFloats, nComponents, options);
}

// The largest relative difference found, and where.
struct Difference
{
    double largest = 0.;
    std::string where;
};

inline void
note(Difference& d,
     double a,
     double b,
     double scale,
     const std::string& where)
{
    if ( std::isnan(a) || std::isnan(b) ) {
        if ( std::isnan(a) != std::isnan(b) ) {
            d.largest = std::numeric_limits<double>::infinity();
            d.where = where + " (NaN in one only)";
        }

        return;
    }
    const double rel = std::fabs(a - b) / std::max( { std::fabs(a), scale, 1e-300 } );
    if (rel > d.largest) {
        d.largest = rel;
        d.where = where;
    }
}

// The largest difference between the statistics, relative to their scales; false if the bins or counts differ.
inline bool
compareStats(const SampleStats& ref,
             const SampleStats& got,
             Difference& d)
{
    if ( ref.levels.size() != got.levels.size() ) {
        return false;
    }
    double levelScale = 0.;
    for (const LevelStats& l : ref.levels) {
        for (double v : l.level) {
            levelScale = std::max(levelScale, std::fabs(v));
        }
    }
    for (std::size_t i = 0; i < ref.levels.size(); ++i) {
        const LevelStats& a = ref.levels[i];
        const LevelStats& b = got.levels[i];
        if (a.pixelCount != b.pixelCount) {
            return false;
        }
        const std::string bin = "bin " + std::to_string(i) + " ";
        for (int c = 0; c < 3; ++c) {
            const std::string ch = "channel " + std::to_string(c) + " ";
            note(d, a.level[c], b.level[c], levelScale, bin + ch + "level");
            note(d, a.sigma[c], b.sigma[c], a.sigma[c], bin + ch + "sigma");
            note(d, a.skew[c], b.skew[c], 1., bin + ch + "skew");
            for (int e = 0; e < 3; ++e) {
                note(d, a.corr[c][e], b.corr[c][e], 1., bin + ch + "corr");
            }
            const double variance = a.sigma[c] * a.sigma[c];
            if ( (a.acovX[c].size() != b.acovX[c].size()) || (a.acovY[c].size() != b.acovY[c].size()) ||
                 (a.frameCorr[c].size() != b.frameCorr[c].size()) ) {
                return false;
            }
            for (std::size_t j = 0; j < a.acovX[c].size(); ++j) {
                note(d, a.acovX[c][j], b.acovX[c][j], variance, bin + ch + "acovX");
                note(d, a.acovY[c][j], b.acovY[c][j], variance, bin + ch + "acovY");
            }
            for (std::size_t j = 0; j < a.frameCorr[c].size(); ++j) {
                note(d, a.frameCorr[c][j], b.frameCorr[c][j], 1., bin + ch + "frameCorr " + std::to_string(j));
            }
        }
    }

    return true;
}

} // namespace SxGrainMeasureRef

#endif // SX_TEST_SXGRAINMEASUREREF_H
