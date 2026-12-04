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
// Prints one line per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <cmath>
#include <cstdarg>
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
                  bool masked,
                  Transform3x3ParamsTypeEnum paramsType = eTransform3x3ParamsTypeNone)
        : OFX::Transform3x3Plugin(handle, masked, paramsType)
    {
    }

    OFX::Matrix3x3 inverse;
    double velocity = 0.; // the inverse transform's translation in x per frame (0: not animated)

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
    // shutterOffset)
    explicit Instance(bool masked,
                      bool motionBlur = false,
                      int shutterOffset = 0)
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
        if (motionBlur) {
            mock.params.params[kParamTransform3x3MotionBlur]->value[0] = 1.;
            mock.addParam(kParamTransform3x3DirectionalBlur, kOfxParamTypeBoolean, V{0.});
            mock.addParam(kParamShutter, kOfxParamTypeDouble, V{0.5});
            mock.addParam(kParamShutterOffset, kOfxParamTypeChoice, V{(double)shutterOffset});
            mock.addParam(kParamShutterCustomOffset, kOfxParamTypeDouble, V{0.});
        }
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

// the source RoD of the RoD check of an unknown filter
OfxStatus
clipGetRegionOfDefinition(OfxImageClipHandle,
                          OfxTime,
                          OfxRectD* bounds)
{
    *bounds = { 0., 0., 4., 4. };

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

// a float RGBA image of the fake host, its bounds and RoD b, with the values v(x, y) in all components
struct RenderImage
{
    std::vector<float> data;
    SxMock::Props props;

    template <class F>
    RenderImage(const OfxRectI& b,
                F v)
        : data( (size_t)(b.x2 - b.x1) * (b.y2 - b.y1) * 4 )
    {
        for (int y = b.y1; y < b.y2; ++y) {
            for (int x = b.x1; x < b.x2; ++x) {
                std::fill_n( &data[( (size_t)(y - b.y1) * (b.x2 - b.x1) + (x - b.x1) ) * 4], 4, v(x, y) );
            }
        }
        props.p[kOfxImagePropData] = { (void*)&data[0] };
        props.i[kOfxImagePropRowBytes] = { (int)( (b.x2 - b.x1) * 4 * sizeof(float) ) };
        props.d[kOfxImagePropPixelAspectRatio] = { 1. };
        props.s[kOfxImageEffectPropComponents] = { kOfxImageComponentRGBA };
        props.s[kOfxImageEffectPropPixelDepth] = { kOfxBitDepthFloat };
        props.s[kOfxImageEffectPropPreMultiplication] = { kOfxImagePreMultiplied };
        props.i[kOfxImagePropRegionOfDefinition] = { b.x1, b.y1, b.x2, b.y2 };
        props.i[kOfxImagePropBounds] = { b.x1, b.y1, b.x2, b.y2 };
        props.s[kOfxImagePropField] = { kOfxImageFieldNone };
        props.s[kOfxImagePropUniqueIdentifier] = { "image" };
        props.d[kOfxImageEffectPropRenderScale] = { 1., 1. };
    }
};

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
        int defaultArgs; // 0: none, 1: the default only, 2: both, 3: the transitional checkbox helper (def Exact: on)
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
        { "describe/transitional checkbox on", 3, OFX::eFilterDownscaleExact, OFX::eFilterDownscaleSetAll, "Feline", "feline", OFX::eFilterDownscaleExact },
        { "describe/transitional checkbox off", 3, OFX::eFilterDownscaleOff, OFX::eFilterDownscaleSetAll, "Feline", "feline", OFX::eFilterDownscaleOff },
    };
    for (const auto& c : cases) {
        SxMock::Effect mock(NULL);
        OFX::ImageEffectDescriptor desc( mock.handle() );
        if (c.defaultArgs == 0) {
            OFX::ofxsFilterDescribeParamDownscale(desc, NULL);
        } else if (c.defaultArgs == 1) {
            OFX::ofxsFilterDescribeParamDownscale(desc, NULL, c.def);
        } else if (c.defaultArgs == 3) {
            OFX::ofxsFilterDescribeParamPrefilter(desc, NULL, c.def == OFX::eFilterDownscaleExact);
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
    // the transitional overload of Transform3x3DescribeInContextEnd (openfx-misc master passes a bool): true is
    // Exact, false Off; a FilterDownscaleEnum, or nothing, takes the enum overload
    struct
    {
        const char* id;
        int arg; // 0: false, 1: true, 2: eFilterDownscaleFeline, 3: none
        int expectedDefault;
    } const ends[] = {
        { "describe/Transform3x3 true", 1, OFX::eFilterDownscaleExact },
        { "describe/Transform3x3 false", 0, OFX::eFilterDownscaleOff },
        { "describe/Transform3x3 Feline", 2, OFX::eFilterDownscaleFeline },
        { "describe/Transform3x3 no default", 3, OFX::eFilterDownscaleOff },
    };
    for (const auto& e : ends) {
        SxMock::Effect mock(NULL);
        OFX::ImageEffectDescriptor desc( mock.handle() );
        const auto params = OFX::Transform3x3Plugin::eTransform3x3ParamsTypeMotionBlur;
        const auto filtering = OFX::eTransform3x3FilteringSincPrefilter;
        if (e.arg == 0) {
            OFX::Transform3x3DescribeInContextEnd(desc, OFX::eContextFilter, NULL, false, params, filtering, false);
        } else if (e.arg == 1) {
            OFX::Transform3x3DescribeInContextEnd(desc, OFX::eContextFilter, NULL, false, params, filtering, true);
        } else if (e.arg == 2) {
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
    std::printf("describe: Downscale Filtering with Off, Exact and Feline, and with Off and Exact; the transitional "
                "checkbox helpers\n");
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
    std::printf("transform3x3 roi: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
