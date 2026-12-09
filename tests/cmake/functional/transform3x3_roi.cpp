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
// - Rows: the reaches of the table on both axes (ofxsFilterRowsReach) less R, (64 R + 0.5) / round(64 / w) each,
//   with the widths capped at 64 (Exact's and Feline's at 16);
// - Feline (#292): its reach (ofxsFilterPrefilterFelineReach) less R, written out here from its spec:
//   max(R w, w + rho + R + ceil(4 c r)) - R per axis, c = 0.39055, rho the filter's reconstruction (its
//   sigma_recon / c), r = max(sqrt(min(wx, wy)^2 + rho^2), 2 (|w| + rho) / 17);
// - the canTransform rule (#282): on a host that can attach a transform to the source image
//   (kFnOfxImageEffectCanTransform) and with no mask, half a source pixel more on each side; masked
//   effects, and hosts without canTransform, keep the rule above;
// - Prefilter off, or a filter without a kernel (Impulse), adds nothing, whatever canTransform; but Rows' Impulse adds
//   half a source pixel (it reads the nearest pixel on the row's line), plus canTransform's half pixel.
// The cases vary the render scale, both PARs, canTransform, the mask, Exact, Feline and Rows, the filter (Cubic,
// Keys, Lanczos6, Impulse), scale-only, 90-degree, rotated and projective transforms, scaled down or not;
// a few cases have their margins written out by hand.
//
// Why: functional_prefilter_roi checks the bound of the widths on output pixel rectangles, but not this step from the RoI action's canonical rectangle, which only copies
// of the rule outside the repository checked. A wrong conversion asks the host for too small a
// source region, and tiles or cropped renders then read source pixels the host didn't render.
//
// The render check (#306): a Filter value outside FilterEnum (a corrupt project, a buggy host) makes
// Transform3x3Plugin::render fail with a persistent error message, instead of leaving the output unwritten. So do
// a Downscale Filtering value outside its options (#312) and, with motion blur, a Shutter Offset value outside its
// options (#327); a Shutter Offset that isn't used doesn't.
//
// Extend Edges (openfx-misc#534, testExtendEdges): the opt-in checkbox of Transform3x3DescribeInContextEnd extends the
// RoD to the source RoD with Black Outside off, and a plug-in without it keeps its RoD (see testExtendEdges).
//
// The edge handling of folded transforms (openfx-supportext#350, testGetTransformEdges and testTransformEdges): what
// getTransform gives and reports for each edge setting, and the render of a source image that carries a folded edge
// value, on hosts with and without the flag, also against the chain rendered node by node.
//
// The draft getTransform of directional blur (openfx-supportext#364, testGetTransformDirBlur and testFoldDirBlur): the
// matrix of the render at the Amount, and the identity at Amount 0, with the edge handling reported, and the fold of a
// directional blur and a rotation against the chain rendered node by node.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include <string>
#include <type_traits>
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
                  bool masked,
                  Transform3x3ParamsTypeEnum paramsType = eTransform3x3ParamsTypeNone)
        : OFX::Transform3x3Plugin(handle, masked, paramsType)
    {
    }

    OFX::Matrix3x3 inverse;
    double velocity = 0.; // the inverse transform's translation in x per frame (0: not animated)
    bool identity = false; // what isIdentity(time) says

    bool isIdentity(double /*time*/) OVERRIDE { return identity; }

    // setExactRoDMargins(true), for the RoD check of an unknown filter
    void exactRoDMargins() { setExactRoDMargins(true); }

    // the DirBlur params, which the plug-in fetches (as DirBlur does), and the transform of the amount (scaledByAmount)
    void fetchDirBlur()
    {
        _dirBlurAmount = fetchDoubleParam(kParamTransform3x3DirBlurAmount);
        _dirBlurCentered = fetchBooleanParam(kParamTransform3x3DirBlurCentered);
        _dirBlurFading = fetchDoubleParam(kParamTransform3x3DirBlurFading);
        scaledByAmount = true;
    }

    // the render's inverse transforms (pixel coordinates), at render scale 1 and PAR 1
    std::vector<OFX::Matrix3x3> renderInverseTransforms() const
    {
        const OfxPointD rs = { 1., 1. };

        return getRenderInverseTransforms(0., 0, rs, false, 1., 1.).invtransform;
    }

private:
    // the inverse transform's translation is multiplied by the amount, plus 1 in x that the amount doesn't scale, so
    // that the transform is not the identity at amount 0 (fetchDirBlur)
    bool scaledByAmount = false;

    bool getInverseTransformCanonical(double time,
                                      int /*view*/,
                                      double amount,
                                      bool invert,
                                      OFX::Matrix3x3* invtransform) const OVERRIDE
    {
        OFX::Matrix3x3 H = inverse;
        if (scaledByAmount) {
            H.m[2] = H.m[2] * amount + 1.;
            H.m[5] *= amount;
        }
        H.m[2] += velocity * time;
        if (invert) {
            // the forward transform, which the RoD action asks for
            return H.inverse(invtransform);
        }
        *invtransform = H;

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

    // motionBlur: the plug-in has the motion blur params (a shutter of 0.5 and Motion Blur 1, at the Shutter Offset
    // shutterOffset); extendEdges: the value of the opt-in Extend Edges param (-1: the plug-in has none)
    explicit Instance(bool masked,
                      bool motionBlur = false,
                      int shutterOffset = 0,
                      int extendEdges = -1)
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
        mock.addParam(kParamFilterDownscale, kOfxParamTypeChoice, V{(double)OFX::eFilterDownscaleFeline});
        mock.addParam(kParamTransform3x3Invert, kOfxParamTypeBoolean, V{0.});
        // the render asserts Motion Blur with Invert. 0 changes no RoI case: they have no shutter or
        // directional blur, so the RoI doesn't depend on the blur quality (1 without the param)
        mock.addParam(kParamTransform3x3MotionBlur, kOfxParamTypeDouble, V{0.});
        mock.addParam(kParamFilterType, kOfxParamTypeChoice, V{(double)OFX::eFilterCubic});
        mock.addParam(kParamFilterClamp, kOfxParamTypeBoolean, V{0.});
        // Black Outside on: the RoI is not moved to the source RoD's edge (which the fake host doesn't have)
        mock.addParam(kParamFilterBlackOutside, kOfxParamTypeBoolean, V{1.});
        if (extendEdges >= 0) {
            mock.addParam(kParamTransform3x3ExtendEdges, kOfxParamTypeBoolean, V{(double)extendEdges});
        }
        if (motionBlur) {
            mock.params.params[kParamTransform3x3MotionBlur]->value[0] = 1.;
            mock.addParam(kParamTransform3x3DirectionalBlur, kOfxParamTypeBoolean, V{0.});
            mock.addParam(kParamShutter, kOfxParamTypeDouble, V{0.5});
            mock.addParam(kParamShutterOffset, kOfxParamTypeChoice, V{(double)shutterOffset});
            mock.addParam(kParamShutterCustomOffset, kOfxParamTypeDouble, V{0.});
        }
        construct(masked, motionBlur);
    }

    // (re)construct the plug-in, which reads the params' values as they are then
    void construct(bool masked,
                   bool motionBlur = false)
    {
        plugin.reset( new TestTransform(mock.handle(), masked,
                                        motionBlur ? OFX::Transform3x3Plugin::eTransform3x3ParamsTypeMotionBlur
                                        : OFX::Transform3x3Plugin::eTransform3x3ParamsTypeNone) );
    }

    void setBool(const char* name,
                 bool v) { mock.params.params[name]->value[0] = v ? 1. : 0.; }

    void setDownscale(OFX::FilterDownscaleEnum v) { mock.params.params[kParamFilterDownscale]->value[0] = (double)v; }
};

struct Case
{
    std::string id;
    OFX::Matrix3x3 H; // canonical inverse transform
    OfxPointD rs; // render scale
    double srcPar;
    double dstPar;
    OFX::FilterEnum filter;
    bool fast; // Feline (else Exact)
    bool canTransform;
    bool rows = false; // Rows (instead of Exact or Feline)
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
    in.setDownscale(!prefilter ? OFX::eFilterDownscaleOff : c.rows ? OFX::eFilterDownscaleRows : c.fast ? OFX::eFilterDownscaleFeline
                    : OFX::eFilterDownscaleExact);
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

// Feline's reconstruction radius rho (doc/filtering.md): sigma_recon / c, for the filters of the cases
double
rhoOf(OFX::FilterEnum f)
{
    return ( (f == OFX::eFilterCubic) ? 0.374 : (f == OFX::eFilterKeys) ? 0.325 : (f == OFX::eFilterLanczos6) ? 0.266 : 0.298 ) / 0.39055;
}

// Feline's margin of the hand cases (widths 2, 4), beyond R, along an axis of width w
double
handFeline(OFX::FilterEnum f,
           double w)
{
    const double rho = rhoOf(f);
    const double r = (std::max)( std::sqrt(4. + rho * rho), 2. * (std::sqrt(20.) + rho) / 17. );
    const int R = OFX::ofxsFilterRadius(f);

    return (std::max)(R * w, w + rho + R + std::ceil(4. * 0.39055 * r) ) - R;
}

// Rows' reach along an axis of width w (doc/filtering.md, "The RoI rules"): the radius in entries of the table, plus
// half an entry, over round(64 / w) entries per pixel
double
rowsReach(int R,
          double w)
{
    return (R * 64. + 0.5) / std::floor(64. / w + 0.5);
}

// The expected margin (canonical, each side), from the spec of getPrefilterRoIExpansion (see its
// comment in ofxsTransform3x3.cpp). The pixel coordinates are written out here, not taken from
// ofxsMatCanonicalToPixel: x_pixel = x * rs.x / PAR, y_pixel = y * rs.y, times 0.5 for a field. The
// widths are ofxsFilterPrefilterWidthsBound's, which functional_prefilter_roi checks.
OfxPointD
expectedMargin(const Case& c)
{
    const OfxPointD none = { 0., 0. };
    const int R = OFX::ofxsFilterRadius(c.filter);
    if ( c.rows && (c.filter == OFX::eFilterImpulse) ) {
        // Rows' Impulse: half a source pixel, the largest shift of the line, and canTransform's half pixel
        const double sp = (c.canTransform && !c.masked) ? 1. : 0.5;
        const double fx = sp * c.srcPar / c.rs.x;
        const double fy = sp * 2. / c.rs.y; // the fielded render's, which is larger
        const OfxPointD e = { fx, fy };

        return e;
    }
    if (R == 0) {
        return none;
    }
    const bool hostTransform = c.canTransform && !c.masked;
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
        // the widths of Rows stop at 64, the others at 16
        const OfxPointD w = OFX::ofxsFilterPrefilterWidthsBound(Hp, px, c.rows ? 64. : 16.);
        // source pixels beyond R: the exact prefilter's R (w - 1), or Feline's reach less R
        double ex = R * (w.x - 1.);
        double ey = R * (w.y - 1.);
        if (c.rows) {
            // Rows: the reaches of both widths, less R
            ex = ey = rowsReach(R, w.x) + rowsReach(R, w.y) - R;
        } else if (c.fast) {
            const double rho = rhoOf(c.filter);
            const double mn = (std::min)(w.x, w.y);
            const double r = (std::max)( std::sqrt(mn * mn + rho * rho), 2. * (std::sqrt(w.x * w.x + w.y * w.y) + rho) / 17. );
            const double N = std::ceil(4. * 0.39055 * r);
            ex = (std::max)(R * w.x, w.x + rho + R + N) - R;
            ey = (std::max)(R * w.y, w.y + rho + R + N) - R;
        }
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

// (not "near": a macro of <windows.h>)
bool
isNear(double a,
       double b)
{
    return std::abs(a - b) <= 1e-9 * (1. + std::abs(b));
}

// run the case: the margin of Prefilter Downscaling on each side, against expected (if given, else
// expectedMargin); the RoI with Downscale Filtering off doesn't depend on canTransform or Feline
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
    plain.rows = false;
    const OfxRectD offPlain = actionRoI(in, plain, false);
    ++gChecks;
    if ( (off.x1 != offPlain.x1) || (off.y1 != offPlain.y1) || (off.x2 != offPlain.x2) || (off.y2 != offPlain.y2) ) {
        ++gFailures;
        std::printf("FAIL %s: with Downscale Filtering off, the RoI depends on canTransform or Feline\n", c.id.c_str());
    }
    const OfxPointD e = expected ? *expected : expectedMargin(c);
    const double got[4] = { off.x1 - on.x1, off.y1 - on.y1, on.x2 - off.x2, on.y2 - off.y2 };
    const double want[4] = { e.x, e.y, e.x, e.y };
    bool ok = true;
    for (int k = 0; k < 4; ++k) {
        ok = ok && isNear(got[k], want[k]);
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
        bool rows;
    } const cases[] = {
        // Exact: R (w - 1)
        { "hand/cubic", OFX::eFilterCubic, false, false, { 1. * 4, 3. * 4 }, false },
        { "hand/keys", OFX::eFilterKeys, false, false, { 2. * 4, 6. * 4 }, false },
        // canTransform: and half a source pixel
        { "hand/cubic/canTransform", OFX::eFilterCubic, false, true, { 1.5 * 4, 3.5 * 4 }, false },
        { "hand/keys/canTransform", OFX::eFilterKeys, false, true, { 2.5 * 4, 6.5 * 4 }, false },
        // Feline: its reach (handFeline), more than R (w - 1)
        { "hand/cubic/feline", OFX::eFilterCubic, true, false, { handFeline(OFX::eFilterCubic, 2.) * 4, handFeline(OFX::eFilterCubic, 4.) * 4 }, false },
        { "hand/keys/feline", OFX::eFilterKeys, true, false, { handFeline(OFX::eFilterKeys, 2.) * 4, handFeline(OFX::eFilterKeys, 4.) * 4 }, false },
        { "hand/keys/feline/canTransform", OFX::eFilterKeys, true, true, { (handFeline(OFX::eFilterKeys, 2.) + 0.5) * 4,
                                                                            (handFeline(OFX::eFilterKeys, 4.) + 0.5) * 4 }, false },
        // Rows: the reaches of the table, (64 R + 0.5) / 32 at width 2 and (64 R + 0.5) / 16 at width 4, less R, on
        // both axes
        { "hand/cubic/rows", OFX::eFilterCubic, false, false, { (64.5 / 32. + 64.5 / 16. - 1.) * 4, (64.5 / 32. + 64.5 / 16. - 1.) * 4 }, true },
        { "hand/keys/rows", OFX::eFilterKeys, false, false, { (128.5 / 32. + 128.5 / 16. - 2.) * 4, (128.5 / 32. + 128.5 / 16. - 2.) * 4 }, true },
    };
    for (const auto& h : cases) {
        c.id = h.id;
        c.filter = h.filter;
        c.fast = h.fast;
        c.canTransform = h.canTransform;
        c.rows = h.rows;
        runCase(in, c, &h.e);
    }
    // beyond Exact's cap: a scale by 100 gives the widths 50 and 100. Exact stops at 16: R (16 - 1) on both axes. Rows
    // stops at 64, and both widths read one entry per pixel: 64 R + 0.5 each, less R
    c.H = OFX::Matrix3x3(100., 0., 10., 0., 100., -6., 0., 0., 1.);
    c.filter = OFX::eFilterCubic;
    c.fast = false;
    c.canTransform = false;
    c.id = "hand/cubic/scale100";
    c.rows = false;
    const OfxPointD exact = { 15. * 4, 15. * 4 };
    runCase(in, c, &exact);
    c.id = "hand/cubic/scale100/rows";
    c.rows = true;
    const OfxPointD rows = { (64.5 + 64.5 - 1.) * 4, (64.5 + 64.5 - 1.) * 4 };
    runCase(in, c, &rows);
}

void
testCases()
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
        { "rot25-scale40", rotation(40., 25.) }, // beyond Exact's cap (16), within Rows' (64)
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
                    for (int flags = 0; flags < 12; ++flags) {
                        // flags 8 to 11: Rows, with and without canTransform and the mask
                        Case c;
                        c.rows = flags >= 8;
                        c.H = t.H;
                        c.rs = rs;
                        c.srcPar = par[0];
                        c.dstPar = par[1];
                        c.filter = filter;
                        c.fast = !c.rows && (flags & 1) != 0;
                        c.canTransform = (flags & (c.rows ? 1 : 2)) != 0;
                        c.masked = (flags & (c.rows ? 2 : 4)) != 0;
                        c.roi = rois[n++ % 2];
                        char id[256];
                        std::snprintf(id, sizeof(id), "%s/rs(%g,%g)/par(%g,%g)/filter %d/fast %d/rows %d/canTransform %d/masked %d",
                                      t.id, rs.x, rs.y, par[0], par[1], (int)filter, (int)c.fast, (int)c.rows, (int)c.canTransform, (int)c.masked);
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
        std::printf("FAIL cases: the fielded render never decides a margin, or the unfielded one never in y\n");
    }
    std::printf("roi action: %d cases; the fielded render decides x in %d, y in %d; the unfielded x in %d, y in %d\n",
                n, gFieldDecides[1][0], gFieldDecides[1][1], gFieldDecides[0][0], gFieldDecides[0][1]);
}

// the image of each clip, for the render check: the fake host has no clipGetImage (nor abort)
std::map<const void*, SxMock::Props*> gImages;

OfxStatus
clipGetImage(OfxImageClipHandle clip,
             OfxTime,
             const OfxRectD*,
             OfxPropertySetHandle* imageHandle)
{
    std::map<const void*, SxMock::Props*>::const_iterator it = gImages.find(clip);
    if ( it == gImages.end() ) {
        return kOfxStatFailed;
    }
    *imageHandle = it->second->handle();

    return kOfxStatOK;
}

int
neverAbort(OfxImageEffectHandle)
{
    return 0;
}

// the persistent message of the effect ("<type>: <message>"), for the render check of an unknown filter
std::string gPersistentMessage;

OfxStatus
setPersistentMessage(void*,
                     const char* type,
                     const char*,
                     const char* format,
                     ...)
{
    char msg[256];
    va_list ap;
    va_start(ap, format);
    std::vsnprintf(msg, sizeof(msg), format, ap);
    va_end(ap);
    gPersistentMessage = std::string(type) + ": " + msg;

    return kOfxStatOK;
}

OfxStatus
clearPersistentMessage(void*)
{
    gPersistentMessage.clear();

    return kOfxStatOK;
}

// the source RoD of the RoD check of an unknown filter, and of the Extend Edges checks
OfxRectD gSrcRoD = { 0., 0., 4., 4. };

OfxStatus
clipGetRegionOfDefinition(OfxImageClipHandle,
                          OfxTime,
                          OfxRectD* bounds)
{
    *bounds = gSrcRoD;

    return kOfxStatOK;
}

// The source RoI (*roi) and the RoD (*rod) of an instance with the inverse transform H (by default the identity,
// translated), with Black Outside (on) and exact RoD margins (the RoD is widened by the filter's support): 1 if the
// RoI is set, plus 2 if the RoD is
int
regionsOf(Instance& in,
          OfxRectD* roi,
          OfxRectD* rod,
          const OFX::Matrix3x3& H = rotation(1., 0.))
{
    in.plugin->inverse = H;
    OFX::RegionsOfInterestArguments rargs;
    rargs.time = 0.;
    rargs.renderScale.x = rargs.renderScale.y = 1.;
    rargs.regionOfInterest = { 0., 0., 4., 4. };
#ifdef OFX_EXTENSIONS_NUKE
    rargs.view = 0;
#endif
    rargs.isThumbnailRender = false;
    RoISetter setter;
    in.plugin->getRegionsOfInterest(rargs, setter);
    *roi = setter.roi;
    in.plugin->exactRoDMargins();
    OFX::RegionOfDefinitionArguments dargs;
    dargs.time = 0.;
    dargs.renderScale.x = dargs.renderScale.y = 1.;
#ifdef OFX_EXTENSIONS_NUKE
    dargs.view = 0;
#endif
    dargs.isThumbnailRender = false;
    *rod = { 0., 0., 0., 0. };
    const bool hasRoD = in.plugin->getRegionOfDefinition(dargs, *rod);

    return (setter.set ? 1 : 0) + (hasRoD ? 2 : 0);
}

bool
sameRect(const OfxRectD& a,
         const OfxRectD& b)
{
    return (a.x1 == b.x1) && (a.y1 == b.y1) && (a.x2 == b.x2) && (a.y2 == b.y2);
}

// an RGBA image of the fake host (float or byte PIX), its bounds and RoD b, with the values v(x, y) in all components
template <class PIX>
struct RenderImageOf
{
    std::vector<PIX> data;
    SxMock::Props props;

    template <class F>
    RenderImageOf(const OfxRectI& b,
                  F v)
        : data( (size_t)(b.x2 - b.x1) * (b.y2 - b.y1) * 4 )
    {
        for (int y = b.y1; y < b.y2; ++y) {
            for (int x = b.x1; x < b.x2; ++x) {
                std::fill_n( &data[( (size_t)(y - b.y1) * (b.x2 - b.x1) + (x - b.x1) ) * 4], 4, (PIX)v(x, y) );
            }
        }
        props.p[kOfxImagePropData] = { (void*)&data[0] };
        props.i[kOfxImagePropRowBytes] = { (int)( (b.x2 - b.x1) * 4 * sizeof(PIX) ) };
        props.d[kOfxImagePropPixelAspectRatio] = { 1. };
        props.s[kOfxImageEffectPropComponents] = { kOfxImageComponentRGBA };
        props.s[kOfxImageEffectPropPixelDepth] = { std::is_same<PIX, float>::value ? kOfxBitDepthFloat : kOfxBitDepthByte };
        props.s[kOfxImageEffectPropPreMultiplication] = { kOfxImagePreMultiplied };
        props.i[kOfxImagePropRegionOfDefinition] = { b.x1, b.y1, b.x2, b.y2 };
        props.i[kOfxImagePropBounds] = { b.x1, b.y1, b.x2, b.y2 };
        props.s[kOfxImagePropField] = { kOfxImageFieldNone };
        props.s[kOfxImagePropUniqueIdentifier] = { "image" };
        props.d[kOfxImageEffectPropRenderScale] = { 1., 1. };
    }

    PIX at(const OfxRectI& b,
           int x,
           int y,
           int c = 0) const { return data[( (size_t)(y - b.y1) * (b.x2 - b.x1) + (x - b.x1) ) * 4 + c]; }

    void set(const OfxRectI& b,
             int x,
             int y,
             int c,
             PIX v) { data[( (size_t)(y - b.y1) * (b.x2 - b.x1) + (x - b.x1) ) * 4 + c] = v; }
};

typedef RenderImageOf<float> RenderImage;

// An unknown filter (#306): with a Filter value outside FilterEnum (below it, just above it, far above it),
// Transform3x3Plugin::render throws OFX::Exception::Suite (kOfxStatFailed) with a persistent error
// message, and the RoI action still sets a source RoI and the RoD action a RoD (those of Cubic). The same for a
// Downscale Filtering value outside FilterDownscaleEnum (#312, "Unknown downscale filtering"; the RoI is
// Exact's). The same, with motion blur, for a Shutter Offset value outside ShutterOffsetEnum (#327, "Unknown shutter
// offset"; the RoI and RoD are those of Start, its default), and a Shutter Offset that isn't used (Motion Blur 0,
// directional blur) doesn't fail the render. Each casts the value to its enum only after checking it
// (ofxsChoiceToEnum): functional_transform3x3_roi_sanitize (-fsanitize=enum) stops at the load of an enum outside
// its values if one of them doesn't (#319).
void
testRenderUnknownFilter()
{
    static OfxMessageSuiteV2 ms;
    ms.setPersistentMessage = setPersistentMessage;
    ms.clearPersistentMessage = clearPersistentMessage;
    OfxMessageSuiteV2* const saved = OFX::Private::gMessageSuiteV2;
    OFX::Private::gMessageSuiteV2 = &ms;
    static OfxImageEffectSuiteV1 es = *OFX::Private::gEffectSuite;
    es.clipGetRegionOfDefinition = clipGetRegionOfDefinition;
    es.clipGetImage = clipGetImage;
    es.abort = neverAbort;
    OfxImageEffectSuiteV1* const savedEffectSuite = OFX::Private::gEffectSuite;
    OFX::Private::gEffectSuite = &es;
    struct
    {
        const char* param;
        int value;
        const char* message;
    } const cases[] = {
        { kParamFilterType, -1, "Unknown filter" },
        { kParamFilterType, (int)OFX::eFilterSinc4 + 1, "Unknown filter" },
        { kParamFilterType, 1000, "Unknown filter" },
        { kParamFilterDownscale, -1, "Unknown downscale filtering" },
        { kParamFilterDownscale, (int)OFX::eFilterDownscaleRows + 1, "Unknown downscale filtering" },
        { kParamFilterDownscale, 1000, "Unknown downscale filtering" },
        { kParamShutterOffset, -1, "Unknown shutter offset" },
        { kParamShutterOffset, (int)eShutterOffsetCustom + 1, "Unknown shutter offset" },
        { kParamShutterOffset, 1000, "Unknown shutter offset" },
    };
    // The RoI and RoD of an unknown value are those of the option it falls back to (fallback), which they are
    // compared with, with an inverse transform H where that option's differ from those of another one (other),
    // checked first: for the Filter, a scale-up by 4, whose RoD the filter's support widens by more than a pixel,
    // and the RoI too; for Downscale Filtering, a scale-down by 4, whose RoI the prefilter widens; for the Shutter
    // Offset cases, which have motion blur (the offset is used), a transform that moves (velocity), whose shutter
    // interval the offset shifts.
    struct Fallback
    {
        const char* param;
        int fallback;
        int other;
        OFX::Matrix3x3 H;
    };
    const Fallback fallbacks[] = {
        { kParamFilterType, (int)OFX::eFilterCubic, (int)OFX::eFilterImpulse, rotation(0.25, 0.) },
        { kParamFilterDownscale, (int)OFX::eFilterDownscaleExact, (int)OFX::eFilterDownscaleOff, rotation(4., 0.) },
        { kParamShutterOffset, (int)eShutterOffsetStart, (int)eShutterOffsetCentered, rotation(1., 0.) },
    };
    const auto regionsWith = [](const Fallback& f,
                                int value,
                                OfxRectD* roi,
                                OfxRectD* rod) {
        const bool shutter = (std::string(f.param) == kParamShutterOffset);
        Instance in(false, shutter);
        in.plugin->velocity = shutter ? 8. : 0.;
        in.mock.params.params[f.param]->value[0] = (double)value;
        regionsOf(in, roi, rod, f.H);
    };
    for (const auto& f : fallbacks) {
        OfxRectD roi, rod, otherRoI, otherRoD;
        regionsWith(f, f.fallback, &roi, &rod);
        regionsWith(f, f.other, &otherRoI, &otherRoD);
        ++gChecks;
        if ( sameRect(roi, otherRoI) && sameRect(rod, otherRoD) ) {
            ++gFailures;
            std::printf("FAIL render unknown %s: options %d and %d have the same RoI and RoD\n", f.param, f.fallback, f.other);
        }
    }
    for (const auto& u : cases) {
        const int value = u.value;
        gPersistentMessage.clear();
        const bool shutter = (std::string(u.param) == kParamShutterOffset);
        Instance in(false, shutter);
        in.plugin->inverse = rotation(1., 0.);
        in.mock.params.params[u.param]->value[0] = (double)value;
        OFX::RenderArguments args = OFX::RenderArguments();
        args.time = 0.;
        args.renderScale.x = args.renderScale.y = 1.;
        args.renderWindow = { 0, 0, 4, 4 };
        args.fieldToRender = OFX::eFieldNone;
        args.renderQualityDraft = false;
        OfxStatus status = kOfxStatOK;
        try {
            static_cast<OFX::ImageEffect&>(*in.plugin).render(args);
        } catch (const OFX::Exception::Suite& e) {
            status = e.status();
        }
        ++gChecks;
        if (status != kOfxStatFailed) {
            ++gFailures;
            std::printf("FAIL render unknown %s %d: the render returns %s, not kOfxStatFailed\n", u.param, value, OFX::mapStatusToString(status));
        }
        ++gChecks;
        if (gPersistentMessage != std::string(kOfxMessageError) + ": " + u.message) {
            ++gFailures;
            std::printf("FAIL render unknown %s %d: the persistent message is \"%s\"\n", u.param, value, gPersistentMessage.c_str());
        }
        OfxRectD roi, rod;
        const int regions = regionsOf(in, &roi, &rod);
        ++gChecks;
        if ( !(regions & 1) ) {
            ++gFailures;
            std::printf("FAIL render unknown %s %d: no source RoI\n", u.param, value);
        }
        ++gChecks;
        if ( !(regions & 2) || !(rod.x1 < rod.x2) || !(rod.y1 < rod.y2) ) {
            ++gFailures;
            std::printf("FAIL render unknown %s %d: no RoD\n", u.param, value);
        }
        for (const auto& f : fallbacks) {
            if (std::string(f.param) != u.param) {
                continue;
            }
            OfxRectD fallbackRoI, fallbackRoD;
            regionsWith(f, f.fallback, &fallbackRoI, &fallbackRoD);
            regionsWith(f, value, &roi, &rod);
            ++gChecks;
            if ( !sameRect(roi, fallbackRoI) || !sameRect(rod, fallbackRoD) ) {
                ++gFailures;
                std::printf("FAIL render unknown %s %d: the RoI or RoD is not that of option %d\n", u.param, value, f.fallback);
            }
        }
    }
    // an unknown Shutter Offset that isn't used (Motion Blur 0, or directional blur) doesn't fail the render, which
    // writes the whole window (#327), and clears the persistent message of a previous render (#348)
    for (int value : { -1, (int)eShutterOffsetCustom + 1, 1000 }) {
        for (int directional = 0; directional < 2; ++directional) {
            Instance in(false, true, value);
            in.plugin->inverse = rotation(1., 0.);
            if (directional) {
                in.setBool(kParamTransform3x3DirectionalBlur, true);
            } else {
                in.mock.params.params[kParamTransform3x3MotionBlur]->value[0] = 0.;
            }
            const OfxRectI win = { 0, 0, 4, 4 };
            RenderImage src( win, [](int x, int y) { return 0.25f * x + 0.0625f * y; } );
            RenderImage dst( win, [](int, int) { return -1.f; } );
            gImages[in.mock.clips[kOfxImageEffectOutputClipName].get()] = &dst.props;
            gImages[in.mock.clips[kOfxImageEffectSimpleSourceClipName].get()] = &src.props;
            // a message of a previous render, which this successful render clears (#348)
            gPersistentMessage = "previous";
            OFX::RenderArguments args = OFX::RenderArguments();
            args.time = 0.;
            args.renderScale.x = args.renderScale.y = 1.;
            args.renderWindow = win;
            args.fieldToRender = OFX::eFieldNone;
            args.renderQualityDraft = false;
            OfxStatus status = kOfxStatOK;
            try {
                static_cast<OFX::ImageEffect&>(*in.plugin).render(args);
            } catch (const OFX::Exception::Suite& e) {
                status = e.status();
            }
            ++gChecks;
            if ( (status != kOfxStatOK) || !gPersistentMessage.empty() ||
                 (*std::min_element( dst.data.begin(), dst.data.end() ) < 0.f) ) {
                ++gFailures;
                std::printf("FAIL render unused unknown shutter offset %d (%s): %s, message \"%s\"\n", value,
                            directional ? "directional blur" : "Motion Blur 0", OFX::mapStatusToString(status), gPersistentMessage.c_str());
            }
            gImages.clear();
        }
    }
    OFX::Private::gMessageSuiteV2 = saved;
    OFX::Private::gEffectSuite = savedEffectSuite;
}

// the RoD action's RoD of an instance (render scale 1, at time)
OfxRectD
rodOf(Instance& in,
      double time = 0.)
{
    OFX::RegionOfDefinitionArguments dargs;
    dargs.time = time;
    dargs.renderScale.x = dargs.renderScale.y = 1.;
#ifdef OFX_EXTENSIONS_NUKE
    dargs.view = 0;
#endif
    dargs.isThumbnailRender = false;
    OfxRectD rod = { 0., 0., 0., 0. };
    ++gChecks;
    if ( !in.plugin->getRegionOfDefinition(dargs, rod) ) {
        ++gFailures;
        std::printf("FAIL extend edges: no RoD\n");
    }

    return rod;
}

// The rule of Extend Edges's rows (Transform3x3ProcessorBase::setExtendEdges, measured on the reference host), written out
// here a second way, to check the library's against.
//
// extendMarginOf: the span's margin, in full-resolution source pixels, for the source pixels per output pixel s: 0 for
// Impulse and Box, max(2.9, 0.8 + 2 s) for Lanczos6, max(2.3, 1.25 + s) for the other filters; along the source axis that
// the output rows cross (rowsAcrossX).
double
extendMarginOf(OFX::FilterEnum filter,
               double s)
{
    if ( (filter == OFX::eFilterImpulse) || (filter == OFX::eFilterBox) ) {
        return 0.;
    }

    return (filter == OFX::eFilterLanczos6) ? (std::max)(2.9, 0.8 + 2. * s) : (std::max)(2.3, 1.25 + s);
}

// the Jacobian of the inverse transform H (output to source pixels), by central differences of half a pixel at the output
// point that the centre of source maps to; the identity where that point is behind the camera (or at infinity), or the
// transform has no inverse (the library's fallback: s = 1, the margin across the top and bottom edges). Exact to the
// rounding for an affine transform; under a perspective, to about 1e-5 relative (the differences' error), so that a
// perspective whose two steps are within that of a tie could choose another axis than the library (no check has one)
struct JacobianOf
{
    double dsxdx, dsxdy, dsydx, dsydy;
};

JacobianOf
jacobianOf(const OFX::Matrix3x3& H,
           const OfxRectD& source)
{
    OFX::Matrix3x3 F;
    if ( !H.inverse(&F) ) {
        return { 1., 0., 0., 1. };
    }
    const OFX::Point3D c = F * OFX::Point3D( (source.x1 + source.x2) / 2., (source.y1 + source.y2) / 2., 1. );
    if ( !(c.z > 0.) ) {
        return { 1., 0., 0., 1. };
    }
    const double px = c.x / c.z, py = c.y / c.z;
    const auto at = [&H](double x, double y) {
        const OFX::Point3D t = H * OFX::Point3D(x, y, 1.);

        return std::make_pair(t.x / t.z, t.y / t.z);
    };
    const double h = 0.5;
    const auto xp = at(px + h, py), xm = at(px - h, py), yp = at(px, py + h), ym = at(px, py - h);

    return { (xp.first - xm.first) / (2. * h), (yp.first - ym.first) / (2. * h), (xp.second - xm.second) / (2. * h),
             (yp.second - ym.second) / (2. * h) };
}

// the source pixels per output pixel: the square root of the area of a pixel's image
double
scaleDownOf(const OFX::Matrix3x3& H,
            const OfxRectD& source)
{
    const JacobianOf j = jacobianOf(H, source);

    return std::sqrt( std::abs(j.dsxdx * j.dsydy - j.dsydx * j.dsxdy) );
}

// whether the margin widens the source's x: the output rows run more along source y than along source x (their steps in
// full-resolution source pixels, the source pixels divided by pixelsX and pixelsY), by more than a relative 1e-9 (a
// near tie, e.g. at 45 degrees, widens y)
bool
rowsAcrossX(const OFX::Matrix3x3& H,
            const OfxRectD& source,
            double pixelsX,
            double pixelsY)
{
    const JacobianOf j = jacobianOf(H, source);

    return std::abs(j.dsydx) / pixelsY > std::abs(j.dsxdx) / pixelsX * (1. + 1e-9);
}

// extendSpanOf: the span of output row y, the output pixels x whose square [x, x + 1] x [y, y + 1] meets source (source
// pixels of the inverse transform H, output to source) widened by margin (in x and in y), in front of the camera; false if
// none.
// The output region of the widened source is convex where it is in front, so the extremes in x of its part within the row
// are on the row's two lines (the intervals of t where (t, y) and (t, y + 1) map into it) or are vertices of it (the
// widened source's corners), and so are its extremes in y. A part of zero height (within 1e-9: a corner on a row's line)
// only touches the row: no span.
bool
extendSpanOf(const OFX::Matrix3x3& H,
             int y,
             const OfxRectD& source,
             const OfxPointD& margin,
             int* x1,
             int* x2)
{
    OFX::Matrix3x3 F;
    if ( !H.inverse(&F) ) {
        return false;
    }
    const OfxRectD r = { source.x1 - margin.x, source.y1 - margin.y, source.x2 + margin.x, source.y2 + margin.y };
    double lo = HUGE_VAL, hi = -HUGE_VAL, ylo = HUGE_VAL, yhi = -HUGE_VAL;
    for (int dy = 0; dy < 2; ++dy) {
        // the conditions a t + b >= 0 on the line (t, y + dy): w >= 0, then the four bounds
        const double Y = y + dy;
        const double h[3][2] = { { H(0,0), H(0,1) * Y + H(0,2) }, { H(1,0), H(1,1) * Y + H(1,2) }, { H(2,0), H(2,1) * Y + H(2,2) } };
        const double cond[5][2] = {
            { h[2][0], h[2][1] },
            { h[0][0] - r.x1 * h[2][0], h[0][1] - r.x1 * h[2][1] }, { r.x2 * h[2][0] - h[0][0], r.x2 * h[2][1] - h[0][1] },
            { h[1][0] - r.y1 * h[2][0], h[1][1] - r.y1 * h[2][1] }, { r.y2 * h[2][0] - h[1][0], r.y2 * h[2][1] - h[1][1] },
        };
        double l = -HUGE_VAL, u = HUGE_VAL;
        bool empty = false;
        for (const auto& c : cond) {
            if (c[0] > 0.) {
                l = (std::max)(l, -c[1] / c[0]);
            } else if (c[0] < 0.) {
                u = (std::min)(u, -c[1] / c[0]);
            } else if (c[1] < 0.) {
                empty = true;
            }
        }
        if (!empty && (l <= u)) {
            lo = (std::min)(lo, l);
            hi = (std::max)(hi, u);
            ylo = (std::min)(ylo, Y);
            yhi = (std::max)(yhi, Y);
        }
    }
    for (const OFX::Point3D& p : { OFX::Point3D(r.x1, r.y1, 1.), OFX::Point3D(r.x2, r.y1, 1.), OFX::Point3D(r.x2, r.y2, 1.),
                                   OFX::Point3D(r.x1, r.y2, 1.) }) {
        const OFX::Point3D q = F * p;
        if ( (q.z > 0.) && (y <= q.y / q.z) && (q.y / q.z <= y + 1.) ) {
            lo = (std::min)(lo, q.x / q.z);
            hi = (std::max)(hi, q.x / q.z);
            ylo = (std::min)(ylo, q.y / q.z);
            yhi = (std::max)(yhi, q.y / q.z);
        }
    }
    if (yhi - ylo <= 1e-9) {
        return false;
    }
    // (a square that only touches the range within 1e-9 pixel is not in it)
    lo = (std::max)( std::floor(lo + 1e-9), -1e9 );
    hi = (std::min)( std::ceil(hi - 1e-9) - 1., 1e9 );
    if ( !(lo <= hi) ) {
        return false;
    }
    *x1 = (int)lo;
    *x2 = (int)hi;

    return true;
}

// The render of Extend Edges's RoD, on PIX (float or byte) RGBA images: the source (0, 0, 4, 4) has 16 different values
// (1 to 16), rotated by 30 degrees about (2.3, 1.6) and translated by (1.7, -0.9), Black
// Outside off, Extend Edges on, with filter (and Clamp), Downscale Filtering off. The
// whole RoD (rounded out to pixels) is rendered. With Black Outside off, every tap outside the source is clamped to it,
// so within its row's span (extendSpanOf) a pixel interpolates the source extended by repeating its edge pixels, and
// beyond the span it is rendered as the span's end:
// - Impulse: every pixel is the source pixel that contains the inverse transform of its centre (beyond the span, of the
//   span's end), clamped to the source; the rotation leaves no centre within 1e-6 of a pixel edge (counted), where the
//   nearest pixel would be a tie;
// - the other filters: every pixel is bit for bit the one of the same render from the source padded by edge
//   replication (8 pixels on each side, beyond every filter's reach), which reads the same values with the same
//   weights without clamping, and has the same spans (the source RoD is the same).
template <class PIX>
void
renderExtended(OFX::FilterEnum filter,
               bool clamp)
{
    const char* const depth = std::is_same<PIX, float>::value ? "float" : "byte";
    Instance in(false, false, 0, 1);
    for (const char* clip : { kOfxImageEffectOutputClipName, kOfxImageEffectSimpleSourceClipName }) {
        in.mock.clips[clip]->s[kOfxImageEffectPropPixelDepth] = { std::is_same<PIX, float>::value ? kOfxBitDepthFloat : kOfxBitDepthByte };
    }
    in.setBool(kParamFilterBlackOutside, false);
    in.setBool(kParamFilterClamp, clamp);
    in.mock.params.params[kParamFilterType]->value[0] = (double)filter;
    in.setDownscale(OFX::eFilterDownscaleOff);
    const double a = 30. * kPi / 180.;
    const double cx = 2.3, cy = 1.6, tx = 1.7, ty = -0.9;
    // source = R(-a) (output - c - t) + c
    const double c = std::cos(a), sn = std::sin(a);
    in.plugin->inverse = OFX::Matrix3x3(c, sn, cx - c * (cx + tx) - sn * (cy + ty),
                                        -sn, c, cy + sn * (cx + tx) - c * (cy + ty),
                                        0., 0., 1.);
    const OfxRectD rod = rodOf(in);
    const OfxRectI win = { (int)std::floor(rod.x1), (int)std::floor(rod.y1), (int)std::ceil(rod.x2), (int)std::ceil(rod.y2) };
    const OfxRectI srcB = { 0, 0, 4, 4 };
    const auto value = [](int x, int y) { return 1 + (std::max)( 0, (std::min)(3, x) ) + 4 * (std::max)( 0, (std::min)(3, y) ); };
    // the render of the window from a source with bounds b (its pixels value(x, y))
    const auto render = [&](const OfxRectI& b) {
        RenderImageOf<PIX> src(b, value);
        RenderImageOf<PIX> dst( win, [](int, int) { return 0; } );
        gImages[in.mock.clips[kOfxImageEffectOutputClipName].get()] = &dst.props;
        gImages[in.mock.clips[kOfxImageEffectSimpleSourceClipName].get()] = &src.props;
        OFX::RenderArguments args = OFX::RenderArguments();
        args.time = 0.;
        args.renderScale.x = args.renderScale.y = 1.;
        args.renderWindow = win;
        args.fieldToRender = OFX::eFieldNone;
        args.renderQualityDraft = false;
        OfxStatus status = kOfxStatOK;
        try {
            static_cast<OFX::ImageEffect&>(*in.plugin).render(args);
        } catch (const OFX::Exception::Suite& e) {
            status = e.status();
        }
        ++gChecks;
        if (status != kOfxStatOK) {
            ++gFailures;
            std::printf("FAIL extend edges, render %s, filter %d: %s\n", depth, (int)filter, OFX::mapStatusToString(status));
        }
        gImages.clear();

        return dst.data;
    };
    const std::vector<PIX> out = render(srcB);
    const OfxRectI paddedB = { -8, -8, 12, 12 };
    const std::vector<PIX> reference = (filter == OFX::eFilterImpulse) ? std::vector<PIX>() : render(paddedB);
    const auto at = [&win](const std::vector<PIX>& d, int x, int y) { return d[( (size_t)(y - win.y1) * (win.x2 - win.x1) + (x - win.x1) ) * 4]; };
    int wrong = 0, outside = 0, ties = 0;
    for (int y = win.y1; y < win.y2; ++y) {
        for (int x = win.x1; x < win.x2; ++x) {
            const double ox = x + 0.5 - cx - tx, oy = y + 0.5 - cy - ty;
            const double sx = c * ox + sn * oy + cx, sy = -sn * ox + c * oy + cy;
            outside += (sx < 0. || sx >= 4. || sy < 0. || sy >= 4.) ? 1 : 0;
            PIX expected;
            if (filter == OFX::eFilterImpulse) {
                if ( (std::abs( sx - std::round(sx) ) < 1e-6) || (std::abs( sy - std::round(sy) ) < 1e-6) ) {
                    ++ties;
                    continue;
                }
                // beyond its row's span, a pixel is rendered as the span's end
                int a, b;
                double ex = sx, ey = sy;
                if ( extendSpanOf(in.plugin->inverse, y, OfxRectD{0., 0., 4., 4.}, OfxPointD{0., 0.}, &a, &b) && ( (x < a) || (x > b) ) ) {
                    const double ox2 = std::clamp(x, a, b) + 0.5 - cx - tx;
                    ex = c * ox2 + sn * oy + cx;
                    ey = -sn * ox2 + c * oy + cy;
                }
                expected = (PIX)value( (int)std::floor(ex), (int)std::floor(ey) );
            } else {
                expected = at(reference, x, y);
            }
            ++gChecks;
            const PIX got = at(out, x, y);
            if ( std::memcmp( &got, &expected, sizeof(PIX) ) != 0 ) {
                ++gFailures;
                if (++wrong <= 4) {
                    std::printf("FAIL extend edges, render %s, filter %d, clamp %d: pixel (%d, %d) is %.9g, not %.9g\n", depth,
                                (int)filter, (int)clamp, x, y, (double)got, (double)expected);
                }
            }
        }
    }
    // the cases bite: the RoD reaches beyond the transformed source on every side of the source, with no tie
    ++gChecks;
    if ( (ties != 0) || (outside < 20) || !(rod.x1 <= 0. && rod.y1 <= 0. && rod.x2 >= 4. && rod.y2 >= 4.) ) {
        ++gFailures;
        std::printf("FAIL extend edges, render %s, filter %d: %d ties, %d pixels outside the source, RoD (%g %g %g %g)\n", depth,
                    (int)filter, ties, outside, rod.x1, rod.y1, rod.x2, rod.y2);
    }
    std::printf("extend edges, render %s, filter %d, clamp %d: window (%d %d %d %d), %d pixels outside the source\n",
                depth, (int)filter, (int)clamp, win.x1, win.y1, win.x2, win.y2, outside);
}

// The getTransform action (kFnOfxImageEffectCanTransform, which Natron uses to concatenate transforms) of an instance
// with the inverse transform H: whether it gives a transform, and (if edges) the edge handling it reports
// (TransformArguments::transformEdges, with OFXS_SUPPORT_HAS_TRANSFORM_EDGES; else 0)
bool
givesTransform(Instance& in,
               const OFX::Matrix3x3& H,
               bool draft,
               int* edges = NULL)
{
    in.plugin->inverse = H;
    OFX::TransformArguments targs;
    targs.time = 0.;
    targs.renderScale.x = targs.renderScale.y = 1.;
    targs.fieldToRender = OFX::eFieldNone;
    targs.renderQualityDraft = draft;
    targs.renderView = 0;
    OFX::Clip* clip = NULL;
    double m[9];
    const bool gives = static_cast<OFX::ImageEffect&>(*in.plugin).getTransform(targs, clip, m);
    if (edges) {
#ifdef OFXS_SUPPORT_HAS_TRANSFORM_EDGES
        *edges = (int)targs.transformEdges;
#else
        *edges = 0;
#endif
    }

    return gives;
}

// the time of the fake host's timeline, for the constructor's enabled state
double gTimeLineTime = 0.;

OfxStatus
timeLineGetTime(void*,
                double* time)
{
    *time = gTimeLineTime;

    return kOfxStatOK;
}

#include "transform3x3_extend_reference.h"
#include "transform3x3_extend_parity.h"

// The inverse transforms (canonical, output to source) of the reference host's 100 x 100 scenes: the Transform rotated
// by 30 degrees with a scale of k about (50, 50), and the CornerPin2D from (0, 0), (100, 0), (100, 100), (0, 100) to the
// points to
OFX::Matrix3x3
rowsRotation(double degrees,
             double k,
             double cx = 50.,
             double cy = 50.)
{
    const double a = degrees * kPi / 180.;
    const double c = std::cos(a) / k, sn = std::sin(a) / k;

    return OFX::Matrix3x3(c, sn, cx - cx * c - cy * sn, -sn, c, cy + cx * sn - cy * c, 0., 0., 1.);
}

// the inverse transform (canonical) of the reference host's Transform scaled by (sx, sy), then rotated by degrees, about
// (cx, cy)
OFX::Matrix3x3
rowsScaleRotation(double degrees,
                  double sx,
                  double sy,
                  double cx,
                  double cy)
{
    const double a = degrees * kPi / 180.;
    const double m00 = std::cos(a) / sx, m01 = std::sin(a) / sx, m10 = -std::sin(a) / sy, m11 = std::cos(a) / sy;

    return OFX::Matrix3x3(m00, m01, cx - cx * m00 - cy * m01, m10, m11, cy - cx * m10 - cy * m11, 0., 0., 1.);
}

OFX::Matrix3x3
rowsCornerPin(const double to[4][2])
{
    OFX::Matrix3x3 H;
    H.setHomographyFromFourPoints( OFX::Point3D(to[0][0], to[0][1], 1.), OFX::Point3D(to[1][0], to[1][1], 1.),
                                   OFX::Point3D(to[2][0], to[2][1], 1.), OFX::Point3D(to[3][0], to[3][1], 1.),
                                   OFX::Point3D(0., 0., 1.), OFX::Point3D(100., 0., 1.), OFX::Point3D(100., 100., 1.), OFX::Point3D(0., 100., 1.) );
    // in front of the camera (w > 0) at the centre of the pins, as the CornerPin plug-in gives it
    const OFX::Point3D c = H * OFX::Point3D( (to[0][0] + to[1][0] + to[2][0] + to[3][0]) / 4., (to[0][1] + to[1][1] + to[2][1] + to[3][1]) / 4., 1. );
    if (c.z < 0.) {
        for (int i = 0; i < 9; ++i) {
            H.m[i] = -H.m[i];
        }
    }

    return H;
}

const double kCornerPinTo[4][2] = { { 10., 5. }, { 90., 20. }, { 70., 80. }, { 25., 95. } };
const double kHorizonTo[4][2] = { { 23., 98. }, { 65., 57. }, { 88., 23. }, { 33., 25. } };

// a render of the Extend Edges rows checks: the plug-in's settings, and the host's render
struct RowsCfg
{
    const char* id = "";
    OFX::Matrix3x3 H = rowsRotation(30., 0.8); // canonical inverse
    OfxRectI win = { -8, -8, 109, 109 }; // in render pixels
    OFX::FilterEnum filter = OFX::eFilterImpulse;
    bool clamp = false;
    int extend = 1; // the Extend Edges param (-1: none)
    bool motionBlur = false;
    double velocity = 0.;
    OfxPointD rs = { 1., 1. };
    double par = 1.;
    bool fielded = false;
    OFX::FilterDownscaleEnum down = OFX::eFilterDownscaleOff;
    bool masked = false;
    double mix = 1.;
    bool hasSrcMatrix = false; // a transform attached to the source image by the host (kFnOfxPropMatrix2D)
    double srcMatrix[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
    int folded = -1; // the folded edge handling attached with it (SxMock::setImageTransform; -1: none)
    bool blackOutside = false;
    bool hasImgRoD = false; // the source image's RoD is imgRoD, not its bounds (a host's crop of a larger image)
    OfxRectI imgRoD = { 0, 0, 0, 0 };
};

template <class PIX>
const char*
rowsDepth()
{
    return std::is_same<PIX, float>::value ? kOfxBitDepthFloat : std::is_same<PIX, unsigned short>::value ? kOfxBitDepthShort : kOfxBitDepthByte;
}

template <class PIX>
double
rowsMax()
{
    return std::is_same<PIX, float>::value ? 1. : std::is_same<PIX, unsigned short>::value ? 65535. : 255.;
}

// the field factor of the render pixels in y, the source RoD (gSrcRoD) in render pixels (rounded out, and exact), and the
// inverse transform in render pixels
double rowsFs(const RowsCfg& c) { return c.fielded ? 0.5 : 1.; }

OfxRectI
rowsSrcPix(const RowsCfg& c)
{
    return { (int)std::floor(gSrcRoD.x1 * c.rs.x / c.par), (int)std::floor(gSrcRoD.y1 * c.rs.y * rowsFs(c) ),
             (int)std::ceil(gSrcRoD.x2 * c.rs.x / c.par), (int)std::ceil(gSrcRoD.y2 * c.rs.y * rowsFs(c) ) };
}

OfxRectD
rowsSrcRect(const RowsCfg& c)
{
    return { gSrcRoD.x1 * c.rs.x / c.par, gSrcRoD.y1 * c.rs.y * rowsFs(c), gSrcRoD.x2 * c.rs.x / c.par, gSrcRoD.y2 * c.rs.y * rowsFs(c) };
}

OFX::Matrix3x3
rowsPixelH(const RowsCfg& c)
{
    return OFX::ofxsMatCanonicalToPixel(c.par, c.rs.x, c.rs.y, c.fielded) * c.H * OFX::ofxsMatPixelToCanonical(c.par, c.rs.x, c.rs.y, c.fielded);
}

// the RGBA ramp of the rule checks, in [0, 1) (times the depth's maximum)
double
rowsRamp(int x,
         int y,
         int c)
{
    return (c == 0) ? x * 0.01 + 0.005 : (c == 1) ? y * 0.01 + 0.005 : (c == 2) ? 0.3 : 1.;
}

// The render of win, from a source image with bounds srcB whose component ch at pixel (x, y) is value(x, y, ch)
template <class PIX, class V>
std::vector<PIX>
rowsRender(const RowsCfg& c,
           const OfxRectI& win,
           V value,
           const OfxRectI& srcB)
{
    Instance in(c.masked, c.motionBlur, 0, c.extend);
    for (const char* clip : { kOfxImageEffectOutputClipName, kOfxImageEffectSimpleSourceClipName }) {
        in.mock.clips[clip]->s[kOfxImageEffectPropPixelDepth] = { rowsDepth<PIX>() };
        in.mock.clips[clip]->d[kOfxImagePropPixelAspectRatio] = { c.par };
    }
    in.setBool(kParamFilterBlackOutside, c.blackOutside);
    in.setBool(kParamFilterClamp, c.clamp);
    in.mock.params.params[kParamFilterType]->value[0] = (double)c.filter;
    in.setDownscale(c.down);
    if (c.masked) {
        in.mock.params.params[kParamMix]->value[0] = c.mix;
    }
    in.plugin->inverse = c.H;
    in.plugin->velocity = c.velocity;
    RenderImageOf<PIX> src( srcB, [](int, int) { return 0; } );
    for (int y = srcB.y1; y < srcB.y2; ++y) {
        for (int x = srcB.x1; x < srcB.x2; ++x) {
            for (int ch = 0; ch < 4; ++ch) {
                src.set( srcB, x, y, ch, (PIX)value(x, y, ch) );
            }
        }
    }
    RenderImageOf<PIX> dst( win, [](int, int) { return 0; } );
    for (SxMock::Props* p : { &src.props, &dst.props }) {
        p->s[kOfxImageEffectPropPixelDepth] = { rowsDepth<PIX>() };
        p->d[kOfxImagePropPixelAspectRatio] = { c.par };
        p->d[kOfxImageEffectPropRenderScale] = { c.rs.x, c.rs.y };
        p->s[kOfxImagePropField] = { c.fielded ? kOfxImageFieldLower : kOfxImageFieldNone };
    }
    if (c.hasSrcMatrix) {
        SxMock::setImageTransform(src.props, c.srcMatrix, c.folded);
    }
    if (c.hasImgRoD) {
        src.props.i[kOfxImagePropRegionOfDefinition] = { c.imgRoD.x1, c.imgRoD.y1, c.imgRoD.x2, c.imgRoD.y2 };
    }
    gImages[in.mock.clips[kOfxImageEffectOutputClipName].get()] = &dst.props;
    gImages[in.mock.clips[kOfxImageEffectSimpleSourceClipName].get()] = &src.props;
    OFX::RenderArguments args = OFX::RenderArguments();
    args.time = 0.;
    args.renderScale = c.rs;
    args.renderWindow = win;
    args.fieldToRender = c.fielded ? OFX::eFieldLower : OFX::eFieldNone;
    args.renderQualityDraft = false;
    OfxStatus status = kOfxStatOK;
    try {
        static_cast<OFX::ImageEffect&>(*in.plugin).render(args);
    } catch (const OFX::Exception::Suite& e) {
        status = e.status();
    }
    ++gChecks;
    if (status != kOfxStatOK) {
        ++gFailures;
        std::printf("FAIL extend edges rows, %s: %s\n", c.id, OFX::mapStatusToString(status));
    }
    gImages.clear();

    return dst.data;
}

template <class PIX>
std::vector<PIX>
rowsRender(const RowsCfg& c,
           const OfxRectI& win)
{
    const double k = rowsMax<PIX>();

    return rowsRender<PIX>(c, win, [k](int x, int y, int ch) { return rowsRamp(x, y, ch) * k; }, rowsSrcPix(c) );
}

// the source RoI of the RoI action for the canonical output roi
OfxRectD
rowsRoI(const RowsCfg& c,
        const OfxRectD& roi)
{
    Instance in(c.masked, c.motionBlur, 0, c.extend);
    in.mock.clips[kOfxImageEffectSimpleSourceClipName]->d[kOfxImagePropPixelAspectRatio] = { c.par };
    in.mock.clips[kOfxImageEffectOutputClipName]->d[kOfxImagePropPixelAspectRatio] = { c.par };
    in.setBool(kParamFilterBlackOutside, c.blackOutside);
    in.mock.params.params[kParamFilterType]->value[0] = (double)c.filter;
    in.setDownscale(c.down);
    if (c.masked) {
        in.mock.params.params[kParamMix]->value[0] = c.mix;
    }
    in.plugin->inverse = c.H;
    in.plugin->velocity = c.velocity;
    // the project, for a source RoI that would be infinite (bounded by the project's)
    in.mock.props.d[kOfxImageEffectPropProjectSize] = { 100., 100. };
    in.mock.props.d[kOfxImageEffectPropProjectOffset] = { 0., 0. };
    in.mock.props.d[kOfxImageEffectPropProjectExtent] = { 100., 100. };
    OFX::RegionsOfInterestArguments rargs;
    rargs.time = 0.;
    rargs.renderScale = c.rs;
    rargs.regionOfInterest = roi;
#ifdef OFX_EXTENSIONS_NUKE
    rargs.view = 0;
#endif
    rargs.isThumbnailRender = false;
    RoISetter setter;
    in.plugin->getRegionsOfInterest(rargs, setter);

    return setter.roi;
}

template <class PIX>
PIX
rowsAt(const std::vector<PIX>& d,
       const OfxRectI& w,
       int x,
       int y,
       int ch)
{
    return d[( (size_t)(y - w.y1) * (w.x2 - w.x1) + (x - w.x1) ) * 4 + ch];
}

// FNV-1a of the bytes of the pixels of win in data that keep(x, y) selects
template <class PIX, class K>
std::uint64_t
hashOf(const std::vector<PIX>& data,
       const OfxRectI& win,
       K keep)
{
    std::uint64_t h = 1469598103934665603ULL;
    for (int y = win.y1; y < win.y2; ++y) {
        for (int x = win.x1; x < win.x2; ++x) {
            if ( !keep(x, y) ) {
                continue;
            }
            const unsigned char* b = (const unsigned char*)&data[( (size_t)(y - win.y1) * (win.x2 - win.x1) + (x - win.x1) ) * 4];
            for (size_t i = 0; i < 4 * sizeof(PIX); ++i) {
                h = (h ^ b[i]) * 1099511628211ULL;
            }
        }
    }

    return h;
}

// The rule, bit for bit: with Extend Edges, the render of win equals the render without it, except beyond a row's span
// (extendSpanOf, margin extendMarginOf) where it is the render without it at an end of the span: in front of the camera
// the end on the pixel's side, behind it the end on the other side, at infinity the pixel itself. With Mix below 1 the pixels beyond the spans are mixed with the source where they are (not checked here). A
// transform without an inverse changes nothing. Prints the hashes of the render without Extend Edges and of the pixels
// within the spans with it (to compare with SupportExt before the rule); returns the number of pixels beyond the spans.
template <class PIX>
int
rowsRule(RowsCfg c)
{
    c.extend = 0;
    const std::vector<PIX> off = rowsRender<PIX>(c, c.win);
    c.extend = 1;
    const std::vector<PIX> on = rowsRender<PIX>(c, c.win);
    const OFX::Matrix3x3 H = rowsPixelH(c);
    const OfxRectD s = rowsSrcRect(c);
    const double m = extendMarginOf( c.filter, scaleDownOf(H, s) );
    const double pixelsX = c.rs.x, pixelsY = c.rs.y * rowsFs(c);
    const OfxPointD margin = rowsAcrossX(H, s, pixelsX, pixelsY) ? OfxPointD{ m * pixelsX, 0. } : OfxPointD{ 0., m * pixelsY };
    int wrong = 0, beyond = 0, unchecked = 0;
    std::vector<int> spans;
    for (int y = c.win.y1; y < c.win.y2; ++y) {
        int a = 1, b = 0;
        const bool has = extendSpanOf(H, y, s, margin, &a, &b);
        spans.push_back(has ? a : 1);
        spans.push_back(has ? b : 0);
        for (int x = c.win.x1; x < c.win.x2; ++x) {
            const bool out = has && ( (x < a) || (x > b) );
            int end = x;
            if (out) {
                const OFX::Point3D t = H * OFX::Point3D(x + 0.5, y + 0.5, 1.);
                if (t.z > 0.) {
                    end = (x < a) ? a : b;
                } else if (t.z < 0.) {
                    end = (x < a) ? b : a;
                }
            }
            beyond += (end != x) ? 1 : 0;
            if ( !(c.win.x1 <= end && end < c.win.x2) || ( (end != x) && c.masked && (c.mix != 1.) ) ) {
                ++unchecked;
                continue;
            }
            for (int ch = 0; ch < 4; ++ch) {
                const PIX got = rowsAt(on, c.win, x, y, ch);
                const PIX expected = rowsAt(off, c.win, end, y, ch);
                if ( std::memcmp( &got, &expected, sizeof(PIX) ) != 0 ) {
                    if (++wrong <= 3) {
                        std::printf("FAIL extend edges rows, %s %s: (%d, %d) channel %d is %.9g, not %.9g (span %d %d)\n", c.id,
                                    rowsDepth<PIX>(), x, y, ch, (double)got, (double)expected, has ? a : 1, has ? b : 0);
                    }
                }
            }
        }
    }
    ++gChecks;
    if (wrong) {
        ++gFailures;
        std::printf("FAIL extend edges rows, %s %s: %d wrong values\n", c.id, rowsDepth<PIX>(), wrong);
    }
    const OfxRectI& w = c.win;
    const auto within = [&](int x, int y) {
        const int a = spans[2 * (y - w.y1)], b = spans[2 * (y - w.y1) + 1];

        return (a > b) || ( (a <= x) && (x <= b) );
    };
    std::printf("extend edges rows, %s %s: %d pixels beyond the spans (%d not checked); hash without Extend Edges %016llx, within the "
                "spans with it %016llx\n", c.id, rowsDepth<PIX>(), beyond, unchecked,
                (unsigned long long)hashOf( off, w, [](int, int) { return true; } ), (unsigned long long)hashOf(on, w, within) );

    return beyond;
}

// A tile rendered from the source image of the RoI action's source RoI (enclosed in pixels, within the source) equals
// the tile rendered from the whole source
template <class PIX>
void
rowsTile(const RowsCfg& c,
         const OfxRectI& tile)
{
    const OfxRectI sp = rowsSrcPix(c);
    const double fx = c.par / c.rs.x, fy = 1. / (c.rs.y * rowsFs(c) );
    const OfxRectD roi = { tile.x1 * fx, tile.y1 * fy, tile.x2 * fx, tile.y2 * fy };
    const OfxRectD r = rowsRoI(c, roi);
    const OfxRectI crop = {
        (std::max)( sp.x1, (int)std::floor(r.x1 / fx) ), (std::max)( sp.y1, (int)std::floor(r.y1 / fy) ),
        (std::min)( sp.x2, (int)std::ceil(r.x2 / fx) ), (std::min)( sp.y2, (int)std::ceil(r.y2 / fy) )
    };
    ++gChecks;
    if ( (crop.x1 >= crop.x2) || (crop.y1 >= crop.y2) ) {
        ++gFailures;
        std::printf("FAIL extend edges rows, tile %s (%d %d %d %d): the source RoI (%g %g %g %g) misses the source\n", c.id, tile.x1, tile.y1,
                    tile.x2, tile.y2, r.x1, r.y1, r.x2, r.y2);

        return;
    }
    const double k = rowsMax<PIX>();
    const auto v = [k](int x, int y, int ch) { return rowsRamp(x, y, ch) * k; };
    const std::vector<PIX> whole = rowsRender<PIX>(c, tile, v, sp);
    const std::vector<PIX> part = rowsRender<PIX>(c, tile, v, crop);
    if ( std::memcmp( whole.data(), part.data(), whole.size() * sizeof(PIX) ) != 0 ) {
        ++gFailures;
        std::printf("FAIL extend edges rows, tile %s %s (%d %d %d %d): rendered from the source RoI (%d %d %d %d), it differs\n", c.id,
                    rowsDepth<PIX>(), tile.x1, tile.y1, tile.x2, tile.y2, crop.x1, crop.y1, crop.x2, crop.y2);
    }
}

// Tiles of 13 x 11 pixels rendered separately equal the render of the whole window
template <class PIX>
void
rowsTiled(const RowsCfg& c)
{
    const std::vector<PIX> full = rowsRender<PIX>(c, c.win);
    int diff = 0;
    for (int ty = c.win.y1; ty < c.win.y2; ty += 11) {
        for (int tx = c.win.x1; tx < c.win.x2; tx += 13) {
            const OfxRectI t = { tx, ty, (std::min)(tx + 13, c.win.x2), (std::min)(ty + 11, c.win.y2) };
            const std::vector<PIX> part = rowsRender<PIX>(c, t);
            for (int y = t.y1; y < t.y2; ++y) {
                for (int x = t.x1; x < t.x2; ++x) {
                    for (int ch = 0; ch < 4; ++ch) {
                        const PIX a = rowsAt(full, c.win, x, y, ch), b = rowsAt(part, t, x, y, ch);
                        diff += ( std::memcmp( &a, &b, sizeof(PIX) ) != 0 ) ? 1 : 0;
                    }
                }
            }
        }
    }
    ++gChecks;
    if (diff) {
        ++gFailures;
        std::printf("FAIL extend edges rows, tiled %s: %d values differ from the whole render\n", c.id, diff);
    }
}

// The reference host's samples n of a ramp scene with the inverse transform H, the filter, rendered at render scale 1:
// with Extend Edges, at least minGood of them within tol source pixels (red, green) and 0.5 (alpha); without it, at most
// maxGoodOff (the check bites)
void
rowsReference(const char* id,
              const float (*samples)[5],
              size_t n,
              const OFX::Matrix3x3& H,
              OFX::FilterEnum filter,
              double tol,
              double minGood,
              double maxGoodOff)
{
    OfxRectI win = { INT_MAX, INT_MAX, INT_MIN, INT_MIN };
    for (size_t i = 0; i < n; ++i) {
        win.x1 = (std::min)(win.x1, (int)samples[i][0]);
        win.y1 = (std::min)(win.y1, (int)samples[i][1]);
        win.x2 = (std::max)(win.x2, (int)samples[i][0] + 1);
        win.y2 = (std::max)(win.y2, (int)samples[i][1] + 1);
    }
    const auto ramp = [](int x, int y, int ch) { return (ch == 0) ? x + 0.5 : (ch == 1) ? y + 0.5 : (ch == 2) ? 0. : 1.; };
    int good[2] = { 0, 0 };
    for (int e = 0; e < 2; ++e) {
        RowsCfg c;
        c.id = id;
        c.H = H;
        c.filter = filter;
        c.extend = e;
        const std::vector<float> out = rowsRender<float>(c, win, ramp, OfxRectI{0, 0, 100, 100});
        for (size_t i = 0; i < n; ++i) {
            const int x = (int)samples[i][0], y = (int)samples[i][1];
            good[e] += ( (std::abs(rowsAt(out, win, x, y, 0) - samples[i][2]) <= tol) && (std::abs(rowsAt(out, win, x, y, 1) - samples[i][3]) <= tol) &&
                         (std::abs(rowsAt(out, win, x, y, 3) - samples[i][4]) <= 0.5) ) ? 1 : 0;
        }
    }
    ++gChecks;
    if ( (good[1] < minGood * n) || (good[0] > maxGoodOff * n) ) {
        ++gFailures;
        std::printf("FAIL extend edges rows, reference %s: %d of %d samples within %g source pixels (at least %g), %d without Extend Edges "
                    "(at most %g)\n", id, good[1], (int)n, tol, minGood * n, good[0], maxGoodOff * n);
    }
    std::printf("extend edges rows, reference %s: %d of %d samples within %g source pixels, %d without Extend Edges\n", id, good[1], (int)n,
                tol, good[0]);
}

// The reference host's row spans (kReferenceSpans*): the ramp scene of the inverse transform H (canonical), filter, on a
// 100 x 100 pixel source of pixel aspect ratio par (the output's too), rendered with Extend Edges over the reference's
// bbox box; each row's span is found as the reference's were (the ends of the runs of the row's first and last pixels'
// values), and its extended ends compared: at least minGood of them within a pixel of the reference's
void
rowsReferenceSpans(const char* id,
                   const int box[4],
                   const int (*spans)[3],
                   size_t n,
                   const OFX::Matrix3x3& H,
                   OFX::FilterEnum filter,
                   double par,
                   double minGood)
{
    const OfxRectI win = { box[0], box[1], box[2], box[3] };
    const OfxRectD savedSrcRoD = gSrcRoD;
    gSrcRoD = { 0., 0., 100. * par, 100. };
    RowsCfg c;
    c.id = id;
    c.H = H;
    c.filter = filter;
    c.par = par;
    const auto ramp = [](int x, int y, int ch) { return (ch == 0) ? x + 0.5 : (ch == 1) ? y + 0.5 : (ch == 2) ? 0. : 1.; };
    const std::vector<float> out = rowsRender<float>(c, win, ramp, OfxRectI{0, 0, 100, 100});
    gSrcRoD = savedSrcRoD;
    const int w = win.x2 - win.x1;
    const auto same = [&](int x, int y, int xr) {
        for (int ch = 0; ch < 4; ++ch) {
            if ( rowsAt(out, win, x, y, ch) != rowsAt(out, win, xr, y, ch) ) {
                return false;
            }
        }

        return true;
    };
    int good = 0, total = 0;
    for (size_t i = 0; i < n; ++i) {
        const int y = spans[i][0];
        int a = 0, b = w - 1;
        while ( (a + 1 < w) && same(win.x1 + a + 1, y, win.x1) ) {
            ++a;
        }
        while ( (b - 1 >= 0) && same(win.x1 + b - 1, y, win.x2 - 1) ) {
            --b;
        }
        for (int e = 0; e < 2; ++e) {
            if (spans[i][1 + e] == -10000) {
                continue;
            }
            ++total;
            good += ( std::abs( (win.x1 + (e ? b : a) ) - spans[i][1 + e] ) <= 1 ) ? 1 : 0;
        }
    }
    ++gChecks;
    if (good < minGood * total) {
        ++gFailures;
        std::printf("FAIL extend edges rows, reference spans %s: %d of %d row ends within a pixel (at least %g)\n", id, good, total,
                    minGood * total);
    }
    std::printf("extend edges rows, reference spans %s: %d of %d row ends within a pixel\n", id, good, total);
}

// The parity scenes of the reference host (transform3x3_extend_parity.h): each rendered with Extend Edges over the
// reference's bbox from the same source, the ramp or the step (and the same filter, pixel aspect ratio, Clamp, Black
// Outside, Mix), and compared with the reference's:
// - the ends of the listed rows (found as the reference's were): within a pixel, counted apart where the row crosses the
//   edge beyond the end at a shallow angle (below 45 degrees: the row's step along that edge is the longer, by more than
//   the render's tie kTransform3x3ExtendAxisTie, so that a row at 45 degrees is steep whatever the rounding of the
//   transform's sine and cosine) and where it crosses it steeply, at least minShallow and minSteep; and the sum of their
//   errors in pixels (each at most 8), at most maxError;
// - or the pixel values: within a source pixel (red, green; 0.02 on the step, where Lanczos6 rings by about 0.1, so that
//   the reference host's Clamp shows) and 0.1 (alpha), at least minValues. With Mix, where the pixel is outside the
//   source, the reference host mixes with its source's edge repeated, where OFX's source is transparent black: there the
//   reference value less (1 - Mix) times that edge (alpha 1) is the expected one.
// A scene without thresholds (maxError -1 and minValues 0: nothing to compare) is recorded, not checked. Prints the
// counts (the PR's parity table).
void
rowsParity()
{
    const auto ramp = [](int x, int y, int ch) { return (ch == 0) ? x + 0.5 : (ch == 1) ? y + 0.5 : (ch == 2) ? 0. : 1.; };
    const OfxRectD savedSrcRoD = gSrcRoD;
    for (const ParityScene& p : kParityScenes) {
        // the step: red 1 right of the source's centre and green above it, else 0
        const auto source = [&p, &ramp](int x, int y, int ch) {
            if (!p.step) {
                return ramp(x, y, ch);
            }

            return (ch == 0) ? (x >= p.w / 2 ? 1. : 0.) : (ch == 1) ? (y >= p.h / 2 ? 1. : 0.) : (ch == 2) ? 0. : 1.;
        };
        const double tolerance = p.step ? 0.02 : 1.;
        gSrcRoD = { 0., 0., p.w * p.par, (double)p.h };
        RowsCfg c;
        c.id = p.id;
        c.H = p.pins ? rowsCornerPin(p.pins) : rowsScaleRotation(p.deg, p.sx, p.sy, p.w * p.par / 2., p.h / 2.);
        c.filter = p.filter;
        c.par = p.par;
        c.clamp = p.clamp;
        c.blackOutside = p.blackOutside;
        c.masked = (p.mix != 1.);
        c.mix = p.mix;
        const OfxRectI win = { p.box[0], p.box[1], p.box[2], p.box[3] };
        const std::vector<float> out = rowsRender<float>(c, win, source, OfxRectI{0, 0, p.w, p.h});
        const bool checked = (p.maxError >= 0) || (p.minValues > 0);
        if (checked) {
            ++gChecks;
        }
        if (p.values) {
            int good = 0;
            for (int i = 0; i < p.nValues; ++i) {
                const int x = (int)p.values[i][0], y = (int)p.values[i][1];
                float expected[3] = { p.values[i][2], p.values[i][3], p.values[i][4] };
                if ( (p.mix != 1.) && ( (x < 0) || (x >= p.w) || (y < 0) || (y >= p.h) ) ) {
                    // the OFX model: the source is transparent black there, where the reference host repeats its edge.
                    // This assumes that the output pixel (x, y) is the source pixel (x, y): PAR 1 and the source at the
                    // origin, as in the one Mix scene; a Mix scene at another PAR or offset needs the source pixel under it.
                    const int ex = (std::max)( 0, (std::min)(x, p.w - 1) ), ey = (std::max)( 0, (std::min)(y, p.h - 1) );
                    expected[0] -= (float)( (1. - p.mix) * source(ex, ey, 0) );
                    expected[1] -= (float)( (1. - p.mix) * source(ex, ey, 1) );
                    expected[2] -= (float)(1. - p.mix);
                }
                good += ( (std::abs(rowsAt(out, win, x, y, 0) - expected[0]) <= tolerance) &&
                          (std::abs(rowsAt(out, win, x, y, 1) - expected[1]) <= tolerance) &&
                          (std::abs(rowsAt(out, win, x, y, 3) - expected[2]) <= 0.1) ) ? 1 : 0;
            }
            if ( checked && (good < p.minValues) ) {
                ++gFailures;
                std::printf("FAIL extend edges parity, %s: %d of %d values within a source pixel (at least %d)\n", p.id, good, p.nValues, p.minValues);
            }
            std::printf("extend edges parity, %s: %d of %d values within a source pixel%s\n", p.id, good, p.nValues,
                        checked ? "" : " (recorded, not checked)");
            continue;
        }
        const OFX::Matrix3x3 H = rowsPixelH(c);
        const int w = win.x2 - win.x1;
        const auto same = [&](int x, int y, int xr) {
            for (int ch = 0; ch < 4; ++ch) {
                if ( rowsAt(out, win, x, y, ch) != rowsAt(out, win, xr, y, ch) ) {
                    return false;
                }
            }

            return true;
        };
        // whether the row crosses the edge beyond the end e (the next pixel out is n) at a shallow angle; false if behind
        // the camera. Near ties (the row at 45 degrees, the end beyond a corner on its diagonal) are decided within 1e-9,
        // not by the last bits of H, which differ between libms and with FMA contraction: steep, and the y edge.
        const auto shallowAt = [&](int e, int n, int y, bool* shallow) {
            const OFX::Point3D t = H * OFX::Point3D(e + 0.5, y + 0.5, 1.), u = H * OFX::Point3D(n + 0.5, y + 0.5, 1.);
            if ( !(t.z > 0.) || !(u.z > 0.) ) {
                return false;
            }
            const double fx = t.x / t.z, fy = t.y / t.z, dx = std::abs(u.x / u.z - fx), dy = std::abs(u.y / u.z - fy);
            const double bx = (std::max)(-fx, fx - p.w), by = (std::max)(-fy, fy - p.h);
            const double tie = 1. + OFX::kTransform3x3ExtendAxisTie;
            *shallow = (by >= bx - 1e-9) ? (dy * tie < dx) : (dx * tie < dy);

            return true;
        };
        int good[2] = { 0, 0 }, total[2] = { 0, 0 }, error = 0;
        for (int i = 0; i < p.nSpans; ++i) {
            const int y = p.spans[i][0];
            int a = 0, b = w - 1;
            while ( (a + 1 < w) && same(win.x1 + a + 1, y, win.x1) ) {
                ++a;
            }
            while ( (b - 1 >= 0) && same(win.x1 + b - 1, y, win.x2 - 1) ) {
                --b;
            }
            for (int e = 0; e < 2; ++e) {
                const int ref = p.spans[i][1 + e];
                bool shallow = false;
                if ( (ref == -10000) || !shallowAt(ref, e ? ref + 1 : ref - 1, y, &shallow) ) {
                    continue;
                }
                const int d = std::abs( (win.x1 + (e ? b : a) ) - ref );
                ++total[shallow ? 1 : 0];
                good[shallow ? 1 : 0] += (d <= 1) ? 1 : 0;
                error += (std::min)(d, 8);
            }
        }
        if ( checked && ( (good[1] < p.minShallow) || (good[0] < p.minSteep) || (error > p.maxError) ) ) {
            ++gFailures;
            std::printf("FAIL extend edges parity, %s: shallow ends %d of %d within a pixel (at least %d), steep %d of %d (at least %d), "
                        "error %d (at most %d)\n", p.id, good[1], total[1], p.minShallow, good[0], total[0], p.minSteep, error, p.maxError);
        }
        std::printf("extend edges parity, %s: shallow ends %d of %d within a pixel, steep %d of %d, error %d%s\n", p.id, good[1], total[1],
                    good[0], total[0], error, checked ? "" : " (recorded, not checked)");
    }
    gSrcRoD = savedSrcRoD;
}

// Extend Edges without motion blur, row by row (openfx-supportext#347), on 100 x 100 sources:
// - the reference host's samples (transform3x3_extend_reference.h): the Impulse Transform and CornerPin2D within a
//   source pixel; Cubic and Lanczos6 at the scales 0.8, 0.4 and 2 (which check the margin) within one output pixel
//   (1.25, 2.5 and 0.5 source pixels), and the CornerPin2D whose output crosses the horizon within 3.5 source pixels (an
//   output pixel at its centre): all of them where the reference host gives the plain filtered value (Cubic at the scales
//   0.8 and 0.4), and 85% to 90% where its filters' shapes (Cubic at scale 2, where an output pixel is half a source
//   pixel), its sinc ringing or the horizon differ (with the Cubic group's margin at scale 2 of 2 instead of 2.3, 67%);
//   and at scale 2 all of them within 1 source pixel;
//   without Extend Edges, far fewer (the checks bite);
// - the reference host's row spans at 10, 30, 45 and 75 degrees, with a PAR of 2 and 0.5, and scaled by (2, 1): the
//   axis that the margin widens;
// - the rule, bit for bit (rowsRule), in float, byte and short: Impulse, Box, Cubic and Lanczos4, with Downscale Filtering
//   Off, Exact, Feline and Rows (the plug-ins' default is Exact), also rendered in tiles; at render scale 0.5 and 0.25,
//   PAR 2 and 0.9 and on fielded renders, with margins that widen the source's x (75 and 50 degrees) and its y (30
//   degrees, a CornerPin2D); at 45, -45 and 135 degrees (a tie) and 75 degrees, also fielded, at render scale 0.7,
//   0.3 fielded and PAR 2, with Lanczos6;
//   for flips and quarter turns, a 1-pixel source, masked plug-ins with Mix 1, a static transform with motion blur on, a
//   perspective whose rows cross the horizon, a vanishing point on the source's edge, a CornerPin2D whose source's centre
//   is behind the camera, and transforms without an inverse
//   (a null one, and a degenerate CornerPin), which change nothing (and finish);
// - with Mix 0.5, the pixels beyond the spans are Mix times the extension plus the rest of the source where they are;
// - the RoI: tiles in the wedges rendered from the source image of the RoI action's source RoI equal those rendered from
//   the whole source (rowsTile), also with motion blur on and a static transform; tiles rendered separately equal the
//   whole render (rowsTiled);
// - a source image with a transform attached by the host (kFnOfxPropMatrix2D, the host's concatenation) renders as the
//   same chain without it;
// - the band scene of https://github.com/NatronGitHub/Natron/issues/2417 (a 0.1 source with 0.9 for y >= 85, Cubic): the
//   wedge beyond the right edge below the band is 0.9, where without Extend Edges it is 0.1;
// - with motion blur over a moving transform, Extend Edges changes no pixel.
void
testExtendEdgesRows()
{
    static OfxImageEffectSuiteV1 es = *OFX::Private::gEffectSuite;
    es.clipGetRegionOfDefinition = clipGetRegionOfDefinition;
    es.clipGetImage = clipGetImage;
    es.abort = neverAbort;
    OfxImageEffectSuiteV1* const savedEffectSuite = OFX::Private::gEffectSuite;
    OFX::Private::gEffectSuite = &es;
    const OfxRectD savedSrcRoD = gSrcRoD;
    gSrcRoD = { 0., 0., 100., 100. };
    const OFX::Matrix3x3 rot = rowsRotation(30., 0.8), cp = rowsCornerPin(kCornerPinTo), horizon = rowsCornerPin(kHorizonTo);

    // the reference host's samples
    {
        // the Impulse sets, as x, y, red, green (alpha 1)
        std::vector<std::array<float, 5> > t, c;
        for (const auto& r : kReferenceTransform) {
            t.push_back({ r[0], r[1], r[2], r[3], 1.f });
        }
        for (const auto& r : kReferenceCornerpin) {
            c.push_back({ r[0], r[1], r[2], r[3], 1.f });
        }
        const auto as5 = [](const std::vector<std::array<float, 5> >& v) { return reinterpret_cast<const float (*)[5]>( v.data() ); };
        rowsReference("Impulse transform", as5(t), t.size(), rot, OFX::eFilterImpulse, 1., 1., 0.25);
        rowsReference("Impulse cornerpin", as5(c), c.size(), cp, OFX::eFilterImpulse, 1., 1., 0.3);
#define SX_REFERENCE(name, H, filter, tol, minGood, maxGoodOff) \
    rowsReference(#name, kReference ## name, sizeof(kReference ## name) / sizeof(kReference ## name[0]), H, filter, tol, minGood, maxGoodOff)
        SX_REFERENCE(TransformCubic08, rot, OFX::eFilterCubic, 1.25, 1., 0.7);
        SX_REFERENCE(TransformCubic04, rowsRotation(30., 0.4), OFX::eFilterCubic, 2.5, 0.9, 0.7);
        SX_REFERENCE(TransformCubic2, rowsRotation(30., 2.), OFX::eFilterCubic, 0.5, 0.85, 0.7);
        SX_REFERENCE(TransformCubic2, rowsRotation(30., 2.), OFX::eFilterCubic, 1., 1., 1.);
        SX_REFERENCE(TransformLanczos608, rot, OFX::eFilterLanczos6, 1.25, 0.9, 0.7);
        SX_REFERENCE(TransformLanczos604, rowsRotation(30., 0.4), OFX::eFilterLanczos6, 2.5, 0.9, 0.7);
        SX_REFERENCE(TransformLanczos62, rowsRotation(30., 2.), OFX::eFilterLanczos6, 0.5, 0.9, 0.7);
        SX_REFERENCE(TransformLanczos62, rowsRotation(30., 2.), OFX::eFilterLanczos6, 1., 1., 1.);
        SX_REFERENCE(Horizon, horizon, OFX::eFilterImpulse, 3.5, 0.85, 0.5);
#undef SX_REFERENCE
        // the row spans (the reference host's Bilinear and Cubic give the same ones at 10, 30, 45 and 75 degrees): at 75
        // degrees the margin widens the source's x (with the margin of the source's y, 1% of the ends match). The fitted
        // margin reaches about a pixel further than the reference host's at 10 and 75 degrees: 86% and 82% of the ends
        // there, 99% at 30 degrees. With a pixel aspect ratio of 2 at 40 degrees, and scaled by (2, 1) at 35 degrees, the
        // margin widens x (comparing the steps in canonical units would widen y), with 0.5 at 50 degrees it widens y. At
        // exactly 45 degrees the margin widens y and the reference host's x on this source (y on others): the check only
        // records how far apart they are.
        const struct
        {
            const char* id;
            const int* box;
            const int (*spans)[3];
            size_t n;
            OFX::Matrix3x3 H;
            double par;
            bool bilinear; // Bilinear too (else only Cubic)
            double minGood;
        } spanScenes[] = {
            { "10 degrees", kReferenceSpansBoxRot10, kReferenceSpansRot10, std::size(kReferenceSpansRot10), rowsRotation(10., 1.), 1.,
              true, 0.8 },
            { "30 degrees", kReferenceSpansBoxRot30, kReferenceSpansRot30, std::size(kReferenceSpansRot30), rowsRotation(30., 1.), 1.,
              true, 0.95 },
            { "45 degrees", kReferenceSpansBoxRot45, kReferenceSpansRot45, std::size(kReferenceSpansRot45), rowsRotation(45., 1.), 1.,
              true, 0.15 },
            { "75 degrees", kReferenceSpansBoxRot75, kReferenceSpansRot75, std::size(kReferenceSpansRot75), rowsRotation(75., 1.), 1.,
              true, 0.75 },
            { "PAR 2, 40 degrees", kReferenceSpansBoxPar2Rot40, kReferenceSpansPar2Rot40, std::size(kReferenceSpansPar2Rot40),
              rowsScaleRotation(40., 1., 1., 100., 50.), 2., false, 0.85 },
            { "PAR 0.5, 50 degrees", kReferenceSpansBoxPar05Rot50, kReferenceSpansPar05Rot50, std::size(kReferenceSpansPar05Rot50),
              rowsScaleRotation(50., 1., 1., 25., 50.), 0.5, false, 0.6 },
            { "scaled by (2, 1), 35 degrees", kReferenceSpansBoxAnisoRot35, kReferenceSpansAnisoRot35, std::size(kReferenceSpansAnisoRot35),
              rowsScaleRotation(35., 2., 1., 50., 50.), 1., false, 0.6 },
        };
        for (const auto& r : spanScenes) {
            for (OFX::FilterEnum f : { OFX::eFilterBilinear, OFX::eFilterCubic }) {
                if ( (f == OFX::eFilterBilinear) && !r.bilinear ) {
                    continue;
                }
                char id[128];
                std::snprintf(id, sizeof(id), "%s, filter %d", r.id, (int)f);
                rowsReferenceSpans(id, r.box, r.spans, r.n, r.H, f, r.par, r.minGood);
            }
        }
    }

    // the parity scenes
    rowsParity();

    // the rule, bit for bit
    const OfxRectI tiles[] = { { 86, 50, 106, 70 }, { 0, 90, 30, 106 }, { -8, 20, 8, 60 }, { 96, 96, 106, 106 } };
    for (OFX::FilterDownscaleEnum d : { OFX::eFilterDownscaleOff, OFX::eFilterDownscaleExact, OFX::eFilterDownscaleFeline,
                                        OFX::eFilterDownscaleRows }) {
        for (OFX::FilterEnum f : { OFX::eFilterImpulse, OFX::eFilterBox, OFX::eFilterCubic, OFX::eFilterLanczos4 }) {
            for (const OFX::Matrix3x3& H : { rot, cp, rowsRotation(20., 0.3) }) {
                char id[128];
                std::snprintf(id, sizeof(id), "downscale %d, filter %d, H(0,0) %.3f", (int)d, (int)f, H(0,0));
                RowsCfg c;
                c.id = id;
                c.H = H;
                c.filter = f;
                c.down = d;
                rowsRule<float>(c);
                for (const OfxRectI& t : tiles) {
                    rowsTile<float>(c, t);
                }
            }
        }
    }
    // render scale, PAR, fields
    {
        const struct
        {
            const char* id;
            OfxPointD rs;
            double par;
            bool fielded;
        } geometries[] = {
            { "render scale 0.5", { 0.5, 0.5 }, 1., false }, { "PAR 2", { 1., 1. }, 2., false }, { "fielded", { 1., 1. }, 1., true },
            { "render scale 0.25, PAR 0.9, fielded", { 0.25, 0.25 }, 0.9, true },
        };
        for (const auto& g : geometries) {
            for (OFX::FilterEnum f : { OFX::eFilterImpulse, OFX::eFilterCubic }) {
                // at 75 and 50 degrees the margin widens the source's x (in render pixels, at every render scale, PAR and
                // field), at 30 degrees and with the CornerPin2D its y
                for (const OFX::Matrix3x3& H : { rot, cp, rowsRotation(75., 0.8), rowsRotation(50., 0.8) }) {
                    char id[128];
                    std::snprintf(id, sizeof(id), "%s, filter %d, H(0,0) %.3f", g.id, (int)f, H(0,0));
                    RowsCfg c;
                    c.id = id;
                    c.H = H;
                    c.filter = f;
                    c.rs = g.rs;
                    c.par = g.par;
                    c.fielded = g.fielded;
                    const OfxRectI sp = rowsSrcPix(c);
                    c.win = { sp.x1 - 8, sp.y1 - 8, sp.x2 + 9, sp.y2 + 9 };
                    rowsRule<float>(c);
                    const int w = sp.x2 - sp.x1, h = sp.y2 - sp.y1;
                    rowsTile<float>(c, { sp.x1 + w * 86 / 100, sp.y1 + h / 2, sp.x2 + 6, sp.y1 + h * 70 / 100 });
                    rowsTile<float>(c, { sp.x1, sp.y1 + h * 90 / 100, sp.x1 + w * 3 / 10, sp.y2 + 6 });
                }
            }
        }
    }
    // at 45, -45 and 135 degrees (a tie, to the rounding of the transform), the margin widens y at every render scale,
    // field and PAR, at 75 degrees x, and the RoI holds the spans' ends: the rule, tiles at the source's edges, and
    // one-row tiles at the window's ends (at 75 degrees on a fielded render, some miss the source's x margin if the RoI
    // widens only y; with PAR 2, if the RoI's x margin leaves out the PAR)
    for (double degrees : { 45., -45., 135., 75. }) {
        const struct
        {
            double rs;
            bool fielded;
            double par;
        } geometries[] = { { 1., false, 1. }, { 1., true, 1. }, { 0.7, false, 1. }, { 0.3, true, 1. }, { 1., false, 2. } };
        for (const auto& g : geometries) {
            for (OFX::FilterEnum f : { OFX::eFilterCubic, OFX::eFilterLanczos6 }) {
                char id[128];
                std::snprintf(id, sizeof(id), "%g degrees, render scale %g%s, PAR %g, filter %d", degrees, g.rs, g.fielded ? ", fielded" : "",
                              g.par, (int)f);
                RowsCfg c;
                c.id = id;
                c.H = rowsRotation(degrees, 0.8);
                c.filter = f;
                c.rs = { g.rs, g.rs };
                c.fielded = g.fielded;
                c.par = g.par;
                const OfxRectI sp = rowsSrcPix(c);
                const int w = sp.x2 - sp.x1, h = sp.y2 - sp.y1;
                const int pad = (int)std::ceil( 100. * (std::max)( c.rs.x, c.rs.y ) ) + 8;
                c.win = { sp.x1 - pad, sp.y1 - pad, sp.x2 + pad, sp.y2 + pad };
                rowsRule<float>(c);
                rowsTile<float>(c, { sp.x1 + w * 86 / 100, sp.y1 + h / 2, sp.x2 + 6, sp.y1 + h * 70 / 100 });
                rowsTile<float>(c, { sp.x1, sp.y1 + h * 90 / 100, sp.x1 + w * 3 / 10, sp.y2 + 6 });
                for (int y = c.win.y1; y < c.win.y2; y += 2) {
                    rowsTile<float>(c, { c.win.x1, y, c.win.x1 + 4, y + 1 });
                    rowsTile<float>(c, { c.win.x2 - 4, y, c.win.x2, y + 1 });
                }
            }
        }
    }
    // flips and quarter turns
    for (const OFX::Matrix3x3& H : { OFX::Matrix3x3(-1, 0, 100, 0, 1, 0, 0, 0, 1), OFX::Matrix3x3(0, 1, 10, -1, 0, 100, 0, 0, 1),
                                     OFX::Matrix3x3(-1, 0, 103.3, 0, 1, -5.7, 0, 0, 1), rowsRotation(180., 1.25) }) {
        for (OFX::FilterEnum f : { OFX::eFilterImpulse, OFX::eFilterCubic }) {
            RowsCfg c;
            c.id = "flip or turn";
            c.H = H;
            c.filter = f;
            rowsRule<float>(c);
            rowsTile<float>(c, { 86, 50, 106, 70 });
        }
    }
    // a 1-pixel source, at scale 0.8 and magnified 10 times
    {
        gSrcRoD = { 0., 0., 1., 1. };
        for (OFX::FilterEnum f : { OFX::eFilterImpulse, OFX::eFilterCubic }) {
            RowsCfg c;
            c.id = "1-pixel source";
            c.H = rowsRotation(30., 0.8, 0.5, 0.5);
            c.filter = f;
            c.win = { -6, -6, 7, 7 };
            rowsRule<float>(c);
            c.H = rowsRotation(30., 0.1, 0.5, 0.5);
            c.win = { -12, -12, 13, 13 };
            rowsRule<float>(c);
        }
        gSrcRoD = { 0., 0., 100., 100. };
    }
    // depths
    for (OFX::FilterEnum f : { OFX::eFilterImpulse, OFX::eFilterCubic }) {
        RowsCfg c;
        c.id = "depths";
        c.H = cp;
        c.filter = f;
        rowsRule<unsigned char>(c);
        rowsRule<unsigned short>(c);
        rowsTile<unsigned short>(c, { 80, 30, 90, 60 });
    }
    // masked, Mix 1 and 0.5
    {
        RowsCfg c;
        c.id = "masked, Mix 1";
        c.filter = OFX::eFilterCubic;
        c.masked = true;
        rowsRule<float>(c);
        c.id = "masked, Mix 0.5";
        c.mix = 0.5;
        rowsRule<float>(c);
        // beyond the spans: Mix times the extension (the render with Mix 1) plus (1 - Mix) times the source where they are
        RowsCfg u = c;
        u.mix = 1.;
        const std::vector<float> one = rowsRender<float>(u, c.win), half = rowsRender<float>(c, c.win);
        const OfxRectI sp = rowsSrcPix(c);
        double worst = 0.;
        for (int y = c.win.y1; y < c.win.y2; ++y) {
            for (int x = c.win.x1; x < c.win.x2; ++x) {
                for (int ch = 0; ch < 4; ++ch) {
                    const bool inSource = (sp.x1 <= x) && (x < sp.x2) && (sp.y1 <= y) && (y < sp.y2);
                    const double expected = 0.5 * rowsAt(one, c.win, x, y, ch) + 0.5 * (inSource ? rowsRamp(x, y, ch) : 0.);
                    worst = (std::max)( worst, std::abs( expected - rowsAt(half, c.win, x, y, ch) ) );
                }
            }
        }
        ++gChecks;
        if (worst > 1e-5) {
            ++gFailures;
            std::printf("FAIL extend edges rows, Mix 0.5: %g from Mix times the extension plus the rest of the source\n", worst);
        }
    }
    // one-row tiles, at the window's ends, over every row of the window: the RoI holds the source of the spans' ends where a
    // row's square only touches the source or its margin (rows near the image's vertices)
    for (const OFX::Matrix3x3& H : { rot, cp, rowsRotation(20., 0.3), rowsRotation(30., 0.1) }) {
        for (OFX::FilterEnum f : { OFX::eFilterImpulse, OFX::eFilterCubic }) {
            RowsCfg c;
            c.id = "one-row tiles";
            c.H = H;
            c.filter = f;
            for (int y = c.win.y1; y < c.win.y2; ++y) {
                rowsTile<float>(c, { c.win.x1, y, c.win.x1 + 6, y + 1 });
                rowsTile<float>(c, { c.win.x2 - 6, y, c.win.x2, y + 1 });
            }
        }
    }
    // a static transform with motion blur on: the render has one transform, so the rows extend, and the RoI has them
    for (OFX::FilterEnum f : { OFX::eFilterImpulse, OFX::eFilterCubic }) {
        RowsCfg c;
        c.id = "motion blur on, static";
        c.filter = f;
        c.motionBlur = true;
        ++gChecks;
        if (rowsRule<float>(c) < 1000) {
            ++gFailures;
            std::printf("FAIL extend edges rows, motion blur on, static: the rows don't extend\n");
        }
        for (const OfxRectI& t : tiles) {
            rowsTile<float>(c, t);
        }
    }
    // perspectives: the rows cross the horizon (left of x = -50 is behind the camera), the vanishing point is on the
    // source's edge, and the CornerPin2D whose output crosses the horizon
    {
        RowsCfg c;
        c.id = "behind the camera";
        c.H = OFX::Matrix3x3(1, 0, 0, 0, 1, 0, 0.02, 0, 1);
        c.win = { -120, 0, 60, 40 };
        rowsRule<float>(c);
        rowsTile<float>(c, { -120, 0, -60, 20 });
        // without Extend Edges, the RoI of a tile that is all behind the camera is empty (it asserted in debug builds)
        c.extend = 0;
        const OfxRectD behind = rowsRoI(c, OfxRectD{ -120., 0., -60., 20. });
        ++gChecks;
        if ( !(behind.x1 <= behind.x2) || !(behind.y1 <= behind.y2) ) {
            ++gFailures;
            std::printf("FAIL extend edges rows, behind the camera without Extend Edges: the source RoI (%g %g %g %g)\n", behind.x1, behind.y1,
                        behind.x2, behind.y2);
        }
        c.extend = 1;
        c.id = "a vanishing point on the edge";
        c.H = OFX::Matrix3x3(0, 1, 0, 1, 0, 0, -0.02, 0, 1);
        c.win = { -20, 0, 120, 30 };
        rowsRule<float>(c);
        // a source whose part beyond its w = 0 line maps behind the camera: on row -60 the span is unbounded on the left,
        // and its right end is that of the source's front part
        OFX::Matrix3x3 F(0.46067, -1.4372, 0.51783, 1.56513, -0.49661, -0.27326, -0.01642, -0.01251, 1.);
        c.id = "a source partly behind the camera";
        if ( F.inverse(&c.H) ) {
            c.win = { -320, -62, 0, -57 };
            ++gChecks;
            if (rowsRule<float>(c) == 0) {
                ++gFailures;
                std::printf("FAIL extend edges rows, a source partly behind the camera: no pixel beyond the spans\n");
            }
        }
        c.id = "the horizon's CornerPin2D";
        c.H = horizon;
        c.win = { 0, 0, 110, 110 };
        rowsRule<float>(c);
        rowsTile<float>(c, { 70, 40, 90, 60 });
        // a CornerPin2D whose source's centre is behind the camera (the margin's fallback: s = 1, across the top and
        // bottom edges), and whose rows near the horizon are unbounded on one side
        const double farTo[4][2] = { { 0., 0. }, { 100., 40. }, { 70., 100. }, { 40., 45. } };
        c.id = "a CornerPin2D whose source's centre is behind the camera";
        c.H = rowsCornerPin(farTo);
        c.win = { -10, -10, 115, 115 };
        for (OFX::FilterEnum f : { OFX::eFilterImpulse, OFX::eFilterCubic }) {
            c.filter = f;
            rowsRule<float>(c);
            for (int y = c.win.y1; y < c.win.y2; y += 2) {
                rowsTile<float>(c, { c.win.x1, y, c.win.x1 + 4, y + 1 });
                rowsTile<float>(c, { c.win.x2 - 4, y, c.win.x2, y + 1 });
            }
        }
    }
    // transforms without an inverse: a null one, and three aligned pins; nothing changes, and the render ends
    for (const OFX::Matrix3x3& H : { OFX::Matrix3x3(0, 0, 0, 0, 0, 0, 0, 0, 0), OFX::Matrix3x3(1, 2, 0, 2, 4, 0, 0, 0, 1) }) {
        RowsCfg c;
        c.id = "no inverse";
        c.H = H;
        c.win = { 0, 0, 64, 4 };
        rowsRule<float>(c);
    }
    // tiled renders
    {
        RowsCfg c;
        c.id = "rotation, Cubic";
        c.filter = OFX::eFilterCubic;
        rowsTiled<float>(c);
        c.id = "rotation, Cubic, Exact";
        c.down = OFX::eFilterDownscaleExact;
        rowsTiled<float>(c);
        c.id = "rotation, Cubic, Rows";
        c.down = OFX::eFilterDownscaleRows;
        rowsTiled<float>(c);
        c.id = "rotation by 20 degrees scaled down by 3.3, Impulse, Rows";
        c.H = rowsRotation(20., 0.3);
        c.filter = OFX::eFilterImpulse;
        rowsTiled<float>(c);
        c.H = rot;
        c.id = "cornerpin, Impulse";
        c.H = cp;
        c.filter = OFX::eFilterImpulse;
        c.down = OFX::eFilterDownscaleOff;
        rowsTiled<float>(c);
        c.id = "cornerpin, render scale 0.5, fielded, PAR 2, Cubic";
        c.rs = { 0.5, 0.5 };
        c.fielded = true;
        c.par = 2.;
        c.filter = OFX::eFilterCubic;
        c.win = { -8, -8, 34, 34 };
        rowsTiled<float>(c);
    }
    // a transform attached to the source image by the host: the source is translated by (20, 0) upstream
    {
        RowsCfg c;
        c.id = "the host's concatenation";
        c.H = rowsRotation(30., 0.8, 70., 50.);
        c.filter = OFX::eFilterCubic;
        c.win = { -8, -8, 140, 109 };
        const auto shifted = [](int x, int y, int ch) { return rowsRamp(x - 20, y, ch); };
        for (int e = 0; e < 2; ++e) {
            c.extend = e;
            c.hasSrcMatrix = false;
            gSrcRoD = { 20., 0., 120., 100. };
            const std::vector<float> plain = rowsRender<float>(c, c.win, shifted, OfxRectI{20, 0, 120, 100});
            c.hasSrcMatrix = true;
            c.srcMatrix[2] = 20.;
            const std::vector<float> chained = rowsRender<float>(c, c.win, rowsRamp, OfxRectI{0, 0, 100, 100});
            int diff = 0;
            for (size_t i = 0; i < plain.size(); ++i) {
                diff += (std::abs(plain[i] - chained[i]) > 1e-5f) ? 1 : 0;
            }
            ++gChecks;
            if (diff) {
                ++gFailures;
                std::printf("FAIL extend edges rows, the host's concatenation, Extend Edges %d: %d values differ from the chain\n", e, diff);
            }
        }
        gSrcRoD = { 0., 0., 100., 100. };
    }
    // the band scene
    for (int depth = 0; depth < 2; ++depth) {
        const bool isFloat = (depth == 0);
        const double low = isFloat ? 0.1 : 26., high = isFloat ? 0.9 : 230., unit = isFloat ? 1. : 255.;
        const auto band = [=](int, int y, int ch) { return (ch == 3) ? unit : (y >= 85) ? high : low; };
        int bad = 0, dark = 0;
        for (int e = 0; e < 2; ++e) {
            RowsCfg c;
            c.id = "band";
            c.filter = OFX::eFilterCubic;
            c.extend = e;
            const OfxRectI win = { 72, 94, 99, 99 };
            const std::vector<double> out = isFloat ?
                [&]() { const std::vector<float> v = rowsRender<float>(c, win, band, OfxRectI{0, 0, 100, 100}); return std::vector<double>(v.begin(), v.end()); }() :
                [&]() { const std::vector<unsigned char> v = rowsRender<unsigned char>(c, win, band, OfxRectI{0, 0, 100, 100}); return std::vector<double>(v.begin(), v.end()); }();
            for (size_t i = 0; i < out.size(); i += 4) {
                bad += (e && std::abs(out[i] - high) > 0.05 * unit) ? 1 : 0;
                dark += (!e && std::abs(out[i] - low) <= 0.05 * unit) ? 1 : 0;
            }
        }
        ++gChecks;
        if ( (bad != 0) || (dark == 0) ) {
            ++gFailures;
            std::printf("FAIL extend edges rows, band %s: %d wedge pixels not 0.9 with Extend Edges, %d at 0.1 without\n", isFloat ? "float" : "byte",
                        bad, dark);
        }
    }
    // motion blur over a moving transform: no change
    {
        RowsCfg c;
        c.id = "motion blur";
        c.motionBlur = true;
        c.velocity = 4.;
        c.win = { 60, 40, 109, 109 };
        c.extend = 0;
        const std::vector<float> off = rowsRender<float>(c, c.win);
        c.extend = 1;
        const std::vector<float> on = rowsRender<float>(c, c.win);
        ++gChecks;
        if ( std::memcmp( off.data(), on.data(), off.size() * sizeof(float) ) != 0 ) {
            ++gFailures;
            std::printf("FAIL extend edges rows, motion blur: Extend Edges changes the render\n");
        }
    }
    gSrcRoD = savedSrcRoD;
    OFX::Private::gEffectSuite = savedEffectSuite;
}

#ifdef OFXS_SUPPORT_HAS_TRANSFORM_EDGES
// the RoD action's RoD of the instance of a rows render (render scale 1, PAR 1), enclosed in pixels
OfxRectI
rowsRoD(const RowsCfg& c)
{
    Instance in(c.masked, c.motionBlur, 0, c.extend);
    in.setBool(kParamFilterBlackOutside, c.blackOutside);
    in.mock.params.params[kParamFilterType]->value[0] = (double)c.filter;
    in.setDownscale(c.down);
    in.plugin->inverse = c.H;
    const OfxRectD r = rodOf(in);

    return { (int)std::floor(r.x1), (int)std::floor(r.y1), (int)std::ceil(r.x2), (int)std::ceil(r.y2) };
}

// The number of float values of win that differ between a and b, at the pixels that keep(x, y) selects
template <class K>
int
rowsDiff(const std::vector<float>& a,
         const std::vector<float>& b,
         const OfxRectI& win,
         K keep)
{
    int diff = 0;
    for (int y = win.y1; y < win.y2; ++y) {
        for (int x = win.x1; x < win.x2; ++x) {
            for (int ch = 0; keep(x, y) && ch < 4; ++ch) {
                const float u = rowsAt(a, win, x, y, ch), v = rowsAt(b, win, x, y, ch);
                diff += ( std::memcmp( &u, &v, sizeof(float) ) != 0 ) ? 1 : 0;
            }
        }
    }

    return diff;
}

// The edge clamp of a source RoI (canonical) by a host with the flag that owns the clamp (the documentation of
// kNatronOfxImageEffectHostPropSupportsTransformEdges in ofxNatron.h; Natron's EffectInstance::clampRoIToRoDEdges()):
// the rule of ofxsTransformRoIToNearestEdge, written out. On each side of each axis of rod, where the RoI's near end is
// before that edge plus the strip (stripX or stripY thick, clipped to rod), the RoI gets that strip added; one that
// misses rod on that side, or only touches it, starts at the edge. Keep in step with ofxsTransformRoIToNearestEdge,
// ofxNatron.h and Natron's clampRoIToRoDEdges(). The caller's guards (Natron's clampRoIToSourceEdges(): a null RoI, or
// a null or failed RoD, is left alone) are not modelled: no RoI or RoD here is null.
void
hostClampRoI(const OfxRectD& rod,
             double stripX,
             double stripY,
             OfxRectD* roi)
{
    const auto low = [](double e1, double e2, double size, double* lo, double* hi) {
        const double strip = (std::min)(e1 + size, e2);
        if (*lo < strip) {
            *lo = (*hi <= e1) ? e1 : (std::min)(*lo, e1);
            *hi = (std::max)(*hi, strip);
        }
    };
    const auto high = [&low](double e1, double e2, double size, double* lo, double* hi) {
        double l = -*hi, h = -*lo;
        low(-e2, -e1, size, &l, &h);
        *lo = -h;
        *hi = -l;
    };
    low(rod.x1, rod.x2, stripX, &roi->x1, &roi->x2);
    high(rod.x1, rod.x2, stripX, &roi->x1, &roi->x2);
    low(rod.y1, rod.y2, stripY, &roi->y1, &roi->y2);
    high(rod.y1, rod.y2, stripY, &roi->y1, &roi->y2);
}

// The host's RoD of an upstream node whose forward pixel transform (render scale 1) is m, on the 100 x 100 source: with
// Extend Edges (extend), the bounding box of the source and of its image by m; else (a node with no edge handling) the
// bounding box of that image only
OfxRectD
foldedUpstreamRoD(const double m[9],
                  bool extend = true)
{
    OfxRectD r = { 1e30, 1e30, -1e30, -1e30 };
    if (extend) {
        r = { 0., 0., 100., 100. };
    }
    for (int k = 0; k < 4; ++k) {
        const double x = (k & 1) ? 100. : 0., y = (k & 2) ? 100. : 0., w = m[6] * x + m[7] * y + m[8];
        const double px = (m[0] * x + m[1] * y + m[2]) / w, py = (m[3] * x + m[4] * y + m[5]) / w;
        r.x1 = (std::min)(r.x1, px);
        r.y1 = (std::min)(r.y1, py);
        r.x2 = (std::max)(r.x2, px);
        r.y2 = (std::max)(r.y2, py);
    }

    return r;
}

// The edge handling of folded transforms (openfx-supportext#350), on a 100 x 100 ramp in float, with the source image
// carrying a transform (kFnOfxPropMatrix2D) and a folded edge value (kNatronOfxImageEffectPropTransformEdges) as a host
// that folds them attaches them (SxMock::setImageTransform):
// - on a host that advertises the flag, a folded value 1 or 2 replaces the receiver's own settings: the render equals,
//   bit for bit, the render with the receiver's Black Outside (1) or Extend Edges (2) on and nothing folded, from settings
//   that differ (and render otherwise, so the check bites), also for a plug-in without the Extend Edges param; a folded
//   0 leaves the receiver's own settings. Rotations and a perspective, with Impulse and Cubic, on the host's translation
//   and rotation of the source;
// - on a host without the flag, the image's value is ignored: the render is that of the receiver's own settings;
// - the chain rendered node by node (the upstream node A, an integer translation, rendered into its RoD, then the receiver
//   B on A's image) equals the folded render (B on the source, with A's translation and A's edge value), where the
//   folding is exact (Impulse): A with neither, and B with Black Outside or not, rotated; A with Black Outside, and B
//   without, rotated; A with Extend Edges, and B scaled along the axes (where Extend Edges's rows repeat the edge pixels),
//   without Black Outside (where the folded value changes nothing), and with it inside the image of A's RoD (A's
//   extended region, which B's own Black Outside would leave black in the folded render);
// - the source RoD of a folded Extend Edges is the image's, also with an identity matrix, where the host's RoD of the
//   upstream node (the clip's, larger) differs;
// - with the receiver's own motion blur over a moving transform, a folded Extend Edges extends nothing and a folded
//   Black Outside renders as the receiver's own;
// - tiles of a folded Extend Edges, the source fetched as Natron does (the receiver's RoI mapped by the inverse of the
//   folded matrix), equal the whole render, also with the receiver's own Black Outside on: the RoI action covers what
//   the folded Extend Edges reads. A host with the flag clamps the mapped RoI to the source's edges (hostClampRoI, which
//   is why the RoI action no longer moves it to the nearest edge of the folded node's RoD): no tile that isn't
//   transparent gets no source pixels, also with a rotated upstream node and with nothing folded; and with a folded
//   none whose RoD is only the image of the source, where a clamp by the RoI action against that RoD would give the
//   tiles the wrong edge pixels;
// - where the host owns the clamp, the host's clamp of the RoI that the action leaves is the RoI that the action gives
//   without the flag (its own clamp), Extend Edges's rows included;
// - without the host's flag, the RoI is the same on a host that can attach transforms as on one that can't.
void
testTransformEdges()
{
    static OfxImageEffectSuiteV1 es = *OFX::Private::gEffectSuite;
    es.clipGetRegionOfDefinition = clipGetRegionOfDefinition;
    es.clipGetImage = clipGetImage;
    es.abort = neverAbort;
    OfxImageEffectSuiteV1* const savedEffectSuite = OFX::Private::gEffectSuite;
    OFX::Private::gEffectSuite = &es;
    const OfxRectD savedSrcRoD = gSrcRoD;
    const OfxRectI srcB = { 0, 0, 100, 100 };
    const auto ramp = [](int x, int y, int ch) { return rowsRamp(x, y, ch); };
    const auto all = [](int, int) { return true; };

    // the edge clamp of the RoI action, with Black Outside off and an output RoI whose source RoI misses the source
    // beyond its top right corner, on a host that can transform: without the flag, it is moved to that corner; with it
    // (a host with the flag), it is the mapped RoI as it is when the host clamps it against the source it fetches (which may be that
    // of a fold), i.e. when the host can apply this effect's transform or folds into it (hostClampsRoIToEdges): a
    // masked effect always, blurred or not. Where it can't (a host that can't transform; for an effect that isn't
    // masked, a motion blur or a directional blur in a non-draft render, a transform that can't be inverted), the RoI
    // action still clamps it
    {
        const bool savedCanTransform = OFX::getImageEffectHostDescription()->canTransform;
        gSrcRoD = { 0., 0., 100., 100. };
        const struct
        {
            const char* id;
            bool masked;
            bool motionBlur; // a shutter of 0.5 and Motion Blur 1 (Instance)
            bool directionalBlur;
            bool singular;
            bool hostCanTransform;
            bool hostClamps; // with the flag
        } cases[] = {
            { "transform", false, false, false, false, true, true },
            { "masked", true, false, false, false, true, true },
            { "host can't transform", false, false, false, false, false, false },
            { "masked, host can't transform", true, false, false, false, false, false },
            { "motion blur", false, true, false, false, true, false },
            { "masked, motion blur", true, true, false, false, true, true },
            { "masked, directional blur", true, true, true, false, true, true },
            { "masked, no inverse", true, false, false, true, true, true },
            { "directional blur", false, true, true, false, true, false },
            { "no inverse", false, false, false, true, true, false },
        };
        for (const auto& e : cases) {
            Instance in(e.masked, e.motionBlur);
            in.setBool(kParamFilterBlackOutside, false);
            if (e.directionalBlur) {
                in.setBool(kParamTransform3x3DirectionalBlur, true);
            }
            in.construct(e.masked, e.motionBlur);
            Case c;
            c.id = std::string("transform edges, RoI edge clamp, ") + e.id;
            // the output at (x, y) maps to the source at (x + 200, y + 200), beyond its top right corner (with no
            // inverse, x maps to 200), where Extend Edges's rows (added on a host that can fold Extend Edges) are empty
            c.H = e.singular ? OFX::Matrix3x3(0, 0, 200, 0, 1, 200, 0, 0, 1) : OFX::Matrix3x3(1, 0, 200, 0, 1, 200, 0, 0, 1);
            c.rs = { 1., 1. };
            c.srcPar = c.dstPar = 1.;
            c.filter = OFX::eFilterCubic;
            c.fast = false;
            c.canTransform = e.hostCanTransform;
            c.masked = e.masked;
            c.roi = { 10., 20., 30., 40. };
            for (int flag = 0; flag < 2; ++flag) {
                SxMock::setSupportsTransformEdges(flag != 0);
                const OfxRectD r = actionRoI(in, c, false);
                ++gChecks;
                const bool atEdge = (r.x1 < gSrcRoD.x2) && (r.y1 < gSrcRoD.y2);
                std::printf("%s, host %s the flag: source RoI %g %g %g %g\n", c.id.c_str(), flag ? "with" : "without", r.x1, r.y1, r.x2, r.y2);
                const bool expected = !(flag && e.hostClamps);
                if (atEdge != expected) {
                    ++gFailures;
                    std::printf("FAIL %s, host %s the flag: the source RoI (%g %g %g %g) %s the source's corner\n", c.id.c_str(),
                                flag ? "with" : "without", r.x1, r.y1, r.x2, r.y2, atEdge ? "reaches" : "doesn't reach");
                }
            }
        }
        SxMock::setSupportsTransformEdges(false);
        OFX::getImageEffectHostDescription()->canTransform = savedCanTransform;
    }

    // where the host owns the clamp, the host's clamp of the RoI that the action leaves (hostClampRoI, against
    // the same source RoD) is the RoI that the action gives on a host without the flag, which clamps it itself: Black
    // Outside off and Extend Edges on, so that Extend Edges's rows are in both, on a host that can transform; masked
    // (no mask, Mix 1) or not, at render scales 1 and 1/2, source PARs 1 and 2, with and without the prefilter, for
    // source RoIs inside the source, across an edge, beyond a side or a corner, and rotated across a corner. Where the
    // mapped RoI misses the source beyond Extend Edges's rows (beyond the top right corner, beyond the bottom side), the
    // RoI that the action leaves must also miss it, and differ from its own clamped RoI: a plug-in that still clamps on a
    // host with the flag fails there, RoI by RoI (the clamp is idempotent, so the host's clamp alone can't show it)
    {
        const bool savedCanTransform = OFX::getImageEffectHostDescription()->canTransform;
        gSrcRoD = { 0., 0., 100., 100. };
        const struct
        {
            const char* id;
            OFX::Matrix3x3 H;
            bool misses; // the source RoI misses the source on an axis, also with Extend Edges's rows
        } transforms[] = {
            { "inside", OFX::Matrix3x3(1, 0, 5, 0, 1, 5, 0, 0, 1), false },
            { "across the left edge", OFX::Matrix3x3(1, 0, -25, 0, 1, 30, 0, 0, 1), false },
            { "beyond the right side", OFX::Matrix3x3(1, 0, 200, 0, 1, 30, 0, 0, 1), false }, // the rows reach the edge
            { "beyond the top right corner", OFX::Matrix3x3(1, 0, 200, 0, 1, 200, 0, 0, 1), true },
            { "beyond the bottom side", OFX::Matrix3x3(1, 0, 30, 0, 1, -150, 0, 0, 1), true },
            { "rotated across a corner", rotation(1.2, 30.), false },
        };
        int checked = 0, moved = 0;
        for (int masked = 0; masked < 2; ++masked) {
            Instance in(masked != 0, false, 0, /*extendEdges=*/1);
            in.setBool(kParamFilterBlackOutside, false);
            in.construct(masked != 0);
            for (const auto& t : transforms) {
                for (int k = 0; k < 8; ++k) {
                    Case c;
                    c.H = t.H;
                    c.rs = (k & 1) ? OfxPointD{ 0.5, 0.5 } : OfxPointD{ 1., 1. };
                    c.srcPar = (k & 2) ? 2. : 1.;
                    c.dstPar = 1.;
                    c.filter = OFX::eFilterCubic;
                    c.fast = true;
                    c.canTransform = true;
                    c.masked = (masked != 0);
                    c.roi = { 10., 20., 30., 40. };
                    const bool prefilter = (k & 4) != 0;
                    c.id = std::string("transform edges, host clamp agrees, ") + (masked ? "masked, " : "") + t.id;
                    SxMock::setSupportsTransformEdges(false);
                    const OfxRectD own = actionRoI(in, c, prefilter);
                    SxMock::setSupportsTransformEdges(true);
                    const OfxRectD left = actionRoI(in, c, prefilter);
                    OfxRectD host = left;
                    hostClampRoI(gSrcRoD, 2. * c.srcPar / c.rs.x, 2. / c.rs.y, &host);
                    ++gChecks;
                    ++checked;
                    moved += sameRect(left, host) ? 0 : 1;
                    if (t.misses) {
                        const bool leftMisses = (left.x1 >= gSrcRoD.x2) || (left.x2 <= gSrcRoD.x1) || (left.y1 >= gSrcRoD.y2) ||
                                                (left.y2 <= gSrcRoD.y1);
                        ++gChecks;
                        if ( !leftMisses || sameRect(left, own) ) {
                            ++gFailures;
                            std::printf("FAIL %s, render scale %g, source PAR %g, prefilter %d: the action leaves %g %g %g %g, which "
                                        "%s the source, its own clamp gives %g %g %g %g\n", c.id.c_str(), c.rs.x, c.srcPar,
                                        prefilter ? 1 : 0, left.x1, left.y1, left.x2, left.y2, leftMisses ? "misses" : "reaches",
                                        own.x1, own.y1, own.x2, own.y2);
                        }
                    }
                    if ( !sameRect(host, own) ) {
                        ++gFailures;
                        std::printf("FAIL %s, render scale %g, source PAR %g, prefilter %d: the host's clamp gives %g %g %g %g, the "
                                    "action's own %g %g %g %g\n", c.id.c_str(), c.rs.x, c.srcPar, prefilter ? 1 : 0, host.x1, host.y1,
                                    host.x2, host.y2, own.x1, own.y1, own.x2, own.y2);
                    }
                }
            }
        }
        // the check bites: the host's clamp moves some RoIs that the action left
        ++gChecks;
        if (moved == 0) {
            ++gFailures;
            std::printf("FAIL transform edges, host clamp agrees: the host's clamp moves none of the %d RoIs\n", checked);
        }
        std::printf("transform edges, host clamp agrees: %d RoIs, %d moved by the host's clamp\n", checked, moved);
        SxMock::setSupportsTransformEdges(false);
        OFX::getImageEffectHostDescription()->canTransform = savedCanTransform;
    }

    // the folded value replaces the receiver's own settings, on a host with the flag; it is ignored on a host without it
    {
        const double translated[9] = { 1, 0, 20, 0, 1, 0, 0, 0, 1 };
        const double c = std::cos(0.3), sn = std::sin(0.3);
        const double rotated[9] = { c, -sn, 30, sn, c, -10, 0, 0, 1 };
        struct
        {
            const char* id;
            const double* m;
            OFX::Matrix3x3 H;
            OfxRectI win;
        } const chains[] = {
            { "translated, rotated", translated, rowsRotation(30., 0.8, 70., 50.), { -8, -8, 140, 109 } },
            { "rotated, cornerpin", rotated, rowsCornerPin(kCornerPinTo), { -8, -8, 120, 120 } },
        };
        // the folded value and the receiver's settings (Extend Edges param, -1: none; Black Outside) with it, and the
        // receiver's settings that render the same with nothing folded
        struct
        {
            int folded;
            int extend;
            bool blackOutside;
            int ownExtend;
            bool ownBlackOutside;
        } const cases[] = {
            { 1, 1, false, 1, true },
            { 1, -1, false, -1, true },
            { 2, 0, true, 1, false },
            { 2, -1, true, 1, false },
            { 2, -1, false, 1, false },
            { 0, 1, false, 1, false },
            { 0, 0, true, 0, true },
        };
        for (const auto& ch : chains) {
            // the host's RoD of the upstream node, larger than the image: with Extend Edges, the union of its
            // transformed source and the source (the receiver's folded Extend Edges uses the image's RoD)
            gSrcRoD = foldedUpstreamRoD(ch.m);
            for (OFX::FilterEnum f : { OFX::eFilterImpulse, OFX::eFilterCubic }) {
                for (const auto& t : cases) {
                    char id[128];
                    std::snprintf(id, sizeof(id), "transform edges, %s, filter %d, folded %d, Extend Edges %d, Black Outside %d",
                                  ch.id, (int)f, t.folded, t.extend, (int)t.blackOutside);
                    RowsCfg r;
                    r.id = id;
                    r.H = ch.H;
                    r.filter = f;
                    r.win = ch.win;
                    r.hasSrcMatrix = true;
                    std::copy(ch.m, ch.m + 9, r.srcMatrix);
                    r.extend = t.ownExtend;
                    r.blackOutside = t.ownBlackOutside;
                    SxMock::setSupportsTransformEdges(true);
                    const std::vector<float> own = rowsRender<float>(r, r.win, ramp, srcB);
                    RowsCfg g = r;
                    g.extend = t.extend;
                    g.blackOutside = t.blackOutside;
                    g.folded = t.folded;
                    const std::vector<float> folded = rowsRender<float>(g, g.win, ramp, srcB);
                    g.folded = -1;
                    const std::vector<float> plain = rowsRender<float>(g, g.win, ramp, srcB);
                    // a host without the flag: the receiver's own settings
                    SxMock::setSupportsTransformEdges(false);
                    g.folded = t.folded;
                    const std::vector<float> noFlag = rowsRender<float>(g, g.win, ramp, srcB);
                    const int d = rowsDiff(own, folded, r.win, all), bite = rowsDiff(own, plain, r.win, all);
                    const int n = rowsDiff(plain, noFlag, r.win, all);
                    ++gChecks;
                    if ( (d != 0) || ( (t.folded != 0) && (bite == 0) ) || (n != 0) ) {
                        ++gFailures;
                        std::printf("FAIL %s: %d values differ from the render with the folded setting, %d from the render of the "
                                    "receiver's settings (0: the check doesn't bite), %d differ from it without the host's flag\n", id,
                                    d, bite, n);
                    }
                }
            }
        }
    }

    // an identity matrix with a folded Extend Edges (the upstream nodes cancel out): the receiver extends the image's RoD,
    // not the host's RoD of the upstream node (here larger): the render of the receiver's own Extend Edges on the
    // source, without a transform attached
    {
        const double identity[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        RowsCfg r;
        r.id = "transform edges, identity matrix, folded 2";
        r.H = rowsRotation(30., 0.8);
        r.filter = OFX::eFilterCubic;
        r.extend = 1;
        SxMock::setSupportsTransformEdges(true);
        gSrcRoD = { 0., 0., 100., 100. };
        const std::vector<float> own = rowsRender<float>(r, r.win, ramp, srcB);
        RowsCfg g = r;
        g.extend = 0;
        g.hasSrcMatrix = true;
        std::copy(identity, identity + 9, g.srcMatrix);
        g.folded = 2;
        gSrcRoD = { -30., -20., 130., 120. };
        const std::vector<float> folded = rowsRender<float>(g, g.win, ramp, srcB);
        // the bite: the receiver's own Extend Edges with the upstream RoD as its source RoD
        r.extend = 1;
        const std::vector<float> clipRoD = rowsRender<float>(r, r.win, ramp, srcB);
        const int d = rowsDiff(own, folded, r.win, all), bite = rowsDiff(own, clipRoD, r.win, all);
        ++gChecks;
        if ( (d != 0) || (bite == 0) ) {
            ++gFailures;
            std::printf("FAIL %s: %d values differ from the receiver's own Extend Edges on the image's RoD, %d between that and "
                        "the clip's RoD (0: the check doesn't bite)\n", r.id, d, bite);
        }
    }

    // the receiver's own motion blur, over a moving transform: a folded Extend Edges extends nothing, as the receiver's
    // own (the source stays clamped, testExtendEdgesRows), and a folded Black Outside renders as the receiver's own
    {
        const double translated[9] = { 1, 0, 20, 0, 1, 0, 0, 0, 1 };
        gSrcRoD = foldedUpstreamRoD(translated);
        for (int folded = 1; folded <= 2; ++folded) {
            RowsCfg r;
            char id[96];
            std::snprintf(id, sizeof(id), "transform edges, motion blur, folded %d", folded);
            r.id = id;
            r.H = rowsRotation(30., 0.8, 70., 50.);
            r.filter = OFX::eFilterCubic;
            r.motionBlur = true;
            r.velocity = 4.;
            r.win = { 50, 30, 140, 109 };
            r.hasSrcMatrix = true;
            std::copy(translated, translated + 9, r.srcMatrix);
            r.extend = 0;
            r.blackOutside = (folded == 1);
            SxMock::setSupportsTransformEdges(true);
            const std::vector<float> own = rowsRender<float>(r, r.win, ramp, srcB);
            RowsCfg g = r;
            g.blackOutside = (folded == 2);
            g.folded = folded;
            const std::vector<float> got = rowsRender<float>(g, g.win, ramp, srcB);
            g.folded = -1;
            const std::vector<float> plain = rowsRender<float>(g, g.win, ramp, srcB);
            const int d = rowsDiff(own, got, r.win, all), bite = rowsDiff(own, plain, r.win, all);
            ++gChecks;
            if ( (d != 0) || (bite == 0) ) {
                ++gFailures;
                std::printf("FAIL %s: %d values differ from the receiver's own setting with motion blur, %d without the folded value "
                            "(0: the check doesn't bite)\n", id, d, bite);
            }
        }
    }

    // tiles of a folded Extend Edges, with the source image fetched as Natron fetches it for a folded transform (the
    // receiver's RoI action, mapped to the source by the inverse of the folded matrix, extended to the 2-pixel strip at
    // the source's edge on each axis where it misses the source or overlaps it by less, since the receiver repeats edges, and
    // clipped to the source; the image's RoD is the source's, its bounds the crop): every 13 x 11 tile equals the whole
    // render, the upstream node translated or rotated, with or without the receiver's own Black Outside, with nothing
    // folded, and with a folded none (an upstream node without edge handling, whose RoD, which the RoI action sees, is
    // only the image of the source; the receiver's own edges repeat). The RoI action can't see the folded value, and covers what Extend Edges reads on a host with the flag that
    // can attach transforms; the host does the edge clamp
    {
        const bool savedCanTransform = OFX::getImageEffectHostDescription()->canTransform;
        OFX::getImageEffectHostDescription()->canTransform = true;
        SxMock::setSupportsTransformEdges(true);
        const double ca = std::cos(0.4), sa = std::sin(0.4);
        struct
        {
            const char* id;
            double m[9];
        } const ups[] = {
            { "translated", { 1, 0, 13, 0, 1, 7, 0, 0, 1 } },
            { "rotated", { ca, -sa, 40, sa, ca, -15, 0, 0, 1 } },
        };
        for (const auto& u : ups) {
            const OFX::Matrix3x3 M(u.m[0], u.m[1], u.m[2], u.m[3], u.m[4], u.m[5], u.m[6], u.m[7], u.m[8]);
            OFX::Matrix3x3 Minv;
            M.inverse(&Minv);
            // the folded value, and the receiver's own Black Outside; nothing folded is master's render rule, with this
            // RoI action (widened: the block's host has the flag). All of them repeat the edges: the host clamps
            const struct
            {
                int folded;
                bool blackOutside;
            } cases[] = { { -1, false }, { 2, true }, { 2, false }, { 0, false } };
            for (const auto& cs : cases) {
                const int ownBlackOutside = cs.blackOutside ? 1 : 0;
                char id[128];
                std::snprintf(id, sizeof(id), "transform edges, tiles, upstream %s, folded %d, Black Outside %d", u.id, cs.folded,
                              ownBlackOutside);
                RowsCfg c;
                c.id = id;
                c.H = rowsRotation(25., 0.9, 60., 50.);
                c.filter = OFX::eFilterCubic;
                c.extend = 0;
                c.blackOutside = (ownBlackOutside != 0);
                c.hasSrcMatrix = true;
                std::copy(u.m, u.m + 9, c.srcMatrix);
                c.folded = cs.folded;
                c.hasImgRoD = true;
                c.imgRoD = srcB;
                c.win = { -20, -20, 160, 140 };
                if (cs.folded == 0) {
                    // tiles far enough to miss the folded none's RoD (the bounding box of the rotated source): the RoI
                    // action's own clamp would move their RoIs to its edges, the wrong ones, and their values would differ
                    c.win = { -100, -100, 240, 220 };
                }
                gSrcRoD = foldedUpstreamRoD(u.m, cs.folded != 0);
                const std::vector<float> full = rowsRender<float>(c, c.win, ramp, srcB);
                int diff = 0, tiles = 0, empty = 0;
                for (int ty = c.win.y1; ty < c.win.y2; ty += 11) {
                    for (int tx = c.win.x1; tx < c.win.x2; tx += 13) {
                        const OfxRectI t = { tx, ty, (std::min)(tx + 13, c.win.x2), (std::min)(ty + 11, c.win.y2) };
                        const OfxRectD roi = rowsRoI(c, { (double)t.x1, (double)t.y1, (double)t.x2, (double)t.y2 });
                        OfxRectD m = { 1e30, 1e30, -1e30, -1e30 };
                        for (int corner = 0; corner < 4; ++corner) {
                            const OFX::Point3D p = Minv * OFX::Point3D( (corner & 1) ? roi.x2 : roi.x1, (corner & 2) ? roi.y2 : roi.y1, 1. );
                            m.x1 = (std::min)(m.x1, p.x / p.z);
                            m.x2 = (std::max)(m.x2, p.x / p.z);
                            m.y1 = (std::min)(m.y1, p.y / p.z);
                            m.y2 = (std::max)(m.y2, p.y / p.z);
                        }
                        // the host's clamp (Natron's EffectInstance::clampRoIToSourceEdges()), at scale 1 and PAR 1: a
                        // 2-pixel strip
                        hostClampRoI({ (double)srcB.x1, (double)srcB.y1, (double)srcB.x2, (double)srcB.y2 }, 2., 2., &m);
                        const OfxRectI crop = { (std::max)( srcB.x1, (int)std::floor(m.x1) ), (std::max)( srcB.y1, (int)std::floor(m.y1) ),
                                                (std::min)( srcB.x2, (int)std::ceil(m.x2) ), (std::min)( srcB.y2, (int)std::ceil(m.y2) ) };
                        ++tiles;
                        if ( (crop.x1 >= crop.x2) || (crop.y1 >= crop.y2) ) {
                            // the host gives no image: the tile must be transparent in the whole render
                            bool zero = true;
                            for (int y = t.y1; y < t.y2; ++y) {
                                for (int x = t.x1; x < t.x2; ++x) {
                                    for (int ch = 0; ch < 4; ++ch) {
                                        zero = zero && (rowsAt(full, c.win, x, y, ch) == 0.f);
                                    }
                                }
                            }
                            empty += zero ? 0 : 1;
                            continue;
                        }
                        const std::vector<float> part = rowsRender<float>(c, t, ramp, crop);
                        for (int y = t.y1; y < t.y2; ++y) {
                            for (int x = t.x1; x < t.x2; ++x) {
                                for (int ch = 0; ch < 4; ++ch) {
                                    const float a = rowsAt(full, c.win, x, y, ch), b = rowsAt(part, t, x, y, ch);
                                    diff += ( std::memcmp( &a, &b, sizeof(float) ) != 0 ) ? 1 : 0;
                                }
                            }
                        }
                    }
                }
                ++gChecks;
                if ( (diff != 0) || (empty != 0) ) {
                    ++gFailures;
                    std::printf("FAIL %s: of %d tiles, %d get no source pixels and are not transparent, and %d values differ from "
                                "the whole render\n", id, tiles, empty, diff);
                }
                std::printf("%s: of %d tiles, %d get no source pixels and are not transparent, %d values differ from the whole "
                            "render\n", id, tiles, empty, diff);
            }
        }
        OFX::getImageEffectHostDescription()->canTransform = savedCanTransform;
    }

    // without the host's flag, the RoI is unchanged: on a host that can attach transforms, it is the RoI of a host that
    // can't; with the flag, it is widened (the check bites). A tile beyond the source, Black Outside on
    {
        const bool savedCanTransform = OFX::getImageEffectHostDescription()->canTransform;
        RowsCfg c;
        c.H = rowsRotation(25., 0.9, 60., 50.);
        c.filter = OFX::eFilterCubic;
        c.extend = 0;
        c.blackOutside = true;
        gSrcRoD = { 0., 0., 100., 100. };
        const OfxRectD tile = { 120., 100., 140., 120. };
        OfxRectD r[3]; // no canTransform; canTransform without the flag; canTransform with the flag
        for (int i = 0; i < 3; ++i) {
            OFX::getImageEffectHostDescription()->canTransform = (i > 0);
            SxMock::setSupportsTransformEdges(i == 2);
            r[i] = rowsRoI(c, tile);
        }
        ++gChecks;
        if ( !sameRect(r[0], r[1]) || sameRect(r[1], r[2]) ) {
            ++gFailures;
            std::printf("FAIL transform edges, RoI without the flag: (%g %g %g %g) on a host that can transform, (%g %g %g %g) on one "
                        "that can't, (%g %g %g %g) with the flag\n", r[1].x1, r[1].y1, r[1].x2, r[1].y2, r[0].x1, r[0].y1, r[0].x2,
                        r[0].y2, r[2].x1, r[2].y1, r[2].x2, r[2].y2);
        }
        SxMock::setSupportsTransformEdges(false);
        OFX::getImageEffectHostDescription()->canTransform = savedCanTransform;
    }

    // the chain rendered node by node, where the folding is exact
    {
        const OFX::Matrix3x3 A(1., 0., -13., 0., 1., -7., 0., 0., 1.); // A translates the source by (13, 7)
        const double forwardA[9] = { 1, 0, 13, 0, 1, 7, 0, 0, 1 };
        const OFX::Matrix3x3 rot = rowsRotation(30., 0.8, 63.3, 52.7);
        const OFX::Matrix3x3 scale(1.25, 0., -3.37, 0., 1.25, -2.11, 0., 0., 1.); // B scales down by 0.8
        struct
        {
            const char* id;
            int edgesA; // 0 none, 1 Black Outside, 2 Extend Edges
            OFX::Matrix3x3 B;
            bool blackOutsideB;
            bool insideOnly; // compare only where B's inverse maps the pixel centre into A's RoD
            bool bites; // the render without the folded value differs (else, along the axes, Extend Edges repeats the
                        // edge pixels as B without Black Outside does)
        } const cases[] = {
            { "A none, B rotated", 0, rot, false, false, false },
            { "A none, B rotated with Black Outside", 0, rot, true, false, false },
            { "A Black Outside, B rotated", 1, rot, false, false, true },
            { "A Extend Edges, B scaled", 2, scale, false, false, false },
            { "A Extend Edges, B scaled with Black Outside", 2, scale, true, true, true },
        };
        SxMock::setSupportsTransformEdges(true);
        for (const auto& t : cases) {
            RowsCfg a;
            a.H = A;
            a.extend = (t.edgesA == 2) ? 1 : 0;
            a.blackOutside = (t.edgesA == 1);
            gSrcRoD = { 0., 0., 100., 100. };
            const OfxRectI aWin = rowsRoD(a);
            const std::vector<float> aOut = rowsRender<float>(a, aWin, ramp, srcB);
            RowsCfg b;
            b.id = t.id;
            b.H = t.B;
            b.extend = 0;
            b.blackOutside = t.blackOutsideB;
            gSrcRoD = { (double)aWin.x1, (double)aWin.y1, (double)aWin.x2, (double)aWin.y2 }; // the host's RoD of A
            const OfxRectI win = rowsRoD(b);
            const std::vector<float> nodes = rowsRender<float>(b, win, [&](int x, int y, int ch) { return rowsAt(aOut, aWin, x, y, ch); }, aWin);
            RowsCfg f = b;
            f.hasSrcMatrix = true;
            std::copy(forwardA, forwardA + 9, f.srcMatrix);
            f.folded = t.edgesA;
            const std::vector<float> folded = rowsRender<float>(f, win, ramp, srcB);
            f.folded = 0;
            const std::vector<float> plain = rowsRender<float>(f, win, ramp, srcB);
            int kept = 0;
            const auto keep = [&](int x, int y) {
                const OFX::Point3D p = t.B * OFX::Point3D(x + 0.5, y + 0.5, 1.);

                return !t.insideOnly || ( (aWin.x1 <= p.x) && (p.x < aWin.x2) && (aWin.y1 <= p.y) && (p.y < aWin.y2) );
            };
            for (int y = win.y1; y < win.y2; ++y) {
                for (int x = win.x1; x < win.x2; ++x) {
                    kept += keep(x, y) ? 1 : 0;
                }
            }
            const int d = rowsDiff(nodes, folded, win, keep);
            const int bite = rowsDiff(nodes, plain, win, keep);
            ++gChecks;
            if ( (d != 0) || (t.bites && (bite == 0) ) || (kept == 0) ) {
                ++gFailures;
                std::printf("FAIL transform edges, node by node, %s: %d values differ from the folded render (window %d %d %d %d, %d "
                            "pixels compared), %d from the render without the folded value\n", t.id, d,
                            win.x1, win.y1, win.x2, win.y2, kept, bite);
            }
            std::printf("transform edges, node by node, %s: window %d %d %d %d, %d pixels compared, %d values differ without the "
                        "folded value\n", t.id, win.x1, win.y1, win.x2, win.y2, kept, bite);
        }
    }
    SxMock::setSupportsTransformEdges(false);
    gSrcRoD = savedSrcRoD;
    OFX::Private::gEffectSuite = savedEffectSuite;
}
#endif // OFXS_SUPPORT_HAS_TRANSFORM_EDGES

// an instance of a directional-blur plug-in (eTransform3x3ParamsTypeDirBlur, as DirBlur) with the inverse transform H of
// TestTransform::fetchDirBlur, the Amount, Centered and Motion Blur, and Fading 0
void
setDirBlur(Instance& in,
           const OFX::Matrix3x3& H,
           double amount,
           bool centered,
           double motionBlur)
{
    in.mock.addParam(kParamTransform3x3DirBlurAmount, kOfxParamTypeDouble, V{amount});
    in.mock.addParam(kParamTransform3x3DirBlurCentered, kOfxParamTypeBoolean, V{centered ? 1. : 0.});
    in.mock.addParam(kParamTransform3x3DirBlurFading, kOfxParamTypeDouble, V{0.});
    in.mock.params.params[kParamTransform3x3MotionBlur]->value[0] = motionBlur;
    in.plugin.reset( new TestTransform(in.mock.handle(), false, OFX::Transform3x3Plugin::eTransform3x3ParamsTypeDirBlur) );
    in.plugin->fetchDirBlur();
    in.plugin->inverse = H;
}

// the draft getTransform of an instance, with the edge handling it reports (with OFXS_SUPPORT_HAS_TRANSFORM_EDGES; else 0)
bool
draftTransform(Instance& in,
               double m[9],
               int* edges)
{
    OFX::TransformArguments targs;
    targs.time = 0.;
    targs.renderScale.x = targs.renderScale.y = 1.;
    targs.fieldToRender = OFX::eFieldNone;
    targs.renderQualityDraft = true;
    targs.renderView = 0;
    OFX::Clip* clip = NULL;
    const bool gives = static_cast<OFX::ImageEffect&>(*in.plugin).getTransform(targs, clip, m);
#ifdef OFXS_SUPPORT_HAS_TRANSFORM_EDGES
    *edges = (int)targs.transformEdges;
#else
    *edges = 0;
#endif

    return gives;
}

// the DirBlur transform of the checks: a translation of (6, -4) times the amount, plus 1 in x (fetchDirBlur)
const OFX::Matrix3x3 kDirBlurH(1., 0., 6., 0., 1., -4., 0., 0., 1.);

// The getTransform action of a directional-blur plug-in (Motion Blur 1, as DirBlur's default) in a draft render, which
// the host folds as if there were no blur (#364): the returned matrix is the one the render without blur (Motion Blur 0)
// uses, and the closed form of the plug-in's transform, at the Amount (0.5, 1, also with Centered); and the identity at
// Amount 0, where the effect is the identity (isIdentity). The plug-in's transform is not the identity at amount 0
// (TestTransform::fetchDirBlur): the identity comes from the Amount. The edge handling reported is Black Outside (on in
// Instance), and none at Amount 0. A non-draft render gives no transform (the blur is not one matrix).
void
testGetTransformDirBlur()
{
    const double amounts[] = { 0., 0.5, 1. };
    for (double amount : amounts) {
        for (int centered = 0; centered < 2; ++centered) {
            Instance in(false);
            setDirBlur(in, kDirBlurH, amount, centered != 0, 1.);
            ++gChecks;
            if ( givesTransform(in, kDirBlurH, false) ) {
                ++gFailures;
                std::printf("FAIL getTransform, directional blur, Amount %g, centered %d: a transform in a non-draft render\n",
                            amount, centered);
            }
            double m[9];
            int edges = -1;
            const bool gives = draftTransform(in, m, &edges);
            // the render: the source at Amount 0 (isIdentity), else its single inverse transform with Motion Blur 0
            OFX::IsIdentityArguments iargs;
            iargs.time = 0.;
            iargs.renderScale.x = iargs.renderScale.y = 1.;
            iargs.renderWindow = { 0, 0, 100, 100 };
            iargs.fieldToRender = OFX::eFieldNone;
#ifdef OFX_EXTENSIONS_NUKE
            iargs.view = 0;
#endif
            iargs.isThumbnailRender = false;
            OFX::Clip* identityClip = NULL;
            double identityTime = 0.;
#ifdef OFX_EXTENSIONS_NUKE
            int identityView = 0;
            std::string identityPlane;
            const bool renderIdentity = static_cast<OFX::ImageEffect&>(*in.plugin).isIdentity(iargs, identityClip, identityTime,
                                                                                            identityView, identityPlane);
#else
            const bool renderIdentity = static_cast<OFX::ImageEffect&>(*in.plugin).isIdentity(iargs, identityClip, identityTime);
#endif
            OFX::Matrix3x3 expected;
            expected.setIdentity();
            bool expectedValid = true;
            if (!renderIdentity) {
                in.mock.params.params[kParamTransform3x3MotionBlur]->value[0] = 0.;
                const std::vector<OFX::Matrix3x3> r = in.plugin->renderInverseTransforms();
                expectedValid = (r.size() == 1) && r[0].inverse(&expected);
            }
            // and the closed form of the mock, which shares no code with the render: the inverse of the translation of
            // (6 a + 1, -4 a) at the Amount a, and the identity at 0
            OFX::Matrix3x3 closed;
            closed.setIdentity();
            if (amount != 0.) {
                closed.m[2] = -(6. * amount + 1.);
                closed.m[5] = 4. * amount;
            }
            double err = 0.;
            for (int i = 0; i < 9; ++i) {
                err = (std::max)( err, (std::max)( std::abs(m[i] - expected.m[i]), std::abs(m[i] - closed.m[i]) ) );
            }
#ifdef OFXS_SUPPORT_HAS_TRANSFORM_EDGES
            const int expectedEdges = (amount == 0.) ? (int)OFX::eTransformEdgesNone : (int)OFX::eTransformEdgesBlackOutside;
#else
            const int expectedEdges = 0;
#endif
            ++gChecks;
            if ( (renderIdentity != (amount == 0.)) || !expectedValid || !gives || (err > 1e-12) || (edges != expectedEdges) ) {
                ++gFailures;
                std::printf("FAIL getTransform, directional blur, draft, Amount %g, centered %d: %s a transform, render "
                            "identity %d, max difference %g from the render's or the closed form, edges %d (expected %d)\n", amount, centered,
                            gives ? "gives" : "doesn't give", (int)renderIdentity, err, edges, expectedEdges);
            }
        }
    }
}

#ifdef OFXS_SUPPORT_HAS_TRANSFORM_EDGES
// The draft render of a directional blur, Impulse, Black Outside off, from a 100 x 100 source with the values value, into
// win
template <class Value>
std::vector<float>
renderDirBlur(double amount,
              bool centered,
              const OfxRectI& win,
              Value value)
{
    Instance in(false);
    setDirBlur(in, kDirBlurH, amount, centered, 0.);
    in.mock.params.params[kParamFilterType]->value[0] = (double)OFX::eFilterImpulse;
    in.setBool(kParamFilterBlackOutside, false);
    in.setDownscale(OFX::eFilterDownscaleOff);
    const OfxRectI srcB = { 0, 0, 100, 100 };
    RenderImageOf<float> src( srcB, [](int, int) { return 0; } );
    for (int y = srcB.y1; y < srcB.y2; ++y) {
        for (int x = srcB.x1; x < srcB.x2; ++x) {
            for (int ch = 0; ch < 4; ++ch) {
                src.set( srcB, x, y, ch, (float)value(x, y, ch) );
            }
        }
    }
    RenderImageOf<float> dst( win, [](int, int) { return 0; } );
    gImages[in.mock.clips[kOfxImageEffectOutputClipName].get()] = &dst.props;
    gImages[in.mock.clips[kOfxImageEffectSimpleSourceClipName].get()] = &src.props;
    OFX::RenderArguments args = OFX::RenderArguments();
    args.time = 0.;
    args.renderScale.x = args.renderScale.y = 1.;
    args.renderWindow = win;
    args.fieldToRender = OFX::eFieldNone;
    args.renderQualityDraft = true;
    OfxStatus status = kOfxStatOK;
    try {
        static_cast<OFX::ImageEffect&>(*in.plugin).render(args);
    } catch (const OFX::Exception::Suite& e) {
        status = e.status();
    }
    ++gChecks;
    if (status != kOfxStatOK) {
        ++gFailures;
        std::printf("FAIL directional blur render, Amount %g: %s\n", amount, OFX::mapStatusToString(status) );
    }
    gImages.clear();

    return dst.data;
}

// The draft fold of a directional blur (#364): a chain of a directional blur A (Motion Blur 0) then a rotation B, with
// Amount 0, 0.5 and 1 and Centered off and on, rendered by B from the source with A's draft getTransform attached, as a
// host that folds them does, equals B rendered on A's image (on the source at Amount 0, where the host skips A, which
// is the identity), inside A's image (the fold doesn't crop at A's window)
void
testFoldDirBlur()
{
    static OfxImageEffectSuiteV1 es = *OFX::Private::gEffectSuite;
    es.clipGetRegionOfDefinition = clipGetRegionOfDefinition;
    es.clipGetImage = clipGetImage;
    es.abort = neverAbort;
    OfxImageEffectSuiteV1* const savedEffectSuite = OFX::Private::gEffectSuite;
    OFX::Private::gEffectSuite = &es;
    const OfxRectD savedSrcRoD = gSrcRoD;
    const OfxRectI srcB = { 0, 0, 100, 100 };
    const auto ramp = [](int x, int y, int ch) { return rowsRamp(x, y, ch); };
    const OFX::Matrix3x3 rot = rowsRotation(30., 0.8, 63.3, 52.7);
    for (double amount : { 0., 0.5, 1. }) {
        for (int centered = 0; centered < 2; ++centered) {
            char id[96];
            std::snprintf(id, sizeof(id), "fold, directional blur Amount %g, centered %d, then rotated", amount, centered);
            RowsCfg b;
            b.id = id;
            b.H = rot;
            b.extend = 0;
            b.blackOutside = false;
            const OfxRectI win = { 0, 0, 100, 100 };
            // node by node
            std::vector<float> nodes;
            if (amount == 0.) {
                gSrcRoD = { 0., 0., 100., 100. };
                nodes = rowsRender<float>(b, win, ramp, srcB);
            } else {
                const OfxRectI aWin = { -10, -10, 110, 110 };
                gSrcRoD = { 0., 0., 100., 100. };
                const std::vector<float> a = renderDirBlur(amount, centered != 0, aWin, ramp);
                gSrcRoD = { (double)aWin.x1, (double)aWin.y1, (double)aWin.x2, (double)aWin.y2 };
                nodes = rowsRender<float>(b, win, [&](int x, int y, int ch) { return rowsAt(a, aWin, x, y, ch); }, aWin);
            }
            // folded
            Instance in(false);
            setDirBlur(in, kDirBlurH, amount, centered != 0, 0.);
            double m[9];
            int edges = 0;
            const bool gives = draftTransform(in, m, &edges);
            RowsCfg f = b;
            f.hasSrcMatrix = true;
            std::copy(m, m + 9, f.srcMatrix);
            gSrcRoD = { 0., 0., 100., 100. };
            const std::vector<float> folded = rowsRender<float>(f, win, ramp, srcB);
            const auto insideA = [&](int x, int y) {
                const OFX::Point3D p = rot * OFX::Point3D(x + 0.5, y + 0.5, 1.);

                return (10 <= p.x) && (p.x < 90) && (10 <= p.y) && (p.y < 90);
            };
            const int d = gives ? rowsDiff(nodes, folded, win, insideA) : -1;
            ++gChecks;
            if (d != 0) {
                ++gFailures;
                std::printf("FAIL %s: %s, %d values differ from the chain node by node\n", id,
                            gives ? "gives a transform" : "no transform", d);
            }
        }
    }
    gSrcRoD = savedSrcRoD;
    OFX::Private::gEffectSuite = savedEffectSuite;
}
#endif // OFXS_SUPPORT_HAS_TRANSFORM_EDGES

// The getTransform action (the host's concatenation of the transforms) of an instance with the inverse transform H, for
// every edge setting (Extend Edges without the param, unchecked or checked; Black Outside; at the identity), in draft and
// non-draft renders, and with motion blur:
// - with OFXS_SUPPORT_HAS_TRANSFORM_EDGES (openfx-supportext#350), it gives the transform whatever the edge settings, and
//   reports Black Outside (1), else Extend Edges (2), else none (0), and none at the identity; with motion blur, it gives
//   none in a non-draft render, and the transform in a draft one, as before;
// - without it, it gives no transform when the RoD is extended (Extend Edges checked, Black Outside off, not the
//   identity), also in a draft render, since the host would then use the transformed RoD, and one otherwise;
// - with it, the reported value is none whenever the returned matrix is the identity, also where isIdentity(time) doesn't
//   see it (with the render scale and the PARs applied), with Black Outside or Extend Edges on.
// The reported value doesn't depend on the host's flag (the Support library passes it only to a host that has it).
void
testGetTransformEdges(const OFX::Matrix3x3& H)
{
    struct
    {
        const char* id;
        int extendEdges;
        bool blackOutside;
        bool identity;
        bool motionBlur;
        int edges; // the reported value, with OFXS_SUPPORT_HAS_TRANSFORM_EDGES
    } const cases[] = {
        { "no param", -1, false, false, false, 0 },
        { "unchecked", 0, false, false, false, 0 },
        { "checked", 1, false, false, false, 2 },
        { "no param, Black Outside", -1, true, false, false, 1 },
        { "checked, Black Outside", 1, true, false, false, 1 },
        { "checked, identity", 1, false, true, false, 0 },
        { "Black Outside, identity", 0, true, true, false, 0 },
        { "checked, motion blur", 1, false, false, true, 2 },
        { "Black Outside, motion blur", 0, true, false, true, 1 },
    };
    for (const auto& t : cases) {
        for (int draft = 0; draft < 2; ++draft) {
            Instance in(false, t.motionBlur, 0, t.extendEdges);
            in.setBool(kParamFilterBlackOutside, t.blackOutside);
            in.plugin->identity = t.identity;
            int edges = -1;
            const bool gives = givesTransform(in, H, draft != 0, &edges);
#ifdef OFXS_SUPPORT_HAS_TRANSFORM_EDGES
            const bool expected = !t.motionBlur || draft;
            const int expectedEdges = t.edges;
#else
            const bool expected = (!t.motionBlur || draft) && (t.edges != 2);
            const int expectedEdges = 0;
#endif
            ++gChecks;
            if ( (gives != expected) || (gives && (edges != expectedEdges) ) ) {
                ++gFailures;
                std::printf("FAIL getTransform %s, draft %d: %s a transform, edges %d (expected %d)\n", t.id, draft,
                            gives ? "gives" : "doesn't give", edges, expectedEdges);
            }
        }
    }
    // an identity matrix that isIdentity(time) doesn't see (it says false here): the reported value is none when the
    // returned matrix is a multiple of the identity, whatever the render scale, and with the same PARs; with different
    // PARs, the matrix scales x, and Black Outside is reported
    struct
    {
        const char* id;
        double srcPar;
        double dstPar;
        double renderScale;
        int extendEdges;
        bool identityMatrix; // the returned matrix is the identity
    } const ids[] = {
        { "identity matrix, Black Outside", 1., 1., 1., 0, true },
        { "identity matrix, render scale 0.5, Black Outside", 1., 1., 0.5, 0, true },
        { "identity matrix, PAR 2, Black Outside", 2., 2., 1., 0, true },
        { "identity matrix, PARs 2 and 1, Black Outside", 2., 1., 1., 0, false },
        { "identity matrix, Extend Edges", 1., 1., 1., 1, true },
    };
    for (const auto& t : ids) {
        Instance in(false, false, 0, t.extendEdges);
        in.setBool(kParamFilterBlackOutside, t.extendEdges == 0);
        in.mock.clips[kOfxImageEffectSimpleSourceClipName]->d[kOfxImagePropPixelAspectRatio] = { t.srcPar };
        in.mock.clips[kOfxImageEffectOutputClipName]->d[kOfxImagePropPixelAspectRatio] = { t.dstPar };
        in.plugin->inverse = OFX::Matrix3x3(1., 0., 0., 0., 1., 0., 0., 0., 1.);
        in.plugin->identity = false;
        OFX::TransformArguments targs;
        targs.time = 0.;
        targs.renderScale.x = targs.renderScale.y = t.renderScale;
        targs.fieldToRender = OFX::eFieldNone;
        targs.renderQualityDraft = false;
        targs.renderView = 0;
        OFX::Clip* clip = NULL;
        double m[9];
        const bool gives = static_cast<OFX::ImageEffect&>(*in.plugin).getTransform(targs, clip, m);
        const bool isId = gives && (m[1] == 0.) && (m[2] == 0.) && (m[3] == 0.) && (m[5] == 0.) && (m[6] == 0.) && (m[7] == 0.) &&
                          (m[0] == m[4]) && (m[0] == m[8]);
#ifdef OFXS_SUPPORT_HAS_TRANSFORM_EDGES
        const int edges = (int)targs.transformEdges;
        const bool expected = true;
        const int expectedEdges = t.identityMatrix ? 0 : 1;
#else
        const int edges = 0;
        const bool expected = (t.extendEdges == 0); // Extend Edges declines, isIdentity(time) being false
        const int expectedEdges = 0;
#endif
        ++gChecks;
        if ( (gives != expected) || (gives && ( (isId != t.identityMatrix) || (edges != expectedEdges) ) ) ) {
            ++gFailures;
            std::printf("FAIL getTransform %s: %s a transform, %san identity, edges %d (expected %d)\n", t.id,
                        gives ? "gives" : "doesn't give", isId ? "" : "not ", edges, expectedEdges);
        }
    }
}

// Extend Edges (openfx-misc#534), the opt-in checkbox of Transform3x3DescribeInContextEnd. Its source RoD is
// clipGetRegionOfDefinition's, (0, 0, 4, 4). What it checks:
// - with Extend Edges checked, Black Outside off and a transform that is not the identity (a scale down by 2
//   translated off the source, a rotation by 30 degrees, translated), the RoD is the bounding box of the RoD with it
//   unchecked and of the source RoD (computed here), and differs from both; unmasked and masked (no mask, Mix 1);
// - with Black Outside on, Extend Edges changes no RoD; at the identity (isIdentity), the RoD is the source RoD;
// - a plug-in that didn't opt in (no param) has the RoD of one with Extend Edges unchecked, in every case above:
//   the default changes no RoD (and the render never reads the param);
// - the param is read at the RoD's time (animated);
// - getTransform (testGetTransformEdges): with OFXS_SUPPORT_HAS_TRANSFORM_EDGES, it gives the transform for every
//   setting, in draft and non-draft renders, and reports the effect's edge handling; without it, it gives no transform
//   when the RoD is extended (a host that concatenates would lose it), and one otherwise;
// - the render of the whole extended RoD, rotated, in float and in bytes, with Impulse, Cubic, Keys with Clamp, Lanczos4
//   (no scale down, see below): outside the source, the interpolation of the edge-replicated source
//   (renderExtended);
// - the checkbox is disabled while Black Outside is on: in the constructor (at the timeline's time), and when Black
//   Outside changes (changedParam);
// - Transform3x3DescribeInContextEnd defines it (a Boolean, off by default, that animates) only when asked.
void
testExtendEdges()
{
    static OfxMessageSuiteV2 ms;
    ms.setPersistentMessage = setPersistentMessage;
    ms.clearPersistentMessage = clearPersistentMessage;
    OfxMessageSuiteV2* const saved = OFX::Private::gMessageSuiteV2;
    OFX::Private::gMessageSuiteV2 = &ms;
    static OfxImageEffectSuiteV1 es = *OFX::Private::gEffectSuite;
    es.clipGetRegionOfDefinition = clipGetRegionOfDefinition;
    es.clipGetImage = clipGetImage;
    es.abort = neverAbort;
    OfxImageEffectSuiteV1* const savedEffectSuite = OFX::Private::gEffectSuite;
    OFX::Private::gEffectSuite = &es;
    const OfxRectD srcRoD = { 0., 0., 4., 4. };
    struct
    {
        const char* id;
        OFX::Matrix3x3 H; // canonical inverse transform
    } const transforms[] = {
        { "scale down by 2, translated", OFX::Matrix3x3(2., 0., -8., 0., 2., 0., 0., 0., 1.) },
        { "rotation by 30 degrees, translated", rotation(1., 30.) },
    };
    for (int masked = 0; masked < 2; ++masked) {
        for (const auto& t : transforms) {
            for (int blackOutside = 0; blackOutside < 2; ++blackOutside) {
                OfxRectD rods[3]; // no param, unchecked, checked
                for (int e = -1; e < 2; ++e) {
                    Instance in(masked != 0, false, 0, e);
                    in.setBool(kParamFilterBlackOutside, blackOutside != 0);
                    in.plugin->inverse = t.H;
                    rods[e + 1] = rodOf(in);
                }
                const char* const mode = masked ? "masked" : "unmasked";
                ++gChecks;
                if ( !sameRect(rods[0], rods[1]) ) {
                    ++gFailures;
                    std::printf("FAIL extend edges, %s, %s, Black Outside %d: the RoD without the param (%g %g %g %g) is not the "
                                "one with it unchecked (%g %g %g %g)\n", t.id, mode, blackOutside, rods[0].x1, rods[0].y1, rods[0].x2,
                                rods[0].y2, rods[1].x1, rods[1].y1, rods[1].x2, rods[1].y2);
                }
                OfxRectD expected = rods[1];
                if (!blackOutside) {
                    expected.x1 = (std::min)(rods[1].x1, srcRoD.x1);
                    expected.y1 = (std::min)(rods[1].y1, srcRoD.y1);
                    expected.x2 = (std::max)(rods[1].x2, srcRoD.x2);
                    expected.y2 = (std::max)(rods[1].y2, srcRoD.y2);
                    // the cases bite: the union is neither RoD
                    ++gChecks;
                    if ( sameRect(expected, rods[1]) || sameRect(expected, srcRoD) ) {
                        ++gFailures;
                        std::printf("FAIL extend edges, %s, %s: the transformed RoD contains or is inside the source's\n", t.id, mode);
                    }
                }
                ++gChecks;
                if ( !sameRect(rods[2], expected) ) {
                    ++gFailures;
                    std::printf("FAIL extend edges, %s, %s, Black Outside %d: the RoD (%g %g %g %g) is not (%g %g %g %g)\n", t.id, mode,
                                blackOutside, rods[2].x1, rods[2].y1, rods[2].x2, rods[2].y2, expected.x1, expected.y1, expected.x2,
                                expected.y2);
                }
            }
        }
    }
    // the identity: the source RoD, with or without the param
    for (int e = -1; e < 2; ++e) {
        Instance in(false, false, 0, e);
        in.setBool(kParamFilterBlackOutside, false);
        in.plugin->inverse = OFX::Matrix3x3(1., 0., 0., 0., 1., 0., 0., 0., 1.);
        in.plugin->identity = true;
        const OfxRectD rod = rodOf(in);
        ++gChecks;
        if ( !sameRect(rod, srcRoD) ) {
            ++gFailures;
            std::printf("FAIL extend edges, identity, param %d: the RoD (%g %g %g %g) is not the source's\n", e, rod.x1, rod.y1, rod.x2, rod.y2);
        }
    }
    // the param is read at the RoD's time: animated (the fake host's rate), its value at time 1 is not getValue()'s
    {
        OfxRectD rods[2]; // at time 0: unchecked, checked
        for (int e = 0; e < 2; ++e) {
            Instance in(false, false, 0, e);
            in.setBool(kParamFilterBlackOutside, false);
            in.plugin->inverse = transforms[0].H;
            rods[e] = rodOf(in);
        }
        for (int e = 0; e < 2; ++e) {
            // unchecked at time 0 and checked at time 1, or the reverse
            Instance in(false, false, 0, e);
            in.setBool(kParamFilterBlackOutside, false);
            in.mock.params.params[kParamTransform3x3ExtendEdges]->rate = V{e ? -1. : 1.};
            in.plugin->inverse = transforms[0].H;
            const OfxRectD rod = rodOf(in, 1.);
            ++gChecks;
            if ( !sameRect(rod, rods[1 - e]) ) {
                ++gFailures;
                std::printf("FAIL extend edges, animated: %s at time 1, the RoD (%g %g %g %g) is not (%g %g %g %g)\n",
                            e ? "unchecked" : "checked", rod.x1, rod.y1, rod.x2, rod.y2, rods[1 - e].x1, rods[1 - e].y1,
                            rods[1 - e].x2, rods[1 - e].y2);
            }
        }
    }
    testGetTransformEdges(transforms[1].H);
    // the render of the extended RoD (renderExtended), in float and in bytes: Impulse; Cubic, Natron's default; Keys with
    // Clamp; Lanczos4. Not a scale down: there, ofxsFilterTransformPixel gives no derivative along an axis where the
    // centre is outside the source, so the render doesn't supersample (or prefilter) across the edge, and differs from
    // the render of the padded source near it
    renderExtended<float>(OFX::eFilterImpulse, false);
    renderExtended<unsigned char>(OFX::eFilterImpulse, false);
    for (const auto& f : { std::make_pair(OFX::eFilterCubic, false), std::make_pair(OFX::eFilterKeys, true),
                           std::make_pair(OFX::eFilterLanczos4, false) }) {
        renderExtended<float>(f.first, f.second);
        renderExtended<unsigned char>(f.first, f.second);
    }
    // disabled while Black Outside is on
    {
        Instance in(false, false, 0, 0); // constructed with Black Outside on
        SxMock::Props& props = in.mock.params.params[kParamTransform3x3ExtendEdges]->props;
        const auto enabled = [&props]() { return props.i[kOfxParamPropEnabled][0] != 0; };
        const bool constructedOn = enabled();
        in.setBool(kParamFilterBlackOutside, false);
        OFX::InstanceChangedArgs cargs;
        cargs.reason = OFX::eChangeUserEdit;
        cargs.time = 0.;
        cargs.renderScale.x = cargs.renderScale.y = 1.;
        cargs.isThumbnailRender = false;
        in.plugin->changedParam(cargs, kParamFilterBlackOutside);
        const bool changedOff = enabled();
        in.setBool(kParamFilterBlackOutside, true);
        in.plugin->changedParam(cargs, kParamFilterBlackOutside);
        const bool changedOn = enabled();
        in.setBool(kParamFilterBlackOutside, false);
        in.construct(false);
        const bool constructedOff = enabled();
        ++gChecks;
        if (constructedOn || !changedOff || changedOn || !constructedOff) {
            ++gFailures;
            std::printf("FAIL extend edges, enabled: constructed with Black Outside on %d, then off %d, on %d; constructed with it "
                        "off %d\n", (int)constructedOn, (int)changedOff, (int)changedOn, (int)constructedOff);
        }
        // the constructor reads Black Outside at the timeline's time: on at time 0 (getValue), off at time 1
        static OfxTimeLineSuiteV1 ts = { timeLineGetTime, NULL, NULL };
        OfxTimeLineSuiteV1* const savedTimeLine = OFX::Private::gTimeLineSuite;
        OFX::Private::gTimeLineSuite = &ts;
        gTimeLineTime = 1.;
        in.setBool(kParamFilterBlackOutside, true);
        in.mock.params.params[kParamFilterBlackOutside]->rate = V{-1.};
        in.construct(false);
        ++gChecks;
        if ( !enabled() ) {
            ++gFailures;
            std::printf("FAIL extend edges, enabled: constructed at time 1, with Black Outside off at time 1 and on at time 0, it is "
                        "disabled\n");
        }
        OFX::Private::gTimeLineSuite = savedTimeLine;
        gTimeLineTime = 0.;
    }
    // the describe opt-in
    for (int optIn = 0; optIn < 2; ++optIn) {
        SxMock::Effect mock(NULL);
        OFX::ImageEffectDescriptor desc( mock.handle() );
        const auto params = OFX::Transform3x3Plugin::eTransform3x3ParamsTypeMotionBlur;
        if (optIn) {
            OFX::Transform3x3DescribeInContextEnd(desc, OFX::eContextFilter, NULL, false, params, OFX::eTransform3x3FilteringSincPrefilter,
                                                  OFX::eFilterDownscaleExact, false, true);
        } else {
            OFX::Transform3x3DescribeInContextEnd(desc, OFX::eContextFilter, NULL, false, params, OFX::eTransform3x3FilteringSincPrefilter,
                                                  OFX::eFilterDownscaleExact);
        }
        const auto it = mock.params.params.find(kParamTransform3x3ExtendEdges);
        bool ok = ( it != mock.params.params.end() ) == (optIn != 0);
        if ( ok && optIn ) {
            SxMock::Props& props = it->second->props;
            ok = (it->second->type == kOfxParamTypeBoolean) && (props.i[kOfxParamPropDefault] == std::vector<int>{0}) &&
                 (props.i[kOfxParamPropAnimates] == std::vector<int>{1}) &&
                 (props.s[kOfxPropLabel] == std::vector<std::string>{kParamTransform3x3ExtendEdgesLabel});
        }
        ++gChecks;
        if (!ok) {
            ++gFailures;
            std::printf("FAIL extend edges, describe %s: the param is %s\n", optIn ? "opted in" : "by default",
                        ( it == mock.params.params.end() ) ? "not defined" : "defined, or not a Boolean off by default");
        }
    }
    std::printf("extend edges: the RoD with it checked and unchecked, without the param, with Black Outside, at the identity; "
                "the render, the enabled state and the describe opt-in\n");
    OFX::Private::gMessageSuiteV2 = saved;
    OFX::Private::gEffectSuite = savedEffectSuite;
}

// paramDefine of the fake host (which has none): the param, in the effect's param set, with the props
// that ChoiceParamDescriptor reads
OfxStatus
paramDefine(OfxParamSetHandle paramSet,
            const char* paramType,
            const char* name,
            OfxPropertySetHandle* propertySet)
{
    SxMock::ParamSet* ps = reinterpret_cast<SxMock::ParamSet*>(paramSet);
    std::unique_ptr<SxMock::Param>& p = ps->params[name];
    p.reset(new SxMock::Param);
    p->name = name;
    p->type = paramType;
    p->props.s[kOfxParamPropChoiceOption]; // dimension 0: no option yet
    p->props.s[kOfxParamPropChoiceEnum];
    *propertySet = p->props.handle();

    return kOfxStatOK;
}

// The Downscale Filtering choice (#292, #312): ofxsFilterDescribeParamDownscale describes Off, Exact, Feline
// and Rows, or Off and Exact with eFilterDownscaleSetOffExact (Reformat), in the order of FilterDownscaleEnum
// (their indices are what projects store), with the default given, Off without one. With Off and Exact, a
// Feline or Rows default is Exact.
void
testDescribe()
{
    static OfxParameterSuiteV1 prs = *OFX::Private::gParamSuite;
    prs.paramDefine = paramDefine;
    OFX::Private::gParamSuite = &prs;
    struct
    {
        const char* id;
        int defaultArgs; // 0: none, 1: the default only, 2: both
        OFX::FilterDownscaleEnum def;
        OFX::FilterDownscaleSetEnum set;
        const char* last; // the label and enum of the third option, NULL for none (then Rows is the fourth)
        const char* lastEnum;
        int expectedDefault;
    } const cases[] = {
        { "describe/no default", 0, OFX::eFilterDownscaleOff, OFX::eFilterDownscaleSetAll, "Feline", "feline", OFX::eFilterDownscaleOff },
        { "describe/Feline", 1, OFX::eFilterDownscaleFeline, OFX::eFilterDownscaleSetAll, "Feline", "feline", OFX::eFilterDownscaleFeline },
        { "describe/Off", 1, OFX::eFilterDownscaleOff, OFX::eFilterDownscaleSetAll, "Feline", "feline", OFX::eFilterDownscaleOff },
        { "describe/Exact", 1, OFX::eFilterDownscaleExact, OFX::eFilterDownscaleSetAll, "Feline", "feline", OFX::eFilterDownscaleExact },
        { "describe/Rows", 1, OFX::eFilterDownscaleRows, OFX::eFilterDownscaleSetAll, "Feline", "feline", OFX::eFilterDownscaleRows },
        { "describe/Off-Exact Exact", 2, OFX::eFilterDownscaleExact, OFX::eFilterDownscaleSetOffExact, NULL, NULL, OFX::eFilterDownscaleExact },
        { "describe/Off-Exact Off", 2, OFX::eFilterDownscaleOff, OFX::eFilterDownscaleSetOffExact, NULL, NULL, OFX::eFilterDownscaleOff },
        { "describe/Off-Exact Feline", 2, OFX::eFilterDownscaleFeline, OFX::eFilterDownscaleSetOffExact, NULL, NULL, OFX::eFilterDownscaleExact },
        { "describe/Off-Exact Rows", 2, OFX::eFilterDownscaleRows, OFX::eFilterDownscaleSetOffExact, NULL, NULL, OFX::eFilterDownscaleExact },
    };
    for (const auto& c : cases) {
        SxMock::Effect mock(NULL);
        OFX::ImageEffectDescriptor desc( mock.handle() );
        if (c.defaultArgs == 0) {
            OFX::ofxsFilterDescribeParamDownscale(desc, NULL);
        } else if (c.defaultArgs == 1) {
            OFX::ofxsFilterDescribeParamDownscale(desc, NULL, c.def);
        } else {
            OFX::ofxsFilterDescribeParamDownscale(desc, NULL, c.def, c.set);
        }
        ++gChecks;
        const auto it = mock.params.params.find(kParamFilterDownscale);
        if ( (it == mock.params.params.end()) || (it->second->type != kOfxParamTypeChoice) || (mock.params.params.size() != 1) ) {
            ++gFailures;
            std::printf("FAIL %s: not exactly one Choice param %s\n", c.id, kParamFilterDownscale);
            continue;
        }
        SxMock::Props& props = it->second->props;
        const std::vector<std::string>& options = props.s[kOfxParamPropChoiceOption];
        const char* const labels[] = { "Off", "Exact", c.last, "Rows" };
        const char* const enums[] = { "off", "exact", c.lastEnum, "rows" };
        const size_t n = c.last ? 4 : 2;
        bool ok = (options.size() == n);
        for (size_t k = 0; ok && k < n; ++k) {
            ok = (options[k] == labels[k]);
#ifdef OFX_EXTENSIONS_NATRON
            ok = ok && (props.s[kOfxParamPropChoiceEnum].size() == n) && (props.s[kOfxParamPropChoiceEnum][k] == enums[k]);
#endif
        }
        (void)enums;
        ok = ok && (props.i[kOfxParamPropDefault].size() == 1) && (props.i[kOfxParamPropDefault][0] == c.expectedDefault);
        ok = ok && (props.i[kOfxParamPropAnimates].size() == 1) && (props.i[kOfxParamPropAnimates][0] == 1);
        ++gChecks;
        if (!ok) {
            ++gFailures;
            std::printf("FAIL %s: %d options (third %s), default %d (expected %d)\n", c.id, (int)options.size(),
                        options.size() > 2 ? options[2].c_str() : "-", props.i[kOfxParamPropDefault].empty() ? -1 : props.i[kOfxParamPropDefault][0],
                        c.expectedDefault);
        }
    }
    // Transform3x3DescribeInContextEnd, with the sinc filters: its default reaches the choice (Feline), and without
    // one the choice defaults to Off
    struct
    {
        const char* id;
        bool feline; // pass eFilterDownscaleFeline, else no default
        int expectedDefault;
    } const ends[] = {
        { "describe/Transform3x3 sinc Feline", true, OFX::eFilterDownscaleFeline },
        { "describe/Transform3x3 no default", false, OFX::eFilterDownscaleOff },
    };
    for (const auto& e : ends) {
        SxMock::Effect mock(NULL);
        OFX::ImageEffectDescriptor desc( mock.handle() );
        const auto params = OFX::Transform3x3Plugin::eTransform3x3ParamsTypeMotionBlur;
        const auto filtering = OFX::eTransform3x3FilteringSincPrefilter;
        if (e.feline) {
            OFX::Transform3x3DescribeInContextEnd(desc, OFX::eContextFilter, NULL, false, params, filtering, OFX::eFilterDownscaleFeline);
        } else {
            OFX::Transform3x3DescribeInContextEnd(desc, OFX::eContextFilter, NULL, false, params, filtering);
        }
        const auto it = mock.params.params.find(kParamFilterDownscale);
        const bool ok = (it != mock.params.params.end()) && (it->second->props.i[kOfxParamPropDefault].size() == 1) &&
                        (it->second->props.i[kOfxParamPropDefault][0] == e.expectedDefault);
        ++gChecks;
        if (!ok) {
            ++gFailures;
            std::printf("FAIL %s: Downscale Filtering's default is not %d\n", e.id, e.expectedDefault);
        }
    }
    std::printf("describe: Downscale Filtering with Off, Exact, Feline and Rows, and with Off and Exact; Transform3x3 with the "
                "sinc filters, with Feline and without a default\n");
}

// The source RoI of fielded renders, with or without Extend Edges (openfx-supportext#363):
// - the filter's support is in field lines: tiles of a fielded Lanczos6 render, Black Outside off and on, rendered from
//   the source image of the RoI action's source RoI equal those rendered from the whole source (rowsTile);
// - a larger support never gives fewer source pixels: for the filters in the order of their support (Impulse,
//   Bilinear, Keys, Lanczos4, Lanczos6), the source RoI clipped to the source RoD and enclosed in pixels (unfielded and
//   fielded) contains the previous filter's, for tiles all over the output, including those beyond the source's edges
//   whose RoI is the edge strip (ofxsTransformRoIToNearestEdge), and, magnified 20 times, tiles whose RoI is thinner
//   than the strip.
void
testFieldedSupportRoI()
{
    static OfxImageEffectSuiteV1 es = *OFX::Private::gEffectSuite;
    es.clipGetRegionOfDefinition = clipGetRegionOfDefinition;
    es.clipGetImage = clipGetImage;
    es.abort = neverAbort;
    OfxImageEffectSuiteV1* const savedEffectSuite = OFX::Private::gEffectSuite;
    OFX::Private::gEffectSuite = &es;
    const OfxRectD savedSrcRoD = gSrcRoD;
    gSrcRoD = { 0., 0., 100., 100. };
    // fielded Lanczos6 tiles, without Extend Edges
    for (const OFX::Matrix3x3& H : { OFX::Matrix3x3(1, 0, 0.3, 0, 1, 0.25, 0, 0, 1), rowsRotation(30., 1.), rowsRotation(10., 1.6) }) {
        for (int bo = 0; bo < 2; ++bo) {
            for (const double rs : { 1., 0.5 }) {
                char id[128];
                std::snprintf(id, sizeof(id), "fielded Lanczos6, Black Outside %d, render scale %g, H(0,0) %.3f", bo, rs, H(0,0));
                RowsCfg c;
                c.id = id;
                c.H = H;
                c.filter = OFX::eFilterLanczos6;
                c.extend = -1;
                c.blackOutside = (bo != 0);
                c.rs = { rs, rs };
                c.fielded = true;
                // all over the output (with Black Outside, those whose source RoI meets the source: the others are black)
                const OfxRectI sp = rowsSrcPix(c);
                for (int y = sp.y1 - 4; y < sp.y2 + 4; y += 3) {
                    for (int x = sp.x1 - 4; x < sp.x2 + 4; x += 7) {
                        const double fx = c.par / c.rs.x, fy = 1. / (c.rs.y * rowsFs(c) );
                        const OfxRectD r = rowsRoI( c, OfxRectD{ x * fx, y * fy, (x + 4) * fx, (y + 1) * fy } );
                        if ( c.blackOutside && !( (r.x1 < gSrcRoD.x2) && (r.x2 > gSrcRoD.x1) && (r.y1 < gSrcRoD.y2) && (r.y2 > gSrcRoD.y1) ) ) {
                            continue;
                        }
                        rowsTile<float>(c, { x, y, x + 4, y + 1 });
                    }
                }
            }
        }
    }
    // a larger support never gives fewer source pixels
    {
        const OFX::FilterEnum filters[] = { OFX::eFilterImpulse, OFX::eFilterBilinear, OFX::eFilterKeys, OFX::eFilterLanczos4,
                                            OFX::eFilterLanczos6 };
        int shrinks = 0, n = 0;
        // (the inverse transform, and the tile's size: magnified 20 times, about the source's corner (0, 100), tiles of 7 x 7
        // output pixels have RoIs thinner than the edge strip, inside the source near its edges, or reaching past them)
        const struct
        {
            OFX::Matrix3x3 H;
            int tw, th;
        } scenes[] = {
            { rowsRotation(30., 1.), 17, 13 }, { rowsRotation(75., 1.), 17, 13 }, { rowsRotation(30., 2.), 17, 13 },
            { rowsRotation(30., 0.5), 17, 13 }, { OFX::Matrix3x3(1, 0, 130., 0, 1, -0.4, 0, 0, 1), 17, 13 },
            { OFX::Matrix3x3(0.05, 0, -2., 0, 0.05, 97., 0, 0, 1), 7, 7 },
        };
        for (const auto& sc : scenes) {
            const OFX::Matrix3x3& H = sc.H;
            for (const double rs : { 1., 0.5, 0.3 }) {
                for (const double par : { 1., 2. }) {
                    for (int ty = -60; ty < 170; ty += sc.th) {
                        for (int tx = -60; tx < 170; tx += sc.tw) {
                            OfxRectI previous[2] = { { 0, 0, 0, 0 }, { 0, 0, 0, 0 } };
                            for (size_t i = 0; i < sizeof(filters) / sizeof(filters[0]); ++i) {
                                RowsCfg c;
                                c.H = H;
                                c.filter = filters[i];
                                c.extend = -1;
                                c.rs = { rs, rs };
                                c.par = par;
                                gSrcRoD = { 0., 0., 100. * par, 100. };
                                const OfxRectD roi = { tx * par / rs, ty / rs, (tx + sc.tw) * par / rs, (ty + sc.th) / rs };
                                const OfxRectD a = rowsRoI(c, roi);
                                const OfxRectD r = { (std::max)(a.x1, gSrcRoD.x1), (std::max)(a.y1, gSrcRoD.y1), (std::min)(a.x2, gSrcRoD.x2),
                                                     (std::min)(a.y2, gSrcRoD.y2) };
                                for (int f = 0; f < 2; ++f) {
                                    // enclosed in the pixels of an unfielded (f = 0) and a fielded (f = 1) render
                                    const double fx = par / rs, fy = (f ? 2. : 1.) / rs;
                                    const bool empty = !(r.x1 < r.x2) || !(r.y1 < r.y2);
                                    const OfxRectI p = empty ? OfxRectI{ 0, 0, 0, 0 } :
                                                       OfxRectI{ (int)std::floor(r.x1 / fx), (int)std::floor(r.y1 / fy), (int)std::ceil(r.x2 / fx),
                                                                 (int)std::ceil(r.y2 / fy) };
                                    const OfxRectI& q = previous[f];
                                    if ( (i > 0) && (q.x1 < q.x2) && (q.y1 < q.y2) &&
                                         ( (p.x1 > q.x1) || (p.y1 > q.y1) || (p.x2 < q.x2) || (p.y2 < q.y2) ) ) {
                                        if (++shrinks <= 3) {
                                            std::printf("FAIL source RoI, tile (%d, %d), render scale %g, PAR %g, H(0,0) %.3f, %s: filter %d gives "
                                                        "the pixels (%d %d %d %d), filter %d (%d %d %d %d)\n", tx, ty, rs, par, H(0,0),
                                                        f ? "fielded" : "unfielded", (int)filters[i], p.x1, p.y1, p.x2, p.y2, (int)filters[i - 1],
                                                        q.x1, q.y1, q.x2, q.y2);
                                        }
                                    }
                                    previous[f] = p;
                                }
                                ++n;
                            }
                        }
                    }
                }
            }
        }
        ++gChecks;
        if (shrinks) {
            ++gFailures;
            std::printf("FAIL source RoI: %d of %d RoIs give fewer source pixels than with a smaller support\n", shrinks, n);
        }
        std::printf("source RoI: %d RoIs, %d give fewer source pixels than with a smaller support\n", n, shrinks);
    }
    gSrcRoD = savedSrcRoD;
    OFX::Private::gEffectSuite = savedEffectSuite;
}

} // namespace

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    // the source RoD for every test (the RoI action reads it with Black Outside off, or on a host with the flag of the
    // edge handling of folded transforms, testTransformEdges), so that a RoI that reads it unexpectedly fails a check
    // rather than calling a null function
    static OfxImageEffectSuiteV1 es = *OFX::Private::gEffectSuite;
    es.clipGetRegionOfDefinition = clipGetRegionOfDefinition;
    OFX::Private::gEffectSuite = &es;
    testDescribe();
    testByHand();
    testCases();
    testRenderUnknownFilter();
    testExtendEdges();
    testExtendEdgesRows();
    testGetTransformDirBlur();
#ifdef OFXS_SUPPORT_HAS_TRANSFORM_EDGES
    testFoldDirBlur();
    testTransformEdges();
#endif
    testFieldedSupportRoI();
    std::printf("transform3x3 roi: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
