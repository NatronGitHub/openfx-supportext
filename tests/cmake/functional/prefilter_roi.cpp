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
// Not covered: the step of getPrefilterRoIExpansion from the RoI action's canonical rectangle to
// the output pixel rectangle (render scale, PAR, fields); only the bound on pixel rectangles is.
// The cases are pseudo-random with fixed seeds; a failure prints the case.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <vector>

#include "MockHost.h"

#include "ofxsFilter.h"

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

    TestImage(const OfxRectI& bounds,
              const OfxRectI& rod)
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
        ++gChecks;
        if ( !(mx <= w.x) || !(my <= w.y) ) {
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
} // namespace

int
main()
{
    SxMock::install();
    testBound();
    testClamp();
    std::printf("prefilter roi: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
