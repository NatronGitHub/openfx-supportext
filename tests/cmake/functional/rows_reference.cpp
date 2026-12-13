// functional_rows_reference: Downscale Filtering's Rows against the renders of the reference host's Transform, which
// Rows follows (doc/filtering.md, "Rows").
//
// What it checks: the per-pixel render of Transform3x3 with Rows (transform3x3InterpolateRow, Black Outside, no
// Clamp) of a 32 x 32 float RGBA source, R and G ramps and one white pixel in B, against the reference's values in
// rows_reference.inc, written once from the reference host, within 1e-5 (but the white pixel's column of the scale
// scenes whose taps are on ties in exact arithmetic, see kTieColumn, and Mitchell, see kMitchellTolerance):
// - a translation, a scale by 0.7 and 0.55 off the pixel grid, a skew, and rotations by 30 and 75 degrees (the rows of
//   the output follow the rows, then the columns of the source), with Cubic;
// - the rotation by 30 degrees with every filter of the reference (Impulse, Bilinear, Cubic, Keys, Simon, Rifman,
//   Mitchell, Parzen, Notch, Lanczos4, Lanczos6, Sinc4), and the translation and the scale with Mitchell and the
//   sinc-based filters;
// - the edges of pictures scaled down, also rotated by 30 and 45 degrees, and rotations with the pixel aspect ratio
//   16/15;
// R and G every 5 pixels (every pixel at the edges and with Impulse), and B (the white pixel's response) at every pixel of each window: where the reference's
// B is not listed, it is 0.
// The scenes that differ from the reference where it is known to are strict expected failures at 1e-5 (each fails the
// test if it passes), and each keeps a passing twin, a looser bound: the Mitchell scenes (kMitchellScenes), the tie
// column of the scale scenes (kTieScenes), and the edge scenes (kCutScenes), whose twins are a count of the pixels
// allowed past 1e-5 (kMitchellTolerance with Mitchell) and a looser bound on them: with Black Outside, the reference
// cuts its edge, black from 0.5 + s output pixels beyond the image of the source's edge, s the
// scale (the output pixels that overlap the image of the source grown by one source pixel are rendered, the others
// black), which Rows does not reproduce: it renders the whole fade, as Exact does (see ofxsFilterInterpolate2DRows).
//
// Why: Rows exists to render as the reference does; the other tests check that it computes its definition, not
// that the definition is the reference's.
//
// Prints one line per failed check and the largest difference, and exits with 0 if all passed.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

#include "MockHost.h"

#include "ofxsFilter.h"
#include "ofxsTransform3x3Processor.h"

namespace {

struct RowsReferenceScene
{
    const char* name;
    double par; // the pixel aspect ratio of the source and output
    OFX::FilterEnum filter;
    double H[9]; // the inverse transform in pixels, output to source
    int window[4]; // the output pixels rendered: x1, y1, x2, y2
    int first; // the first sample in kRowsReferenceSamples
    int n; // the number of samples
};

struct RowsReferenceSample
{
    int x, y;
    int c; // the channel: 0 R, 1 G, 2 B
    double v;
};

#include "rows_reference.inc"

const int kW = 32;
const int kH = 32;
constexpr double kTolerance = 1e-5;
// The scale scenes (a scale by 0.7 and 0.55 about (16.2, 15.9), the inverse transform x' = (10 / 7) x - 6.942857,
// y' = (20 / 11) y - 13.009091) put some taps on a tie of the table in exact arithmetic, half an entry from two
// entries, but a few ulps off it in double. The reference rounds each tap's distance to single precision, which
// lands it on the tie, and reads the lower entry; Rows computes the distance in double and reads the nearest entry
// (doc/filtering.md, "What still differs"). Along x (45 entries per pixel), the taps of the output column X are on
// ties only where X = 1 (mod 7): in the windows, the column 15 (source x 15.2, taps 13.5, 31.5 and 58.5 entries
// away). Along y (35 entries per pixel), no tap is on a tie. So only the samples of that column (the white pixel's:
// the ramps are sampled at the columns 11, 16 and 21) differ: in each scale scene, that column is a strict expected
// failure at kTolerance, and its twin is its bound in kTieScenes. Every other sample is within kTolerance.
constexpr double kTieInverseScaleX = 1.4285714285714286; // the scale scenes' H[0], 1 / 0.7
constexpr double kTieInverseOffsetX = -6.9428571428571431; // their H[2], which puts the column 15 on the ties
constexpr int kTieColumn = 15;
// The reference reads its Mitchell table with B = C = 0.33 (0.89 at 0, 0.055 at one pixel); Rows reads the
// Mitchell-Netravali cubic with B = C = 1 / 3, as the other Mitchell options do (8 / 9 and 1 / 18). That is a
// rounding of the reference's constant, not a feature, so each Mitchell scene is a strict expected failure at
// kTolerance, and its twin is its bound in kMitchellScenes. kMitchellTolerance, the largest of them, is the tolerance
// past which edge/Mitchell's pixels are counted (kCutScenes).
constexpr double kMitchellTolerance = 1.4e-3;
// The twins of the Mitchell scenes (their largest difference) and of the tie column of the scale scenes: each bound
// is set just above the larger deviation measured on macOS arm64 (Apple clang) and Linux x86-64 (GCC), given in the
// comment, so that a regression of any scene fails. A Mitchell or scale scene that isn't listed fails the test.
struct KnownScene
{
    const char* name;
    double beyond; // the largest difference allowed
};
const KnownScene kMitchellScenes[] = {
    { "rotate30/Mitchell", 1.4e-3 }, // measured 1.305e-3, on the white pixel
    { "translate/Mitchell", 6.5e-4 }, // 6.047e-4
    { "scale/Mitchell", 5.7e-4 }, // 5.336e-4
};
const KnownScene kTieScenes[] = {
    { "scale/cubic", 2.5e-3 }, // 2.379e-3
    { "scale/Mitchell", 3.3e-3 }, // 3.138e-3
    { "scale/Lanczos4", 4.3e-3 }, // 4.096e-3
    { "scale/Lanczos6", 5.8e-3 }, // 5.475e-3
    { "scale/Sinc4", 1.1e-2 }, // 1.022e-2
};

// the twin of the scene name in table, or NULL
template <std::size_t N>
const KnownScene*
findScene(const KnownScene (&table)[N], const char* name)
{
    for (const KnownScene& k : table) {
        if (std::strcmp(k.name, name) == 0) {
            return &k;
        }
    }

    return NULL;
}
// The scenes whose windows hold pixels that the reference's cut leaves black (see above), where Rows renders the fade:
// each is expected to fail at its standard tolerance (strict: passing fails the test, the cut would then no longer
// differ), and, as some of its compared pixels pass, it keeps a passing twin: at most `pixels` pixels past it, each
// within `beyond`, set just above the measured deviation (in the comment). A scene whose compared pixels all failed
// would be a strict expected failure alone.
struct CutScene
{
    const char* name;
    int pixels; // the pixels allowed past the standard tolerance
    double beyond; // the largest difference allowed on them
};
const CutScene kCutScenes[] = {
    { "edge/Mitchell", 4, 7.5e-3 }, // measured: 4 pixels, up to 7.26e-3 (Mitchell's tolerance is 1.4e-3)
    { "edge/Lanczos4", 4, 6.5e-3 }, // 4 pixels, up to 6.04e-3
    { "edge/rotate30/scale0.25/cubic", 4, 8e-4 }, // 4 pixels, up to 7.28e-4
    { "edge/rotate45/scale0.1/cubic", 4, 1.7e-5 }, // 4 pixels, up to 1.6e-5
};

struct Source
{
    std::vector<float> data;
    SxMock::Props props;
    std::unique_ptr<OFX::Image> image;

    explicit Source(double par)
        : data( (size_t)kW * kH * 4 )
    {
        for (int y = 0; y < kH; ++y) {
            for (int x = 0; x < kW; ++x) {
                float* p = &data[( (size_t)y * kW + x ) * 4];
                p[0] = (float)( (x + 0.5) / kW );
                p[1] = (float)( (y + 0.5) / kH );
                p[2] = (x == kW / 2 && y == kH / 2) ? 1.f : 0.f;
                p[3] = 1.f;
            }
        }
        props.p[kOfxImagePropData] = { (void*)&data[0] };
        props.i[kOfxImagePropRowBytes] = { (int)(kW * 4 * sizeof(float)) };
        props.d[kOfxImagePropPixelAspectRatio] = { par };
        props.s[kOfxImageEffectPropComponents] = { kOfxImageComponentRGBA };
        props.s[kOfxImageEffectPropPixelDepth] = { kOfxBitDepthFloat };
        props.s[kOfxImageEffectPropPreMultiplication] = { kOfxImagePreMultiplied };
        props.i[kOfxImagePropRegionOfDefinition] = { 0, 0, kW, kH };
        props.i[kOfxImagePropBounds] = { 0, 0, kW, kH };
        props.s[kOfxImagePropField] = { kOfxImageFieldNone };
        props.s[kOfxImagePropUniqueIdentifier] = { "source" };
        props.d[kOfxImageEffectPropRenderScale] = { 1., 1. };
        image.reset( new OFX::Image( props.handle() ) );
    }
};
} // namespace

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;

    int checks = 0;
    int failures = 0;
    double worst = 0.;
    double worstMitchell = 0.; // outside the tie column
    double worstOther = 0.; // the other filters, outside the tie column
    for (const RowsReferenceScene& sc : kRowsReferenceScenes) {
        const Source src(sc.par);
        const OFX::Matrix3x3 H(sc.H[0], sc.H[1], sc.H[2], sc.H[3], sc.H[4], sc.H[5], sc.H[6], sc.H[7], sc.H[8]);
        OFX::Transform3x3Sampling s = { src.image.get(), src.image->getBounds(), true, false, false, false };
        s.rows = true;
        void (*interpolateRow)(const OFX::Transform3x3Sampling&, const OFX::Matrix3x3&, int, int, int, float*) = NULL;
        const bool known = OFX::ofxsFilterDispatch<OFX::eFilterSetSinc>(sc.filter, false, [&](auto f, auto /*c*/) {
            interpolateRow = &OFX::transform3x3InterpolateRow<float, 4, decltype(f)::value>;
        });
        ++checks;
        if (!known || !interpolateRow) {
            ++failures;
            std::printf("FAIL %s: unknown filter\n", sc.name);
            continue;
        }
        // an edge scene that the reference's cut makes differ (kCutScenes), or NULL
        const CutScene* cut = NULL;
        for (const CutScene& c : kCutScenes) {
            cut = (std::strcmp(c.name, sc.name) == 0) ? &c : cut;
        }
        // the render of the window
        const int x1 = sc.window[0], y1 = sc.window[1], x2 = sc.window[2], y2 = sc.window[3];
        const int w = x2 - x1;
        std::vector<float> out( (size_t)w * (y2 - y1) * 4 );
        for (int y = y1; y < y2; ++y) {
            interpolateRow(s, H, y, x1, x2, &out[(size_t)(y - y1) * w * 4]);
        }
        // the listed samples, and B = 0 at the other pixels
        std::vector<bool> listedB( (size_t)w * (y2 - y1), false );
        const bool ties = sc.H[0] == kTieInverseScaleX && sc.H[1] == 0. && sc.H[2] == kTieInverseOffsetX;
        double sceneWorst = 0.;
        double tieWorst = 0.; // the samples of kTieColumn in the scale scenes
        std::vector<double> pixelWorst( (size_t)w * (y2 - y1), 0. ); // outside the tie column
        for (int i = sc.first; i < sc.first + sc.n; ++i) {
            const RowsReferenceSample& r = kRowsReferenceSamples[i];
            const size_t p = (size_t)(r.y - y1) * w + (r.x - x1);
            if (r.c == 2) {
                listedB[p] = true;
            }
            const double d = std::abs(out[p * 4 + r.c] - r.v);
            if (ties && r.x == kTieColumn) {
                tieWorst = (std::max)(tieWorst, d);
            } else {
                sceneWorst = (std::max)(sceneWorst, d);
                pixelWorst[p] = (std::max)(pixelWorst[p], d);
            }
        }
        for (size_t p = 0; p < listedB.size(); ++p) {
            if (!listedB[p]) {
                sceneWorst = (std::max)( sceneWorst, (double)std::abs(out[p * 4 + 2]) );
                pixelWorst[p] = (std::max)( pixelWorst[p], (double)std::abs(out[p * 4 + 2]) );
            }
        }
        worst = (std::max)( worst, (std::max)(sceneWorst, tieWorst) );
        if (cut) {
            // (the cut scenes are bounded by their own twins)
        } else if (sc.filter == OFX::eFilterMitchell) {
            worstMitchell = (std::max)(worstMitchell, sceneWorst);
        } else {
            worstOther = (std::max)(worstOther, sceneWorst);
        }
        const bool mitchell = sc.filter == OFX::eFilterMitchell;
        const double tolerance = mitchell ? kMitchellTolerance : kTolerance;
        std::printf("rows reference: %s: %.4g from the reference (%.4g in the tie column)\n", sc.name, sceneWorst, tieWorst);
        ++checks;
        if (cut) {
            // the expected failure, strict, and its twin: the pixels past the tolerance, counted and bounded
            int past = 0;
            for (double d : pixelWorst) {
                past += !(d <= tolerance);
            }
            std::printf("rows reference: %s, the reference's cut: %d of %zu pixels past %g, up to %.3g (allowed %d, %g)\n", sc.name,
                        past, pixelWorst.size(), tolerance, sceneWorst, cut->pixels, cut->beyond);
            if (sceneWorst <= tolerance) {
                ++failures;
                std::printf("FAIL %s: expected to differ from the reference where it cuts the edge, but within %g (%.3g)\n", sc.name,
                            tolerance, sceneWorst);
            }
            ++checks;
            if ( !(past <= cut->pixels) || !(sceneWorst <= cut->beyond) ) {
                ++failures;
                std::printf("FAIL %s: %d pixels past %g (allowed %d), up to %.3g (allowed %g)\n", sc.name, past, tolerance, cut->pixels,
                            sceneWorst, cut->beyond);
            }
        } else if (mitchell) {
            // the expected failure, strict: the reference's rounded constant makes it differ; and its twin
            const KnownScene* known = findScene(kMitchellScenes, sc.name);
            if (sceneWorst <= kTolerance) {
                ++failures;
                std::printf("FAIL %s: expected to differ from the reference's Mitchell (B = C = 0.33), but within %g (%.3g)\n",
                            sc.name, kTolerance, sceneWorst);
            }
            ++checks;
            if ( !known || !(sceneWorst <= known->beyond) ) {
                ++failures;
                std::printf("FAIL %s: %.4g from the reference (allowed %g)\n", sc.name, sceneWorst, known ? known->beyond : 0.);
            }
        } else if ( !(sceneWorst <= kTolerance) ) {
            ++failures;
            std::printf("FAIL %s: %.3g from the reference (allowed %g)\n", sc.name, sceneWorst, kTolerance);
        }
        if (ties) {
            // the tie column: the expected failure, strict, and its twin
            const KnownScene* known = findScene(kTieScenes, sc.name);
            ++checks;
            if (tieWorst <= kTolerance) {
                ++failures;
                std::printf("FAIL %s: expected to differ from the reference in the tie column, but within %g (%.3g)\n",
                            sc.name, kTolerance, tieWorst);
            }
            ++checks;
            if ( !known || !(tieWorst <= known->beyond) ) {
                ++failures;
                std::printf("FAIL %s: %.4g from the reference in the tie column (allowed %g)\n", sc.name, tieWorst,
                            known ? known->beyond : 0.);
            }
        }
    }
    std::printf("rows reference: %zu scenes, %zu samples, largest difference %.3g\n",
                sizeof(kRowsReferenceScenes) / sizeof(kRowsReferenceScenes[0]),
                sizeof(kRowsReferenceSamples) / sizeof(kRowsReferenceSamples[0]), worst);
    std::printf("rows reference: outside the tie column, Mitchell within %.3g (tolerance %g), the other filters within %.3g "
                "(tolerance %g)\n", worstMitchell, kMitchellTolerance, worstOther, kTolerance);
    std::printf("rows reference: %d checks, %d failed\n", checks, failures);

    return failures ? 1 : 0;
}
