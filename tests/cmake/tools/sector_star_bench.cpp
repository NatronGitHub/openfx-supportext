// sector_star_bench: the speed of ofxsSectorStar.h's sinusoidal star on an SD frame, and its values, to compare
// two versions of the header (#460).
//
//   sector_star_bench speed [rounds [step]]   seconds per frame for 144, 4000, 20000 and 100000 cycles (3 rounds
//                                             by default, the median): CSV "speed;cycles;median_s;min_s;max_s;rounds"
//   sector_star_bench dump <file> [step]      the frames' pixels, as raw doubles, for each number of cycles in
//                                             turn, and the time of each frame (one round of speed)
//   sector_star_bench compare <a> <b> [step]  the largest difference between two dumps, per number of cycles:
//                                             CSV "compare;cycles;max_abs;pixels_differing"
//
// The frame: 720 x 486, one thread, the star centred, rMax = 240, rMin = 0, mean 0.5, amplitude 0.5, unit
// pixels (meanOverRow with an aperture of 1). With a step above 1, only every step-th row is computed, and the
// time per frame is that of those rows times the step (an old header takes minutes per frame at 100000 cycles).
// Build the tool once with each header (it uses only the public API) and compare their dumps.
// Built by tests/cmake on demand (target sector_star_bench), not by default nor run by its tests.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "ofxsSectorStar.h"

namespace {
namespace SS = OFX::SectorStar;
struct FileClose
{
    void operator()(std::FILE* f) const { std::fclose(f); }
};
using File = std::unique_ptr<std::FILE, FileClose>;

constexpr int kWidth = 720;
constexpr int kHeight = 486;
constexpr int kCycles[4] = { 144, 4000, 20000, 100000 };

std::vector<double>
frame(int cycles,
      int step)
{
    SS::Params p;
    p.cycles = cycles;
    p.rMax = 240.;
    p.cx = 0.5 * kWidth;
    p.cy = 0.5 * kHeight;
    const double A[2][3] = { { 1., 0., 0. }, { 0., 1., 0. } };
    std::vector<double> out;
    for (int y = 0; y < kHeight; y += step) {
        out.resize(out.size() + kWidth);
        SS::meanOverRow(p, A, y, 0, kWidth, 1., &out[out.size() - kWidth]);
    }

    return out;
}

int
speed(int rounds,
      int step)
{
    for (int cycles : kCycles) {
        std::vector<double> t;
        for (int r = 0; r < rounds; ++r) {
            const auto t0 = std::chrono::steady_clock::now();
            const std::vector<double> f = frame(cycles, step);
            const auto t1 = std::chrono::steady_clock::now();
            t.push_back( step * std::chrono::duration<double>(t1 - t0).count() );
            if (f[0] != f[0]) { // keep the frame alive
                std::printf("NaN\n");
            }
        }
        std::sort( t.begin(), t.end() );
        std::printf("speed;%d;%.4f;%.4f;%.4f;%d\n", cycles, t[t.size() / 2], t.front(), t.back(), rounds);
        std::fflush(stdout);
    }

    return 0;
}

int
dump(const char* path,
     int step)
{
    File f(std::fopen(path, "wb"));
    if (!f) {
        std::printf("cannot write %s\n", path);

        return 1;
    }
    for (int cycles : kCycles) {
        const auto t0 = std::chrono::steady_clock::now();
        const std::vector<double> v = frame(cycles, step);
        const double t = step * std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("speed;%d;%.4f;%.4f;%.4f;1\n", cycles, t, t, t);
        std::fflush(stdout);
        std::fwrite(v.data(), sizeof(double), v.size(), f.get());
    }

    return std::fclose( f.release() ) == 0 ? 0 : 1;
}

int
compare(const char* pathA,
        const char* pathB,
        int step)
{
    const File a(std::fopen(pathA, "rb"));
    const File b(std::fopen(pathB, "rb"));
    if (!a || !b) {
        std::printf("cannot read the dumps\n");

        return 1;
    }
    const std::size_t n = static_cast<std::size_t>(kWidth) * ( (kHeight + step - 1) / step );
    std::vector<double> va(n), vb(n);
    for (int cycles : kCycles) {
        if ( (std::fread(va.data(), sizeof(double), n, a.get()) != n) || (std::fread(vb.data(), sizeof(double), n, b.get()) != n) ) {
            std::printf("short dump\n");

            return 1;
        }
        double worst = 0.;
        long differing = 0;
        for (std::size_t k = 0; k < n; ++k) {
            const double d = std::abs(va[k] - vb[k]);
            worst = std::max(worst, d);
            differing += va[k] != vb[k];
        }
        std::printf("compare;%d;%.3e;%ld\n", cycles, worst, differing);
    }
    return 0;
}
} // namespace

int
main(int argc,
     char** argv)
{
    const auto stepArg = [&](int k) { return argc > k ? std::max(1, std::atoi(argv[k]) ) : 1; };
    if ( (argc >= 2) && (argc <= 4) && (std::strcmp(argv[1], "speed") == 0) ) {
        return speed(argc >= 3 ? std::max(1, std::atoi(argv[2])) : 3, stepArg(3));
    }
    if ( (argc >= 3) && (argc <= 4) && (std::strcmp(argv[1], "dump") == 0) ) {
        return dump(argv[2], stepArg(3));
    }
    if ( (argc >= 4) && (argc <= 5) && (std::strcmp(argv[1], "compare") == 0) ) {
        return compare(argv[2], argv[3], stepArg(4));
    }
    std::printf("usage: sector_star_bench speed [rounds [step]] | dump <file> [step] | compare <a> <b> [step]\n");

    return 2;
}
