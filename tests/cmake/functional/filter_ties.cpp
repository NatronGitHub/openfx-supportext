// functional_filter_ties: ofxsNearestPixel() (ofxsFilter.h, openfx-misc#492), the pixel of the nearest-pixel
// filters (Impulse, and Box where it magnifies): pixel i covers [i, i+1), and a source position within 1e-9
// pixel of a pixel edge is taken as on the edge.
//
// What it checks:
// - ofxsNearestPixel on exact edges, positions within 1e-9 of an edge on either side (and around 0, where -0
//   and -1e-12 are pixel 0), positions just beyond 1e-9, pixel centres, and NaN and infinities (unchanged:
//   ofxsFloorToPixel's);
// - a 90-degree rotation at PAR 16/15, with Impulse and with Box through ofxsFilterInterpolate2D, at the
//   source positions of the render (ofxsFilterTransformPixel, with the pixel matrices of
//   Transform3x3Plugin): every output pixel is the source pixel that contains the exact (rational) source
//   position. Four output columns put the source position exactly on a row edge in exact arithmetic, which
//   the double rounding of 16/15 moves to either side: before, some of them took the row below. Tested with
//   an integer rotation, and with the Transform plug-in's rotation (ofxsMatInverseTransformCanonical) about
//   (32, 32) and about the centre of a 32x32 format, (16 * 16/15, 16), as in openfx-misc#492.
// Why: at a PAR other than 1, a rotation by 90 degrees maps the pixel centres onto pixel edges; the output
// must not depend on the last bit of the PAR (maintainer decision: always snap Impulse and Box ties).
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <climits>
#include <cmath>
#include <cstdio>
#include <vector>

#include "MockHost.h"

#include "ofxsFilter.h"
#include "ofxsMatrix2D.h"

namespace {

int gChecks = 0;
int gFailures = 0;

void
check(bool ok,
      const char* what,
      double v)
{
    ++gChecks;
    if (!ok) {
        ++gFailures;
        std::printf("FAIL: %s (%.17g)\n", what, v);
    }
}

// floor(a / b), b > 0
long long
floorDiv(long long a,
         long long b)
{
    const long long q = a / b;

    return (a % b != 0 && a < 0) ? q - 1 : q;
}

const int kW = 64;
const int kH = 64;

// a float Alpha source of the fake host whose pixel (x, y) is y * kW + x + 1 (0 is black outside)
struct Source
{
    std::vector<float> data;
    SxMock::Props props;
    std::unique_ptr<OFX::Image> image;

    Source()
        : data( (size_t)kW * kH )
    {
        for (int i = 0; i < kW * kH; ++i) {
            data[i] = (float)(i + 1);
        }
        props.p[kOfxImagePropData] = { (void*)&data[0] };
        props.i[kOfxImagePropRowBytes] = { (int)(kW * sizeof(float)) };
        props.d[kOfxImagePropPixelAspectRatio] = { 16. / 15. };
        props.s[kOfxImageEffectPropComponents] = { kOfxImageComponentAlpha };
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

// The exact source pixel of output pixel (x, y), as numerators over denominators: sx = nx / dx, sy = ny / dy
typedef void (*ExactFn)(int x, int y, long long* nx, long long* dx, long long* ny, long long* dy);

// the integer rotation: canonical source (64 - Y, X) of the output (X, Y); at PAR p = 16/15, in pixels
// ((64 - (y + 1/2)) / p, p (x + 1/2))
void
exactInteger(int x,
             int y,
             long long* nx,
             long long* dx,
             long long* ny,
             long long* dy)
{
    *nx = 15LL * (127 - 2 * y); *dx = 32; // (64 - y - 1/2) * 15/16
    *ny = 8LL * (2 * x + 1); *dy = 15; // (x + 1/2) * 16/15
}

// the Transform plug-in's 90-degree rotation about a centre (cx, cy), inverted: canonical source
// (Y + cx - cy, cx + cy - X)
// - about (32, 32): in pixels ((y + 1/2) / p, 64 - p (x + 1/2));
// - about the centre of a 32x32 format, (16 p, 16) (openfx-misc#492): in pixels
//   (1 + (y + 1/2) / p, 16 + 16 p - p (x + 1/2)), here (1 + 15 (2y + 1) / 32, (496 - 8 (2x + 1)) / 15)
void
exactCentre32(int x,
              int y,
              long long* nx,
              long long* dx,
              long long* ny,
              long long* dy)
{
    *nx = 15LL * (2 * y + 1); *dx = 32; // (y + 1/2) * 15/16
    *ny = 64LL * 15 - 8LL * (2 * x + 1); *dy = 15; // 64 - (x + 1/2) * 16/15
}

void
exactFormatCentre(int x,
                  int y,
                  long long* nx,
                  long long* dx,
                  long long* ny,
                  long long* dy)
{
    *nx = 32LL + 15LL * (2 * y + 1); *dx = 32;
    *ny = 496LL - 8LL * (2 * x + 1); *dy = 15;
}

template <OFX::FilterEnum filter>
void
testRotation(const Source& src,
             const OFX::Matrix3x3& canonical,
             ExactFn exact,
             const char* what)
{
    const double par = 16. / 15.;
    const OFX::Matrix3x3 H = OFX::ofxsMatCanonicalToPixel(par, 1., 1., false) * canonical * OFX::ofxsMatPixelToCanonical(par, 1., 1., false);
    const OfxRectI bounds = {0, 0, kW, kH};
    int ties = 0;
    for (int y = 0; y < 60; ++y) {
        for (int x = 0; x < 59; ++x) {
            long long nx, dx, ny, dy;
            exact(x, y, &nx, &dx, &ny, &dy);
            const long long ex = floorDiv(nx, dx);
            const long long ey = floorDiv(ny, dy);
            ties += (ny % dy == 0);
            double fx, fy, J[4];
            float pix = -1.f;
            if ( !OFX::ofxsFilterTransformPixel(H, x, y, bounds, true, &fx, &fy, J) ) {
                check(false, what, x);
                continue;
            }
            OFX::ofxsFilterInterpolate2D<float, 1, filter, false>(fx, fy, src.image.get(), true, &pix);
            const float expected = (0 <= ex && ex < kW && 0 <= ey && ey < kH) ? (float)(ey * kW + ex + 1) : 0.f;
            if (pix != expected) {
                std::printf( "  (%d, %d): source (%.17g, %.17g), pixel (%d, %d), expected (%lld, %lld)\n", x, y, fx, fy,
                             (int)( (long long)pix - 1 ) % kW, (int)( (long long)pix - 1 ) / kW, ex, ey );
            }
            check(pix == expected, what, y * 100 + x);
        }
    }
    check(ties > 0, "the rotation has ties", ties);
}
} // namespace

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;

    using OFX::ofxsNearestPixel;
    struct
    {
        double v;
        int pixel;
    } const cases[] = {
        { 24., 24 }, { 24. - 4e-15, 24 }, { 24. + 4e-15, 24 }, { 23.999999999999996, 24 }, { 24. - 5e-10, 24 },
        { 24. + 5e-10, 24 }, { 24. - 2e-9, 23 }, { 24. + 2e-9, 24 }, { 23.5, 23 }, { 24.5, 24 }, { 0., 0 },
        { -0., 0 }, { -1e-12, 0 }, { 1e-12, 0 }, { -0.5, -1 }, { -1. - 1e-12, -1 }, { -1. + 1e-12, -1 },
        { -1. - 2e-9, -2 }, { 1e6 - 1e-10, 1000000 }, { 1e6 + 0.5, 1000000 },
    };
    for (const auto& c : cases) {
        check(ofxsNearestPixel(c.v) == c.pixel, "ofxsNearestPixel", c.v);
    }
    for (const double v : { (double)NAN, HUGE_VAL, -HUGE_VAL, 1e300, -1e300 }) {
        check(ofxsNearestPixel(v) == OFX::ofxsFloorToPixel(v), "ofxsNearestPixel is ofxsFloorToPixel's for NaN and infinities", v);
    }

    Source src;
    const OFX::Matrix3x3 integer(0., -1., 64., 1., 0., 0., 0., 0., 1.); // (X, Y) -> (64 - Y, X)
    const OFX::Matrix3x3 centre32 = OFX::ofxsMatInverseTransformCanonical(0., 0., 1., 1., 0., 0., false, OFXS_PI / 2, 32., 32.);
    // the centre of a 32x32 format at PAR 16/15, as the Transform plug-in's default (openfx-misc#492)
    const OFX::Matrix3x3 formatCentre = OFX::ofxsMatInverseTransformCanonical(0., 0., 1., 1., 0., 0., false, OFXS_PI / 2, 16. * (16. / 15.), 16.);
    testRotation<OFX::eFilterImpulse>(src, integer, exactInteger, "Impulse, integer rotation at PAR 16/15");
    testRotation<OFX::eFilterBox>(src, integer, exactInteger, "Box, integer rotation at PAR 16/15");
    testRotation<OFX::eFilterImpulse>(src, centre32, exactCentre32, "Impulse, Transform's rotation about (32, 32) at PAR 16/15");
    testRotation<OFX::eFilterBox>(src, centre32, exactCentre32, "Box, Transform's rotation about (32, 32) at PAR 16/15");
    testRotation<OFX::eFilterImpulse>(src, formatCentre, exactFormatCentre, "Impulse, Transform's rotation about the format centre at PAR 16/15");
    testRotation<OFX::eFilterBox>(src, formatCentre, exactFormatCentre, "Box, Transform's rotation about the format centre at PAR 16/15");

    std::printf("filter ties: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
