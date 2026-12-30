// functional_coords_par: Coords::parOrOne() and Coords::formatToCanonical() (ofxsCoords.h), the helpers that
// about a dozen openfx-misc plug-ins repeat (Crop's validPar, AdjustRoD's getSourcePAR, Card3D, CornerPin,
// Shadertoy, Reformat, LayerContactSheet...), and toPixelEnclosing's PAR fallback, which now uses parOrOne.
//
// What it checks:
// - parOrOne returns a PAR > 0 unchanged (+inf too, as the plug-ins' copies), and 1 for 0, -0, a negative PAR
//   and NaN;
// - formatToCanonical gives what the plug-ins compute (toCanonical at render scale 1: x times the PAR, y
//   unchanged), bit for bit where that divides back to the format's x edges, and at most 2 units in the last place
//   inside it where it doesn't; (0, 0, 0, 0) for an empty format, and uses 1 for a PAR that is not > 0;
// - the round trip: for every width 1 to 8192 and the PARs 1.33, 16/11, 16/15, 2, 0.5, 4/3 and 1.85, the formats
//   (0, 0, w, 1), (-w, 0, w, 1) and (37, 0, 37 + w, 1) in canonical coordinates give the format back through
//   toPixelEnclosing at render scale 1 (floor and ceil of x / PAR, as a host that divides by the PAR computes a
//   RoD's pixels), where x times the PAR alone gives one pixel more for some widths at 1.33, 16/11, 16/15 and 1.85
//   (1920 at PAR 1.33, 480 and 1920 at 16/11), which is checked too, so that the sweep keeps reaching the defect;
// - toPixelEnclosing with a NaN PAR gives the rect of PAR 1 (before, the NaN reached the int conversions).
// Why: the copies must be replaceable by the helpers without changing any output beyond an ulp, a format must
// stay its size in pixels (a generator's Extent Format with a custom PAR was one pixel wider), and a PAR from a
// buggy host or a param must not give NaN coordinates.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>

#include "SxCheck.h"

#include "ofxsCoords.h"

namespace {

using SxCheck::check;
using SxCheck::sameBits;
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
            // bit for bit where x times the PAR divides back to the edge; else inside it by at most 2 ulp
            const OfxRectD r = formatToCanonical(f, par);
            const auto edge = [par](double got, double plain, int x, bool right) {
                const bool exact = right ? !(plain / par > x) : !(plain / par < x);
                if (exact) {
                    return sameBits(got, plain);
                }
                const double in2 = std::nextafter(std::nextafter(plain, right ? -HUGE_VAL : HUGE_VAL), right ? -HUGE_VAL : HUGE_VAL);

                return right ? (got < plain && got >= in2) : (got > plain && got <= in2);
            };
            check(edge(r.x1, expected.x1, f.x1, false) && edge(r.x2, expected.x2, f.x2, true) && sameBits(r.y1, expected.y1) &&
                  sameBits(r.y2, expected.y2), "formatToCanonical is the plug-ins' toCanonical, within 2 ulp inside");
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

    // the round trip of every width at the PARs whose x times the PAR may divide back above the edge
    {
        const OfxPointD rs1 = {1., 1.};
        // (whether x times the PAR alone fails some widths)
        const std::pair<double, bool> pars[] = { { 1.33, true }, { 16. / 11., true }, { 16. / 15., true }, { 2., false },
                                                 { 0.5, false }, { 4. / 3., false }, { 1.85, true } };
        for (const auto& pd : pars) {
            const double par = pd.first;
            int wrong = 0, plainWrong = 0, firstWrong = 0;
            for (int w = 1; w <= 8192; ++w) {
                for (const int x1 : { 0, -w, 37 }) {
                    const OfxRectI f = {x1, 0, (x1 == 37) ? 37 + w : w, 1};
                    OfxRectI back;
                    OFX::Coords::toPixelEnclosing(formatToCanonical(f, par), rs1, par, &back);
                    if ( (back.x1 != f.x1) || (back.x2 != f.x2) || (back.y1 != f.y1) || (back.y2 != f.y2) ) {
                        if (wrong++ == 0) {
                            firstWrong = w;
                        }
                    }
                    // (x times the PAR alone, to show that the sweep reaches the defect)
                    OfxRectD plain;
                    OFX::Coords::toCanonical(f, rs1, par, &plain);
                    OFX::Coords::toPixelEnclosing(plain, rs1, par, &back);
                    plainWrong += (back.x1 != f.x1) || (back.x2 != f.x2);
                }
            }
            char what[160];
            std::snprintf(what, sizeof(what), "formatToCanonical round trip at PAR %.17g: %d of 24576 formats wrong (first width %d)",
                          par, wrong, firstWrong);
            check(wrong == 0, what);
            std::snprintf(what, sizeof(what), "x times the PAR alone at PAR %.17g: %d of 24576 formats a pixel more or less (%s)",
                          par, plainWrong, pd.second ? "some expected" : "none expected");
            check( (plainWrong > 0) == pd.second, what );
            std::printf("%s\n", what);
        }
        const OfxRectI f1920 = {0, 0, 1920, 1080};
        OfxRectI back;
        OFX::Coords::toPixelEnclosing(formatToCanonical(f1920, 1.33), rs1, 1.33, &back);
        check(back.x2 == 1920, "formatToCanonical: 1920 at PAR 1.33 stays 1920 pixels wide");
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

    return SxCheck::summary("coords PAR");
}
