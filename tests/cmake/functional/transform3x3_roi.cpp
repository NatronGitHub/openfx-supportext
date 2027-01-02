// functional_transform3x3_roi: the source RoI that Transform3x3Plugin's RoI action asks for with
// Downscale Filtering Exact (#288), Feline and Rows, run through the real getRegionsOfInterest of a minimal subclass
// with a fixed inverse transform, on the fake host of common/MockHost.h.
//
// What it checks: the margin that Downscale Filtering Exact, Feline or Rows adds to the source RoI (the RoI with
// it minus the RoI with Supersampling, on each side) is the one of getPrefilterRoIExpansion's rule, computed
// here independently from the canonical inverse transform:
// - the canonical-to-pixel step: the inverse transform and the output RoI in the pixel coordinates of
//   the render (render scale, source and output PAR, and a field line being 2 canonical rows), the
//   output pixels that cover the RoI, and the margin in source pixels back to canonical coordinates;
//   the field is not known in the RoI action, so the margin is the larger of the unfielded and the
//   fielded render's (counted: the fielded render decides some margins in x and y, the unfielded
//   one some in y; in x the fielded widths are never smaller, a field line being twice as high);
// - the exact prefilter: R (w - 1) source pixels beyond the filter's radius R, w the prefilter width;
// - Rows: the reaches of the table on both axes (ofxsFilterRowsReach) less R, (64 R + 0.5) / round(64 / w) each,
//   with the widths capped at 64 (Exact's too, Feline's at 16);
// - Feline (#292): its reach (ofxsFilterPrefilterFelineReach) less R, written out here from its spec:
//   max(R w, w + rho + R + ceil(4 c r)) - R per axis, c = 0.39055, rho the filter's reconstruction (its
//   sigma_recon / c), r = max(sqrt(min(wx, wy)^2 + rho^2), 2 (|w| + rho) / 17);
// - the canTransform rule (#282): on a host that can attach a transform to the source image
//   (kFnOfxImageEffectCanTransform) and with no mask, half a source pixel more on each side; masked
//   effects, and hosts without canTransform, keep the rule above;
// - Supersampling, or a filter without a kernel (Impulse), adds nothing, whatever canTransform; but Rows' Impulse adds
//   half a source pixel (it reads the nearest pixel on the row's line), plus canTransform's half pixel;
// - None (one sample per output pixel) adds nothing either: its RoI is Supersampling's in every case;
// - Rows (compat) in perspective (testRowsCompatTiles): its widths across a row come from the row's ends, so its RoI
//   is sized from whole rows (ofxsFilterRowsWidthsRegion); on keystones, tiles rendered from their RoI equal the
//   whole render, at render scale 1 and 0.5, with a PAR of 16/15, a cropped source and without the project's format,
//   and with an infinite source RoD, or a finite one beyond the int range in pixels (at a PAR below 1), the RoI holds
//   the finite one's; a project offset beyond that range renders as no project; and motion blur over a shutter whose
//   samples are all the same image renders exactly as without motion blur. Rows in perspective, on the same keystones
//   and on one that magnifies the source along its rows: tiles from their RoI equal the whole render, Cubic and
//   Lanczos6, with and without Black Outside.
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
// Extend Edges (openfx-misc#534, testExtendEdges and testExtendEdgesRender): the opt-in checkbox of
// Transform3x3DescribeInContextEnd extends the RoD to the source RoD with Black Outside off, and a plug-in without it keeps
// its RoD; over the extended RoD, the filters repeat the source's edge pixels, as everywhere with Black Outside off; and
// the RoI of every tile is valid and enough (testExtendEdgesTiles), under perspectives across the horizon, at render
// scale, PAR and fields, masked, and without an inverse.
//
// The edge handling of folded transforms (openfx-supportext#350, testGetTransformEdges and testTransformEdges): what
// getTransform gives and reports for each edge setting, and the render of a source image that carries a folded edge
// value, on hosts with and without the flag, also against the chain rendered node by node; and the shared
// ofxsFoldedBlackOutside on its own (testFoldedBlackOutside).
//
// Box under a perspective that the host concatenates from upstream (openfx-supportext#386, testBoxFoldedPerspective):
// Box integrates the bounding box of the output pixel's projected corners, so a tile rendered from the source that the
// host fetches equals the whole render, under upstream keystones that the RoI action can't see; an affine composite
// keeps the footprint linearized at the pixel's centre, bit for bit. Under the plug-in's own perspective, the source RoI
// holds the projected corners of every output pixel that covers an output RoI off the pixel grid (render scale 1/2, PAR
// 0.9 and 2, fielded, an odd first row: testBoxRoICoversCorners).
//
// The draft getTransform of directional blur (openfx-supportext#364, testGetTransformDirBlur and testFoldDirBlur): the
// matrix of the render at the Amount, and the identity at Amount 0, with the edge handling reported, and the fold of a
// directional blur and a rotation against the chain rendered node by node.
//
// Motion blur over a shutter that doesn't contain the current time (openfx-supportext#419,
// testShutterOffTimeIdentity): a transform that is the identity at the current time but the same translation over the
// whole shutter renders translated, and the isIdentity action, the RoI and the RoD (with Extend Edges) agree.
//
// The GPU render's dispatch (testGPUDispatch): a GPU render calls the registered GPU render function, and is refused
// without one. purgeCaches (testPurgeCaches): it purges the GPU layer on an instance constructed with a GPU API (OpenCL,
// Metal or CUDA), never on one constructed with none.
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
#include <utility>
#include <type_traits>
#include <vector>

#include "MockHost.h"
#include "SxCheck.h"

#include "ofxGPURender.h"
#include "ofxsFilter.h"
#include "ofxsMaskMix.h"
#include "ofxsTransform3x3.h"

namespace {

// a pixel coordinate already rounded (std::floor, std::ceil) as an int, clamped to the int range: the RoIs and RoDs
// of the checks may be infinite or beyond it (functional_transform3x3_roi_sanitize stops on an overflowing cast). A NaN
// is a failure (the clamp would turn it into an empty rectangle, which some checks skip).
int
pixInt(double v)
{
    if ( std::isnan(v) ) {
        SxCheck::fails(true); // (a check of its own, counted only when it fails)
        std::printf("FAIL a NaN pixel coordinate\n");
    }

    return OFX::Coords::pixelToIntClamped(v, kOfxFlagInfiniteMin);
}

typedef std::vector<double> V;

// a Transform3x3 plug-in whose inverse transform (canonical, output to source) is set by the test
class TestTransform
    : public OFX::Transform3x3Plugin
{
public:
    TestTransform(OfxImageEffectHandle handle,
                  bool masked,
                  Transform3x3ParamsTypeEnum paramsType,
                  const OFX::GPUApiSet& gpuApis)
        : OFX::Transform3x3Plugin(handle, masked, paramsType, gpuApis)
    {
    }

    using OFX::Transform3x3Plugin::getDownscale;

    OFX::Matrix3x3 inverse;
    double velocity = 0.; // the inverse transform's translation in x per frame (0: not animated)
    double offTimeShift = 0.; // the inverse transform's translation in x at every time but 0 (a step at time 0)
    // the inverse transform times 2^floor(time * scaleSteps) (0: none): the same projective transform, but another matrix at
    // each step, so that motion blur renders (no transform is equal to the others) a shutter whose samples are all one image
    double scaleSteps = 0.;
    bool identity = false; // what isIdentity(time) says at time 0, and at every time without offTimeShift

    bool isIdentity(double time) OVERRIDE { return identity && ( (time == 0.) || (offTimeShift == 0.) ); }

    // setGPUPlacement(), as a plug-in calls it, with the parameters "position" and "shape"
    void placeOnGPU(bool perspective) { setGPUPlacement({ fetchDoubleParam("position"), nullptr }, { fetchDoubleParam("shape") }, perspective); }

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
        if (time != 0.) {
            H.m[2] += offTimeShift;
        }
        if (scaleSteps != 0.) {
            const double k = std::ldexp( 1., (int)std::floor(time * scaleSteps) );
            for (double& v : H.m) {
                v *= k;
            }
        }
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
    OFX::GPUApiSet gpu; // the GPU APIs that construct() gives the plug-in (its version's describe declared them)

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
                                        : OFX::Transform3x3Plugin::eTransform3x3ParamsTypeNone, gpu) );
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
          bool prefilter,
          bool none = false)
{
    OFX::getImageEffectHostDescription()->canTransform = c.canTransform;
    in.mock.clips[kOfxImageEffectSimpleSourceClipName]->d[kOfxImagePropPixelAspectRatio] = { c.srcPar };
    in.mock.clips[kOfxImageEffectOutputClipName]->d[kOfxImagePropPixelAspectRatio] = { c.dstPar };
    in.mock.params.params[kParamFilterType]->value[0] = (double)c.filter;
    in.setDownscale(none ? OFX::eFilterDownscaleNone : !prefilter ? OFX::eFilterDownscaleSupersampling : c.rows ? OFX::eFilterDownscaleRows
                    : c.fast ? OFX::eFilterDownscaleFeline : OFX::eFilterDownscaleExact);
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
    if ( SxCheck::fails(!setter.set) ) {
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
        // the widths of Rows and Exact stop at 64, Feline's at 16
        const OfxPointD w = OFX::ofxsFilterPrefilterWidthsBound(Hp, px, (c.rows || !c.fast) ? 64. : 16.);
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

// the rects are equal (==: -0 equals 0, unlike SxCheck::sameRect, which compares bits)
bool
equalRect(const OfxRectD& a,
          const OfxRectD& b)
{
    return (a.x1 == b.x1) && (a.y1 == b.y1) && (a.x2 == b.x2) && (a.y2 == b.y2);
}

// run the case: the margin of Downscale Filtering on each side, against expected (if given, else
// expectedMargin); the RoI with Downscale Filtering Supersampling doesn't depend on canTransform or Feline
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
    if ( SxCheck::fails(!equalRect(off, offPlain)) ) {
        std::printf("FAIL %s: with Downscale Filtering Supersampling, the RoI depends on canTransform or Feline\n", c.id.c_str());
    }
    const OfxRectD none = actionRoI(in, c, false, true);
    if ( SxCheck::fails(!equalRect(none, off)) ) {
        std::printf("FAIL %s: the RoI with Downscale Filtering None is not Supersampling's\n", c.id.c_str());
    }
    const OfxPointD e = expected ? *expected : expectedMargin(c);
    const double got[4] = { off.x1 - on.x1, off.y1 - on.y1, on.x2 - off.x2, on.y2 - off.y2 };
    const double want[4] = { e.x, e.y, e.x, e.y };
    bool ok = true;
    for (int k = 0; k < 4; ++k) {
        ok = ok && isNear(got[k], want[k]);
    }
    if ( SxCheck::fails(!ok) ) {
        if (SxCheck::gFailures < 20) {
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
    // beyond Exact's cap: a scale by 100 gives the widths 50 and 100. Exact stops at 64: R (50 - 1) and R (64 - 1). Rows
    // stops at 64, and both widths read one entry per pixel: 64 R + 0.5 each, less R
    c.H = OFX::Matrix3x3(100., 0., 10., 0., 100., -6., 0., 0., 1.);
    c.filter = OFX::eFilterCubic;
    c.fast = false;
    c.canTransform = false;
    c.id = "hand/cubic/scale100";
    c.rows = false;
    const OfxPointD exact = { 49. * 4, 63. * 4 };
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
        { "rot25-scale40", rotation(40., 25.) }, // beyond Feline's cap (16), within Exact's and Rows' (64)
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
    if ( SxCheck::fails(!(gFieldDecides[1][0] > 0 && gFieldDecides[1][1] > 0 && gFieldDecides[0][1] > 0)) ) {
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
        SxMock::setImageProps(props, &data[0], b, b, kOfxImageComponentRGBA,
                              std::is_same<PIX, float>::value ? kOfxBitDepthFloat : kOfxBitDepthByte, kOfxImagePreMultiplied, "image");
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
        { kParamFilterDownscale, (int)OFX::eFilterDownscaleNone + 1, "Unknown downscale filtering" },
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
        { kParamFilterDownscale, (int)OFX::eFilterDownscaleExact, (int)OFX::eFilterDownscaleSupersampling, rotation(4., 0.) },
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
        if ( SxCheck::fails(equalRect(roi, otherRoI) && equalRect(rod, otherRoD)) ) {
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
        if ( SxCheck::fails(status != kOfxStatFailed) ) {
            std::printf("FAIL render unknown %s %d: the render returns %s, not kOfxStatFailed\n", u.param, value, OFX::mapStatusToString(status));
        }
        if ( SxCheck::fails(gPersistentMessage != std::string(kOfxMessageError) + ": " + u.message) ) {
            std::printf("FAIL render unknown %s %d: the persistent message is \"%s\"\n", u.param, value, gPersistentMessage.c_str());
        }
        OfxRectD roi, rod;
        const int regions = regionsOf(in, &roi, &rod);
        if ( SxCheck::fails(!(regions & 1)) ) {
            std::printf("FAIL render unknown %s %d: no source RoI\n", u.param, value);
        }
        if ( SxCheck::fails(!(regions & 2) || !(rod.x1 < rod.x2) || !(rod.y1 < rod.y2)) ) {
            std::printf("FAIL render unknown %s %d: no RoD\n", u.param, value);
        }
        for (const auto& f : fallbacks) {
            if (std::string(f.param) != u.param) {
                continue;
            }
            OfxRectD fallbackRoI, fallbackRoD;
            regionsWith(f, f.fallback, &fallbackRoI, &fallbackRoD);
            regionsWith(f, value, &roi, &rod);
            if ( SxCheck::fails(!equalRect(roi, fallbackRoI) || !equalRect(rod, fallbackRoD)) ) {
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
            if ( SxCheck::fails((status != kOfxStatOK) || !gPersistentMessage.empty() ||
                                 (*std::min_element( dst.data.begin(), dst.data.end() ) < 0.f)) ) {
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
    if ( SxCheck::fails(!in.plugin->getRegionOfDefinition(dargs, rod)) ) {
        std::printf("FAIL extend edges: no RoD\n");
    }

    return rod;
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

// Inverse transforms (canonical, output to source) on a 100 x 100 source: a rotation by degrees with a scale of k about
// (cx, cy), and the CornerPin from (0, 0), (100, 0), (100, 100), (0, 100) to the points to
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

// a render of the Extend Edges and folded edges checks (the rows* helpers are named after a former per-row rule): the
// plug-in's settings, and the host's render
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
    double scaleSteps = 0.; // TestTransform::scaleSteps
    OfxPointD rs = { 1., 1. };
    double par = 1.;
    bool fielded = false;
    OFX::FilterDownscaleEnum down = OFX::eFilterDownscaleSupersampling;
    bool masked = false;
    double mix = 1.;
    bool hasSrcMatrix = false; // a transform attached to the source image by the host (kFnOfxPropMatrix2D)
    double srcMatrix[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
    int folded = -1; // the folded edge handling attached with it (SxMock::setImageTransform; -1: none)
    bool blackOutside = false;
    bool hasImgRoD = false; // the source image's RoD is imgRoD, not its bounds (a host's crop of a larger image)
    OfxRectI imgRoD = { 0, 0, 0, 0 };
    bool project = false; // the render knows the 100 x 100 project (Rows (compat) in perspective: setRowsFormat)
    OfxPointD projectOffset = { 0., 0. }; // with project, its offset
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
    return { pixInt(std::floor(gSrcRoD.x1 * c.rs.x / c.par)), pixInt(std::floor(gSrcRoD.y1 * c.rs.y * rowsFs(c) )),
             pixInt(std::ceil(gSrcRoD.x2 * c.rs.x / c.par)), pixInt(std::ceil(gSrcRoD.y2 * c.rs.y * rowsFs(c) )) };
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
    in.plugin->scaleSteps = c.scaleSteps;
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
    if (c.project) {
        in.mock.props.d[kOfxImageEffectPropProjectSize] = { 100., 100. };
        in.mock.props.d[kOfxImageEffectPropProjectOffset] = { c.projectOffset.x, c.projectOffset.y };
        in.mock.props.d[kOfxImageEffectPropProjectExtent] = { 100., 100. };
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
    if ( SxCheck::fails(status != kOfxStatOK) ) {
        std::printf("FAIL render, %s: %s\n", c.id, OFX::mapStatusToString(status));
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

void hostClampRoI(const OfxRectD& rod, double stripX, double stripY, OfxRectD* roi);

// A tile rendered from the source image of the RoI action's source RoI (enclosed in pixels, within the source) equals
// the tile rendered from the whole source; with hostClamp, the RoI is first clamped as a host with the flag does
// (hostClampRoI)
template <class PIX>
void
rowsTile(const RowsCfg& c,
         const OfxRectI& tile,
         bool hostClamp = false)
{
    const OfxRectI sp = rowsSrcPix(c);
    const double fx = c.par / c.rs.x, fy = 1. / (c.rs.y * rowsFs(c) );
    const OfxRectD roi = { tile.x1 * fx, tile.y1 * fy, tile.x2 * fx, tile.y2 * fy };
    OfxRectD r = rowsRoI(c, roi);
    if (hostClamp) {
        hostClampRoI(gSrcRoD, 2. * c.par / c.rs.x, 2. / c.rs.y, &r);
    }
    const OfxRectI crop = {
        (std::max)( sp.x1, pixInt(std::floor(r.x1 / fx)) ), (std::max)( sp.y1, pixInt(std::floor(r.y1 / fy)) ),
        (std::min)( sp.x2, pixInt(std::ceil(r.x2 / fx)) ), (std::min)( sp.y2, pixInt(std::ceil(r.y2 / fy)) )
    };
    if ( (crop.x1 >= crop.x2) || (crop.y1 >= crop.y2) ) {
        SxCheck::fails(true); // the tile's one check (the comparison below), failed
        std::printf("FAIL tile %s (%d %d %d %d): the source RoI (%g %g %g %g) misses the source\n", c.id, tile.x1, tile.y1,
                    tile.x2, tile.y2, r.x1, r.y1, r.x2, r.y2);

        return;
    }
    const double k = rowsMax<PIX>();
    const auto v = [k](int x, int y, int ch) { return rowsRamp(x, y, ch) * k; };
    const std::vector<PIX> whole = rowsRender<PIX>(c, tile, v, sp);
    const std::vector<PIX> part = rowsRender<PIX>(c, tile, v, crop);
    if ( SxCheck::fails(std::memcmp( whole.data(), part.data(), whole.size() * sizeof(PIX) ) != 0) ) {
        std::printf("FAIL tile %s %s (%d %d %d %d): rendered from the source RoI (%d %d %d %d), it differs\n", c.id,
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
    if ( SxCheck::fails(diff) ) {
        std::printf("FAIL tiled %s: %d values differ from the whole render\n", c.id, diff);
    }
}

// the RoD action's RoD of the instance of a render of RowsCfg (render scale 1, PAR 1), enclosed in pixels
OfxRectI
rowsRoD(const RowsCfg& c)
{
    Instance in(c.masked, c.motionBlur, 0, c.extend);
    in.setBool(kParamFilterBlackOutside, c.blackOutside);
    in.mock.params.params[kParamFilterType]->value[0] = (double)c.filter;
    in.setDownscale(c.down);
    in.plugin->inverse = c.H;
    const OfxRectD r = rodOf(in);

    return { pixInt(std::floor(r.x1)), pixInt(std::floor(r.y1)), pixInt(std::ceil(r.x2)), pixInt(std::ceil(r.y2)) };
}

// the inverse transform of c in render pixels
OFX::Matrix3x3
rowsPixelH(const RowsCfg& c)
{
    return OFX::ofxsMatCanonicalToPixel(c.par, c.rs.x, c.rs.y, c.fielded) * c.H *
           OFX::ofxsMatPixelToCanonical(c.par, c.rs.x, c.rs.y, c.fielded);
}

// The RoD action's RoD of c in render pixels (rounded out), clipped to margin render pixels beyond the source (for an
// infinite RoD)
OfxRectI
extendWindow(const RowsCfg& c,
             int margin = 12)
{
    Instance in(c.masked, c.motionBlur, 0, c.extend);
    for (const char* clip : { kOfxImageEffectOutputClipName, kOfxImageEffectSimpleSourceClipName }) {
        in.mock.clips[clip]->d[kOfxImagePropPixelAspectRatio] = { c.par };
    }
    in.setBool(kParamFilterBlackOutside, c.blackOutside);
    in.mock.params.params[kParamFilterType]->value[0] = (double)c.filter;
    in.setDownscale(c.down);
    in.plugin->inverse = c.H;
    in.plugin->velocity = c.velocity;
    const OfxRectD r = rodOf(in);
    const OfxRectI sp = rowsSrcPix(c);
    const double fx = c.rs.x / c.par, fy = c.rs.y * rowsFs(c);
    const auto lo = [](double v, int l) { return pixInt( (std::max)( (double)l, std::floor(v) ) ); };
    const auto hi = [](double v, int h) { return pixInt( (std::min)( (double)h, std::ceil(v) ) ); };

    return { lo(r.x1 * fx, sp.x1 - margin), lo(r.y1 * fy, sp.y1 - margin), hi(r.x2 * fx, sp.x2 + margin), hi(r.y2 * fy, sp.y2 + margin) };
}

// The render of Extend Edges (openfx-misc#534), with Black Outside off, over its whole RoD (extendWindow), on the 8 x 6
// ramp (rowsRamp). Outside the transformed image, the filters clamp their taps to the source's edge, as everywhere with
// Black Outside off:
// - along the axes, with Downscale Filtering Supersampling, Exact and Rows, where the output pixels' centres map to
//   source pixels' centres (an integer translation, at every filter that copies pixels; a scale down by 3, with
//   Impulse), or with Impulse a magnification by 2: every pixel is the source pixel under its centre's source point,
//   clamped to the source, bit for bit; outside the source, the edge pixels;
// - rotated by 30 degrees, with Impulse and Bilinear (Supersampling and Exact, which nothing scales down): every pixel
//   is the filter at its source point clamped to the source's pixel centres, computed here (Impulse bit for bit,
//   Bilinear within 1e-6);
// - rotated, with Bilinear, Cubic, Keys with Clamp, Lanczos4 and Lanczos6, with Supersampling, Exact, Feline, Rows
//   (Rows' own filter) and None, at render scale 1 and 0.5, in float and in bytes, and with motion blur over a moving
//   transform (each sample clamps): every pixel is bit for bit the render of the source padded by edge replication (8
//   pixels on each side, beyond every filter's reach), which reads the same values without clamping. Box's area
//   overlap at the edge differs from it by less than 0.005. Where the transform scales down, a pixel outside the source
//   drops the downscale widening across the edge, so the padded source differs there: not checked;
// - tiles rendered from the source image of the RoI action's source RoI equal those rendered from the whole source, and
//   tiles rendered separately equal the whole render.
// Each case has pixels outside the source (the checks bite). Returns their number.
template <class PIX>
int
extendRender(const RowsCfg& c,
             double tol = 0.)
{
    const OfxRectI srcB = rowsSrcPix(c);
    const OfxRectI win = extendWindow(c);
    const OFX::Matrix3x3 H = rowsPixelH(c);
    const double k = rowsMax<PIX>();
    const auto ramp = [k](int x, int y, int ch) { return rowsRamp(x, y, ch) * k; };
    const std::vector<PIX> out = rowsRender<PIX>(c, win, ramp, srcB);
    // the padded source: the ramp clamped to the source
    const auto padded = [&](int x, int y, int ch) {
        return ramp( (std::max)( srcB.x1, (std::min)(x, srcB.x2 - 1) ), (std::max)( srcB.y1, (std::min)(y, srcB.y2 - 1) ), ch );
    };
    const OfxRectI padB = { srcB.x1 - 8, srcB.y1 - 8, srcB.x2 + 8, srcB.y2 + 8 };
    const std::vector<PIX> reference = rowsRender<PIX>(c, win, padded, padB);
    int wrong = 0, outside = 0;
    for (int y = win.y1; y < win.y2; ++y) {
        for (int x = win.x1; x < win.x2; ++x) {
            const OFX::Point3D p = H * OFX::Point3D(x + 0.5, y + 0.5, 1.);
            const double sx = p.x / p.z, sy = p.y / p.z;
            outside += (sx < srcB.x1 || sx >= srcB.x2 || sy < srcB.y1 || sy >= srcB.y2) ? 1 : 0;
            for (int ch = 0; ch < 4; ++ch) {
                const PIX got = rowsAt(out, win, x, y, ch);
                const PIX expected = rowsAt(reference, win, x, y, ch);
                const bool ok = (tol == 0.) ? (std::memcmp( &got, &expected, sizeof(PIX) ) == 0) :
                                (std::abs( (double)got - (double)expected ) <= tol * k);
                if ( !ok && (++wrong <= 3) ) {
                    std::printf("FAIL extend edges, %s %s: (%d, %d) channel %d is %.9g, not the padded source's %.9g\n", c.id,
                                rowsDepth<PIX>(), x, y, ch, (double)got, (double)expected);
                }
            }
        }
    }
    if ( SxCheck::fails(wrong || (outside == 0)) ) {
        std::printf("FAIL extend edges, %s %s: %d values differ from the padded source's, %d pixels outside the source\n", c.id,
                    rowsDepth<PIX>(), wrong, outside);
    }

    return outside;
}

// the value of the filter at the source point (sx, sy) of the ramp clamped to the source's pixel centres: Impulse, the
// nearest pixel; Bilinear, the bilinear interpolation of the four nearest
double
extendClampedFilter(OFX::FilterEnum filter,
                    const OfxRectI& b,
                    double sx,
                    double sy,
                    int ch)
{
    const double cx = (std::max)( b.x1 + 0.5, (std::min)(sx, b.x2 - 0.5) ), cy = (std::max)( b.y1 + 0.5, (std::min)(sy, b.y2 - 0.5) );
    if (filter == OFX::eFilterImpulse) {
        return rowsRamp( pixInt(std::floor(cx)), pixInt(std::floor(cy)), ch );
    }
    const int x0 = pixInt(std::floor(cx - 0.5)), y0 = pixInt(std::floor(cy - 0.5));
    const double fx = cx - 0.5 - x0, fy = cy - 0.5 - y0;
    const int x1 = (std::min)(x0 + 1, b.x2 - 1), y1 = (std::min)(y0 + 1, b.y2 - 1);

    return (1. - fy) * ( (1. - fx) * rowsRamp(x0, y0, ch) + fx * rowsRamp(x1, y0, ch) ) +
           fy * ( (1. - fx) * rowsRamp(x0, y1, ch) + fx * rowsRamp(x1, y1, ch) );
}

// The rendered pixels of c (float) against the filter at the clamped source points (extendClampedFilter, of filter),
// within tol (0: bit for bit, as float); returns the number of pixels outside the source
int
extendClamped(const RowsCfg& c,
              OFX::FilterEnum filter,
              double tol)
{
    const OfxRectI srcB = rowsSrcPix(c);
    const OfxRectI win = extendWindow(c);
    const OFX::Matrix3x3 H = rowsPixelH(c);
    const std::vector<float> out = rowsRender<float>(c, win);
    int wrong = 0, outside = 0;
    for (int y = win.y1; y < win.y2; ++y) {
        for (int x = win.x1; x < win.x2; ++x) {
            const OFX::Point3D p = H * OFX::Point3D(x + 0.5, y + 0.5, 1.);
            const double sx = p.x / p.z, sy = p.y / p.z;
            outside += (sx < srcB.x1 || sx >= srcB.x2 || sy < srcB.y1 || sy >= srcB.y2) ? 1 : 0;
            for (int ch = 0; ch < 4; ++ch) {
                const double expected = extendClampedFilter(filter, srcB, sx, sy, ch);
                const float got = rowsAt(out, win, x, y, ch);
                const bool ok = (tol == 0.) ? (got == (float)expected) : (std::abs(got - expected) <= tol);
                if ( !ok && (++wrong <= 3) ) {
                    std::printf("FAIL extend edges, %s: (%d, %d) channel %d is %.9g, not the filter at the clamped point %.9g\n", c.id, x,
                                y, ch, (double)got, expected);
                }
            }
        }
    }
    if ( SxCheck::fails(wrong || (outside == 0)) ) {
        std::printf("FAIL extend edges, %s: %d values differ from the filter at the clamped point, %d pixels outside the source\n",
                    c.id, wrong, outside);
    }

    return outside;
}

// The RoI of every tile of tw x th render pixels over win is valid (not inverted, finite), and the tile rendered from
// the source image of that RoI equals the tile rendered from the whole source (rowsTile), or the tile is transparent
// where the RoI misses the source; counts the tiles rendered from their RoI in *tiles. With hostClamp, the RoI is first
// clamped as a host with the flag does (hostClampRoI).
void
extendTiles(const RowsCfg& c,
            const OfxRectI& win,
            int tw,
            int th,
            int* tiles,
            bool hostClamp = false)
{
    const double fx = c.par / c.rs.x, fy = 1. / (c.rs.y * rowsFs(c) );
    int bad = 0;
    for (int y = win.y1; y < win.y2; y += th) {
        for (int x = win.x1; x < win.x2; x += tw) {
            const OfxRectI t = { x, y, (std::min)(x + tw, win.x2), (std::min)(y + th, win.y2) };
            OfxRectD r = rowsRoI(c, OfxRectD{ t.x1 * fx, t.y1 * fy, t.x2 * fx, t.y2 * fy });
            if (hostClamp) {
                hostClampRoI(gSrcRoD, 2. * c.par / c.rs.x, 2. / c.rs.y, &r);
            }
            if ( SxCheck::fails(!(r.x1 <= r.x2) || !(r.y1 <= r.y2) || OFX::Coords::rectIsInfinite(r)) ) {
                if (++bad <= 3) {
                    std::printf("FAIL extend edges, %s: tile (%d %d %d %d), the source RoI (%g %g %g %g) is not valid\n", c.id, t.x1, t.y1,
                                t.x2, t.y2, r.x1, r.y1, r.x2, r.y2);
                }
                continue;
            }
            // a RoI that misses the source is right for a tile that reads nothing (all behind the camera)
            const OfxRectI sp = rowsSrcPix(c);
            if ( (r.x2 / fx <= sp.x1) || (r.x1 / fx >= sp.x2) || (r.y2 / fy <= sp.y1) || (r.y1 / fy >= sp.y2) ) {
                const std::vector<float> d = rowsRender<float>(c, t);
                if ( SxCheck::fails(std::any_of(d.begin(), d.end(), [](float v) { return v != 0.f; })) ) {
                    std::printf("FAIL extend edges, %s: tile (%d %d %d %d) is not transparent, its source RoI (%g %g %g %g) "
                                "misses the source\n", c.id, t.x1, t.y1, t.x2, t.y2, r.x1, r.y1, r.x2, r.y2);
                }
                continue;
            }
            rowsTile<float>(c, t, hostClamp);
            ++*tiles;
        }
    }
}

// Extend Edges on, Black Outside off, on a 100 x 100 source (rowsRamp), Cubic unless said: the RoI of every tile is
// valid and the tiles from it equal the whole render (extendTiles), for
// - perspectives: the rows across the horizon (left of x = -50 is behind the camera; a tile all behind the camera, also
//   without Extend Edges, has a valid RoI), a vanishing point on the source's edge, a CornerPin whose output crosses the
//   horizon, and a CornerPin whose source's centre is behind the camera;
// - a source RoD (13, -7, 93, 77) that the 100 x 100 project doesn't contain, under a CornerPin, at render scale 0.5,
//   with PAR 2 or fields: tiles whose source region crosses the horizon get an infinite RoI, which falls back to the
//   project only after the edge clamp; also on a host with the flag that can transform, unmasked and masked, which
//   clamps the RoI itself (hostClampRoI): the fallback keeps the source when nothing of it is left, also where the RoI
//   only touches it;
// - a rotation at render scale 0.5, PAR 2, fields, and render scale 0.25 with PAR 0.9 and fields, and masked with
//   Mix 0.5 (also tiles rendered separately against the whole render);
// - transforms without an inverse (a null one, three aligned pins): the RoD, the RoI and the render end.
void
testExtendEdgesTiles()
{
    const OfxRectD savedSrcRoD = gSrcRoD;
    gSrcRoD = { 0., 0., 100., 100. };
    const double kHorizon[4][2] = { { 23., 98. }, { 65., 57. }, { 88., 23. }, { 33., 25. } };
    const double kFar[4][2] = { { 0., 0. }, { 100., 40. }, { 70., 100. }, { 40., 45. } };
    int tiles = 0;
    // the RoI of a tile all behind the camera, with and without Extend Edges
    for (int e = 0; e < 2; ++e) {
        RowsCfg c;
        c.H = OFX::Matrix3x3(1, 0, 0, 0, 1, 0, 0.02, 0, 1);
        c.filter = OFX::eFilterCubic;
        c.extend = e;
        const OfxRectD r = rowsRoI(c, OfxRectD{ -120., 0., -60., 20. });
        if ( SxCheck::fails(!(r.x1 <= r.x2) || !(r.y1 <= r.y2)) ) {
            std::printf("FAIL extend edges, behind the camera, Extend Edges %d: the source RoI (%g %g %g %g)\n", e, r.x1, r.y1, r.x2, r.y2);
        }
    }
    const struct
    {
        const char* id;
        OFX::Matrix3x3 H;
        OfxRectI win;
    } perspectives[] = {
        { "behind the camera", OFX::Matrix3x3(1, 0, 0, 0, 1, 0, 0.02, 0, 1), { -120, 0, 60, 40 } },
        { "a vanishing point on the edge", OFX::Matrix3x3(0, 1, 0, 1, 0, 0, -0.02, 0, 1), { -20, 0, 120, 30 } },
        { "the horizon's CornerPin", rowsCornerPin(kHorizon), { 0, 0, 110, 110 } },
        { "a CornerPin whose source's centre is behind the camera", rowsCornerPin(kFar), { -10, -10, 115, 115 } },
    };
    for (const auto& p : perspectives) {
        RowsCfg c;
        c.id = p.id;
        c.H = p.H;
        c.filter = OFX::eFilterCubic;
        extendTiles(c, p.win, 13, 11, &tiles);
    }
    // the source RoD beyond the project, a CornerPin across the horizon
    {
        gSrcRoD = { 13., -7., 93., 77. };
        const struct
        {
            const char* id;
            double par;
            bool fielded;
        } geometries[] = { { "source beyond the project, render scale 0.5", 1., false },
                           { "source beyond the project, render scale 0.5, PAR 2", 2., false },
                           { "source beyond the project, render scale 0.5, fielded", 1., true } };
        for (const auto& g : geometries) {
            RowsCfg c;
            c.id = g.id;
            c.H = rowsCornerPin(kCornerPinTo);
            c.filter = OFX::eFilterCubic;
            c.rs = { 0.5, 0.5 };
            c.par = g.par;
            c.fielded = g.fielded;
            extendTiles(c, OfxRectI{ 0, -10, 101, 101 }, 7, 37, &tiles);
            rowsTile<float>(c, { 99, 0, 100, 100 });
            // the plug-in's own clamp comes before the fallback: the RoI of that tile, whose source region crosses the
            // horizon (at render scale 0.5, also fielded; at PAR 2 it doesn't), is an edge strip, not the whole source
            {
                const double fx = c.par / c.rs.x, fy = 1. / (c.rs.y * rowsFs(c) );
                const OfxRectD r = rowsRoI(c, OfxRectD{ 99. * fx, 0., 100. * fx, 100. * fy });
                if ( SxCheck::fails((r.x2 - r.x1) * 2. > (gSrcRoD.x2 - gSrcRoD.x1)) ) {
                    std::printf("FAIL extend edges, %s: the source RoI (%g %g %g %g) of the tile across the horizon is not an edge "
                                "strip\n", c.id, r.x1, r.y1, r.x2, r.y2);
                }
            }
            // on a host with the flag that can transform, unmasked (it applies the transform) and masked: the host owns
            // the edge clamp, which it applies to the action's RoI (hostClampRoI), so the action must not lose the edge
            // before
            const bool savedCanTransform = OFX::getImageEffectHostDescription()->canTransform;
            OFX::getImageEffectHostDescription()->canTransform = true;
            SxMock::setSupportsTransformEdges(true);
            for (bool masked : { false, true }) {
                const std::string id = std::string(g.id) + (masked ? ", masked" : "") + ", the host clamps";
                c.id = id.c_str();
                c.masked = masked;
                extendTiles(c, OfxRectI{ 0, -10, 101, 101 }, 7, 37, &tiles, true);
                rowsTile<float>(c, { 99, 0, 100, 100 }, true);
            }
            SxMock::setSupportsTransformEdges(false);
            OFX::getImageEffectHostDescription()->canTransform = savedCanTransform;
        }
        // the same host, an infinite RoI that only touches the source, beyond the project: w = x / 64 + 1, and the
        // output row y = -20 is the source row -8, the source's bottom edge, for every x in front of the camera
        {
            gSrcRoD = { -50., -8., 100., 100. };
            const bool savedCanTransform = OFX::getImageEffectHostDescription()->canTransform;
            OFX::getImageEffectHostDescription()->canTransform = true;
            SxMock::setSupportsTransformEdges(true);
            for (bool masked : { false, true }) {
                RowsCfg c;
                c.id = masked ? "a RoI that touches the source, masked, the host clamps" : "a RoI that touches the source, the host clamps";
                c.H = OFX::Matrix3x3(1, 0, 0, -0.125, 1, 12, 1. / 64., 0, 1);
                c.masked = masked;
                rowsTile<float>(c, { -128, -30, 0, -20 }, true);
            }
            SxMock::setSupportsTransformEdges(false);
            OFX::getImageEffectHostDescription()->canTransform = savedCanTransform;
        }
        gSrcRoD = { 0., 0., 100., 100. };
    }
    // render scale, PAR, fields, and masked with Mix 0.5
    {
        const struct
        {
            const char* id;
            OfxPointD rs;
            double par;
            bool fielded;
            bool masked;
        } geometries[] = {
            { "rotated, render scale 0.5", { 0.5, 0.5 }, 1., false, false }, { "rotated, PAR 2", { 1., 1. }, 2., false, false },
            { "rotated, fielded", { 1., 1. }, 1., true, false },
            { "rotated, render scale 0.25, PAR 0.9, fielded", { 0.25, 0.25 }, 0.9, true, false },
            { "rotated, masked, Mix 0.5", { 1., 1. }, 1., false, true },
        };
        for (const auto& g : geometries) {
            RowsCfg c;
            c.id = g.id;
            c.H = rowsRotation(30., 0.8);
            c.filter = OFX::eFilterCubic;
            c.rs = g.rs;
            c.par = g.par;
            c.fielded = g.fielded;
            c.masked = g.masked;
            c.mix = g.masked ? 0.5 : 1.;
            c.win = extendWindow(c, 8);
            extendTiles(c, c.win, 13, 11, &tiles);
            rowsTiled<float>(c);
        }
    }
    // transforms without an inverse
    for (const OFX::Matrix3x3& H : { OFX::Matrix3x3(0, 0, 0, 0, 0, 0, 0, 0, 0), OFX::Matrix3x3(1, 2, 0, 2, 4, 0, 0, 0, 1) }) {
        RowsCfg c;
        c.id = "no inverse";
        c.H = H;
        c.filter = OFX::eFilterCubic;
        const OfxRectI win = extendWindow(c);
        (void)rowsRender<float>(c, OfxRectI{ 0, 0, 64, 4 });
        const OfxRectD r = rowsRoI(c, OfxRectD{ 0., 0., 64., 4. });
        if ( SxCheck::fails(!(win.x1 <= win.x2) || !(win.y1 <= win.y2) || !(r.x1 <= r.x2) || !(r.y1 <= r.y2)) ) {
            std::printf("FAIL extend edges, no inverse: the RoD (%d %d %d %d), the source RoI (%g %g %g %g)\n", win.x1, win.y1,
                        win.x2, win.y2, r.x1, r.y1, r.x2, r.y2);
        }
    }
    std::printf("extend edges, tiles: %d tiles from their RoI\n", tiles);
    gSrcRoD = savedSrcRoD;
}

// Rows (compat) in perspective, Black Outside: its widths across a row come from the row's ends inside the source
// (ofxsFilterRowsCrossOfRow), which a tile may not hold, so its source RoI is wider (ofxsFilterRowsWidthsRegion, from the
// source RoD), and they depend on the project's format (setRowsFormat). On a keystone that shrinks the 100 x 100 source
// by about 3, with an output that passes the format on the right, Cubic and Lanczos4: the RoI of every tile is valid
// and the tiles rendered from it equal those rendered from the whole source (extendTiles, the source image keeping the
// source's RoD), and tiles rendered separately equal the whole render (rowsTiled), at render scale 1 and 0.5, with a
// PAR of 16/15, with a source cropped on its left, without the project, and fielded. With an infinite source RoD, or a
// finite one beyond the int range in pixels (+-2e9 at PAR 0.5), the RoI of a tile is valid and holds the one of the
// finite RoD (the widths of every column of its rows, up to the cap); a project offset beyond that range renders as no
// project. Motion blur over a shutter whose samples are all the same image (as different matrices) renders exactly as
// without motion blur.
// These cases check that code path and the tiles against the whole render, but none of them fails without the widened
// region: Rows' own margins already cover the widths at the row's ends there, also with Lanczos6, tiles of 5 x 3
// pixels, stronger keystones and other corner pins (measured). The widening is a bound that no tested case needs yet.
void
testRowsCompatTiles()
{
    const OfxRectD savedSrcRoD = gSrcRoD;
    // the source's right edge three times shorter than its left; and a steep one, where the widths at a row's ends
    // are up to 6 times the bound over a tile (the source RoI may need the row's ends, ofxsFilterRowsWidthsRegion)
    const double kKeystone[4][2] = { { 0., 0. }, { 110., 35. }, { 110., 65. }, { 0., 100. } };
    const double kSteep[4][2] = { { 25., 119. }, { 12., 90. }, { 11., 106. }, { -2., 97. } };
    int tiles = 0;
    const struct
    {
        const char* id;
        OfxPointD rs;
        double par;
        OfxRectD rod;
        bool project;
        OFX::FilterEnum filter;
        bool steep = false;
        bool fielded = false;
    } cases[] = {
        { "Rows (compat), keystone", { 1., 1. }, 1., { 0., 0., 100., 100. }, true, OFX::eFilterCubic },
        { "Rows (compat), keystone, Lanczos4", { 1., 1. }, 1., { 0., 0., 100., 100. }, true, OFX::eFilterLanczos4 },
        { "Rows (compat), keystone, render scale 0.5", { 0.5, 0.5 }, 1., { 0., 0., 100., 100. }, true, OFX::eFilterCubic },
        { "Rows (compat), keystone, PAR 16/15", { 1., 1. }, 16. / 15., { 0., 0., 100., 100. }, true, OFX::eFilterCubic },
        { "Rows (compat), keystone, source cropped on its left", { 1., 1. }, 1., { 13., 0., 100., 100. }, true, OFX::eFilterCubic },
        { "Rows (compat), keystone, no project", { 1., 1. }, 1., { 0., 0., 100., 100. }, false, OFX::eFilterCubic },
        { "Rows (compat), steep keystone", { 1., 1. }, 1., { 0., 0., 100., 100. }, true, OFX::eFilterCubic, true },
        { "Rows (compat), steep keystone, Lanczos4, render scale 0.5", { 0.5, 0.5 }, 1., { 0., 0., 100., 100. }, true, OFX::eFilterLanczos4, true },
        { "Rows (compat), keystone, fielded", { 1., 1. }, 1., { 0., 0., 100., 100. }, true, OFX::eFilterCubic, false, true },
    };
    for (const auto& k : cases) {
        gSrcRoD = k.rod;
        RowsCfg c;
        c.id = k.id;
        c.H = rowsCornerPin(k.steep ? kSteep : kKeystone);
        c.filter = k.filter;
        c.extend = -1;
        c.blackOutside = true;
        c.down = OFX::eFilterDownscaleRowsCompat;
        c.rs = k.rs;
        c.par = k.par;
        c.fielded = k.fielded;
        c.project = k.project;
        c.hasImgRoD = true;
        c.imgRoD = rowsSrcPix(c);
        // the window in render pixels, whose rows are field lines when fielded (as in rowsSrcPix)
        const double fx = c.rs.x / c.par, fy = c.rs.y * rowsFs(c);
        c.win = k.steep ? OfxRectI{ pixInt(std::floor(-5. * fx)), pixInt(std::floor(85. * fy)), pixInt(std::ceil(30. * fx)), pixInt(std::ceil(125. * fy)) } :
                OfxRectI{ 0, 0, pixInt(std::ceil(120. * fx)), pixInt(std::ceil(100. * fy)) };
        extendTiles(c, c.win, 13, 11, &tiles);
        rowsTiled<float>(c);
    }
    // Rows in perspective, whose widths come from each pixel's derivatives: the same keystones, Cubic and Lanczos6,
    // with and without Black Outside, and one that magnifies the source three times along its rows while it shrinks it
    // across them on the right (|Jxx| about 1/3): the tiles from their RoI equal those from the whole source, and the
    // tiled render the whole one
    const double kMagnified[4][2] = { { 0., 0. }, { 300., 40. }, { 300., 60. }, { 0., 100. } };
    const struct
    {
        const char* id;
        const double (*pins)[2];
        OFX::FilterEnum filter;
        bool blackOutside;
        OfxRectI win;
    } rowsCases[] = {
        { "Rows, keystone", kKeystone, OFX::eFilterCubic, true, { 0, 0, 120, 100 } },
        { "Rows, keystone, Lanczos6", kKeystone, OFX::eFilterLanczos6, true, { 0, 0, 120, 100 } },
        { "Rows, keystone, no Black Outside", kKeystone, OFX::eFilterCubic, false, { 0, 0, 120, 100 } },
        { "Rows, steep keystone, Lanczos6", kSteep, OFX::eFilterLanczos6, true, { -5, 85, 30, 125 } },
        { "Rows, keystone magnified along the rows", kMagnified, OFX::eFilterCubic, true, { 0, 0, 310, 100 } },
        { "Rows, keystone magnified along the rows, Lanczos6", kMagnified, OFX::eFilterLanczos6, true, { 0, 0, 310, 100 } },
    };
    gSrcRoD = { 0., 0., 100., 100. };
    for (const auto& k : rowsCases) {
        RowsCfg c;
        c.id = k.id;
        c.H = rowsCornerPin(k.pins);
        c.filter = k.filter;
        c.extend = -1;
        c.blackOutside = k.blackOutside;
        c.down = OFX::eFilterDownscaleRows;
        c.hasImgRoD = true;
        c.imgRoD = rowsSrcPix(c);
        c.win = k.win;
        extendTiles(c, c.win, 13, 11, &tiles);
        rowsTiled<float>(c);
    }
    // an infinite source RoD: the RoI of each tile holds the one of the finite RoD
    {
        RowsCfg c;
        c.id = "Rows (compat), keystone, infinite source";
        c.H = rowsCornerPin(kKeystone);
        c.filter = OFX::eFilterCubic;
        c.extend = -1;
        c.blackOutside = true;
        c.down = OFX::eFilterDownscaleRowsCompat;
        int bad = 0;
        for (int y = 0; y < 100; y += 11) {
            for (int x = 0; x < 120; x += 13) {
                const OfxRectD t = { (double)x, (double)y, x + 13., y + 11. };
                gSrcRoD = { 0., 0., 100., 100. };
                const OfxRectD finite = rowsRoI(c, t);
                gSrcRoD = { (double)kOfxFlagInfiniteMin, (double)kOfxFlagInfiniteMin, (double)kOfxFlagInfiniteMax, (double)kOfxFlagInfiniteMax };
                const OfxRectD r = rowsRoI(c, t);
                if ( SxCheck::fails(!(r.x1 <= r.x2) || !(r.y1 <= r.y2) || !(r.x1 <= finite.x1) || !(r.x2 >= finite.x2) || !(r.y1 <= finite.y1) ||
                                     !(r.y2 >= finite.y2)) ) {
                    if (++bad <= 3) {
                        std::printf("FAIL %s: tile (%d %d), the source RoI (%g %g %g %g) does not hold the finite RoD's (%g %g %g %g)\n",
                                    c.id, x, y, r.x1, r.y1, r.x2, r.y2, finite.x1, finite.y1, finite.x2, finite.y2);
                    }
                }
            }
        }
    }
    // a finite source RoD beyond the int range in pixels: at a PAR below 1, a RoD inside the int range (finite for
    // rectIsInfinite) is wider in pixels, here +-2e9 at PAR 0.5, +-4e9 pixels in x. Its conversion is clamped, not cast
    // (functional_transform3x3_roi_sanitize), and the RoI of each tile holds the one of the 100 x 100 RoD
    {
        RowsCfg c;
        c.id = "Rows (compat), keystone, PAR 0.5, a source RoD of 2e9";
        c.H = rowsCornerPin(kKeystone);
        c.filter = OFX::eFilterCubic;
        c.extend = -1;
        c.blackOutside = true;
        c.down = OFX::eFilterDownscaleRowsCompat;
        c.par = 0.5;
        int bad = 0;
        for (int y = 0; y < 100; y += 11) {
            for (int x = 0; x < 120; x += 13) {
                const OfxRectD t = { (double)x, (double)y, x + 13., y + 11. };
                gSrcRoD = { 0., 0., 100., 100. };
                const OfxRectD finite = rowsRoI(c, t);
                gSrcRoD = { -2e9, -2e9, 2e9, 2e9 };
                const OfxRectD r = rowsRoI(c, t);
                if ( SxCheck::fails(!(r.x1 <= r.x2) || !(r.y1 <= r.y2) || !(r.x1 <= finite.x1) || !(r.x2 >= finite.x2) || !(r.y1 <= finite.y1) ||
                                    !(r.y2 >= finite.y2)) ) {
                    if (++bad <= 3) {
                        std::printf("FAIL %s: tile (%d %d), the source RoI (%g %g %g %g) does not hold the finite RoD's (%g %g %g %g)\n",
                                    c.id, x, y, r.x1, r.y1, r.x2, r.y2, finite.x1, finite.y1, finite.x2, finite.y2);
                    }
                }
            }
        }
    }
    // motion blur (renderRowsMotionBlur, one pixel per sample) over a shutter whose samples are all the same image (the
    // same projective transform, as matrices that differ by a power of 2, TestTransform::scaleSteps): the render without
    // motion blur, exactly, since the mean of equal floats in double is exact. Rows (compat)'s setup of each transform and
    // its widths across each row in perspective are cached there per transform and per row (a stale row's widths, or a
    // missing edge cut, would differ), with Black Outside, the project's format, Cubic and Lanczos4
    for (OFX::FilterEnum filter : { OFX::eFilterCubic, OFX::eFilterLanczos4 }) {
        gSrcRoD = { 0., 0., 100., 100. };
        RowsCfg c;
        c.id = (filter == OFX::eFilterCubic) ? "Rows (compat), keystone, motion blur over one image" :
               "Rows (compat), keystone, Lanczos4, motion blur over one image";
        c.H = rowsCornerPin(kKeystone);
        c.filter = filter;
        c.extend = -1;
        c.blackOutside = true;
        c.down = OFX::eFilterDownscaleRowsCompat;
        c.project = true;
        c.win = OfxRectI{ 0, 0, 120, 100 };
        const std::vector<float> still = rowsRender<float>(c, c.win);
        c.motionBlur = true;
        c.scaleSteps = 8.; // 4 matrices over the shutter of 0.5
        const std::vector<float> blurred = rowsRender<float>(c, c.win);
        size_t differ = 0;
        for (size_t i = 0; i < still.size(); ++i) {
            differ += (blurred[i] != still[i]);
        }
        if ( SxCheck::fails(still.empty() || (blurred.size() != still.size()) || (differ != 0)) ) {
            std::printf("FAIL %s: %zu of %zu values differ from the render without motion blur\n", c.id, differ, still.size());
        }
    }
    // a project offset beyond the int range of the pixels: its format is clamped, not converted
    // (functional_transform3x3_roi_sanitize), and it clips nothing, so the render is the one without a project
    {
        gSrcRoD = { 0., 0., 100., 100. };
        RowsCfg c;
        c.id = "Rows (compat), keystone, a project offset of 1e10";
        c.H = rowsCornerPin(kKeystone);
        c.filter = OFX::eFilterCubic;
        c.extend = -1;
        c.blackOutside = true;
        c.down = OFX::eFilterDownscaleRowsCompat;
        c.win = OfxRectI{ 0, 0, 120, 100 };
        const std::vector<float> none = rowsRender<float>(c, c.win);
        c.project = true;
        c.projectOffset = { 1e10, 1e10 };
        if ( SxCheck::fails(rowsRender<float>(c, c.win) != none) ) {
            std::printf("FAIL %s: the render differs from the one without a project\n", c.id);
        }
    }
    std::printf("rows and rows compat, tiles: %d tiles from their RoI\n", tiles);
    gSrcRoD = savedSrcRoD;
}

void
testExtendEdgesRender()
{
    static OfxImageEffectSuiteV1 es = *OFX::Private::gEffectSuite;
    es.clipGetRegionOfDefinition = clipGetRegionOfDefinition;
    es.clipGetImage = clipGetImage;
    es.abort = neverAbort;
    OfxImageEffectSuiteV1* const savedEffectSuite = OFX::Private::gEffectSuite;
    OFX::Private::gEffectSuite = &es;
    const OfxRectD savedSrcRoD = gSrcRoD;
    gSrcRoD = { 0., 0., 8., 6. };
    const OFX::FilterDownscaleEnum downs[] = { OFX::eFilterDownscaleSupersampling, OFX::eFilterDownscaleExact,
                                               OFX::eFilterDownscaleRows, OFX::eFilterDownscaleRowsCompat };
    const OFX::Matrix3x3 rot = rowsRotation(30., 1., 3.3, 2.6);
    int cases = 0, outside = 0;
    char id[128];
    // along the axes (output to source): translated by (-3, 2), scaled down by 3 (centre to centre), magnified by 2
    const struct
    {
        const char* id;
        OFX::Matrix3x3 H;
        bool impulseOnly;
    } axes[] = {
        { "translated", OFX::Matrix3x3(1., 0., -3., 0., 1., 2., 0., 0., 1.), false },
        { "scaled down by 3", OFX::Matrix3x3(3., 0., -8., 0., 3., -6., 0., 0., 1.), true },
        { "magnified by 2", OFX::Matrix3x3(0.5, 0., 1.3, 0., 0.5, 0.9, 0., 0., 1.), true },
    };
    for (const auto& a : axes) {
        for (OFX::FilterDownscaleEnum d : downs) {
            for (OFX::FilterEnum f :
                 { OFX::eFilterImpulse, OFX::eFilterBilinear, OFX::eFilterCubic, OFX::eFilterKeys, OFX::eFilterLanczos4 }) {
                if ( a.impulseOnly && (f != OFX::eFilterImpulse) ) {
                    continue;
                }
                std::snprintf(id, sizeof(id), "%s, downscale %d, filter %d", a.id, (int)d, (int)f);
                RowsCfg c;
                c.id = id;
                c.H = a.H;
                c.filter = f;
                c.down = d;
                // the source pixel under the clamped point (where the filter is at a pixel's centre)
                outside += extendClamped(c, OFX::eFilterImpulse, 0.);
                ++cases;
            }
        }
    }
    // rotated: the filter at the clamped point
    for (OFX::FilterDownscaleEnum d : { OFX::eFilterDownscaleSupersampling, OFX::eFilterDownscaleExact }) {
        for (OFX::FilterEnum f : { OFX::eFilterImpulse, OFX::eFilterBilinear }) {
            std::snprintf(id, sizeof(id), "rotated, clamped point, downscale %d, filter %d", (int)d, (int)f);
            RowsCfg c;
            c.id = id;
            c.H = rot;
            c.filter = f;
            c.down = d;
            outside += extendClamped(c, f, (f == OFX::eFilterImpulse) ? 0. : 1e-6);
            ++cases;
        }
    }
    // rotated: the padded source, at render scale 1 and 0.5, also in bytes and with motion blur over a moving transform
    for (OFX::FilterDownscaleEnum d : { OFX::eFilterDownscaleSupersampling, OFX::eFilterDownscaleExact,
                                        OFX::eFilterDownscaleFeline, OFX::eFilterDownscaleRows, OFX::eFilterDownscaleRowsCompat,
                                        OFX::eFilterDownscaleNone }) {
        for (const auto& f : { std::make_pair(OFX::eFilterBilinear, false), std::make_pair(OFX::eFilterCubic, false),
                               std::make_pair(OFX::eFilterKeys, true), std::make_pair(OFX::eFilterLanczos4, false),
                               std::make_pair(OFX::eFilterLanczos6, false), std::make_pair(OFX::eFilterBox, false) }) {
            for (int v = 0; v < 3; ++v) { // 0: render scale 1; 1: with motion blur; 2: render scale 0.5
                std::snprintf(id, sizeof(id), "rotated, padded source, downscale %d, filter %d, clamp %d%s", (int)d, (int)f.first,
                              (int)f.second, (v == 1) ? ", motion blur" : (v == 2) ? ", render scale 0.5" : "");
                RowsCfg c;
                c.id = id;
                c.H = rot;
                c.filter = f.first;
                c.clamp = f.second;
                c.down = d;
                c.motionBlur = (v == 1);
                c.velocity = (v == 1) ? 1.5 : 0.;
                c.rs = (v == 2) ? OfxPointD{ 0.5, 0.5 } : OfxPointD{ 1., 1. };
                const double tol = (f.first == OFX::eFilterBox) ? 0.005 : 0.;
                outside += extendRender<float>(c, tol);
                ++cases;
                if ( (v == 0) && (f.first == OFX::eFilterCubic) ) {
                    outside += extendRender<unsigned char>(c);
                    ++cases;
                    // tiles from the RoI's source, and tiles rendered separately
                    int tiles = 0;
                    c.win = extendWindow(c);
                    extendTiles(c, c.win, 3, 3, &tiles);
                    rowsTiled<float>(c);
                }
            }
        }
    }
    std::printf("extend edges, render: %d cases, %d pixels outside the source\n", cases, outside);
    testExtendEdgesTiles();
    testRowsCompatTiles();
    gSrcRoD = savedSrcRoD;
    OFX::Private::gEffectSuite = savedEffectSuite;
}

#ifdef OFXS_SUPPORT_HAS_TRANSFORM_EDGES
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
//   without, rotated; A with Extend Edges, and B scaled along the axes, without Black Outside (where the folded value
//   changes nothing), and with it inside the image of A's RoD (A's extended region, which B's own Black Outside would
//   leave black in the folded render);
// - a folded Extend Edges with an identity matrix (the upstream nodes cancel out) renders as the receiver's own Extend
//   Edges, also with the receiver's own Black Outside on;
// - with the receiver's own motion blur over a moving transform, a folded Extend Edges and a folded Black Outside render
//   as the receiver's own;
// - tiles of a folded Extend Edges, the source fetched as Natron does (the receiver's RoI mapped by the inverse of the
//   folded matrix), equal the whole render, also with the receiver's own Black Outside on. A host with the flag clamps
//   the mapped RoI to the source's edges (hostClampRoI, which is why the RoI action no longer moves it to the nearest
//   edge of the folded node's RoD): no tile that isn't transparent gets no source pixels, also with a rotated upstream
//   node and with nothing folded; and with a folded none whose RoD is only the image of the source, where a clamp by
//   the RoI action against that RoD would give the tiles the wrong edge pixels;
// - a folded value may repeat the edges where the receiver's own Black Outside is on: on a host with the flag that can
//   attach transforms, a receiver that the host can't fold (motion blur) still clamps its RoI to the source's edge;
// - where the host owns the clamp, the host's clamp of the RoI that the action leaves is the RoI that the action gives
//   without the flag (its own clamp);
// - with Black Outside on, the RoI is the same on a host that can attach transforms, with or without the flag, as on
//   one that can't.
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
            // inverse, x maps to 200)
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
                const bool atEdge = (r.x1 < gSrcRoD.x2) && (r.y1 < gSrcRoD.y2);
                std::printf("%s, host %s the flag: source RoI %g %g %g %g\n", c.id.c_str(), flag ? "with" : "without", r.x1, r.y1, r.x2, r.y2);
                const bool expected = !(flag && e.hostClamps);
                if ( SxCheck::fails(atEdge != expected) ) {
                    std::printf("FAIL %s, host %s the flag: the source RoI (%g %g %g %g) %s the source's corner\n", c.id.c_str(),
                                flag ? "with" : "without", r.x1, r.y1, r.x2, r.y2, atEdge ? "reaches" : "doesn't reach");
                }
            }
        }
        // a folded value may repeat the edges where the receiver's own Black Outside is on: on a host with the flag
        // that can attach transforms, a receiver with motion blur (which the host can't fold, so it doesn't own the
        // clamp) moves a RoI that misses the source to its corner; with Black Outside on and no flag, it doesn't
        {
            Instance in(false, true); // Black Outside on
            Case c;
            c.id = "transform edges, RoI edge clamp, Black Outside on, motion blur";
            c.H = OFX::Matrix3x3(1, 0, 200, 0, 1, 200, 0, 0, 1);
            c.rs = { 1., 1. };
            c.srcPar = c.dstPar = 1.;
            c.filter = OFX::eFilterCubic;
            c.fast = false;
            c.canTransform = true;
            c.masked = false;
            c.roi = { 10., 20., 30., 40. };
            for (int flag = 0; flag < 2; ++flag) {
                SxMock::setSupportsTransformEdges(flag != 0);
                const OfxRectD r = actionRoI(in, c, false);
                const bool atEdge = (r.x1 < gSrcRoD.x2) && (r.y1 < gSrcRoD.y2);
                if ( SxCheck::fails(atEdge != (flag != 0)) ) {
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
    // Outside off and Extend Edges on, on a host that can transform; masked (no mask, Mix 1) or not, at render scales 1
    // and 1/2, source PARs 1 and 2, with and without the prefilter, for source RoIs inside the source, across an edge,
    // beyond a side or a corner, and rotated across a corner. Where the mapped RoI misses the source (beyond a side or a
    // corner), the RoI that the action leaves must also miss it, and differ from its own clamped RoI: a plug-in that
    // still clamps on a host with the flag fails there, RoI by RoI (the clamp is idempotent, so the host's clamp alone
    // can't show it)
    {
        const bool savedCanTransform = OFX::getImageEffectHostDescription()->canTransform;
        gSrcRoD = { 0., 0., 100., 100. };
        const struct
        {
            const char* id;
            OFX::Matrix3x3 H;
            bool misses; // the source RoI misses the source on an axis
        } transforms[] = {
            { "inside", OFX::Matrix3x3(1, 0, 5, 0, 1, 5, 0, 0, 1), false },
            { "across the left edge", OFX::Matrix3x3(1, 0, -25, 0, 1, 30, 0, 0, 1), false },
            { "beyond the right side", OFX::Matrix3x3(1, 0, 200, 0, 1, 30, 0, 0, 1), true },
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
                    ++checked;
                    moved += equalRect(left, host) ? 0 : 1;
                    if (t.misses) {
                        const bool leftMisses = (left.x1 >= gSrcRoD.x2) || (left.x2 <= gSrcRoD.x1) || (left.y1 >= gSrcRoD.y2) ||
                                                (left.y2 <= gSrcRoD.y1);
                        if ( SxCheck::fails(!leftMisses || equalRect(left, own)) ) {
                            std::printf("FAIL %s, render scale %g, source PAR %g, prefilter %d: the action leaves %g %g %g %g, which "
                                        "%s the source, its own clamp gives %g %g %g %g\n", c.id.c_str(), c.rs.x, c.srcPar,
                                        prefilter ? 1 : 0, left.x1, left.y1, left.x2, left.y2, leftMisses ? "misses" : "reaches",
                                        own.x1, own.y1, own.x2, own.y2);
                        }
                    }
                    if ( SxCheck::fails(!equalRect(host, own)) ) {
                        std::printf("FAIL %s, render scale %g, source PAR %g, prefilter %d: the host's clamp gives %g %g %g %g, the "
                                    "action's own %g %g %g %g\n", c.id.c_str(), c.rs.x, c.srcPar, prefilter ? 1 : 0, host.x1, host.y1,
                                    host.x2, host.y2, own.x1, own.y1, own.x2, own.y2);
                    }
                }
            }
        }
        // the check bites: the host's clamp moves some RoIs that the action left
        if ( SxCheck::fails(moved == 0) ) {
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
            { 0, 1, false, 1, false },
            { 0, 0, true, 0, true },
        };
        for (const auto& ch : chains) {
            // the host's RoD of the upstream node, larger than the image: with Extend Edges, the union of its
            // transformed source and the source (the receiver's folded Extend Edges clamps to the image's bounds)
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
                    if ( SxCheck::fails((d != 0) || ( (t.folded != 0) && (bite == 0) ) || (n != 0)) ) {
                        std::printf("FAIL %s: %d values differ from the render with the folded setting, %d from the render of the "
                                    "receiver's settings (0: the check doesn't bite), %d differ from it without the host's flag\n", id,
                                    d, bite, n);
                    }
                }
            }
        }
    }

    // an identity matrix with a folded Extend Edges (the upstream nodes cancel out), the receiver's own Black Outside on:
    // the render of the receiver's own Extend Edges on the source, without a transform attached; without the folded
    // value, that of its Black Outside (the check bites)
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
        g.blackOutside = true;
        g.hasSrcMatrix = true;
        std::copy(identity, identity + 9, g.srcMatrix);
        g.folded = 2;
        const std::vector<float> folded = rowsRender<float>(g, g.win, ramp, srcB);
        g.folded = -1;
        const std::vector<float> plain = rowsRender<float>(g, g.win, ramp, srcB);
        const int d = rowsDiff(own, folded, r.win, all), bite = rowsDiff(own, plain, r.win, all);
        if ( SxCheck::fails((d != 0) || (bite == 0)) ) {
            std::printf("FAIL %s: %d values differ from the receiver's own Extend Edges, %d between that and its Black Outside "
                        "(0: the check doesn't bite)\n", r.id, d, bite);
        }
    }

    // the receiver's own motion blur, over a moving transform: a folded Extend Edges renders as the receiver's
    // own (every sample repeats the edges, testExtendEdgesRender), and a folded Black Outside renders as the receiver's own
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
            if ( SxCheck::fails((d != 0) || (bite == 0)) ) {
                std::printf("FAIL %s: %d values differ from the receiver's own setting with motion blur, %d without the folded value "
                            "(0: the check doesn't bite)\n", id, d, bite);
            }
        }
    }

    // tiles of a folded Extend Edges, with the source image fetched as Natron fetches it for a folded transform (the
    // receiver's RoI action, mapped to the source by the inverse of the folded matrix, extended to the 2-pixel strip at
    // the source's edge on each axis where it misses the source or overlaps it by less, since the receiver repeats
    // edges, and clipped to the source; the image's RoD is the source's, its bounds the crop): every 13 x 11 tile equals
    // the whole render, the upstream node translated or rotated, with or without the receiver's own Black Outside, with
    // nothing folded, and with a folded none (an upstream node without edge handling, whose RoD, which the RoI action
    // sees, is only the image of the source; the receiver's own edges repeat). The RoI action can't see the folded
    // value; the host does the edge clamp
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
            // the folded value, and the receiver's own Black Outside; nothing folded is the receiver's own render. All
            // of them repeat the edges: the host clamps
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
                        const OfxRectI crop = { (std::max)( srcB.x1, pixInt(std::floor(m.x1)) ), (std::max)( srcB.y1, pixInt(std::floor(m.y1)) ),
                                                (std::min)( srcB.x2, pixInt(std::ceil(m.x2)) ), (std::min)( srcB.y2, pixInt(std::ceil(m.y2)) ) };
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
                if ( SxCheck::fails((diff != 0) || (empty != 0)) ) {
                    std::printf("FAIL %s: of %d tiles, %d get no source pixels and are not transparent, and %d values differ from "
                                "the whole render\n", id, tiles, empty, diff);
                }
                std::printf("%s: of %d tiles, %d get no source pixels and are not transparent, %d values differ from the whole "
                            "render\n", id, tiles, empty, diff);
            }
        }
        OFX::getImageEffectHostDescription()->canTransform = savedCanTransform;
    }

    // with Black Outside on, the RoI is the same on a host that can attach transforms, with or without the flag, as on a
    // host that can't (with the flag, the host owns the edge clamp, which a folded Extend Edges needs). A tile beyond the
    // source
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
        if ( SxCheck::fails(!equalRect(r[0], r[1]) || !equalRect(r[1], r[2])) ) {
            std::printf("FAIL transform edges, RoI with Black Outside: (%g %g %g %g) on a host that can transform, (%g %g %g %g) on one "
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
            if ( SxCheck::fails((d != 0) || (t.bites && (bite == 0) ) || (kept == 0)) ) {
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

// Box under a perspective that the host concatenates from upstream (openfx-supportext#386): the render composes the
// receiver's inverse transform with the inverse of the matrix attached to the source image (kFnOfxPropMatrix2D), which
// the RoI action can't see, and Box integrates, under a perspective, the bounding box of each output pixel's projected
// corners (ofxsFilterPixelCornersBox), which holds the image of the pixel and lies within the bounding box of the image of
// the tile's covering pixels, which the host maps by its corners. Each tile of 13 x 11 and of 5 x 5
// pixels is rendered from the source image fetched as Natron fetches it for a folded transform (the receiver's source
// RoI mapped to the upstream source by the inverse of the matrix, the bounding box of its corners enclosed in pixels;
// with Black Outside off, extended to the 2-pixel strip at the source's edge, as the host that owns the edge clamp does;
// clipped to the source; the image's RoD is the source's), and equals the whole render within kBoxTile. The upstream
// node is a keystone whose source plane has its horizon 100 and 1000 rows above the bottom of the receiver's source (on a
// 100 x 900 and a 100 x 9000 source), and the first one rotated by 20 degrees; the receiver is scaled by 1/2, rotated
// by 10 degrees, or in perspective; Box with Supersampling, Exact, Feline and Rows, Black Outside on and off. The
// windows are near the far end of the upstream image, where the keystone compresses the source most. The bite: the
// footprints linearized at the pixel's centre (ofxsFilterInterpolate2DSuper's, what Box integrated before) that leave a
// tile's fetched image where it is not at the source's edge, counted per upstream node (nonzero). And an affine upstream
// node (a rotation and a scale) keeps the linearized footprint: with Black Outside off, the whole render equals
// ofxsFilterInterpolate2DSuper's per pixel, bit for bit.
constexpr double kBoxTile = 1e-6; // as transform3x3_paths' testRowsTiles: the order of the sums differs at rounding level

void
testBoxFoldedPerspective()
{
    static OfxImageEffectSuiteV1 es = *OFX::Private::gEffectSuite;
    es.clipGetRegionOfDefinition = clipGetRegionOfDefinition;
    es.clipGetImage = clipGetImage;
    es.abort = neverAbort;
    OfxImageEffectSuiteV1* const savedEffectSuite = OFX::Private::gEffectSuite;
    OFX::Private::gEffectSuite = &es;
    const OfxRectD savedSrcRoD = gSrcRoD;
    const bool savedCanTransform = OFX::getImageEffectHostDescription()->canTransform;
    OFX::getImageEffectHostDescription()->canTransform = true;
    SxMock::setSupportsTransformEdges(true);
    const auto ramp = [](int x, int y, int ch) { return rowsRamp(x, y, ch); };
    static constexpr OfxRectI anywhere = { INT_MIN, INT_MIN, INT_MAX, INT_MAX };

    // the upstream nodes: their forward matrix in pixels (upstream source to the receiver's source), and their source
    const double ra = 20. * kPi / 180., rc = std::cos(ra), rs = std::sin(ra);
    const OFX::Matrix3x3 rotation(rc, -rs, 50. - 50. * rc + 450. * rs, rs, rc, 450. - 50. * rs - 450. * rc, 0., 0., 1.);
    const OFX::Matrix3x3 keystone100(1., 0., 0., 0., 1., 0., 0., 0.01, 1.);
    const OFX::Matrix3x3 rotatedKeystone = keystone100 * rotation;
    struct Upstream
    {
        const char* id;
        OFX::Matrix3x3 M;
        OfxRectI srcB;
    } const ups[] = {
        { "keystone, horizon at 100 rows", keystone100, { 0, 0, 100, 900 } },
        { "keystone, horizon at 1000 rows", OFX::Matrix3x3(1., 0., 0., 0., 1., 0., 0., 0.001, 1.), { 0, 0, 100, 9000 } },
        { "rotated keystone", rotatedKeystone, { 0, 0, 100, 900 } },
    };
    // the receivers (canonical inverse, output to the receiver's source)
    OFX::Matrix3x3 perspective(1., 0., 0., 0., 1., 0., 0., 0., 1.);
    perspective(2,0) = 0.0002;
    perspective(2,1) = 0.0003;
    struct Receiver
    {
        const char* id;
        OFX::Matrix3x3 H;
    } const recs[] = {
        { "scaled by 1/2", OFX::Matrix3x3(2., 0., 0., 0., 2., 0., 0., 0., 1.) },
        { "rotated", rowsRotation(10., 1., 0., 0.) },
        { "perspective", perspective },
    };
    const OFX::FilterDownscaleEnum modes[] = { OFX::eFilterDownscaleSupersampling, OFX::eFilterDownscaleExact, OFX::eFilterDownscaleFeline,
                                               OFX::eFilterDownscaleRows, OFX::eFilterDownscaleRowsCompat };
    // the image of (x, y) by m; false behind the camera or at infinity
    const auto project = [](const OFX::Matrix3x3& m, double x, double y, double* px, double* py) {
        const OFX::Point3D p = m * OFX::Point3D(x, y, 1.);
        *px = p.x / p.z;
        *py = p.y / p.z;

        return p.z > 0.;
    };
    for (const Upstream& u : ups) {
        OFX::Matrix3x3 Minv;
        u.M.inverse(&Minv);
        // the image of the upstream source in the receiver's source, which the host reports as the RoD of the folded node
        OfxRectD rb = { 1e30, 1e30, -1e30, -1e30 };
        for (int k = 0; k < 4; ++k) {
            double px, py;
            project(u.M, (k & 1) ? u.srcB.x2 : u.srcB.x1, (k & 2) ? u.srcB.y2 : u.srcB.y1, &px, &py);
            rb = { (std::min)(rb.x1, px), (std::min)(rb.y1, py), (std::max)(rb.x2, px), (std::max)(rb.y2, py) };
        }
        gSrcRoD = rb;
        const OfxRectD band = { rb.x1 - 2., rb.y2 - 30., rb.x1 + 40., rb.y2 + 3. };
        int bite = 0, upTiles = 0, upDiffer = 0;
        for (const Receiver& r : recs) {
            OFX::Matrix3x3 Hfwd;
            r.H.inverse(&Hfwd);
            OfxRectD w = { 1e30, 1e30, -1e30, -1e30 };
            for (int k = 0; k < 4; ++k) {
                double px, py;
                project(Hfwd, (k & 1) ? band.x2 : band.x1, (k & 2) ? band.y2 : band.y1, &px, &py);
                w = { (std::min)(w.x1, px), (std::min)(w.y1, py), (std::max)(w.x2, px), (std::max)(w.y2, py) };
            }
            const OfxRectI win = { pixInt(std::floor(w.x1)), pixInt(std::floor(w.y1)), pixInt(std::ceil(w.x2)), pixInt(std::ceil(w.y2)) };
            // the inverse transform that the render integrates, in pixels (render scale 1, PAR 1)
            const OFX::Matrix3x3 C = Minv * r.H;
            for (OFX::FilterDownscaleEnum d : modes) {
                for (int blackOutside = 0; blackOutside < 2; ++blackOutside) {
                    char id[192];
                    std::snprintf(id, sizeof(id), "Box, folded perspective, upstream %s, receiver %s, %s, Black Outside %d", u.id, r.id,
                                  d == OFX::eFilterDownscaleSupersampling ? "Supersampling" : d == OFX::eFilterDownscaleExact ? "Exact" :
                                  d == OFX::eFilterDownscaleFeline ? "Feline" : "Rows", blackOutside);
                    RowsCfg c;
                    c.id = id;
                    c.H = r.H;
                    c.filter = OFX::eFilterBox;
                    c.down = d;
                    c.extend = 0;
                    c.blackOutside = (blackOutside != 0);
                    c.hasSrcMatrix = true;
                    std::copy(u.M.m, u.M.m + 9, c.srcMatrix);
                    c.hasImgRoD = true;
                    c.imgRoD = u.srcB;
                    c.win = win;
                    const std::vector<float> full = rowsRender<float>(c, c.win, ramp, u.srcB);
                    double worst = 0.;
                    int tiles = 0, differ = 0;
                    for (const OfxPointI ts : { OfxPointI{ 13, 11 }, OfxPointI{ 5, 5 } }) {
                        for (int ty = c.win.y1; ty < c.win.y2; ty += ts.y) {
                            for (int tx = c.win.x1; tx < c.win.x2; tx += ts.x) {
                                const OfxRectI t = { tx, ty, (std::min)(tx + ts.x, c.win.x2), (std::min)(ty + ts.y, c.win.y2) };
                                const OfxRectD roi = rowsRoI(c, { (double)t.x1, (double)t.y1, (double)t.x2, (double)t.y2 });
                                // (a corner behind the upstream camera: the whole source, as Natron's infinite box clipped)
                                OfxRectD m = { 1e30, 1e30, -1e30, -1e30 };
                                for (int k = 0; k < 4; ++k) {
                                    double px, py;
                                    if ( !project(Minv, (k & 1) ? roi.x2 : roi.x1, (k & 2) ? roi.y2 : roi.y1, &px, &py) ) {
                                        m = { -1e30, -1e30, 1e30, 1e30 };
                                        break;
                                    }
                                    m = { (std::min)(m.x1, px), (std::min)(m.y1, py), (std::max)(m.x2, px), (std::max)(m.y2, py) };
                                }
                                if (!c.blackOutside) {
                                    hostClampRoI({ (double)u.srcB.x1, (double)u.srcB.y1, (double)u.srcB.x2, (double)u.srcB.y2 }, 2., 2., &m);
                                }
                                const OfxRectI crop = { (std::max)( u.srcB.x1, pixInt(std::floor(m.x1)) ), (std::max)( u.srcB.y1, pixInt(std::floor(m.y1)) ),
                                                        (std::min)( u.srcB.x2, pixInt(std::ceil(m.x2)) ), (std::min)( u.srcB.y2, pixInt(std::ceil(m.y2)) ) };
                                if ( (crop.x1 >= crop.x2) || (crop.y1 >= crop.y2) ) {
                                    continue; // (the windows hold the image of the source: no tile misses it here)
                                }
                                ++tiles;
                                const std::vector<float> part = rowsRender<float>(c, t, ramp, crop);
                                bool same = true;
                                for (int y = t.y1; y < t.y2; ++y) {
                                    for (int x = t.x1; x < t.x2; ++x) {
                                        for (int ch = 0; ch < 4; ++ch) {
                                            const double e = std::abs( (double)rowsAt(full, c.win, x, y, ch) - (double)rowsAt(part, t, x, y, ch) );
                                            worst = (std::max)(worst, e);
                                            same = same && (e <= kBoxTile);
                                        }
                                        if ( (d != OFX::eFilterDownscaleSupersampling) || (blackOutside != 0) ) {
                                            continue; // (the same footprints in every case: counted once)
                                        }
                                        // the linearized footprint of a pixel whose centre maps inside the source, beyond
                                        // the fetched image where it is not at the source's edge
                                        double fx, fy, J[4];
                                        if ( !OFX::ofxsFilterTransformPixel(C, x, y, anywhere, false, &fx, &fy, J) ||
                                             !( (u.srcB.x1 <= fx) && (fx <= u.srcB.x2) && (u.srcB.y1 <= fy) && (fy <= u.srcB.y2) ) ) {
                                            continue;
                                        }
                                        const double hx = 0.5 * ( std::abs(J[0]) + std::abs(J[1]) ), hy = 0.5 * ( std::abs(J[2]) + std::abs(J[3]) );
                                        bite += ( ( (fx - hx < crop.x1) && (crop.x1 > u.srcB.x1) ) || ( (fx + hx > crop.x2) && (crop.x2 < u.srcB.x2) ) ||
                                                  ( (fy - hy < crop.y1) && (crop.y1 > u.srcB.y1) ) || ( (fy + hy > crop.y2) && (crop.y2 < u.srcB.y2) ) ) ? 1 : 0;
                                    }
                                }
                                differ += same ? 0 : 1;
                            }
                        }
                    }
                    upTiles += tiles;
                    upDiffer += differ;
                    if ( SxCheck::fails((differ != 0) || (tiles == 0)) ) {
                        std::printf("FAIL %s: window %d %d %d %d, of %d tiles, %d differ from the whole render by more than %g (at most %g)\n",
                                    id, win.x1, win.y1, win.x2, win.y2, tiles, differ, kBoxTile, worst);
                    }
                }
            }
        }
        if ( SxCheck::fails(bite == 0) ) {
            std::printf("FAIL Box, folded perspective, upstream %s: no linearized footprint leaves its tile's fetched image (the "
                        "check doesn't bite)\n", u.id);
        }
        std::printf("Box, folded perspective, upstream %s: %d of %d tiles differ from the whole render by more than %g; %d "
                    "linearized footprints would leave their tile's fetched image\n", u.id, upDiffer, upTiles, kBoxTile, bite);
    }

    // an affine upstream node: the composed transform is affine, and Box keeps the linearized footprint
    // (ofxsFilterInterpolate2DSuper), with Black Outside off (no antialiased edge), bit for bit
    {
        const double a = 0.4, ca = std::cos(a), sa = std::sin(a);
        const OFX::Matrix3x3 M(0.7 * ca, -0.7 * sa, 40., 0.7 * sa, 0.7 * ca, -15., 0., 0., 1.);
        OFX::Matrix3x3 Minv;
        M.inverse(&Minv);
        const OfxRectI srcB = { 0, 0, 100, 100 };
        gSrcRoD = foldedUpstreamRoD(M.m, false);
        RenderImage src( srcB, [](int, int) { return 0; } );
        for (int y = srcB.y1; y < srcB.y2; ++y) {
            for (int x = srcB.x1; x < srcB.x2; ++x) {
                for (int ch = 0; ch < 4; ++ch) {
                    src.set( srcB, x, y, ch, (float)rowsRamp(x, y, ch) );
                }
            }
        }
        const OFX::Image srcImg( src.props.handle() );
        for (const Receiver& r : recs) {
            if (r.H(2,0) != 0.) {
                continue; // (affine receivers only)
            }
            for (OFX::FilterDownscaleEnum d : modes) {
                RowsCfg c;
                c.id = "Box, folded affine";
                c.H = r.H;
                c.filter = OFX::eFilterBox;
                c.down = d;
                c.extend = 0;
                c.blackOutside = false;
                c.hasSrcMatrix = true;
                std::copy(M.m, M.m + 9, c.srcMatrix);
                c.win = { -10, -10, 90, 80 };
                const std::vector<float> got = rowsRender<float>(c, c.win, ramp, srcB);
                const OFX::Matrix3x3 C = Minv * r.H;
                int differ = 0;
                for (int y = c.win.y1; y < c.win.y2; ++y) {
                    for (int x = c.win.x1; x < c.win.x2; ++x) {
                        float ref[4] = { 0.f, 0.f, 0.f, 0.f };
                        double fx, fy, J[4];
                        // Rows keeps the derivatives outside the source; the others zero them beyond its edges
                        if ( OFX::ofxsFilterTransformPixel(C, x, y, OFX::ofxsFilterDownscaleIsRows(d) ? anywhere : srcB, false, &fx, &fy, J) ) {
                            OFX::ofxsFilterInterpolate2DSuper<float, 4, OFX::eFilterBox, false>(fx, fy, J[0], J[1], J[2], J[3], &srcImg, false, ref);
                        }
                        for (int ch = 0; ch < 4; ++ch) {
                            const float g = rowsAt(got, c.win, x, y, ch);
                            differ += ( std::memcmp( &g, &ref[ch], sizeof(float) ) != 0 ) ? 1 : 0;
                        }
                    }
                }
                if ( SxCheck::fails(differ != 0) ) {
                    std::printf("FAIL Box, folded affine, receiver %s, %s: %d values differ from ofxsFilterInterpolate2DSuper's\n", r.id,
                                d == OFX::eFilterDownscaleSupersampling ? "Supersampling" : d == OFX::eFilterDownscaleExact ? "Exact" :
                                d == OFX::eFilterDownscaleFeline ? "Feline" : "Rows", differ);
                }
            }
        }
        std::printf("Box, folded affine: the linearized footprint, bit for bit\n");
    }
    SxMock::setSupportsTransformEdges(false);
    OFX::getImageEffectHostDescription()->canTransform = savedCanTransform;
    gSrcRoD = savedSrcRoD;
    OFX::Private::gEffectSuite = savedEffectSuite;
}
#endif // OFXS_SUPPORT_HAS_TRANSFORM_EDGES

// an instance of a directional-blur plug-in (eTransform3x3ParamsTypeDirBlur, as DirBlur) with the inverse transform H of
// TestTransform::fetchDirBlur, the Amount, Centered and Motion Blur, and Fading 0; with deringing, the Deringing param
// (unchecked), which makes it a new version (eFilterClampNegative)
void
setDirBlur(Instance& in,
           const OFX::Matrix3x3& H,
           double amount,
           bool centered,
           double motionBlur,
           bool deringing = false)
{
    if (deringing) {
        in.mock.addParam(kParamFilterDeringing, kOfxParamTypeBoolean, V{0.});
    }
    in.mock.addParam(kParamTransform3x3DirBlurAmount, kOfxParamTypeDouble, V{amount});
    in.mock.addParam(kParamTransform3x3DirBlurCentered, kOfxParamTypeBoolean, V{centered ? 1. : 0.});
    in.mock.addParam(kParamTransform3x3DirBlurFading, kOfxParamTypeDouble, V{0.});
    in.mock.params.params[kParamTransform3x3MotionBlur]->value[0] = motionBlur;
    in.plugin.reset( new TestTransform(in.mock.handle(), false, OFX::Transform3x3Plugin::eTransform3x3ParamsTypeDirBlur,
                                       OFX::GPUApiSet()) );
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
            if ( SxCheck::fails(givesTransform(in, kDirBlurH, false)) ) {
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
            if ( SxCheck::fails((renderIdentity != (amount == 0.)) || !expectedValid || !gives || (err > 1e-12) || (edges != expectedEdges)) ) {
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
// (with clampNegative, by a new version with Clamp)
template <class Value>
std::vector<float>
renderDirBlur(double amount,
              bool centered,
              const OfxRectI& win,
              Value value,
              bool clampNegative = false)
{
    Instance in(false);
    setDirBlur(in, kDirBlurH, amount, centered, 0., clampNegative);
    in.setBool(kParamFilterClamp, clampNegative);
    in.mock.params.params[kParamFilterType]->value[0] = (double)OFX::eFilterImpulse;
    in.setBool(kParamFilterBlackOutside, false);
    in.setDownscale(OFX::eFilterDownscaleSupersampling);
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
    if ( SxCheck::fails(status != kOfxStatOK) ) {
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
            if ( SxCheck::fails(d != 0) ) {
                std::printf("FAIL %s: %s, %d values differ from the chain node by node\n", id,
                            gives ? "gives a transform" : "no transform", d);
            }
        }
    }
    gSrcRoD = savedSrcRoD;
    OFX::Private::gEffectSuite = savedEffectSuite;
}
#endif // OFXS_SUPPORT_HAS_TRANSFORM_EDGES

// The isIdentity action of a directional blur at Amount 0 with Clamp (#367): an identity without Clamp, in the released
// and the new versions (an instance with Deringing), and with the released Clamp; not with the new versions' Clamp,
// which sets the negative values to 0. Its render is then the source clipped at 0 (with OFXS_SUPPORT_HAS_TRANSFORM_EDGES,
// renderDirBlur), although the plug-in's transform at amount 0 is not the identity (TestTransform::fetchDirBlur): the
// identity comes from the Amount, as in isIdentity.
void
testDirBlurClampIdentity()
{
    for (const bool newVersion : { false, true }) {
        for (const bool clamp : { false, true }) {
            Instance in(false);
            setDirBlur(in, kDirBlurH, 0., false, 1., newVersion);
            in.setBool(kParamFilterClamp, clamp);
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
            const bool identity = static_cast<OFX::ImageEffect&>(*in.plugin).isIdentity(iargs, identityClip, identityTime,
                                                                                      identityView, identityPlane);
#else
            const bool identity = static_cast<OFX::ImageEffect&>(*in.plugin).isIdentity(iargs, identityClip, identityTime);
#endif
            if ( SxCheck::fails(identity != !(newVersion && clamp)) ) {
                std::printf("FAIL directional blur, Amount 0, %s versions, Clamp %d: isIdentity says %d\n",
                            newVersion ? "new" : "released", (int)clamp, (int)identity);
            }
        }
    }
#ifdef OFXS_SUPPORT_HAS_TRANSFORM_EDGES
    // the new versions' render with Clamp at Amount 0: the source, its negative values set to 0
    static OfxImageEffectSuiteV1 es = *OFX::Private::gEffectSuite;
    es.clipGetRegionOfDefinition = clipGetRegionOfDefinition;
    es.clipGetImage = clipGetImage;
    es.abort = neverAbort;
    OfxImageEffectSuiteV1* const savedEffectSuite = OFX::Private::gEffectSuite;
    OFX::Private::gEffectSuite = &es;
    const OfxRectD savedSrcRoD = gSrcRoD;
    gSrcRoD = { 0., 0., 100., 100. };
    const auto value = [](int x, int y, int ch) { return 0.1 * (x - 50) - 0.05 * (y - 40) + 0.5 * ch; };
    const OfxRectI win = { 10, 10, 90, 90 };
    const std::vector<float> out = renderDirBlur(0., false, win, value, true);
    int differ = 0;
    for (int y = win.y1; y < win.y2; ++y) {
        for (int x = win.x1; x < win.x2; ++x) {
            for (int ch = 0; ch < 4; ++ch) {
                const float expected = (std::max)( (float)value(x, y, ch), 0.f );
                differ += ( out[( (size_t)(y - win.y1) * (win.x2 - win.x1) + (x - win.x1) ) * 4 + ch] != expected );
            }
        }
    }
    if ( SxCheck::fails(differ) ) {
        std::printf("FAIL directional blur, Amount 0, new versions, Clamp: %d values differ from the source clipped at 0\n",
                    differ);
    }
    gSrcRoD = savedSrcRoD;
    OFX::Private::gEffectSuite = savedEffectSuite;
#endif
}

// Motion blur over a shutter that doesn't contain the current time (#419): a Shutter Custom Offset of 1 and a shutter
// of 0.5, with a transform that is the identity at time 0 (isIdentity(0)) and the same translation by 3 in x over the
// whole shutter, so that the render keeps one transform, the one at the shutter's start. In a new version (the Deringing
// param, whose pass-through at the identity is the one that went wrong), the render is the translated source, not the
// source passed through; the isIdentity action says no identity; the RoI is the translated one; and with Extend Edges on
// and Black Outside off, the RoD covers the source RoD as well as its translated image, as for any transform that is not
// the identity. The controls, which the fix doesn't change: a transform that is the identity over the shutter too passes
// the source through, bit for bit, and its RoD is the source RoD.
void
testShutterOffTimeIdentity()
{
    static OfxImageEffectSuiteV1 es = *OFX::Private::gEffectSuite;
    es.clipGetRegionOfDefinition = clipGetRegionOfDefinition;
    es.clipGetImage = clipGetImage;
    es.abort = neverAbort;
    OfxImageEffectSuiteV1* const savedEffectSuite = OFX::Private::gEffectSuite;
    OFX::Private::gEffectSuite = &es;
    const OfxRectD savedSrcRoD = gSrcRoD;
    gSrcRoD = { 0., 0., 40., 30. };
    const OfxRectI srcB = { 0, 0, 40, 30 };
    const double shift = 3.;
    for (const bool moved : { true, false }) {
        const char* const id = moved ? "identity at time, translated over the shutter" : "identity over the shutter";
        Instance in(false, true, (int)eShutterOffsetCustom, /*extendEdges=*/1);
        in.mock.addParam(kParamFilterDeringing, kOfxParamTypeBoolean, V{0.});
        in.mock.params.params[kParamShutterCustomOffset]->value[0] = 1.;
        in.mock.params.params[kParamFilterType]->value[0] = (double)OFX::eFilterImpulse;
        in.setBool(kParamFilterBlackOutside, false);
        in.setDownscale(OFX::eFilterDownscaleSupersampling);
        in.construct(false, true);
        in.plugin->inverse.setIdentity();
        in.plugin->identity = true;
        in.plugin->offTimeShift = moved ? shift : 0.;

        // the isIdentity action
        OFX::IsIdentityArguments iargs;
        iargs.time = 0.;
        iargs.renderScale.x = iargs.renderScale.y = 1.;
        iargs.renderWindow = { 0, 0, 30, 30 };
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
        const bool identity = static_cast<OFX::ImageEffect&>(*in.plugin).isIdentity(iargs, identityClip, identityTime,
                                                                                  identityView, identityPlane);
#else
        const bool identity = static_cast<OFX::ImageEffect&>(*in.plugin).isIdentity(iargs, identityClip, identityTime);
#endif
        if ( SxCheck::fails(moved && identity) ) {
            std::printf("FAIL shutter off time, %s: the isIdentity action says identity\n", id);
        }

        // the RoI of the window (0, 0)-(30, 30): from x = 3 (the source pixels the render reads), with the translation
        OFX::RegionsOfInterestArguments rargs;
        rargs.time = 0.;
        rargs.renderScale.x = rargs.renderScale.y = 1.;
        rargs.regionOfInterest = { 0., 0., 30., 30. };
#ifdef OFX_EXTENSIONS_NUKE
        rargs.view = 0;
#endif
        rargs.isThumbnailRender = false;
        RoISetter setter;
        in.plugin->getRegionsOfInterest(rargs, setter);
        const double dx = moved ? shift : 0.;
        if ( SxCheck::fails(!setter.set || (setter.roi.x1 > dx) || (setter.roi.x2 < 30. + dx)) ) {
            std::printf("FAIL shutter off time, %s: source RoI (%g, %g)-(%g, %g) misses x in [%g, %g]\n", id, setter.roi.x1,
                        setter.roi.y1, setter.roi.x2, setter.roi.y2, dx, 30. + dx);
        }

        // the RoD, with Extend Edges: the source RoD and its translated image
        OFX::RegionOfDefinitionArguments dargs;
        dargs.time = 0.;
        dargs.renderScale.x = dargs.renderScale.y = 1.;
#ifdef OFX_EXTENSIONS_NUKE
        dargs.view = 0;
#endif
        dargs.isThumbnailRender = false;
        OfxRectD rod = { 0., 0., 0., 0. };
        const bool hasRoD = in.plugin->getRegionOfDefinition(dargs, rod);
        const OfxRectD expectedRoD = { -dx, 0., 40., 30. };
        if ( SxCheck::fails(!hasRoD || !equalRect(rod, expectedRoD)) ) {
            std::printf("FAIL shutter off time, %s, Extend Edges: RoD (%g, %g)-(%g, %g), expected (%g, %g)-(%g, %g)\n", id,
                        rod.x1, rod.y1, rod.x2, rod.y2, expectedRoD.x1, expectedRoD.y1, expectedRoD.x2, expectedRoD.y2);
        }

        // the render of the window (0, 0)-(30, 30), Impulse: the source at (x + 3, y), or the source itself
        RenderImageOf<float> src( srcB, [](int x, int y) { return x + 100 * y; } );
        const OfxRectI win = { 0, 0, 30, 30 };
        RenderImageOf<float> dst( win, [](int, int) { return -1; } );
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
        gImages.clear();
        int differ = 0;
        for (int y = win.y1; y < win.y2; ++y) {
            for (int x = win.x1; x < win.x2; ++x) {
                for (int ch = 0; ch < 4; ++ch) {
                    differ += ( dst.at(win, x, y, ch) != src.at(srcB, x + (int)dx, y, ch) );
                }
            }
        }
        if ( SxCheck::fails((status != kOfxStatOK) || differ) ) {
            std::printf("FAIL shutter off time, %s: render %s, %d values differ from the source at (x + %g, y)\n", id,
                        OFX::mapStatusToString(status), differ, dx);
        }
    }
    gSrcRoD = savedSrcRoD;
    OFX::Private::gEffectSuite = savedEffectSuite;
}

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
            if ( SxCheck::fails((gives != expected) || (gives && (edges != expectedEdges) )) ) {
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
        if ( SxCheck::fails((gives != expected) || (gives && ( (isId != t.identityMatrix) || (edges != expectedEdges) ) )) ) {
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
                if ( SxCheck::fails(!equalRect(rods[0], rods[1])) ) {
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
                    if ( SxCheck::fails(equalRect(expected, rods[1]) || equalRect(expected, srcRoD)) ) {
                        std::printf("FAIL extend edges, %s, %s: the transformed RoD contains or is inside the source's\n", t.id, mode);
                    }
                }
                if ( SxCheck::fails(!equalRect(rods[2], expected)) ) {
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
        if ( SxCheck::fails(!equalRect(rod, srcRoD)) ) {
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
            if ( SxCheck::fails(!equalRect(rod, rods[1 - e])) ) {
                std::printf("FAIL extend edges, animated: %s at time 1, the RoD (%g %g %g %g) is not (%g %g %g %g)\n",
                            e ? "unchecked" : "checked", rod.x1, rod.y1, rod.x2, rod.y2, rods[1 - e].x1, rods[1 - e].y1,
                            rods[1 - e].x2, rods[1 - e].y2);
            }
        }
    }
    testGetTransformEdges(transforms[1].H);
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
        if ( SxCheck::fails(constructedOn || !changedOff || changedOn || !constructedOff) ) {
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
        if ( SxCheck::fails(!enabled()) ) {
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
        if ( SxCheck::fails(!ok) ) {
            std::printf("FAIL extend edges, describe %s: the param is %s\n", optIn ? "opted in" : "by default",
                        ( it == mock.params.params.end() ) ? "not defined" : "defined, or not a Boolean off by default");
        }
    }
    std::printf("extend edges: the RoD with it checked and unchecked, without the param, with Black Outside, at the identity; "
                "the enabled state and the describe opt-in\n");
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

// The Downscale Filtering choice (#292, #312): ofxsFilterDescribeParamDownscale describes Exact, Rows, Rows (compat),
// Feline, Supersampling and None, in the order of FilterDownscaleEnum (their indices are what projects store), or Exact
// and Supersampling, indices 0 and 1, with eFilterDownscaleSetExactSupersampling (Reformat), with the default given,
// Exact without one. With Exact and Supersampling, a Rows, Rows (compat), Feline or None default is Exact.
// expectedDefault is the index.
void
testDescribe()
{
    static OfxParameterSuiteV1 prs = *OFX::Private::gParamSuite;
    prs.paramDefine = paramDefine;
    OFX::Private::gParamSuite = &prs;
    const auto all = OFX::eFilterDownscaleSetAll;
    const auto two = OFX::eFilterDownscaleSetExactSupersampling;
    struct
    {
        const char* id;
        int defaultArgs; // 0: none, 1: the default only, 2: both
        OFX::FilterDownscaleEnum def;
        OFX::FilterDownscaleSetEnum set;
        int expectedDefault; // the option index
    } const cases[] = {
        { "describe/no default", 0, OFX::eFilterDownscaleExact, all, 0 },
        { "describe/Feline", 1, OFX::eFilterDownscaleFeline, all, 3 },
        { "describe/Supersampling", 1, OFX::eFilterDownscaleSupersampling, all, 4 },
        { "describe/Exact", 1, OFX::eFilterDownscaleExact, all, 0 },
        { "describe/Rows", 1, OFX::eFilterDownscaleRows, all, 1 },
        { "describe/Rows (compat)", 1, OFX::eFilterDownscaleRowsCompat, all, 2 },
        { "describe/None", 1, OFX::eFilterDownscaleNone, all, 5 },
        { "describe/Exact-Supersampling Exact", 2, OFX::eFilterDownscaleExact, two, 0 },
        { "describe/Exact-Supersampling Supersampling", 2, OFX::eFilterDownscaleSupersampling, two, 1 },
        { "describe/Exact-Supersampling Feline", 2, OFX::eFilterDownscaleFeline, two, 0 },
        { "describe/Exact-Supersampling Rows", 2, OFX::eFilterDownscaleRows, two, 0 },
        { "describe/Exact-Supersampling Rows (compat)", 2, OFX::eFilterDownscaleRowsCompat, two, 0 },
        { "describe/Exact-Supersampling None", 2, OFX::eFilterDownscaleNone, two, 0 },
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
        const auto it = mock.params.params.find(kParamFilterDownscale);
        if ( SxCheck::fails( (it == mock.params.params.end()) || (it->second->type != kOfxParamTypeChoice) ||
                             (mock.params.params.size() != 1) ) ) {
            std::printf("FAIL %s: not exactly one Choice param %s\n", c.id, kParamFilterDownscale);
            continue;
        }
        SxMock::Props& props = it->second->props;
        const std::vector<std::string>& options = props.s[kOfxParamPropChoiceOption];
        const bool both = (c.set == two);
        const char* const labels[] = { "Exact", both ? "Supersampling" : "Rows", "Rows (compat)", "Feline", "Supersampling", "None" };
        const char* const enums[] = { "exact", both ? "supersampling" : "rows", "rowsCompat", "feline", "supersampling", "none" };
        const size_t n = both ? 2 : 6;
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
        if ( SxCheck::fails(!ok) ) {
            std::printf("FAIL %s: %d options (second %s), default %d (expected %d)\n", c.id, (int)options.size(),
                        options.size() > 1 ? options[1].c_str() : "-", props.i[kOfxParamPropDefault].empty() ? -1 : props.i[kOfxParamPropDefault][0],
                        c.expectedDefault);
        }
    }
    // Transform3x3DescribeInContextEnd, with the sinc filters: its default reaches the choice (Feline), and without
    // one the choice defaults to Exact
    struct
    {
        const char* id;
        bool feline; // pass eFilterDownscaleFeline, else no default
        int expectedDefault;
    } const ends[] = {
        { "describe/Transform3x3 sinc Feline", true, OFX::eFilterDownscaleFeline },
        { "describe/Transform3x3 no default", false, OFX::eFilterDownscaleExact },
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
        if ( SxCheck::fails(!ok) ) {
            std::printf("FAIL %s: Downscale Filtering's default is not %d\n", e.id, e.expectedDefault);
        }
    }
    std::printf("describe: Downscale Filtering with Exact, Rows, Rows (compat), Feline, Supersampling and None, and with Exact and "
                "Supersampling; "
                "Transform3x3 with the sinc filters, with Feline and without a default\n");
}

// Transform3x3Plugin reads a Downscale Filtering value by the options of the param: with all six (or options it
// doesn't know, as on this fake host), the index is FilterDownscaleEnum; with two (Reformat's
// eFilterDownscaleSetExactSupersampling), 0 is Exact and 1 Supersampling. A value that is not an option is unknown
// (the render fails), and the regions are Exact's.
void
testDownscaleIndex()
{
    static_assert(OFX::ofxsFilterDownscaleNOptions(OFX::eFilterDownscaleSetAll) == 6, "six options");
    static_assert(OFX::ofxsFilterDownscaleNOptions(OFX::eFilterDownscaleSetExactSupersampling) == 2, "two options");
    struct
    {
        int nOptions; // 0: the param reports no option (the fake host's default)
        int value;
        bool known;
        OFX::FilterDownscaleEnum expected;
    } const cases[] = {
        { 0, 0, true, OFX::eFilterDownscaleExact },
        { 0, 1, true, OFX::eFilterDownscaleRows },
        { 0, 2, true, OFX::eFilterDownscaleRowsCompat },
        { 0, 4, true, OFX::eFilterDownscaleSupersampling },
        { 6, 3, true, OFX::eFilterDownscaleFeline },
        { 6, 5, true, OFX::eFilterDownscaleNone },
        { 6, 6, false, OFX::eFilterDownscaleExact },
        { 2, 0, true, OFX::eFilterDownscaleExact },
        { 2, 1, true, OFX::eFilterDownscaleSupersampling },
        { 2, 2, false, OFX::eFilterDownscaleExact },
        { 2, -1, false, OFX::eFilterDownscaleExact },
    };
    static const char* const labels[] = { "Exact", "Rows", "Rows (compat)", "Feline", "Supersampling", "None" };
    for (const auto& c : cases) {
        Instance in(false);
        SxMock::Param& p = *in.mock.params.params[kParamFilterDownscale];
        if (c.nOptions == 2) {
            p.props.s[kOfxParamPropChoiceOption] = { "Exact", "Supersampling" };
        } else if (c.nOptions == 6) {
            p.props.s[kOfxParamPropChoiceOption] = std::vector<std::string>(labels, labels + 6);
        }
        p.value[0] = c.value;
        in.construct(false); // the plug-in reads the number of options when it is constructed
        bool known = false;
        const OFX::FilterDownscaleEnum got = in.plugin->getDownscale(0., &known);
        if ( SxCheck::fails((got != c.expected) || (known != c.known)) ) {
            std::printf("FAIL downscale index: %d options, value %d: %d (known %d), expected %d (known %d)\n", c.nOptions, c.value,
                        (int)got, (int)known, (int)c.expected, (int)c.known);
        }
    }
    std::printf("downscale index: all the options, and Exact and Supersampling\n");
}

// Box's source RoI holds the footprints of the output pixels that cover the output RoI (openfx-supportext#386): under
// the plug-in's own perspective, Box integrates the bounding box of each pixel's projected corners
// (ofxsFilterPixelCornersBox), and the RoI action maps the whole pixels that cover the RoI. For output RoIs off the pixel
// grid (at render scale 1/2, PAR 0.9 and 2) and with an odd first row (a field line starts on an even row), unfielded
// and fielded, every such box, in canonical coordinates, is within the source RoI. Without the rounding to whole pixels
// (the RoI mapped as it is), the boxes of the pixels that the RoI only partly covers reach beyond it.
void
testBoxRoICoversCorners()
{
    const OfxRectD savedSrcRoD = gSrcRoD;
    gSrcRoD = { -1000., -1000., 1100., 1100. };
    const struct
    {
        OfxPointD rs;
        double par;
        bool fielded;
    } cfgs[] = {
        { { 1., 1. }, 1., false }, { { 1., 1. }, 1., true }, { { 0.5, 0.5 }, 1., false }, { { 0.5, 0.5 }, 0.9, true },
        { { 1., 1. }, 2., false }, { { 0.5, 0.5 }, 2., true },
    };
    const OfxRectD rois[] = { { 13.3, 7.7, 41.9, 29.1 }, { 50.25, 61.5, 77.75, 80.5 }, { 20., 33., 40., 47. } };
    long pixels = 0, outside = 0;
    for (const auto& k : cfgs) {
        for (const OfxRectD& roi : rois) {
            RowsCfg c;
            c.id = "Box RoI";
            c.H = rowsCornerPin(kCornerPinTo);
            c.filter = OFX::eFilterBox;
            c.down = OFX::eFilterDownscaleSupersampling;
            c.extend = -1;
            c.blackOutside = true;
            c.rs = k.rs;
            c.par = k.par;
            c.fielded = k.fielded;
            const OfxRectD r = rowsRoI(c, roi);
            const OFX::Matrix3x3 H = rowsPixelH(c);
            const double sx = c.rs.x / c.par, sy = c.rs.y * rowsFs(c);
            for (int y = pixInt(std::floor(roi.y1 * sy)); y < pixInt(std::ceil(roi.y2 * sy)); ++y) {
                for (int x = pixInt(std::floor(roi.x1 * sx)); x < pixInt(std::ceil(roi.x2 * sx)); ++x) {
                    OfxRectD b = { 0., 0., 0., 0. };
                    if ( !OFX::ofxsFilterPixelCornersBox(H, x, y, &b) ) {
                        continue;
                    }
                    ++pixels;
                    // in canonical coordinates, within a rounding margin
                    const double e = 1e-9;
                    const bool in = (r.x1 <= b.x1 / sx + e) && (b.x2 / sx - e <= r.x2) && (r.y1 <= b.y1 / sy + e) && (b.y2 / sy - e <= r.y2);
                    if (!in) {
                        if (outside < 5) {
                            std::printf("FAIL Box RoI, scale %g, PAR %g, fielded %d, roi (%g %g %g %g): the box of the pixel (%d, %d), (%g %g %g %g), "
                                        "is not within the source RoI (%g %g %g %g)\n", c.rs.x, c.par, (int)c.fielded, roi.x1, roi.y1, roi.x2,
                                        roi.y2, x, y, b.x1 / sx, b.y1 / sy, b.x2 / sx, b.y2 / sy, r.x1, r.y1, r.x2, r.y2);
                        }
                        ++outside;
                    }
                }
            }
        }
    }
    if ( SxCheck::fails((outside != 0) || (pixels == 0)) ) {
        std::printf("FAIL Box RoI: %ld of %ld pixel boxes are not within the source RoI\n", outside, pixels);
    }
    std::printf("Box RoI: the projected corners of %ld covering pixels within the source RoI, %ld beyond it\n", pixels, outside);
    gSrcRoD = savedSrcRoD;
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
                                                       OfxRectI{ pixInt(std::floor(r.x1 / fx)), pixInt(std::floor(r.y1 / fy)), pixInt(std::ceil(r.x2 / fx)),
                                                                 pixInt(std::ceil(r.y2 / fy)) };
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
        if ( SxCheck::fails(shrinks) ) {
            std::printf("FAIL source RoI: %d of %d RoIs give fewer source pixels than with a smaller support\n", shrinks, n);
        }
        std::printf("source RoI: %d RoIs, %d give fewer source pixels than with a smaller support\n", n, shrinks);
    }
    gSrcRoD = savedSrcRoD;
    OFX::Private::gEffectSuite = savedEffectSuite;
}

#ifdef OFXS_SUPPORT_HAS_TRANSFORM_EDGES
// ofxsFoldedBlackOutside (the Black Outside of a render, which Transform3x3 and the plug-ins that fold their own
// transforms share): on a host with the flag, a folded Black Outside or Extend Edges on the source image replaces the
// effect's own setting; with nothing folded, no property, no image, or a host without the flag, the effect's own
void
testFoldedBlackOutside()
{
    const OfxRectI b = { 0, 0, 1, 1 };
    const double identity[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
    // edges: -1 no property, 0 none, 1 Black Outside, 2 Extend Edges
    for (int edges = -1; edges <= 2; ++edges) {
        RenderImage img( b, [](int, int) { return 0.f; } );
        SxMock::setImageTransform(img.props, identity, edges);
        const OFX::Image image( img.props.handle() );
        for (int flag = 0; flag < 2; ++flag) {
            SxMock::setSupportsTransformEdges(flag != 0);
            for (int own = 0; own < 2; ++own) {
                const bool expected = (flag && (edges == 1)) ? true : (flag && (edges == 2)) ? false : (own != 0);
                const bool got = OFX::ofxsFoldedBlackOutside(&image, own != 0);
                if ( SxCheck::fails(got != expected) ) {
                    std::printf("FAIL ofxsFoldedBlackOutside: edges %d, host %s the flag, own %d: %d, expected %d\n", edges,
                                flag ? "with" : "without", own, (int)got, (int)expected);
                }
                if ( SxCheck::fails(OFX::ofxsFoldedBlackOutside(nullptr, own != 0) != (own != 0)) ) {
                    std::printf("FAIL ofxsFoldedBlackOutside: no image, own %d\n", own);
                }
            }
        }
    }
    SxMock::setSupportsTransformEdges(false);
}
#endif

} // namespace

// The GPU decision (doc/gpu-filters.md Section 9, testGPUDecision): Rows (compat) and Rows have no GPU path, so an
// instance constructed with OpenCL (its version's describe declared it) writes "false" while Downscale Filtering is
// constant on either, "true" on another option, and its render refuses a GPU render on Rows (compat) before any work;
// the same whether the host put the descriptor's "true", a default "false" or nothing on the instance. The same for
// Directional Blur, whose weighted samples have no GPU path, a channel selector that leaves a channel out, the DirBlur
// plug-in's parameters type, and an 8-bit or XY output (followed through changedClip). Without a GPU API (an obsolete
// version), nothing is written and every GPU render is refused, even where the instance holds "true".
namespace {
// the status of a GPU (OpenCL) render of plugin at time 0 (0: none)
int
openCLRenderStatus(TestTransform& plugin)
{
    OFX::RenderArguments a = OFX::RenderArguments();
    a.isEnabledOpenCLRender = true;
    try {
        plugin.render(a);
    } catch (const OFX::Exception::Suite& e) {
        return e.status();
    }

    return 0;
}
} // namespace

void
testGPUDecision()
{
    const char* const prop = kOfxImageEffectPropOpenCLRenderSupported;
    const OFX::GPUApiSet openCL{ OFX::GPUApiEnum::eGPUApiOpenCL };
    // what the host put on the instance: "true" (the descriptor's), "false" (a default), "none" (no property)
    for (const char* held : { "true", "false", "none" }) {
        for (int declared = 0; declared < 2; ++declared) {
            const std::string what = std::string("GPU decision, instance ") + held + (declared ? ", OpenCL declared: " : ", none declared: ");
            Instance in(false);
            SxMock::Param& down = *in.mock.params.params[kParamFilterDownscale];
            down.props.i[kOfxParamPropIsAnimating] = { 0 };
            if (std::string(held) != "none") {
                in.mock.props.s[prop] = { held };
            }
            in.gpu = declared ? openCL : OFX::GPUApiSet();
            in.setDownscale(OFX::eFilterDownscaleRowsCompat);
            in.construct(false);
            const auto value = [&] {
                const auto it = in.mock.props.s.find(prop);

                return ( it == in.mock.props.s.end() || it->second.empty() ) ? std::string("none") : it->second[0];
            };
            SxCheck::check(value() == (declared ? "false" : held), what + "Rows (compat) turns OpenCL off");
            SxCheck::check(openCLRenderStatus(*in.plugin) == kOfxStatGPURenderFailed, what + "a GPU render on Rows (compat) fails before any work");
            OFX::InstanceChangedArgs c = OFX::InstanceChangedArgs();
            c.reason = OFX::eChangeUserEdit;
            in.setDownscale(OFX::eFilterDownscaleRows);
            in.plugin->changedParam(c, kParamFilterDownscale);
            SxCheck::check(value() == (declared ? "false" : held), what + "Rows keeps OpenCL off");
            in.setDownscale(OFX::eFilterDownscaleExact);
            in.plugin->changedParam(c, kParamFilterDownscale);
            SxCheck::check(value() == (declared ? "true" : held), what + "Exact turns OpenCL on again");
        }
    }
    // Directional Blur, on an instance with motion blur
    Instance in(false, true);
    // (constant: a rule's parameter that varies keeps the declared API)
    for (const char* name : { kParamTransform3x3DirectionalBlur, kParamFilterDownscale }) {
        in.mock.params.params[name]->props.i[kOfxParamPropIsAnimating] = { 0 };
    }
    in.gpu = OFX::GPUApiSet{ OFX::GPUApiEnum::eGPUApiOpenCL };
    in.setDownscale(OFX::eFilterDownscaleExact);
    in.construct(false, true);
    OFX::InstanceChangedArgs c = OFX::InstanceChangedArgs();
    c.reason = OFX::eChangeUserEdit;
    for (bool directional : { true, false }) {
        in.setBool(kParamTransform3x3DirectionalBlur, directional);
        in.plugin->changedParam(c, kParamTransform3x3DirectionalBlur);
        SxCheck::check(in.mock.props.s[prop] == std::vector<std::string>{ directional ? "false" : "true" },
                       directional ? "GPU decision: Directional Blur turns the declared OpenCL off" :
                       "GPU decision: Directional Blur off turns the declared OpenCL on again");
    }
    // the channel selector of a masked instance: a channel left out turns the declared OpenCL off
    {
        Instance m(true);
        for (const char* name : { kOfxsParamProcessR, kOfxsParamProcessG, kOfxsParamProcessB, kOfxsParamProcessA }) {
            m.mock.addParam(name, kOfxParamTypeBoolean, V{1.});
            m.mock.params.params[name]->props.i[kOfxParamPropIsAnimating] = { 0 };
        }
        for (const char* name : { kParamFilterDownscale, kParamMix, kParamMaskInvert }) {
            m.mock.params.params[name]->props.i[kOfxParamPropIsAnimating] = { 0 };
        }
        m.gpu = OFX::GPUApiSet{ OFX::GPUApiEnum::eGPUApiOpenCL };
        m.setDownscale(OFX::eFilterDownscaleExact);
        m.construct(true);
        SxCheck::check(m.mock.props.s[prop] == std::vector<std::string>{ "true" }, "GPU decision: every channel keeps the declared OpenCL");
        for (bool processR : { false, true }) {
            m.setBool(kOfxsParamProcessR, processR);
            m.plugin->changedParam(c, kOfxsParamProcessR);
            SxCheck::check(m.mock.props.s[prop] == std::vector<std::string>{ processR ? "true" : "false" },
                           processR ? "GPU decision: R processed again turns the declared OpenCL on again" :
                           "GPU decision: R left out turns the declared OpenCL off");
        }
    }
    // the DirBlur plug-in's parameters type: always a directional blur
    {
        Instance d(false);
        d.mock.params.params[kParamFilterDownscale]->props.i[kOfxParamPropIsAnimating] = { 0 };
        d.setDownscale(OFX::eFilterDownscaleExact);
        d.plugin.reset( new TestTransform(d.mock.handle(), false, OFX::Transform3x3Plugin::eTransform3x3ParamsTypeDirBlur,
                                          OFX::GPUApiSet{ OFX::GPUApiEnum::eGPUApiOpenCL }) );
        SxCheck::check(d.mock.props.s[prop] == std::vector<std::string>{ "false" }, "GPU decision: DirBlur turns the declared OpenCL off");
    }
    // the output's depth and components: an integer depth or XY turns the declared OpenCL off, through changedClip
    {
        Instance o(false);
        o.mock.params.params[kParamFilterDownscale]->props.i[kOfxParamPropIsAnimating] = { 0 };
        o.gpu = OFX::GPUApiSet{ OFX::GPUApiEnum::eGPUApiOpenCL };
        o.setDownscale(OFX::eFilterDownscaleExact);
        SxMock::Props& out = *o.mock.clips[kOfxImageEffectOutputClipName];
        out.s[kOfxImageEffectPropPixelDepth] = { kOfxBitDepthByte };
        o.construct(false);
        SxCheck::check(o.mock.props.s[prop] == std::vector<std::string>{ "false" }, "GPU decision: an 8-bit output turns the declared OpenCL off");
        out.s[kOfxImageEffectPropPixelDepth] = { kOfxBitDepthFloat };
        o.plugin->changedClip(c, kOfxImageEffectSimpleSourceClipName);
        SxCheck::check(o.mock.props.s[prop] == std::vector<std::string>{ "true" }, "GPU decision: a float output turns it on again");
        out.s[kOfxImageEffectPropComponents] = { kNatronOfxImageComponentXY };
        o.plugin->changedClip(c, kOfxImageEffectSimpleSourceClipName);
        SxCheck::check(o.mock.props.s[prop] == std::vector<std::string>{ "false" }, "GPU decision: an XY output turns it off");
    }
}

// Where the GPU is worth it (setGPUPlacement(), doc/gpu-filters.md Section 9.6): an instance that calls it follows its
// transform (changedTransform()), its Downscale Filtering and its motion blur, on a host that takes
// kNatronOfxImageEffectPropGPUPreference and on one that refuses it; one that doesn't (Reformat, Card3D and GodRays)
// keeps the GPU, and never writes the property. The cases have the same answer on both platforms' timings; the answers
// themselves are functional_transform3x3_placement's.
void
testGPUPlacement()
{
    const char* const name = "NatronOfxImageEffectPropGPUPreference";
#if defined(OFX_EXTENSIONS_NATRON) && defined(kNatronOfxImageEffectPropGPUPreference)
    const bool known = true;
#else
    const bool known = false;
#endif
    for (bool takes : { true, false }) {
        if (!takes) {
            SxMock::refusedIntProperties().insert(name);
        }
        for (bool placed : { true, false }) {
            const std::string what = std::string("GPU placement, ") + (takes ? "property taken, " : "property refused, ") + (placed ? "placed: " : "not placed: ");
            Instance in(false, true);
            in.mock.addParam("position", kOfxParamTypeDouble, V{0.});
            in.mock.addParam("shape", kOfxParamTypeDouble, V{0.});
            for (const auto& p : in.mock.params.params) {
                p.second->props.i[kOfxParamPropIsAnimating] = { 0 };
            }
            in.gpu = OFX::GPUApiSet{ OFX::GPUApiEnum::eGPUApiOpenCL };
            in.setDownscale(OFX::eFilterDownscaleSupersampling);
            in.construct(false, true);
            OFX::InstanceChangedArgs c = OFX::InstanceChangedArgs();
            c.reason = OFX::eChangeUserEdit;
            // G: on the GPU, C: only in a chain, P: on the CPU, N: the GPU can't render it
            const auto expect = [&](char e, const std::string& when) {
                const bool chains = takes && known;
                const auto it = in.mock.props.i.find(name);
                const int v = ( it == in.mock.props.i.end() || it->second.empty() ) ? -1 : it->second[0];
                const bool on = !placed || (e == 'G') || ( (e != 'N') && chains );
                SxCheck::check( in.mock.props.s[kOfxImageEffectPropOpenCLRenderSupported] == std::vector<std::string>{ on ? "true" : "false" } &&
                                v == ( (placed && chains) ? ( (e == 'C') ? 1 : (e == 'P') ? 2 : 0 ) : -1 ), what + when );
            };
            const auto transform = [&](double scale, double rotation) {
                in.plugin->inverse = OFX::ofxsMatInverseTransformCanonical(0., 0., scale, scale, 0., 0., false, rotation, 0., 0.);
                in.plugin->changedTransform(c);
            };
            const auto animate = [&](const char* param, bool on) {
                in.mock.params.params[param]->props.i[kOfxParamPropIsAnimating] = { on ? 1 : 0 };
                in.plugin->changedParam(c, param);
            };
            in.plugin->inverse = OFX::ofxsMatInverseTransformCanonical(0., 0., 1., 1., 0., 0., false, 0., 0., 0.);
            if (placed) {
                in.plugin->placeOnGPU(true);
            }
            expect('C', "at creation, no transform (a shutter without a move is no motion blur)");
            transform(0.5, 0.);
            expect('G', "1/2, Supersampling");
            in.setDownscale(OFX::eFilterDownscaleNone);
            in.plugin->changedParam(c, kParamFilterDownscale);
            expect('C', "1/2, None");
            in.setDownscale(OFX::eFilterDownscaleExact);
            transform(1. / 64, 0.);
            expect('P', "1/64, Exact, slower on the GPU even in a chain: a hint, not a refusal");
            transform(1., 0.3);
            expect('G', "a rotation, Exact");
            animate("position", true);
            in.mock.params.params[kParamShutter]->value[0] = 0.;
            in.plugin->changedParam(c, kParamShutter);
            expect('G', "a rotation, with a position that varies and no shutter");
            animate("position", false);
            in.setDownscale(OFX::eFilterDownscaleNone);
            animate("shape", true);
            expect('C', "a shape that varies");
            animate("shape", false);
            expect('G', "a constant shape again");
            animate(kParamFilterType, true);
            expect('C', "a filter that varies");
            animate(kParamFilterType, false);
            in.setBool(kParamTransform3x3DirectionalBlur, true);
            in.plugin->changedParam(c, kParamTransform3x3DirectionalBlur);
            if (placed) {
                expect('N', "Directional Blur, which the GPU doesn't render");
            }
            in.setBool(kParamTransform3x3DirectionalBlur, false);
            in.plugin->changedParam(c, kParamTransform3x3DirectionalBlur);
            expect('G', "no Directional Blur again");
        }
    }
    SxMock::refusedIntProperties().clear();
}

// purgeCaches (Transform3x3Plugin's): it calls the GPU layer's purge (Transform3x3Detail::gGPU.purge, ofxsGPUPurge() in a
// binary with TRANSFORM3X3_GPU, which this test lacks: a counter stands in for it) on an instance constructed with a GPU
// API, once per call, whatever the instance's properties hold, and never on one constructed with none, even where the
// instance holds "true"; without the purge (no TRANSFORM3X3_GPU), it does nothing
namespace {
int gPurges = 0;

void
testPurgeCaches()
{
    OFX::Transform3x3Detail::GPUFunctions& gpu = OFX::Transform3x3Detail::gGPU;
    const OFX::Transform3x3Detail::GPUFunctions saved = gpu;
    SxCheck::check(!gpu.render && !gpu.purge, "purgeCaches: no GPU render or purge without TRANSFORM3X3_GPU");
    // no API (on an instance that holds "true" for OpenCL, which doesn't declare), then each of those that the
    // plug-ins may declare, with its label
    const std::pair<OFX::GPUApiEnum, const char*> apis[] = {
        { OFX::GPUApiEnum::eGPUApiNone, "" },
        { OFX::GPUApiEnum::eGPUApiOpenCL, "OpenCL" }, { OFX::GPUApiEnum::eGPUApiMetal, "Metal" }, { OFX::GPUApiEnum::eGPUApiCUDA, "CUDA" },
    };
    const char* const held = kOfxImageEffectPropOpenCLRenderSupported;
    for (const auto& ap : apis) {
        const bool api = (ap.first != OFX::GPUApiEnum::eGPUApiNone);
        Instance in(false);
        if (api) {
            in.gpu = OFX::GPUApiSet{ ap.first };
        } else {
            in.mock.props.s[held] = { "true" };
        }
        in.construct(false);
        gPurges = 0;
        in.plugin->purgeCaches(); // without the purge: nothing
        gpu.purge = [] { ++gPurges; };
        in.plugin->purgeCaches();
        in.plugin->purgeCaches();
        gpu = saved;
        SxCheck::check(gPurges == (api ? 2 : 0), api ? std::string("purgeCaches: a declared ") + ap.second + " purges the GPU layer, once per call" :
                       std::string("purgeCaches: no declared GPU API, no purge"));
    }
}

// The GPU render's dispatch (Transform3x3Plugin::setupAndProcess): a GPU render of an instance constructed with OpenCL,
// on Exact, calls the GPU render function (Transform3x3Detail::gGPU.render, transform3x3ProcessGPU() in a binary with
// TRANSFORM3X3_GPU, which this test lacks: a counter stands in for it) once, with the processor set up and the
// render's arguments, and leaves the output to it; without that function (no TRANSFORM3X3_GPU), the same render is
// refused with kOfxStatGPURenderFailed
int gRenders = 0;

void
testGPUDispatch()
{
    static OfxImageEffectSuiteV1 es = *OFX::Private::gEffectSuite;
    es.clipGetRegionOfDefinition = clipGetRegionOfDefinition;
    es.clipGetImage = clipGetImage;
    es.abort = neverAbort;
    OfxImageEffectSuiteV1* const savedEffectSuite = OFX::Private::gEffectSuite;
    OFX::Private::gEffectSuite = &es;
    OFX::Transform3x3Detail::GPUFunctions& gpu = OFX::Transform3x3Detail::gGPU;
    const OFX::Transform3x3Detail::GPUFunctions saved = gpu;
    for (int registered = 0; registered < 2; ++registered) {
        Instance in(false);
        in.mock.params.params[kParamFilterDownscale]->props.i[kOfxParamPropIsAnimating] = { 0 };
        in.gpu = OFX::GPUApiSet{ OFX::GPUApiEnum::eGPUApiOpenCL };
        in.setDownscale(OFX::eFilterDownscaleExact);
        in.construct(false);
        in.plugin->inverse = rotation(1., 0.);
        const OfxRectI win = { 0, 0, 4, 4 };
        RenderImage src( win, [](int x, int y) { return 0.25f * x + 0.0625f * y; } );
        RenderImage dst( win, [](int, int) { return -1.f; } );
        gImages[in.mock.clips[kOfxImageEffectOutputClipName].get()] = &dst.props;
        gImages[in.mock.clips[kOfxImageEffectSimpleSourceClipName].get()] = &src.props;
        OFX::RenderArguments args = OFX::RenderArguments();
        args.time = 0.;
        args.renderScale.x = args.renderScale.y = 1.;
        args.renderWindow = win;
        args.fieldToRender = OFX::eFieldNone;
        args.renderQualityDraft = false;
        args.isEnabledOpenCLRender = true;
        gRenders = 0;
        if (registered) {
            gpu.render = [](const OFX::Transform3x3ProcessorBase&, const OFX::RenderArguments& a) {
                gRenders += a.isEnabledOpenCLRender ? 1 : 100;
            };
        }
        OfxStatus status = kOfxStatOK;
        try {
            static_cast<OFX::ImageEffect&>(*in.plugin).render(args);
        } catch (const OFX::Exception::Suite& e) {
            status = e.status();
        }
        gpu = saved;
        gImages.clear();
        if (registered) {
            SxCheck::check( (status == kOfxStatOK) && (gRenders == 1),
                            "GPU dispatch: a GPU render calls the registered GPU render once (" + std::to_string(gRenders) + " calls)" );
            SxCheck::check(dst.at(win, 1, 1) == -1.f, "GPU dispatch: the CPU doesn't render a GPU render");
        } else {
            SxCheck::check(status == kOfxStatGPURenderFailed, "GPU dispatch: without a GPU render, a GPU render is refused");
        }
    }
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
    testDownscaleIndex();
    testByHand();
    testCases();
    testRenderUnknownFilter();
    testExtendEdges();
    testExtendEdgesRender();
    testGetTransformDirBlur();
    testDirBlurClampIdentity();
    testShutterOffTimeIdentity();
#ifdef OFXS_SUPPORT_HAS_TRANSFORM_EDGES
    testFoldedBlackOutside();
    testFoldDirBlur();
    testTransformEdges();
    testBoxFoldedPerspective();
#endif
    testFieldedSupportRoI();
    testBoxRoICoversCorners();
    testGPUDecision();
    testGPUPlacement();
    testGPUDispatch();
    testPurgeCaches();
    return SxCheck::summary("transform3x3 roi");
}
