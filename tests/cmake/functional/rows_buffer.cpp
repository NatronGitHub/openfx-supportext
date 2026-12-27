// functional_rows_buffer: Rows' row buffer (OfxsFilterRowsRow, used where Transform3x3Sampling::rowsScratch is set)
// renders the pixels of Rows per pixel (ofxsFilterInterpolate2DRows), but for float rounding, through
// transform3x3InterpolateRow on the fake host of common/MockHost.h.
//
// What it checks, on a float RGBA source with values outside [0, 1], a few NaNs and infinite samples (blocks of +inf
// and -inf, a checker of both, and +inf, -inf pairs, which each pass takes the limit of, OfxsFilterLimit), with Bilinear, Cubic and Lanczos4
// without and with Black Outside, Clamp (eFilterClampSourceRange), and the eFilterClampNegative modes: Clamp,
// Deringing, and both; and with Lanczos6 (whose radius is the table's) and Mitchell (its own table) in a few of these
// modes (Mode::few: without and with Black Outside, Clamp with it, and Deringing and Clamp with it):
// - affine transforms (a downscale by 3, a rotation by 20 degrees with a downscale by 2, a rotation by 70 degrees, whose
//   rows follow the source columns, and an upscale by 2): ofxsFilterInterpolate2DRows weighs each pixel by the product
//   of its two weights and the buffer weighs each column's sum, so a few values (at most kOrderDiffer of them) may
//   differ by the rounding of a float (at most kOrderUlps FLT_EPSILON, relative beyond 1). The passes of
//   eFilterClampNegative do the same sums in the same order, but the compiler may fuse a multiply and an add into one
//   FMA in one render and not in the other (GCC does by default with AVX2, -march=x86-64-v3), so they are held to the
//   same bounds rather than bit for bit;
// - perspectives: a downscale by 3 with a mild perspective, held to the bounds of affine transforms; and a keystone with
//   a horizon (in the few modes only), where the buffer draws the row's line once per row and the per-pixel render
//   draws it from each pixel, so the rounding of where it crosses a column can move a tap to the next table entry,
//   near the horizon: at most kPerspDiffer of the values differ, by at most kPerspMax;
// - Rows (compat) (OfxsFilterRowsCompatTraits) in the same cases with Cubic, Lanczos4 and Mitchell, its perspective
//   widths (the format is the output) and its cut of the edge included, and a translation and a skew, where it repeats
//   the edge along the row with Black Outside: held to the same bounds;
// - in every case, a NaN on one side only is a failure;
// - the phase of the column taps (ofxsFilterRowsPhase): floor(Q / n) from the reciprocal of n, for every n and Q of
//   both signs (n = 49 needs its upward correction: without it tableTaps reads past its phases, which the renders
//   here don't show, although they use n = 49);
// - Rows' aligned path (transform3x3RenderRowsAligned) on affine axis-aligned transforms, Cubic, Lanczos4 and Mitchell
//   in every mode (Rows (compat): Cubic and Lanczos4): it renders them, and its pixels are the row buffer's within a
//   few ulp (the same sums in the same order), on scales down along the rows and by 1/8, 1/32 and (Rows (compat))
//   1/50 over windows wider than its chunks of 256 pixels, most of them beyond the source, an upscale and a
//   translation;
// - with Cubic, in every mode: the arrays of the buffer kept from row to row (as Transform3x3Processor keeps them)
//   give the pixels of arrays made for each row; tiles (segments of the rows of 51 to 64 pixels, starting anywhere)
//   give the pixels of the whole rows; and rows rendered by 4 threads at once (each with its own arrays) give the
//   single-threaded pixels, bit for bit.
// NaNs are compared as equal to NaNs.
//
// Why: the buffer renders every Rows pixel of Transform3x3Plugin but those of motion blur (per pixel), and must give
// the per-pixel render, but for float rounding.
//
// Prints one line per case and mode, one per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#include "MockHost.h"
#include "SxCheck.h"
#include "SxNaN.h"

#include "ofxsFilter.h"
#include "ofxsTransform3x3Processor.h"

using OFX::Matrix3x3;

namespace {

// The bounds, each just above the largest difference measured on these cases with GCC 13 on x86-64 and Apple clang on
// arm64. In affine transforms, at most kOrderDiffer of the values may differ, each by at most kOrderUlps FLT_EPSILON
// (relative beyond 1): measured, 1.2e-4 and 1.3e-4 of the values by the order of the sums, by at most 6e-8 on values
// up to 1.5. The passes of eFilterClampNegative differ only with GCC at -march=x86-64-v3, by its fused multiply-adds:
// 4.6e-5 of the values, by at most 3e-8. In the keystone, at most kPerspDiffer of the values may differ (3.5e-4 with
// GCC, 4.1e-4 with Apple clang), by at most kPerspMax (6.35e-3 on both, near its horizon): taps that flip to the next
// table entry where the buffer's line of the row and the per-pixel derivatives round apart. Those flips move with the
// compiler and its fused multiply-adds, so these two bounds leave headroom for the compilers not measured (MSVC,
// MinGW).
constexpr double kOrderDiffer = 2e-4;
constexpr double kOrderUlps = 2;
constexpr double kPerspDiffer = 7e-4;
constexpr double kPerspMax = 1.2e-2;

double
rnd(unsigned int* state)
{
    *state = *state * 1664525u + 1013904223u;

    return (*state >> 8) / 16777216.;
}

struct Source
{
    int w, h;
    std::vector<float> data;
    SxMock::Props props;
    std::unique_ptr<OFX::Image> image;

    Source(int w_, int h_)
        : w(w_), h(h_), data( (size_t)w_ * h_ * 4 )
    {
        // rings, a checker, noise and a ramp, in about [-0.5, 1.5]
        unsigned int state = 12345u;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                float* p = &data[( (size_t)y * w + x ) * 4];
                const double r = std::sqrt( (x - 128.) * (x - 128.) + (y - 100.) * (y - 100.) );
                p[0] = (float)( 0.5 + std::sin(r * 0.4) );
                p[1] = (float)( (x ^ y) & 8 ? 1.5 : -0.5 );
                p[2] = (float)rnd(&state);
                p[3] = (float)( 0.25 + 0.5 * x / w );
            }
        }
        // a NaN pixel, and a 3 x 3 block of NaNs in one component
        data[( (size_t)60 * w + 70 ) * 4 + 0] = NAN;
        for (int y = 150; y < 153; ++y) {
            for (int x = 180; x < 183; ++x) {
                data[( (size_t)y * w + x ) * 4 + 2] = NAN;
            }
        }
        // infinite samples: blocks of +inf and -inf in component 0, a checker of both in 3, and +inf, -inf pairs in 1
        for (int y = 30; y < 90; ++y) {
            for (int x = 100; x < 140; ++x) {
                data[( (size_t)y * w + x ) * 4 + 0] = (x < 120) ? INFINITY : -INFINITY;
                data[( (size_t)y * w + x ) * 4 + 3] = ( (x / 3 + y / 3) & 1 ) ? INFINITY : -INFINITY;
            }
        }
        for (size_t p = 0; p < (size_t)w * h; ++p) {
            if (p % 23 == 7) {
                data[p * 4 + 1] = INFINITY;
            } else if (p % 23 == 8) {
                data[p * 4 + 1] = -INFINITY;
            }
        }
        SxMock::setImageProps(props, data.data(), OfxRectI{ 0, 0, w, h }, OfxRectI{ 0, 0, w, h },
                              kOfxImageComponentRGBA, kOfxBitDepthFloat, kOfxImagePreMultiplied, "source");
        image.reset( new OFX::Image( props.handle() ) );
    }
};

Matrix3x3
mul(const Matrix3x3& a,
    const Matrix3x3& b)
{
    Matrix3x3 r;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            double s = 0.;
            for (int k = 0; k < 3; ++k) {
                s += a(i, k) * b(k, j);
            }
            r(i, j) = s;
        }
    }

    return r;
}

// the homography that maps the unit square's corners (0,0) (1,0) (1,1) (0,1) to q
Matrix3x3
squareToQuad(const double q[8])
{
    const double x0 = q[0], y0 = q[1], x1 = q[2], y1 = q[3], x2 = q[4], y2 = q[5], x3 = q[6], y3 = q[7];
    const double dx1 = x1 - x2, dx2 = x3 - x2, dy1 = y1 - y2, dy2 = y3 - y2;
    const double sx = x0 - x1 + x2 - x3, sy = y0 - y1 + y2 - y3;
    const double d = dx1 * dy2 - dx2 * dy1;
    const double g = (sx * dy2 - dx2 * sy) / d, hh = (dx1 * sy - sx * dy1) / d;

    return Matrix3x3(x1 - x0 + g * x1, x3 - x0 + hh * x3, x0,
                     y1 - y0 + g * y1, y3 - y0 + hh * y3, y0,
                     g, hh, 1.);
}

Matrix3x3
rotation(double degrees,
         double scale,
         double size)
{
    // about the centre of a size x size output, onto the centre of the 256-pixel source
    const double a = degrees * OFXS_PI / 180.;
    const Matrix3x3 T1(1., 0., 128., 0., 1., 128., 0., 0., 1.);
    const Matrix3x3 R(std::cos(a), -std::sin(a), 0., std::sin(a), std::cos(a), 0., 0., 0., 1.);
    const Matrix3x3 S(scale, 0., 0., 0., scale, 0., 0., 0., 1.);
    const Matrix3x3 T0(1., 0., -size / 2., 0., 1., -size / 2., 0., 0., 1.);

    return mul( mul( mul(T1, R), S ), T0 );
}

struct Case
{
    const char* name;
    Matrix3x3 H; // output to source, in pixels
    int ow, oh;
    // a horizon in the output, near which the row's line rounds differently (the perspective bounds); checked in the
    // modes Mode::few only (its pixels near the horizon are slow per pixel)
    bool horizon = false;
    bool compatOnly = false; // checked with Rows (compat) only
};

std::vector<Case>
cases()
{
    std::vector<Case> c;
    c.push_back( { "scale 1/3", Matrix3x3(3., 0., 0.3, 0., 3., 0.7, 0., 0., 1.), 86, 86 } );
    c.push_back( { "rotation 20, scale 1/2", rotation(20., 2., 128.), 128, 128 } );
    c.push_back( { "rotation 70, scale 1/1.5", rotation(70., 1.5, 170.), 170, 170 } );
    c.push_back( { "upscale 2", Matrix3x3(0.5, 0., 0.25, 0., 0.5, 0., 0., 0., 1.), 256, 128 } );
    {
        const double q[8] = { 5., 2., 251., 10., 253., 250., 7., 254. };
        const Matrix3x3 S(1. / 86., 0., 0., 0., 1. / 86., 0., 0., 0., 1.);
        c.push_back( { "perspective 1/3", mul(squareToQuad(q), S), 86, 86 } );
    }
    {
        // a keystone whose horizon is in the output
        const double k[9] = { 0.8255638645163346, 0.020639096612908338, -5.035939573549639, -0.23371092638547672, 1.324361916184368,
                              -3.895182106424612, -0.013409992808071619, -0.002308456934537244, 1.0 };
        const double s = 2.;
        c.push_back( { "keystone", Matrix3x3(k[0], k[1], k[2] * s, k[3], k[4], k[5] * s, k[6] / s, k[7] / s, k[8]), 128, 128, true } );
    }
    // Rows (compat) repeats the edge along the row of these with Black Outside
    c.push_back( { "translation 0.3, 0.6", Matrix3x3(1., 0., -0.3, 0., 1., -0.6, 0., 0., 1.), 258, 258, false, true } );
    c.push_back( { "skew 0.3, 0.15", Matrix3x3(1., -0.3, 40., 0.15, 0.955, -10., 0., 0., 1.), 258, 258, false, true } );

    return c;
}

struct Mode
{
    const char* name;
    bool blackOutside;
    bool clamp;
    OFX::FilterClampEnum clampMode;
    bool clipNegative;
    bool few; // one of the few modes of Lanczos6, Mitchell and the keystone
};

const Mode kModes[] = {
    { "plain", false, false, OFX::FilterClampEnum::eFilterClampSourceRange, false, true },
    { "Black Outside", true, false, OFX::FilterClampEnum::eFilterClampSourceRange, false, true },
    { "Clamp", false, true, OFX::FilterClampEnum::eFilterClampSourceRange, false, false },
    { "Clamp, Black Outside", true, true, OFX::FilterClampEnum::eFilterClampSourceRange, false, true },
    { "Clamp (eFilterClampNegative)", false, false, OFX::FilterClampEnum::eFilterClampNegative, true, false },
    { "Deringing", false, true, OFX::FilterClampEnum::eFilterClampNegative, false, false },
    { "Deringing, Black Outside", true, true, OFX::FilterClampEnum::eFilterClampNegative, false, false },
    { "Deringing and Clamp", false, true, OFX::FilterClampEnum::eFilterClampNegative, true, false },
    { "Deringing and Clamp, Black Outside", true, true, OFX::FilterClampEnum::eFilterClampNegative, true, true },
};

typedef void (*RowFn)(const OFX::Transform3x3Sampling&, const Matrix3x3&, int, int, int, float*);

OFX::Transform3x3Sampling
sampling(const Source& src,
         const Mode& m,
         const Case& c,
         bool compat)
{
    OFX::Transform3x3Sampling s = { src.image.get(), src.image->getBounds(), m.blackOutside, true, m.clamp, false };
    s.rows = true;
    s.rowsCompat = compat;
    s.rowsFormat = compat;
    s.format = { 0, 0, c.ow, c.oh };
    s.clampMode = m.clampMode;
    s.clipNegative = m.clipNegative;

    return s;
}

// How a render gets its row buffer's arrays
enum class Arrays
{
    eNone, // per pixel
    eKept, // kept from row to row (the sampling's own, if it has some)
    ePerRow, // made for each row
};

// the rows [y1, y2) of the output, whole (tile 0) or in segments of 51 to 64 pixels that start anywhere
void
render(RowFn fn,
       const OFX::Transform3x3Sampling& s0,
       Arrays arrays,
       const Case& c,
       int y1,
       int y2,
       std::vector<float>* out,
       int tile = 0)
{
    OFX::OfxsFilterRowsScratch kept;
    OFX::Transform3x3Sampling s = s0;
    if (arrays != Arrays::eKept) {
        s.rowsScratch = nullptr;
    } else if (!s.rowsScratch) {
        s.rowsScratch = &kept;
    }
    for (int y = y1; y < y2; ++y) {
        OFX::OfxsFilterRowsScratch perRow;
        if (arrays == Arrays::ePerRow) {
            s.rowsScratch = &perRow;
        }
        float* row = out->data() + (size_t)y * c.ow * 4;
        if (tile <= 0) {
            fn(s, c.H, y, 0, c.ow, row);
        } else {
            int x = 0;
            int t = tile - (y % 7);
            while (x < c.ow) {
                const int x2 = (std::min)(c.ow, x + t);
                fn(s, c.H, y, x, x2, row + (size_t)x * 4);
                x = x2;
                t = (t == tile) ? tile - 13 : tile;
            }
        }
    }
}

bool
same(float a,
     float b)
{
    return ( std::memcmp( &a, &b, sizeof(float) ) == 0 ) || ( std::isnan(a) && std::isnan(b) );
}

bool
same(const std::vector<float>& a,
     const std::vector<float>& b)
{
    for (size_t i = 0; i < a.size(); ++i) {
        if ( !same(a[i], b[i]) ) {
            return false;
        }
    }

    return true;
}

template <OFX::FilterEnum filter>
void
checkFilter(const char* fname,
            const Source& src,
            bool allModes, // else the modes Mode::few only
            bool orders, // also the arrays made for each row, tiles and threads
            bool compat = false) // Rows (compat)
{
    const RowFn fn = &OFX::transform3x3InterpolateRow<float, 4, filter>;
    for (const Case& c : cases()) {
        if (c.compatOnly && !compat) {
            continue;
        }
        for (const Mode& m : kModes) {
            if ( !m.few && (!allModes || c.horizon) ) {
                continue;
            }
            const size_t n = (size_t)c.ow * c.oh * 4;
            const OFX::Transform3x3Sampling s = sampling(src, m, c, compat);
            std::vector<float> ref(n), buf(n);
            render(fn, s, Arrays::eNone, c, 0, c.oh, &ref);
            render(fn, s, Arrays::eKept, c, 0, c.oh, &buf);
            long differ = 0;
            long beyondOrder = 0; // values that differ by more than the rounding of the order of the sums
            long nanOneSide = 0; // values that are NaN on one side only: always a failure
            double maxDiff = 0.;
            for (size_t i = 0; i < n; ++i) {
                if ( std::isnan(ref[i]) != std::isnan(buf[i]) ) {
                    ++nanOneSide;
                }
                if ( !same(ref[i], buf[i]) ) {
                    if ( !( std::abs(ref[i] - buf[i]) <= kOrderUlps * FLT_EPSILON * (std::max)(1.f, std::abs(ref[i]) ) ) ) {
                        ++beyondOrder;
                    }
                    ++differ;
                    maxDiff = (std::max)( maxDiff, (double)std::abs(ref[i] - buf[i]) );
                }
            }
            const bool ok = (nanOneSide == 0) &&
                            ( c.horizon ? ( (differ <= kPerspDiffer * n) && (maxDiff <= kPerspMax) ) :
                              ( (differ <= kOrderDiffer * n) && (beyondOrder == 0) ) );
            std::printf("%s, %s, %s: %ld of %zu values differ, by up to %g (%ld NaN on one side)\n", fname, c.name, m.name, differ, n,
                        maxDiff, nanOneSide);
            std::fflush(stdout);
            if ( !SxCheck::count(ok) ) {
                std::printf("FAIL %s, %s, %s: the buffer differs from the per-pixel render beyond the bounds\n", fname, c.name, m.name);
            }
            if (!orders) {
                continue;
            }
            std::vector<float> perRow(n), tiled(n), threaded(n);
            render(fn, s, Arrays::ePerRow, c, 0, c.oh, &perRow);
            if ( !SxCheck::count(same(perRow, buf)) ) {
                std::printf("FAIL %s, %s, %s: the arrays kept from row to row give other pixels\n", fname, c.name, m.name);
            }
            render(fn, s, Arrays::eKept, c, 0, c.oh, &tiled, 64);
            if ( !SxCheck::count(same(tiled, buf)) ) {
                std::printf("FAIL %s, %s, %s: tiles differ from whole rows\n", fname, c.name, m.name);
            }
            {
                std::vector<std::thread> threads;
                for (int t = 0; t < 4; ++t) {
                    // interleaved bands of 3 rows, so that each thread's arrays go from row to row with gaps
                    threads.emplace_back([&, t]() {
                        OFX::OfxsFilterRowsScratch scratch;
                        OFX::Transform3x3Sampling st = s;
                        st.rowsScratch = &scratch;
                        for (int y = 3 * t; y < c.oh; y += 12) {
                            render( fn, st, Arrays::eKept, c, y, (std::min)(y + 3, c.oh), &threaded );
                        }
                    });
                }
                for (std::thread& th : threads) {
                    th.join();
                }
            }
            if ( !SxCheck::count(same(threaded, buf)) ) {
                std::printf("FAIL %s, %s, %s: 4 threads differ from one\n", fname, c.name, m.name);
            }
        }
    }
}

// The output rows of transform3x3RenderRowsAligned, into a window's pixels
struct WindowOutput
    : public OFX::OfxsFilterPrefilterOutput
{
    OfxRectI window;
    std::vector<float> pixels;

    explicit WindowOutput(const OfxRectI& w)
        : window(w), pixels( (size_t)(w.x2 - w.x1) * (w.y2 - w.y1) * 4, -7.f )
    {
    }

    void row(int y,
             int x1,
             int x2,
             const float* p) override
    {
        std::copy( p, p + (size_t)(x2 - x1) * 4, pixels.begin() + ( (size_t)(y - window.y1) * (window.x2 - window.x1) + (x1 - window.x1) ) * 4 );
    }

    bool abort() override
    {
        return false;
    }
};

// Rows' aligned path (transform3x3RenderRowsAligned, affine axis-aligned transforms): it renders them (returns true),
// and gives the row buffer's pixels (transform3x3InterpolateRow with the arrays kept from row to row) within a few ulp
// (SxNaN::kFewUlps; every NaN as one value), in
// every mode: a scale down along the rows by 3.5 and up across them, scales by 1/8, 1/32 and, with Rows (compat), 1/50
// (beyond 48: Rows (compat) reads the next entries) over windows of 310 pixels, more than one chunk of the path, most of them beyond the
// source (black with Black Outside; Rows (compat) cuts the edge), an upscale by 2 with a flip, and a translation by a
// fraction of a pixel (where Rows (compat) repeats the edge along the row with Black Outside); with Rows and Rows
// (compat)
template <OFX::FilterEnum filter>
void
checkAligned(const char* fname,
             const Source& src,
             bool compat)
{
    const struct
    {
        const char* name;
        Matrix3x3 H;
        OfxRectI window;
        bool compatOnly; // Rows beyond 48 computes every pixel's taps: seconds, for a path that 1/32 covers
    } aligned[] = {
        { "1/3.5 along the rows, 1/0.7 across", Matrix3x3(3.5, 0., 1.25, 0., 0.7, 0.5, 0., 0., 1.), { -3, -2, 80, 30 }, false },
        { "1/8, 310 pixels wide", Matrix3x3(8., 0., -20., 0., 8., -12., 0., 0., 1.), { -10, -4, 300, 40 }, false },
        // (11 rows: one centred below the source's row 0, eight inside it, and two centred beyond its last row,
        // which their filters still reach)
        { "1/32, 310 pixels wide", Matrix3x3(32., 0., 3., 0., 32., -5., 0., 0., 1.), { -10, -1, 300, 10 }, false },
        { "1/50, 310 pixels wide", Matrix3x3(50., 0., 3., 0., 50., -5., 0., 0., 1.), { -10, -3, 300, 8 }, true },
        { "upscale 2, flipped", Matrix3x3(-0.5, 0., 200.25, 0., 0.5, 3., 0., 0., 1.), { 0, 0, 300, 20 }, false },
        { "translation 0.3, -0.4", Matrix3x3(1., 0., 0.3, 0., 1., -0.4, 0., 0., 1.), { -4, 200, 270, 262 }, false },
    };
    for (const auto& a : aligned) {
        if (a.compatOnly && !compat) {
            continue;
        }
        for (const Mode& m : kModes) {
            const Case c = { a.name, a.H, a.window.x2 - a.window.x1, a.window.y2 - a.window.y1 };
            OFX::Transform3x3Sampling s = sampling(src, m, c, compat);
            WindowOutput out(a.window);
            const bool ran = OFX::transform3x3RenderRowsAligned<float, 4, filter>(s, a.H, a.window, out);
            OFX::OfxsFilterRowsScratch kept;
            s.rowsScratch = &kept;
            std::vector<float> buf( out.pixels.size() );
            for (int y = a.window.y1; y < a.window.y2; ++y) {
                OFX::transform3x3InterpolateRow<float, 4, filter>(s, a.H, y, a.window.x1, a.window.x2,
                                                                 buf.data() + (size_t)(y - a.window.y1) * c.ow * 4);
            }
            // within a few ulp: the same sums in the same order, which the compiler may contract differently
            long differ = 0;
            for (size_t i = 0; i < buf.size(); ++i) {
                differ += (SxNaN::firstBeyondUlps(&buf[i], &out.pixels[i], 1, SxNaN::kFewUlps) == 0) ? 1 : 0;
            }
            std::printf("%s, aligned path, %s, %s: %s, %ld of %zu values differ from the row buffer by more than %g ulp "
                        "(largest %g)\n", fname, a.name, m.name, ran ? "rendered" : "NOT RENDERED", differ, buf.size(), SxNaN::kFewUlps,
                        SxNaN::largestUlps( buf.data(), out.pixels.data(), buf.size() ) );
            if ( !SxCheck::count(ran && !differ) ) {
                std::printf("FAIL %s, aligned path, %s, %s: %s\n", fname, a.name, m.name,
                            ran ? "it differs from the row buffer" : "the transform is not rendered by the aligned path");
            }
        }
    }
}

// ofxsFilterRowsPhase: q = floor(Q / n) and p = Q - q n in [0, n), from 1. / n, for every n of the tables (1 to 64)
// and Q of both signs: about 0, the multiples of n (n = 49 needs the correction upwards there), and up to the 1e9
// that tableTaps allows
void
checkPhase()
{
    long wrong = 0, checked = 0;
    for (int n = 1; n <= OFX::kOfxsFilterRowsTable; ++n) {
        const double inverse = 1. / n;
        const auto check = [&](long long Q) {
            if ( (Q <= -1000000000LL) || (Q >= 1000000000LL) ) {
                return;
            }
            int q, p;
            OFX::ofxsFilterRowsPhase( (int)Q, n, inverse, &q, &p );
            long long qr = Q / n;
            if ( (Q % n) < 0 ) {
                --qr;
            }
            ++checked;
            if ( (q != qr) || (p != Q - qr * n) || (p < 0) || (p >= n) ) {
                if (++wrong <= 5) {
                    std::printf("FAIL phase: Q %lld, n %d: q %d, p %d, not %lld, %lld\n", Q, n, q, p, qr, Q - qr * n);
                }
            }
        };
        for (long long Q = -3000; Q <= 3000; ++Q) {
            check(Q);
        }
        for (long long k = 1; k < 1000000000LL / n; k = k * 3 + 1) {
            for (long long d = -1; d <= 1; ++d) {
                check(k * n + d);
                check(-k * n + d);
            }
        }
    }
    std::printf("phases: %ld of %ld quotients wrong\n", wrong, checked);
    if ( !SxCheck::count(wrong == 0) ) {
        std::printf("FAIL phase: ofxsFilterRowsPhase differs from floor(Q / n)\n");
    }
}

} // namespace

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    checkPhase();
    const Source src(256, 256);
    checkFilter<OFX::eFilterBilinear>("Bilinear", src, true, false);
    checkFilter<OFX::eFilterCubic>("Cubic", src, true, true);
    checkFilter<OFX::eFilterLanczos4>("Lanczos4", src, true, false);
    checkFilter<OFX::eFilterLanczos6>("Lanczos6", src, false, false);
    checkFilter<OFX::eFilterMitchell>("Mitchell", src, false, false);
    checkFilter<OFX::eFilterCubic>("Cubic (compat)", src, true, true, true);
    checkFilter<OFX::eFilterLanczos4>("Lanczos4 (compat)", src, false, false, true);
    checkFilter<OFX::eFilterMitchell>("Mitchell (compat)", src, false, false, true);
    checkAligned<OFX::eFilterCubic>("Cubic", src, false);
    checkAligned<OFX::eFilterLanczos4>("Lanczos4", src, false);
    checkAligned<OFX::eFilterMitchell>("Mitchell", src, false);
    checkAligned<OFX::eFilterCubic>("Cubic (compat)", src, true);
    checkAligned<OFX::eFilterLanczos4>("Lanczos4 (compat)", src, true);
    return SxCheck::summary("rows buffer");
}
