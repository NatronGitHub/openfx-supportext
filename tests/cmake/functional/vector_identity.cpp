// functional_vector_identity: the float RGBA vector kernel of ofxsFilterInterpolate2D (OfxsFilterD4, ofxsFilter.h)
// gives the per-channel doubles' output within SxNaN::kFewUlps units in the last place, with this compiler and its flags.
//
// What it checks: this program is built twice with the same flags, once as is and once with OFXS_FILTER_NO_D4
// (the per-channel doubles); each writes its renders to a file (vector_identity <file>) and prints one line per
// render, and vector_identity.cmake checks that the lines are the same and runs "vector_identity compare <vector
// file> <scalar file>", which compares the renders value by value. Each render is a 48 x 40 float RGBA window
// rendered by transform3x3InterpolateRow, the kernel of Transform3x3Processor's per-pixel rows, for one case:
// - every filter (Impulse to Sinc4), with and without Clamp and Black Outside;
// - a rotation, a perspective, an upscale, a rotation scaled down by 2.5 and one scaled down by 24, rendered with
//   Downscale Filtering Supersampling, Exact (the prefilter, and the plain interpolation where it doesn't scale
//   down), Feline and Rows;
// - a random source, and one with -0, NaN and +-inf samples.
// The motion blur and the masked renders call the same kernel. The first line says whether the vector type is
// enabled ("vector 1"), so that a CI job can require it (SX_REQUIRE_VECTOR_KERNEL).
//
// Why: the plug-ins' output must not depend on whether the vector type is enabled beyond rounding. Each lane
// computes the scalar code's expression, but the compiler may fuse the multiply-adds of the two differently (GCC
// contracts across statements by default; clang within them), so they agree within a few ulp, not bit for bit. A
// wrong tap or weight in one of them differs by far more. -0 and +0 are equal, every NaN matches every NaN, and an
// infinity only itself (SxNaN::firstBeyondUlps).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "MockHost.h"
#include "SxNaN.h"

#include "ofxsFilter.h"
#include "ofxsTransform3x3Processor.h"

namespace {

// a float RGBA image of the fake host, its bounds and RoD b
struct Image
{
    std::vector<float> data;
    SxMock::Props props;
    std::unique_ptr<OFX::Image> image;

    Image(const OfxRectI& b,
          bool special)
        : data( static_cast<size_t>(b.x2 - b.x1) * (b.y2 - b.y1) * 4 )
    {
        std::uint32_t h = 12345;
        for (size_t i = 0; i < data.size(); ++i) {
            h = h * 1103515245u + 12345u;
            data[i] = ( (h >> 8) & 0xffff ) / 32768.f - 0.5f;
            if ( special && (i % 37 == 5) ) {
                const float s[4] = { -0.f, NAN, INFINITY, -INFINITY };
                data[i] = s[(i / 37) % 4];
            }
        }
        SxMock::setImageProps(props, data.data(), b, b,
                              kOfxImageComponentRGBA, kOfxBitDepthFloat, kOfxImagePreMultiplied, "image");
        image.reset( new OFX::Image( props.handle() ) );
    }
};

// the inverse transform (output to source) x' = a x + b y + tx, y' = c x + d y + ty, w' = p x + q y + 1
OFX::Matrix3x3
inverse(double a,
          double b,
          double tx,
          double c,
          double d,
          double ty,
          double p = 0.,
          double q = 0.)
{
    OFX::Matrix3x3 m;
    m(0,0) = a; m(0,1) = b; m(0,2) = tx;
    m(1,0) = c; m(1,1) = d; m(1,2) = ty;
    m(2,0) = p; m(2,1) = q; m(2,2) = 1.;

    return m;
}

const OfxRectI kWin = { -4, -4, 44, 36 };
const size_t kValues = static_cast<size_t>(kWin.x2 - kWin.x1) * (kWin.y2 - kWin.y1) * 4; // per render

// The renders of the files a and b (written by this program, vector and scalar), render by render: the renders that
// differ by more than SxNaN::kFewUlps are printed, with their first value beyond it; returns 1 if one does, or if
// the files differ in size
int
compare(const char* a,
        const char* b)
{
    const auto load = [](const char* name, std::vector<float>* v) {
        FILE* f = std::fopen(name, "rb");
        if (!f) {
            return false;
        }
        float buf[1024];
        size_t n;
        while ( ( n = std::fread(buf, sizeof(float), 1024, f) ) > 0 ) {
            v->insert(v->end(), buf, buf + n);
        }
        std::fclose(f);

        return true;
    };
    std::vector<float> va, vb;
    if ( !load(a, &va) || !load(b, &vb) || ( va.size() != vb.size() ) || (va.size() % kValues != 0) ) {
        std::printf("the renders' files are missing or of different sizes\n");

        return 1;
    }
    size_t differ = 0, exact = 0;
    double worst = 0.; // the largest difference (SxNaN::largestUlps)
    for (size_t r = 0; r < va.size() / kValues; ++r) {
        const float* x = &va[r * kValues];
        const float* y = &vb[r * kValues];
        const size_t i = SxNaN::firstBeyondUlps(x, y, kValues, SxNaN::kFewUlps);
        if (i != kValues) {
            if (++differ <= 10) {
                std::printf("render %zu differs beyond %g ulp at value %zu: vector %.9g, scalar %.9g\n", r, SxNaN::kFewUlps, i, x[i], y[i]);
            }
            continue;
        }
        const double d = SxNaN::largestUlps(x, y, kValues);
        worst = (std::max)(worst, d);
        exact += (d == 0.);
    }
    std::printf("vector kernel: %zu of %zu renders beyond %g ulp of the per-channel doubles, %zu without a difference, "
                "the largest difference %.3g ulp\n", differ, va.size() / kValues, SxNaN::kFewUlps, exact, worst);

    return differ ? 1 : 0;
}
} // namespace

int
main(int argc,
     char** argv)
{
    if ( (argc == 4) && (std::strcmp(argv[1], "compare") == 0) ) {
        return compare(argv[2], argv[3]);
    }
    if (argc != 2) {
        std::fprintf(stderr, "usage: vector_identity <renders file> | vector_identity compare <vector file> <scalar file>\n");

        return 2;
    }
    FILE* file = std::fopen(argv[1], "wb");
    if (!file) {
        return 1;
    }
    SxMock::install();
#ifdef OFXS_FILTER_HAS_D4
    std::printf("vector 1\n");
#else
    std::printf("vector 0\n");
#endif
    const OfxRectI srcB = { 0, 0, 40, 32 };
    const OfxRectI win = kWin;
    const double c = std::cos(0.3), s = std::sin(0.3);
    const OFX::Matrix3x3 transforms[] = {
        inverse(c, -s, 6., s, c, -5.),
        inverse(0.9 * c, -0.9 * s, 8., 0.9 * s, 0.9 * c, -6., 0.004, 0.002),
        inverse(0.6, 0., 3.3, 0., 0.7, 2.6),
        inverse(2.5 * c, -2.5 * s, 4., 2.5 * s, 2.5 * c, -30.),
        inverse(24. * c, -24. * s, 4., 24. * s, 24. * c, -30.),
    };
    for (bool special : { false, true }) {
        Image src(srcB, special);
        for (size_t t = 0; t < sizeof(transforms) / sizeof(transforms[0]); ++t) {
            for (int filter = OFX::eFilterImpulse; filter <= OFX::eFilterSinc4; ++filter) {
                OFX::Transform3x3Processor<float, 4, 1>::InterpolateRow row = NULL;
                if ( !OFX::ofxsFilterDispatch<OFX::eFilterSetSinc>(static_cast<OFX::FilterEnum>(filter), false, [&](auto f, auto /*c*/) {
                    row = &OFX::transform3x3InterpolateRow<float, 4, decltype(f)::value>;
                }) ) {
                    return 1; // (every filter is known)
                }
                for (int k = 0; k < 16; ++k) {
                    const bool clamp = k & 1, blackOutside = k & 2;
                    const int downscale = k / 4; // Supersampling, Exact, Feline, Rows
                    OFX::Transform3x3Sampling smp = { src.image.get(), srcB, blackOutside, downscale != 0,
                                                      clamp && OFX::ofxsFilterUsesClamp( static_cast<OFX::FilterEnum>(filter) ), downscale == 2 };
                    smp.rows = (downscale == 3);
                    std::vector<float> out( static_cast<size_t>(win.x2 - win.x1) * (win.y2 - win.y1) * 4 );
                    for (int y = win.y1; y < win.y2; ++y) {
                        row(smp, transforms[t], y, win.x1, win.x2, &out[static_cast<size_t>(y - win.y1) * (win.x2 - win.x1) * 4]);
                    }
                    std::printf("source %d transform %d filter %d Clamp %d Black Outside %d Downscale %d\n", static_cast<int>(special),
                                static_cast<int>(t), filter, static_cast<int>(clamp), static_cast<int>(blackOutside), downscale);
                    if (std::fwrite(out.data(), sizeof(float), out.size(), file) != out.size()) {
                        return 1;
                    }
                }
            }
        }
    }

    return (std::fclose(file) == 0) ? 0 : 1;
}
