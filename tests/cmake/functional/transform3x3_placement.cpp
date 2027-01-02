// functional_transform3x3_placement: transform3x3Placement() and transform3x3PlacementVarying()
// (ofxsTransform3x3Placement.h, doc/gpu-filters.md Section 9.6), which say where a Transform or CornerPin is worth
// rendering: on the GPU, on the GPU only next to GPU effects, or on the CPU. The timings are an argument, so both
// tables are checked on every platform.
//
// What it checks, for Downscale Filtering None, Supersampling, Exact and Feline ("G", "C" and "P", in that order):
// - common transforms, as the user guide and doc/gpu-filters.md give them;
// - that the placement doesn't depend on the direction of a turn or a flip, nor on a move or the matrix's scale;
// - between two timed scales, the more cautious answer, and beyond the last ones, no GPU alone that no timing shows;
// - a perspective, other filters than Cubic, Impulse (which renders as None), two scales, motion blur;
// - a transform that varies, with and without perspective; a matrix that can't be rendered.
// Why: a wrong answer changes no pixel, only the time, so that no render test sees it.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <cmath>
#include <limits>
#include <string>

#include "SxCheck.h"

#include "ofxsTransform3x3Placement.h"

namespace {
using SxCheck::check;
const OFX::Transform3x3TimingsEnum kMetal = OFX::Transform3x3TimingsEnum::eTransform3x3TimingsMetal;
const OFX::Transform3x3TimingsEnum kNVIDIA = OFX::Transform3x3TimingsEnum::eTransform3x3TimingsNVIDIA;
const OFX::FilterDownscaleEnum kPaths[4] = { OFX::eFilterDownscaleNone, OFX::eFilterDownscaleSupersampling,
                                             OFX::eFilterDownscaleExact, OFX::eFilterDownscaleFeline };

char
letter(OFX::GPUPlacementEnum p)
{
    return (p == OFX::GPUPlacementEnum::eGPUPlacementGPU) ? 'G' : (p == OFX::GPUPlacementEnum::eGPUPlacementOnlyInChain) ? 'C' : 'P';
}

// the inverse transform of a scale, then a rotation (degrees), then a move
OFX::Matrix3x3
inverse(double sx,
        double sy,
        double degrees = 0.,
        double tx = 0.)
{
    OFX::Matrix3x3 H = OFX::ofxsMatInverseTransformCanonical(tx, 0., sx, sy, 0., 0., false, OFX::ofxsToRadians(degrees), 0., 0.);
    OFX::ofxsMatSnapNegligible(&H);

    return H;
}

std::string
placements(const OFX::Matrix3x3& H,
           OFX::Transform3x3TimingsEnum timings,
           bool motionBlur = false,
           OFX::FilterEnum filter = OFX::eFilterCubic)
{
    std::string r;
    for (OFX::FilterDownscaleEnum d : kPaths) {
        r += letter( OFX::transform3x3Placement(H, d, filter, motionBlur, timings) );
    }

    return r;
}

std::string
varying(OFX::Transform3x3TimingsEnum timings,
        bool motionBlur,
        bool perspective,
        OFX::FilterEnum filter = OFX::eFilterCubic)
{
    std::string r;
    for (OFX::FilterDownscaleEnum d : kPaths) {
        r += letter( OFX::transform3x3PlacementVarying(d, filter, motionBlur, perspective, timings) );
    }

    return r;
}

void
expect(const std::string& got,
       const std::string& expected,
       const std::string& what)
{
    check(got == expected, what + ": " + got + ", expected " + expected);
}
} // namespace

int
main()
{
    const struct
    {
        const char* what;
        double sx, sy, degrees;
        bool motionBlur;
        const char* nvidia;
        const char* metal;
    } cases[] = {
        { "a move", 1., 1., 0., false, "CCCC", "CCCC" },
        { "a half turn", 1., 1., 180., false, "CCCC", "CCCC" },
        { "a quarter turn", 1., 1., 90., false, "CCCC", "CCCC" },
        { "a flip", -1., 1., 0., false, "CCCC", "CCCC" },
        { "a rotation", 1., 1., 17., false, "GGGG", "GGGG" },
        { "1.5", 1.5, 1.5, 0., false, "CCCC", "CCCC" },
        { "1.5 rotated", 1.5, 1.5, 17., false, "GGGG", "CCCC" },
        { "4 rotated", 4., 4., 17., false, "GGGG", "CCCC" },
        { "1.2 rotated (between 1 and 1.5)", 1.2, 1.2, 17., false, "GGGG", "CCCC" },
        { "0.9 (between 0.75 and 1)", 0.9, 0.9, 0., false, "CCCC", "CCPP" },
        { "0.9 rotated", 0.9, 0.9, 17., false, "GGGG", "GGCC" },
        { "0.75", 0.75, 0.75, 0., false, "CCCC", "CCPP" },
        { "0.6 (between 0.5 and 0.75)", 0.6, 0.6, 0., false, "CCCC", "CCPP" },
        { "0.5", 0.5, 0.5, 0., false, "CGCC", "CGPP" },
        { "0.5 turned by 90", 0.5, 0.5, 90., false, "CGCC", "CGPP" },
        { "0.5 rotated", 0.5, 0.5, 17., false, "GGGG", "GGCC" },
        { "0.25 rotated", 0.25, 0.25, 17., false, "CGGG", "CGCP" },
        { "0.1", 0.1, 0.1, 0., false, "CGCC", "CCPP" },
        { "0.1 rotated", 0.1, 0.1, 17., false, "CGCC", "CGCP" },
        { "0.05 (between 1/64 and 0.1)", 0.05, 0.05, 0., false, "CGPC", "CPPP" },
        { "1/64", 1. / 64, 1. / 64, 0., false, "CGPC", "CPPP" },
        { "1/100", 0.01, 0.01, 17., false, "CCPC", "CPPP" },
        { "1.2 x 0.8", 1.2, 0.8, 0., false, "CCCC", "CCPP" },
        { "2.09 x 0.24", 2.09, 0.24, 0., false, "CCCC", "CCPP" },
        { "0.75 x 0.5 rotated", 0.75, 0.5, 17., false, "GGGG", "GGCC" },
        { "0.5 x 0.4 rotated", 0.5, 0.4, 17., false, "CGGG", "CGCP" },
        { "1.2 x 0.8 rotated", 1.2, 0.8, 17., false, "GGGG", "CCCC" },
        { "2.09 x 0.24 rotated", 2.09, 0.24, 17., false, "CGCC", "CCCP" },
        { "1.5 x 1.2, nothing scaled down", 1.5, 1.2, 0., false, "CCCC", "CCCC" },
        { "1.5 x 1.2 rotated", 1.5, 1.2, 17., false, "GGGG", "CCCC" },
        { "a move, motion blur", 1., 1., 0., true, "GGGG", "CGGG" },
        { "1.2, motion blur (between 1 and 1.5)", 1.2, 1.2, 0., true, "GGGG", "CCCC" },
        { "1.5 rotated, motion blur", 1.5, 1.5, 17., true, "GGGG", "CCCC" },
        { "0.5 rotated, motion blur", 0.5, 0.5, 17., true, "GGGG", "CCPC" },
        { "0.25, motion blur", 0.25, 0.25, 0., true, "GGGG", "CCPP" },
        { "1/64, motion blur", 1. / 64, 1. / 64, 0., true, "CGPC", "CPPP" },
    };

    for (const auto& c : cases) {
        for (OFX::Transform3x3TimingsEnum t : { kNVIDIA, kMetal }) {
            const std::string what = std::string( (t == kNVIDIA) ? "NVIDIA, " : "Metal, " ) + c.what;
            const std::string expected = (t == kNVIDIA) ? c.nvidia : c.metal;
            expect(placements(inverse(c.sx, c.sy, c.degrees), t, c.motionBlur), expected, what);
            expect(placements(inverse(c.sx, c.sy, -c.degrees, 12.3), t, c.motionBlur), expected, what + ", turned the other way and moved");
            OFX::Matrix3x3 H = inverse(c.sx, c.sy, c.degrees);
            for (double& v : H.m) {
                v *= -3.;
            }
            expect(placements(H, t, c.motionBlur), expected, what + ", the matrix times -3");
            // Impulse renders as None
            expect(placements(inverse(c.sx, c.sy, c.degrees), t, c.motionBlur, OFX::eFilterImpulse), std::string(4, expected[0]), what + ", Impulse");
        }
    }

    // a skew of 0.1 (scales 0.95 and 1.05), alone and after a rotation: on NVIDIA, as the rotation without a skew
    for (double degrees : { 0., 17. }) {
        OFX::Matrix3x3 H = OFX::ofxsMatInverseTransformCanonical(0., 0., 1., 1., 0.1, 0., false, OFX::ofxsToRadians(degrees), 0., 0.);
        expect(placements(H, kNVIDIA), "GGGG", "NVIDIA, a skew");
        expect(placements(H, kMetal), "CCCC", "Metal, a skew (between 1 and 1.5)");
    }

    // perspective, with and without motion blur
    OFX::Matrix3x3 keystone = inverse(1., 1.);
    keystone.m[7] = 1e-4;
    for (bool blur : { false, true }) {
        expect(placements(keystone, kNVIDIA, blur), "GGGG", "NVIDIA, a keystone");
        expect(placements(keystone, kNVIDIA, blur, OFX::eFilterKeys), "GGCG", "NVIDIA, a keystone, Keys");
        expect(placements(keystone, kMetal, blur), "CPPP", "Metal, a keystone");
    }

    // a transform that varies
    expect(varying(kNVIDIA, false, false), "CCCC", "NVIDIA, a shape that varies");
    expect(varying(kNVIDIA, true, false), "GGGG", "NVIDIA, a shape that varies, motion blur");
    expect(varying(kNVIDIA, true, true), "GGGG", "NVIDIA, a perspective that varies, motion blur");
    expect(varying(kNVIDIA, true, true, OFX::eFilterKeys), "GGCG", "NVIDIA, a perspective that varies, motion blur, Keys");
    expect(varying(kMetal, false, false), "CCCC", "Metal, a shape that varies");
    expect(varying(kMetal, true, false), "CCCC", "Metal, a shape that varies, motion blur");
    expect(varying(kMetal, false, true), "CPPP", "Metal, a perspective that varies");

    // matrices that can't be rendered
    OFX::Matrix3x3 bad = inverse(1., 1., 17.);
    bad.m[0] = std::numeric_limits<double>::quiet_NaN();
    expect(placements(bad, kNVIDIA), "CCCC", "a NaN matrix");
    OFX::Matrix3x3 zero;
    for (double& v : zero.m) {
        v = 0.;
    }
    expect(placements(zero, kNVIDIA), "CCCC", "a null matrix");

    return SxCheck::summary("transform3x3 placement");
}
