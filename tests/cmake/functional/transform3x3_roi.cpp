// functional_transform3x3_roi: the source RoI that Transform3x3Plugin's RoI action asks for with
// Prefilter Downscaling (#288), run through the real getRegionsOfInterest of a minimal subclass with
// a fixed inverse transform, on the fake host of common/MockHost.h.
//
// What it checks: the margin that Prefilter Downscaling adds to the source RoI (the RoI with Prefilter
// on minus the RoI with it off, on each side) is the one of getPrefilterRoIExpansion's rule, computed
// here independently from the canonical inverse transform:
// - the canonical-to-pixel step: the inverse transform and the output RoI in the pixel coordinates of
//   the render (render scale, source and output PAR, and a field line being 2 canonical rows), the
//   output pixels that cover the RoI, and the margin in source pixels back to canonical coordinates;
//   the field is not known in the RoI action, so the margin is the larger of the unfielded and the
//   fielded render's (counted: the fielded render decides some margins in x and y, the unfielded
//   one some in y; in x the fielded widths are never smaller, a field line being twice as high);
// - the exact prefilter: R (w - 1) source pixels beyond the filter's radius R, w the prefilter width;
// - Fast Prefiltering (#280): the grid's reach (ofxsFilterPrefilterGridReach) instead, for a transform
//   that is not separable and is scaled down in area by at least the filter's minimum area (the
//   bicubic and sinc-based filters are gated by ofxsFilterPrefilterGridMinArea, Bilinear and Cubic
//   never use the grid), within the grid's width tolerance;
// - the canTransform rule (#282, #280): on a host that can attach a transform to the source image
//   (kFnOfxImageEffectCanTransform) and with no mask, the grid's reach for every transform whenever the
//   grid can be used (Fast Prefiltering on, a gated filter), and half a source pixel more on each side
//   in every case; masked effects, and hosts without canTransform, keep the rule above;
// - Prefilter off, or a filter without a kernel (Impulse), adds nothing, whatever canTransform.
// The cases vary the render scale, both PARs, canTransform, the mask, Fast Prefiltering, the filter
// (ungated Cubic, gated Keys and Lanczos6), scale-only, 90-degree, rotated and projective transforms,
// scaled down above and below the gates; a few cases have their margins written out by hand.
//
// Why: functional_prefilter_roi checks the bound of the widths on output pixel rectangles and the
// reach of the grid, but not this step from the RoI action's canonical rectangle, which only copies
// of the rule outside the repository checked. A wrong conversion asks the host for too small a
// source region, and tiles or cropped renders then read source pixels the host didn't render.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "MockHost.h"

#include "ofxsFilter.h"
#include "ofxsMaskMix.h"
#include "ofxsTransform3x3.h"

namespace {

int gChecks = 0;
int gFailures = 0;

typedef std::vector<double> V;

// a Transform3x3 plug-in whose inverse transform (canonical, output to source) is set by the test
class TestTransform
    : public OFX::Transform3x3Plugin
{
public:
    TestTransform(OfxImageEffectHandle handle,
                  bool masked)
        : OFX::Transform3x3Plugin(handle, masked, eTransform3x3ParamsTypeNone)
    {
    }

    OFX::Matrix3x3 inverse;

private:
    bool getInverseTransformCanonical(double /*time*/,
                                      int /*view*/,
                                      double /*amount*/,
                                      bool invert,
                                      OFX::Matrix3x3* invtransform) const OVERRIDE
    {
        if (invert) {
            return false; // (never inverted here)
        }
        *invtransform = inverse;

        return true;
    }
};

// the RoI that the action sets on the source clip
struct RoISetter
    : public OFX::RegionOfInterestSetter
{
    bool set = false;
    OfxRectD roi = { 0., 0., 0., 0. };

    void setRegionOfInterest(const OFX::Clip& clip,
                             const OfxRectD& r) OVERRIDE
    {
        if (clip.name() == kOfxImageEffectSimpleSourceClipName) {
            set = true;
            roi = r;
        }
    }
};

// the fake host's effect instance, with the params and clips Transform3x3Plugin fetches
struct Instance
{
    SxMock::Effect mock;
    std::unique_ptr<TestTransform> plugin;

    explicit Instance(bool masked)
        : mock(NULL)
    {
        mock.addClip(kOfxImageEffectOutputClipName);
        mock.addClip(kOfxImageEffectSimpleSourceClipName);
        if (masked) {
            // not connected, and Mix 1: the RoI is not widened to the output's for masking
            mock.addClip("Mask").i[kOfxImageClipPropConnected] = { 0 };
            mock.addParam(kParamMix, kOfxParamTypeDouble, V{1.});
            mock.addParam(kParamMaskInvert, kOfxParamTypeBoolean, V{0.});
        }
        mock.addParam(kParamFilterPrefilter, kOfxParamTypeBoolean, V{1.});
        mock.addParam(kParamFilterPrefilterFast, kOfxParamTypeBoolean, V{1.});
        mock.addParam(kParamTransform3x3Invert, kOfxParamTypeBoolean, V{0.});
        mock.addParam(kParamFilterType, kOfxParamTypeChoice, V{(double)OFX::eFilterCubic});
        mock.addParam(kParamFilterClamp, kOfxParamTypeBoolean, V{0.});
        // Black Outside on: the RoI is not moved to the source RoD's edge (which the fake host doesn't have)
        mock.addParam(kParamFilterBlackOutside, kOfxParamTypeBoolean, V{1.});
        plugin.reset( new TestTransform(mock.handle(), masked) );
    }

    void setBool(const char* name,
                 bool v) { mock.params.params[name]->value[0] = v ? 1. : 0.; }
};

struct Case
{
    std::string id;
    OFX::Matrix3x3 H; // canonical inverse transform
    OfxPointD rs; // render scale
    double srcPar;
    double dstPar;
    OFX::FilterEnum filter;
    bool fast;
    bool canTransform;
    bool masked;
    OfxRectD roi; // the output RoI, canonical
};

// the RoI action's source RoI
OfxRectD
actionRoI(Instance& in,
          const Case& c,
          bool prefilter)
{
    OFX::getImageEffectHostDescription()->canTransform = c.canTransform;
    in.mock.clips[kOfxImageEffectSimpleSourceClipName]->d[kOfxImagePropPixelAspectRatio] = { c.srcPar };
    in.mock.clips[kOfxImageEffectOutputClipName]->d[kOfxImagePropPixelAspectRatio] = { c.dstPar };
    in.mock.params.params[kParamFilterType]->value[0] = (double)c.filter;
    in.setBool(kParamFilterPrefilter, prefilter);
    in.setBool(kParamFilterPrefilterFast, c.fast);
    in.plugin->inverse = c.H;
    OFX::RegionsOfInterestArguments args;
    args.time = 0.;
    args.renderScale = c.rs;
    args.regionOfInterest = c.roi;
#ifdef OFX_EXTENSIONS_NUKE
    args.view = 0;
#endif
    args.isThumbnailRender = false;
    RoISetter setter;
    in.plugin->getRegionsOfInterest(args, setter);
    ++gChecks;
    if (!setter.set) {
        ++gFailures;
        std::printf("FAIL %s: no source RoI\n", c.id.c_str());
    }

    return setter.roi;
}

// which render (0 unfielded, 1 fielded) decided the margin in x and in y, for the counts
int gFieldDecides[2][2] = { { 0, 0 }, { 0, 0 } };
// the renders that use the grid's reach: by the area gate, and only by the canTransform rule
int gGridByGate = 0;
int gGridByHost = 0;

// The expected margin (canonical, each side), from the spec of getPrefilterRoIExpansion (see its
// comment in ofxsTransform3x3.cpp). The pixel coordinates are written out here, not taken from
// ofxsMatCanonicalToPixel: x_pixel = x * rs.x / PAR, y_pixel = y * rs.y, times 0.5 for a field. The
// widths are ofxsFilterPrefilterWidthsBound's, which functional_prefilter_roi checks.
OfxPointD
expectedMargin(const Case& c)
{
    const OfxPointD none = { 0., 0. };
    const int R = OFX::ofxsFilterRadius(c.filter);
    if (R == 0) {
        return none;
    }
    const double gate = OFX::ofxsFilterPrefilterGridMinArea(c.filter); // HUGE_VAL: never the grid
    const bool gridUsable = c.fast && (gate < HUGE_VAL);
    const bool hostTransform = c.canTransform && !c.masked;
    const double shrink = 1. - OFX::kOfxsFilterPrefilterGridWidthTolerance;
    double m[2][2]; // [field][axis]
    for (int f = 0; f < 2; ++f) {
        const double ky = c.rs.y * (f ? 0.5 : 1.);
        const double kxs = c.rs.x / c.srcPar;
        const double kxd = c.rs.x / c.dstPar;
        // output pixel to source pixel: diag(kxs, ky) H diag(1 / kxd, 1 / ky)
        const OFX::Matrix3x3& H = c.H;
        const OFX::Matrix3x3 Hp(kxs * H(0, 0) / kxd, kxs * H(0, 1) / ky, kxs * H(0, 2),
                                ky * H(1, 0) / kxd, H(1, 1), ky * H(1, 2),
                                H(2, 0) / kxd, H(2, 1) / ky, H(2, 2));
        // the output pixels whose centres are in the RoI
        const OfxRectD px = { std::floor(c.roi.x1 * kxd), std::floor(c.roi.y1 * ky), std::ceil(c.roi.x2 * kxd), std::ceil(c.roi.y2 * ky) };
        const OfxPointD w = OFX::ofxsFilterPrefilterWidthsBound(Hp, px);
        const bool separable = (Hp(2, 0) == 0. && Hp(2, 1) == 0.) &&
                               ( (Hp(0, 1) == 0. && Hp(1, 0) == 0.) || (Hp(0, 0) == 0. && Hp(1, 1) == 0.) );
        const bool gated = !separable && (w.x * w.y >= gate * shrink * shrink);
        const bool grid = gridUsable && (hostTransform || gated);
        gGridByGate += (gridUsable && gated);
        gGridByHost += (grid && !gated);
        // source pixels beyond R
        double ex = grid ? (R + 1) * w.x / shrink - R : R * (w.x - 1.);
        double ey = grid ? (R + 1) * w.y / shrink - R : R * (w.y - 1.);
        if (hostTransform) {
            ex += 0.5;
            ey += 0.5;
        }
        m[f][0] = ex * c.srcPar / c.rs.x;
        m[f][1] = ey * (f ? 2. : 1.) / c.rs.y;
    }
    for (int a = 0; a < 2; ++a) {
        if (m[0][a] != m[1][a]) {
            ++gFieldDecides[ (m[1][a] > m[0][a]) ? 1 : 0 ][a];
        }
    }
    const OfxPointD e = { (std::max)(m[0][0], m[1][0]), (std::max)(m[0][1], m[1][1]) };

    return e;
}

bool
near(double a,
     double b)
{
    return std::abs(a - b) <= 1e-9 * (1. + std::abs(b));
}

// run the case: the margin of Prefilter Downscaling on each side, against expected (if given, else
// expectedMargin); the RoI with Prefilter off doesn't depend on canTransform or Fast Prefiltering
void
runCase(Instance& in,
        const Case& c,
        const OfxPointD* expected = NULL)
{
    const OfxRectD off = actionRoI(in, c, false);
    const OfxRectD on = actionRoI(in, c, true);
    Case plain = c;
    plain.canTransform = false;
    plain.fast = false;
    const OfxRectD offPlain = actionRoI(in, plain, false);
    ++gChecks;
    if ( (off.x1 != offPlain.x1) || (off.y1 != offPlain.y1) || (off.x2 != offPlain.x2) || (off.y2 != offPlain.y2) ) {
        ++gFailures;
        std::printf("FAIL %s: with Prefilter off, the RoI depends on canTransform or Fast Prefiltering\n", c.id.c_str());
    }
    const OfxPointD e = expected ? *expected : expectedMargin(c);
    const double got[4] = { off.x1 - on.x1, off.y1 - on.y1, on.x2 - off.x2, on.y2 - off.y2 };
    const double want[4] = { e.x, e.y, e.x, e.y };
    bool ok = true;
    for (int k = 0; k < 4; ++k) {
        ok = ok && near(got[k], want[k]);
    }
    ++gChecks;
    if (!ok) {
        ++gFailures;
        if (gFailures < 20) {
            std::printf("FAIL %s: margins (x1 %.17g, y1 %.17g, x2 %.17g, y2 %.17g), expected (%.17g, %.17g)\n",
                        c.id.c_str(), got[0], got[1], got[2], got[3], e.x, e.y);
        }
    }
}

const double kPi = 3.14159265358979323846;

// s R(angle), translated, with the perspective terms p (canonical)
OFX::Matrix3x3
rotation(double s,
         double degrees,
         double px = 0.,
         double py = 0.)
{
    const double a = degrees * kPi / 180.;

    return OFX::Matrix3x3(s * std::cos(a), -s * std::sin(a), 31., s * std::sin(a), s * std::cos(a), -17., px, py, 1.);
}

// the margins written out by hand: Cubic (R = 1) and Keys (R = 2), the inverse transform a scale by 4
// (a scale-down by 4: separable), render scale 1/2, source PAR 2, output PAR 1. In source pixels the
// widths are 4 / 2 = 2 in x and 4 in y (a field line in both images: the same in the fielded render);
// a source pixel is PAR / rs.x = 4 canonical units wide, and 1 / rs.y = 2 (unfielded) or 4 (fielded,
// which decides) high.
void
testByHand()
{
    Instance in(false);
    Case c;
    c.H = OFX::Matrix3x3(4., 0., 10., 0., 4., -6., 0., 0., 1.);
    c.rs.x = c.rs.y = 0.5;
    c.srcPar = 2.;
    c.dstPar = 1.;
    c.masked = false;
    c.roi = { -40.5, 12.25, 300., 211.75 };
    struct
    {
        const char* id;
        OFX::FilterEnum filter;
        bool fast;
        bool canTransform;
        OfxPointD e;
    } const cases[] = {
        // the exact prefilter: R (w - 1)
        { "hand/cubic", OFX::eFilterCubic, true, false, { 1. * 4, 3. * 4 } },
        // canTransform: and half a source pixel
        { "hand/cubic/canTransform", OFX::eFilterCubic, true, true, { 1.5 * 4, 3.5 * 4 } },
        // Keys, separable: not the grid without canTransform, even with Fast Prefiltering
        { "hand/keys/fast", OFX::eFilterKeys, true, false, { 2. * 4, 6. * 4 } },
        // canTransform and Fast Prefiltering: the grid's reach (R + 1) w / 0.95 - R, and half a pixel
        { "hand/keys/fast/canTransform", OFX::eFilterKeys, true, true, { (3. * 2 / 0.95 - 2 + 0.5) * 4, (3. * 4 / 0.95 - 2 + 0.5) * 4 } },
        // canTransform without Fast Prefiltering: the exact prefilter, and half a pixel
        { "hand/keys/canTransform", OFX::eFilterKeys, false, true, { 2.5 * 4, 6.5 * 4 } },
    };
    for (const auto& h : cases) {
        c.id = h.id;
        c.filter = h.filter;
        c.fast = h.fast;
        c.canTransform = h.canTransform;
        runCase(in, c, &h.e);
    }
}

void
testGrid()
{
    std::unique_ptr<Instance> instances[2] = { std::unique_ptr<Instance>( new Instance(false) ), std::unique_ptr<Instance>( new Instance(true) ) };
    struct
    {
        const char* id;
        OFX::Matrix3x3 H;
    } const transforms[] = {
        { "scale3", OFX::Matrix3x3(3., 0., 10., 0., 2.5, -5., 0., 0., 1.) }, // separable
        { "rot90-scale5", OFX::Matrix3x3(0., -5., 20., 5., 0., 3., 0., 0., 1.) }, // separable (axes swapped)
        { "rot30-scale6", rotation(6., 30.) }, // area 36: above both gates
        { "rot50-scale3.9", rotation(3.9, 50.) }, // area 15.2: above the bicubic gate 16 within the tolerance
        { "rot20-scale2.5", rotation(2.5, 20.) }, // area 6.25: above the sinc gate 4 only
        { "rot70-scale1.3", rotation(1.3, 70.) }, // below both gates
        { "rot10-scale0.5", rotation(0.5, 10.) }, // scaled up: widths 1
        { "projective", rotation(3., 40., 4e-4, -3e-4) },
    };
    const OfxPointD scales[] = { { 1., 1. }, { 0.5, 0.5 }, { 0.3, 0.6 } };
    const double pars[][2] = { { 1., 1. }, { 2., 1. }, { 0.9, 1.5 } }; // source, output
    const OFX::FilterEnum filters[] = { OFX::eFilterCubic, OFX::eFilterKeys, OFX::eFilterLanczos6, OFX::eFilterImpulse };
    const OfxRectD rois[] = { { -37.3, 12.6, 410.2, 300.9 }, { 900.5, -620.25, 1010., -480. } };
    int n = 0;
    for (const auto& t : transforms) {
        for (const OfxPointD& rs : scales) {
            for (const auto& par : pars) {
                for (OFX::FilterEnum filter : filters) {
                    for (int flags = 0; flags < 8; ++flags) {
                        Case c;
                        c.H = t.H;
                        c.rs = rs;
                        c.srcPar = par[0];
                        c.dstPar = par[1];
                        c.filter = filter;
                        c.fast = (flags & 1) != 0;
                        c.canTransform = (flags & 2) != 0;
                        c.masked = (flags & 4) != 0;
                        c.roi = rois[n++ % 2];
                        char id[256];
                        std::snprintf(id, sizeof(id), "%s/rs(%g,%g)/par(%g,%g)/filter %d/fast %d/canTransform %d/masked %d",
                                      t.id, rs.x, rs.y, par[0], par[1], (int)filter, (int)c.fast, (int)c.canTransform, (int)c.masked);
                        c.id = id;
                        runCase(*instances[c.masked ? 1 : 0], c);
                    }
                }
            }
        }
    }
    // not vacuous: the fielded render decides some margins in x and in y, the unfielded one some in y
    // (in x, the fielded widths are never smaller: the field halves y, which doubles d(x_src)/d(y_dst))
    ++gChecks;
    if ( !(gFieldDecides[1][0] > 0 && gFieldDecides[1][1] > 0 && gFieldDecides[0][1] > 0) ) {
        ++gFailures;
        std::printf("FAIL grid: the fielded render never decides a margin, or the unfielded one never in y\n");
    }
    // and both reasons for the grid's reach occur
    ++gChecks;
    if ( !(gGridByGate > 0 && gGridByHost > 0) ) {
        ++gFailures;
        std::printf("FAIL grid: no render uses the grid's reach by the area gate, or only by the canTransform rule\n");
    }
    std::printf("roi action: %d cases; the fielded render decides x in %d, y in %d; the unfielded x in %d, y in %d; "
                "renders with the grid's reach: %d by the area gate, %d only by canTransform\n",
                n, gFieldDecides[1][0], gFieldDecides[1][1], gFieldDecides[0][0], gFieldDecides[0][1], gGridByGate, gGridByHost);
}
} // namespace

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    testByHand();
    testGrid();
    std::printf("transform3x3 roi: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
