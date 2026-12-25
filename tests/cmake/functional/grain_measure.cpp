// functional_grain_measure: the one-read measurement of ofxsGrainFit.h: LevelGrid, the cells of the level value that
// measure() bins on.
//
// What it checks:
// - LevelGrid: over sequences of ranges that grow upwards, downwards, both ways, from a single value, by a factor of
//   10^12 at once, at magnitudes from 1e-6 to 1e30 and below 0: the width is a power of 2, the range fits the cells and
//   a grid twice finer would not hold it (the width is the finest that fits, or 2^-40 times the first range's
//   magnitude); the smallest value is in cell 0; every value included before keeps its cell through map() (the same
//   cell as cell() gives in the new grid), exactly; and the bins' edges, snapped to cell boundaries, are within half a
//   cell of lo + k (hi - lo) / bins, each bin a run of whole cells in increasing order, empty only where bins are
//   narrower than a cell (a range of one value: one bin).
// - MeasureAccumulator, frame by frame, against SxGrainMeasureRef::measureOnGrid(), the measurement of all the frames
//   at once on the accumulator's snapped edges, on random samples of 1 to 6 frames (with a source and with a local
//   mean, one level bin or 8, frame lags of 1 to 3 and of 0 or past the frames, NaN pixels, a minimum clamp, levels
//   that drift, or grow 3 or 10 times per frame so that the cells double and pairs of distant cells, across the
//   strips' edges, end in one bin, and grain means large against the standard deviation, up to 100 against 0.003):
//   the bins and their pixel counts are the same, exactly; every statistic (levels, sigmas, skews, correlations,
//   autocovariances, frame correlations) is the same within kTolerance, relative to its scale (the largest level,
//   the channel's sigma, its variance for the autocovariances, 1 for the ratios), and a NaN frame correlation is NaN
//   in both; the largest difference is printed; measure() gives the accumulator's statistics;
// - a frame without an image (nullptr) gives the statistics of a frame of NaN pixels, which keeps the frame lags;
// - the peak memory of the accumulator (operator new replaced, counting the bytes allocated), with a source and with
//   a local mean, on strips whose pairs across the edges are pairs of distant cells: it grows by at most kPeakGrowth
//   from 4 to 256 frames, and by at most kPeakBytesPerPixelFrame per pixel and frame from 64 to 256 frames, where a
//   frame held would add 16 bytes per pixel; the peaks are printed.
// Why: measure() reads each frame once, so that a long sample needs the memory of a few frames, and bins the levels
// before it knows their whole range.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "SxCheck.h"
#include "SxGrainMeasureRef.h"

#include "ofxsGrainFit.h"

// grain_measure_alloc.cpp: the bytes allocated with operator new and not freed yet, and their peak since resetPeak()
namespace SxAllocation {
std::size_t live();
std::size_t peak();
void resetPeak();
} // namespace SxAllocation

namespace {
namespace GF = OFX::GrainFit;

constexpr int kCells = 256;
// the largest difference between the accumulator and the reference on its grid, relative to each statistic's scale
// (measured: 1.3e-11, on Apple clang and GCC 13, default and -march=x86-64-v3)
constexpr double kTolerance = 2e-11;
// the largest growth of the accumulator's peak memory from 4 to 256 frames, the pair cells that the later frames add
// (measured: 17 % with a local mean, 0 with a source), and per pixel and frame from 64 to 256 frames (measured: 0.11
// bytes with a local mean, 0 with a source)
constexpr double kPeakGrowth = 1.2;
constexpr double kPeakBytesPerPixelFrame = 0.5;

// A sample: strips of levels that move by drift per frame and grow by growth per frame (the level of frame f is
// times growth^f), a grain of amplitude amp (a box-filtered uniform noise, so that its lags correlate) plus offset,
// and NaN pixels at a rate of nanRate.
struct Case
{
    int width = 32;
    int height = 32;
    int frames = 1;
    bool withSource = true;
    GF::MeasureOptions options;
    std::vector<std::vector<float> > images; // RGBA
    std::vector<std::vector<float> > sources;
    std::string what;
};

Case
randomCase(std::uint32_t seed,
           int width,
           int height,
           int frames,
           bool withSource,
           int levelBins,
           double drift,
           double amp,
           double offset,
           double nanRate,
           double growth = 1.)
{
    Case k;
    k.width = width;
    k.height = height;
    k.frames = frames;
    k.withSource = withSource;
    k.options.levelBins = levelBins;
    k.options.frameLags = { 1, 2, 3, 0, frames };
    if (!withSource) {
        k.options.localMeanRadius = 3;
    }
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> u(-1., 1.);
    std::uniform_real_distribution<double> u01(0., 1.);
    const std::size_t plane = std::size_t(width) * std::size_t(height);
    for (int f = 0; f < frames; ++f) {
        std::vector<double> white(plane * 3);
        for (double& v : white) {
            v = u(rng);
        }
        std::vector<float> image(plane * 4), source(plane * 4);
        for (int y = 0; y < height; ++y) {
            const double level = (0.1 + 0.8 * double(y * 4 / height) / 4. + drift * f) * std::pow(growth, f);
            for (int x = 0; x < width; ++x) {
                const std::size_t p = std::size_t(y) * std::size_t(width) + std::size_t(x);
                for (int c = 0; c < 3; ++c) {
                    double g = 0.;
                    for (int dy = -1; dy <= 1; ++dy) {
                        for (int dx = -1; dx <= 1; ++dx) {
                            const int xx = std::clamp(x + dx, 0, width - 1);
                            const int yy = std::clamp(y + dy, 0, height - 1);
                            g += white[(std::size_t(yy) * std::size_t(width) + std::size_t(xx)) * 3 + std::size_t(c)];
                        }
                    }
                    const double l = level * (1. + 0.1 * c);
                    image[p * 4 + std::size_t(c)] = float(l + offset + amp * g / 9.);
                    source[p * 4 + std::size_t(c)] = float(l);
                }
                image[p * 4 + 3] = source[p * 4 + 3] = 1.f;
                if (u01(rng) < nanRate) {
                    image[p * 4 + std::size_t(f % 3)] = std::numeric_limits<float>::quiet_NaN();
                }
            }
        }
        k.images.push_back(image);
        k.sources.push_back(source);
    }
    char what[240];
    std::snprintf(what, sizeof(what),
                  "seed %u, %d x %d, %d frames, %s, %d bins, drift %g, growth %g, amp %g, offset %g, NaN %g", seed, width,
                  height, frames, withSource ? "source" : "local mean", levelBins, drift, growth, amp, offset, nanRate);
    k.what = what;

    return k;
}

std::vector<const float*>
pointers(const std::vector<std::vector<float> >& planes)
{
    std::vector<const float*> p;
    for (const std::vector<float>& v : planes) {
        p.push_back( v.data() );
    }

    return p;
}

// the cases that the measurements are compared on
std::vector<Case>
cases()
{
    std::vector<Case> all;
    std::uint32_t seed = 1;
    for (bool withSource : { true, false }) {
        for (int frames : { 1, 2, 3, 6 }) {
            for (int bins : { 1, 8 }) {
                all.push_back( randomCase(seed++, 48, 40, frames, withSource, bins, 0.02, 0.05, 0., 0.01) );
                all.push_back( randomCase(seed++, 23, 61, frames, withSource, bins, 0., 0.02, 0., 0.) );
                // a grain mean large against its sigma, the shift that the merges correct
                all.push_back( randomCase(seed++, 37, 29, frames, withSource, bins, 0.05, 0.001, 0.3, 0.02) );
                // a range that grows 10 times per frame: the cells double, and pairs of distant cells (across the
                // strips' edges) end in one bin
                all.push_back( randomCase(seed++, 40, 48, frames, withSource, bins, 0., 0.03, 0., 0., 10.) );
            }
        }
    }
    // a grain mean of 100 against a sigma of about 0.003, with cells that double: the pair sums stay centred on
    // the cells' references through the regrids
    for (bool withSource : { true, false }) {
        all.push_back( randomCase(seed++, 40, 48, 3, withSource, 8, 0., 0.01, 100., 0., 3.) );
    }
    Case k = randomCase(seed++, 64, 64, 3, true, 8, 0.03, 0.05, 0., 0.);
    k.options.minimum = { 0.3, 0.3, 0.3 };
    k.what += ", minimum 0.3";
    all.push_back(k);

    return all;
}

// the grid's invariants after the ranges so far, and that the values before keep their cells
void
checkGrid(const GF::LevelGrid& grid,
          const GF::LevelGrid& before,
          const std::vector<double>& values,
          const std::vector<double>& fresh,
          double floorWidth,
          const std::string& what)
{
    int exponent = 0;
    const double mantissa = std::frexp(grid.width(), &exponent);
    SxCheck::check(mantissa == 0.5, what + ": the width is a power of 2");
    const double lo = grid.lo();
    const double hi = grid.hi();
    SxCheck::check(grid.cell(lo) == 0 && grid.cell(hi) < kCells, what + ": the range fits, from cell 0");
    const double finer = grid.width() / 2.;
    // (or the width is the floor that the first range gives, 2^-40 times its magnitude)
    const bool finest = std::floor(hi / finer) - std::floor(lo / finer) >= kCells || grid.width() <= floorWidth;
    SxCheck::check(finest, what + ": a grid twice finer would not hold the range");
    bool kept = true;
    for (double v : values) {
        const int c = grid.cell(v);
        kept = kept && c >= 0 && c < kCells && grid.map(before, before.cell(v)) == c;
    }
    for (double v : fresh) {
        const int c = grid.cell(v);
        kept = kept && c >= 0 && c < kCells;
    }
    SxCheck::check(kept, what + ": every value keeps its cell through map()");
    for (int bins : { 1, 3, 8 }) {
        const std::vector<int> bin = grid.bins(bins);
        bool runs = true;
        for (int i = 1; i < kCells; ++i) {
            runs = runs && bin[std::size_t(i)] >= bin[std::size_t(i - 1)];
        }
        bool near = true;
        if (bins > 1 && hi - lo > 1e-12 * std::max( 1., std::fabs(hi) ) ) {
            for (int i = 0; i < kCells; ++i) {
                // the boundary below cell i is the snapped edge of the bins after bin[i - 1] (0 below cell 0) up to
                // bin[i] (more than one when bins narrower than a cell leave one empty)
                for (int k = (i > 0 ? bin[std::size_t(i - 1)] : 0) + 1; k <= bin[std::size_t(i)]; ++k) {
                    const double edge = double(grid.origin() + i) * grid.width();
                    const double exact = lo + k * (hi - lo) / bins;
                    near = near && std::fabs(edge - exact) <= grid.width() / 2.;
                }
            }
            // every bin has cells, unless the range spans fewer cells than bins (at the floor width)
            near = near &&
                   (bin[std::size_t( grid.cell(hi) )] == bins - 1 || hi - lo < bins * grid.width());
        } else {
            near = std::all_of(bin.begin(), bin.end(), [](int b) { return b == 0; });
        }
        SxCheck::check(runs && near, what + ": " + std::to_string(bins) + " bins of whole cells, within half a cell");
    }
}

void
checkLevelGrid()
{
    const std::vector<std::vector<std::pair<double, double> > > sequences = {
        { { 0.2, 0.3 }, { 0.25, 0.9 }, { 0.2, 1.7 } }, // upwards
        { { 0.2, 0.3 }, { 0.1, 0.25 }, { -0.4, 0.3 } }, // downwards
        { { 0.5, 0.5 }, { 0.4, 0.6 }, { -1., 2. }, { -30., 0. } }, // from a single value, both ways
        { { 1., 1. + 1e-12 }, { 0., 2. } }, // a factor of 10^12 at once
        { { 1e-6, 2e-6 }, { 0., 1e-5 } },
        { { 1e30, 1.0001e30 }, { 0.9e30, 1.1e30 } },
        { { -5., -4.99 }, { -5.1, -4.95 }, { -6., -3. } },
    };
    std::mt19937 rng(3);
    for (std::size_t s = 0; s < sequences.size(); ++s) {
        GF::LevelGrid grid(kCells);
        std::vector<double> values;
        double floorWidth = 0.;
        for (std::size_t r = 0; r < sequences[s].size(); ++r) {
            const auto range = sequences[s][r];
            const GF::LevelGrid before = grid;
            grid.include(range.first, range.second);
            std::uniform_real_distribution<double> u(range.first, range.second);
            std::vector<double> fresh = { range.first, range.second };
            for (int i = 0; i < 200; ++i) {
                fresh.push_back( u(rng) );
            }
            if (r == 0) {
                const double magnitude = std::max( { std::fabs(range.first), std::fabs(range.second), 1. } );
                floorWidth = std::ldexp(1., std::ilogb(magnitude) - 40);
            }
            checkGrid(grid, before, values, fresh, floorWidth,
                      "sequence " + std::to_string(s) + ", range " + std::to_string(r));
            values.insert( values.end(), fresh.begin(), fresh.end() );
        }
        const GF::LevelGrid before = grid;
        SxCheck::check(!grid.include(grid.lo(), grid.hi()) && grid.width() == before.width() &&
                       grid.origin() == before.origin(),
                       "sequence " + std::to_string(s) + ": a range within, no change");
    }
}

// the accumulator of a case's frames (frame f nullptr where missing[f])
GF::MeasureAccumulator
accumulate(const Case& k,
           const std::vector<bool>& missing = std::vector<bool>())
{
    GF::MeasureAccumulator acc(k.width, k.height, std::ptrdiff_t(k.width) * 4, 4, k.withSource, k.options);
    for (int f = 0; f < k.frames; ++f) {
        const bool none = std::size_t(f) < missing.size() && missing[std::size_t(f)];
        acc.addFrame(none ? nullptr : k.images[std::size_t(f)].data(),
                     k.withSource ? k.sources[std::size_t(f)].data() : nullptr);
    }

    return acc;
}

// The accumulator against the reference on the accumulator's grid, and measure() against the accumulator.
void
checkAccumulator(SxGrainMeasureRef::Difference& overall)
{
    for (const Case& k : cases()) {
        const std::vector<const float*> frames = pointers(k.images);
        const std::vector<const float*> sources = pointers(k.sources);
        const float* const* src = k.withSource ? sources.data() : nullptr;
        const std::ptrdiff_t row = std::ptrdiff_t(k.width) * 4;
        const GF::MeasureAccumulator acc = accumulate(k);
        const GF::SampleStats got = acc.stats();
        const GF::SampleStats ref = SxGrainMeasureRef::measureOnGrid(acc.grid(), frames.data(), k.frames, src, k.width,
                                                                     k.height, row, 4, k.options);
        SxGrainMeasureRef::Difference d;
        const bool same = SxGrainMeasureRef::compareStats(ref, got, d);
        SxCheck::check(same && !ref.levels.empty(), k.what + ": the same bins and pixel counts");
        if ( !SxCheck::count(d.largest <= kTolerance) ) {
            std::printf("FAIL: %s: %s differs by %.3g relative\n", k.what.c_str(), d.where.c_str(), d.largest);
        }
        if (d.largest > overall.largest) {
            overall = d;
            overall.where = k.what + ": " + d.where;
        }
        SxGrainMeasureRef::Difference m;
        const GF::SampleStats measured = GF::measure(frames.data(), k.frames, src, k.width, k.height, row, 4,
                                                     k.options);
        SxCheck::check(SxGrainMeasureRef::compareStats(got, measured, m) && m.largest == 0.,
                       k.what + ": measure() is the accumulator");
    }
}

// A frame without an image (nullptr) is a frame of NaN pixels: the frame lags stay lags in time.
void
checkMissingFrame()
{
    const Case k = randomCase(77, 40, 36, 4, true, 4, 0.01, 0.05, 0., 0.);
    std::vector<float> nanPlane(k.images[0].size(), std::numeric_limits<float>::quiet_NaN());
    std::vector<const float*> withNaN = pointers(k.images);
    withNaN[1] = nanPlane.data();
    const std::vector<const float*> sources = pointers(k.sources);
    const GF::MeasureAccumulator acc = accumulate(k, { false, true, false, false });
    const GF::SampleStats ref = SxGrainMeasureRef::measureOnGrid(acc.grid(), withNaN.data(), k.frames, sources.data(),
                                                                 k.width, k.height, std::ptrdiff_t(k.width) * 4, 4,
                                                                 k.options);
    SxGrainMeasureRef::Difference d;
    const bool same = SxGrainMeasureRef::compareStats(ref, acc.stats(), d);
    SxCheck::check(same && d.largest <= kTolerance,
                   "a frame without an image: the statistics of a frame of NaN pixels");
}
// The peak memory of the accumulator stays bounded as the frame count grows: frames of 64 x 64 pixels with frame lags
// of 1 and 2 and lags up to 16, on a plate whose levels drift, measured over 4, 64 and 256 frames (the frames
// themselves are allocated before). The pair tables of 34 lags dominate it (about 24 MB); the map of the pairs of
// distant cells grows as the levels move to new cells, up to the cells' count squared, and the regrids collapse it.
void
checkPeakMemory()
{
    const int width = 64;
    const int height = 64;
    for (bool withSource : { true, false }) {
        Case k = randomCase(91, width, height, 256, withSource, 8, 0., 0.05, 0., 0.01);
        k.options.frameLags = { 1, 2 };
        k.options.maxLag = 16;
        std::vector<std::size_t> peaks;
        for (int frames : { 4, 64, 256 }) {
            Case part = k;
            part.frames = frames;
            const std::size_t before = SxAllocation::live();
            SxAllocation::resetPeak();
            {
                const GF::MeasureAccumulator acc = accumulate(part);
                const GF::SampleStats stats = acc.stats();
                SxCheck::check(!stats.levels.empty(), "peak memory: levels measured");
            }
            peaks.push_back(SxAllocation::peak() - before);
            std::printf("peak memory, %s, %d frames of %d x %d: %zu bytes (%.1f per pixel)\n",
                        withSource ? "source" : "local mean", frames, width, height, peaks.back(),
                        double( peaks.back() ) / (double(width) * height));
        }
        // (all the frames at once would hold 80 bytes per pixel and frame: 84 MB at 256 frames)
        const std::string what = std::string("peak memory, ") + (withSource ? "source" : "local mean");
        SxCheck::check(double(peaks[2]) <= kPeakGrowth * double(peaks[0]) && peaks[1] <= peaks[2],
                       what + ": bounded from 4 to 256 frames");
        const double perPixelFrame = double(peaks[2] - peaks[1]) / (192. * width * height);
        std::printf("%s: %.3g bytes per pixel and frame from 64 to 256 frames\n", what.c_str(), perPixelFrame);
        SxCheck::check(perPixelFrame <= kPeakBytesPerPixelFrame, what + ": no growth per frame from 64 to 256 frames");
    }
}
} // namespace

int
main()
{
    checkLevelGrid();
    SxGrainMeasureRef::Difference overall;
    checkAccumulator(overall);
    checkMissingFrame();
    checkPeakMemory();
    std::printf("largest relative difference to the reference on the same grid: %.3g (%s)\n", overall.largest,
                overall.where.c_str());

    return SxCheck::summary("grain measure");
}
