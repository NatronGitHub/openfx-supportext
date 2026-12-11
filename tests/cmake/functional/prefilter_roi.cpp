// functional_prefilter_roi: the two contracts of Prefilter Downscaling that let Transform3x3
// request a source RoI smaller than the whole source (#281, #283), checked with the real
// ofxsFilter.h on OFX::Image objects of the fake host (common/MockHost.h):
// - bound: ofxsFilterPrefilterWidthsBound(H, rect) bounds the kernel widths that
//   ofxsFilterInterpolate2DPrefilter uses at every output pixel centre of rect, for random
//   affine and projective inverse transforms H (the widths are computed from the derivatives of
//   H as Transform3x3Processor does). getPrefilterRoIExpansion widens the RoI by this bound, so a
//   width above it reads source pixels outside the RoI, which the host may not have rendered;
// - clamp: with a source image cropped inside its RoD (a host that fetched only the RoI), every
//   prefiltered sample equals that of the same source extended to the RoD by repeating its edge
//   pixels: the taps the host didn't fetch, between the image bounds and the RoD, are clamped to
//   the bounds, with and without Black Outside, so a tile or a cropped region renders as the
//   corresponding part of a whole-frame render. Some samples must have such taps (else the case
//   would test nothing): the check counts the samples whose result differs from an image
//   without RoD.
// - separable: OfxsFilterPrefilterSeparable, the two-pass render of the scale-only and 90-degree
//   transforms (#280), gives the output of ofxsFilterInterpolate2DPrefilter (and, with Feline's taps, that of
//   ofxsFilterInterpolate2DFeline, #292) at every pixel within
//   kSeparableUlps units in the last place, and almost always bit for bit, with random filters, Clamp,
//   Black Outside and sources cropped inside their RoD, half of them with samples that use the whole float
//   mantissa (where the order of the sums shows more often). The two sum the same products in another
//   order (the columns of the footprint first, or its rows), so the last bit may differ (#316): the case
//   where it was found (Parzen, 90 degrees, 1/2) is checked by itself. With Black Outside, the per-pixel render of
//   Exact and Feline has its antialiased edge (the derivatives kept outside the source, ofxsFilterEdgeCovers); a third
//   run puts the RoD's corner in every window, with Black Outside;
// - wide footprint: Exact's widths go beyond 16 (up to 64): a scale by 1/40 gets the kernel widened by 40, and one by
//   1/64 with Lanczos6 all its 384 taps per axis;
// - Feline reach: Feline reads the source only within ofxsFilterPrefilterFelineReach of the samples, by which
//   getPrefilterRoIExpansion widens the RoI with Feline: the output of a window is the same when the source
//   is cropped to the window's footprint widened by the reach (and not when it is cropped to half of it).
// - snap: a rotation by a multiple of 90 degrees built from cos and sin (cos(pi/2) is 6.1e-17, not 0),
//   once ofxsMatSnapNegligible sets its negligible entries to 0 as Transform3x3 does, is the matrix
//   with exact zeros, takes the two-pass render, and renders bit for bit as that matrix per pixel.
//   The same for rotations by 90, 180 and 270 degrees about a centre, built as Transform builds them
//   (ofxsMatInverseTransformCanonical, or ofxsMatTransformCanonical when inverted, from degrees or
//   as k * (pi / 2)): the translation must be exact too (#296: with the rounded cos and sin, 270
//   degrees about (320, 240) gave a translation y of -79.999999999999943, which the snap doesn't
//   touch).
// The step of getPrefilterRoIExpansion from the RoI action's canonical rectangle to the output pixel
// rectangle (render scale, PAR, fields) is checked by functional_transform3x3_roi (#288).
// Bit for bit on every compiler (#290): separable and snap compare two code paths, which a compiler
// that contracts a * b + c into a fused multiply-add in one and not in the other makes differ. ctest
// runs this program on every CI job, built without optimisation; it was only checked with Apple clang
// on arm64 (contraction within expressions). On the Linux job's x86-64 GCC that build contracts nothing
// (no FMA instruction in the default target, no optimisation), so CMakeLists.txt also builds it as
// functional_prefilter_roi_contract: -O2 and -ffp-contract=fast (GCC's default in GNU mode, across
// statements), with FMA instructions on an x86-64 CPU that has them. On arm64, clang's unoptimised
// build already fuses within expressions (-ffp-contract=on); this one fuses across statements and
// after inlining too. The bound check allows 4 ulps (see testBound); separable and snap stay exact.
// The cases are pseudo-random with fixed seeds; a failure prints the case.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "MockHost.h"

#include "ofxsFilter.h"
#include "ofxsMatrix2D.h"

namespace {

int gChecks = 0;
int gFailures = 0;

const double kPi = 3.14159265358979323846;

// A float RGBA image: its pixels cover bounds, rod is its kOfxImagePropRegionOfDefinition. The
// pixel values are a function of the absolute coordinates, so that a crop of a larger image has
// the same values.
struct TestImage
{
    std::vector<float> data;
    SxMock::Props props;
    std::unique_ptr<OFX::Image> img;

    // fine: samples with every bit of the float mantissa (not multiples of 1/255), where a different order
    // of the sums shows more often in the result
    TestImage(const OfxRectI& bounds,
              const OfxRectI& rod,
              bool fine = false)
    {
        const size_t w = (size_t)(bounds.x2 - bounds.x1);
        const size_t h = (size_t)(bounds.y2 - bounds.y1);
        data.resize(w * h * 4);
        for (size_t y = 0; y < h; ++y) {
            for (size_t x = 0; x < w; ++x) {
                unsigned v = ( (unsigned)(x + bounds.x1) * 73856093u ) ^ ( (unsigned)(y + bounds.y1) * 19349663u );
                v ^= v >> 13;
                v *= 0x5bd1e995u;
                v ^= v >> 15;
                float* p = &data[(y * w + x) * 4];
                p[0] = (v & 0xff) / 255.f;
                p[1] = ( (v >> 8) & 0xff ) / 255.f;
                p[2] = ( (v >> 16) & 0xff ) / 255.f;
                p[3] = 0.5f + ( (v >> 24) & 0x7f ) / 254.f;
                if (fine) {
                    for (int c = 0; c < 4; ++c) {
                        v = v * 1103515245u + 12345u;
                        p[c] = (float)( (v >> 8) & 0xffffff ) / 16777216.f * 2.f - 0.5f;
                    }
                }
            }
        }
        props.p[kOfxImagePropData] = { data.empty() ? NULL : (void*)&data[0] };
        props.i[kOfxImagePropRowBytes] = { (int)(w * 4 * sizeof(float)) };
        props.d[kOfxImagePropPixelAspectRatio] = { 1. };
        props.s[kOfxImageEffectPropComponents] = { kOfxImageComponentRGBA };
        props.s[kOfxImageEffectPropPixelDepth] = { kOfxBitDepthFloat };
        props.s[kOfxImageEffectPropPreMultiplication] = { kOfxImagePreMultiplied };
        props.i[kOfxImagePropRegionOfDefinition] = { rod.x1, rod.y1, rod.x2, rod.y2 };
        props.i[kOfxImagePropBounds] = { bounds.x1, bounds.y1, bounds.x2, bounds.y2 };
        props.s[kOfxImagePropField] = { kOfxImageFieldNone };
        props.s[kOfxImagePropUniqueIdentifier] = { "image" };
        props.d[kOfxImageEffectPropRenderScale] = { 1., 1. };
        img.reset( new OFX::Image( props.handle() ) );
    }
};

// a random inverse transform (output pixel to source pixel): a scale down or up, a rotation, a
// skew and a translation, and, if projective, a perspective term
OFX::Matrix3x3
randomH(std::mt19937& g,
        bool projective)
{
    std::uniform_real_distribution<double> u(0., 1.);
    const double s = std::exp( std::log(0.4) + u(g) * ( std::log(30.) - std::log(0.4) ) ); // inverse scale
    const double sx = s * std::exp(u(g) - 0.5);
    const double a = (u(g) < 0.6) ? (u(g) - 0.5) * 2 * kPi : 0.;
    const double k = (u(g) < 0.3) ? u(g) - 0.5 : 0.;
    const OFX::Matrix3x3 R(std::cos(a), -std::sin(a), 0, std::sin(a), std::cos(a), 0, 0, 0, 1);
    const OFX::Matrix3x3 S(sx, k * s, 0, 0, s, 0, 0, 0, 1);
    const OFX::Matrix3x3 T(1, 0, (u(g) - 0.5) * 400, 0, 1, (u(g) - 0.5) * 400, 0, 0, 1);
    OFX::Matrix3x3 H = T * R * S;
    if (projective) {
        const double p = (u(g) < 0.5) ? 1e-4 : 2e-3;
        H(2, 0) = (u(g) - 0.5) * p;
        H(2, 1) = (u(g) - 0.5) * p;
    }

    return H;
}

void
testBound()
{
    std::mt19937 g(1);
    std::uniform_real_distribution<double> u(0., 1.);
    int capped = 0;
    for (int n = 0; n < 400; ++n) {
        const bool projective = (n % 2 == 1);
        const OFX::Matrix3x3 H = randomH(g, projective);
        // a rectangle of output pixels
        OfxRectD r;
        r.x1 = std::floor( (u(g) - 0.5) * 2000 );
        r.x2 = r.x1 + 1 + std::floor(u(g) * 300);
        r.y1 = std::floor( (u(g) - 0.5) * 2000 );
        r.y2 = r.y1 + 1 + std::floor(u(g) * 200);
        const OfxPointD w = OFX::ofxsFilterPrefilterWidthsBound(H, r);
        capped += (w.x == OFX::kOfxsFilterPrefilterMaxWidth && w.y == OFX::kOfxsFilterPrefilterMaxWidth);
        // the widths at every output pixel centre, from the derivatives of H at that point, as
        // Transform3x3Processor computes them for ofxsFilterInterpolate2DPrefilter (which clamps
        // them to [1, OFX::kOfxsFilterPrefilterMaxWidth]); where z <= 0 the render writes black.
        // A copy of the render's Jacobian: keep it in sync with ofxsTransform3x3Processor.h
        // (Jxx... in multiThreadProcessImagesNoBlur and multiThreadProcessImagesMotionBlur)
        double mx = 1.;
        double my = 1.;
        for (double y = r.y1 + 0.5; y < r.y2; y += 1.) {
            for (double x = r.x1 + 0.5; x < r.x2; x += 1.) {
                const double X = H(0, 0) * x + H(0, 1) * y + H(0, 2);
                const double Y = H(1, 0) * x + H(1, 1) * y + H(1, 2);
                const double z = H(2, 0) * x + H(2, 1) * y + H(2, 2);
                if ( !(z > 0.) ) {
                    continue;
                }
                const double zz = z * z;
                const double Jxx = (H(0, 0) * z - X * H(2, 0)) / zz;
                const double Jxy = (H(0, 1) * z - X * H(2, 1)) / zz;
                const double Jyx = (H(1, 0) * z - Y * H(2, 0)) / zz;
                const double Jyy = (H(1, 1) * z - Y * H(2, 1)) / zz;
                mx = (std::max)( mx, (std::min)(std::sqrt(Jxx * Jxx + Jxy * Jxy), OFX::kOfxsFilterPrefilterMaxWidth) );
                my = (std::max)( my, (std::min)(std::sqrt(Jyx * Jyx + Jyy * Jyy), OFX::kOfxsFilterPrefilterMaxWidth) );
            }
        }
        // within 4 ulps: with contraction (-ffp-contract=fast and FMA, functional_prefilter_roi_contract
        // on x86-64 GCC), this copy's sqrt(a * a + b * b) and the bound's are fused differently, and
        // differ by an ulp at affine transforms, where the bound is exact (#290). A width an ulp above
        // the bound moves the prefilter's footprint by about 1e-15 source pixel.
        const double ulps = 1. + 4. * DBL_EPSILON;
        ++gChecks;
        if ( !(mx <= w.x * ulps) || !(my <= w.y * ulps) ) {
            ++gFailures;
            std::printf("FAIL bound/%s/%d: rect (%g, %g, %g, %g): widths (%.17g, %.17g) above the bound (%.17g, %.17g)\n",
                        projective ? "projective" : "affine", n, r.x1, r.y1, r.x2, r.y2, mx, my, w.x, w.y);
        }
    }
    // not vacuous: most rectangles must have a bound below the cap (every width is within the cap)
    ++gChecks;
    if ( !(capped < 400 / 2) ) {
        ++gFailures;
        std::printf("FAIL bound: %d of 400 rectangles at the cap\n", capped);
    }
    std::printf("bound: 400 rectangles (half projective), %d at the cap\n", capped);
}

const OFX::FilterEnum kFilters[] = {
    OFX::eFilterBilinear, OFX::eFilterCubic, OFX::eFilterKeys, OFX::eFilterSimon, OFX::eFilterRifman,
    OFX::eFilterMitchell, OFX::eFilterParzen, OFX::eFilterNotch, OFX::eFilterLanczos4, OFX::eFilterLanczos6,
    OFX::eFilterSinc4
};

template <OFX::FilterEnum filter, bool clamp>
void
prefilter(const double* f,
          const double* J,
          const OFX::Image* src,
          bool blackOutside,
          float* out)
{
    OFX::ofxsFilterInterpolate2DPrefilter<float, 4, filter, clamp>(f[0], f[1], J[0], J[1], J[2], J[3], src, blackOutside, out);
}

template <bool clamp>
void
prefilterAny(OFX::FilterEnum filter,
             const double* f,
             const double* J,
             const OFX::Image* src,
             bool blackOutside,
             float* out)
{
    switch (filter) {
#define SX_CASE(F) case OFX::F: prefilter<OFX::F, clamp>(f, J, src, blackOutside, out); break;
    SX_CASE(eFilterBilinear) SX_CASE(eFilterCubic) SX_CASE(eFilterKeys) SX_CASE(eFilterSimon)
    SX_CASE(eFilterRifman) SX_CASE(eFilterMitchell) SX_CASE(eFilterParzen) SX_CASE(eFilterNotch)
    SX_CASE(eFilterLanczos4) SX_CASE(eFilterLanczos6) SX_CASE(eFilterSinc4)
#undef SX_CASE
    default:
        break;
    }
}

void
testClamp()
{
    std::mt19937 g(2);
    std::uniform_real_distribution<double> u(0., 1.);
    const OfxRectI rod = { 0, 0, 600, 400 };
    const OfxRectI noRod = { 0, 0, 0, 0 };
    long tested = 0;
    long touched = 0;
    for (int n = 0; n < 60; ++n) {
        // a crop inside the RoD
        OfxRectI b;
        b.x1 = (int)(u(g) * 300);
        b.x2 = b.x1 + 1 + (int)(u(g) * 300);
        b.y1 = (int)(u(g) * 200);
        b.y2 = b.y1 + 1 + (int)(u(g) * 200);
        TestImage crop(b, rod);
        TestImage cropNoRod(b, noRod);
        // the crop extended to the RoD by repeating its edge pixels
        TestImage ext(rod, rod);
        for (int y = rod.y1; y < rod.y2; ++y) {
            for (int x = rod.x1; x < rod.x2; ++x) {
                const int cx = (std::max)( b.x1, (std::min)(x, b.x2 - 1) );
                const int cy = (std::max)( b.y1, (std::min)(y, b.y2 - 1) );
                std::memcpy( ext.img->getPixelAddress(x, y), crop.img->getPixelAddress(cx, cy), 4 * sizeof(float) );
            }
        }
        for (int k = 0; k < 200; ++k) {
            // a sample near the crop, with a downscaling footprint up to the cap
            const double f[2] = { b.x1 - 40 + u(g) * (b.x2 - b.x1 + 80), b.y1 - 40 + u(g) * (b.y2 - b.y1 + 80) };
            const double J[4] = { (u(g) - 0.3) * 12, (u(g) - 0.5) * 4, (u(g) - 0.5) * 4, (u(g) - 0.3) * 12 };
            if ( !(std::hypot(J[0], J[1]) > 1.) && !(std::hypot(J[2], J[3]) > 1.) ) {
                continue; // no downscaling: a plain interpolation, not the prefilter
            }
            const bool blackOutside = u(g) < 0.7;
            const OFX::FilterEnum filter = kFilters[g() % 11];
            const bool clamp = u(g) < 0.3;
            float a[4];
            float c[4];
            float o[4];
            if (clamp) {
                prefilterAny<true>(filter, f, J, crop.img.get(), blackOutside, a);
                prefilterAny<true>(filter, f, J, ext.img.get(), blackOutside, c);
                prefilterAny<true>(filter, f, J, cropNoRod.img.get(), blackOutside, o);
            } else {
                prefilterAny<false>(filter, f, J, crop.img.get(), blackOutside, a);
                prefilterAny<false>(filter, f, J, ext.img.get(), blackOutside, c);
                prefilterAny<false>(filter, f, J, cropNoRod.img.get(), blackOutside, o);
            }
            ++tested;
            ++gChecks;
            if (std::memcmp( a, c, sizeof(a) ) != 0) {
                ++gFailures;
                if (gFailures < 10) {
                    std::printf("FAIL clamp/%d/%d: filter %d, clamp %d, Black Outside %d, at (%g, %g), crop (%d, %d, %d, %d): %g, edge-extended %g\n",
                                n, k, (int)filter, (int)clamp, (int)blackOutside, f[0], f[1], b.x1, b.y1, b.x2, b.y2, a[0], c[0]);
                }
            }
            touched += (std::memcmp( a, o, sizeof(a) ) != 0);
        }
    }
    ++gChecks;
    if (touched == 0) {
        ++gFailures;
        std::printf("FAIL clamp: no sample has a tap between the bounds and the RoD\n");
    }
    std::printf("clamp: %ld samples, %ld with taps between the bounds and the RoD\n", tested, touched);
}
// the per-pixel render of Transform3x3Processor: ofxsFilterTransformPixel, then the prefilter; with edge (Exact with
// Black Outside), the derivatives everywhere, and where that box exists, off the image of the source
// (ofxsFilterEdgeCovers: within the widened filter's reach where it is scaled down) black where it is scaled down,
// else the plain filter. This restates the rule
// of transform3x3InterpolateRow (ofxsTransform3x3Processor.h, which this header-only test doesn't include), so that
// the two passes are checked against it; functional_transform3x3_paths checks the processor's own rule.
template <bool clamp>
void
perPixel(OFX::FilterEnum filter,
         const OFX::Matrix3x3& H,
         int x,
         int y,
         const OFX::Image* src,
         bool blackOutside,
         float* out,
         bool edge = false)
{
    static constexpr OfxRectI kAnywhere = { INT_MIN, INT_MIN, INT_MAX, INT_MAX };
    double f[2];
    double J[4];
    OFX::OfxsFilterEdge rule;
    const bool cut = edge && OFX::ofxsFilterEdgeBox(H, src->getRegionOfDefinition(), filter, OFX::eFilterDownscaleExact, true, &rule);
    bool ok = OFX::ofxsFilterTransformPixel(H, x, y, cut ? kAnywhere : src->getBounds(), !cut && blackOutside, &f[0], &f[1], J);
    if ( ok && cut && !OFX::ofxsFilterEdgeCovers(rule, x, y, f[0], f[1], J) ) {
        ok = !OFX::ofxsFilterScalesDown(J) && OFX::ofxsFilterTransformPixel(H, x, y, src->getBounds(), blackOutside, &f[0], &f[1], J);
    }
    if (!ok) {
        std::fill(out, out + 4, 0.f);

        return;
    }
    prefilterAny<clamp>(filter, f, J, src, blackOutside, out);
}

// the per-pixel render of Feline (ofxsFilterInterpolate2DFeline), clamp being the filter's Clamp, with its edge (as
// perPixel)
void
perPixelFeline(OFX::FilterEnum filter,
               bool clamp,
               const OFX::Matrix3x3& H,
               int x,
               int y,
               const OFX::Image* src,
               bool blackOutside,
               float* out,
               bool edge = false)
{
    static constexpr OfxRectI kAnywhere = { INT_MIN, INT_MIN, INT_MAX, INT_MAX };
    double f[2];
    double J[4];
    OFX::OfxsFilterEdge rule;
    const bool cut = edge && OFX::ofxsFilterEdgeBox(H, src->getRegionOfDefinition(), filter, OFX::eFilterDownscaleFeline, true, &rule);
    bool ok = OFX::ofxsFilterTransformPixel(H, x, y, cut ? kAnywhere : src->getBounds(), !cut && blackOutside, &f[0], &f[1], J);
    if ( ok && cut && !OFX::ofxsFilterEdgeCovers(rule, x, y, f[0], f[1], J) ) {
        ok = !OFX::ofxsFilterScalesDown(J) && OFX::ofxsFilterTransformPixel(H, x, y, src->getBounds(), blackOutside, &f[0], &f[1], J);
    }
    if (!ok) {
        std::fill(out, out + 4, 0.f);

        return;
    }
    OFX::ofxsFilterInterpolate2DFelineOf<float, 4>(filter, clamp, f[0], f[1], J[0], J[1], J[2], J[3], src, blackOutside, out);
}

// the rows of a window, into out (4 floats per pixel)
class WindowOutput
    : public OFX::OfxsFilterPrefilterOutput
{
public:
    WindowOutput(const OfxRectI& w,
                 float* out)
        : _w(w)
        , _out(out)
    {
    }

    void row(int y,
             int x1,
             int x2,
             const float* pixels) override
    {
        std::memcpy( _out + ( (size_t)(y - _w.y1) * (_w.x2 - _w.x1) + (x1 - _w.x1) ) * 4, pixels, (size_t)(x2 - x1) * 4 * sizeof(float) );
    }

    bool abort() override
    {
        return false;
    }

private:
    const OfxRectI _w;
    float* const _out;
};

// the image of a window: OfxsFilterPrefilterSeparable
template <OFX::FilterEnum filter, bool clamp>
void
renderWindow(const OFX::Matrix3x3& H,
             const OFX::Image* src,
             bool blackOutside,
             const OfxRectI& w,
             float* out,
             bool feline)
{
    WindowOutput put(w, out);
    OFX::OfxsFilterPrefilterSeparable<float, 4> s(H, src, blackOutside, filter, clamp, w,
                                                  feline ? OFX::eFilterDownscaleFeline : OFX::eFilterDownscaleExact, true);
    s.render(put);
}

template <bool clamp>
void
renderWindowAny(OFX::FilterEnum filter,
                const OFX::Matrix3x3& H,
                const OFX::Image* src,
                bool blackOutside,
                const OfxRectI& w,
                float* out,
                bool feline = false)
{
    switch (filter) {
#define SX_CASE(F) case OFX::F: renderWindow<OFX::F, clamp>(H, src, blackOutside, w, out, feline); break;
    SX_CASE(eFilterBilinear) SX_CASE(eFilterCubic) SX_CASE(eFilterKeys) SX_CASE(eFilterSimon)
    SX_CASE(eFilterRifman) SX_CASE(eFilterMitchell) SX_CASE(eFilterParzen) SX_CASE(eFilterNotch)
    SX_CASE(eFilterLanczos4) SX_CASE(eFilterLanczos6) SX_CASE(eFilterSinc4)
#undef SX_CASE
    default:
        break;
    }
}

// The tolerance of the separable check, in units in the last place of the float output: the largest
// difference measured over these cases is 1 ulp (see the summary line); 2 leaves room for other compilers.
constexpr long long kSeparableUlps = 2;

// The distance between two floats in units in the last place (0 if both are the same NaN), -1 for a NaN
// against a number
long long
ulpDistance(float a,
            float b)
{
    if (std::memcmp( &a, &b, sizeof(float) ) == 0) {
        return 0;
    }
    if ( std::isnan(a) || std::isnan(b) ) {
        return -1;
    }
    int32_t ia, ib;
    std::memcpy( &ia, &a, sizeof(float) );
    std::memcpy( &ib, &b, sizeof(float) );
    const long long oa = (ia < 0) ? (long long)INT32_MIN - ia : ia; // ordered: -0 and +0 are both 0
    const long long ob = (ib < 0) ? (long long)INT32_MIN - ib : ib;

    return (oa > ob) ? oa - ob : ob - oa;
}

// the two-pass render against the per-pixel one: the filter's prefilter (with its edge, with Black Outside), or Feline
// (feline); corner: the RoD's corner in every window, with Black Outside
void
testSeparable(bool feline,
              bool corner = false)
{
    const char* name = feline ? " Feline" : corner ? " edge" : "";
    std::mt19937 g(feline ? 5 : corner ? 7 : 3);
    std::uniform_real_distribution<double> u(0., 1.);
    const OfxRectI rod = { -20, -10, 300, 220 };
    long separable = 0; // the pixels that the two passes render (scaled down, derivatives not 0)
    long notExact = 0; // the pixels that are not bit-identical
    long outside = 0; // corner: the pixels outside the source that the widened kernel reaches (not 0)
    long long maxUlps = 0;
    int failed = 0;
    for (int n = 0; n < 200; ++n) {
        // a scale down or up, flips, and every other case the axes swapped (a rotation by 90 or 270 degrees)
        const double sx = std::exp( std::log(0.5) + u(g) * ( std::log(6.) - std::log(0.5) ) ) * (u(g) < 0.2 ? -1 : 1);
        const double sy = std::exp( std::log(0.5) + u(g) * ( std::log(6.) - std::log(0.5) ) ) * (u(g) < 0.2 ? -1 : 1);
        const bool swapped = (n % 2 == 1);
        double tx = u(g) * 280 - (sx < 0 ? sx * 40 : 0);
        double ty = u(g) * 200 - (sy < 0 ? sy * 30 : 0);
        if (corner) {
            // the corner (-20, -10) of the RoD inside the window
            tx = -20. - sx * (0.5 + 15. * u(g));
            ty = -10. - sy * (0.5 + 10. * u(g));
        }
        const OFX::Matrix3x3 H = swapped ? OFX::Matrix3x3(0, sx, tx, sy, 0, ty, 0, 0, 1) : OFX::Matrix3x3(sx, 0, tx, 0, sy, ty, 0, 0, 1);
        // the source cropped inside its RoD half of the time (a host that fetched only the RoI)
        OfxRectI b = rod;
        if (u(g) < 0.5) {
            b.x1 += (int)(u(g) * 80);
            b.y1 += (int)(u(g) * 60);
            b.x2 -= (int)(u(g) * 80);
            b.y2 -= (int)(u(g) * 60);
        }
        TestImage src(b, rod, n >= 100); // fine samples in the second half (#316)
        const OfxRectI w = { -5, -5, 20 + (int)(u(g) * 10), 15 + (int)(u(g) * 10) };
        const bool blackOutside = (u(g) < 0.5) || corner;
        const bool edge = blackOutside;
        const OFX::FilterEnum filter = kFilters[g() % 11];
        const bool clamp = u(g) < 0.3;
        std::vector<float> out( (size_t)(w.x2 - w.x1) * (w.y2 - w.y1) * 4 );
        if (clamp) {
            renderWindowAny<true>(filter, H, src.img.get(), blackOutside, w, &out[0], feline);
        } else {
            renderWindowAny<false>(filter, H, src.img.get(), blackOutside, w, &out[0], feline);
        }
        bool same = true;
        for (int y = w.y1; y < w.y2; ++y) {
            for (int x = w.x1; x < w.x2; ++x) {
                // the per-pixel render with Clamp only for the filters whose kernel has negative weights,
                // as Transform3x3Processor renders it (ofxsFilterUsesClamp)
                float ref[4];
                if (feline) {
                    perPixelFeline(filter, clamp && OFX::ofxsFilterUsesClamp(filter), H, x, y, src.img.get(), blackOutside, ref, edge);
                } else if ( clamp && OFX::ofxsFilterUsesClamp(filter) ) {
                    perPixel<true>(filter, H, x, y, src.img.get(), blackOutside, ref, edge);
                } else {
                    perPixel<false>(filter, H, x, y, src.img.get(), blackOutside, ref, edge);
                }
                const float* p = &out[( (size_t)(y - w.y1) * (w.x2 - w.x1) + (x - w.x1) ) * 4];
                long long d = 0;
                for (int c = 0; c < 4 && d >= 0; ++c) {
                    const long long dc = ulpDistance(p[c], ref[c]);
                    d = (dc < 0) ? -1 : (std::max)(d, dc);
                }
                notExact += (d != 0);
                maxUlps = (std::max)(maxUlps, d);
                if ( (d < 0) || (d > kSeparableUlps) ) {
                    if (same && failed < 10) {
                        std::printf("FAIL separable%s/%d: %s, filter %d, clamp %d, Black Outside %d, pixel (%d, %d): %.9g, per pixel %.9g\n",
                                    name, n, swapped ? "swapped" : "axis-aligned", (int)filter, (int)clamp, (int)blackOutside, x, y, p[0], ref[0]);
                    }
                    same = false;
                }
                double f[2];
                double J[4];
                const bool inside = OFX::ofxsFilterTransformPixel(H, x, y, src.img->getBounds(), blackOutside, &f[0], &f[1], J) &&
                                    (J[0] != 0. || J[1] != 0.) && (J[2] != 0. || J[3] != 0.);
                const bool down = (std::hypot( H(0, 0), H(0, 1) ) > 1.) || (std::hypot( H(1, 0), H(1, 1) ) > 1.);
                separable += inside && down;
                outside += corner && !inside && down && ( (ref[0] != 0.f) || (ref[1] != 0.f) || (ref[2] != 0.f) || (ref[3] != 0.f) );
            }
        }
        ++gChecks;
        if (!same) {
            ++gFailures;
            ++failed;
        }
    }
    // the case of #316: Parzen, rotated by 90 degrees and scaled down by 2, on the samples of
    // functional_transform3x3_paths, where 1 and 2 pixels differ in the last bit
    if (!feline && !corner) {
        const OFX::Matrix3x3 H(0, -2, 60, 2, 0, 2.5, 0, 0, 1);
        const OfxRectI b = { 0, 0, 40, 30 };
        TestImage src(b, b);
        unsigned h = 12345;
        for (float& v : src.data) {
            h = h * 1103515245u + 12345u;
            v = ( (h >> 8) & 0xffff ) / 32768.f - 0.5f;
        }
        const OfxRectI w = { -5, -5, 45, 35 };
        for (int blackOutside = 0; blackOutside < 2; ++blackOutside) {
            std::vector<float> out( (size_t)(w.x2 - w.x1) * (w.y2 - w.y1) * 4 );
            renderWindowAny<false>(OFX::eFilterParzen, H, src.img.get(), blackOutside, w, &out[0]);
            long long worst = 0;
            for (int y = w.y1; y < w.y2; ++y) {
                for (int x = w.x1; x < w.x2; ++x) {
                    float ref[4];
                    perPixel<false>(OFX::eFilterParzen, H, x, y, src.img.get(), blackOutside, ref, blackOutside);
                    const float* p = &out[( (size_t)(y - w.y1) * (w.x2 - w.x1) + (x - w.x1) ) * 4];
                    long long d = 0;
                    for (int c = 0; c < 4 && d >= 0; ++c) {
                        const long long dc = ulpDistance(p[c], ref[c]);
                        d = (dc < 0) ? -1 : (std::max)(d, dc);
                    }
                    notExact += (d != 0);
                    worst = (d < 0 || worst < 0) ? -1 : (std::max)(worst, d);
                }
            }
            ++gChecks;
            if ( (worst < 0) || (worst > kSeparableUlps) ) {
                ++gFailures;
                std::printf("FAIL separable: Parzen, 90 degrees, 1/2, Black Outside %d: %lld ulps from per pixel\n",
                            blackOutside, worst);
            }
            maxUlps = (std::max)(maxUlps, worst);
        }
    }
    // not vacuous: most pixels go through the two passes (with corner, about a quarter are inside the source); with
    // corner, the widened kernel reaches many pixels outside the source
    ++gChecks;
    if ( !(separable > 200L * 25 * 20 / (corner ? 16 : 4) ) || ( corner && !(outside > 200L * 10) ) ) {
        ++gFailures;
        std::printf("FAIL separable%s: only %ld pixels rendered in two passes, %ld outside the source\n", name, separable, outside);
    }
    const std::string outsideCount = corner ? ", " + std::to_string(outside) + " outside it" : std::string();
    std::printf("separable%s: 200 windows (half of them 90-degree), %ld pixels scaled down inside the source%s, %ld not bit "
                "for bit, at most %lld ulps (tolerance %lld)\n", name, separable, outsideCount.c_str(), notExact, maxUlps, kSeparableUlps);
}

// Feline's reach (ofxsFilterPrefilterFelineReach), by which getPrefilterRoIExpansion widens the RoI: the
// per-pixel Feline of a window is the same when the source is cropped to the window's footprint widened by
// the reach, for rotated anisotropic scale-downs (radii 1 to 16, anisotropy 1 to 16, any angle), axis-aligned
// ones, and perspectives. Not vacuous: cropped to half the reach, the output changes somewhere.
void
testFelineReach()
{
    std::mt19937 g(6);
    std::uniform_real_distribution<double> u(0., 1.);
    const OfxRectI rod = { -400, -400, 400, 400 };
    TestImage whole(rod, rod);
    int halfCut = 0;
    int failed = 0;
    for (int n = 0; n < 120; ++n) {
        const double s2 = std::exp( u(g) * std::log(6.) );
        const double a = std::exp( u(g) * std::log(16.) );
        const double angle = (n % 4 == 3) ? 0. : u(g) * kPi;
        const double ca = std::cos(angle), sa = std::sin(angle);
        OFX::Matrix3x3 H(s2 * a * ca, -s2 * sa, (u(g) - 0.5) * 100, s2 * a * sa, s2 * ca, (u(g) - 0.5) * 100, 0, 0, 1);
        if (n % 3 == 2) {
            H(2, 0) = (u(g) - 0.5) * 2e-3;
            H(2, 1) = (u(g) - 0.5) * 2e-3;
        }
        const OfxRectI w = { -6 + (int)(u(g) * 6), -5 + (int)(u(g) * 6), 6 + (int)(u(g) * 6), 5 + (int)(u(g) * 6) };
        const OFX::FilterEnum filter = kFilters[g() % 11];
        const bool blackOutside = u(g) < 0.5;
        const OfxRectD wr = { (double)w.x1, (double)w.y1, (double)w.x2, (double)w.y2 };
        const OfxPointD wb = OFX::ofxsFilterPrefilterWidthsBound(H, wr, OFX::kOfxsFilterFelineMaxWidth);
        double x1 = HUGE_VAL, y1 = HUGE_VAL, x2 = -HUGE_VAL, y2 = -HUGE_VAL;
        for (int c = 0; c < 4; ++c) {
            const OFX::Point3D p = H * OFX::Point3D( (c & 1) ? wr.x2 : wr.x1, (c & 2) ? wr.y2 : wr.y1, 1. );
            x1 = (std::min)(x1, p.x / p.z);
            x2 = (std::max)(x2, p.x / p.z);
            y1 = (std::min)(y1, p.y / p.z);
            y2 = (std::max)(y2, p.y / p.z);
        }
        const auto cropTo = [&](double ex, double ey) {
                                const OfxRectI r = { (std::max)( rod.x1, (int)std::floor(x1 - ex) ), (std::max)( rod.y1, (int)std::floor(y1 - ey) ),
                                                     (std::min)( rod.x2, (int)std::ceil(x2 + ex) ), (std::min)( rod.y2, (int)std::ceil(y2 + ey) ) };
                                return r;
                            };
        // the RoI as getRegionsOfInterest asks it (the reach, plus the support R - 0.5 of ofxsFilterExpandRoI
        // beyond the radius R it includes)
        const OfxPointD reach = OFX::ofxsFilterPrefilterFelineReach(filter, wb.x, wb.y);
        TestImage crop(cropTo(reach.x - 0.5, reach.y - 0.5), rod);
        TestImage half(cropTo(reach.x / 2 - 0.5, reach.y / 2 - 0.5), rod);
        const size_t np = (size_t)(w.x2 - w.x1) * (w.y2 - w.y1) * 4;
        std::vector<float> a0(np), c0(np), h0(np);
        for (int y = w.y1; y < w.y2; ++y) {
            for (int x = w.x1; x < w.x2; ++x) {
                const size_t o = ( (size_t)(y - w.y1) * (w.x2 - w.x1) + (x - w.x1) ) * 4;
                perPixelFeline(filter, false, H, x, y, whole.img.get(), blackOutside, &a0[o]);
                perPixelFeline(filter, false, H, x, y, crop.img.get(), blackOutside, &c0[o]);
                perPixelFeline(filter, false, H, x, y, half.img.get(), blackOutside, &h0[o]);
            }
        }
        halfCut += (std::memcmp( &a0[0], &h0[0], np * sizeof(float) ) != 0);
        ++gChecks;
        if (std::memcmp( &a0[0], &c0[0], np * sizeof(float) ) != 0) {
            ++gFailures;
            if (++failed < 10) {
                std::printf("FAIL Feline reach/%d: filter %d, Black Outside %d: the output changes when the source is cropped to the reach\n",
                            n, (int)filter, (int)blackOutside);
            }
        }
    }
    ++gChecks;
    if (halfCut == 0) {
        ++gFailures;
        std::printf("FAIL Feline reach: no window reads beyond half the reach\n");
    }
    std::printf("Feline reach: 120 windows (a third projective), %d read beyond half the reach\n", halfCut);
}

// Exact's widths go beyond 16, up to kOfxsFilterPrefilterMaxWidth: a scale by 1/40 (and 1/40 by 1/25) with Cubic, and by
// 1/64 with Lanczos6 (the most taps, 2 * 3 * 64 = 384 along each axis, which OfxsFilterPrefilterTaps must hold: its
// count is bounded by its capacity, so a smaller capacity would drop taps), widens the kernel by that width, the RoI
// bound is that width, and the render is the kernel widened by it, summed over the source by brute force, within 1e-5
// (and not the kernel widened by 16).
template <OFX::FilterEnum filter>
void
wideFootprint(const TestImage& src,
              const OfxRectI& rod,
              const OfxPointD& s)
{
    const double f[2] = { 0.3, -0.7 };
    const OFX::Matrix3x3 H(s.x, 0, 0, 0, s.y, 0, 0, 0, 1);
    const OfxRectD r = { -4., -4., 4., 4. };
    const OfxPointD wb = OFX::ofxsFilterPrefilterWidthsBound(H, r);
    ++gChecks;
    if ( (wb.x != s.x) || (wb.y != s.y) ) {
        ++gFailures;
        std::printf("FAIL wide footprint: the bound is (%g, %g), not (%g, %g)\n", wb.x, wb.y, s.x, s.y);
    }
    // every tap within R w of the sample, off the pixel grid: 2 R w of them
    OFX::OfxsFilterPrefilterTaps t;
    const bool ok = OFX::ofxsFilterPrefilterTaps(filter, f[0], s.x, false, rod.x1, rod.x2, rod.x1, rod.x2, &t);
    const int expected = 2 * OFX::ofxsFilterRadius(filter) * (int)s.x;
    ++gChecks;
    if ( !ok || (t.n != expected) ) {
        ++gFailures;
        std::printf("FAIL wide footprint (%g, %g), filter %d: %d taps, not %d\n", s.x, s.y, (int)filter, ok ? t.n : -1, expected);
    }
    const double J[4] = { s.x, 0., 0., s.y };
    float out[4];
    prefilter<filter, false>(f, J, src.img.get(), false, out);
    // the brute-force sums of the kernel widened by (wx, wy)
    const auto brute = [&](double wx, double wy, double* v) {
                           double sum = 0.;
                           for (int c = 0; c < 4; ++c) {
                               v[c] = 0.;
                           }
                           const int w = rod.x2 - rod.x1;
                           for (int y = rod.y1; y < rod.y2; ++y) {
                               const double ky = OFX::ofxsFilterKernel(filter, (y + 0.5 - f[1]) / wy);
                               if (ky == 0.) {
                                   continue;
                               }
                               for (int x = rod.x1; x < rod.x2; ++x) {
                                   const double k = OFX::ofxsFilterKernel(filter, (x + 0.5 - f[0]) / wx) * ky;
                                   if (k == 0.) {
                                       continue;
                                   }
                                   const float* p = &src.data[( (size_t)(y - rod.y1) * w + (x - rod.x1) ) * 4];
                                   for (int c = 0; c < 4; ++c) {
                                       v[c] += k * p[c];
                                   }
                                   sum += k;
                               }
                           }
                           for (int c = 0; c < 4; ++c) {
                               v[c] /= sum;
                           }
                       };
    double full[4], capped[4];
    brute(s.x, s.y, full);
    brute(16., 16., capped);
    double d = 0., dCapped = 0.;
    for (int c = 0; c < 4; ++c) {
        d = (std::max)( d, std::abs(out[c] - full[c]) );
        dCapped = (std::max)( dCapped, std::abs(out[c] - capped[c]) );
    }
    ++gChecks;
    if ( !(d <= 1e-5) || !(dCapped > 1e-4) ) {
        ++gFailures;
        std::printf("FAIL wide footprint (%g, %g), filter %d: %.3g from the full width, %.3g from the width 16\n", s.x, s.y,
                    (int)filter, d, dCapped);
    }
}

void
testWideFootprint()
{
    const OfxRectI rod = { -300, -300, 300, 300 };
    const TestImage src(rod, rod);
    wideFootprint<OFX::eFilterCubic>(src, rod, OfxPointD{40., 40.});
    wideFootprint<OFX::eFilterCubic>(src, rod, OfxPointD{40., 25.});
    wideFootprint<OFX::eFilterLanczos6>(src, rod, OfxPointD{64., 64.});
    std::printf("wide footprint: scales 1/40 and 1/40 by 1/25 (Cubic) and 1/64 (Lanczos6, 384 taps per axis) get their full widths\n");
}

// Whether H, the inverse transform as Transform3x3 renders it, is He (exact), takes the two-pass
// render (ofxsFilterPrefilterIsSeparable), and renders bit for bit as He does per pixel, in a
// window w of output pixels, with a random filter and Black Outside.
bool
snapsToExact(std::mt19937& g,
             const OFX::Matrix3x3& H,
             const OFX::Matrix3x3& He,
             const OfxRectI& w,
             const OFX::Image* src)
{
    std::uniform_real_distribution<double> u(0., 1.);
    bool same = OFX::ofxsFilterPrefilterIsSeparable(H);
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            same = same && ( H(i, j) == He(i, j) );
        }
    }
    const bool blackOutside = u(g) < 0.5;
    const OFX::FilterEnum filter = kFilters[g() % 11];
    std::vector<float> out( (size_t)(w.x2 - w.x1) * (w.y2 - w.y1) * 4 );
    if (same) {
        renderWindowAny<false>(filter, H, src, blackOutside, w, &out[0]);
        for (int y = w.y1; y < w.y2 && same; ++y) {
            for (int x = w.x1; x < w.x2 && same; ++x) {
                float ref[4];
                perPixel<false>(filter, He, x, y, src, blackOutside, ref, blackOutside);
                same = (std::memcmp( &out[( (size_t)(y - w.y1) * (w.x2 - w.x1) + (x - w.x1) ) * 4], ref, sizeof(ref) ) == 0);
            }
        }
    }

    return same;
}

void
testSnap()
{
    std::mt19937 g(5);
    std::uniform_real_distribution<double> u(0., 1.);
    const OfxRectI rod = { -20, -10, 300, 220 };
    TestImage src(rod, rod);
    const OfxRectI w = { -5, -5, 20, 15 };
    const double ce[4] = { 1, 0, -1, 0 };
    const double se[4] = { 0, 1, 0, -1 };
    int failed = 0;
    for (int n = 0; n < 40; ++n) {
        const int quarter = n % 4; // 0, 90, 180 or 270 degrees
        const double a = quarter * kPi / 2;
        const double sx = 0.5 + u(g) * 4;
        const double sy = 0.5 + u(g) * 4;
        const double tx = 60 + u(g) * 100;
        const double ty = 40 + u(g) * 80;
        // the inverse transform: rotation, then scale; and the same with the exact cos and sin
        const OFX::Matrix3x3 R(std::cos(a), -std::sin(a), 0, std::sin(a), std::cos(a), 0, 0, 0, 1);
        const OFX::Matrix3x3 Re(ce[quarter], -se[quarter], 0, se[quarter], ce[quarter], 0, 0, 0, 1);
        const OFX::Matrix3x3 S(sx, 0, tx, 0, sy, ty, 0, 0, 1);
        OFX::Matrix3x3 H = S * R;
        const OFX::Matrix3x3 He = S * Re;
        OFX::ofxsMatSnapNegligible(&H);
        ++gChecks;
        if ( !snapsToExact(g, H, He, w, src.img.get()) ) {
            ++gFailures;
            if (++failed < 10) {
                std::printf("FAIL snap/%d: rotation by %d degrees: not the matrix with exact zeros, not separable, or not its render\n",
                            n, quarter * 90);
            }
        }
    }
    // rotations about a centre, as Transform builds them from its parameters, in degrees
    // (ofxsToRadians), and every other 6 cases as k * (pi / 2), the other form ofxsSinCos takes: a
    // centre on a pixel corner or centre (320, 240 is that of 640x480), scales by powers of 2 and
    // a translation that brings the window over the source, so that every entry of the exact
    // matrix, translation included, is representable, whatever the order of the operations.
    const double kScales[4] = { 1., 0.5, 0.25, 2. };
    int centred = 0;
    for (int n = 0; n < 60; ++n) {
        const int quarter = 1 + n % 3; // 90, 180 or 270 degrees
        const double deg = 90. * quarter + 360. * ( (int)(g() % 3) - 1 ); // also -270, ..., 630
        const bool invert = (n / 3) % 2 == 1;
        const bool halfPi = (n / 6) % 2 == 1;
        const double rads = halfPi ? (deg / 90.) * (OFXS_PI / 2) : OFX::ofxsToRadians(deg);
        const double cx = (n < 6) ? 320. : std::floor( (u(g) - 0.5) * 2000 ) / 2;
        const double cy = (n < 6) ? 240. : std::floor( (u(g) - 0.5) * 2000 ) / 2;
        const double scaleX = kScales[g() % 4];
        const double scaleY = kScales[g() % 4];
        const double c = ce[quarter];
        const double s = se[quarter];
        // the source point (px, py) of output (0, 0), and the parameters that give it
        const double px = 40. + (g() % 160);
        const double py = 30. + (g() % 120);
        double tx;
        double ty;
        OFX::Matrix3x3 He;
        OFX::Matrix3x3 H;
        if (!invert) {
            // src = C + diag(1/scale) Rot (out - T - C), Rot = (c s; -s c) (ofxsMatRotation)
            const double ax = (px - cx) * scaleX; // = Rot (-T - C)
            const double ay = (py - cy) * scaleY;
            tx = -cx - (c * ax - s * ay); // -T - C = Rot^T (ax, ay)
            ty = -cy - (s * ax + c * ay);
            He = OFX::Matrix3x3(c / scaleX, s / scaleX, px,
                                -s / scaleY, c / scaleY, py,
                                0, 0, 1);
            H = OFX::ofxsMatInverseTransformCanonical(tx, ty, scaleX, scaleY, 0., 0., false, rads, cx, cy);
        } else {
            // src = C + T + Rot^T diag(scale) (out - C)
            const double bx = -cx * scaleX; // diag(scale) (-C)
            const double by = -cy * scaleY;
            tx = px - cx - (c * bx - s * by);
            ty = py - cy - (s * bx + c * by);
            He = OFX::Matrix3x3(c * scaleX, -s * scaleY, px,
                                s * scaleX, c * scaleY, py,
                                0, 0, 1);
            H = OFX::ofxsMatTransformCanonical(tx, ty, scaleX, scaleY, 0., 0., false, rads, cx, cy);
        }
        OFX::ofxsMatSnapNegligible(&H); // as Transform3x3Plugin::getInverseTransformCanonicalSnapped
        ++gChecks;
        if ( !snapsToExact(g, H, He, w, src.img.get()) ) {
            ++gFailures;
            if (++failed < 20) {
                std::printf("FAIL snap/centred/%d: %srotation by %g degrees (%s) about (%g, %g), scale (%g, %g): "
                            "translation (%.17g, %.17g) instead of (%g, %g), or not separable, or not its render\n",
                            n, invert ? "inverted " : "", deg, halfPi ? "k * pi / 2" : "ofxsToRadians", cx, cy, scaleX, scaleY,
                            H(0, 2), H(1, 2), He(0, 2), He(1, 2));
            }
        }
        ++centred;
    }
    std::printf("snap: 40 rotations by multiples of 90 degrees, %d about a centre\n", centred);
}
} // namespace

int
main()
{
    SxMock::install();
    testBound();
    testClamp();
    testSeparable(false);
    testSeparable(true);
    testSeparable(false, true);
    testFelineReach();
    testWideFootprint();
    testSnap();
    std::printf("prefilter roi: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
