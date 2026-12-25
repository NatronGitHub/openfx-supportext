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
// - SxGrainMeasureRef::measure(), the reference that measures all the frames at once, is measure(): the same bins and
//   statistics within kCopyTolerance, on random samples of 1 to 6 frames (with a source and with a local mean, one
//   level bin or 8, NaN pixels, a minimum clamp, levels that drift or grow 10 times per frame, a grain whose mean is
//   large against its standard deviation).
// Why: measure() reads each frame once, so it bins the levels before it knows their whole range; the reference keeps
// the measurement of all the frames at once to compare with.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <cmath>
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

namespace {
namespace GF = OFX::GrainFit;

constexpr int kCells = 256;
// the largest difference between the reference and the code it copies, relative to each statistic's scale
constexpr double kCopyTolerance = 1e-12;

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

// SxGrainMeasureRef::measure() is the measure() it was copied from: the same statistics within kCopyTolerance.
void
checkReference()
{
    SxGrainMeasureRef::Difference overall;
    for (const Case& k : cases()) {
        const std::vector<const float*> frames = pointers(k.images);
        const std::vector<const float*> sources = pointers(k.sources);
        const float* const* src = k.withSource ? sources.data() : nullptr;
        const std::ptrdiff_t row = std::ptrdiff_t(k.width) * 4;
        const GF::SampleStats ref = SxGrainMeasureRef::measure(frames.data(), k.frames, src, k.width, k.height, row, 4,
                                                               k.options);
        const GF::SampleStats got = GF::measure(frames.data(), k.frames, src, k.width, k.height, row, 4, k.options);
        SxGrainMeasureRef::Difference d;
        const bool same = SxGrainMeasureRef::compareStats(ref, got, d);
        SxCheck::check(same && !ref.levels.empty() && d.largest <= kCopyTolerance,
                       k.what + ": the reference is measure()");
    }
}
} // namespace

int
main()
{
    checkLevelGrid();
    checkReference();

    return SxCheck::summary("grain measure");
}
