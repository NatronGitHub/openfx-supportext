// functional_rows_compat: Downscale Filtering's Rows (compat) against the reference host's renders, defects included
// (doc/filtering.md, "Rows (compat)").
//
// What it checks:
// - the render of Transform3x3 with Rows (compat) (transform3x3InterpolateRow, Black Outside, the Clamp of some
//   scenes), per pixel and through the row buffer (OfxsFilterRowsRow), against the reference's 32-bit float renders in
//   rows_compat.inc (Transform, CornerPin2D and openfx-misc's Card3D scenes; regenerate it with parity/rows_compat.py),
//   RGBA, within 1e-5, on scenes that show each of its differences from Rows (doc/filtering.md, "Rows (compat)"):
//   - Mitchell's table;
//   - the taps near a tie, rounded to single precision;
//   - the entries beyond a downscale of 48, per axis;
//   - the cut of the edge with Black Outside;
//   - the width across a row in perspective;
//   - the edge repeated along the row where a step along it is one source pixel (translations, a skew; not a
//     translation by whole pixels, a scale or a rotation);
// - the scenes that it does not reproduce (kResiduals in rows_compat.inc, each with its cause): strict expected
//   failures at 1e-5, each with a passing twin, the pixels allowed past 1e-5 and a bound on them, set just above the
//   deviation measured on macOS arm64 (Apple clang) and Linux x86-64 (GCC);
// - Rows itself on the same scenes, for information (it differs where the defects are);
// - non-finite samples (+inf, -inf, NaN, alone or side by side, rows_compat_inf.inc): Rows (compat) keeps its plain
//   sums, as the reference does (inf - inf is NaN, a negative lobe makes -inf), on the reference's red channel, per
//   pixel and through the row buffer, the same NaN or infinity or within 1e-5; where the reference reads a non-finite
//   sample at a weight of 0 (along the row with Bilinear and Cubic), it is NaN and Rows (compat) is not: those
//   scenes (kInfResiduals) are strict expected failures, each with a twin, exactly those pixels, all of them NaN in
//   the reference;
// - the rules on their own:
//   - Mitchell's table;
//   - the taps near a tie, in single precision;
//   - the entry of a tap, up to a downscale of 48 and beyond (the next entry, on and off a tie);
//   - the pixels that the cut renders (a pixel that only touches the grown source is black), and that they are one run
//     in each row (ofxsFilterRowsCompatRun); Box, which it doesn't cut, renders as Rows' Box;
//   - the transforms that repeat the edge.
//
// Why: Rows (compat) exists to render as the reference does, its defects included; functional_rows_reference checks
// the scenes that Rows renders as the reference.
//
// Prints one line per scene and per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

#include "MockHost.h"
#include "SxCheck.h"
#include "SxNaN.h"

#include "ofxsFilter.h"
#include "ofxsTransform3x3Processor.h"

namespace {

// The sources of the scenes, as the reference's Expression node makes them (x, y: the pixel; W, H: the format)
enum RowsCompatSource
{
    kRowsCompatRamps, // R = (x + 0.5) / W, G = (y + 0.5) / W, B = 1 at (W / 2, W / 2) and 0 elsewhere, A = 1
    kRowsCompatCard, // R = (x + 0.5) / W, G = (y + 0.5) / W, B = 0.5, A = 1 (on a crop: an opaque card)
    kRowsCompatChecker, // R = a checker of 4-pixel squares (0 and 1), G = (x + 0.5) / W, B = (y + 0.5) / H, A = 1
    kRowsCompatLine, // R = A = 1 on the column arg and 0 elsewhere, G = B = 0
    kRowsCompatPoint, // R = G = 1 at (arg, arg) and 0 elsewhere, B = 0, A = 1
    // openfx-misc's scenes (tests/nuke), with values out of [0, 1]; u = (x + 0.5) / 32, v = (y + 0.5) / 32:
    kRowsCompatWideRamps, // R = -1 + 4 u, G = -0.5 + 2.5 v, B = 1.5 - 2 u, A = 1
    kRowsCompatWideChecker, // c = the checker of 4-pixel squares: R = -0.25 + 1.75 c, G = 1 - 1.25 c, B = 0.5 c, A = 1
};

struct RowsCompatScene
{
    const char* name;
    const char* defect; // the defect it shows (doc/filtering.md)
    RowsCompatSource source;
    int arg;
    int w, h; // the format, and the source's extent
    double par;
    int rod[4]; // the source's RoD (a crop of the format), x1, y1, x2, y2
    OFX::FilterEnum filter;
    bool clamp; // the reference's Clamp: negative outputs clipped to 0 (eFilterClampNegative)
    double H[9]; // the inverse transform in pixels, output to source
    int window[4]; // the output pixels rendered: x1, y1, x2, y2
    int first; // the first sample in kRowsCompatSamples
    int n; // the number of samples
};

struct RowsCompatSample
{
    int x, y;
    float v[4]; // RGBA
};

// The scenes that Rows (compat) does not reproduce: strict expected failures at kTolerance, each with its twin, at most
// `pixels` pixels past it and each within `beyond`, set just above the larger deviation measured on macOS arm64 and
// Linux x86-64 (in the comment, with the cause). A scene whose compared pixels all failed would be a strict expected
// failure alone; none does.
struct Residual
{
    const char* name;
    int pixels; // the pixels allowed past kTolerance
    double beyond; // the largest difference allowed on them
};

#include "rows_compat.inc"

// The sources of the scenes of non-finite samples (the job inf of parity/rows_compat.py), on 32 x 32: R holds them
// about (13, 13), G = (y + 0.5) / 32, B = 0.5, A = 1
enum RowsCompatInfSource
{
    kRowsCompatInfPlus, // R = +inf at (13, 13), 0 elsewhere
    kRowsCompatInfPair, // R = +inf at (13, 13) and (14, 13), 0 elsewhere
    kRowsCompatInfRamp, // R = +inf at (13, 13), (x + 0.5) / 32 elsewhere
    kRowsCompatInfMinus, // R = -inf at (13, 13), 0.25 elsewhere
    kRowsCompatInfOpposite, // R = +inf at (13, 13), -inf at (14, 13), 0 elsewhere
    kRowsCompatInfNaN, // R = NaN at (13, 13), 0 elsewhere
};

struct RowsCompatInfScene
{
    const char* name;
    RowsCompatInfSource source;
    OFX::FilterEnum filter;
    bool clamp; // the reference's Clamp: negative outputs clipped to 0
    double H[9]; // the inverse transform in pixels, output to source
    int window[4]; // the output pixels compared: x1, y1, x2, y2
    int first; // the window's first value in kRowsCompatInfRed
};

// The scenes of non-finite samples that Rows (compat) does not reproduce: strict expected failures, each with its
// twin, exactly `pixels` pixels where the reference is NaN and Rows (compat) is not (and none other)
struct InfResidual
{
    const char* name;
    int pixels;
};

constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

#include "rows_compat_inf.inc"

constexpr double kTolerance = 1e-5;

void
check(bool ok,
      const char* what,
      double value)
{
    if ( !SxCheck::count(ok) ) {
        std::printf("FAIL %s (%g)\n", what, value);
    }
}

struct Source
{
    std::vector<float> data;
    SxMock::Props props;
    std::unique_ptr<OFX::Image> image;

    // the source on rod, of pixel aspect ratio par, each pixel's RGBA from fill(x, y, p)
    template <class Fill>
    Source(const int (&rod)[4],
           double par,
           const Fill& fill)
    {
        const int x1 = rod[0], y1 = rod[1], x2 = rod[2], y2 = rod[3];
        const int w = x2 - x1;
        data.resize( (size_t)w * (y2 - y1) * 4 );
        for (int y = y1; y < y2; ++y) {
            for (int x = x1; x < x2; ++x) {
                fill( x, y, &data[( (size_t)(y - y1) * w + (x - x1) ) * 4] );
            }
        }
        props.p[kOfxImagePropData] = { (void*)&data[0] };
        props.i[kOfxImagePropRowBytes] = { (int)(w * 4 * sizeof(float)) };
        props.d[kOfxImagePropPixelAspectRatio] = { par };
        props.s[kOfxImageEffectPropComponents] = { kOfxImageComponentRGBA };
        props.s[kOfxImageEffectPropPixelDepth] = { kOfxBitDepthFloat };
        props.s[kOfxImageEffectPropPreMultiplication] = { kOfxImagePreMultiplied };
        props.i[kOfxImagePropRegionOfDefinition] = { x1, y1, x2, y2 };
        props.i[kOfxImagePropBounds] = { x1, y1, x2, y2 };
        props.s[kOfxImagePropField] = { kOfxImageFieldNone };
        props.s[kOfxImagePropUniqueIdentifier] = { "source" };
        props.d[kOfxImageEffectPropRenderScale] = { 1., 1. };
        image.reset( new OFX::Image( props.handle() ) );
    }

    // the source of a scene of rows_compat.inc
    explicit Source(const RowsCompatScene& sc)
        : Source(sc.rod, sc.par, [&sc](int x, int y, float* p) {
                const float checker = (float)std::fmod(std::floor(x / 4.) + std::floor(y / 4.), 2.);
                switch (sc.source) {
                case kRowsCompatRamps:
                    p[0] = (float)( (x + 0.5) / sc.w );
                    p[1] = (float)( (y + 0.5) / sc.w );
                    p[2] = (x == sc.w / 2 && y == sc.w / 2) ? 1.f : 0.f;
                    p[3] = 1.f;
                    break;
                case kRowsCompatCard:
                    p[0] = (float)( (x + 0.5) / sc.w );
                    p[1] = (float)( (y + 0.5) / sc.w );
                    p[2] = 0.5f;
                    p[3] = 1.f;
                    break;
                case kRowsCompatChecker:
                    p[0] = checker;
                    p[1] = (float)( (x + 0.5) / sc.w );
                    p[2] = (float)( (y + 0.5) / sc.h );
                    p[3] = 1.f;
                    break;
                case kRowsCompatLine:
                    p[0] = p[3] = (x == sc.arg) ? 1.f : 0.f;
                    p[1] = p[2] = 0.f;
                    break;
                case kRowsCompatPoint:
                    p[0] = p[1] = (x == sc.arg && y == sc.arg) ? 1.f : 0.f;
                    p[2] = 0.f;
                    p[3] = 1.f;
                    break;
                case kRowsCompatWideRamps:
                    p[0] = (float)( -1. + 4. * ( (x + 0.5) / 32 ) );
                    p[1] = (float)( -0.5 + 2.5 * ( (y + 0.5) / 32 ) );
                    p[2] = (float)( 1.5 - 2. * ( (x + 0.5) / 32 ) );
                    p[3] = 1.f;
                    break;
                case kRowsCompatWideChecker:
                    p[0] = -0.25f + 1.75f * checker;
                    p[1] = 1.f - 1.25f * checker;
                    p[2] = 0.5f * checker;
                    p[3] = 1.f;
                    break;
                }
            })
    {
    }

    // the source of a scene of rows_compat_inf.inc
    explicit Source(RowsCompatInfSource kind)
        : Source({ 0, 0, 32, 32 }, 1., [kind](int x, int y, float* p) {
                const bool at = (x == 13 && y == 13), next = (x == 14 && y == 13);
                switch (kind) {
                case kRowsCompatInfPlus:
                    p[0] = at ? kInf : 0.f;
                    break;
                case kRowsCompatInfPair:
                    p[0] = (at || next) ? kInf : 0.f;
                    break;
                case kRowsCompatInfRamp:
                    p[0] = at ? kInf : (float)( (x + 0.5) / 32 );
                    break;
                case kRowsCompatInfMinus:
                    p[0] = at ? -kInf : 0.25f;
                    break;
                case kRowsCompatInfOpposite:
                    p[0] = at ? kInf : (next ? -kInf : 0.f);
                    break;
                case kRowsCompatInfNaN:
                    p[0] = at ? kNaN : 0.f;
                    break;
                }
                p[1] = (float)( (y + 0.5) / 32 );
                p[2] = 0.5f;
                p[3] = 1.f;
            })
    {
    }
};

// The scene's window rendered in a mode (compat or Rows), per pixel or through the row buffer; the largest difference
// from the samples and the pixels past kTolerance
struct Result
{
    double worst = 0.;
    int past = 0;
};

// The window (x1, y1, x2, y2) of src transformed by the inverse transform Hm, Black Outside, on a format of fw x fh,
// with Rows (compat) or Rows, per pixel or through the row buffer: RGBA, row by row; empty if the filter is unknown
std::vector<float>
renderWindow(const Source& src,
             OFX::FilterEnum filter,
             bool clamp,
             const double (&Hm)[9],
             int fw,
             int fh,
             const int (&window)[4],
             bool compat,
             bool buffer)
{
    const OFX::Matrix3x3 H(Hm[0], Hm[1], Hm[2], Hm[3], Hm[4], Hm[5], Hm[6], Hm[7], Hm[8]);
    OFX::Transform3x3Sampling s = { src.image.get(), src.image->getBounds(), true, false, false, false };
    if (clamp) {
        s.clampMode = OFX::FilterClampEnum::eFilterClampNegative;
        s.clipNegative = true;
    }
    s.rows = true;
    s.rowsCompat = compat;
    s.rowsFormat = true;
    s.format = { 0, 0, fw, fh };
    OFX::OfxsFilterRowsScratch scratch;
    s.rowsScratch = buffer ? &scratch : nullptr;
    void (*interpolateRow)(const OFX::Transform3x3Sampling&, const OFX::Matrix3x3&, int, int, int, float*) = nullptr;
    const bool known = OFX::ofxsFilterDispatch<OFX::eFilterSetSinc>(filter, false, [&](auto f, auto /*c*/) {
        interpolateRow = &OFX::transform3x3InterpolateRow<float, 4, decltype(f)::value>;
    });
    std::vector<float> out;
    if (!known || !interpolateRow) {
        return out;
    }
    const int x1 = window[0], y1 = window[1], x2 = window[2], y2 = window[3];
    const int w = x2 - x1;
    out.resize( (size_t)w * (y2 - y1) * 4 );
    for (int y = y1; y < y2; ++y) {
        interpolateRow(s, H, y, x1, x2, &out[(size_t)(y - y1) * w * 4]);
    }

    return out;
}

Result
render(const RowsCompatScene& sc,
       const Source& src,
       bool compat,
       bool buffer)
{
    const std::vector<float> out = renderWindow(src, sc.filter, sc.clamp, sc.H, sc.w, sc.h, sc.window, compat, buffer);
    Result r;
    if ( out.empty() ) {
        r.worst = HUGE_VAL;

        return r;
    }
    const int x1 = sc.window[0], y1 = sc.window[1];
    const int w = sc.window[2] - x1;
    for (int i = sc.first; i < sc.first + sc.n; ++i) {
        const RowsCompatSample& t = kRowsCompatSamples[i];
        const float* p = &out[( (size_t)(t.y - y1) * w + (t.x - x1) ) * 4];
        double d = 0.;
        for (int c = 0; c < 4; ++c) {
            d = (std::max)( d, (double)std::abs(p[c] - t.v[c]) );
        }
        r.worst = (std::max)(r.worst, d);
        r.past += !(d <= kTolerance);
    }

    return r;
}

void
testScenes()
{
    for (const RowsCompatScene& sc : kRowsCompatScenes) {
        const Source src(sc);
        const Residual* residual = nullptr;
        for (const Residual& k : kResiduals) {
            residual = (std::strcmp(k.name, sc.name) == 0) ? &k : residual;
        }
        const Result rows = render(sc, src, false, true);
        for (const bool buffer : { false, true }) {
            const Result r = render(sc, src, true, buffer);
            const char* const path = buffer ? "row buffer" : "per pixel";
            std::printf("rows compat: %s (%s), %s: %d of %d samples past %g, up to %.3g (Rows: %d, up to %.3g)\n", sc.name, sc.defect, path,
                        r.past, sc.n, kTolerance, r.worst, rows.past, rows.worst);
            char what[256];
            if (!residual) {
                std::snprintf(what, sizeof(what), "%s (%s), %s: within the tolerance of the reference", sc.name, sc.defect, path);
                check(r.worst <= kTolerance, what, r.worst);
                continue;
            }
            // the expected failure, strict, and its twin
            std::snprintf(what, sizeof(what), "%s (%s), %s: expected to differ from the reference, but within the tolerance", sc.name,
                          sc.defect, path);
            check(r.past > 0, what, r.worst);
            std::snprintf(what, sizeof(what), "%s (%s), %s: at most %d pixels past the tolerance (%d), each within %g", sc.name, sc.defect,
                          path, residual->pixels, r.past, residual->beyond);
            check( (r.past <= residual->pixels) && (r.worst <= residual->beyond), what, r.worst );
        }
    }
    // every residual is a scene
    for (const Residual& k : kResiduals) {
        bool found = false;
        for (const RowsCompatScene& sc : kRowsCompatScenes) {
            found = found || (std::strcmp(k.name, sc.name) == 0);
        }
        check(found, k.name, 0.);
    }
}

// Whether a value of Rows (compat) agrees with the reference's: both NaN, the same infinity, or within kTolerance
bool
sameValue(float ours,
          float ref)
{
    if ( std::isnan(ours) || std::isnan(ref) ) {
        return std::isnan(ours) && std::isnan(ref);
    }
    if ( std::isinf(ours) || std::isinf(ref) ) {
        return ours == ref;
    }

    return std::abs( (double)ours - ref ) <= kTolerance;
}

// The scenes of non-finite samples (rows_compat_inf.inc): the red channel of Rows (compat), per pixel and through the
// row buffer, against the reference's
void
testInfinite()
{
    for (const RowsCompatInfScene& sc : kRowsCompatInfScenes) {
        const Source src(sc.source);
        const InfResidual* residual = nullptr;
        for (const InfResidual& k : kInfResiduals) {
            residual = (std::strcmp(k.name, sc.name) == 0) ? &k : residual;
        }
        const int x1 = sc.window[0], y1 = sc.window[1], x2 = sc.window[2], y2 = sc.window[3];
        const int n = (x2 - x1) * (y2 - y1);
        // the pixels past it: all of them, and those where the reference is not NaN
        auto compare = [&](bool compat, bool buffer, int* past, int* pastNotNaN) {
            const std::vector<float> out = renderWindow(src, sc.filter, sc.clamp, sc.H, 32, 32, sc.window, compat, buffer);
            *past = *pastNotNaN = out.empty() ? n : 0;
            for (int i = 0; !out.empty() && i < n; ++i) {
                const float ref = kRowsCompatInfRed[sc.first + i];
                if ( !sameValue(out[(size_t)i * 4], ref) ) {
                    ++*past;
                    *pastNotNaN += !std::isnan(ref);
                }
            }
        };
        int rows, rowsNotNaN;
        compare(false, true, &rows, &rowsNotNaN);
        for (const bool buffer : { false, true }) {
            int past, pastNotNaN;
            compare(true, buffer, &past, &pastNotNaN);
            const char* const path = buffer ? "row buffer" : "per pixel";
            std::printf("rows compat, non-finite samples: %s, %s: %d of %d pixels differ, %d where the reference is not NaN (Rows: %d, %d)\n",
                        sc.name, path, past, n, pastNotNaN, rows, rowsNotNaN);
            char what[256];
            if (!residual) {
                std::snprintf(what, sizeof(what), "%s (non-finite samples), %s: the reference's values", sc.name, path);
                check(past == 0, what, past);
                continue;
            }
            // the expected failure, strict, and its twin
            std::snprintf(what, sizeof(what), "%s (non-finite samples), %s: expected to differ from the reference, but the same", sc.name,
                          path);
            check(past > 0, what, past);
            std::snprintf(what, sizeof(what), "%s (non-finite samples), %s: %d pixels differ, all NaN in the reference (%d, %d not NaN)",
                          sc.name, path, residual->pixels, past, pastNotNaN);
            check( (past == residual->pixels) && (pastNotNaN == 0), what, past );
        }
    }
    // every residual is a scene
    for (const InfResidual& k : kInfResiduals) {
        bool found = false;
        for (const RowsCompatInfScene& sc : kRowsCompatInfScenes) {
            found = found || (std::strcmp(k.name, sc.name) == 0);
        }
        check(found, k.name, 0.);
    }
}

// The Mitchell table: the cubic of B = C = 0.33 in Rows (compat), 0.89 at 0 and 0.055 at one pixel, where Rows' is
// Mitchell's, B = C = 1 / 3 (8 / 9 and 1 / 18)
void
testMitchell()
{
    const double* compat = OFX::ofxsFilterRowsTable<OFX::eFilterMitchell, true>();
    const double* rows = OFX::ofxsFilterRowsTable<OFX::eFilterMitchell>();
    const int one = OFX::kOfxsFilterRowsTable;
    check(std::abs(compat[0] - 0.89) <= 1e-12 && std::abs(compat[one] - 0.055) <= 1e-12 && std::abs(compat[-one] - 0.055) <= 1e-12,
          "Rows (compat): the Mitchell table of B = C = 0.33", compat[0]);
    check(std::abs(rows[0] - 8. / 9.) <= 1e-12 && std::abs(rows[one] - 1. / 18.) <= 1e-12, "Rows: the Mitchell table of B = C = 1 / 3",
          rows[0]);
}

// The taps near a tie: within single precision of a tie, Rows (compat) rounds the distance of each tap to single
// precision, and its taps read the entry below the tie, where Rows reads the nearest one; off it, both read the same
void
testFloatTaps()
{
    using Compat = OFX::OfxsFilterRowsCompatTraits;
    using Rows = OFX::OfxsFilterRowsTraits;
    const int n = OFX::ofxsFilterRowsEntries(1.);
    // at f = tie, the tap of the pixel 0 is half an entry below the entry 0, (0.5 - f) n = -0.5, and so is every tap
    const double tie = 0.5 + 0.5 / n;
    const struct
    {
        double offset;
        bool differ; // whether the taps of Rows and Rows (compat) differ
        const char* what;
    } cases[] = {
        { -1e-12, true, "the taps near a tie, above it: Rows (compat) reads the entry below, Rows the nearest" },
        { 1e-12, false, "the taps near a tie, below it: both read the entry below" },
        { -1e-3, false, "the taps off a tie: the same entries" },
    };
    for (const auto& k : cases) {
        const double f = tie + k.offset;
        OFX::OfxsFilterRowsTaps<OFX::eFilterCubic> rows {}, compat {};
        const bool ok = OFX::ofxsFilterRowsTaps<OFX::eFilterCubic, Rows>(f, 1., false, -100, 100, -100, 100, &rows) &&
                        OFX::ofxsFilterRowsTaps<OFX::eFilterCubic, Compat>(f, 1., false, -100, 100, -100, 100, &compat);
        bool differ = (rows.n != compat.n) || (rows.first != compat.first);
        for (int i = 0; !differ && i < rows.n; ++i) {
            differ = (rows.k[i] != compat.k[i]);
        }
        check(ok && (differ == k.differ), k.what, k.offset);
        check(OFX::ofxsFilterRowsNearTie<Compat, OFX::eFilterCubic>(f, n, 1.) == (k.offset != -1e-3) &&
              !OFX::ofxsFilterRowsNearTie<Rows, OFX::eFilterCubic>(f, n, 1.), "the taps near a tie: ofxsFilterRowsNearTie", k.offset);
    }
}

// The entry of a tap: up to a width of 48, the nearest one (a tie half-down), as Rows at every width; beyond (above a
// shrink of 48, per axis), the entry floor(d) + 1 of its distance d, at every phase, ties or not: d + 1 at an integer
// d, the entry after the nearest one where the fraction of d is at most 1 / 2 (a tie included), the nearest one above
void
testTie()
{
    using Compat = OFX::OfxsFilterRowsCompatTraits;
    using Rows = OFX::OfxsFilterRowsTraits;
    // n entries per pixel, and a position f whose taps are at a distance of fraction `frac` from an entry:
    // n * 0.5 - f * n = 3 + frac
    for (const double w : { 20., 47., 48., 48.0001, 50., 64., 128. }) {
        for (const double frac : { 0., 0.25, 0.5, 0.75 }) {
            const int n = OFX::ofxsFilterRowsEntries(w);
            const double f = (n * 0.5 - 3. - frac) / n;
            const double rows = OFX::ofxsFilterRowsEntryOffsetOf<Rows>(f, n, w);
            const double compat = OFX::ofxsFilterRowsEntryOffsetOf<Compat>(f, n, w);
            const bool next = (w > 48.) && (frac < 0.75);
            char what[160];
            std::snprintf(what, sizeof(what), "Rows: the nearest entry at every width (fraction %g)", frac);
            check(rows == OFX::ofxsFilterRowsEntryOffset(f, n), what, w);
            std::snprintf(what, sizeof(what), "Rows (compat): the nearest entry up to a width of 48, floor(d) + 1 beyond (fraction %g)",
                          frac);
            check(compat == (next ? rows + 1. : rows), what, w);
        }
    }
}

// The pixels that the cut renders: those that overlap the grown source's image, not those that only touch it
void
testCut()
{
    // a translation by (0, 0.25) of a source on [8, 40): its grown image is [7, 41] x [7.25, 41.25]
    const OFX::Matrix3x3 H(1., 0., 0., 0., 1., -0.25, 0., 0., 1.);
    const OfxRectI rod = { 8, 8, 40, 40 };
    const OfxPointD one = { 1., 1. };
    OFX::OfxsFilterOutputQuad quad;
    check(OFX::ofxsFilterOutputQuadOf(H, rod, one, &quad), "the cut: the image of the grown source", 0.);
    OfxRectI box;
    OFX::ofxsFilterRowsCompatBox(quad, &box);
    check( (box.x1 == 7) && (box.x2 == 41) && (box.y1 == 7) && (box.y2 == 42), "the cut: its box", box.x2 );
    const struct
    {
        int x, y;
        bool rendered;
    } pixels[] = { { 7, 20, true }, { 40, 20, true }, { 6, 20, false }, { 41, 20, false }, { 20, 7, true }, { 20, 41, true }, { 20, 42, false },
                   { 20, 6, false } };
    for (const auto& p : pixels) {
        check(OFX::ofxsFilterRowsCompatMeets(quad, box, p.x, p.y) == p.rendered, "the cut: a pixel rendered or black", p.x * 100 + p.y);
    }
    // rotated by 45 degrees about (20, 20): a pixel in the box but beyond the quad's corner is black
    const double c = std::sqrt(0.5);
    const OFX::Matrix3x3 R(c, c, 20. - 20. * c - 20. * c, -c, c, 20. + 20. * c - 20. * c, 0., 0., 1.);
    check(OFX::ofxsFilterOutputQuadOf(R, rod, one, &quad), "the cut: the image of a rotated source", 0.);
    OFX::ofxsFilterRowsCompatBox(quad, &box);
    check(!OFX::ofxsFilterRowsCompatMeets(quad, box, box.x1, box.y1) && OFX::ofxsFilterRowsCompatMeets(quad, box, 20, 20),
          "the cut: the quad, not its box", 0.);
    // the run of a row (ofxsFilterRowsCompatRun) is the pixels that meet the quad, on every row of rotated, skewed and
    // perspective images (thin rows at their corners included), within windows that cut it or hold it
    const OFX::Matrix3x3 runs[] = { R, OFX::Matrix3x3(0.9, 0.3, -2., -0.2, 1.1, 1.5, 0., 0., 1.),
                                    OFX::Matrix3x3(1.2, 0.1, -3., 0.05, 0.9, 2., 0.004, 0.002, 1.),
                                    OFX::Matrix3x3(std::cos(0.3) / 3., std::sin(0.3) / 3., 30.1, -std::sin(0.3) / 3., std::cos(0.3) / 3., 9.7, 0., 0., 1.) };
    for (const OFX::Matrix3x3& M : runs) {
        check(OFX::ofxsFilterOutputQuadOf(M, rod, one, &quad), "the cut: the image of the source", 0.);
        OFX::ofxsFilterRowsCompatBox(quad, &box);
        bool same = true;
        int rows = 0;
        for (const int x1 : { box.x1 - 3, box.x1 + 5 }) {
            for (const int x2 : { box.x2 + 2, box.x2 - 4 }) {
                for (int y = box.y1 - 2; y < box.y2 + 2; ++y) {
                    int xa, xb;
                    OFX::ofxsFilterRowsCompatRun(quad, box, y, x1, x2, &xa, &xb);
                    same = same && (xa <= xb);
                    for (int x = x1; x < x2; ++x) {
                        same = same && ( OFX::ofxsFilterRowsCompatMeets(quad, box, x, y) == ( (xa <= x) && (x < xb) ) );
                    }
                    ++rows;
                }
            }
        }
        check(same, "the cut: the run of each row is its pixels that meet the image", rows);
    }
}

// Box in Rows (compat) with Black Outside renders as Rows' Box, on transforms that scale the source down (rotated by
// 45 degrees, in perspective) or up: the reference cuts every filter but Box, and Rows (compat) doesn't cut Box
// (transform3x3RowsCompatCuts). Cutting Box too gives the same pixels on these transforms (measured): the pixels that
// the cut blackens read only samples beyond the source, black with Black Outside.
void
testBox()
{
    const int sw = 40, sh = 40;
    std::vector<float> data( (size_t)sw * sh * 4 );
    for (int y = 0; y < sh; ++y) {
        for (int x = 0; x < sw; ++x) {
            float* p = &data[( (size_t)y * sw + x ) * 4];
            p[0] = (float)( (x + 0.5) / sw );
            p[1] = (float)( (y + 0.5) / sh );
            p[2] = ( (x + y) & 1 ) ? 1.f : 0.25f;
            p[3] = 1.f;
        }
    }
    SxMock::Props props;
    SxMock::setImageProps(props, data.data(), OfxRectI{ 8, 8, 8 + sw, 8 + sh }, OfxRectI{ 8, 8, 8 + sw, 8 + sh }, kOfxImageComponentRGBA,
                          kOfxBitDepthFloat, kOfxImagePreMultiplied, "source");
    const OFX::Image image( props.handle() );
    const double c = std::cos(0.5), sn = std::sin(0.5);
    const OFX::Matrix3x3 transforms[] = { OFX::Matrix3x3(2.5, 0., 1.7, 0., 2.5, 2.2, 0., 0., 1.),
                                          OFX::Matrix3x3(0.6 * c, -0.6 * sn, 22., 0.6 * sn, 0.6 * c, 6., 0., 0., 1.),
                                          OFX::Matrix3x3(0.5, 0., 4.3, 0., 0.5, 3.6, 0., 0., 1.),
                                          OFX::Matrix3x3(8. * std::sqrt(0.5), -8. * std::sqrt(0.5), 28., 8. * std::sqrt(0.5), 8. * std::sqrt(0.5), -230., 0., 0., 1.),
                                          OFX::Matrix3x3(6., 0.5, 2., 0.3, 6., 1., 0.02, 0.01, 1.) };
    for (const OFX::Matrix3x3& H : transforms) {
        std::vector<float> out[2];
        for (int compat = 0; compat < 2; ++compat) {
            OFX::Transform3x3Sampling s = { &image, image.getBounds(), true, false, false, false };
            s.rows = true;
            s.rowsCompat = (compat != 0);
            s.rowsFormat = true;
            s.format = { 0, 0, 64, 64 };
            out[compat].resize( (size_t)64 * 64 * 4 );
            for (int y = 0; y < 64; ++y) {
                OFX::transform3x3InterpolateRow<float, 4, OFX::eFilterBox>(s, H, y, 0, 64, &out[compat][(size_t)y * 64 * 4]);
            }
        }
        long differ = 0, rendered = 0;
        for (size_t i = 0; i < out[0].size(); ++i) {
            differ += (SxNaN::firstBeyondUlps(&out[0][i], &out[1][i], 1, SxNaN::kFewUlps) == 0) ? 1 : 0;
            rendered += (out[0][i] != 0.f) ? 1 : 0;
        }
        std::printf("Box with Black Outside: %ld of %zu values differ between Rows and Rows (compat), %ld rendered\n", differ,
                    out[0].size(), rendered);
        check( (differ == 0) && (rendered > 0), "Box keeps Rows' edge in Rows (compat)", (double)differ );
    }
}

// The transforms whose taps along the row repeat the edge
void
testRepeat()
{
    const double c = std::cos(5. * OFXS_PI / 180.), s = std::sin(5. * OFXS_PI / 180.);
    const struct
    {
        const char* name;
        OFX::Matrix3x3 H;
        bool repeats;
    } cases[] = {
        { "a translation along x", OFX::Matrix3x3(1., 0., -0.25, 0., 1., 0., 0., 0., 1.), true },
        { "a translation along y", OFX::Matrix3x3(1., 0., 0., 0., 1., -0.25, 0., 0., 1.), true },
        { "a translation by whole pixels", OFX::Matrix3x3(1., 0., -2., 0., 1., 3., 0., 0., 1.), false },
        { "a translation computed from four pins", OFX::Matrix3x3(1. + 2.2e-15, -1.3e-16, -0.3125, 1.8e-15, 1. + 1.8e-15, -0.59375, 1.3e-16, -5.9e-17, 1.), true },
        { "a skew", OFX::Matrix3x3(1., -0.3, 4.77, 0.15, 0.955, -1.7145, 0., 0., 1.), true },
        { "a scale by 0.9", OFX::Matrix3x3(1. / 0.9, 0., -3., 0., 1. / 0.9, -3.3, 0., 0., 1.), false },
        { "a rotation by 5 degrees", OFX::Matrix3x3(c, s, -2.35, -s, c, 1.5, 0., 0., 1.), false },
        { "a perspective", OFX::Matrix3x3(1., 0., -0.25, 0., 1., 0., 1e-3, 0., 1.), false },
        { "a translation along x, H scaled by 2", OFX::Matrix3x3(2., 0., -0.5, 0., 2., 0., 0., 0., 2.), true },
        { "a translation by whole pixels, H scaled by -1", OFX::Matrix3x3(-1., 0., 2., 0., -1., -3., 0., 0., -1.), false },
        { "a skew whose rows follow the source columns (|H(1,0)| > 1)", OFX::Matrix3x3(1., 0., 0.5, 1.5, 1., 0., 0., 0., 1.), false },
    };
    for (const auto& k : cases) {
        check(OFX::ofxsFilterRowsRepeatsEdge(k.H) == k.repeats, k.name, k.repeats);
    }
}

} // namespace

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;

    testScenes();
    testInfinite();
    testMitchell();
    testFloatTaps();
    testTie();
    testCut();
    testBox();
    testRepeat();
    std::printf("rows compat: %zu scenes, %zu samples\n", sizeof(kRowsCompatScenes) / sizeof(kRowsCompatScenes[0]),
                sizeof(kRowsCompatSamples) / sizeof(kRowsCompatSamples[0]));

    return SxCheck::summary("rows compat");
}
