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
// - Feline (#292): its reach (ofxsFilterPrefilterFelineReach) less R, written out here from its spec:
//   max(R w, w + rho + R + ceil(4 c r)) - R per axis, c = 0.39055, rho the filter's reconstruction (its
//   sigma_recon / c), r = max(sqrt(min(wx, wy)^2 + rho^2), 2 (|w| + rho) / 17);
// - the canTransform rule (#282): on a host that can attach a transform to the source image
//   (kFnOfxImageEffectCanTransform) and with no mask, half a source pixel more on each side; masked
//   effects, and hosts without canTransform, keep the rule above;
// - Prefilter off, or a filter without a kernel (Impulse), adds nothing, whatever canTransform.
// The cases vary the render scale, both PARs, canTransform, the mask, Exact and Feline, the filter (Cubic,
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
// Prints one line per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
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

private:
    bool getInverseTransformCanonical(double time,
                                      int /*view*/,
                                      double /*amount*/,
                                      bool invert,
                                      OFX::Matrix3x3* invtransform) const OVERRIDE
    {
        OFX::Matrix3x3 H = inverse;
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
    in.setDownscale(!prefilter ? OFX::eFilterDownscaleOff : c.fast ? OFX::eFilterDownscaleFeline : OFX::eFilterDownscaleExact);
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
        const OfxPointD w = OFX::ofxsFilterPrefilterWidthsBound(Hp, px);
        // source pixels beyond R: the exact prefilter's R (w - 1), or Feline's reach less R
        double ex = R * (w.x - 1.);
        double ey = R * (w.y - 1.);
        if (c.fast) {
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
    } const cases[] = {
        // Exact: R (w - 1)
        { "hand/cubic", OFX::eFilterCubic, false, false, { 1. * 4, 3. * 4 } },
        { "hand/keys", OFX::eFilterKeys, false, false, { 2. * 4, 6. * 4 } },
        // canTransform: and half a source pixel
        { "hand/cubic/canTransform", OFX::eFilterCubic, false, true, { 1.5 * 4, 3.5 * 4 } },
        { "hand/keys/canTransform", OFX::eFilterKeys, false, true, { 2.5 * 4, 6.5 * 4 } },
        // Feline: its reach (handFeline), more than R (w - 1)
        { "hand/cubic/feline", OFX::eFilterCubic, true, false, { handFeline(OFX::eFilterCubic, 2.) * 4, handFeline(OFX::eFilterCubic, 4.) * 4 } },
        { "hand/keys/feline", OFX::eFilterKeys, true, false, { handFeline(OFX::eFilterKeys, 2.) * 4, handFeline(OFX::eFilterKeys, 4.) * 4 } },
        { "hand/keys/feline/canTransform", OFX::eFilterKeys, true, true, { (handFeline(OFX::eFilterKeys, 2.) + 0.5) * 4,
                                                                            (handFeline(OFX::eFilterKeys, 4.) + 0.5) * 4 } },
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
        { kParamFilterDownscale, (int)OFX::eFilterDownscaleFeline + 1, "Unknown downscale filtering" },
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
    // writes the whole window (#327)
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
            gPersistentMessage.clear();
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

// Extend Edges's span of output row y (the rule of Transform3x3ProcessorBase::setExtendEdges, measured on the reference
// host), written out here by brute force: the output pixels x whose centre the inverse transform H (output to source
// pixels, canonical here) maps into the source [0, w] x [0, h], or a corner of whose square into it widened by marginY in y,
// in front of the camera; false if none
bool
extendSpanOf(const OFX::Matrix3x3& H,
             int y,
             double w,
             double h,
             double marginY,
             int* x1,
             int* x2)
{
    const auto inside = [&](double px, double py, double m) {
        const OFX::Point3D t = H * OFX::Point3D(px, py, 1.);
        if ( !(t.z > 0.) ) {
            return false;
        }
        const double sx = t.x / t.z, sy = t.y / t.z;

        return (0. <= sx) && (sx <= w) && (-m <= sy) && (sy <= h + m);
    };
    bool any = false;
    for (int x = -400; x < 600; ++x) {
        const bool in = inside(x + 0.5, y + 0.5, 0.) || inside(x, y, marginY) || inside(x + 1, y, marginY) ||
                        inside(x, y + 1, marginY) || inside(x + 1, y + 1, marginY);
        if (in) {
            if (!any) {
                *x1 = x;
            }
            *x2 = x;
            any = true;
        }
    }

    return any;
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
                if ( extendSpanOf(in.plugin->inverse, y, 4., 4., 0., &a, &b) && ( (x < a) || (x > b) ) ) {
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
// with the inverse transform H: whether it gives a transform
bool
givesTransform(Instance& in,
               const OFX::Matrix3x3& H,
               bool draft)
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

    return static_cast<OFX::ImageEffect&>(*in.plugin).getTransform(targs, clip, m);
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

// The reference host's samples (openfx-supportext#347), its Transform and CornerPin2D with Black Outside off and Impulse, of
// a 100 x 100 ramp source: red = source x + 0.5, green = source y + 0.5 (in source pixels): the output pixel (x, y), the
// red and the green it measured there, outside the transformed image. kReferenceTransform: the wedges right of and above
// the image, and five sample rows, of a rotation by 30 degrees with a scale of 0.8 about (50, 50); kReferenceCornerpin:
// every 4th sampled row of a CornerPin2D from (0, 0), (100, 0), (100, 100), (0, 100) to (10, 5), (90, 20), (70, 80),
// (25, 95).
const float kReferenceTransform[][4] = {
    { 86, 50, 89.5f, 27.5f }, { 88, 50, 91.5f, 26.5f }, { 90, 50, 94.5f, 25.5f }, { 92, 50, 96.5f, 23.5f },
    { 94, 50, 98.5f, 22.5f }, { 96, 50, 99.5f, 22.5f }, { 98, 50, 99.5f, 22.5f }, { 100, 50, 99.5f, 22.5f },
    { 102, 50, 99.5f, 22.5f }, { 104, 50, 99.5f, 22.5f }, { 86, 55, 92.5f, 33.5f }, { 88, 55, 95.5f, 31.5f },
    { 90, 55, 97.5f, 30.5f }, { 92, 55, 99.5f, 29.5f }, { 94, 55, 99.5f, 29.5f }, { 96, 55, 99.5f, 29.5f },
    { 98, 55, 99.5f, 29.5f }, { 100, 55, 99.5f, 29.5f }, { 102, 55, 99.5f, 29.5f }, { 104, 55, 99.5f, 29.5f },
    { 86, 60, 96.5f, 38.5f }, { 88, 60, 98.5f, 37.5f }, { 90, 60, 99.5f, 36.5f }, { 92, 60, 99.5f, 36.5f },
    { 94, 60, 99.5f, 36.5f }, { 96, 60, 99.5f, 36.5f }, { 98, 60, 99.5f, 36.5f }, { 100, 60, 99.5f, 36.5f },
    { 102, 60, 99.5f, 36.5f }, { 104, 60, 99.5f, 36.5f }, { 86, 65, 99.5f, 43.5f }, { 88, 65, 99.5f, 43.5f },
    { 90, 65, 99.5f, 43.5f }, { 92, 65, 99.5f, 43.5f }, { 94, 65, 99.5f, 43.5f }, { 96, 65, 99.5f, 43.5f },
    { 98, 65, 99.5f, 43.5f }, { 100, 65, 99.5f, 43.5f }, { 102, 65, 99.5f, 43.5f }, { 104, 65, 99.5f, 43.5f },
    { 86, 70, 99.5f, 51.5f }, { 88, 70, 99.5f, 51.5f }, { 90, 70, 99.5f, 51.5f }, { 92, 70, 99.5f, 51.5f },
    { 94, 70, 99.5f, 51.5f }, { 96, 70, 99.5f, 51.5f }, { 98, 70, 99.5f, 51.5f }, { 100, 70, 99.5f, 51.5f },
    { 102, 70, 99.5f, 51.5f }, { 104, 70, 99.5f, 51.5f }, { 86, 75, 99.5f, 58.5f }, { 88, 75, 99.5f, 58.5f },
    { 90, 75, 99.5f, 58.5f }, { 92, 75, 99.5f, 58.5f }, { 94, 75, 99.5f, 58.5f }, { 96, 75, 99.5f, 58.5f },
    { 98, 75, 99.5f, 58.5f }, { 100, 75, 99.5f, 58.5f }, { 102, 75, 99.5f, 58.5f }, { 104, 75, 99.5f, 58.5f },
    { 86, 80, 99.5f, 65.5f }, { 88, 80, 99.5f, 65.5f }, { 90, 80, 99.5f, 65.5f }, { 92, 80, 99.5f, 65.5f },
    { 94, 80, 99.5f, 65.5f }, { 96, 80, 99.5f, 65.5f }, { 98, 80, 99.5f, 65.5f }, { 100, 80, 99.5f, 65.5f },
    { 102, 80, 99.5f, 65.5f }, { 104, 80, 99.5f, 65.5f }, { 86, 85, 99.5f, 72.5f }, { 88, 85, 99.5f, 72.5f },
    { 90, 85, 99.5f, 72.5f }, { 92, 85, 99.5f, 72.5f }, { 94, 85, 99.5f, 72.5f }, { 96, 85, 99.5f, 72.5f },
    { 98, 85, 99.5f, 72.5f }, { 100, 85, 99.5f, 72.5f }, { 102, 85, 99.5f, 72.5f }, { 104, 85, 99.5f, 72.5f },
    { 86, 90, 99.5f, 79.5f }, { 88, 90, 99.5f, 79.5f }, { 90, 90, 99.5f, 79.5f }, { 92, 90, 99.5f, 79.5f },
    { 94, 90, 99.5f, 79.5f }, { 96, 90, 99.5f, 79.5f }, { 98, 90, 99.5f, 79.5f }, { 100, 90, 99.5f, 79.5f },
    { 102, 90, 99.5f, 79.5f }, { 104, 90, 99.5f, 79.5f }, { 86, 95, 99.5f, 87.5f }, { 88, 95, 99.5f, 87.5f },
    { 90, 95, 99.5f, 87.5f }, { 92, 95, 99.5f, 87.5f }, { 94, 95, 99.5f, 87.5f }, { 96, 95, 99.5f, 87.5f },
    { 98, 95, 99.5f, 87.5f }, { 100, 95, 99.5f, 87.5f }, { 102, 95, 99.5f, 87.5f }, { 104, 95, 99.5f, 87.5f },
    { 5, 86, 52.5f, 99.5f }, { 10, 86, 52.5f, 99.5f }, { 15, 86, 52.5f, 99.5f }, { 20, 86, 52.5f, 99.5f },
    { 25, 86, 52.5f, 99.5f }, { 30, 86, 52.5f, 99.5f }, { 35, 86, 57.5f, 98.5f }, { 40, 86, 62.5f, 95.5f },
    { 45, 86, 67.5f, 92.5f }, { 50, 86, 73.5f, 89.5f }, { 5, 88, 57.5f, 99.5f }, { 10, 88, 57.5f, 99.5f },
    { 15, 88, 57.5f, 99.5f }, { 20, 88, 57.5f, 99.5f }, { 25, 88, 57.5f, 99.5f }, { 30, 88, 57.5f, 99.5f },
    { 35, 88, 58.5f, 99.5f }, { 40, 88, 63.5f, 97.5f }, { 45, 88, 69.5f, 94.5f }, { 50, 88, 74.5f, 91.5f },
    { 5, 90, 62.5f, 99.5f }, { 10, 90, 62.5f, 99.5f }, { 15, 90, 62.5f, 99.5f }, { 20, 90, 62.5f, 99.5f },
    { 25, 90, 62.5f, 99.5f }, { 30, 90, 62.5f, 99.5f }, { 35, 90, 62.5f, 99.5f }, { 40, 90, 65.5f, 99.5f },
    { 45, 90, 70.5f, 96.5f }, { 50, 90, 75.5f, 93.5f }, { 5, 92, 67.5f, 99.5f }, { 10, 92, 67.5f, 99.5f },
    { 15, 92, 67.5f, 99.5f }, { 20, 92, 67.5f, 99.5f }, { 25, 92, 67.5f, 99.5f }, { 30, 92, 67.5f, 99.5f },
    { 35, 92, 67.5f, 99.5f }, { 40, 92, 67.5f, 99.5f }, { 45, 92, 71.5f, 98.5f }, { 50, 92, 77.5f, 95.5f },
    { 5, 94, 73.5f, 99.5f }, { 10, 94, 73.5f, 99.5f }, { 15, 94, 73.5f, 99.5f }, { 20, 94, 73.5f, 99.5f },
    { 25, 94, 73.5f, 99.5f }, { 30, 94, 73.5f, 99.5f }, { 35, 94, 73.5f, 99.5f }, { 40, 94, 73.5f, 99.5f },
    { 45, 94, 73.5f, 99.5f }, { 50, 94, 78.5f, 97.5f }, { 5, 96, 77.5f, 99.5f }, { 10, 96, 77.5f, 99.5f },
    { 15, 96, 77.5f, 99.5f }, { 20, 96, 77.5f, 99.5f }, { 25, 96, 77.5f, 99.5f }, { 30, 96, 77.5f, 99.5f },
    { 35, 96, 77.5f, 99.5f }, { 40, 96, 77.5f, 99.5f }, { 45, 96, 77.5f, 99.5f }, { 50, 96, 79.5f, 99.5f },
    { 5, 98, 83.5f, 99.5f }, { 10, 98, 83.5f, 99.5f }, { 15, 98, 83.5f, 99.5f }, { 20, 98, 83.5f, 99.5f },
    { 25, 98, 83.5f, 99.5f }, { 30, 98, 83.5f, 99.5f }, { 35, 98, 83.5f, 99.5f }, { 40, 98, 83.5f, 99.5f },
    { 45, 98, 83.5f, 99.5f }, { 50, 98, 83.5f, 99.5f }, { 5, 100, 87.5f, 99.5f }, { 10, 100, 87.5f, 99.5f },
    { 15, 100, 87.5f, 99.5f }, { 20, 100, 87.5f, 99.5f }, { 25, 100, 87.5f, 99.5f }, { 30, 100, 87.5f, 99.5f },
    { 35, 100, 87.5f, 99.5f }, { 40, 100, 87.5f, 99.5f }, { 45, 100, 87.5f, 99.5f }, { 50, 100, 87.5f, 99.5f },
    { 5, 102, 93.5f, 99.5f }, { 10, 102, 93.5f, 99.5f }, { 15, 102, 93.5f, 99.5f }, { 20, 102, 93.5f, 99.5f },
    { 25, 102, 93.5f, 99.5f }, { 30, 102, 93.5f, 99.5f }, { 35, 102, 93.5f, 99.5f }, { 40, 102, 93.5f, 99.5f },
    { 45, 102, 93.5f, 99.5f }, { 50, 102, 93.5f, 99.5f }, { 5, 104, 97.5f, 99.5f }, { 10, 104, 97.5f, 99.5f },
    { 15, 104, 97.5f, 99.5f }, { 20, 104, 97.5f, 99.5f }, { 25, 104, 97.5f, 99.5f }, { 30, 104, 97.5f, 99.5f },
    { 35, 104, 97.5f, 99.5f }, { 40, 104, 97.5f, 99.5f }, { 45, 104, 97.5f, 99.5f }, { 50, 104, 97.5f, 99.5f },
    { -6, 98, 83.5f, 99.5f }, { 10, 98, 83.5f, 99.5f }, { 26, 98, 83.5f, 99.5f }, { 42, 98, 83.5f, 99.5f },
    { 58, 98, 89.5f, 97.5f }, { 74, 98, 99.5f, 91.5f }, { 90, 98, 99.5f, 91.5f }, { 106, 98, 99.5f, 91.5f },
    { -6, 90, 62.5f, 99.5f }, { 10, 90, 62.5f, 99.5f }, { 26, 90, 62.5f, 99.5f }, { 42, 90, 67.5f, 98.5f },
    { 58, 90, 84.5f, 88.5f }, { 74, 90, 99.5f, 79.5f }, { 90, 90, 99.5f, 79.5f }, { 106, 90, 99.5f, 79.5f },
    { -6, 70, 12.5f, 99.5f }, { 10, 70, 20.5f, 96.5f }, { 26, 70, 37.5f, 86.5f }, { 42, 70, 54.5f, 76.5f },
    { 58, 70, 72.5f, 66.5f }, { 74, 70, 89.5f, 56.5f }, { 90, 70, 99.5f, 51.5f }, { 106, 70, 99.5f, 51.5f },
    { -6, 30, 0.5f, 50.5f }, { 10, 30, 0.5f, 50.5f }, { 26, 30, 12.5f, 43.5f }, { 42, 30, 29.5f, 33.5f },
    { 58, 30, 47.5f, 23.5f }, { 74, 30, 64.5f, 13.5f }, { 90, 30, 81.5f, 3.5f }, { 106, 30, 90.5f, 0.5f },
    { -6, 10, 0.5f, 21.5f }, { 10, 10, 0.5f, 21.5f }, { 26, 10, 0.5f, 21.5f }, { 42, 10, 17.5f, 11.5f },
    { 58, 10, 34.5f, 1.5f }, { 74, 10, 39.5f, 0.5f }, { 90, 10, 39.5f, 0.5f }, { 106, 10, 39.5f, 0.5f },
};
const float kReferenceCornerpin[][4] = {
    { 14, 5, 3.5f, 0.5f }, { 16, 5, 4.5f, 0.5f }, { 18, 5, 5.5f, 0.5f }, { 20, 5, 5.5f, 0.5f },
    { 22, 5, 5.5f, 0.5f }, { 24, 5, 5.5f, 0.5f }, { 26, 5, 5.5f, 0.5f }, { 28, 5, 5.5f, 0.5f },
    { 30, 5, 5.5f, 0.5f }, { 32, 5, 5.5f, 0.5f }, { 34, 5, 5.5f, 0.5f }, { 36, 5, 5.5f, 0.5f },
    { 38, 5, 5.5f, 0.5f }, { 40, 5, 5.5f, 0.5f }, { 42, 5, 5.5f, 0.5f }, { 44, 5, 5.5f, 0.5f },
    { 46, 5, 5.5f, 0.5f }, { 48, 5, 5.5f, 0.5f }, { 50, 5, 5.5f, 0.5f }, { 52, 5, 5.5f, 0.5f },
    { 54, 5, 5.5f, 0.5f }, { 56, 5, 5.5f, 0.5f }, { 58, 5, 5.5f, 0.5f }, { 60, 5, 5.5f, 0.5f },
    { 62, 5, 5.5f, 0.5f }, { 64, 5, 5.5f, 0.5f }, { 66, 5, 5.5f, 0.5f }, { 68, 5, 5.5f, 0.5f },
    { 70, 5, 5.5f, 0.5f }, { 72, 5, 5.5f, 0.5f }, { 74, 5, 5.5f, 0.5f }, { 76, 5, 5.5f, 0.5f },
    { 78, 5, 5.5f, 0.5f }, { 80, 5, 5.5f, 0.5f }, { 82, 5, 5.5f, 0.5f }, { 84, 5, 5.5f, 0.5f },
    { 86, 5, 5.5f, 0.5f }, { 88, 5, 5.5f, 0.5f }, { 10, 13, 0.5f, 4.5f }, { 56, 13, 43.5f, 0.5f },
    { 58, 13, 46.5f, 0.5f }, { 60, 13, 46.5f, 0.5f }, { 62, 13, 46.5f, 0.5f }, { 64, 13, 46.5f, 0.5f },
    { 66, 13, 46.5f, 0.5f }, { 68, 13, 46.5f, 0.5f }, { 70, 13, 46.5f, 0.5f }, { 72, 13, 46.5f, 0.5f },
    { 74, 13, 46.5f, 0.5f }, { 76, 13, 46.5f, 0.5f }, { 78, 13, 46.5f, 0.5f }, { 80, 13, 46.5f, 0.5f },
    { 82, 13, 46.5f, 0.5f }, { 84, 13, 46.5f, 0.5f }, { 86, 13, 46.5f, 0.5f }, { 88, 13, 46.5f, 0.5f },
    { 10, 21, 0.5f, 9.5f }, { 12, 21, 0.5f, 9.5f }, { 10, 29, 0.5f, 14.5f }, { 12, 29, 0.5f, 14.5f },
    { 88, 29, 99.5f, 10.5f }, { 10, 37, 0.5f, 21.5f }, { 12, 37, 0.5f, 21.5f }, { 14, 37, 0.5f, 21.5f },
    { 84, 37, 99.5f, 20.5f }, { 86, 37, 99.5f, 20.5f }, { 88, 37, 99.5f, 20.5f }, { 10, 45, 0.5f, 27.5f },
    { 12, 45, 0.5f, 27.5f }, { 14, 45, 0.5f, 27.5f }, { 16, 45, 0.5f, 27.5f }, { 82, 45, 99.5f, 31.5f },
    { 84, 45, 99.5f, 31.5f }, { 86, 45, 99.5f, 31.5f }, { 88, 45, 99.5f, 31.5f }, { 10, 53, 0.5f, 35.5f },
    { 12, 53, 0.5f, 35.5f }, { 14, 53, 0.5f, 35.5f }, { 16, 53, 0.5f, 35.5f }, { 80, 53, 99.5f, 43.5f },
    { 82, 53, 99.5f, 43.5f }, { 84, 53, 99.5f, 43.5f }, { 86, 53, 99.5f, 43.5f }, { 88, 53, 99.5f, 43.5f },
    { 10, 61, 0.5f, 44.5f }, { 12, 61, 0.5f, 44.5f }, { 14, 61, 0.5f, 44.5f }, { 16, 61, 0.5f, 44.5f },
    { 18, 61, 0.5f, 44.5f }, { 76, 61, 99.5f, 57.5f }, { 78, 61, 99.5f, 57.5f }, { 80, 61, 99.5f, 57.5f },
    { 82, 61, 99.5f, 57.5f }, { 84, 61, 99.5f, 57.5f }, { 86, 61, 99.5f, 57.5f }, { 88, 61, 99.5f, 57.5f },
    { 10, 69, 0.5f, 54.5f }, { 12, 69, 0.5f, 54.5f }, { 14, 69, 0.5f, 54.5f }, { 16, 69, 0.5f, 54.5f },
    { 18, 69, 0.5f, 54.5f }, { 20, 69, 0.5f, 54.5f }, { 74, 69, 99.5f, 74.5f }, { 76, 69, 99.5f, 74.5f },
    { 78, 69, 99.5f, 74.5f }, { 80, 69, 99.5f, 74.5f }, { 82, 69, 99.5f, 74.5f }, { 84, 69, 99.5f, 74.5f },
    { 86, 69, 99.5f, 74.5f }, { 88, 69, 99.5f, 74.5f }, { 10, 77, 0.5f, 66.5f }, { 12, 77, 0.5f, 66.5f },
    { 14, 77, 0.5f, 66.5f }, { 16, 77, 0.5f, 66.5f }, { 18, 77, 0.5f, 66.5f }, { 20, 77, 0.5f, 66.5f },
    { 72, 77, 99.5f, 93.5f }, { 74, 77, 99.5f, 93.5f }, { 76, 77, 99.5f, 93.5f }, { 78, 77, 99.5f, 93.5f },
    { 80, 77, 99.5f, 93.5f }, { 82, 77, 99.5f, 93.5f }, { 84, 77, 99.5f, 93.5f }, { 86, 77, 99.5f, 93.5f },
    { 88, 77, 99.5f, 93.5f }, { 10, 85, 0.5f, 80.5f }, { 12, 85, 0.5f, 80.5f }, { 14, 85, 0.5f, 80.5f },
    { 16, 85, 0.5f, 80.5f }, { 18, 85, 0.5f, 80.5f }, { 20, 85, 0.5f, 80.5f }, { 22, 85, 0.5f, 80.5f },
    { 54, 85, 58.5f, 99.5f }, { 56, 85, 59.5f, 99.5f }, { 58, 85, 59.5f, 99.5f }, { 60, 85, 59.5f, 99.5f },
    { 62, 85, 59.5f, 99.5f }, { 64, 85, 59.5f, 99.5f }, { 66, 85, 59.5f, 99.5f }, { 68, 85, 59.5f, 99.5f },
    { 70, 85, 59.5f, 99.5f }, { 72, 85, 59.5f, 99.5f }, { 74, 85, 59.5f, 99.5f }, { 76, 85, 59.5f, 99.5f },
    { 78, 85, 59.5f, 99.5f }, { 80, 85, 59.5f, 99.5f }, { 82, 85, 59.5f, 99.5f }, { 84, 85, 59.5f, 99.5f },
    { 86, 85, 59.5f, 99.5f }, { 88, 85, 59.5f, 99.5f }, { 10, 93, 0.5f, 96.5f }, { 12, 93, 0.5f, 96.5f },
    { 14, 93, 0.5f, 96.5f }, { 16, 93, 0.5f, 96.5f }, { 18, 93, 0.5f, 96.5f }, { 20, 93, 0.5f, 96.5f },
    { 22, 93, 0.5f, 96.5f }, { 24, 93, 0.5f, 96.5f }, { 30, 93, 9.5f, 99.5f }, { 32, 93, 10.5f, 99.5f },
    { 34, 93, 10.5f, 99.5f }, { 36, 93, 10.5f, 99.5f }, { 38, 93, 10.5f, 99.5f }, { 40, 93, 10.5f, 99.5f },
    { 42, 93, 10.5f, 99.5f }, { 44, 93, 10.5f, 99.5f }, { 46, 93, 10.5f, 99.5f }, { 48, 93, 10.5f, 99.5f },
    { 50, 93, 10.5f, 99.5f }, { 52, 93, 10.5f, 99.5f }, { 54, 93, 10.5f, 99.5f }, { 56, 93, 10.5f, 99.5f },
    { 58, 93, 10.5f, 99.5f }, { 60, 93, 10.5f, 99.5f }, { 62, 93, 10.5f, 99.5f }, { 64, 93, 10.5f, 99.5f },
    { 66, 93, 10.5f, 99.5f }, { 68, 93, 10.5f, 99.5f }, { 70, 93, 10.5f, 99.5f }, { 72, 93, 10.5f, 99.5f },
    { 74, 93, 10.5f, 99.5f }, { 76, 93, 10.5f, 99.5f }, { 78, 93, 10.5f, 99.5f }, { 80, 93, 10.5f, 99.5f },
    { 82, 93, 10.5f, 99.5f }, { 84, 93, 10.5f, 99.5f }, { 86, 93, 10.5f, 99.5f }, { 88, 93, 10.5f, 99.5f },
};

// a 100 x 100 scene of renderRows: its inverse transform (canonical = pixels here)
struct RowsScene
{
    const char* id;
    OFX::Matrix3x3 H;
};

RowsScene
rowsTransform()
{
    // the inverse of the rotation by 30 degrees and the scale by 0.8 about (50, 50)
    const double a = 30. * kPi / 180., k = 0.8;
    const double c = std::cos(a) / k, sn = std::sin(a) / k;

    return RowsScene{ "transform", OFX::Matrix3x3(c, sn, 50. - 50. * (c + sn), -sn, c, 50. - 50. * (c - sn), 0., 0., 1.) };
}

RowsScene
rowsCornerPin()
{
    RowsScene s = { "cornerpin", OFX::Matrix3x3() };
    s.H.setHomographyFromFourPoints( OFX::Point3D(10., 5., 1.), OFX::Point3D(90., 20., 1.), OFX::Point3D(70., 80., 1.), OFX::Point3D(25., 95., 1.),
                                     OFX::Point3D(0., 0., 1.), OFX::Point3D(100., 0., 1.), OFX::Point3D(100., 100., 1.), OFX::Point3D(0., 100., 1.) );

    return s;
}

// The render of a window win of a 100 x 100 source whose component c at pixel (x, y) is value(x, y, c), through the inverse
// transform of scene, with Black Outside off, filter, Extend Edges extendEdges (-1: no param), and motion blur (a
// transform moving by velocity per frame, Motion Blur 1, shutter 0.5) if velocity isn't 0
template <class PIX, class V>
std::vector<PIX>
renderRows(const RowsScene& scene,
           const OfxRectI& win,
           V value,
           OFX::FilterEnum filter,
           int extendEdges,
           double velocity = 0.,
           const OfxRectI& srcB = OfxRectI{0, 0, 100, 100})
{
    Instance in(false, velocity != 0., 0, extendEdges);
    for (const char* clip : { kOfxImageEffectOutputClipName, kOfxImageEffectSimpleSourceClipName }) {
        in.mock.clips[clip]->s[kOfxImageEffectPropPixelDepth] = { std::is_same<PIX, float>::value ? kOfxBitDepthFloat : kOfxBitDepthByte };
    }
    in.setBool(kParamFilterBlackOutside, false);
    in.mock.params.params[kParamFilterType]->value[0] = (double)filter;
    in.setDownscale(OFX::eFilterDownscaleOff);
    in.plugin->inverse = scene.H;
    in.plugin->velocity = velocity;
    // the source image: its pixels in srcB (the host's image of the source RoI), within the 100 x 100 source
    RenderImageOf<PIX> src( srcB, [](int, int) { return 0; } );
    for (int y = srcB.y1; y < srcB.y2; ++y) {
        for (int x = srcB.x1; x < srcB.x2; ++x) {
            for (int c = 0; c < 4; ++c) {
                src.set( srcB, x, y, c, (PIX)value(x, y, c) );
            }
        }
    }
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
        std::printf("FAIL extend edges rows, %s: %s\n", scene.id, OFX::mapStatusToString(status));
    }
    gImages.clear();

    return dst.data;
}

// the source RoI that the RoI action of the scene's instance (Black Outside off, filter, Extend Edges extendEdges) asks for
// the output roi
OfxRectD
roiRows(const RowsScene& scene,
        const OfxRectD& roi,
        OFX::FilterEnum filter,
        int extendEdges)
{
    Instance in(false, false, 0, extendEdges);
    in.setBool(kParamFilterBlackOutside, false);
    in.mock.params.params[kParamFilterType]->value[0] = (double)filter;
    in.setDownscale(OFX::eFilterDownscaleOff);
    in.plugin->inverse = scene.H;
    OFX::RegionsOfInterestArguments rargs;
    rargs.time = 0.;
    rargs.renderScale.x = rargs.renderScale.y = 1.;
    rargs.regionOfInterest = roi;
#ifdef OFX_EXTENSIONS_NUKE
    rargs.view = 0;
#endif
    rargs.isThumbnailRender = false;
    RoISetter setter;
    in.plugin->getRegionsOfInterest(rargs, setter);

    return setter.roi;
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

// Extend Edges without motion blur, row by row (openfx-supportext#347), on 100 x 100 sources, for PIX (float, byte):
// - the reference host's samples (kReferenceTransform, kReferenceCornerpin; Impulse, the ramp, as bytes the ramp less
//   0.5): within 1 source pixel (its sampling of the pixel centres differs from ours by a pixel in places, inside the
//   image too); without Extend Edges most of them are not (the checks bite);
// - the rule, written out by brute force (extendSpanOf, margin 0 with Impulse and 2.5 with Cubic), with Impulse and Cubic,
//   in both scenes: beyond its row's span, a pixel is bit for bit the span's end; within the span, and on the rows without
//   a span, it is bit for bit the render without Extend Edges;
// - the reviewer's band scene (a 0.1 source with 0.9 for y >= 85, Cubic, the transform scene): the wedge beyond the right
//   edge below the band, rows 94 to 98 and x 72 to 98, is 0.9 within 0.05, where without Extend Edges it is 0.1;
// - the RoI: tiles in the wedges, rendered from the source image of the RoI action's source RoI, are bit for bit those
//   rendered from the whole source;
// - with motion blur, Extend Edges changes no pixel;
// - the hashes of the renders without Extend Edges, and of the pixels within the spans with it, are printed, to compare
//   with the same program built on a SupportExt without this rule.
template <class PIX>
void
testExtendEdgesRowsOf()
{
    const bool isFloat = std::is_same<PIX, float>::value;
    const char* const depth = isFloat ? "float" : "byte";
    const double half = isFloat ? 0.5 : 0.; // the ramp's offset
    const auto ramp = [half](int x, int y, int c) { return (c == 0) ? x + half : (c == 1) ? y + half : 1.; };
    const OfxRectI win = { -8, -8, 109, 109 };
    const auto at = [&win](const std::vector<PIX>& d, int x, int y, int c) {
        return d[( (size_t)(y - win.y1) * (win.x2 - win.x1) + (x - win.x1) ) * 4 + c];
    };
    // the reference host's samples
    const struct
    {
        RowsScene scene;
        const float (*samples)[4];
        size_t n;
    } references[] = {
        { rowsTransform(), kReferenceTransform, sizeof(kReferenceTransform) / sizeof(kReferenceTransform[0]) },
        { rowsCornerPin(), kReferenceCornerpin, sizeof(kReferenceCornerpin) / sizeof(kReferenceCornerpin[0]) },
    };
    for (const auto& r : references) {
        for (int e = 0; e < 2; ++e) {
            const std::vector<PIX> out = renderRows<PIX>(r.scene, win, ramp, OFX::eFilterImpulse, e);
            int far = 0;
            for (size_t i = 0; i < r.n; ++i) {
                const int x = (int)r.samples[i][0], y = (int)r.samples[i][1];
                const double dr = std::abs(at(out, x, y, 0) + (0.5 - half) - r.samples[i][2]);
                const double dg = std::abs(at(out, x, y, 1) + (0.5 - half) - r.samples[i][3]);
                if ( (dr > 1.) || (dg > 1.) ) {
                    ++far;
                    if (e && (far <= 4)) {
                        std::printf("FAIL extend edges rows, %s %s: at (%d, %d) %g %g, the reference host %g %g\n", r.scene.id, depth, x, y,
                                    (double)at(out, x, y, 0) + 0.5 - half, (double)at(out, x, y, 1) + 0.5 - half, r.samples[i][2], r.samples[i][3]);
                    }
                }
            }
            ++gChecks;
            if ( e ? (far != 0) : ( far < (int)r.n / 2 ) ) {
                ++gFailures;
                std::printf("FAIL extend edges rows, %s %s, Extend Edges %d: %d of %d samples farther than a pixel\n", r.scene.id, depth, e, far,
                            (int)r.n);
            }
            std::printf("extend edges rows, %s %s, Extend Edges %d: %d of %d reference samples farther than a pixel\n", r.scene.id, depth, e,
                        far, (int)r.n);
        }
    }
    // the rule, bit for bit, and the hashes
    for (const RowsScene& scene : { rowsTransform(), rowsCornerPin() }) {
        for (OFX::FilterEnum filter : { OFX::eFilterImpulse, OFX::eFilterCubic }) {
            const double margin = (filter == OFX::eFilterImpulse) ? 0. : 2.5;
            const std::vector<PIX> off = renderRows<PIX>(scene, win, ramp, filter, 0);
            const std::vector<PIX> on = renderRows<PIX>(scene, win, ramp, filter, 1);
            int wrong = 0, beyond = 0;
            std::vector<int> spans; // x1, x2 of each row of win, x1 > x2 for none
            for (int y = win.y1; y < win.y2; ++y) {
                int a = 1, b = 0;
                if ( !extendSpanOf(scene.H, y, 100., 100., margin, &a, &b) ) {
                    a = 1;
                    b = 0;
                }
                spans.push_back(a);
                spans.push_back(b);
                for (int x = win.x1; x < win.x2; ++x) {
                    const bool out = (a <= b) && ( (x < a) || (x > b) );
                    beyond += out ? 1 : 0;
                    const int sxx = out ? std::clamp(x, a, b) : x;
                    for (int c = 0; c < 4; ++c) {
                        const PIX got = at(on, x, y, c);
                        const PIX expected = out ? ( (win.x1 <= sxx && sxx < win.x2) ? at(off, sxx, y, c) : got ) : at(off, x, y, c);
                        if ( std::memcmp( &got, &expected, sizeof(PIX) ) != 0 ) {
                            if (++wrong <= 4) {
                                std::printf("FAIL extend edges rows, %s %s, filter %d: pixel (%d, %d) channel %d is %.9g, not %.9g (span %d %d)\n",
                                            scene.id, depth, (int)filter, x, y, c, (double)got, (double)expected, a, b);
                            }
                        }
                    }
                }
            }
            ++gChecks;
            if ( (wrong != 0) || (beyond < 1000) ) {
                ++gFailures;
                std::printf("FAIL extend edges rows, %s %s, filter %d: %d wrong pixels, %d beyond the spans\n", scene.id, depth, (int)filter, wrong,
                            beyond);
            }
            const auto within = [&](int x, int y) {
                const int a = spans[2 * (y - win.y1)], b = spans[2 * (y - win.y1) + 1];

                return (a > b) || ( (a <= x) && (x <= b) );
            };
            std::printf("extend edges rows, %s %s, filter %d: hash without Extend Edges %016llx, within the spans with it %016llx\n", scene.id,
                        depth, (int)filter, (unsigned long long)hashOf( off, win, [](int, int) { return true; } ),
                        (unsigned long long)hashOf(on, win, within) );
        }
    }
    // the RoI: a tile rendered from the source image of the RoI action's source RoI (enclosed in pixels, within the
    // source) is bit for bit the tile rendered from the whole source; without the Extend Edges rows of the RoI, some tiles
    // are not
    {
        const struct
        {
            RowsScene scene;
            OfxRectI tile;
        } tiles[] = {
            { rowsTransform(), { 86, 50, 106, 70 } }, // the wedge right of the image
            { rowsTransform(), { 0, 90, 30, 106 } }, // the wedge above it
            { rowsTransform(), { 96, 96, 106, 106 } }, // beyond its right corner
            { rowsCornerPin(), { 80, 30, 90, 60 } }, // right of the perspective's image
            { rowsCornerPin(), { 10, 60, 20, 90 } }, // left of it
        };
        for (const auto& t : tiles) {
            for (OFX::FilterEnum filter : { OFX::eFilterImpulse, OFX::eFilterCubic }) {
                const OfxRectD roi = { (double)t.tile.x1, (double)t.tile.y1, (double)t.tile.x2, (double)t.tile.y2 };
                const OfxRectD srcRoI = roiRows(t.scene, roi, filter, 1);
                const OfxRectI crop = {
                    (std::max)(0, (int)std::floor(srcRoI.x1)), (std::max)(0, (int)std::floor(srcRoI.y1)),
                    (std::min)(100, (int)std::ceil(srcRoI.x2)), (std::min)(100, (int)std::ceil(srcRoI.y2))
                };
                const std::vector<PIX> whole = renderRows<PIX>(t.scene, t.tile, ramp, filter, 1);
                const std::vector<PIX> cropped = renderRows<PIX>(t.scene, t.tile, ramp, filter, 1, 0., crop);
                ++gChecks;
                if ( std::memcmp( whole.data(), cropped.data(), whole.size() * sizeof(PIX) ) != 0 ) {
                    ++gFailures;
                    std::printf("FAIL extend edges rows, RoI %s %s, filter %d, tile (%d %d %d %d): the source RoI (%g %g %g %g) misses source pixels "
                                "that the render reads\n", t.scene.id, depth, (int)filter, t.tile.x1, t.tile.y1, t.tile.x2, t.tile.y2, srcRoI.x1,
                                srcRoI.y1, srcRoI.x2, srcRoI.y2);
                }
            }
        }
    }
    // the reviewer's band scene
    {
        const double low = isFloat ? 0.1 : 26., high = isFloat ? 0.9 : 230.; // as bytes, 0.1 and 0.9 of 255, rounded
        const auto band = [=](int, int y, int c) { return (c == 3) ? (isFloat ? 1. : 255.) : (y >= 85) ? high : low; };
        int bad = 0, dark = 0;
        for (int e = 0; e < 2; ++e) {
            const std::vector<PIX> out = renderRows<PIX>(rowsTransform(), win, band, OFX::eFilterCubic, e);
            for (int y = 94; y <= 98; ++y) {
                for (int x = 72; x <= 98; ++x) {
                    const double v = at(out, x, y, 0);
                    if (e) {
                        bad += ( std::abs(v - high) > 0.05 * (isFloat ? 1. : 255.) ) ? 1 : 0;
                    } else {
                        dark += ( std::abs(v - low) <= 0.05 * (isFloat ? 1. : 255.) ) ? 1 : 0;
                    }
                }
            }
        }
        ++gChecks;
        if ( (bad != 0) || (dark == 0) ) {
            ++gFailures;
            std::printf("FAIL extend edges rows, band %s: %d wedge pixels not 0.9 with Extend Edges, %d at 0.1 without\n", depth, bad, dark);
        }
        std::printf("extend edges rows, band %s: the wedge is 0.9 (%d at 0.1 without Extend Edges)\n", depth, dark);
    }
    // motion blur: no change
    {
        const OfxRectI mwin = { 60, 40, 109, 109 };
        const std::vector<PIX> off = renderRows<PIX>(rowsTransform(), mwin, ramp, OFX::eFilterImpulse, 0, 4.);
        const std::vector<PIX> on = renderRows<PIX>(rowsTransform(), mwin, ramp, OFX::eFilterImpulse, 1, 4.);
        ++gChecks;
        if ( (off.size() != on.size()) || ( std::memcmp( off.data(), on.data(), off.size() * sizeof(PIX) ) != 0 ) ) {
            ++gFailures;
            std::printf("FAIL extend edges rows, motion blur %s: Extend Edges changes the render\n", depth);
        }
    }
}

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
    testExtendEdgesRowsOf<float>();
    testExtendEdgesRowsOf<unsigned char>();
    gSrcRoD = savedSrcRoD;
    OFX::Private::gEffectSuite = savedEffectSuite;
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
// - getTransform gives no transform when the RoD is extended (a host that concatenates would lose it), and one
//   otherwise;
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
    // getTransform (the host's concatenation of the transforms) gives no transform when the RoD is extended, also in a
    // draft render, since the host would then use the transformed RoD; it gives one otherwise
    {
        struct
        {
            const char* id;
            int extendEdges;
            bool blackOutside;
            bool identity;
            bool draft;
            bool expected;
        } const cases[] = {
            { "no param", -1, false, false, false, true },
            { "unchecked", 0, false, false, false, true },
            { "checked", 1, false, false, false, false },
            { "checked, draft", 1, false, false, true, false },
            { "checked, Black Outside", 1, true, false, false, true },
            { "checked, identity", 1, false, true, false, true },
        };
        for (const auto& t : cases) {
            Instance in(false, false, 0, t.extendEdges);
            in.setBool(kParamFilterBlackOutside, t.blackOutside);
            in.plugin->identity = t.identity;
            const bool gives = givesTransform(in, transforms[1].H, t.draft);
            ++gChecks;
            if (gives != t.expected) {
                ++gFailures;
                std::printf("FAIL extend edges, getTransform %s: %s a transform\n", t.id, gives ? "gives" : "doesn't give");
            }
        }
    }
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

// The Downscale Filtering choice (#292, #312): ofxsFilterDescribeParamDownscale describes Off, Exact and
// Feline, or Off and Exact with eFilterDownscaleSetOffExact (Reformat), in the order of FilterDownscaleEnum
// (their indices are what projects store), with the default given, Off without one. With Off and Exact, a
// Feline default is Exact.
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
        const char* last; // the label and enum of the third option, NULL for none
        const char* lastEnum;
        int expectedDefault;
    } const cases[] = {
        { "describe/no default", 0, OFX::eFilterDownscaleOff, OFX::eFilterDownscaleSetAll, "Feline", "feline", OFX::eFilterDownscaleOff },
        { "describe/Feline", 1, OFX::eFilterDownscaleFeline, OFX::eFilterDownscaleSetAll, "Feline", "feline", OFX::eFilterDownscaleFeline },
        { "describe/Off", 1, OFX::eFilterDownscaleOff, OFX::eFilterDownscaleSetAll, "Feline", "feline", OFX::eFilterDownscaleOff },
        { "describe/Exact", 1, OFX::eFilterDownscaleExact, OFX::eFilterDownscaleSetAll, "Feline", "feline", OFX::eFilterDownscaleExact },
        { "describe/Off-Exact Exact", 2, OFX::eFilterDownscaleExact, OFX::eFilterDownscaleSetOffExact, NULL, NULL, OFX::eFilterDownscaleExact },
        { "describe/Off-Exact Off", 2, OFX::eFilterDownscaleOff, OFX::eFilterDownscaleSetOffExact, NULL, NULL, OFX::eFilterDownscaleOff },
        { "describe/Off-Exact Feline", 2, OFX::eFilterDownscaleFeline, OFX::eFilterDownscaleSetOffExact, NULL, NULL, OFX::eFilterDownscaleExact },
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
        const char* const labels[] = { "Off", "Exact", c.last };
        const char* const enums[] = { "off", "exact", c.lastEnum };
        const size_t n = c.last ? 3 : 2;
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
    std::printf("describe: Downscale Filtering with Off, Exact and Feline, and with Off and Exact; Transform3x3 with the "
                "sinc filters, with Feline and without a default\n");
}

} // namespace

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    testDescribe();
    testByHand();
    testCases();
    testRenderUnknownFilter();
    testExtendEdges();
    testExtendEdgesRows();
    std::printf("transform3x3 roi: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
