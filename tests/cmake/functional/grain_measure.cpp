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
// Why: measure() reads each frame once, so it bins the levels before it knows their whole range.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "SxCheck.h"

#include "ofxsGrainFit.h"

namespace {
namespace GF = OFX::GrainFit;

constexpr int kCells = 256;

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
} // namespace

int
main()
{
    checkLevelGrid();

    return SxCheck::summary("grain measure");
}
