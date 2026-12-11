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
// - the edges of pictures scaled down (black beyond the source grown by one pixel), also rotated by 30 and 45 degrees
//   (black near the corners of the image, which its bounding box holds), and rotations with the pixel aspect ratio
//   16/15;
// R and G every 5 pixels (every pixel at the edges and with Impulse), and B (the white pixel's response) at every pixel of each window: where the reference's
// B is not listed, it is 0.
//
// Why: Rows exists to render as the reference does; the other tests check that it computes its definition, not
// that the definition is the reference's.
//
// Prints one line per failed check and the largest difference, and exits with 0 if all passed.
#include <algorithm>
#include <cmath>
#include <cstdio>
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
// the ramps are sampled at the columns 11, 16 and 21) are compared within kTieTolerance: measured up to 2.4e-3
// with Cubic and 1.02e-2 with Sinc4, and 1.5e-2 leaves a margin. Every other sample is within kTolerance.
constexpr double kTieInverseScaleX = 1.4285714285714286; // the scale scenes' H[0], 1 / 0.7
constexpr double kTieInverseOffsetX = -6.9428571428571431; // their H[2], which puts the column 15 on the ties
constexpr int kTieColumn = 15;
constexpr double kTieTolerance = 1.5e-2;
// The reference reads its Mitchell table with B = C = 0.33 (0.89 at 0, 0.055 at one pixel); Rows reads the
// Mitchell-Netravali cubic with B = C = 1 / 3, as the other Mitchell options do (8 / 9 and 1 / 18). That is a
// rounding of the reference's constant, not a feature, so the Mitchell scenes are compared within
// kMitchellTolerance: measured up to 1.3e-3 (rotate30/Mitchell, on the white pixel), and 2e-3 leaves a margin.
constexpr double kMitchellTolerance = 2e-3;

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
            }
        }
        for (size_t p = 0; p < listedB.size(); ++p) {
            if (!listedB[p]) {
                sceneWorst = (std::max)( sceneWorst, (double)std::abs(out[p * 4 + 2]) );
            }
        }
        worst = (std::max)( worst, (std::max)(sceneWorst, tieWorst) );
        if (sc.filter == OFX::eFilterMitchell) {
            worstMitchell = (std::max)(worstMitchell, sceneWorst);
        } else {
            worstOther = (std::max)(worstOther, sceneWorst);
        }
        ++checks;
        const double tolerance = (sc.filter == OFX::eFilterMitchell) ? kMitchellTolerance : kTolerance;
        if ( !(sceneWorst <= tolerance) || !(tieWorst <= kTieTolerance) ) {
            ++failures;
            std::printf("FAIL %s: %.3g from the reference (%.3g in the tie column)\n", sc.name, sceneWorst, tieWorst);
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
