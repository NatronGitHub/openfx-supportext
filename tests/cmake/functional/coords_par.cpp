// functional_coords_par: Coords::parOrOne() and Coords::formatToCanonical() (ofxsCoords.h), the helpers that
// about a dozen openfx-misc plug-ins repeat (Crop's validPar, AdjustRoD's getSourcePAR, Card3D, CornerPin,
// Shadertoy, Reformat, LayerContactSheet...), and toPixelEnclosing's PAR fallback, which now uses parOrOne.
//
// What it checks:
// - parOrOne returns a PAR > 0 unchanged (+inf too, as the plug-ins' copies), and 1 for 0, -0, a negative PAR
//   and NaN;
// - formatToCanonical gives, bit for bit, what the plug-ins compute (toCanonical at render scale 1: x times
//   the PAR, y unchanged), (0, 0, 0, 0) for an empty format, and uses 1 for a PAR that is not > 0;
// - toPixelEnclosing with a NaN PAR gives the rect of PAR 1 (before, the NaN reached the int conversions).
// Why: the copies must be replaceable by the helpers without changing any output, and a PAR from a buggy
// host or a param must not give NaN coordinates.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <cmath>
#include <cstdio>
#include <cstring>

#include "ofxsCoords.h"

namespace {

int gChecks = 0;
int gFailures = 0;

void
check(bool ok,
      const char* what)
{
    ++gChecks;
    if (!ok) {
        ++gFailures;
        std::printf("FAIL: %s\n", what);
    }
}

bool
sameBits(double a,
         double b)
{
    return std::memcmp( &a, &b, sizeof(a) ) == 0;
}

bool
sameRect(const OfxRectD& a,
         const OfxRectD& b)
{
    return sameBits(a.x1, b.x1) && sameBits(a.y1, b.y1) && sameBits(a.x2, b.x2) && sameBits(a.y2, b.y2);
}
} // namespace

int
main()
{
    using OFX::Coords::parOrOne;
    using OFX::Coords::formatToCanonical;

    const double par1615 = 16. / 15.;
    check(sameBits(parOrOne(par1615), par1615), "parOrOne(16/15)");
    check(parOrOne(2.) == 2., "parOrOne(2)");
    check(parOrOne(1e-300) == 1e-300, "parOrOne(1e-300)");
    check(parOrOne(HUGE_VAL) == HUGE_VAL, "parOrOne(+inf) is unchanged, as the copies");
    check(parOrOne(0.) == 1., "parOrOne(0)");
    check(parOrOne(-0.) == 1., "parOrOne(-0)");
    check(parOrOne(-2.) == 1., "parOrOne(-2)");
    check(parOrOne(-HUGE_VAL) == 1., "parOrOne(-inf)");
    check(parOrOne(NAN) == 1., "parOrOne(NaN)");

    // the plug-ins' computation: toCanonical at render scale 1 (Card3D, LayerContactSheet, Shadertoy, Reformat)
    const OfxPointD rs1 = {1., 1.};
    const OfxRectI formats[] = { {0, 0, 720, 576}, {0, 0, 1920, 1080}, {-13, -7, 701, 487}, {0, 0, 1, 1} };
    for (const double par : { 1., par1615, 1.0925, 2., 0.9 }) {
        for (const OfxRectI& f : formats) {
            OfxRectD expected;
            OFX::Coords::toCanonical(f, rs1, par, &expected);
            check(sameRect(formatToCanonical(f, par), expected), "formatToCanonical is the plug-ins' toCanonical");
        }
    }
    {
        const OfxRectI f = {0, 0, 720, 576};
        const OfxRectD r = formatToCanonical(f, par1615);
        check(sameBits(r.x2, 720 * par1615) && (r.y2 == 576.) && (r.x1 == 0.) && (r.y1 == 0.), "formatToCanonical: x times the PAR");
        for (const double bad : { 0., -1., (double)NAN }) {
            const OfxRectD b = formatToCanonical(f, bad);
            check( (b.x1 == 0.) && (b.y1 == 0.) && (b.x2 == 720.) && (b.y2 == 576.), "formatToCanonical: PAR 1 for a PAR that is not > 0" );
        }
        const OfxRectI empty = {10, 10, 10, 20};
        const OfxRectD e = formatToCanonical(empty, par1615);
        check( (e.x1 == 0.) && (e.y1 == 0.) && (e.x2 == 0.) && (e.y2 == 0.), "formatToCanonical: empty format" );
    }

    // toPixelEnclosing with a NaN PAR: the rect of PAR 1
    {
        const OfxRectD roi = {-10.25, 3.5, 100.75, 200.};
        const OfxPointD rs = {0.5, 0.5};
        OfxRectI withNaN, withOne;
        OFX::Coords::toPixelEnclosing(roi, rs, NAN, &withNaN);
        OFX::Coords::toPixelEnclosing(roi, rs, 1., &withOne);
        check( (withNaN.x1 == withOne.x1) && (withNaN.y1 == withOne.y1) && (withNaN.x2 == withOne.x2) && (withNaN.y2 == withOne.y2),
               "toPixelEnclosing: a NaN PAR is PAR 1" );
    }

    std::printf("coords PAR: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
