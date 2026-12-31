// functional_transform3x3_paths: Transform3x3Plugin::render gives the per-pixel interpolation of its kernel
// (transform3x3InterpolateRow) followed by ofxsMaskMix, whatever path it takes, run through the real render of a
// minimal subclass with a fixed inverse transform, on the fake host of common/MockHost.h: bit for bit on integer
// depths, and in float within a few ulp (SxNaN::kFewUlps), since a compiler may contract the multiply-adds of the two
// code paths differently.
//
// What it checks: the output of the render equals the reference at every pixel, inside the source, at its edges
// and outside it. The reference interpolates each output pixel with the kernel, then mixes and masks it with
// ofxsMaskMix, pixel by pixel, without the render's rows. The renders vary:
// - the row driver (#303): rotations, an upscale and a perspective, with every filter, Clamp, Black Outside and
//   Downscale Filtering (Supersampling, Exact, Feline, Rows, None), on float RGBA (also with -0, NaN and +-inf samples);
//   and, on fewer cases (also with Rows and None), byte and short sources, a masked plug-in with a mask and Mix 0.6, and
//   motion blur (a shutter over a transform that doesn't move: every sample is the pixel of the transform, so the mean
//   is too);
// - the pixel copy (#313): integer translations, quarter turns and flips at scale 1, where the interpolating
//   filters are copied: on the finite sources, the interpolation is the source pixel exactly (the sinc-based
//   filters too, since their weights are exact, #317); on float sources with -0, NaN and +-inf samples, one of them
//   only in the column of the -1 taps, the copy keeps them as they are (the reference is then the source pixel, not
//   the interpolation, which spreads a NaN and gives +0 for -0); on the sources with infinite samples and no NaN
//   (testInfiniteLimits), the copy is the interpolation's limit;
// - the two passes (#314): the axis-aligned and axis-swapping transforms that scale no pixel down (fractional
//   translations, upscales, flips, a homogeneous coordinate other than 1), and the downscales by 3.5 of one
//   axis, along the rows or across them (Rows' aligned path either way), without Downscale Filtering
//   (supersampled per pixel, never in two passes; with None, in two passes when axis-aligned, and with the axes
//   swapped while the output rows are scaled by 1/T or more, for T taps per axis, per pixel beyond);
// - the rotations with a uniform scale down (#315), isotropic footprints that Exact renders per pixel (no
//   grid approximates them any more);
// - Feline's lazy render (#292, OfxsFilterFelineLazy) of rotations, a skew and a rotated output scaled down,
//   which stores the filtered source in float (and with motion blur over a transform that doesn't move,
//   rendered without it): within 2 units in the last place of 1 (relative beyond 1), non-finite where the
//   reference is, one level with integer depths;
// - the opt-in params of a masked plug-in (openfx-misc#271): Fringe on a mask, with and without Invert Mask, against
//   the reference masked by the Fringe weights; and Transform3x3DescribeInContextEnd, ofxsMaskMixDescribeParams and
//   ofxsMaskDescribeParams define Fringe, ofxsPremultDescribeParams Invert, and Transform3x3DescribeInContextEnd and
//   ofxsFilterDescribeParamsInterpolate2D Deringing (with Clamp's hint of the mode and of the Downscale Filtering
//   param's presence), only when asked; the new versions' isIdentity, the source with Deringing, not with Clamp; a channel selector
//   (G unchecked) in the render's rows, where G is the source's, also with Mix 1 and no mask, and in the RoD and
//   the RoI, which then contain the source; and ImageBlenderMasked's copy of the channels that it doesn't blend;
// - the new versions' Clamp and Deringing (#367), on an instance with the Deringing param (eFilterClampNegative):
//   Clamp, Deringing and both, every path above with every filter (float RGBA, with or without Black Outside; also
//   byte, short, masked and motion blur), whose reference is the per-pixel interpolation in that mode (Deringing:
//   per pass in Exact and Rows; Clamp: Rows' first pass clipped at 0, and the output, the pixel copy's too, clipped
//   at 0). This checks that each path runs Deringing's code as the per-pixel definition does; on these random
//   sources the range clamp seldom binds, so whether it clamps as it should (and the axis-aligned two-pass render of
//   Exact with a step) is checked by functional_transform3x3_clamp;
// - the mask clamp (#358): with setMaskClamp(eMaskClampWeight), the render is the reference masked with the clamp
//   (with Mix 0.6 and a mask in [-1, 3), the weight is clamped at 0 and at 1), and the setMaskImg of
//   ImageBlenderMasked, PixelCopierMaskMix and PixelCopierPremultMaskMix pass it on (eMaskClampMask too), and default
//   to eMaskClampNone (their blend is that of ofxsMaskMixPix, or ofxsPremultMaskMixPix, with the same flag);
// - the Mix clamp (setMixClamp): Mix 2 and -1 render as Mix 1 and 0 with eMixClamp (the default) and with
//   eMixClampWeight without a mask (with one, Mix 2 times the mask is clamped to [0, 1]), and unclamped with
//   eMixClampNone; and isIdentity, the RoD and the RoI decide on the clamped Mix; Mix's hard range is [0, 1] with
//   eMixClamp (the default), [0, DBL_MAX] with eMixClampWeight and unbounded with eMixClampNone, three distinct ranges,
//   its display range [0, 1] (ofxsMixDescribeParams, ofxsMaskMixDescribeParams, Transform3x3DescribeOptions);
// - a transform whose corners overflow (a huge Skew): the RoD is the infinite region, the source RoI bounded;
// - negative row bytes, which OFX allows (testFlippedRows): a source whose rows are in reverse order in memory
//   renders as the same source stored in order, bit for bit, with every filter and Downscale Filtering, in float and
//   byte RGBA;
// - Rows, Exact and Feline with Black Outside: the RoD contains every output pixel that is not 0 (testRowsRoD), for
//   pictures scaled down, a rotation and a perspective; a tile rendered from the source RoI that the plug-in asks for
//   equals the tile rendered from the whole source (testRowsTiles; also Rows (compat), on a source with infinities,
//   whose RoI holds the samples of weight 0 that it reads); Rows' whole fade, also with Clamp and Deringing,
//   and with motion blur over a transform that moves, each sample's own edge (testRowsEdge); Rows also with
//   motion blur and masked, in the row driver and the pixel copy; Exact's and Feline's antialiased edge (testEdge);
// - Downscale Filtering None and Supersampling against their definitions (testNone): None is ofxsFilterInterpolate2D at
//   every scale, per pixel and in two passes (also scaled down by 1/8 and 1/32), Supersampling is ofxsFilterInterpolate2DSuper, and they are the same
//   where no axis is scaled below 1/sqrt(3) (except Box);
// - Supersampling with Box on a footprint that is not finite (testBoxNonFinite: a NaN position, NaN or infinite
//   derivatives, corners partly NaN, a side or an area beyond the float range): the plain filter, not an integral
//   over a NaN or infinite box; a footprint of 1e19 integrates to a finite value; and ofxsFilterResize2d draws
//   nothing from a source area that is not finite;
// - the host's threads: renders with 1, 2, 4 and 8 threads (SxMock::setThreads) give the same bytes as without
//   threads, for the renders that take blocks of rows and for those that keep bands; and the motion blur's
//   sample times (ofxsTransform3x3VanDerCorput2) against the per-digit van der Corput loop.
// The transforms that scale down with Downscale Filtering and are separable are not compared: their two-pass
// prefilter (OfxsFilterPrefilterSeparable) may differ from the per-pixel one by one unit in the last place, as
// ofxsFilter.h says.
//
// Why: the paths are only taken by transforms that the other tests don't render, the row driver serves every
// Transform3x3 plug-in, and their output must not change existing projects.
//
// Float renders are compared with every NaN as one value (SxNaN.h): the per-pixel render's float RGBA vector
// kernel may give a NaN the other sign than the two-pass render's scalar code. The renders that differ only so are
// counted ("N renders differ ... in NaN signs only"); a number that differs fails, with its bits.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <cassert>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

#include "MockHost.h"
#include "SxCheck.h"
#include "SxNaN.h"

#include "ofxsFilter.h"
#include "ofxsCopier.h"
#include "ofxsImageBlenderMasked.h"
#include "ofxsMaskMix.h"
#include "ofxsRGBAProcessing.h"
#include "ofxsTime.h"
#include "ofxsTransform3x3.h"

namespace {

using SxCheck::gFailures;

int gNaNSignsOnly = 0; // the float renders whose bytes differ from the reference in NaN signs or payloads only
int gWithinUlps = 0; // the float renders that differ from the reference in a number, by at most SxNaN::kFewUlps
double gWithinUlpsMax = 0.; // their largest difference, in units of SxNaN::firstBeyondUlps
// The float render and its per-pixel reference (and the blenders and ofxsMaskMixPix) are different code paths, which
// a compiler that contracts across statements (the _contract build, -ffp-contract=fast) may fuse differently: they
// must agree within SxNaN::kFewUlps units in the last place of 1, relative beyond 1 (SxNaN::firstBeyondUlps), not
// bit for bit. Integer depths stay exact.
struct
{
    std::uint32_t reference;
    std::uint32_t render;
    size_t index;
} gFirstDifference = { 0, 0, 0 }; // the first differing value of the last float render that differs in a number

typedef std::vector<double> V;

// a Transform3x3 plug-in whose inverse transform (canonical, output to source) is set by the test, the same at
// every time
class TestTransform
    : public OFX::Transform3x3Plugin
{
public:
    TestTransform(OfxImageEffectHandle handle,
                  bool masked)
        : OFX::Transform3x3Plugin(handle, masked, eTransform3x3ParamsTypeMotionBlur, OFX::GPUApiSet())
    {
    }

    using OFX::Transform3x3Plugin::setExactRoDMargins;
    using OFX::Transform3x3Plugin::setMaskClamp;
    using OFX::Transform3x3Plugin::setMixClamp;
    using OFX::Transform3x3Plugin::getRenderInverseTransforms;

    bool identity = false; // what isIdentity(time) says
    bool isIdentity(double /*time*/) OVERRIDE { return identity; }

    OFX::Matrix3x3 inverse;
    OFX::Matrix3x3 forward; // the transform (source to output), for the RoD, if hasForward
    bool hasForward = false;
    double moveX = 0.; // the inverse transform moves the source by moveX pixels along x per unit of time

private:
    bool getInverseTransformCanonical(double time,
                                      int /*view*/,
                                      double /*amount*/,
                                      bool invert,
                                      OFX::Matrix3x3* invtransform) const OVERRIDE
    {
        if (invert) {
            *invtransform = forward;

            return hasForward;
        }
        *invtransform = inverse;
        (*invtransform)(0,2) += moveX * time;

        return true;
    }
};

// the fake host's effect instance, with the params and clips Transform3x3Plugin fetches
struct Instance
{
    SxMock::Effect mock;
    std::unique_ptr<TestTransform> plugin;
    bool masked;

    // options: also the opt-in params of the mask (Fringe, off) and the channel selector (all checked); deringing:
    // the Deringing param, which gives the plug-in eFilterClampNegative
    explicit Instance(bool m,
                      bool options = false,
                      bool deringing = false)
        : mock(NULL)
        , masked(m)
    {
        mock.addClip(kOfxImageEffectOutputClipName);
        mock.addClip(kOfxImageEffectSimpleSourceClipName);
        if (masked) {
            mock.addClip("Mask").s[kOfxImageEffectPropComponents] = { kOfxImageComponentAlpha };
            mock.addParam(kParamMix, kOfxParamTypeDouble, V{0.6});
            mock.addParam(kParamMaskInvert, kOfxParamTypeBoolean, V{0.});
            if (options) {
                mock.addParam(kParamMaskFringe, kOfxParamTypeBoolean, V{0.});
                for (const char* p : { kOfxsParamProcessR, kOfxsParamProcessG, kOfxsParamProcessB, kOfxsParamProcessA }) {
                    mock.addParam(p, kOfxParamTypeBoolean, V{1.});
                }
            }
        }
        mock.addParam(kParamFilterDownscale, kOfxParamTypeChoice, V{(double)OFX::eFilterDownscaleSupersampling});
        mock.addParam(kParamTransform3x3Invert, kOfxParamTypeBoolean, V{0.});
        mock.addParam(kParamTransform3x3MotionBlur, kOfxParamTypeDouble, V{0.});
        mock.addParam(kParamTransform3x3DirectionalBlur, kOfxParamTypeBoolean, V{0.});
        mock.addParam(kParamShutter, kOfxParamTypeDouble, V{0.});
        mock.addParam(kParamShutterOffset, kOfxParamTypeChoice, V{0.});
        mock.addParam(kParamShutterCustomOffset, kOfxParamTypeDouble, V{0.});
        mock.addParam(kParamFilterType, kOfxParamTypeChoice, V{(double)OFX::eFilterCubic});
        mock.addParam(kParamFilterClamp, kOfxParamTypeBoolean, V{0.});
        if (deringing) {
            mock.addParam(kParamFilterDeringing, kOfxParamTypeBoolean, V{0.});
        }
        mock.addParam(kParamFilterBlackOutside, kOfxParamTypeBoolean, V{1.});
        plugin.reset( new TestTransform(mock.handle(), masked) );
    }

    void set(const char* name,
             double v) { mock.params.params[name]->value[0] = v; }
};

// the image of each clip: the fake host has no clipGetImage (nor abort)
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

template <class PIX> const char* depthOf();
template <> const char* depthOf<unsigned char>() { return kOfxBitDepthByte; }
template <> const char* depthOf<unsigned short>() { return kOfxBitDepthShort; }
template <> const char* depthOf<float>() { return kOfxBitDepthFloat; }
template <class PIX> constexpr int maxOf() { return std::is_floating_point<PIX>::value ? 1 : (int)( (PIX)-1 ); }

// the samples of a source
enum SamplesEnum
{
    eSamplesZero, // 0 (the output)
    eSamplesRandom, // pseudo-random, in [-0.5, 1.5) for floats, the whole range for integers
    eSamplesSpecial, // random, and -0, NaN and +-inf here and there (floats)
    eSamplesNaNColumn, // random, and one NaN at (4, 10) (floats)
    eSamplesInfinite, // random, and pairs of pixels +inf, -inf side by side here and there, no NaN (floats)
    eSamplesInfiniteBlocks, // random, and a block of +inf next to a block of -inf, no NaN (floats)
};

// an image of the fake host, RGBA or Alpha (nc), its bounds and RoD b
template <class PIX>
struct TestImage
{
    std::vector<PIX> data;
    SxMock::Props props;
    std::unique_ptr<OFX::Image> image; // the same pixels, for the reference

    TestImage(const OfxRectI& b,
              int nc,
              SamplesEnum samples,
              unsigned seed = 12345)
        : data( (size_t)(b.x2 - b.x1) * (b.y2 - b.y1) * nc, PIX() )
    {
        unsigned h = seed;
        for (size_t i = 0; samples != eSamplesZero && i < data.size(); ++i) {
            h = h * 1103515245u + 12345u;
            const unsigned r = (h >> 8) & 0xffff;
            data[i] = std::is_floating_point<PIX>::value ? (PIX)(r / 32768.f - 0.5f) : (PIX)( r * (maxOf<PIX>() + 1.) / 65536. );
            if constexpr (std::is_floating_point<PIX>::value) {
                if ( (samples == eSamplesSpecial) && (i % 37 == 5) ) {
                    const PIX s[4] = { -0.f, NAN, INFINITY, -INFINITY };
                    data[i] = s[(i / 37) % 4];
                }
            }
        }
        if constexpr (std::is_floating_point<PIX>::value) {
            for (size_t i = 0; samples == eSamplesInfinite && i < data.size(); ++i) {
                const size_t p = i / nc;
                if ( (p % 23 == 7) || (p % 23 == 8) ) {
                    data[i] = (p % 23 == 7) ? INFINITY : -INFINITY;
                }
            }
            for (size_t i = 0; samples == eSamplesInfiniteBlocks && i < data.size(); ++i) {
                const size_t p = i / nc;
                const int x = b.x1 + (int)( p % (size_t)(b.x2 - b.x1) ), y = b.y1 + (int)( p / (size_t)(b.x2 - b.x1) );
                if ( (y >= 6) && (y < 24) && (x >= 8) && (x < 30) ) {
                    data[i] = (x < 19) ? INFINITY : -INFINITY;
                }
            }
            if (samples == eSamplesNaNColumn) {
                data[( (size_t)(10 - b.y1) * (b.x2 - b.x1) + (4 - b.x1) ) * nc] = NAN;
            }
        }
        SxMock::setImageProps(props, data.data(), b, b, (nc == 1) ? kOfxImageComponentAlpha : kOfxImageComponentRGBA, depthOf<PIX>(),
                              kOfxImagePreMultiplied, "image");
        image.reset( new OFX::Image( props.handle() ) );
    }
};

// an inverse transform (canonical = pixel coordinates here) x' = a x + b y + tx, y' = c x + d y + ty
OFX::Matrix3x3
affine(double a,
       double b,
       double tx,
       double c,
       double d,
       double ty)
{
    OFX::Matrix3x3 m;
    m(0,0) = a; m(0,1) = b; m(0,2) = tx;
    m(1,0) = c; m(1,1) = d; m(1,2) = ty;
    m(2,0) = 0.; m(2,1) = 0.; m(2,2) = 1.;

    return m;
}

struct Transform
{
    const char* name;
    OFX::Matrix3x3 H;
    bool prefilterOff; // only without Downscale Filtering Exact and Feline (a separable downscale, see the header)
};

// a render, and what it is compared with
struct Render
{
    OFX::FilterEnum filter;
    bool clamp;
    bool blackOutside;
    bool prefilter; // Downscale Filtering: Exact, or Feline with feline (else Supersampling)
    bool feline;
    bool masked; // the masked plug-in, with a mask and Mix 0.6 (false on a masked instance: Mix 1, no mask)
    bool blur; // motion blur, over a transform that doesn't move
    bool rows = false; // Downscale Filtering Rows (then prefilter and feline are false)
    bool none = false; // Downscale Filtering None (then prefilter, feline and rows are false)
    bool rowsCompat = false; // Downscale Filtering Rows (compat) (then prefilter, feline, rows and none are false)
    OFX::MaskClampEnum maskClamp = OFX::MaskClampEnum::eMaskClampNone; // the plug-in's mask clamp (setMaskClamp), when masked
    std::optional<float> mix = std::nullopt; // the Mix of the reference, unclamped, of a masked plug-in (by default 0.6 when masked, else
                                             // 1 for the unmasked plug-in or Mix 1)
    // the plug-in's mode: eFilterClampNegative renders on an instance with Deringing (gNegative)
    OFX::FilterClampEnum clampMode = OFX::FilterClampEnum::eFilterClampSourceRange;
    bool deringing = false; // Deringing (eFilterClampNegative only)
    bool nonFinite = false; // the source has non-finite samples (eSamplesSpecial, eSamplesNaNColumn, eSamplesInfinite...)
    // the source has NaN or -0 samples (eSamplesSpecial, eSamplesNaNColumn), which the pixel copy keeps as they are where
    // the interpolation spreads a NaN (0 x NaN) or gives +0; its infinite samples alone, the copy and the interpolation's
    // limits agree on
    bool nanSamples = false;
};

// The source pixel of the output pixel (x, y) through the pixel map m: clamped to the bounds without Black Outside,
// NULL outside them with it
template <class PIX>
const PIX*
sourcePixel(const OFX::Image* src,
            const OFX::Transform3x3PixelMap& m,
            int x,
            int y,
            bool blackOutside)
{
    const OfxRectI& b = src->getBounds();
    long long sx = m.xx * (long long)x + m.xy * (long long)y + m.x0;
    long long sy = m.yx * (long long)x + m.yy * (long long)y + m.y0;
    if (!blackOutside) {
        sx = (std::max)( (long long)b.x1, (std::min)(sx, (long long)b.x2 - 1) );
        sy = (std::max)( (long long)b.y1, (std::min)(sy, (long long)b.y2 - 1) );
    }
    const bool in = (b.x1 <= sx) && (sx < b.x2) && (b.y1 <= sy) && (sy < b.y2);

    return in ? (const PIX*)src->getPixelAddress( (int)sx, (int)sy ) : NULL;
}

// The reference of the window: the kernel's interpolation of each output pixel (on a source with non-finite
// samples, the pixel copy where the render copies), then ofxsMaskMix
template <class PIX>
void
reference(const OFX::Image* src,
          const OFX::Image* mask,
          const OFX::Matrix3x3& H,
          const OfxRectI& win,
          const Render& r,
          std::vector<PIX>* ref)
{
    typedef OFX::Transform3x3Processor<PIX, 4, maxOf<PIX>()> Processor;
    typename Processor::InterpolateRow interpolateRow = NULL;
    if ( !OFX::ofxsFilterDispatch<OFX::eFilterSetSinc>(r.filter, false, [&](auto f, auto /*c*/) {
        interpolateRow = &OFX::transform3x3InterpolateRow<PIX, 4, decltype(f)::value>;
    }) ) {
        ref->clear(); // (every filter is known here)

        return;
    }
    OFX::Transform3x3Sampling s = { src, src->getBounds(), r.blackOutside, r.prefilter,
                                    OFX::ofxsFilterClampsRange(r.clamp, r.deringing, r.clampMode) && OFX::ofxsFilterUsesClamp(r.filter),
                                    r.prefilter && r.feline };
    s.rows = r.rows || r.rowsCompat;
    // Rows (compat): rowsFinite false, so every pixel reads the samples of weight 0 (ofxsFilterRowsZeroTapsPixel)
    s.rowsCompat = r.rowsCompat;
    // Rows through its row buffer, as the render without motion blur (functional_rows_buffer compares it with Rows per
    // pixel)
    OFX::OfxsFilterRowsScratch rowsScratch;
    s.rowsScratch = &rowsScratch;
    s.none = r.none;
    s.clampMode = r.clampMode;
    const bool clip = OFX::ofxsFilterClipsNegative(r.clamp, r.clampMode);
    s.clipNegative = clip;
    const int w = win.x2 - win.x1;
    std::vector<float> pixels( (size_t)w * 4 );
    ref->assign( (size_t)w * (win.y2 - win.y1) * 4, PIX() );
    // a pixel map with a filter that interpolates the pixels (not with motion blur, rendered per pixel), on a source
    // with NaN or -0 samples: the source pixels, as they are (the render's pixel copy), where the interpolation would
    // spread a NaN or give +0. On the other sources the reference interpolates: testDepth checks that on the finite
    // ones it gives the source pixels (copyDiffers), the property the copy relies on, and testInfiniteLimits that on
    // the infinite ones (no NaN) the copy is the interpolation's limit. Rows (compat) copies only where it reads no
    // sample of weight 0 (transform3x3PixelMapCopiesRowsCompat; elsewhere its render copies only where the samples it
    // may read are tame, where the interpolation gives the copy too, but for the sign of a -0 sample).
    OFX::Transform3x3PixelMap m;
    const bool copies = r.nanSamples && !r.blur && OFX::transform3x3FilterCopiesPixels(r.filter) && OFX::transform3x3PixelMapOf(H, &m) &&
                        ( !r.rowsCompat || OFX::transform3x3PixelMapCopiesRowsCompat(m, r.filter) );
    for (int y = win.y1; y < win.y2; ++y) {
        if (copies) {
            for (int x = win.x1; x < win.x2; ++x) {
                const PIX* p = sourcePixel<PIX>(src, m, x, y, r.blackOutside);
                for (int c = 0; c < 4; ++c) {
                    pixels[(size_t)(x - win.x1) * 4 + c] = p ? (float)p[c] : 0.f;
                }
            }
        } else {
            interpolateRow(s, H, y, win.x1, win.x2, &pixels[0]);
        }
        if (clip) {
            // eFilterClampNegative: the output clipped before the mask and Mix
            OFX::ofxsFilterClipNegative( pixels.data(), static_cast<int>( pixels.size() ) );
        }
        for (int x = win.x1; x < win.x2; ++x) {
            PIX* d = &(*ref)[( (size_t)(y - win.y1) * w + (x - win.x1) ) * 4];
            // (a Mix in [0, 1] gives the same bits with every Mix clamp)
            const float mix = r.mix.value_or(r.masked ? 0.6f : 1.f);
            if ( r.masked || r.mix.has_value() ) {
                // a given Mix is a masked plug-in's (the only ones with a Mix), which blends with the source also without a mask
                OFX::ofxsMaskMix<PIX, 4, maxOf<PIX>(), true>(&pixels[(size_t)(x - win.x1) * 4], x, y, src, r.masked, mask, mix, false, d, false,
                                                             r.maskClamp, OFX::MixClampEnum::eMixClampNone);
            } else {
                OFX::ofxsMaskMix<PIX, 4, maxOf<PIX>(), false>(&pixels[(size_t)(x - win.x1) * 4], x, y, src, false, NULL, mix, false, d, false,
                                                              OFX::MaskClampEnum::eMaskClampNone, OFX::MixClampEnum::eMixClampNone);
            }
        }
    }
}

const OfxRectI kSrcB = { 0, 0, 40, 30 };

// The tolerance of Feline's lazy render (OfxsFilterFelineLazy) against the per-pixel reference, in units in the
// last place of 1 (relative beyond 1): the largest difference measured is 1 ulp (see the summary line)
constexpr double kLazyUlps = 2.;
double gLazyMax = 0.; // the largest difference measured (relative beyond 1), in float
// The values of Feline's lazy render whose class (+inf, -inf, finite) differs from the per-pixel reference's, from
// infinite samples (see check()), and their bound, just above the count measured in the builds that fuse
// multiply-adds and in those that don't, told apart by the FMA instructions the compiler may use: 76,892 and 76,896 in
// Apple clang's plain and contracted builds (arm64), 76,892 in GCC 13's contracted build (x86-64 with -mfma), 56,082
// in GCC 13's plain build (x86-64, no FMA instructions)
long gLazyClassDiffer = 0;
#if defined(__FMA__) || defined(__aarch64__) || defined(__ARM_FEATURE_FMA)
constexpr long kLazyClassDifferMax = 77000;
#else
constexpr long kLazyClassDifferMax = 56500;
#endif
long gLazyDiffer = 0; // the float values that differ
Instance* gNegative[2] = { NULL, NULL }; // the instances with Deringing (eFilterClampNegative), unmasked and masked
double gLazyMaxLevels = 0.; // the largest difference in 8 and 16 bits, in levels
const OfxRectI kWin = { -5, -5, 45, 35 };

// The plug-in's render of the window win (kWin) into dst (of win): the inverse transform H and the render r, on src
// (masked by mask, on a masked instance; with eFilterClampNegative, on the instance of the same masking with
// Deringing), the lower field if lowerField (then src and dst are in field lines). gImages keeps the images: the
// caller clears it.
template <class PIX>
void
renderPlugin(Instance& instance,
             const OFX::Matrix3x3& H,
             const Render& r,
             TestImage<PIX>& src,
             TestImage<PIX>& mask,
             TestImage<PIX>& dst,
             const OfxRectI& win = kWin,
             bool lowerField = false)
{
    // eFilterClampNegative: the instance of the same masking with Deringing
    Instance& in = (r.clampMode == OFX::FilterClampEnum::eFilterClampNegative) ? *gNegative[instance.masked] : instance;
    assert( !r.deringing || (&in != &instance) );
    for (const char* c : { kOfxImageEffectOutputClipName, kOfxImageEffectSimpleSourceClipName }) {
        in.mock.clips[c]->s[kOfxImageEffectPropComponents] = { kOfxImageComponentRGBA };
        in.mock.clips[c]->s[kOfxImageEffectPropPixelDepth] = { depthOf<PIX>() };
    }
    gImages.clear();
    gImages[in.mock.clips[kOfxImageEffectOutputClipName].get()] = &dst.props;
    gImages[in.mock.clips[kOfxImageEffectSimpleSourceClipName].get()] = &src.props;
    if (in.masked) {
        SxMock::Props& mc = *in.mock.clips["Mask"];
        mc.s[kOfxImageEffectPropPixelDepth] = { depthOf<PIX>() };
        mc.i[kOfxImageClipPropConnected] = { r.masked ? 1 : 0 };
        gImages[&mc] = &mask.props;
    }
    in.plugin->inverse = H;
    in.set(kParamFilterType, r.filter);
    in.set(kParamFilterClamp, r.clamp);
    if (&in != &instance) {
        in.set(kParamFilterDeringing, r.deringing);
    }
    in.set(kParamFilterBlackOutside, r.blackOutside);
    in.set(kParamFilterDownscale, r.rowsCompat ? OFX::eFilterDownscaleRowsCompat : r.none ? OFX::eFilterDownscaleNone : r.rows ? OFX::eFilterDownscaleRows : !r.prefilter
           ? OFX::eFilterDownscaleSupersampling : r.feline ? OFX::eFilterDownscaleFeline : OFX::eFilterDownscaleExact);
    in.set(kParamTransform3x3MotionBlur, r.blur ? 1. : 0.);
    in.set(kParamShutter, r.blur ? 1. : 0.);
    OFX::RenderArguments args = OFX::RenderArguments();
    args.time = 0.;
    args.renderScale.x = args.renderScale.y = 1.;
    args.renderWindow = win;
    args.fieldToRender = lowerField ? OFX::eFieldLower : OFX::eFieldNone;
    args.renderQualityDraft = false;
    static_cast<OFX::ImageEffect&>(*in.plugin).render(args);
}

// One render of transform t against the reference, on the source src (masked by referenceMask in the reference, if
// given, else by mask; with the source in the channels that process leaves unprocessed, if given), of the window win;
// the reference renders refRender, if given, else r. Returns the reference, for the pixel copy checks.
template <class PIX>
std::vector<PIX>
check(Instance& in,
      const Transform& t,
      const Render& r,
      TestImage<PIX>& src,
      TestImage<PIX>& mask,
      const char* sourceName,
      const TestImage<PIX>* referenceMask = NULL,
      const OFX::OfxsProcessChannels* process = NULL,
      const OfxRectI& win = kWin,
      const Render* refRender = NULL)
{
    TestImage<PIX> dst(win, 4, eSamplesZero);
    renderPlugin<PIX>(in, t.H, r, src, mask, dst, win);
    std::vector<PIX> ref;
    reference<PIX>(src.image.get(), (referenceMask ? referenceMask : &mask)->image.get(), t.H, win, refRender ? *refRender : r, &ref);
    if (process) {
        // the channels that are not processed: the source pixel under the output pixel, 0 outside the source
        const bool p[4] = { process->r, process->g, process->b, process->a };
        for (int y = win.y1; y < win.y2; ++y) {
            for (int x = win.x1; x < win.x2; ++x) {
                const PIX* sp = (const PIX*)src.image->getPixelAddress(x, y);
                for (int c = 0; c < 4; ++c) {
                    if (!p[c]) {
                        ref[( (size_t)(y - win.y1) * (win.x2 - win.x1) + (x - win.x1) ) * 4 + c] = sp ? sp[c] : PIX();
                    }
                }
            }
        }
    }
    bool same = std::memcmp( &ref[0], &dst.data[0], ref.size() * sizeof(PIX) ) == 0;
    if constexpr (std::is_same<PIX, float>::value) {
        // every NaN as one value (SxNaN.h): the per-pixel render's float RGBA vector kernel may give a NaN the other
        // sign than the two-pass render's scalar code; every number must still be the same
        if (!same) {
            const size_t i = SxNaN::firstDifference( &ref[0], &dst.data[0], ref.size() );
            if ( i == ref.size() ) {
                ++gNaNSignsOnly;
                same = true;
            } else {
                gFirstDifference = { SxNaN::bits(ref[i]), SxNaN::bits(dst.data[i]), i };
            }
        }
    }
    const bool lazy = r.prefilter && r.feline && OFX::ofxsFilterIsAffine(t.H) && !OFX::ofxsFilterPrefilterIsSeparable(t.H);
    if constexpr (std::is_same<PIX, float>::value) {
        // the other float renders: within SxNaN::kFewUlps
        if (!same && !lazy) {
            const size_t j = SxNaN::firstBeyondUlps( &ref[0], &dst.data[0], ref.size(), SxNaN::kFewUlps );
            if ( j == ref.size() ) {
                ++gWithinUlps;
                gWithinUlpsMax = (std::max)( gWithinUlpsMax, SxNaN::largestUlps( &ref[0], &dst.data[0], ref.size() ) );
                same = true;
            } else {
                gFirstDifference = { SxNaN::bits(ref[j]), SxNaN::bits(dst.data[j]), j };
            }
        }
    }
    if (!same && lazy) {
        // Feline's lazy render (OfxsFilterFelineLazy) stores the filtered source in float: within kLazyUlps of
        // the reference (units in the last place of 1, relative beyond 1), NaN where it is; with integer depths,
        // within one level. Each pass takes the limit of its infinite samples, and the lazy render's passes (the
        // Gaussian along x, then y, then the filter) are not the reference's (the filter merged with the Gaussian,
        // along x then y): where infinities of both signs meet, the two may give opposite infinities, or an
        // infinity against a finite value (with eFilterClampNegative, a -infinity of one clipped to 0 against a
        // +infinity of the other), in either direction; those differences of class are counted
        // (gLazyClassDiffer) and bounded. Motion blur over a transform that doesn't move renders the same way:
        // getInverseTransforms keeps a single transform when the samples are all equal, and the render is then the
        // one without motion blur.
        same = true;
        for (size_t i = 0; i < ref.size(); ++i) {
            const double a = (double)ref[i], b = (double)dst.data[i];
            if (std::is_floating_point<PIX>::value) {
                if ( std::isfinite(a) && std::isfinite(b) ) {
                    const double d = std::abs(a - b) / (std::max)( 1., std::abs(a) );
                    gLazyMax = (std::max)(gLazyMax, d);
                    gLazyDiffer += (d != 0.);
                    same = same && (d <= kLazyUlps * 0x1p-23);
                } else if ( std::isnan(a) || std::isnan(b) ) {
                    same = same && std::isnan(a) && std::isnan(b);
                } else if (a != b) {
                    gLazyClassDiffer += r.nonFinite; // only infinite samples may make them
                    same = same && r.nonFinite;
                }
            } else {
                gLazyMaxLevels = (std::max)( gLazyMaxLevels, std::abs(a - b) );
                same = same && (std::abs(a - b) <= 1.);
            }
        }
    }
    if ( SxCheck::fails(!same) ) {
        std::printf("FAIL %s, %s source, depth %d: filter %d, Clamp %d (mode %d, Deringing %d), Black Outside %d, Prefilter %d, Feline %d, "
                    "Rows %d, None %d, masked %d, blur %d: the render differs from the per-pixel reference\n", t.name, sourceName,
                    (int)sizeof(PIX), (int)r.filter, (int)r.clamp, static_cast<int>(r.clampMode), (int)r.deringing, (int)r.blackOutside,
                    (int)r.prefilter, (int)r.feline, (int)r.rows, (int)r.none, (int)r.masked, (int)r.blur);
        if constexpr (std::is_same<PIX, float>::value) {
            std::printf("  first differing value %zu: reference 0x%08x, render 0x%08x\n", gFirstDifference.index,
                        (unsigned)gFirstDifference.reference, (unsigned)gFirstDifference.render);
        }
    }
    gImages.clear();

    return ref;
}

// Every transform: on float RGBA with every filter, Clamp, Black Outside and Downscale Filtering (and on the
// special sources if special), then on byte, short and float, masked or not, with or without motion blur, with
// every filter. With copyDiffers, the number of renders of each filter whose reference is not the source pixel
// (the pixel maps).
template <class PIX>
void
testDepth(Instance* inst[2],
          const Transform* transforms,
          size_t n,
          bool all,
          bool special,
          std::vector<int>* copyDiffers)
{
    TestImage<PIX> mask(kSrcB, 1, eSamplesRandom, 777);
    for (SamplesEnum samples : { eSamplesRandom, eSamplesSpecial, eSamplesNaNColumn }) {
        if ( (samples != eSamplesRandom) && ( !special || !std::is_floating_point<PIX>::value ) ) {
            continue;
        }
        TestImage<PIX> src(kSrcB, 4, samples);
        const char* sourceName = samples == eSamplesRandom ? "random" : samples == eSamplesSpecial ? "special" : "NaN column";
        for (size_t t = 0; t < n; ++t) {
            for (int filter = OFX::eFilterImpulse; filter <= OFX::eFilterSinc4; ++filter) {
                for (int k = 0; k < (all ? 50 : 8); ++k) {
                    Render r;
                    r.filter = (OFX::FilterEnum)filter;
                    r.nonFinite = (samples != eSamplesRandom);
                    r.nanSamples = r.nonFinite;
                    if (all && (k >= 20)) {
                        // eFilterClampNegative: Clamp (20 to 29), Deringing (30 to 39) and both (40 to 49), with or
                        // without Black Outside, and every Downscale Filtering (Supersampling, Exact, Feline, Rows, None)
                        const int d = ( (k - 20) / 2 ) % 5;
                        r.clampMode = OFX::FilterClampEnum::eFilterClampNegative; r.clamp = (k < 30) || (k >= 40); r.deringing = k >= 30;
                        r.blackOutside = k & 1;
                        r.prefilter = (d == 1) || (d == 2); r.feline = d == 2; r.rows = d == 3; r.none = d == 4; r.masked = false;
                        r.blur = false;
                    } else if (all) {
                        // every Clamp, Black Outside and Downscale Filtering (Supersampling, Exact, Feline, Rows, None), unmasked,
                        // no blur
                        r.clamp = k & 1; r.blackOutside = k & 2; r.prefilter = (k >= 4) && (k < 12); r.feline = (k >= 8) && (k < 12);
                        r.rows = (k >= 12) && (k < 16); r.none = k >= 16; r.masked = false; r.blur = false;
                    } else if (k < 4) {
                        // masked or not, blur or not, Clamp, Black Outside and Exact or Feline alternating
                        r.masked = k & 1; r.blur = k & 2; r.clamp = (filter + k) & 1; r.blackOutside = (filter + k) & 2;
                        r.prefilter = (k == 1) || (k == 3); // Exact, Feline
                        r.feline = k == 3;
                    } else if (k < 6) {
                        // Rows, masked, or with motion blur (ofxsFilterInterpolate2DRows per sample)
                        r.masked = k == 4; r.blur = k == 5; r.clamp = (filter + k) & 1; r.blackOutside = (filter + k) & 2;
                        r.prefilter = false; r.feline = false; r.rows = true;
                    } else {
                        // None, masked, or with motion blur (ofxsFilterInterpolate2D per sample)
                        r.masked = k == 6; r.blur = k == 7; r.clamp = (filter + k) & 1; r.blackOutside = (filter + k) & 2;
                        r.prefilter = false; r.feline = false; r.none = true;
                    }
                    if (r.prefilter && transforms[t].prefilterOff) {
                        continue;
                    }
                    if ( !all && r.clamp && ( (k & 1) || (k == 4) || (k == 6) ) ) {
                        // also eFilterClampNegative on byte, short and float, masked (Rows and None too) or with motion blur:
                        // Clamp, then Clamp and Deringing
                        Render n = r;
                        n.clampMode = OFX::FilterClampEnum::eFilterClampNegative;
                        check<PIX>(*inst[n.masked], transforms[t], n, src, mask, sourceName);
                        n.deringing = true;
                        check<PIX>(*inst[n.masked], transforms[t], n, src, mask, sourceName);
                    }
                    const std::vector<PIX> ref = check<PIX>(*inst[r.masked], transforms[t], r, src, mask, sourceName);
                    // the pixel maps: is the (unmasked) reference the source pixel (no special sample)?
                    OFX::Transform3x3PixelMap m;
                    // (not with eFilterClampNegative, which clips the negative source pixels)
                    if ( copyDiffers && (samples == eSamplesRandom) && !r.masked && !OFX::ofxsFilterClipsNegative(r.clamp, r.clampMode) &&
                         OFX::transform3x3PixelMapOf(transforms[t].H, &m) ) {
                        bool differs = false;
                        for (int y = kWin.y1; y < kWin.y2; ++y) {
                            for (int x = kWin.x1; x < kWin.x2; ++x) {
                                const PIX* p = sourcePixel<PIX>(src.image.get(), m, x, y, r.blackOutside);
                                const PIX zero[4] = { PIX(), PIX(), PIX(), PIX() };
                                differs = differs || std::memcmp(p ? p : zero, &ref[( (size_t)(y - kWin.y1) * (kWin.x2 - kWin.x1) + (x - kWin.x1) ) * 4], 4 * sizeof(PIX) ) != 0;
                            }
                        }
                        (*copyDiffers)[filter] += differs;
                    }
                }
            }
        }
    }
}

void
testTransforms(Instance* inst[2],
               const Transform* transforms,
               size_t n,
               std::vector<int>* copyDiffers)
{
    if (copyDiffers) {
        copyDiffers->assign(OFX::eFilterSinc4 + 1, 0);
    }
    testDepth<float>(inst, transforms, n, true, true, copyDiffers);
    testDepth<unsigned char>(inst, transforms, n, false, false, copyDiffers);
    testDepth<unsigned short>(inst, transforms, n, false, false, copyDiffers);
    testDepth<float>(inst, transforms, n, false, false, copyDiffers);
}

// #303: the row driver, per pixel and prefiltered
void
testRowDriver(Instance* inst[2])
{
    const double c = std::cos(0.3), s = std::sin(0.3);
    OFX::Matrix3x3 perspective = affine(1.1 * c, -1.1 * s, 4., 1.1 * s, 1.1 * c, -3.);
    perspective(2,0) = 0.004; perspective(2,1) = 0.002;
    const Transform transforms[] = {
        { "rotation, downscale", affine(2.3 * c, -2.3 * s, 4., 2.3 * s, 2.3 * c, -3.), false },
        { "rotation, upscale", affine(0.6 * c, 0.6 * s, 10., -0.6 * s, 0.6 * c, 8.), false },
        { "perspective", perspective, false },
    };
    testTransforms(inst, transforms, sizeof(transforms) / sizeof(transforms[0]), NULL);
    std::printf("row driver: rotations and a perspective\n");
}

// #313: the pixel maps, where the interpolating filters copy the pixels
void
testPixelCopy(Instance* inst[2])
{
    const Transform transforms[] = {
        { "translation", affine(1., 0., 3., 0., 1., -2.), false },
        { "translation 10", affine(1., 0., 10., 0., 1., -2.), false }, // the -1 taps of the window's left column: x = 4
        { "90 degrees", affine(0., -1., 30., 1., 0., 4.), false },
        { "180 degrees", affine(-1., 0., 40., 0., -1., 30.), false },
        { "270 degrees", affine(0., 1., -6., -1., 0., 37.), false },
        { "flip", affine(1., 0., 5., 0., -1., 26.), false },
        { "outside", affine(1., 0., 70., 0., 1., 0.), false },
    };
    std::vector<int> copyDiffers;
    testTransforms(inst, transforms, sizeof(transforms) / sizeof(transforms[0]), &copyDiffers);
    // the copied filters interpolate to the source pixels (the sinc-based ones too, since #317)
    for (int filter = OFX::eFilterImpulse; filter <= OFX::eFilterSinc4; ++filter) {
        if ( SxCheck::fails(OFX::transform3x3FilterCopiesPixels( (OFX::FilterEnum)filter ) && (copyDiffers[filter] != 0)) ) {
            std::printf("FAIL pixel copy: filter %d: %d renders of a pixel map differ from the source pixels\n", filter,
                        copyDiffers[filter]);
        }
    }
    std::printf("pixel copy: integer translations, quarter turns and a flip\n");
}

// #314: the axis-aligned and axis-swapping transforms rendered in two passes, and the downscales that are not
void
testTwoPass(Instance* inst[2])
{
    OFX::Matrix3x3 z2 = affine(0.6, 0., 3.3, 0., 0.9, -2.7);
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            z2(i, j) *= 2.;
        }
    }
    const Transform transforms[] = {
        { "fractional translation", affine(1., 0., 2.25, 0., 1., -1.75), false },
        { "upscale", affine(0.6, 0., 3.3, 0., 0.9, -2.7), false },
        { "upscale, flips", affine(-0.7, 0., 30.1, 0., -0.8, 27.4), false },
        { "upscale, z = 2", z2, false },
        { "270 degrees, half pixel", affine(0., 1., -5.5, -1., 0., 37.), false },
        { "90 degrees, upscale", affine(0., -0.75, 25.3, 0.6, 0., 3.1), false },
        { "upscale x, downscale y by 3.5", affine(0.7, 0., 1.25, 0., 3.5, 0.5), true },
        { "downscale x by 3.5, upscale y", affine(3.5, 0., 1.25, 0., 0.7, 0.5), true },
        { "90 degrees, downscale x by 3.5", affine(0., -0.8, 30.2, 3.5, 0., 2.5), true },
    };
    testTransforms(inst, transforms, sizeof(transforms) / sizeof(transforms[0]), NULL);
    std::printf("two passes: translations, upscales, flips and quarter turns, and downscales\n");
}

// #315: rotations by 34 degrees with a uniform scale down, 1/2 to 1/16, and a scale by 1/3 then a rotation:
// isotropic footprints, which Exact renders per pixel
void
testIsotropic(Instance* inst[2])
{
    std::vector<Transform> transforms;
    static char names[4][32];
    int k = 0;
    for (double s : { 2., 4., 8., 16. }) {
        const double c = s * std::cos(0.6), d = s * std::sin(0.6);
        std::snprintf(names[k], sizeof(names[k]), "rotated 1/%g", s);
        transforms.push_back( { names[k++], affine(c, -d, 20. - 20. * c + 15. * d, d, c, 15. - 20. * d - 15. * c), false } );
    }
    const double c = 3. * std::cos(2.1), d = 3. * std::sin(2.1);
    transforms.push_back( { "scale 1/3, rotated", affine(c, -d, 25., d, c, 10.), false } );
    testTransforms(inst, transforms.data(), transforms.size(), NULL);
    std::printf("isotropic: rotations with a uniform scale down\n");
}

// eFilterClampNegative's Clamp sets the rows to 0 where negative in Transform3x3Processor::row(), in chunks of 256
// pixels: a masked render (Mix 0.6) of rows of 600 pixels, two full chunks and a partial one, float RGBA, with
// Cubic upscaling the source 15 times along x (so every pixel samples it, and the mask is under every pixel), against
// the per-pixel reference, which clips the whole row before the mask and Mix.
void
testWideClip(Instance* inst[2])
{
    const OfxRectI win = { 0, 0, 600, 3 };
    TestImage<float> src(kSrcB, 4, eSamplesRandom);
    TestImage<float> mask(win, 1, eSamplesRandom, 777);
    const Transform t = { "rows of 600 pixels, 15:1", affine(1. / 15., 0., 0., 0., 1., 4.), false };
    Render r = { OFX::eFilterCubic, true, false, false, false, true, false };
    r.clampMode = OFX::FilterClampEnum::eFilterClampNegative;
    const int failures = gFailures;
    check<float>(*inst[1], t, r, src, mask, "random", NULL, NULL, win);
    std::printf("wide rows: Clamp (eFilterClampNegative), masked with Mix 0.6, rows of %d pixels: %s\n", win.x2 - win.x1,
                (gFailures == failures) ? "as the reference" : "FAILED");
}

// Negative row bytes: src, its rows in reverse order in memory, against src in order (the filters step from tap to tap
// in memory, ofxsFilterTapAddresses), with every filter and Downscale Filtering, with and without Black Outside
template <class PIX>
void
testFlippedRowsOf(Instance* inst[2])
{
    TestImage<PIX> src(kSrcB, 4, eSamplesRandom);
    TestImage<PIX> flipped(kSrcB, 4, eSamplesRandom);
    TestImage<PIX> mask(kSrcB, 1, eSamplesRandom, 777);
    const size_t row = (size_t)(kSrcB.x2 - kSrcB.x1) * 4;
    const int h = kSrcB.y2 - kSrcB.y1;
    for (int j = 0; j < h; ++j) {
        std::copy( src.data.begin() + j * row, src.data.begin() + (j + 1) * row, flipped.data.begin() + (h - 1 - j) * row );
    }
    flipped.props.p[kOfxImagePropData] = { &flipped.data[(h - 1) * row] };
    flipped.props.i[kOfxImagePropRowBytes] = { -(int)(row * sizeof(PIX)) };
    flipped.image.reset( new OFX::Image( flipped.props.handle() ) );
    const double c = std::cos(0.3), s = std::sin(0.3);
    const Transform transforms[] = {
        { "rotation, downscale", affine(2.3 * c, -2.3 * s, 4., 2.3 * s, 2.3 * c, -3.), false },
        { "rotation, upscale", affine(0.6 * c, 0.6 * s, 10., -0.6 * s, 0.6 * c, 8.), false },
    };
    const int failures = gFailures;
    for (const Transform& t : transforms) {
        for (int filter = OFX::eFilterImpulse; filter <= OFX::eFilterSinc4; ++filter) {
            for (int k = 0; k < 10; ++k) {
                const int d = k / 2; // Supersampling, Exact, Feline, Rows, None
                Render r = { (OFX::FilterEnum)filter, true, (k & 1) != 0, (d == 1) || (d == 2), d == 2, false, false };
                r.rows = d == 3;
                r.none = d == 4;
                TestImage<PIX> a(kWin, 4, eSamplesZero);
                TestImage<PIX> b(kWin, 4, eSamplesZero);
                renderPlugin<PIX>(*inst[0], t.H, r, src, mask, a);
                renderPlugin<PIX>(*inst[0], t.H, r, flipped, mask, b);
                gImages.clear();
                if ( SxCheck::fails(std::memcmp( a.data.data(), b.data.data(), a.data.size() * sizeof(PIX) ) != 0) ) {
                    std::printf("FAIL %s, depth %d: filter %d, Black Outside %d, Prefilter %d, Feline %d, Rows %d, None %d: the source "
                                "with negative row bytes renders differently\n", t.name, (int)sizeof(PIX), filter, (int)r.blackOutside,
                                (int)r.prefilter, (int)r.feline, (int)r.rows, (int)r.none);
                }
            }
        }
    }
    std::printf("negative row bytes, depth %d: %s\n", (int)sizeof(PIX), (gFailures == failures) ? "as the rows in order" : "FAILED");
}

void
testFlippedRows(Instance* inst[2])
{
    testFlippedRowsOf<float>(inst);
    testFlippedRowsOf<unsigned char>(inst);
}

// #292: the affine transforms that Feline renders lazily (OfxsFilterFelineLazy, where it is cheaper), about
// and across the source's edges and corners
void
testFelineAffine(Instance* inst[2])
{
    const double c = std::cos(0.5), s = std::sin(0.5);
    const Transform transforms[] = {
        { "rotated, 1/1.5", affine(1.5 * c, -1.5 * s, 12., 1.5 * s, 1.5 * c, -8.), false },
        { "rotated 3:1", affine(3. * c, -s, 2., 3. * s, c, -20.), false },
        { "skew 1 at 1/2", affine(2., 2., -30., 0., 2., -15.), false },
        { "aligned 3:1.5, rotated output", affine(3. * c, -3. * s, 5., 1.5 * s, 1.5 * c, -3.), false },
    };
    testTransforms(inst, transforms, sizeof(transforms) / sizeof(transforms[0]), NULL);
    std::printf("Feline affine: rotations, a skew and a rotated output, scaled down; Feline lazy: %ld float values differ, at most %.3g "
                "(%.2g ulps of 1, tolerance %g), at most %g levels in 8 and 16 bits\n",
                gLazyDiffer, gLazyMax, gLazyMax / 0x1p-23, kLazyUlps, gLazyMaxLevels);
}
// The host's threads (SxMock::setThreads): Transform3x3Processor gives the free threads blocks of rows, except for
// the renders that keep one band per thread (rendersInBands). The output must not depend on the number of threads:
// renders of a 210 x 157 window (at least 4096 pixels per thread, rows not a multiple of the 16-row blocks, not
// starting at 0) with 1, 2, 4 and 8 threads give the same bytes as without the thread suite. The renders: per
// pixel (rotations, a perspective, with Clamp and Black Outside), motion blur over a moving transform, two passes
// and the separable prefilter (bands), Exact per pixel, and Feline's cached render (bands), on float RGBA (the
// vector path) and bytes.
template <class PIX>
void
testThreadsOf(Instance& in)
{
    const OfxRectI srcB = { 0, 0, 160, 120 };
    const OfxRectI win = { -20, -15, 190, 142 };
    TestImage<PIX> src(srcB, 4, eSamplesRandom, 4321);
    const double c = std::cos(0.4), s = std::sin(0.4);
    struct Case
    {
        const char* name;
        OFX::Matrix3x3 H;
        OFX::FilterEnum filter;
        bool clamp;
        bool blackOutside;
        OFX::FilterDownscaleEnum downscale;
        double blur; // motion blur, over a transform that moves by 6 pixels along x over the shutter
    };
    OFX::Matrix3x3 perspective = affine(0.9 * c, -0.9 * s, 30., 0.9 * s, 0.9 * c, -10.);
    perspective(2,0) = 0.002;
    perspective(2,1) = 0.001;
    const Case cases[] = {
        { "per pixel, rotation", affine(c, -s, 40., s, c, -30.), OFX::eFilterCubic, false, true, OFX::eFilterDownscaleSupersampling, 0. },
        { "per pixel, rotation, Keys, Clamp, edges", affine(1.1 * c, -1.1 * s, 60., 1.1 * s, 1.1 * c, -40.), OFX::eFilterKeys, true, false,
          OFX::eFilterDownscaleSupersampling, 0. },
        { "per pixel, perspective, Lanczos4", perspective, OFX::eFilterLanczos4, false, true, OFX::eFilterDownscaleSupersampling, 0. },
        { "motion blur, moving rotation", affine(c, -s, 40., s, c, -30.), OFX::eFilterCubic, false, true, OFX::eFilterDownscaleSupersampling, 1. },
        { "two passes, fractional translation", affine(1., 0., 3.25, 0., 1., -2.5), OFX::eFilterKeys, false, true, OFX::eFilterDownscaleSupersampling, 0. },
        { "separable prefilter, scale 1/2", affine(2., 0., 1.5, 0., 2., -3.), OFX::eFilterCubic, false, true, OFX::eFilterDownscaleExact, 0. },
        { "Exact, rotation scaled down", affine(1.8 * c, -1.8 * s, 50., 1.8 * s, 1.8 * c, -20.), OFX::eFilterCubic, true, true,
          OFX::eFilterDownscaleExact, 0. },
        { "Feline, rotation scaled down", affine(1.8 * c, -1.8 * s, 50., 1.8 * s, 1.8 * c, -20.), OFX::eFilterCubic, false, true,
          OFX::eFilterDownscaleFeline, 0. },
        { "None, two passes, scale 1/3", affine(3., 0., 1.5, 0., 3., -3.), OFX::eFilterLanczos4, true, true, OFX::eFilterDownscaleNone, 0. },
        { "None, swapped axes scaled down", affine(0., 2.5, 1.5, 2.5, 0., -3.), OFX::eFilterCubic, false, false,
          OFX::eFilterDownscaleNone, 0. },
        { "None, motion blur, moving rotation", affine(2. * c, -2. * s, 40., 2. * s, 2. * c, -30.), OFX::eFilterCubic, false, true,
          OFX::eFilterDownscaleNone, 1. },
    };
    for (const char* cl : { kOfxImageEffectOutputClipName, kOfxImageEffectSimpleSourceClipName }) {
        in.mock.clips[cl]->s[kOfxImageEffectPropComponents] = { kOfxImageComponentRGBA };
        in.mock.clips[cl]->s[kOfxImageEffectPropPixelDepth] = { depthOf<PIX>() };
    }
    for (const Case& k : cases) {
        in.plugin->inverse = k.H;
        in.plugin->moveX = (k.blur != 0.) ? 6. : 0.;
        in.set(kParamFilterType, k.filter);
        in.set(kParamFilterClamp, k.clamp);
        in.set(kParamFilterBlackOutside, k.blackOutside);
        in.set(kParamFilterDownscale, k.downscale);
        in.set(kParamTransform3x3MotionBlur, k.blur);
        in.set(kParamShutter, k.blur);
        std::vector<PIX> first;
        for (int threads : { 0, 1, 2, 4, 8 }) {
            SxMock::setThreads(threads);
            TestImage<PIX> dst(win, 4, eSamplesZero);
            gImages.clear();
            gImages[in.mock.clips[kOfxImageEffectOutputClipName].get()] = &dst.props;
            gImages[in.mock.clips[kOfxImageEffectSimpleSourceClipName].get()] = &src.props;
            OFX::RenderArguments args = OFX::RenderArguments();
            args.renderScale.x = args.renderScale.y = 1.;
            args.renderWindow = win;
            args.fieldToRender = OFX::eFieldNone;
            static_cast<OFX::ImageEffect&>(*in.plugin).render(args);
            if (threads == 0) {
                first = dst.data;
                continue;
            }
            if ( SxCheck::fails(std::memcmp( &first[0], &dst.data[0], first.size() * sizeof(PIX) ) != 0) ) {
                std::printf("FAIL threads, %s, depth %d, %d threads: the render differs from the one without the thread suite\n", k.name,
                            (int)sizeof(PIX), threads);
            }
        }
        SxMock::setThreads(0);
        gImages.clear();
    }
    in.plugin->moveX = 0.;
    in.set(kParamTransform3x3MotionBlur, 0.);
    in.set(kParamShutter, 0.);
}

void
testThreads(Instance& in)
{
    testThreadsOf<float>(in);
    testThreadsOf<unsigned char>(in);
    std::printf("threads: per pixel, motion blur over a moving transform, two passes, the separable prefilter, Exact, Feline and "
                "None, with 1, 2, 4 and 8 threads\n");
}

// The motion blur's sample times (ofxsTransform3x3VanDerCorput2) are the van der Corput sequence in base 2 as the
// per-digit loop computed it, bit for bit: seeds 0 to 2^20, and 2^16 pseudo-random 32-bit seeds
void
testVanDerCorput()
{
    auto perDigit = [](unsigned int seed) {
        double r = 0.;
        double baseInv = 1. / 2.;
        while (seed != 0) {
            r = r + (double)(seed % 2) * baseInv;
            baseInv = baseInv / 2.;
            seed = seed / 2;
        }

        return r;
    };
    int differ = 0;
    std::uint32_t h = 2463534242u;
    for (std::uint32_t i = 0; i <= (1u << 20) + (1u << 16); ++i) {
        std::uint32_t seed = i;
        if (i > (1u << 20)) {
            h ^= h << 13; h ^= h >> 17; h ^= h << 5; // xorshift32
            seed = h;
        }
        const double a = perDigit(seed), b = OFX::ofxsTransform3x3VanDerCorput2(seed);
        differ += std::memcmp( &a, &b, sizeof(a) ) != 0;
    }
    if ( SxCheck::fails(differ) ) {
        std::printf("FAIL van der Corput: %d seeds differ from the per-digit loop\n", differ);
    }
    std::printf("van der Corput: the bit reversal is the per-digit loop for %u seeds\n", (1u << 20) + (1u << 16) + 1u);
}

// Fringe (kParamMaskFringe), with and without Invert Mask, on a mask image with values in [-0.5, 1.5): the render
// is the reference masked by the Fringe weights (ofxsMaskFringe, checked by functional_mask_fringe_premult_invert),
// also where there is no mask pixel (a mask of 0)
void
testFringe(Instance& in)
{
    const double c = std::cos(0.3), s = std::sin(0.3);
    const Transform t = { "rotation, upscale, Fringe", affine(0.6 * c, 0.6 * s, 10., -0.6 * s, 0.6 * c, 8.), false };
    const Render r = { OFX::eFilterCubic, false, true, false, false, true, false };
    TestImage<float> src(kSrcB, 4, eSamplesRandom);
    TestImage<float> mask(kSrcB, 1, eSamplesRandom, 777);
    in.set(kParamMaskFringe, 1.);
    for (const bool invert : { false, true }) {
        in.set(kParamMaskInvert, invert);
        TestImage<float> weights(kWin, 1, eSamplesZero);
        for (int y = kWin.y1; y < kWin.y2; ++y) {
            for (int x = kWin.x1; x < kWin.x2; ++x) {
                const float* m = (const float*)mask.image->getPixelAddress(x, y);
                weights.data[(size_t)(y - kWin.y1) * (kWin.x2 - kWin.x1) + (x - kWin.x1)] = OFX::ofxsMaskFringe(m ? *m : 0.f, invert);
            }
        }
        check<float>(in, t, r, src, mask, invert ? "random, Invert Mask" : "random", &weights);
    }
    in.set(kParamMaskFringe, 0.);
    in.set(kParamMaskInvert, 0.);
    std::printf("Fringe: on a mask, with and without Invert Mask\n");
}

// The mask clamp (setMaskClamp, #358) on a mask image with values in [-1, 3) and Mix 0.6: the weight 0.6 m is
// clamped to [0, 1] at both ends (below m = 0 and above m = 5/3), and the render is the reference masked with the clamp
void
testMaskClamp(Instance& in)
{
    const double c = std::cos(0.3), s = std::sin(0.3);
    const Transform t = { "rotation, upscale, mask clamp", affine(0.6 * c, 0.6 * s, 10., -0.6 * s, 0.6 * c, 8.), false };
    Render r = { OFX::eFilterCubic, false, true, false, false, true, false };
    r.maskClamp = OFX::MaskClampEnum::eMaskClampWeight;
    TestImage<float> src(kSrcB, 4, eSamplesRandom);
    TestImage<float> mask(kSrcB, 1, eSamplesRandom, 777);
    int below = 0, above = 0;
    for (float& m : mask.data) {
        m *= 2.f; // exact: [-1, 3)
        below += m < 0.f;
        above += 0.6f * m > 1.f;
    }
    if ( SxCheck::fails((below == 0) || (above == 0)) ) {
        std::printf("FAIL mask clamp: the mask doesn't reach both clamps (%d below, %d above)\n", below, above);
    }
    in.plugin->setMaskClamp(OFX::MaskClampEnum::eMaskClampWeight);
    check<float>(in, t, r, src, mask, "random, clamped");
    in.plugin->setMaskClamp(OFX::MaskClampEnum::eMaskClampNone);

    // ImageBlenderMasked, PixelCopierMaskMix and PixelCopierPremultMaskMix (the CImg plug-ins' copiers), with Mix 0.8:
    // with eMaskClampWeight, a mask above 1.25 applies the effect fully and a negative one not at all; with
    // eMaskClampMask (openfx-misc's Dissolve), a mask above 1 applies it at 0.8; their default (setMaskImg without the
    // flag) is eMaskClampNone. Each is the blend of ofxsMaskMixPix (ofxsPremultMaskMixPix for the premult copier,
    // without premult) with the same flag.
    TestImage<float> from(kSrcB, 4, eSamplesRandom, 1), to(kSrcB, 4, eSamplesRandom, 2);
    for (const OFX::MaskClampEnum flag : { OFX::MaskClampEnum::eMaskClampNone, OFX::MaskClampEnum::eMaskClampWeight,
                                           OFX::MaskClampEnum::eMaskClampMask }) {
        const bool clamp = (flag != OFX::MaskClampEnum::eMaskClampNone);
        TestImage<float> blended(kSrcB, 4, eSamplesZero), copied(kSrcB, 4, eSamplesZero), premultCopied(kSrcB, 4, eSamplesZero);
        {
            OFX::ImageBlenderMasked<float, 4, 1, true> blender(*in.plugin);
            blender.setDstImg( blended.image.get() );
            blender.setFromImg( from.image.get() );
            blender.setToImg( to.image.get() );
            blender.setBlend(0.8f);
            blender.doMasking(true);
            if (clamp) {
                blender.setMaskImg(mask.image.get(), false, false, flag);
            } else {
                blender.setMaskImg(mask.image.get(), false);
            }
            blender.setRenderWindow(kSrcB);
            blender.process();
        }
        {
            OFX::PixelCopierMaskMix<float, 4, 1, true> copier(*in.plugin);
            copier.setDstImg( copied.image.get() );
            copier.setSrcImg( to.image.get() );
            copier.setOrigImg( from.image.get() );
            copier.setPremultMaskMix(false, 3, 0.8);
            copier.doMasking(true);
            if (clamp) {
                copier.setMaskImg(mask.image.get(), false, false, flag);
            } else {
                copier.setMaskImg(mask.image.get(), false);
            }
            copier.setRenderWindow(kSrcB, OfxPointD{1., 1.});
            copier.process();
        }
        {
            OFX::PixelCopierPremultMaskMix<float, 4, 1, float, 4, 1> copier(*in.plugin);
            copier.setDstImg( premultCopied.image.get() );
            copier.setSrcImg( to.image.get() );
            copier.setOrigImg( from.image.get() );
            copier.setPremultMaskMix(false, 3, 0.8);
            copier.doMasking(true);
            if (clamp) {
                copier.setMaskImg(mask.image.get(), false, false, flag);
            } else {
                copier.setMaskImg(mask.image.get(), false);
            }
            copier.setRenderWindow(kSrcB, OfxPointD{1., 1.});
            copier.process();
        }
        bool blenderSame = true, copierSame = true, premultSame = true;
        for (int y = kSrcB.y1; y < kSrcB.y2; ++y) {
            for (int x = kSrcB.x1; x < kSrcB.x2; ++x) {
                const size_t i = ( (size_t)(y - kSrcB.y1) * (kSrcB.x2 - kSrcB.x1) + (x - kSrcB.x1) ) * 4;
                float expected[4], expectedPremult[4];
                OFX::ofxsMaskMixPix<float, 4, 1, true>(&to.data[i], x, y, &from.data[i], true, mask.image.get(), 0.8f, false, expected, false,
                                                       flag);
                OFX::ofxsPremultMaskMixPix<float, 4, 1, true>(&to.data[i], false, 3, false, x, y, &from.data[i], true, mask.image.get(), 0.8f,
                                                              false, expectedPremult, false, flag);
                blenderSame = blenderSame && (SxNaN::firstBeyondUlps(&blended.data[i], expected, 4, SxNaN::kFewUlps) == 4);
                copierSame = copierSame && (SxNaN::firstBeyondUlps(&copied.data[i], expected, 4, SxNaN::kFewUlps) == 4);
                premultSame = premultSame && (SxNaN::firstBeyondUlps(&premultCopied.data[i], expectedPremult, 4, SxNaN::kFewUlps) == 4);
            }
        }
        const struct { const char* name; bool same; } results[] = {
            { "ImageBlenderMasked", blenderSame }, { "PixelCopierMaskMix", copierSame }, { "PixelCopierPremultMaskMix", premultSame },
        };
        for (const auto& r : results) {
            if ( SxCheck::fails(!r.same) ) {
                std::printf("FAIL %s, mask clamp %s: not the blend of ofxsMaskMixPix with the same flag\n", r.name,
                            !clamp ? "by default (eMaskClampNone)"
                            : (flag == OFX::MaskClampEnum::eMaskClampWeight) ? "eMaskClampWeight" : "eMaskClampMask");
            }
        }
    }
    std::printf("mask clamp: Transform3x3Plugin, ImageBlenderMasked, PixelCopierMaskMix and PixelCopierPremultMaskMix\n");
}

// the source RoI that getRegionsOfInterest sets
struct RoISetter
    : public OFX::RegionOfInterestSetter
{
    OfxRectD roi = { 0., 0., 0., 0. };

    void setRegionOfInterest(const OFX::Clip& clip,
                             const OfxRectD& r) OVERRIDE
    {
        if (clip.name() == kOfxImageEffectSimpleSourceClipName) {
            roi = r;
        }
    }
};

// the source RoD (kSrcB, canonical = pixel coordinates here)
OfxStatus
clipGetRegionOfDefinition(OfxImageClipHandle,
                          OfxTime,
                          OfxRectD* bounds)
{
    *bounds = { (double)kSrcB.x1, (double)kSrcB.y1, (double)kSrcB.x2, (double)kSrcB.y2 };

    return kOfxStatOK;
}

bool
contains(const OfxRectD& a,
         const OfxRectD& b)
{
    return (a.x1 <= b.x1) && (a.y1 <= b.y1) && (a.x2 >= b.x2) && (a.y2 >= b.y2);
}

// The channel selector of a masked plug-in (openfx-misc#271): with G unchecked, G is the source's under the
// output pixel (0 outside the source) and R, B and A the reference's, in the render's rows (maskMixRow), also with
// Mix 1 and no mask; and the RoD and the RoI contain the source then, also with Mix 1 and no mask, with and
// without Black Outside
void
testChannels(Instance& in)
{
    const double c = std::cos(0.3), s = std::sin(0.3);
    const Transform t = { "rotation, upscale, G unchecked", affine(0.6 * c, 0.6 * s, 10., -0.6 * s, 0.6 * c, 8.), false };
    const Render r = { OFX::eFilterCubic, false, true, false, false, true, false };
    TestImage<float> src(kSrcB, 4, eSamplesRandom);
    TestImage<float> mask(kSrcB, 1, eSamplesRandom, 777);
    const OFX::OfxsProcessChannels noG = { true, false, true, true };
    in.set(kOfxsParamProcessG, 0.);
    check<float>(in, t, r, src, mask, "random", NULL, &noG);
    // Mix 1 and no mask: only the unprocessed G needs the source under the output pixel
    const Render unmixed = { OFX::eFilterCubic, false, true, false, false, false, false };
    in.set(kParamMix, 1.);
    check<float>(in, t, unmixed, src, mask, "random, Mix 1, no mask", NULL, &noG);

    // a translation by 100, Mix 1, no mask: the output is far from the source
    in.set(kParamMix, 1.);
    in.mock.clips["Mask"]->i[kOfxImageClipPropConnected] = { 0 };
    in.plugin->inverse = affine(1., 0., -100., 0., 1., -100.);
    in.plugin->forward = affine(1., 0., 100., 0., 1., 100.);
    in.plugin->hasForward = true;
    const OfxRectD srcRoD = { (double)kSrcB.x1, (double)kSrcB.y1, (double)kSrcB.x2, (double)kSrcB.y2 };
    const OfxRectD outRoI = { 100., 100., 140., 130. };
    for (int k = 0; k < 4; ++k) {
        // with Black Outside off too, where the RoI is first moved to the nearest edge of the source
        const bool g = k & 1, blackOutside = k < 2;
        in.set(kOfxsParamProcessG, g);
        in.set(kParamFilterBlackOutside, blackOutside);
        OFX::RegionOfDefinitionArguments dargs;
        dargs.time = 0.;
        dargs.renderScale.x = dargs.renderScale.y = 1.;
#ifdef OFX_EXTENSIONS_NUKE
        dargs.view = 0;
#endif
        dargs.isThumbnailRender = false;
        OfxRectD rod = { 0., 0., 0., 0. };
        in.plugin->getRegionOfDefinition(dargs, rod);
        OFX::RegionsOfInterestArguments rargs;
        rargs.time = 0.;
        rargs.renderScale.x = rargs.renderScale.y = 1.;
        rargs.regionOfInterest = outRoI;
#ifdef OFX_EXTENSIONS_NUKE
        rargs.view = 0;
#endif
        rargs.isThumbnailRender = false;
        RoISetter setter;
        in.plugin->getRegionsOfInterest(rargs, setter);
        if ( SxCheck::fails(contains(rod, srcRoD) == g) ) {
            std::printf("FAIL channels, G %d, Black Outside %d: the RoD (%g %g %g %g) %s the source\n", (int)g, (int)blackOutside,
                        rod.x1, rod.y1, rod.x2, rod.y2, g ? "contains" : "does not contain");
        }
        if ( SxCheck::fails(contains(setter.roi, outRoI) == g) ) {
            std::printf("FAIL channels, G %d, Black Outside %d: the source RoI (%g %g %g %g) %s the output RoI\n", (int)g,
                        (int)blackOutside, setter.roi.x1, setter.roi.y1, setter.roi.x2, setter.roi.y2, g ? "contains" : "does not contain");
        }
    }
    in.set(kParamFilterBlackOutside, 1.);
    in.set(kParamMix, 0.6);
    in.mock.clips["Mask"]->i[kOfxImageClipPropConnected] = { 1 };
    in.plugin->hasForward = false;
    std::printf("channels: G unchecked, its render, RoD and RoI\n");
}

// The Mix clamp (setMixClamp; ofxsMixClamped is checked by functional_mask_fringe_premult_invert): Mix 2 and -1 render
// as the reference with Mix 1 and 0 with eMixClamp (the default), and unclamped with eMixClampNone, on a mask and
// without one; with eMixClampWeight, they render as Mix 1 and 0 without a mask, and on a mask m Mix 2 renders as the
// reference with Mix 1 on the mask clamp(2 m, 0, 1) (the reference host's masked Transform).
// isIdentity, the RoD and the RoI decide on the same clamped Mix: with a translation by 100 and no mask, a clamped Mix
// of 0 is an identity, whose RoD is the source's and whose RoI is the output's, and only a clamped Mix other than 1 adds
// the source to the RoD and the output to the RoI.
void
testMixClamp(Instance& in)
{
    const double c = std::cos(0.3), s = std::sin(0.3);
    const Transform t = { "rotation, upscale, Mix clamp", affine(0.6 * c, 0.6 * s, 10., -0.6 * s, 0.6 * c, 8.), false };
    TestImage<float> src(kSrcB, 4, eSamplesRandom);
    TestImage<float> mask(kSrcB, 1, eSamplesRandom, 777);
    const struct { OFX::MixClampEnum clamp; const char* name; float above, below; } clamps[] = {
        { OFX::MixClampEnum::eMixClamp, "eMixClamp", 1.f, 0.f }, // Mix 2 and -1 are clamped to 1 and 0
        { OFX::MixClampEnum::eMixClampWeight, "eMixClampWeight", 1.f, 0.f }, // without a mask; with one, see below
        { OFX::MixClampEnum::eMixClampNone, "eMixClampNone", 2.f, -1.f },
    };
    // eMixClampWeight on the mask m with Mix 2: the weight clamp(2 m, 0, 1), as a mask with Mix 1 (0 where there is no mask
    // pixel)
    TestImage<float> weights(kWin, 1, eSamplesZero);
    for (int y = kWin.y1; y < kWin.y2; ++y) {
        for (int x = kWin.x1; x < kWin.x2; ++x) {
            const float* m = (const float*)mask.image->getPixelAddress(x, y);
            weights.data[(size_t)(y - kWin.y1) * (kWin.x2 - kWin.x1) + (x - kWin.x1)] = (std::max)( 0.f, (std::min)(2.f * (m ? *m : 0.f), 1.f) );
        }
    }
    for (const auto& k : clamps) {
        in.plugin->setMixClamp(k.clamp);
        for (const bool masked : { true, false }) {
            for (const float mix : { 2.f, -1.f }) {
                Render r = { OFX::eFilterCubic, false, true, false, false, masked, false };
                r.mix = (mix > 1.f) ? k.above : k.below;
                in.set(kParamMix, mix);
                char name[64];
                std::snprintf(name, sizeof(name), "random, Mix %g, %s", (double)mix, k.name);
                const bool weight = masked && (mix > 1.f) && (k.clamp == OFX::MixClampEnum::eMixClampWeight);
                check<float>(in, t, r, src, mask, name, weight ? &weights : NULL);
            }
        }
    }

    // isIdentity, the RoD and the RoI: a translation by 100, no mask
    in.mock.clips["Mask"]->i[kOfxImageClipPropConnected] = { 0 };
    in.plugin->inverse = affine(1., 0., -100., 0., 1., -100.);
    in.plugin->forward = affine(1., 0., 100., 0., 1., 100.);
    in.plugin->hasForward = true;
    const OfxRectD srcRoD = { (double)kSrcB.x1, (double)kSrcB.y1, (double)kSrcB.x2, (double)kSrcB.y2 };
    const OfxRectD outRoI = { 100., 100., 140., 130. };
    const auto same = [](const OfxRectD& a, const OfxRectD& b) {
        return (a.x1 == b.x1) && (a.y1 == b.y1) && (a.x2 == b.x2) && (a.y2 == b.y2);
    };
    for (const auto& k : clamps) {
        in.plugin->setMixClamp(k.clamp);
        for (const float mix : { 2.f, -1.f }) {
            in.set(kParamMix, mix);
            const float clamped = (mix > 1.f) ? k.above : k.below;
            OFX::IsIdentityArguments iargs = OFX::IsIdentityArguments();
            iargs.time = 0.;
            iargs.renderScale.x = iargs.renderScale.y = 1.;
            iargs.renderWindow = { 100, 100, 140, 130 };
            iargs.fieldToRender = OFX::eFieldNone;
            OFX::Clip* identityClip = NULL;
            double identityTime = 0.;
#ifdef OFX_EXTENSIONS_NUKE
            int view = 0;
            std::string plane;
            const bool identity = static_cast<OFX::ImageEffect&>(*in.plugin).isIdentity(iargs, identityClip, identityTime, view, plane);
#else
            const bool identity = static_cast<OFX::ImageEffect&>(*in.plugin).isIdentity(iargs, identityClip, identityTime);
#endif
            OFX::RegionOfDefinitionArguments dargs;
            dargs.time = 0.;
            dargs.renderScale.x = dargs.renderScale.y = 1.;
#ifdef OFX_EXTENSIONS_NUKE
            dargs.view = 0;
#endif
            dargs.isThumbnailRender = false;
            OfxRectD rod = { 0., 0., 0., 0. };
            in.plugin->getRegionOfDefinition(dargs, rod);
            OFX::RegionsOfInterestArguments rargs;
            rargs.time = 0.;
            rargs.renderScale.x = rargs.renderScale.y = 1.;
            rargs.regionOfInterest = outRoI;
#ifdef OFX_EXTENSIONS_NUKE
            rargs.view = 0;
#endif
            rargs.isThumbnailRender = false;
            RoISetter setter;
            in.plugin->getRegionsOfInterest(rargs, setter);
            const struct { const char* what; bool ok; } results[] = {
                { "isIdentity is true only for a clamped Mix of 0", identity == (clamped == 0.f) },
                { "the RoD is the source's only for a clamped Mix of 0", same(rod, srcRoD) == (clamped == 0.f) },
                { "the RoD contains the source only for a clamped Mix other than 1", contains(rod, srcRoD) == (clamped != 1.f) },
                { "the RoI is the output's only for a clamped Mix of 0", same(setter.roi, outRoI) == (clamped == 0.f) },
                { "the RoI contains the output only for a clamped Mix other than 1", contains(setter.roi, outRoI) == (clamped != 1.f) },
            };
            for (const auto& res : results) {
                if ( SxCheck::fails(!res.ok) ) {
                    std::printf("FAIL Mix clamp %s, Mix %g: %s (isIdentity %d, RoD %g %g %g %g, RoI %g %g %g %g)\n", k.name, (double)mix,
                                res.what, (int)identity, rod.x1, rod.y1, rod.x2, rod.y2, setter.roi.x1, setter.roi.y1, setter.roi.x2,
                                setter.roi.y2);
                }
            }
        }
    }
    in.plugin->setMixClamp(OFX::MixClampEnum::eMixClamp);
    in.set(kParamMix, 0.6);
    in.mock.clips["Mask"]->i[kOfxImageClipPropConnected] = { 1 };
    in.plugin->hasForward = false;
    std::printf("Mix clamp: eMixClamp, eMixClampWeight and eMixClampNone, their render, isIdentity, RoD and RoI\n");
}

// A transform so large that the source's corners overflow (Skew and Scale have no hard range, as in the reference
// host): Skew X DBL_MAX, then a rotation by 45 degrees, gives a corner of the 40 x 30 source at +-inf; a
// perspective whose homogeneous coordinate overflows gives corners at +-inf and NaN; and diag(1e300, 1, 1e-300) gives
// finite corners whose image position (x / z) overflows. The RoD is then the infinite region, and the source RoI
// (the inverse transform) the bounded one that an infinite region gives, never NaN or inf.
void
testNonFiniteRegions(Instance& in)
{
    const double c = std::cos(OFXS_PI / 4), s = std::sin(OFXS_PI / 4);
    // the project, which bounds an infinite source RoI (restored at the end, so that the other tests don't depend on
    // the order)
    const std::map<std::string, std::vector<double> > savedProps = in.mock.props.d;
    in.mock.props.d[kOfxImageEffectPropProjectSize] = { 100., 100. };
    in.mock.props.d[kOfxImageEffectPropProjectOffset] = { 0., 0. };
    in.mock.props.d[kOfxImageEffectPropProjectExtent] = { 100., 100. };
    // a perspective whose homogeneous coordinate overflows: the corners are (0, 0, 1), (0, 30, -inf), (40, 30, NaN)
    // and (40, 0, inf), whose image positions (x / z) give the finite bounds of the first corner alone, so only the
    // check of the corners themselves sees them (a NaN corner after the first is dropped by the bounds)
    OFX::Matrix3x3 perspective = affine(1., 0., 0., 0., 1., 0.);
    perspective(2,0) = 1e307;
    perspective(2,1) = -1e307;
    OFX::Matrix3x3 tiny = affine(1e300, 0., 0., 0., 1., 0.);
    tiny(2,2) = 1e-300;
    const struct { const char* name; OFX::Matrix3x3 H; } transforms[] = {
        // the rotation times the skew [1 k; 0 1]: its coefficients are finite, the corner (0, 30) is not
        { "Skew DBL_MAX", affine(c, c * DBL_MAX - s, 0., s, s * DBL_MAX + c, 0.) },
        { "perspective, a NaN corner", perspective },
        // finite corners, but the corner (40, 0, 1) maps to (4e301, 0, 1e-300), whose x / z is inf
        { "finite corners, x / z overflows", tiny },
    };
    for (const auto& tr : transforms) {
        const OFX::Matrix3x3& huge = tr.H;
        in.plugin->inverse = huge;
        in.plugin->forward = huge;
        in.plugin->hasForward = true;
        OFX::RegionOfDefinitionArguments dargs;
        dargs.time = 0.;
        dargs.renderScale.x = dargs.renderScale.y = 1.;
#ifdef OFX_EXTENSIONS_NUKE
        dargs.view = 0;
#endif
        dargs.isThumbnailRender = false;
        OfxRectD rod = { 0., 0., 0., 0. };
        in.plugin->getRegionOfDefinition(dargs, rod);
        OFX::RegionsOfInterestArguments rargs;
        rargs.time = 0.;
        rargs.renderScale.x = rargs.renderScale.y = 1.;
        rargs.regionOfInterest = { 0., 0., 40., 30. };
#ifdef OFX_EXTENSIONS_NUKE
        rargs.view = 0;
#endif
        rargs.isThumbnailRender = false;
        RoISetter setter;
        in.plugin->getRegionsOfInterest(rargs, setter);
        const OfxRectD& roi = setter.roi;
        if ( SxCheck::fails(!( (rod.x1 == kOfxFlagInfiniteMin) && (rod.y1 == kOfxFlagInfiniteMin) && (rod.x2 == kOfxFlagInfiniteMax) &&
                               (rod.y2 == kOfxFlagInfiniteMax) )) ) {
            std::printf("FAIL non-finite corners, %s: the RoD (%g %g %g %g) is not the infinite region\n", tr.name, rod.x1, rod.y1,
                        rod.x2, rod.y2);
        }
        if ( SxCheck::fails(!(std::isfinite(roi.x1) && std::isfinite(roi.y1) && std::isfinite(roi.x2) && std::isfinite(roi.y2) && (roi.x1 <= roi.x2) &&
                              (roi.y1 <= roi.y2) && (roi.x1 > kOfxFlagInfiniteMin) && (roi.y1 > kOfxFlagInfiniteMin) && (roi.x2 < kOfxFlagInfiniteMax) &&
                              (roi.y2 < kOfxFlagInfiniteMax) )) ) {
            std::printf("FAIL non-finite corners, %s: the source RoI (%g %g %g %g) is not finite and bounded\n", tr.name, roi.x1,
                        roi.y1, roi.x2, roi.y2);
        }
    }
    in.plugin->hasForward = false;
    in.mock.props.d = savedProps;
    std::printf("non-finite corners: the RoD is infinite, the source RoI bounded\n");
}

// The name of Supersampling, Rows, Exact or Feline
const char*
downscaleName(OFX::FilterDownscaleEnum d)
{
    return (d == OFX::eFilterDownscaleSupersampling) ? "Supersampling" : (d == OFX::eFilterDownscaleRows) ? "Rows" :
           (d == OFX::eFilterDownscaleRowsCompat) ? "Rows (compat)" : (d == OFX::eFilterDownscaleFeline) ? "Feline" : "Exact";
}

// The render of Supersampling, Rows, Rows (compat), Exact or Feline, with Black Outside on or off
Render
edgeRender(OFX::FilterDownscaleEnum d,
           OFX::FilterEnum filter,
           bool blackOutside)
{
    Render r = { filter, false, blackOutside, (d == OFX::eFilterDownscaleExact) || (d == OFX::eFilterDownscaleFeline),
                 d == OFX::eFilterDownscaleFeline, false, false };
    r.rows = (d == OFX::eFilterDownscaleRows);
    r.rowsCompat = (d == OFX::eFilterDownscaleRowsCompat);

    return r;
}

// Box in every mode but None at the output pixel (x, y) of the inverse transform H under a perspective: the render's own
// helper (ofxsFilterInterpolate2DBoxCorners), so that these references follow the render's footprint; the projected
// corners are checked independently by transform3x3_roi's tiles (testBoxFoldedPerspective) and RoI cover check.
bool
boxCorners(const OFX::Matrix3x3& H,
           int x,
           int y,
           double fx,
           double fy,
           const double J[4],
           const OFX::Image* src,
           bool blackOutside,
           float* out)
{
    return OFX::ofxsFilterInterpolate2DBoxCorners<float, 4>(H, x, y, fx, fy, J, src, blackOutside, out);
}

// Supersampling, Exact or Feline before their antialiased edge, at the output pixel (x, y): the derivatives zeroed outside the source
// (ofxsFilterTransformPixel with Black Outside), so the plain filter there, and no output box
void
withoutEdge(const Render& r,
            const OFX::Matrix3x3& H,
            int x,
            int y,
            const OFX::Image* src,
            float* out)
{
    double fx, fy, J[4];
    if ( !OFX::ofxsFilterTransformPixel(H, x, y, src->getBounds(), r.blackOutside, &fx, &fy, J) ) {
        std::fill(out, out + 4, 0.f);

        return;
    }
    if ( (r.filter == OFX::eFilterBox) && boxCorners(H, x, y, fx, fy, J, src, r.blackOutside, out) ) {
        return;
    }
    if (r.filter == OFX::eFilterImpulse) {
        // the nearest pixel at every scale (transform3x3Interpolate)
        OFX::ofxsFilterInterpolate2D<float, 4, OFX::eFilterImpulse, false>(fx, fy, src, r.blackOutside, out);
    } else if (!r.prefilter) {
        const bool known = OFX::ofxsFilterDispatch<OFX::eFilterSetSinc>(r.filter, false, [&](auto f, auto c) {
            OFX::ofxsFilterInterpolate2DSuper<float, 4, decltype(f)::value, decltype(c)::value>(fx, fy, J[0], J[1], J[2], J[3], src, r.blackOutside,
                                                                                               out);
        });
        if (!known) {
            SxCheck::fails(true); // (a failure that no check counts: counted as one)
            std::printf("FAIL filter %d: not dispatched\n", (int)r.filter);
        }
    } else if (r.feline) {
        OFX::ofxsFilterInterpolate2DFelineOf<float, 4>(r.filter, false, fx, fy, J[0], J[1], J[2], J[3], src, r.blackOutside, out);
    } else {
        OFX::ofxsFilterInterpolate2DPrefilterOf<float, 4>(r.filter, false, fx, fy, J[0], J[1], J[2], J[3], src, r.blackOutside, out);
    }
}

// The plug-in's RoD (getRegionOfDefinition) for the inverse transform H, the filter and the Downscale Filtering d, with
// Black Outside
OfxRectD
pluginRoD(Instance& in,
          const OFX::Matrix3x3& H,
          OFX::FilterEnum filter,
          OFX::FilterDownscaleEnum d)
{
    in.plugin->inverse = H;
    in.plugin->hasForward = H.inverse(&in.plugin->forward);
    in.set(kParamFilterType, filter);
    in.set(kParamFilterBlackOutside, 1.);
    in.set(kParamFilterDownscale, d);
    OFX::RegionOfDefinitionArguments dargs;
    dargs.time = 0.;
    dargs.renderScale.x = dargs.renderScale.y = 1.;
#ifdef OFX_EXTENSIONS_NUKE
    dargs.view = 0;
#endif
    dargs.isThumbnailRender = false;
    OfxRectD rod = { 0., 0., 0., 0. };
    in.plugin->getRegionOfDefinition(dargs, rod);
    in.plugin->hasForward = false;

    return rod;
}

// Rows, Supersampling, Exact and Feline with Black Outside: every output pixel that is not 0 is in the RoD
// (getRegionOfDefinition), with and without the exact RoD margins (setExactRoDMargins), for pictures scaled down (where
// their filters reach further than the plain filter's support, which bounds the RoD where nothing is scaled down), a
// rotation and a perspective, and for Rows a rotation and a skew at scale 1, with the filters of the largest radii: where the
// image is scaled down, they are black beyond the reach of their filters (ofxsFilterEdgeCovers), which the RoD grows by
// (Rows' at every scale: it keeps its own filter beyond the edge). Their reference is the per-pixel kernel (their
// scale-only renders take the two passes). With the exact margins, a perspective whose source has a corner behind the
// camera (no box: the plain filter outside the source, but Rows' own); and where nothing is scaled down, but for Rows,
// the RoD of None (no growth).
void
testRowsRoD(Instance& in,
            OFX::FilterDownscaleEnum d)
{
    const char* name = downscaleName(d);
    const double c = std::cos(0.3), s = std::sin(0.3);
    OFX::Matrix3x3 perspectiveH = affine(2.5, 0.4, 2., -0.3, 2.5, 1.);
    perspectiveH(2,0) = 0.004;
    perspectiveH(2,1) = 0.002;
    std::vector<Transform> transforms = {
        // Lanczos6 reaches 2.4 output pixels beyond the source, 1 pixel beyond the default margin
        { "scale 1 / 1.25", affine(1.25, 0., 0., 0., 1.25, 0.), false },
        { "scale 1 / 2.3", affine(2.3, 0., 3., 0., 2.3, -2.), false },
        { "scale 1 / 3.5, 1 / 1.5", affine(3.5, 0., -4., 0., 1.5, 1.), false },
        { "rotation, downscale", affine(2.3 * c, -2.3 * s, 4., 2.3 * s, 2.3 * c, -3.), false },
        { "perspective, downscale", perspectiveH, false },
    };
    if (d == OFX::eFilterDownscaleRows) {
        // Rows grows its RoD by its reach at every scale (the others, where nothing is scaled down, keep the plain
        // filter's support, which only the exact margins hold: below)
        transforms.push_back( { "rotation, scale 1", affine(c, -s, 4., s, c, -3.), false } );
        transforms.push_back( { "skew, scale 1", affine(0.95, 0., 2., 0.3, 0.95, 1.), false } ); // row norms 0.95, 0.996
    }
    // the source rows above 20 behind the camera; scaled down by 3 at the output row 0, up beyond the row 13
    OFX::Matrix3x3 horizonH = affine(3., 0., -10., 0., 3., 0.);
    horizonH(2,1) = 0.15;
    const Transform horizon = { "horizon", horizonH, false };
    TestImage<float> src(kSrcB, 4, eSamplesRandom);
    TestImage<float> mask(kSrcB, 1, eSamplesRandom, 777);
    const OFX::FilterEnum filters[] = { OFX::eFilterCubic, OFX::eFilterMitchell, OFX::eFilterLanczos6 };
    const int n = (int)transforms.size();
    for (int k = 0; k < 2 * n * 3 + 3; ++k) {
        // with and without the exact RoD margins (setExactRoDMargins); the horizon with them, for Exact and Feline
        const Transform& t = (k < 2 * n * 3) ? transforms[(k / 3) % n] : horizon;
        const OFX::FilterEnum filter = filters[k % 3];
        const bool exact = k >= n * 3;
        in.plugin->setExactRoDMargins(exact);
        const Render r = edgeRender(d, filter, true);
        std::vector<float> ref;
        reference<float>(src.image.get(), mask.image.get(), t.H, kWin, r, &ref);
        const OfxRectD rod = pluginRoD(in, t.H, filter, d);
        int outside = 0;
        for (int y = kWin.y1; y < kWin.y2; ++y) {
            for (int x = kWin.x1; x < kWin.x2; ++x) {
                const float* p = &ref[( (size_t)(y - kWin.y1) * (kWin.x2 - kWin.x1) + (x - kWin.x1) ) * 4];
                const bool nonzero = (p[0] != 0.f) || (p[1] != 0.f) || (p[2] != 0.f) || (p[3] != 0.f);
                // the RoD enclosed in pixels, as the host renders it
                outside += nonzero && !( (std::floor(rod.x1) <= x) && (x + 1 <= std::ceil(rod.x2)) && (std::floor(rod.y1) <= y) &&
                                         (y + 1 <= std::ceil(rod.y2)) );
            }
        }
        if ( SxCheck::fails(outside) ) {
            std::printf("FAIL %s RoD, %s, filter %d, exact margins %d: %d pixels that are not 0 are outside the RoD (%g %g %g %g)\n",
                        name, t.name, (int)filter, (int)exact, outside, rod.x1, rod.y1, rod.x2, rod.y2);
        }
    }
    if (d != OFX::eFilterDownscaleRows) {
        // where nothing is scaled down (a rotation at scale 1, whose widths are 1 within a few ulps, and an upscale), the
        // edge doesn't grow the RoD: that of None (Rows grows by its reach at every scale)
        // A rotation at scale 1 whose width rounds above 1 (kOfxsFilterScalesDownTolerance): all the entries of the
        // matrix multiplied by 3, the same projective transform (the render divides by the rounded H(2,2)). Found at
        // run time: which angles round up depends on the target's fused multiply-adds.
        OFX::Matrix3x3 rounded = affine(1., 0., 0., 0., 1., 0.);
        bool found = false;
        for (int k = 1; (k < 900) && !found; ++k) {
            const double a = k * 0.1 * OFXS_PI / 180., ca = std::cos(a), sa = std::sin(a);
            OFX::Matrix3x3 m = affine(ca, -sa, 20. - ca * 20.3 + sa * 15.6, sa, ca, 15. - sa * 20.3 - ca * 15.6);
            for (int i = 0; i < 3; ++i) {
                for (int j = 0; j < 3; ++j) {
                    m(i,j) *= 3.;
                }
            }
            OfxRectD region = { 0., 0., 0., 0. };
            const OfxPointD support = { 3., 3. };
            if ( !OFX::ofxsFilterOutputRect(m, kSrcB, support, &region) ) {
                continue;
            }
            const OfxPointD w = OFX::ofxsFilterPrefilterWidthsBound(m, region);
            const double wmax = (std::max)(w.x, w.y);
            if ( (wmax > 1.) && (wmax < 1. + 1e-12) ) {
                rounded = m;
                found = true;
            }
        }
        if ( SxCheck::fails(!found) ) {
            std::printf("FAIL %s RoD: no rotation at scale 1 whose width rounds above 1\n", name);
        }
        const Transform flat[] = {
            { "rotation, scale 1", affine(c, -s, 4., s, c, -3.), false },
            { "rotation, scale 1, rounded above 1", rounded, false },
            { "upscale", affine(0.6, 0., 3., 0., 0.7, -2.), false },
        };
        for (const Transform& t : flat) {
            for (OFX::FilterEnum filter : { OFX::eFilterMitchell, OFX::eFilterLanczos6 }) {
                for (int exact = 0; exact < 2; ++exact) {
                    in.plugin->setExactRoDMargins(exact != 0);
                    const OfxRectD a = pluginRoD(in, t.H, filter, d);
                    const OfxRectD b = pluginRoD(in, t.H, filter, OFX::eFilterDownscaleNone);
                    if ( SxCheck::fails((a.x1 != b.x1) || (a.y1 != b.y1) || (a.x2 != b.x2) || (a.y2 != b.y2)) ) {
                        std::printf("FAIL %s RoD, %s, filter %d, exact margins %d: (%g %g %g %g), not None's (%g %g %g %g)\n", name, t.name,
                                    (int)filter, exact, a.x1, a.y1, a.x2, a.y2, b.x1, b.y1, b.x2, b.y2);
                    }
                }
            }
        }
    }
    in.plugin->setExactRoDMargins(false);
    in.set(kParamFilterDownscale, OFX::eFilterDownscaleSupersampling);
    std::printf("%s RoD: scales down, a rotation, a perspective and a horizon%s, with Black Outside, with and without the exact "
                "margins%s\n", name, (d == OFX::eFilterDownscaleRows) ? ", a rotation and a skew at scale 1" : "",
                (d != OFX::eFilterDownscaleRows) ? "; where nothing is scaled down, as None's" : "");
}

// Supersampling, Exact, Feline and Rows with Black Outside in fielded renders (the lower field: the source and the output in
// field lines, the source 40 x 15 lines of the 40 x 30 RoD): where the frame's transform is not scaled down (rotations
// at scale 1, a rotated upscale), the edge doesn't grow (setupAndProcess, OfxsFilterEdge::grows), although in field
// lines a rotation at scale 1 scales an axis down by up to 2, so that:
// - with the exact margins every pixel that is not 0 is in the RoD, as in the frame (Exact and Feline would reach
//   beyond it if the edge grew there; Supersampling's reach, half a pixel or the support, stays within it);
// - outside the source, the pixels that the edge doesn't cover without growing (ofxsFilterEdgeCovers with grows false,
//   on the field's transform) keep the plain filter: they are None's render (within 1e-6), which Supersampling's
//   edge would change if it grew (not Rows, which keeps its own filter there: only the RoD is checked).
// At 1/2 the edge grows: the RoD contains it, and with one of the filters at least, it reaches beyond the RoD of None,
// the plain filter's (the support). Box, Cubic and Lanczos6, on a constant source.
void
testEdgeFields(Instance& in,
               OFX::FilterDownscaleEnum d)
{
    const char* name = downscaleName(d);
    const OfxRectI fieldB = { kSrcB.x1, kSrcB.y1 / 2, kSrcB.x2, kSrcB.y2 / 2 };
    TestImage<float> src(fieldB, 4, eSamplesZero);
    std::fill(src.data.begin(), src.data.end(), 1.f);
    src.props.s[kOfxImagePropField] = { kOfxImageFieldLower };
    src.image.reset( new OFX::Image( src.props.handle() ) );
    TestImage<float> mask(fieldB, 1, eSamplesZero);
    // the inverse transform that maps the output point (20.3, 15.6) to the source point (20, 15): a rotation by deg
    // degrees at the scale 1 / k
    const auto rotation = [](double deg, double k) {
        const double a = deg * OFXS_PI / 180., ca = k * std::cos(a), sa = k * std::sin(a);

        return affine(ca, -sa, 20. - ca * 20.3 + sa * 15.6, sa, ca, 15. - sa * 20.3 - ca * 15.6);
    };
    const struct
    {
        const char* name;
        OFX::Matrix3x3 H;
        bool grows; // the frame's transform scales down
    } cases[] = {
        { "rotation 15 degrees, scale 1", rotation(15., 1.), false },
        { "rotation 30 degrees, scale 1", rotation(30., 1.), false },
        { "rotation 45 degrees, scale 1", rotation(45., 1.), false },
        { "rotation 60 degrees, scale 1", rotation(60., 1.), false },
        { "rotation 75 degrees, scale 1", rotation(75., 1.), false },
        { "rotation 90 degrees, scale 1", rotation(90., 1.), false },
        { "rotation 60 degrees, upscale", rotation(60., 0.8), false },
        { "rotation 30 degrees, 1/2", rotation(30., 2.), true },
    };
    in.plugin->setExactRoDMargins(true);
    long beyond = 0, grown = 0;
    long plainCompared = 0, plainNonzero = 0, plainDiffer = 0; // the pixels beyond the edge that doesn't grow
    for (const auto& k : cases) {
        for (OFX::FilterEnum filter : { OFX::eFilterBox, OFX::eFilterCubic, OFX::eFilterLanczos6 }) {
            const OfxRectD rod = pluginRoD(in, k.H, filter, d);
            const OfxRectD plain = pluginRoD(in, k.H, filter, OFX::eFilterDownscaleNone);
            const OfxRectI win = { (int)std::floor(rod.x1) - 8, (int)std::floor(rod.y1 / 2.) - 4, (int)std::ceil(rod.x2) + 8,
                                   (int)std::ceil(rod.y2 / 2.) + 4 };
            TestImage<float> dst(win, 4, eSamplesZero);
            dst.props.s[kOfxImagePropField] = { kOfxImageFieldLower };
            dst.image.reset( new OFX::Image( dst.props.handle() ) );
            renderPlugin<float>(in, k.H, edgeRender(d, filter, true), src, mask, dst, win, true);
            gImages.clear();
            if ( !k.grows && (d != OFX::eFilterDownscaleRows) ) {
                // the plain filter beyond the edge that doesn't grow: None's render there (Rows keeps its own)
                TestImage<float> none(win, 4, eSamplesZero);
                none.props.s[kOfxImagePropField] = { kOfxImageFieldLower };
                none.image.reset( new OFX::Image( none.props.handle() ) );
                Render rn = edgeRender(OFX::eFilterDownscaleSupersampling, filter, true);
                rn.none = true;
                renderPlugin<float>(in, k.H, rn, src, mask, none, win, true);
                gImages.clear();
                const OFX::Matrix3x3 Hf = in.plugin->getRenderInverseTransforms(0., 0, OfxPointD{1., 1.}, true, 1., 1.).invtransform[0];
                const OfxRectI srcRoD = src.image->getRegionOfDefinition();
                OFX::OfxsFilterEdge rule;
                if ( OFX::ofxsFilterEdgeBox(Hf, srcRoD, filter, d, false, &rule) ) {
                    static constexpr OfxRectI anywhere = {INT_MIN, INT_MIN, INT_MAX, INT_MAX};
                    for (int y = win.y1; y < win.y2; ++y) {
                        for (int x = win.x1; x < win.x2; ++x) {
                            double fx, fy, J[4];
                            if ( !OFX::ofxsFilterTransformPixel(Hf, x, y, anywhere, false, &fx, &fy, J) ||
                                 ( (srcRoD.x1 <= fx + 0.5) && (fx - 0.5 < srcRoD.x2) && (srcRoD.y1 <= fy + 0.5) && (fy - 0.5 < srcRoD.y2) ) ||
                                 OFX::ofxsFilterEdgeCovers(rule, x, y, fx, fy, J) ) {
                                continue;
                            }
                            const size_t i = ( (size_t)(y - win.y1) * (win.x2 - win.x1) + (x - win.x1) ) * 4;
                            bool same = true;
                            for (int c = 0; c < 4; ++c) {
                                same = same && (std::abs(dst.data[i + c] - none.data[i + c]) <= 1e-6f);
                            }
                            ++plainCompared;
                            plainNonzero += (none.data[i + 3] != 0.f);
                            plainDiffer += !same;
                        }
                    }
                }
            }
            // the field line y is the canonical rows [2 y, 2 y + 2): whether the pixel is in r enclosed in pixels
            const auto within = [](const OfxRectD& r, int x, int y) {
                return (std::floor(r.x1) <= x) && (x + 1 <= std::ceil(r.x2)) && (std::floor(r.y1) <= 2 * y) && (2 * y + 2 <= std::ceil(r.y2));
            };
            long outside = 0, outsidePlain = 0;
            for (int y = win.y1; y < win.y2; ++y) {
                for (int x = win.x1; x < win.x2; ++x) {
                    const float* p = &dst.data[( (size_t)(y - win.y1) * (win.x2 - win.x1) + (x - win.x1) ) * 4];
                    const bool nonzero = (p[0] != 0.f) || (p[1] != 0.f) || (p[2] != 0.f) || (p[3] != 0.f);
                    outside += nonzero && !within(rod, x, y);
                    outsidePlain += nonzero && !within(plain, x, y);
                }
            }
            beyond += outside;
            if ( SxCheck::fails(outside) ) {
                std::printf("FAIL %s fields, %s, filter %d: %ld pixels that are not 0 are outside the RoD (%g %g %g %g)\n", name,
                            k.name, (int)filter, outside, rod.x1, rod.y1, rod.x2, rod.y2);
            }
            if (k.grows) {
                grown += outsidePlain;
            }
        }
    }
    if ( SxCheck::fails((d != OFX::eFilterDownscaleRows) && (plainDiffer || !plainNonzero)) ) {
        std::printf("FAIL %s fields: beyond the edge that doesn't grow, %ld of %ld pixels (%ld not 0) are not the plain filter's\n",
                    name, plainDiffer, plainCompared, plainNonzero);
    }
    // the grown edge, over the three filters (Supersampling's reach is short: with Cubic and Lanczos6 it stays within
    // None's RoD)
    if ( SxCheck::fails(!grown) ) {
        std::printf("FAIL %s fields, 1/2: the edge doesn't grow (no pixel that is not 0 beyond None's RoD)\n", name);
    }
    in.plugin->setExactRoDMargins(false);
    in.set(kParamFilterDownscale, OFX::eFilterDownscaleSupersampling);
    if (d == OFX::eFilterDownscaleRows) {
        // (Rows keeps its own filter beyond the edge: no plain filter there)
        std::printf("%s fields: the lower field of rotations at scale 1, upscaled and at 1/2 within the RoD (%ld pixels beyond); "
                    "at 1/2, %ld pixels beyond the plain filter's RoD\n", name, beyond, grown);
    } else {
        std::printf("%s fields: the lower field of rotations at scale 1, upscaled and at 1/2 within the RoD (%ld pixels beyond); "
                    "beyond the edge that doesn't grow, %ld pixels (%ld not 0) the plain filter's; at 1/2, %ld pixels beyond the plain "
                    "filter's RoD\n", name, beyond, plainCompared, plainNonzero, grown);
    }
}

// Rows, Exact and Feline (whose widened filters reach the image from outside it with Black Outside) render a tile from
// the source RoI that the plug-in asks for (getRegionsOfInterest) as from the whole source: the per-pixel
// interpolation of each 5 x 5 tile of the window, from a source image whose bounds are only that RoI (enclosed in
// pixels, within the source), equals that of the whole source, bit for bit (Box within kBoxTile). Magnified and
// minified rotations and a skew, with Impulse (which reads the nearest pixel on the row's line, up to half a source
// pixel from the sample's), Box, Cubic and Lanczos6, 40 random magnified rotations with Impulse, and a perspective
// with Box (whose footprints, linearized at the pixel's centre, would reach beyond the image of the tile there: Box
// integrates the bounding box of the pixel's projected corners instead, ofxsFilterPixelCornersBox), with and without
// Black Outside; for Rows (compat), also rotations whose rows run along y, with Bilinear and Cubic.
// Box's tiles may differ from the whole render at rounding level: where a footprint ends on the edge of the tile's RoI,
// the source pixel beyond it enters the integral with a weight of about 1e-16, summed in another order
constexpr double kBoxTile = 1e-6;

void
testRowsTiles(Instance& in,
              OFX::FilterDownscaleEnum d)
{
    const char* name = downscaleName(d);
    const double c = std::cos(0.3), s = std::sin(0.3);
    const Transform transforms[] = {
        { "rotation, upscale", affine(0.6 * c, 0.6 * s, 10., -0.6 * s, 0.6 * c, 8.), false },
        { "rotation 45, upscale", affine(0.5, 0.5, 6., -0.5, 0.5, 18.), false },
        { "rotation, downscale", affine(2.3 * c, -2.3 * s, 4., 2.3 * s, 2.3 * c, -3.), false },
        { "skew", affine(0.8, 0.7, 3., 0.1, 0.9, 2.), false },
    };
    // a perspective, with Box only: the footprint of the output pixel (14, 15), linearized at its centre, would reach the
    // source row 3, 0.02 source pixel beyond the image of the tile (10, 15)-(15, 20)
    OFX::Matrix3x3 perspective = affine(-1.109258494366151, -3.5599541366146297, 106.02898080329619, 2.4393812611705425,
                                        -1.6188159794663679, -9.4220165226117398);
    perspective(2,0) = 0.0088473081588745124;
    perspective(2,1) = -0.0086346006393432616;
    perspective(2,2) = 0.95961783089995545;
    // and magnified rotations by random angles and offsets, with Impulse only: the line's shift crosses a tile's
    // RoI only where the footprint ends less than half a pixel beyond the outer samples
    std::vector<Transform> all(transforms, transforms + sizeof(transforms) / sizeof(transforms[0]));
    unsigned h = 2024u;
    const auto rnd = [&h]() { h = h * 1664525u + 1013904223u; return (h >> 8) / 16777216.; };
    for (int k = 0; k < 40; ++k) {
        const double a = 2. * OFXS_PI * rnd(), sc = 0.05 + 0.3 * rnd();
        all.push_back( { "random magnified rotation, Impulse", affine(sc * std::cos(a), sc * std::sin(a), 30. * rnd(), -sc * std::sin(a), sc * std::cos(a),
                                                                  20. * rnd() + 5.), false } );
    }
    const size_t perspectiveIndex = all.size();
    all.push_back( { "perspective, Box", perspective, false } );
    // Rows (compat), with Bilinear and Cubic only: rotations by 50 to 80 degrees, whose rows run along y. The samples
    // of weight 0 across the row, which a filter of radius 1 reads up to (RZ + 0.5) / n pixels beyond the line
    // (ofxsFilterRowsZeroReachPixels, about 2 pixels at n = 64), reach beyond the RoI of the filter's own reach
    // (ofxsFilterRowsReach, about 1 pixel) there, which the slack of the tile's RoI covers on the other transforms
    const size_t rowsAlongYIndex = all.size();
    if (d == OFX::eFilterDownscaleRowsCompat) {
        for (const double deg : { 50., 60., 70., 80. }) {
            const double ca = std::cos(deg * OFXS_PI / 180.), sa = std::sin(deg * OFXS_PI / 180.);
            all.push_back( { "rotation, the rows along y", affine(ca, -sa, 30.3, sa, ca, -5.2), false } );
            all.push_back( { "rotation, the rows along y, upscale", affine(0.6 * ca, -0.6 * sa, 25.3, 0.6 * sa, 0.6 * ca, 2.1), false } );
        }
    }
    TestImage<float> src(kSrcB, 4, eSamplesRandom);
    // Rows (compat) reads the samples of weight 0 too, where an infinity makes the pixel NaN (ofxsFilterRowsZeroTapsPixel):
    // its tiles are rendered from a whole source whose R is +inf at every pixel outside the tile's RoI, so that a RoI
    // short of any sample that the render reads gives NaN in the whole source's render and not in the tile's (not with
    // Box, which reads beyond its RoI at weights of about 1e-16, kBoxTile)
    TestImage<float> outside(kSrcB, 4, eSamplesZero);
    int tiles = 0;
    for (size_t ti = 0; ti < all.size(); ++ti) {
        const Transform& t = all[ti];
        for (OFX::FilterEnum filter : { OFX::eFilterImpulse, OFX::eFilterBox, OFX::eFilterBilinear, OFX::eFilterCubic, OFX::eFilterLanczos6 }) {
            if ( (ti >= rowsAlongYIndex) ? ( (filter != OFX::eFilterBilinear) && (filter != OFX::eFilterCubic) ) :
                 (ti == perspectiveIndex) ? (filter != OFX::eFilterBox) :
                 (ti >= sizeof(transforms) / sizeof(transforms[0])) ? (filter != OFX::eFilterImpulse) :
                 (filter == OFX::eFilterBilinear) ) {
                continue;
            }
            for (int blackOutside = 0; blackOutside < 2; ++blackOutside) {
                const Render r = edgeRender(d, filter, blackOutside != 0);
                in.plugin->inverse = t.H;
                in.set(kParamFilterType, filter);
                in.set(kParamFilterBlackOutside, blackOutside);
                in.set(kParamFilterDownscale, d);
                for (int ty = kWin.y1; ty < kWin.y2; ty += 5) {
                    for (int tx = kWin.x1; tx < kWin.x2; tx += 5) {
                        const OfxRectI tile = { tx, ty, (std::min)(tx + 5, kWin.x2), (std::min)(ty + 5, kWin.y2) };
                        OFX::RegionsOfInterestArguments rargs;
                        rargs.time = 0.;
                        rargs.renderScale.x = rargs.renderScale.y = 1.;
                        rargs.regionOfInterest = { (double)tile.x1, (double)tile.y1, (double)tile.x2, (double)tile.y2 };
#ifdef OFX_EXTENSIONS_NUKE
                        rargs.view = 0;
#endif
                        rargs.isThumbnailRender = false;
                        RoISetter setter;
                        in.plugin->getRegionsOfInterest(rargs, setter);
                        // the RoI enclosed in pixels, within the source (a host gives no more)
                        const OfxRectI b = { (std::max)( kSrcB.x1, (int)std::floor(setter.roi.x1) ), (std::max)( kSrcB.y1, (int)std::floor(setter.roi.y1) ),
                                             (std::min)( kSrcB.x2, (int)std::ceil(setter.roi.x2) ), (std::min)( kSrcB.y2, (int)std::ceil(setter.roi.y2) ) };
                        if ( (b.x1 >= b.x2) || (b.y1 >= b.y2) ) {
                            continue;
                        }
                        TestImage<float> crop(b, 4, eSamplesZero);
                        for (int y = b.y1; y < b.y2; ++y) {
                            for (int x = b.x1; x < b.x2; ++x) {
                                std::memcpy(&crop.data[( (size_t)(y - b.y1) * (b.x2 - b.x1) + (x - b.x1) ) * 4],
                                            src.image->getPixelAddress(x, y), 4 * sizeof(float));
                            }
                        }
                        // its RoD is the whole source's
                        crop.props.i[kOfxImagePropRegionOfDefinition] = { kSrcB.x1, kSrcB.y1, kSrcB.x2, kSrcB.y2 };
                        crop.image.reset( new OFX::Image( crop.props.handle() ) );
                        std::vector<float> whole, part;
                        const bool infOutside = (d == OFX::eFilterDownscaleRowsCompat) && (filter != OFX::eFilterBox);
                        if (infOutside) {
                            std::copy( src.data.begin(), src.data.end(), outside.data.begin() );
                            for (int y = kSrcB.y1; y < kSrcB.y2; ++y) {
                                for (int x = kSrcB.x1; x < kSrcB.x2; ++x) {
                                    if ( (x < b.x1) || (x >= b.x2) || (y < b.y1) || (y >= b.y2) ) {
                                        outside.data[( (size_t)(y - kSrcB.y1) * (kSrcB.x2 - kSrcB.x1) + (x - kSrcB.x1) ) * 4] = INFINITY;
                                    }
                                }
                            }
                        }
                        reference<float>( (infOutside ? outside : src).image.get(), NULL, t.H, tile, r, &whole );
                        reference<float>(crop.image.get(), NULL, t.H, tile, r, &part);
                        ++tiles;
                        double diff = 0.;
                        for (size_t i = 0; i < whole.size(); ++i) {
                            diff = (std::max)( diff, (double)std::abs(whole[i] - part[i]) );
                        }
                        const bool same = (filter == OFX::eFilterBox) ?
                                          (diff <= kBoxTile) :
                                          ( std::memcmp( &whole[0], &part[0], whole.size() * sizeof(float) ) == 0 );
                        if ( SxCheck::fails(!same) ) {
                            std::printf("FAIL %s tiles, %s, filter %d, Black Outside %d, tile (%d, %d): the tile differs from its render "
                                        "from the whole source (by %g)\n", name, t.name, (int)filter, blackOutside, tx, ty, diff);
                        }
                    }
                }
            }
        }
    }
    in.set(kParamFilterType, OFX::eFilterCubic);
    in.set(kParamFilterBlackOutside, 1.);
    in.set(kParamFilterDownscale, OFX::eFilterDownscaleSupersampling);
    std::printf("%s tiles: %d tiles from their source RoI\n", name, tiles);
}

// Exact and Feline with Black Outside antialias the image's edges, as Rows does (transform3x3InterpolateRow,
// OfxsFilterPrefilterSeparable and OfxsFilterFelineLazy): the output pixels outside the source get the widened filter
// too, where the image is scaled down up to the filter's reach, and the others are black there (ofxsFilterEdgeCovers).
// - Coverage: on a source of 1, scaled down with its edges at fractions of an output pixel, axis-aligned (in two
//   passes), turned by 90 degrees, rotated, and in perspective, the output sums to the area of the image (its corners
//   mapped to the output, by the shoelace formula; the sum of a row across two edges, to its length), within
//   kEdgeArea; without the edge rule, the outer half of each edge was lost (the plain filter there reads black: up to
//   7 % on these small images, some 7 output pixels wide).
// - Nothing is cut: where the image is scaled down, every pixel is that of the source padded with black, where no edge
//   rule applies near the image (within kEdgeSame); where it is not, the pixels that overlap the image of the source
//   (by the separating axes, imageMeetsPixel, by more than 1e-6) are. Prints the largest difference from the padded
//   source's render where scaled down (the part of the fade that is cut: 0).
// - As Rows: on the rotated and perspective cases, the kernel filters' output sums to that of Rows within kEdgeArea,
//   and its mean difference from it outside the source is at most kEdgeRows (Rows shares the edge rule, so this
//   compares the filters: Rows filters along the output rows).
// - The same pixels as before inside the source (the derivatives were kept there), bit for bit, on a random source:
//   the kernel filters, and Box on these transforms (a strong perspective changes Box's pixels within half a source
//   pixel outside the edge, which the box cuts).
// - The same render as before, bit for bit, where nothing is scaled down (a rotation at scale 1, a rotated upscale,
//   an upscale in two passes), where a corner of the source is behind the camera (no edge box), without Black Outside,
//   and with Impulse (the filter of draft renders), which has no edge. Not Box where nothing is scaled down: its supersampling
//   (ofxsFilterInterpolate2DSuper) integrates the pixel's footprint at every scale, so its edge is antialiased there
//   too.
// - The plug-in's render is the per-pixel kernel's, within kLazyUlps (two passes, Feline's lazy render) or
//   SxNaN::kFewUlps (the other paths).
// Not vacuous: pixels outside the source change.
constexpr double kEdgeArea = 0.01; // relative, of the image's area or of a row's length
constexpr double kEdgeRows = 0.01; // the mean difference from Rows outside the source, on the rotated edges
constexpr double kEdgeSame = 1e-6; // the largest difference from the render of the padded source, where the pixel overlaps the image

// The area of the image of the source kSrcB by the inverse of H, in output pixels (the shoelace formula on its mapped
// corners: H maps lines to lines), or 0 if H can't be inverted or a corner is behind the camera
double
imageArea(const OFX::Matrix3x3& H)
{
    OFX::Matrix3x3 F;
    if ( !H.inverse(&F) ) {
        return 0.;
    }
    const double cx[4] = { (double)kSrcB.x1, (double)kSrcB.x2, (double)kSrcB.x2, (double)kSrcB.x1 };
    const double cy[4] = { (double)kSrcB.y1, (double)kSrcB.y1, (double)kSrcB.y2, (double)kSrcB.y2 };
    double px[4], py[4];
    for (int i = 0; i < 4; ++i) {
        const OFX::Point3D q = F * OFX::Point3D(cx[i], cy[i], 1.);
        if ( !(q.z > 0.) ) {
            return 0.;
        }
        px[i] = q.x / q.z;
        py[i] = q.y / q.z;
    }
    double a = 0.;
    for (int i = 0; i < 4; ++i) {
        a += px[i] * py[(i + 1) % 4] - px[(i + 1) % 4] * py[i];
    }

    return std::abs(a) * 0.5;
}

// Whether the output pixel (x, y), grown by e on each side (shrunk if e < 0), and the image of the source kSrcB by the
// inverse of H (a convex quadrilateral: H maps lines to lines) overlap: no separating axis among the two axes of the
// pixel and the normals of the quadrilateral's edges. True if a corner is behind the camera (not checked).
bool
imageMeetsPixel(const OFX::Matrix3x3& H,
                int x,
                int y,
                double e)
{
    OFX::Matrix3x3 F;
    if ( !H.inverse(&F) ) {
        return true;
    }
    const double cx[4] = { (double)kSrcB.x1, (double)kSrcB.x2, (double)kSrcB.x2, (double)kSrcB.x1 };
    const double cy[4] = { (double)kSrcB.y1, (double)kSrcB.y1, (double)kSrcB.y2, (double)kSrcB.y2 };
    double qx[4], qy[4];
    for (int i = 0; i < 4; ++i) {
        const OFX::Point3D q = F * OFX::Point3D(cx[i], cy[i], 1.);
        if ( !(q.z > 0.) ) {
            return true;
        }
        qx[i] = q.x / q.z;
        qy[i] = q.y / q.z;
    }
    const double px[4] = { x - e, x + 1 + e, x + 1 + e, x - e };
    const double py[4] = { y - e, y - e, y + 1 + e, y + 1 + e };
    // the axes: x, y, and the normal of each edge
    double ax[6] = { 1., 0. }, ay[6] = { 0., 1. };
    for (int i = 0; i < 4; ++i) {
        ax[2 + i] = -(qy[(i + 1) % 4] - qy[i]);
        ay[2 + i] = qx[(i + 1) % 4] - qx[i];
    }
    for (int a = 0; a < 6; ++a) {
        double p1 = HUGE_VAL, p2 = -HUGE_VAL, q1 = HUGE_VAL, q2 = -HUGE_VAL;
        for (int i = 0; i < 4; ++i) {
            const double p = ax[a] * px[i] + ay[a] * py[i], q = ax[a] * qx[i] + ay[a] * qy[i];
            p1 = (std::min)(p1, p); p2 = (std::max)(p2, p);
            q1 = (std::min)(q1, q); q2 = (std::max)(q2, q);
        }
        if ( (p2 <= q1) || (q2 <= p1) ) {
            return false;
        }
    }

    return true;
}

void
testEdge(Instance& in,
         OFX::FilterDownscaleEnum d)
{
    const char* name = downscaleName(d);
    // the inverse transform that maps the output point (ox, oy) to the source point (20, 15), with the linear part
    // (a b; c d) and the perspective (p, q)
    const auto about = [](double a, double b, double c, double d, double ox, double oy, double p = 0., double q = 0.) {
        OFX::Matrix3x3 m = affine(a, b, 20. - a * ox - b * oy, c, d, 15. - c * ox - d * oy);
        m(2,0) = p; m(2,1) = q; m(2,2) = 1. - p * ox - q * oy;

        return m;
    };
    const double c = std::cos(0.5), s = std::sin(0.5);
    struct Case
    {
        const char* name;
        OFX::Matrix3x3 H;
        bool coverage; // the image is inside the window: its coverage is checked
        bool down; // scales down
    };
    const Case cases[] = {
        { "scale 1/2.5, edges at 0.32 and 0.64", affine(2.5, 0., -3.3, 0., 2.5, -4.1), true, true },
        { "scale 1/4, 1/3, edges at 0.725 and 0.733", affine(4., 0., -6.9, 0., 3., -2.2), true, true },
        { "scale 1/6, 1/1.3", affine(6., 0., -12.2, 0., 1.3, 1.1), true, true },
        { "scale 1/2, edges on pixel boundaries", affine(2., 0., -4., 0., 2., -6.), true, true },
        { "90 degrees, 1/3", affine(0., 3., -5.5, 3., 0., -4.3), true, true },
        { "rotation, 1/2.5", about(2.5 * c, -2.5 * s, 2.5 * s, 2.5 * c, 19.7, 14.6), true, true },
        { "rotation, 1/2", about(2. * c, -2. * s, 2. * s, 2. * c, 20.2, 15.3), true, true },
        { "rotation, 1/4", about(4. * c, -4. * s, 4. * s, 4. * c, 19.6, 14.8), true, true },
        { "rotation, 1/3, 1/2", about(3. * c, -2. * s, 3. * s, 2. * c, 20.3, 15.4), true, true },
        { "rotation, 1/1.3", about(1.3 * c, -1.3 * s, 1.3 * s, 1.3 * c, 20., 15.), true, true },
        { "perspective, 1/2.5", about(2.5, 0.4, -0.3, 2.5, 20., 15., 0.004, 0.002), true, true },
        { "rotation, scale 1", about(c, -s, s, c, 20., 15.), false, false },
        { "rotation, upscale", about(0.6 * c, -0.6 * s, 0.6 * s, 0.6 * c, 20., 15.), false, false },
        { "upscale, two passes", affine(0.7, 0., 3.1, 0., 0.8, 2.6), false, false },
    };
    TestImage<float> one(kSrcB, 4, eSamplesZero);
    std::fill(one.data.begin(), one.data.end(), 1.f);
    one.image.reset( new OFX::Image( one.props.handle() ) );
    TestImage<float> src(kSrcB, 4, eSamplesRandom);
    TestImage<float> mask(kSrcB, 1, eSamplesRandom, 777); // (not read: the instance is not masked)
    // the same sources padded with black: their RoD and bounds 64 pixels larger
    const OfxRectI padB = { kSrcB.x1 - 64, kSrcB.y1 - 64, kSrcB.x2 + 64, kSrcB.y2 + 64 };
    TestImage<float> onePad(padB, 4, eSamplesZero), srcPad(padB, 4, eSamplesZero);
    for (int y = kSrcB.y1; y < kSrcB.y2; ++y) {
        for (int x = kSrcB.x1; x < kSrcB.x2; ++x) {
            const size_t i = ( (size_t)(y - padB.y1) * (padB.x2 - padB.x1) + (x - padB.x1) ) * 4;
            std::memcpy(&onePad.data[i], one.image->getPixelAddress(x, y), 4 * sizeof(float));
            std::memcpy(&srcPad.data[i], src.image->getPixelAddress(x, y), 4 * sizeof(float));
        }
    }
    const int w = kWin.x2 - kWin.x1;
    const auto at = [&](std::vector<float>& v, int x, int y) { return &v[( (size_t)(y - kWin.y1) * w + (x - kWin.x1) ) * 4]; };
    double worstArea = 0., worstAreaBefore = 0., worstCut = 0., worstRows = 0., worstRowsMean = 0.;
    long changedOutside = 0;
    for (const Case& k : cases) {
        const double area = imageArea(k.H);
        for (OFX::FilterEnum filter : { OFX::eFilterImpulse, OFX::eFilterBox, OFX::eFilterBilinear, OFX::eFilterCubic, OFX::eFilterKeys,
                                        OFX::eFilterMitchell, OFX::eFilterLanczos6 }) {
            for (int blackOutside = 0; blackOutside < 2; ++blackOutside) {
                const Render r = edgeRender(d, filter, blackOutside != 0);
                for (TestImage<float>* img : { &one, &src }) {
                    std::vector<float> ref;
                    reference<float>(img->image.get(), NULL, k.H, kWin, r, &ref);
                    std::vector<float> before( ref.size() );
                    for (int y = kWin.y1; y < kWin.y2; ++y) {
                        for (int x = kWin.x1; x < kWin.x2; ++x) {
                            withoutEdge(r, k.H, x, y, img->image.get(), at(before, x, y));
                        }
                    }
                    // the pixels whose derivatives were kept before (inside the source), or all of them
                    long differ = 0, differOutside = 0;
                    for (int y = kWin.y1; y < kWin.y2; ++y) {
                        for (int x = kWin.x1; x < kWin.x2; ++x) {
                            double fx, fy, J[4];
                            const bool inside = OFX::ofxsFilterTransformPixel(k.H, x, y, kSrcB, true, &fx, &fy, J) && (J[0] != 0. || J[1] != 0.);
                            const bool same = std::memcmp( at(ref, x, y), at(before, x, y), 4 * sizeof(float) ) == 0;
                            differ += !same;
                            differOutside += !same && !inside;
                        }
                    }
                    // Impulse (the filter of draft renders, with Supersampling) reads one pixel at every scale: no edge
                    const bool all = !blackOutside || (filter == OFX::eFilterImpulse) || (!k.down && (filter != OFX::eFilterBox) );
                    if ( SxCheck::fails(all ? (differ != 0) : (differ != differOutside)) ) {
                        std::printf("FAIL %s edge, %s, filter %d, Black Outside %d, %s source: %ld pixels %s differ from before\n", name, k.name,
                                    (int)filter, blackOutside, img == &one ? "constant" : "random", all ? differ : differ - differOutside,
                                    all ? "" : "inside the source");
                    }
                    if (!all) {
                        changedOutside += differOutside;
                    }
                    if (blackOutside) {
                        // where the image is scaled down, every pixel is the padded source's render, where no edge
                        // rule applies near the image; where it is not, those on the image
                        std::vector<float> pad;
                        reference<float>( (img == &one ? onePad : srcPad).image.get(), NULL, k.H, kWin, r, &pad );
                        static constexpr OfxRectI kAnywhere = { INT_MIN, INT_MIN, INT_MAX, INT_MAX };
                        long wrong = 0;
                        for (int y = kWin.y1; y < kWin.y2; ++y) {
                            for (int x = kWin.x1; x < kWin.x2; ++x) {
                                const float* a = at(ref, x, y);
                                const float* b = at(pad, x, y);
                                double diff = 0.;
                                for (int ch = 0; ch < 4; ++ch) {
                                    diff = (std::max)( diff, (double)std::abs(a[ch] - b[ch]) );
                                }
                                double fx, fy, J[4];
                                const bool down = OFX::ofxsFilterTransformPixel(k.H, x, y, kAnywhere, false, &fx, &fy, J) && OFX::ofxsFilterScalesDown(J);
                                if (down) {
                                    worstCut = (std::max)(worstCut, diff);
                                }
                                if ( down || imageMeetsPixel(k.H, x, y, -1e-6) ) {
                                    wrong += !(diff <= kEdgeSame);
                                }
                            }
                        }
                        if ( SxCheck::fails(wrong) ) {
                            std::printf("FAIL %s edge, %s, filter %d, %s source: %ld pixels differ from the padded source's render\n", name, k.name,
                                        (int)filter, img == &one ? "constant" : "random", wrong);
                        }
                    }
                    if ( blackOutside && (img == &one) && k.down && (filter != OFX::eFilterBox) && (filter != OFX::eFilterImpulse) &&
                         !OFX::ofxsFilterPrefilterIsSeparable(k.H) ) {
                        // as Rows on the rotated edges: the same sum, and closer outside the source than before
                        std::vector<float> rows;
                        reference<float>( img->image.get(), NULL, k.H, kWin, edgeRender(OFX::eFilterDownscaleRows, filter, true), &rows );
                        double sumNew = 0., sumRows = 0., dNew = 0., dBefore = 0.;
                        long n = 0;
                        for (int y = kWin.y1; y < kWin.y2; ++y) {
                            for (int x = kWin.x1; x < kWin.x2; ++x) {
                                const double a = at(ref, x, y)[3], b = at(before, x, y)[3], q = at(rows, x, y)[3];
                                sumNew += a;
                                sumRows += q;
                                if ( !imageMeetsPixel(k.H, x, y, -0.5) ) {
                                    dNew += std::abs(a - q);
                                    dBefore += std::abs(b - q);
                                    ++n;
                                }
                            }
                        }
                        const double e = std::abs(sumNew / sumRows - 1.);
                        worstRows = (std::max)(worstRows, e);
                        worstRowsMean = (std::max)( worstRowsMean, dNew / (std::max)(n, 1L) );
                        if ( SxCheck::fails(!(e <= kEdgeArea) || !(n > 0) || !(dNew / n <= kEdgeRows)) ) {
                            std::printf("FAIL %s edge, %s, filter %d: the sum is %g from Rows's (relative), the mean difference from Rows outside "
                                        "the source %g (%g without the edge rule)\n", name, k.name, (int)filter, e, dNew / (std::max)(n, 1L),
                                        dBefore / (std::max)(n, 1L));
                        }
                    }
                    // the plug-in's render: the kernel's
                    TestImage<float> dst(kWin, 4, eSamplesZero);
                    renderPlugin<float>(in, k.H, r, *img, mask, dst);
                    gImages.clear();
                    const std::vector<float>& out = dst.data;
                    const bool close2 = k.down && ( OFX::ofxsFilterPrefilterIsSeparable(k.H) || ( r.feline && OFX::ofxsFilterIsAffine(k.H) ) );
                    bool close = true;
                    for (size_t i = 0; i < ref.size(); ++i) {
                        const double a = ref[i], b = out[i];
                        close = close && ( close2 ? (std::abs(a - b) <= kLazyUlps * 0x1p-23 * (std::max)( 1., std::abs(a) ) ) :
                                           (SxNaN::firstBeyondUlps(&ref[i], &out[i], 1, SxNaN::kFewUlps) == 1) );
                    }
                    if ( SxCheck::fails(!close) ) {
                        std::printf("FAIL %s edge, %s, filter %d, Black Outside %d: the render differs from the per-pixel kernel\n", name, k.name,
                                    (int)filter, blackOutside);
                    }
                    if ( (img != &one) || !blackOutside || !k.coverage || (filter == OFX::eFilterImpulse) ) {
                        continue;
                    }
                    // the coverage: the image's area, and the length of the middle row and column (axis-aligned)
                    double coverage[2];
                    for (int pass = 0; pass < 2; ++pass) {
                        const std::vector<float>& v = pass ? before : out;
                        double sum = 0.;
                        for (size_t i = 0; i < v.size(); i += 4) {
                            sum += v[i + 3];
                        }
                        double e = (area > 0.) ? std::abs(sum / area - 1.) : HUGE_VAL;
                        if ( OFX::ofxsFilterPrefilterIsSeparable(k.H) ) {
                            // the row y and the column x of the output that cross the image's middle
                            const OFX::Matrix3x3& H = k.H;
                            const bool swapped = (H(0,0) == 0.);
                            const double lx = 40. / std::abs(swapped ? H(1,0) : H(0,0)), ly = 30. / std::abs(swapped ? H(0,1) : H(1,1));
                            OFX::Matrix3x3 F;
                            H.inverse(&F);
                            const OFX::Point3D m = F * OFX::Point3D(20., 15., 1.);
                            const int xm = (int)std::floor(m.x / m.z), ym = (int)std::floor(m.y / m.z);
                            double row = 0., col = 0.;
                            for (int x = kWin.x1; x < kWin.x2; ++x) {
                                row += v[( (size_t)(ym - kWin.y1) * w + (x - kWin.x1) ) * 4 + 3];
                            }
                            for (int y = kWin.y1; y < kWin.y2; ++y) {
                                col += v[( (size_t)(y - kWin.y1) * w + (xm - kWin.x1) ) * 4 + 3];
                            }
                            e = (std::max)( e, (std::max)( std::abs(row / (swapped ? ly : lx) - 1.), std::abs(col / (swapped ? lx : ly) - 1.) ) );
                        }
                        coverage[pass] = e;
                    }
                    worstArea = (std::max)(worstArea, coverage[0]);
                    worstAreaBefore = (std::max)(worstAreaBefore, coverage[1]);
                    if ( SxCheck::fails(!(coverage[0] <= kEdgeArea)) ) {
                        std::printf("FAIL %s edge, %s, filter %d: the coverage is %g from the image's (relative), %g without the edge rule\n", name,
                                    k.name, (int)filter, coverage[0], coverage[1]);
                    }
                }
            }
        }
    }
    // A corner of the source behind the camera (the source rows above 20, as in testRowsRoD's horizon): no edge box, so
    // the plain filter outside the source, as before, bit for bit (the grown RoD would contain the widened filter)
    OFX::Matrix3x3 horizonH = affine(3., 0., -10., 0., 3., 0.);
    horizonH(2,1) = 0.15;
    for (OFX::FilterEnum filter : { OFX::eFilterBox, OFX::eFilterCubic, OFX::eFilterLanczos6 }) {
        const Render r = edgeRender(d, filter, true);
        std::vector<float> ref;
        reference<float>(src.image.get(), NULL, horizonH, kWin, r, &ref);
        std::vector<float> before( ref.size() );
        long differ = 0;
        for (int y = kWin.y1; y < kWin.y2; ++y) {
            for (int x = kWin.x1; x < kWin.x2; ++x) {
                withoutEdge(r, horizonH, x, y, src.image.get(), at(before, x, y));
                differ += std::memcmp( at(ref, x, y), at(before, x, y), 4 * sizeof(float) ) != 0;
            }
        }
        if ( SxCheck::fails(differ != 0) ) {
            std::printf("FAIL %s edge, horizon, filter %d: %ld pixels differ from before\n", name, (int)filter, differ);
        }
    }
    if ( SxCheck::fails(!(changedOutside > 0)) ) {
        std::printf("FAIL %s edge: no pixel outside the source changed\n", name);
    }
    in.set(kParamFilterType, OFX::eFilterCubic);
    in.set(kParamFilterBlackOutside, 1.);
    in.set(kParamFilterDownscale, OFX::eFilterDownscaleSupersampling);
    std::printf("%s edge: coverage within %g of the image's (%g without the edge rule), the fade cut at most %g, the sum within %g of "
                "Rows's (its mean difference from it outside the source at most %g), %ld pixels outside the source changed, the others as "
                "before\n", name, worstArea, worstAreaBefore, worstCut, worstRows, worstRowsMean,
                changedOutside);
}

// Rows with Black Outside renders the whole fade of the edge, as Exact does (ofxsFilterEdgeCovers with Rows' reach), on
// the per-pixel paths and with eFilterClampNegative's Clamp and Deringing (the instance with Deringing, Clamp and
// Deringing on) as with the released Clamp (off): rotated by 30 degrees and scaled down by 4 (Cubic), with motion blur
// over a transform that moves (Lanczos6, scaled down by 2 and moved by 6 source pixels along x over the shutter, each
// sample with its own edge), and rotated by 30 degrees at scale 1 and skewed without scaling down (Lanczos6: there Rows
// keeps its own filter beyond the edge, along the rotated row), the plug-in's render of the source is that of the source padded with black (within kEdgeSame), at every
// output pixel whose source position is well inside the padded source; and some pixels that don't overlap the image of
// the source grown by one source pixel are not 0 (the reference host cuts its edge there: see
// ofxsFilterInterpolate2DRows).
void
testRowsEdge(Instance& released,
             Instance& negative)
{
    const OfxRectI srcB = { 0, 0, 160, 120 };
    TestImage<float> src(srcB, 4, eSamplesRandom, 2468);
    // the same source padded with black: its RoD and bounds 64 pixels larger
    const OfxRectI padB = { srcB.x1 - 64, srcB.y1 - 64, srcB.x2 + 64, srcB.y2 + 64 };
    TestImage<float> srcPad(padB, 4, eSamplesZero);
    for (int y = srcB.y1; y < srcB.y2; ++y) {
        const size_t i = ( (size_t)(y - padB.y1) * (padB.x2 - padB.x1) + (srcB.x1 - padB.x1) ) * 4;
        std::memcpy( &srcPad.data[i], src.image->getPixelAddress(srcB.x1, y), (size_t)(srcB.x2 - srcB.x1) * 4 * sizeof(float) );
    }
    const double c = std::cos(OFXS_PI / 6), s = std::sin(OFXS_PI / 6);
    const OFX::Matrix3x3 rotation = affine(4. * c, -4. * s, 30., 4. * s, 4. * c, -40.);
    const OFX::Matrix3x3 scale = affine(2., 0., -20., 0., 2., -10.);
    // not scaled down: the output point (40, 30) maps to the source point (80, 60), the image's centre
    const OFX::Matrix3x3 flat[2] = { affine(c, -s, 80. - (40. * c - 30. * s), s, c, 60. - (40. * s + 30. * c)),
                                     affine(0.95, 0., 80. - 38., 0.3, 0.95, 60. - 12. - 28.5) };
    double worst = 0.;
    for (int k = 0; k < 2; ++k) {
        Instance& in = k ? negative : released;
        const char* const mode = k ? "Clamp and Deringing" : "released Clamp off";
        for (const char* cl : { kOfxImageEffectOutputClipName, kOfxImageEffectSimpleSourceClipName }) {
            in.mock.clips[cl]->s[kOfxImageEffectPropComponents] = { kOfxImageComponentRGBA };
            in.mock.clips[cl]->s[kOfxImageEffectPropPixelDepth] = { kOfxBitDepthFloat };
        }
        in.set(kParamFilterClamp, k ? 1. : 0.);
        if (k) {
            in.set(kParamFilterDeringing, 1.);
        }
        in.set(kParamFilterBlackOutside, 1.);
        in.set(kParamFilterDownscale, OFX::eFilterDownscaleRows);
        in.set(kParamShutterOffset, 0.); // centred: the samples go from time -0.5 to 0.5
        // the cases: the rotation scaled down, the motion blur, and the rotation and the skew not scaled down
        for (int kase = 0; kase < 4; ++kase) {
            const int blur = (kase == 1) ? 1 : 0;
            const OFX::Matrix3x3& H = (kase == 0) ? rotation : (kase == 1) ? scale : flat[kase - 2];
            const char* const caseName = (kase == 0) ? "rotation, 1/4" : (kase == 1) ? "motion blur" : (kase == 2) ?
                                         "rotation, scale 1" : "skew, not scaled down";
            const OfxRectI win = (kase >= 2) ? OfxRectI{ -80, -80, 160, 140 } : OfxRectI{ -40, -40, 120, 100 };
            // Lanczos6 but on the rotation scaled down: its fade reaches beyond the 3 pixels that the samples of the
            // motion blur move, and beyond the old cut at scale 1
            in.set(kParamFilterType, (kase == 0) ? OFX::eFilterCubic : OFX::eFilterLanczos6);
            in.plugin->inverse = H;
            in.plugin->moveX = blur ? 6. : 0.;
            in.set(kParamTransform3x3MotionBlur, blur ? 1. : 0.);
            in.set(kParamShutter, blur ? 1. : 0.);
            std::vector<float> out[2];
            for (int pad = 0; pad < 2; ++pad) {
                TestImage<float> dst(win, 4, eSamplesZero);
                gImages.clear();
                gImages[in.mock.clips[kOfxImageEffectOutputClipName].get()] = &dst.props;
                gImages[in.mock.clips[kOfxImageEffectSimpleSourceClipName].get()] = pad ? &srcPad.props : &src.props;
                OFX::RenderArguments args = OFX::RenderArguments();
                args.renderScale.x = args.renderScale.y = 1.;
                args.renderWindow = win;
                args.fieldToRender = OFX::eFieldNone;
                static_cast<OFX::ImageEffect&>(*in.plugin).render(args);
                gImages.clear();
                out[pad] = dst.data;
            }
            int compared = 0, wrong = 0, beyond = 0;
            static constexpr OfxRectI kAnywhere = { INT_MIN, INT_MIN, INT_MAX, INT_MAX };
            for (int y = win.y1; y < win.y2; ++y) {
                for (int x = win.x1; x < win.x2; ++x) {
                    double fx, fy, J[4];
                    if ( !OFX::ofxsFilterTransformPixel(H, x, y, kAnywhere, false, &fx, &fy, J) ) {
                        continue;
                    }
                    const size_t i = ( (size_t)(y - win.y1) * (win.x2 - win.x1) + (x - win.x1) ) * 4;
                    // the samples of the motion blur move by up to 3 source pixels; Cubic reaches about 8 at 1/4, Lanczos6
                    // about 12 at 1/2
                    if ( (fx > padB.x1 + 32) && (fx < padB.x2 - 32) && (fy > padB.y1 + 32) && (fy < padB.y2 - 32) ) {
                        ++compared;
                        double d = 0.;
                        for (int ch = 0; ch < 4; ++ch) {
                            d = (std::max)( d, (double)std::abs(out[0][i + ch] - out[1][i + ch]) );
                        }
                        worst = (std::max)(worst, d);
                        wrong += !(d <= kEdgeSame);
                    }
                    // beyond the reference's cut: the bounding box of the footprint misses the source grown by one
                    // pixel (and by the 3 pixels that the samples of the motion blur move)
                    const double hx = 0.5 * ( std::abs(J[0]) + std::abs(J[1]) ) + 1. + 3. * blur;
                    const double hy = 0.5 * ( std::abs(J[2]) + std::abs(J[3]) ) + 1.;
                    const bool pastCut = (fx + hx < srcB.x1) || (fx - hx > srcB.x2) || (fy + hy < srcB.y1) || (fy - hy > srcB.y2);
                    beyond += pastCut && (out[0][i + 3] != 0.f);
                }
            }
            if ( SxCheck::fails(wrong || (compared == 0) || (beyond == 0)) ) {
                std::printf("FAIL Rows edge, %s, %s: %d of %d pixels differ from the padded source's render, %d pixels beyond the "
                            "source grown by one pixel are not 0\n", mode, caseName, wrong, compared, beyond);
            }
        }
        in.plugin->moveX = 0.;
        in.set(kParamTransform3x3MotionBlur, 0.);
        in.set(kParamShutter, 0.);
        in.set(kParamFilterClamp, 0.);
        if (k) {
            in.set(kParamFilterDeringing, 0.);
        }
        in.set(kParamFilterDownscale, OFX::eFilterDownscaleSupersampling);
    }
    std::printf("Rows edge: the padded source's render within %g, with motion blur and with Clamp and Deringing too\n", worst);
}

// ImageBlenderMasked with a channel selector (openfx-misc#271): the channels that are not blended (B and A) are
// the given image's, or 0 without one; R and G are the blend
void
testBlenderChannels(Instance& in)
{
    TestImage<float> from(kSrcB, 4, eSamplesRandom, 1), to(kSrcB, 4, eSamplesRandom, 2), other(kSrcB, 4, eSamplesRandom, 3);
    TestImage<float> blend(kSrcB, 4, eSamplesZero);
    {
        OFX::ImageBlenderMasked<float, 4, 1, true> blender(*in.plugin);
        blender.setDstImg( blend.image.get() );
        blender.setFromImg( from.image.get() );
        blender.setToImg( to.image.get() );
        blender.setBlend(0.3f);
        blender.setRenderWindow(kSrcB);
        blender.process();
    }
    const OFX::OfxsProcessChannels rg = { true, true, false, false };
    for (const bool withImage : { true, false }) {
        TestImage<float> dst(kSrcB, 4, eSamplesZero);
        OFX::ImageBlenderMasked<float, 4, 1, true> blender(*in.plugin);
        blender.setDstImg( dst.image.get() );
        blender.setFromImg( from.image.get() );
        blender.setToImg( to.image.get() );
        blender.setBlend(0.3f);
        blender.setProcessChannels(rg, withImage ? other.image.get() : NULL);
        blender.setRenderWindow(kSrcB);
        blender.process();
        bool same = true;
        for (size_t i = 0; i < dst.data.size(); ++i) {
            const float expected = (i % 4 < 2) ? blend.data[i] : withImage ? other.data[i] : 0.f;
            same = same && (std::memcmp( &dst.data[i], &expected, sizeof(float) ) == 0);
        }
        if ( SxCheck::fails(!same) ) {
            std::printf("FAIL ImageBlenderMasked, B and A not blended, %s: they are not copied back\n", withImage ? "an image" : "no image");
        }
    }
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

// The render at the identity (isIdentity(time) says so), float RGBA, masked with Mix 0.6, with Parzen (which blurs the
// image) and Lanczos6. In the new versions (an instance with Deringing), whatever Clamp and Deringing, the source passes
// through (the reference interpolates with Impulse), with Clamp set to 0 where negative, before the mask and Mix; also
// with both clips at PAR 0.91 (NTSC), where the inverse transform in pixels is the identity only up to rounding
// ((1/0.91) * 0.91 is 0.9999999999999999); and the RoD is the source's, and the source RoI contains the output's. The
// released versions' Clamp filters (the reference interpolates with the filter; Parzen's differs from the source, so
// that the check isn't empty, while Lanczos6 interpolates the pixels).
void
testIdentityPassThrough(Instance* inst[2])
{
    TestImage<float> src(kSrcB, 4, eSamplesRandom);
    TestImage<float> mask(kSrcB, 1, eSamplesRandom, 777);
    const Transform t = { "identity", affine(1., 0., 0., 0., 1., 0.), false };
    const int failures = gFailures;
    // the PAR of the source image and of both clips of the two masked instances
    auto setPAR = [&](double par) {
        src.props.d[kOfxImagePropPixelAspectRatio] = { par };
        for (Instance* in : { inst[1], gNegative[1] }) {
            for (const char* c : { kOfxImageEffectOutputClipName, kOfxImageEffectSimpleSourceClipName }) {
                in->mock.clips[c]->d[kOfxImagePropPixelAspectRatio] = { par };
            }
        }
    };
    inst[1]->plugin->identity = gNegative[1]->plugin->identity = true;
    for (const double par : { 1., 0.91 }) {
        setPAR(par);
        for (const OFX::FilterEnum filter : { OFX::eFilterParzen, OFX::eFilterLanczos6 }) {
            for (int k = 0; k < 3; ++k) {
                // k: Clamp; Deringing; both
                Render r = { filter, k != 1, false, false, false, true, false };
                r.clampMode = OFX::FilterClampEnum::eFilterClampNegative;
                r.deringing = (k != 0);
                Render passThrough = r;
                passThrough.filter = OFX::eFilterImpulse;
                const int f0 = gFailures;
                check<float>(*inst[1], t, r, src, mask, "random", NULL, NULL, kWin, &passThrough);
                if (gFailures != f0) {
                    std::printf("FAIL identity, PAR %g, filter %d, Clamp %d, Deringing %d: not the source\n", par, (int)filter,
                                (int)r.clamp, (int)r.deringing);
                }
            }
        }
    }
    setPAR(1.);
    for (const OFX::FilterEnum filter : { OFX::eFilterParzen, OFX::eFilterLanczos6 }) {
        // the released Clamp filters at the identity
        const Render released = { filter, true, false, false, false, true, false };
        const std::vector<float> filtered = check<float>(*inst[1], t, released, src, mask, "random");
        Render copy = released;
        copy.filter = OFX::eFilterImpulse;
        std::vector<float> source;
        reference<float>(src.image.get(), mask.image.get(), t.H, kWin, copy, &source);
        if ( SxCheck::fails((filter == OFX::eFilterParzen) && (filtered == source)) ) {
            std::printf("FAIL identity, filter %d: the released Clamp's render is the source\n", (int)filter);
        }
    }
    inst[1]->plugin->identity = false;
    // the RoD and the RoI of the new versions with Clamp at the identity
    Instance& in = *gNegative[1];
    in.plugin->identity = true;
    in.plugin->inverse = t.H;
    in.set(kParamFilterClamp, 1.);
    in.set(kParamFilterDeringing, 0.);
    for (const bool blackOutside : { false, true }) {
        in.set(kParamFilterBlackOutside, blackOutside);
        OFX::RegionOfDefinitionArguments dargs;
        dargs.time = 0.;
        dargs.renderScale.x = dargs.renderScale.y = 1.;
#ifdef OFX_EXTENSIONS_NUKE
        dargs.view = 0;
#endif
        dargs.isThumbnailRender = false;
        OfxRectD rod = { 0., 0., 0., 0. };
        in.plugin->getRegionOfDefinition(dargs, rod);
        const OfxRectD srcRoD = { (double)kSrcB.x1, (double)kSrcB.y1, (double)kSrcB.x2, (double)kSrcB.y2 };
        const OfxRectD outRoI = { 3., 4., 33., 24. };
        OFX::RegionsOfInterestArguments rargs;
        rargs.time = 0.;
        rargs.renderScale.x = rargs.renderScale.y = 1.;
        rargs.regionOfInterest = outRoI;
#ifdef OFX_EXTENSIONS_NUKE
        rargs.view = 0;
#endif
        rargs.isThumbnailRender = false;
        RoISetter setter;
        in.plugin->getRegionsOfInterest(rargs, setter);
        if ( SxCheck::fails(!contains(rod, srcRoD) || !contains(srcRoD, rod)) ) {
            std::printf("FAIL identity, Clamp, Black Outside %d: the RoD (%g %g %g %g) is not the source's\n", (int)blackOutside,
                        rod.x1, rod.y1, rod.x2, rod.y2);
        }
        if ( SxCheck::fails(!contains(setter.roi, outRoI)) ) {
            std::printf("FAIL identity, Clamp, Black Outside %d: the source RoI (%g %g %g %g) does not contain the output RoI\n",
                        (int)blackOutside, setter.roi.x1, setter.roi.y1, setter.roi.x2, setter.roi.y2);
        }
    }
    in.plugin->identity = false;
    in.set(kParamFilterClamp, 0.);
    in.set(kParamFilterBlackOutside, 1.);
    std::printf("identity: the new versions pass the source through (Clamp set to 0 where negative), the released Clamp filters: %s\n",
                (gFailures == failures) ? "as expected" : "FAILED");
}

// The render of the unmasked new-version instance (gNegative[0]) of the source src into kSrcB, float RGBA, Clamp on,
// Black Outside off, Supersampling, with the source clip and image at PAR srcPar and the output clip at PAR dstPar,
// with motion blur (Motion Blur 1, Shutter 1) if blur
std::vector<float>
renderNegative(TestImage<float>& src,
               double srcPar,
               double dstPar,
               OFX::FilterEnum filter,
               bool blur)
{
    Instance& in = *gNegative[0];
    TestImage<float> dst(kSrcB, 4, eSamplesZero);
    for (const char* c : { kOfxImageEffectOutputClipName, kOfxImageEffectSimpleSourceClipName }) {
        in.mock.clips[c]->s[kOfxImageEffectPropComponents] = { kOfxImageComponentRGBA };
        in.mock.clips[c]->s[kOfxImageEffectPropPixelDepth] = { kOfxBitDepthFloat };
    }
    in.mock.clips[kOfxImageEffectSimpleSourceClipName]->d[kOfxImagePropPixelAspectRatio] = { srcPar };
    in.mock.clips[kOfxImageEffectOutputClipName]->d[kOfxImagePropPixelAspectRatio] = { dstPar };
    src.props.d[kOfxImagePropPixelAspectRatio] = { srcPar };
    dst.props.d[kOfxImagePropPixelAspectRatio] = { dstPar };
    gImages.clear();
    gImages[in.mock.clips[kOfxImageEffectOutputClipName].get()] = &dst.props;
    gImages[in.mock.clips[kOfxImageEffectSimpleSourceClipName].get()] = &src.props;
    in.set(kParamFilterType, filter);
    in.set(kParamFilterClamp, 1.);
    in.set(kParamFilterDeringing, 0.);
    in.set(kParamFilterBlackOutside, 0.);
    in.set(kParamFilterDownscale, OFX::eFilterDownscaleSupersampling);
    in.set(kParamTransform3x3MotionBlur, blur ? 1. : 0.);
    in.set(kParamShutter, blur ? 1. : 0.);
    OFX::RenderArguments args = OFX::RenderArguments();
    args.time = 0.;
    args.renderScale.x = args.renderScale.y = 1.;
    args.renderWindow = kSrcB;
    args.fieldToRender = OFX::eFieldNone;
    args.renderQualityDraft = false;
    static_cast<OFX::ImageEffect&>(*in.plugin).render(args);
    gImages.clear();
    for (const char* c : { kOfxImageEffectOutputClipName, kOfxImageEffectSimpleSourceClipName }) {
        in.mock.clips[c]->d[kOfxImagePropPixelAspectRatio] = { 1. };
    }
    src.props.d[kOfxImagePropPixelAspectRatio] = { 1. };
    in.set(kParamFilterClamp, 0.);
    in.set(kParamFilterBlackOutside, 1.);
    in.set(kParamTransform3x3MotionBlur, 0.);
    in.set(kParamShutter, 0.);

    return dst.data;
}

// The terms of the pass-through (Transform3x3Plugin::setupAndProcess) besides isIdentity(time): where one fails, the
// new versions' render with Clamp at a transform that isIdentity(time) calls the identity is the render with
// isIdentity(time) false (the flag is all it changes), not the source clipped at 0:
// - a source of PAR 2 and an output of PAR 1 (the render resamples along x);
// - a transform that moves 6 pixels per unit of time, the identity at the render time, with motion blur;
// - (with OFX_EXTENSIONS_NUKE) a source carrying a folded translation of 3 pixels (kFnOfxPropMatrix2D).
void
testPassThroughTerms()
{
    TestImage<float> src(kSrcB, 4, eSamplesRandom);
    Instance& in = *gNegative[0];
    in.plugin->inverse = affine(1., 0., 0., 0., 1., 0.);
    const auto clipped = [&](const std::vector<float>& out) {
        for (size_t i = 0; i < out.size(); ++i) {
            if ( out[i] != (std::max)(src.data[i], 0.f) ) {
                return false;
            }
        }

        return true;
    };
    const auto both = [&](const char* name, double srcPar, OFX::FilterEnum filter, bool blur) {
        in.plugin->identity = true;
        const std::vector<float> identity = renderNegative(src, srcPar, 1., filter, blur);
        in.plugin->identity = false;
        const std::vector<float> rendered = renderNegative(src, srcPar, 1., filter, blur);
        if ( SxCheck::fails(identity != rendered) ) {
            std::printf("FAIL pass-through, %s: isIdentity(time) changes the render (the source clipped at 0: %d)\n", name,
                        (int)clipped(identity));
        }
        if ( SxCheck::fails(clipped(rendered)) ) {
            std::printf("FAIL pass-through, %s: the render is the source clipped at 0 (the check is empty)\n", name);
        }
    };
    both("source PAR 2, output PAR 1", 2., OFX::eFilterParzen, false);
    in.plugin->moveX = 6.;
    both("moving transform, motion blur", 1., OFX::eFilterCubic, true);
    in.plugin->moveX = 0.;
#ifdef OFX_EXTENSIONS_NUKE
    const double m[9] = { 1., 0., 3., 0., 1., 0., 0., 0., 1. };
    SxMock::setImageTransform(src.props, m);
    both("folded translation", 1., OFX::eFilterCubic, false);
    src.props.d.erase(kFnOfxPropMatrix2D);
#endif
}

// The identity (the isIdentity action) of the new versions (an instance with Deringing) whose transform is the identity:
// the source with Deringing alone, which can't change it, and not with Clamp, which clips the negative source values.
// On a masked instance, also with Clamp where Mix 0 keeps the source (the clip comes before the mask and Mix), whatever
// the transform, and not with Mix 0.6.
void
testIdentityDeringing(Instance& in,
                      bool masked = false)
{
    const auto isIdentity = [&]() {
        OFX::IsIdentityArguments args;
        args.time = 0.;
        args.renderScale.x = args.renderScale.y = 1.;
        args.renderWindow = kWin;
        args.fieldToRender = OFX::eFieldNone;
#ifdef OFX_EXTENSIONS_NUKE
        args.view = 0;
#endif
        args.isThumbnailRender = false;
        OFX::Clip* identityClip = NULL;
        double identityTime = 0.;
#ifdef OFX_EXTENSIONS_NUKE
        int identityView = 0;
        std::string identityPlane;

        return static_cast<OFX::ImageEffect&>(*in.plugin).isIdentity(args, identityClip, identityTime, identityView, identityPlane);
#else

        return static_cast<OFX::ImageEffect&>(*in.plugin).isIdentity(args, identityClip, identityTime);
#endif
    };
    in.plugin->identity = true;
    in.set(kParamTransform3x3MotionBlur, 0.);
    in.set(kParamShutter, 0.);
    if (masked) {
        in.set(kParamMix, 1.);
    }
    for (int k = 0; k < 4; ++k) {
        const bool clamp = k & 1, deringing = k & 2;
        in.set(kParamFilterClamp, clamp);
        in.set(kParamFilterDeringing, deringing);
        const bool identity = isIdentity();
        if ( SxCheck::fails(identity == clamp) ) {
            std::printf("FAIL identity, Clamp %d, Deringing %d: isIdentity is %d\n", (int)clamp, (int)deringing, (int)identity);
        }
    }
    if (masked) {
        in.set(kParamFilterClamp, 1.);
        for (const bool transformIdentity : { true, false }) {
            in.plugin->identity = transformIdentity;
            for (const double mix : { 0., 0.6 }) {
                in.set(kParamMix, mix);
                const bool identity = isIdentity();
                if ( SxCheck::fails(identity != (mix == 0.)) ) {
                    std::printf("FAIL identity, Clamp, transform identity %d, Mix %g: isIdentity is %d\n", (int)transformIdentity,
                                mix, (int)identity);
                }
            }
        }
        in.set(kParamMix, 0.6);
    }
    in.plugin->identity = false;
    in.set(kParamFilterClamp, 0.);
    in.set(kParamFilterDeringing, 0.);
}

// The opt-in params: Transform3x3DescribeInContextEnd, ofxsMaskMixDescribeParams and ofxsMaskDescribeParams define
// Fringe, and ofxsPremultDescribeParams Invert, only when asked; and Mix's hard range follows the MixClampEnum
void
testDescribeOptIn()
{
    static OfxParameterSuiteV1 prs = *OFX::Private::gParamSuite;
    prs.paramDefine = paramDefine;
    OfxParameterSuiteV1* const saved = OFX::Private::gParamSuite;
    OFX::Private::gParamSuite = &prs;
    for (int k = 0; k < 4; ++k) {
        SxMock::Effect mock(NULL);
        OFX::ImageEffectDescriptor desc( mock.handle() );
        const auto params = OFX::Transform3x3Plugin::eTransform3x3ParamsTypeMotionBlur;
        if (k == 0) {
            OFX::Transform3x3DescribeInContextEnd(desc, OFX::eContextFilter, NULL, true, params);
        } else if (k == 1) {
            OFX::ofxsMaskMixDescribeParams(desc, NULL);
        } else if (k == 3) {
            OFX::ofxsMaskDescribeParams(desc, NULL);
        } else {
            OFX::Transform3x3DescribeInContextEnd(desc, OFX::eContextFilter, NULL, true, params, OFX::eTransform3x3FilteringCubic,
                                                  OFX::eFilterDownscaleSupersampling, /*maskFringe=*/ true);
        }
        if ( SxCheck::fails((mock.params.params.count(kParamMaskFringe) != 0) != (k == 2)) ) {
            std::printf("FAIL describe %d: Fringe is %s\n", k, k == 2 ? "missing" : "defined without being asked for");
        }
    }
    // Mix's hard range follows the MixClampEnum, bounded where the render clamps: [0, 1] with eMixClamp (the default),
    // [0, DBL_MAX] with eMixClampWeight, unbounded (set explicitly, for Resolve) with eMixClampNone; the display range
    // [0, 1] in all three. Through ofxsMixDescribeParams, ofxsMaskMixDescribeParams and a masked
    // Transform3x3DescribeOptions
    for (int k = 0; k < 9; ++k) {
        SxMock::Effect mock(NULL);
        OFX::ImageEffectDescriptor desc( mock.handle() );
        constexpr OFX::MixClampEnum clamps[] = { OFX::MixClampEnum::eMixClamp, OFX::MixClampEnum::eMixClampWeight,
                                                 OFX::MixClampEnum::eMixClampNone };
        const OFX::MixClampEnum mixClamp = clamps[k % 3];
        if (k < 3) {
            OFX::ofxsMixDescribeParams(desc, NULL, mixClamp);
        } else if (k < 6) {
            OFX::ofxsMaskMixDescribeParams(desc, NULL, false, mixClamp);
        } else {
            OFX::Transform3x3DescribeOptions o;
            o.mixClamp = mixClamp;
            OFX::Transform3x3DescribeInContextEnd(desc, OFX::eContextFilter, NULL, true,
                                                  OFX::Transform3x3Plugin::eTransform3x3ParamsTypeMotionBlur, o);
        }
        // the expected hard range of each clamp, in the order of clamps
        constexpr struct { double min, max; const char* name; } ranges[] = {
            { 0., 1., "[0, 1]" }, { 0., DBL_MAX, "[0, DBL_MAX]" }, { -DBL_MAX, DBL_MAX, "unbounded" },
        };
        const auto& r = ranges[k % 3];
        const auto& d = mock.params.params[kParamMix]->props.d;
        if ( SxCheck::fails((d.at(kOfxParamPropMin) != V{ r.min }) || (d.at(kOfxParamPropMax) != V{ r.max }) ||
                            (d.at(kOfxParamPropDisplayMin) != V{ 0. }) || (d.at(kOfxParamPropDisplayMax) != V{ 1. })) ) {
            std::printf("FAIL describe %d: Mix's range is not %s with the display range [0, 1]\n", k, r.name);
        }
    }
    // the defaults: eMixClamp's [0, 1]
    for (int k = 0; k < 3; ++k) {
        SxMock::Effect mock(NULL);
        OFX::ImageEffectDescriptor desc( mock.handle() );
        if (k == 0) {
            OFX::ofxsMixDescribeParams(desc, NULL);
        } else if (k == 1) {
            OFX::ofxsMaskMixDescribeParams(desc, NULL);
        } else {
            OFX::Transform3x3DescribeInContextEnd(desc, OFX::eContextFilter, NULL, true,
                                                  OFX::Transform3x3Plugin::eTransform3x3ParamsTypeMotionBlur);
        }
        const auto& d = mock.params.params[kParamMix]->props.d;
        if ( SxCheck::fails((d.at(kOfxParamPropMin) != V{ 0. }) || (d.at(kOfxParamPropMax) != V{ 1. })) ) {
            std::printf("FAIL describe default %d: Mix's hard range is not [0, 1]\n", k);
        }
    }
    // Deringing only with eFilterClampNegative (Transform3x3DescribeOptions, ofxsFilterDescribeParamsInterpolate2D),
    // and Clamp's and Deringing's hints by the mode and Downscale Filtering
    for (int k = 0; k < 4; ++k) {
        SxMock::Effect mock(NULL);
        OFX::ImageEffectDescriptor desc( mock.handle() );
        const bool negative = k & 1;
        const OFX::FilterClampEnum mode = negative ? OFX::FilterClampEnum::eFilterClampNegative : OFX::FilterClampEnum::eFilterClampSourceRange;
        // with Downscale Filtering (the sinc-based filters) through Transform3x3DescribeOptions, without it directly
        const bool downscale = (k < 2);
        if (downscale) {
            OFX::Transform3x3DescribeOptions o;
            o.filtering = OFX::eTransform3x3FilteringSincPrefilter;
            o.filterClamp = mode;
            OFX::Transform3x3DescribeInContextEnd(desc, OFX::eContextFilter, NULL, false,
                                                  OFX::Transform3x3Plugin::eTransform3x3ParamsTypeMotionBlur, o);
        } else {
            OFX::ofxsFilterDescribeParamsInterpolate2D(desc, NULL, true, OFX::eFilterSetCubic, mode);
        }
        const auto& params = mock.params.params;
        if ( SxCheck::fails( (params.count(kParamFilterClamp) == 0) || ( (params.count(kParamFilterDeringing) != 0) != negative ) ) ) {
            std::printf("FAIL describe %d: Clamp is missing, or Deringing is %s\n", k,
                        negative ? "missing" : "defined in the released mode");
            continue;
        }
        const std::vector<std::string>& hint = params.at(kParamFilterClamp)->props.s[kOfxParamPropHint];
        const char* expected = negative ? (downscale ? kParamFilterClampHint : kParamFilterClampHintBase)
                                        : (downscale ? kParamFilterClampSourceRangeHint : kParamFilterClampSourceRangeHintBase);
        if ( hint.empty() || (hint[0] != expected) ) {
            SxCheck::fails(true); // the hint's own check, counted only when it fails
            std::printf("FAIL describe %d: Clamp's hint is not the one of its mode %s Downscale Filtering\n", k,
                        downscale ? "with" : "without");
        }
        if (negative) {
            const std::vector<std::string>& dHint = params.at(kParamFilterDeringing)->props.s[kOfxParamPropHint];
            if ( SxCheck::fails( dHint.empty() || ( dHint[0] != (downscale ? kParamFilterDeringingHint : kParamFilterDeringingHintBase) ) ) ) {
                std::printf("FAIL describe %d: Deringing's hint is not the one %s Downscale Filtering\n", k,
                            downscale ? "with" : "without");
            }
        }
    }
    // ofxsPremultDescribeParams defines Invert only when asked
    for (const bool premultInvert : { false, true }) {
        SxMock::Effect mock(NULL);
        OFX::ImageEffectDescriptor desc( mock.handle() );
        if (premultInvert) {
            OFX::ofxsPremultDescribeParams(desc, NULL, true);
        } else {
            OFX::ofxsPremultDescribeParams(desc, NULL);
        }
        if ( SxCheck::fails((mock.params.params.count(kParamPremultInvert) != 0) != premultInvert) ) {
            std::printf("FAIL describe: (Un)premult Invert is %s\n", premultInvert ? "missing" : "defined without being asked for");
        }
    }
    OFX::Private::gParamSuite = saved;
}

// The render of kWin with Downscale Filtering d, on float RGBA, unmasked, without motion blur
std::vector<float>
renderDownscale(Instance& in,
                const OFX::Matrix3x3& H,
                OFX::FilterEnum filter,
                bool clamp,
                bool blackOutside,
                OFX::FilterDownscaleEnum d,
                TestImage<float>& src)
{
    TestImage<float> dst(kWin, 4, eSamplesZero);
    for (const char* c : { kOfxImageEffectOutputClipName, kOfxImageEffectSimpleSourceClipName }) {
        in.mock.clips[c]->s[kOfxImageEffectPropComponents] = { kOfxImageComponentRGBA };
        in.mock.clips[c]->s[kOfxImageEffectPropPixelDepth] = { kOfxBitDepthFloat };
    }
    gImages.clear();
    gImages[in.mock.clips[kOfxImageEffectOutputClipName].get()] = &dst.props;
    gImages[in.mock.clips[kOfxImageEffectSimpleSourceClipName].get()] = &src.props;
    in.plugin->inverse = H;
    in.set(kParamFilterType, filter);
    in.set(kParamFilterClamp, clamp);
    in.set(kParamFilterBlackOutside, blackOutside);
    in.set(kParamFilterDownscale, d);
    in.set(kParamTransform3x3MotionBlur, 0.);
    in.set(kParamShutter, 0.);
    OFX::RenderArguments args = OFX::RenderArguments();
    args.time = 0.;
    args.renderScale.x = args.renderScale.y = 1.;
    args.renderWindow = kWin;
    args.fieldToRender = OFX::eFieldNone;
    args.renderQualityDraft = false;
    static_cast<OFX::ImageEffect&>(*in.plugin).render(args);
    gImages.clear();

    return dst.data;
}

// Downscale Filtering None and Supersampling, against their definitions written out with the interpolations of
// ofxsFilter.h, not through the processor's kernel: on float RGBA, with every filter, Clamp and Black Outside, for
// scales of 1, an upscale, scales down by 0.6, 1/1.5 and 1/1.73 by 1/1.2 (one sample per axis), 1/1.74 on one axis,
// 1/2, 1/3.5 on one axis, 1/10 by 1/6, 1/8 and 1/32, a flip, swapped axes (1/1.5, 1/2.5, 1/8, 1/32), rotations (1/1.5,
// 1/2.3) and a perspective (per pixel, and in two passes for the axis-aligned ones):
// - None is ofxsFilterInterpolate2D at the centre of each output pixel, at every scale, within SxNaN::kFewUlps (the
//   render may take two passes);
// - Supersampling is ofxsFilterInterpolate2DSuper (Impulse: ofxsFilterInterpolate2D; Box under the perspective, the
//   bounding box of the pixel's projected corners, boxCorners), as before None, within SxNaN::kFewUlps (with Black Outside, at the
//   pixels whose centre maps inside the source: beyond, its antialiased edge, testEdge);
// - where no axis is scaled below 1/sqrt(3) (one sample per axis), Supersampling is None's render, except with Box,
//   which it integrates over the footprint: at scale 0.6, 1/1.5 (also with swapped axes and rotated) and 1/1.73 by
//   1/1.2, where the render takes None's two passes or per-pixel render (#459), and not just below 1/sqrt(3) (1/1.74
//   on one axis: three samples, Supersampling's own render) nor at 1/2, where they differ (Cubic).
void
testNone(Instance& in)
{
    const double c = std::cos(0.3), s = std::sin(0.3);
    OFX::Matrix3x3 perspective = affine(2. * c, -2. * s, 4., 2. * s, 2. * c, -3.);
    perspective(2,0) = 0.004; perspective(2,1) = 0.002;
    struct
    {
        const char* name;
        OFX::Matrix3x3 H;
        bool oneSample; // one Supersampling sample per axis (no axis scaled below 1/sqrt(3))
    } const transforms[] = {
        { "fractional translation", affine(1., 0., 0.3, 0., 1., -0.2), true },
        { "upscale", affine(0.6, 0., 3., 0., 0.6, 2.), true },
        { "scale 0.6", affine(1. / 0.6, 0., -2., 0., 1. / 0.6, -1.5), true },
        // one sample per axis while scaled down: the render takes None's, in two passes or per pixel (#459), so that
        // "Supersampling is None" checks which transforms are routed (1/1.74, three samples, must not be), and
        // "Supersampling is ofxsFilterInterpolate2DSuper" that the routing keeps Supersampling's definition
        { "scale 1/1.5", affine(1.5, 0., -2., 0., 1.5, -1.5), true },
        { "scale 1/1.73 by 1/1.2", affine(1.73, 0., 0.3, 0., 1.2, -0.2), true },
        { "swapped axes, scale 1/1.5", affine(0., 1.5, -3., 1.5, 0., -4.), true },
        { "rotation, scale 1/1.5", affine(1.5 * c, -1.5 * s, 4., 1.5 * s, 1.5 * c, -3.), true },
        { "scale 1/1.74 in x", affine(1.74, 0., -2., 0., 1., 0.25), false },
        { "scale 1/2", affine(2., 0., -5., 0., 2., -4.), false },
        { "scale 1/3.5 in x", affine(3.5, 0., -10., 0., 1., 0.25), false },
        { "scale 1/10 by 1/6", affine(10., 0., -100., 0., 6., -50.), false },
        { "scale 1/8", affine(8., 0., 0.3, 0., 8., -0.2), false },
        { "scale 1/32", affine(32., 0., 1., 0., 32., -1.), false },
        { "swapped axes, scale 1/8", affine(0., 8., 0.3, 8., 0., -0.2), false },
        { "swapped axes, scale 1/32", affine(0., 32., 1., 32., 0., -1.), false },
        { "flip, scale 1/2 by 1/1.5", affine(-2., 0., 40., 0., 1.5, 0.), false },
        { "swapped axes, scale 1/2.5", affine(0., 2.5, -3., 2.5, 0., -4.), false },
        { "rotation, scale 1/2.3", affine(2.3 * c, -2.3 * s, 4., 2.3 * s, 2.3 * c, -3.), false },
        { "perspective, scale 1/2", perspective, false },
    };
    TestImage<float> src(kSrcB, 4, eSamplesRandom);
    const OfxRectI bounds = src.image->getBounds();
    int differ = 0; // the Cubic renders scaled down by 1/2 where None and Supersampling differ
    for (const auto& t : transforms) {
        for (int f = OFX::eFilterImpulse; f <= OFX::eFilterSinc4; ++f) {
            for (int k = 0; k < 4; ++k) {
                const OFX::FilterEnum filter = (OFX::FilterEnum)f;
                const bool clamp = k & 1, blackOutside = k & 2;
                std::vector<float> none( (size_t)(kWin.x2 - kWin.x1) * (kWin.y2 - kWin.y1) * 4, 0.f );
                std::vector<float> super( none.size(), 0.f );
                // the pixels whose centre maps inside the source: with Black Outside, the others are Supersampling's
                // antialiased edge (testEdge), not ofxsFilterInterpolate2DSuper's plain filter
                std::vector<char> inside( none.size() / 4, 0 );
                const bool dispatched = OFX::ofxsFilterDispatch<OFX::eFilterSetSinc>(filter, clamp, [&](auto fc, auto cc) {
                    constexpr OFX::FilterEnum F = decltype(fc)::value;
                    constexpr bool C = decltype(cc)::value;
                    for (int y = kWin.y1; y < kWin.y2; ++y) {
                        for (int x = kWin.x1; x < kWin.x2; ++x) {
                            const size_t i = ( (size_t)(y - kWin.y1) * (kWin.x2 - kWin.x1) + (x - kWin.x1) ) * 4;
                            double fx, fy, J[4];
                            if ( !OFX::ofxsFilterTransformPixel(t.H, x, y, bounds, blackOutside, &fx, &fy, J) ) {
                                continue; // 0
                            }
                            inside[i / 4] = (bounds.x1 <= fx + 0.5) && (fx - 0.5 < bounds.x2) && (bounds.y1 <= fy + 0.5) && (fy - 0.5 < bounds.y2);
                            OFX::ofxsFilterInterpolate2D<float, 4, F, C>(fx, fy, src.image.get(), blackOutside, &none[i]);
                            if constexpr (F == OFX::eFilterImpulse) {
                                OFX::ofxsFilterInterpolate2D<float, 4, F, C>(fx, fy, src.image.get(), blackOutside, &super[i]);
                            } else if ( (F == OFX::eFilterBox) && boxCorners(t.H, x, y, fx, fy, J, src.image.get(), blackOutside, &super[i]) ) {
                                // (Box under the perspective: its projected corners)
                            } else {
                                OFX::ofxsFilterInterpolate2DSuper<float, 4, F, C>(fx, fy, J[0], J[1], J[2], J[3], src.image.get(),
                                                                                  blackOutside, &super[i]);
                            }
                        }
                    }
                });
                if ( SxCheck::fails(!dispatched) ) {
                    std::printf("FAIL none, %s: filter %d: no reference (the filter was not dispatched)\n", t.name, f);
                }
                const std::vector<float> gotNone = renderDownscale(in, t.H, filter, clamp, blackOutside, OFX::eFilterDownscaleNone, src);
                const std::vector<float> gotSuper = renderDownscale(in, t.H, filter, clamp, blackOutside,
                                                                    OFX::eFilterDownscaleSupersampling, src);
                // (within SxNaN::kFewUlps: None and Supersampling may render in two passes, the references per pixel)
                const auto same = [](const std::vector<float>& a, const std::vector<float>& b) {
                    return SxNaN::firstBeyondUlps( a.data(), b.data(), a.size(), SxNaN::kFewUlps ) == a.size();
                };
                if ( SxCheck::fails(!same(gotNone, none)) ) {
                    std::printf("FAIL none, %s: filter %d, Clamp %d, Black Outside %d: None is not ofxsFilterInterpolate2D\n",
                                t.name, f, (int)clamp, (int)blackOutside);
                }
                // with Black Outside, inside the source only
                const auto sameInside = [&](const std::vector<float>& a, const std::vector<float>& b) {
                    for (size_t p = 0; p < inside.size(); ++p) {
                        if ( (!blackOutside || inside[p]) && (SxNaN::firstBeyondUlps(&a[p * 4], &b[p * 4], 4, SxNaN::kFewUlps) != 4) ) {
                            return false;
                        }
                    }

                    return true;
                };
                if ( SxCheck::fails(!sameInside(gotSuper, super)) ) {
                    std::printf("FAIL none, %s: filter %d, Clamp %d, Black Outside %d: Supersampling is not "
                                "ofxsFilterInterpolate2DSuper\n", t.name, f, (int)clamp, (int)blackOutside);
                }
                if ( t.oneSample && (filter != OFX::eFilterBox) ) {
                    if ( SxCheck::fails(!same(gotSuper, gotNone)) ) {
                        std::printf("FAIL none, %s: filter %d, Clamp %d, Black Outside %d: with one sample per axis, "
                                    "Supersampling is not None\n", t.name, f, (int)clamp, (int)blackOutside);
                    }
                }
                if ( (std::string(t.name) == "scale 1/2") && (filter == OFX::eFilterCubic) ) {
                    differ += !same(gotSuper, gotNone);
                }
            }
        }
    }
    if ( SxCheck::fails(differ != 4) ) {
        std::printf("FAIL none: scaled down by 1/2 with Cubic, None and Supersampling differ in %d renders of 4\n", differ);
    }
    std::printf("none: None is ofxsFilterInterpolate2D and Supersampling ofxsFilterInterpolate2DSuper at every scale, "
                "and the same where no axis is scaled below 1/sqrt(3)\n");
}

// Supersampling with Box on a footprint that is not finite (a NaN UV in a distortion such as IDistort or STMap, an
// infinite derivative): ofxsFilterInterpolate2DSuper takes the plain filter (ofxsFilterInterpolate2D, bit for bit),
// which handles them, instead of integrating a NaN or infinite box (an assert, then (size_t)floor(NaN) and an
// out-of-bounds read); with a finite position, the result is finite. The footprints: a NaN position, a NaN and an
// infinite derivative, and infinite derivatives whose corners are partly NaN (inf - inf) and partly infinite.
void
testBoxNonFinite()
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    struct
    {
        const char* name;
        double fx, fy, J[4];
    } const cases[] = {
        { "NaN position", nan, 5.3, { 2., 0., 0., 2. } },
        { "NaN y position", 10.3, nan, { 2., 0., 0., 2. } },
        { "NaN derivative", 10.3, 8.7, { nan, 0., 0., 2. } },
        { "NaN derivatives", 10.3, 8.7, { nan, nan, nan, nan } },
        { "infinite derivative", 10.3, 8.7, { inf, 0., 0., 2. } },
        { "partly NaN footprint", 10.3, 8.7, { inf, inf, 0., 2. } },
        { "partly NaN footprint, both axes", 10.3, 8.7, { inf, -inf, -inf, inf } },
        { "area beyond the float range", 10.3, 8.7, { 1e20, 0., 0., 1e20 } },
        { "side beyond the float range, area 1e29", 10.3, 8.7, { 1e39, 0., 0., 1e-10 } },
    };
    TestImage<float> src(kSrcB, 4, eSamplesRandom);
    for (const auto& c : cases) {
        for (int k = 0; k < 4; ++k) {
            const bool clamp = k & 1, blackOutside = k & 2;
            float super[4] = { -1.f, -1.f, -1.f, -1.f }, plain[4] = { -2.f, -2.f, -2.f, -2.f };
            if (clamp) {
                OFX::ofxsFilterInterpolate2DSuper<float, 4, OFX::eFilterBox, true>(c.fx, c.fy, c.J[0], c.J[1], c.J[2], c.J[3],
                                                                                  src.image.get(), blackOutside, super);
                OFX::ofxsFilterInterpolate2D<float, 4, OFX::eFilterBox, true>(c.fx, c.fy, src.image.get(), blackOutside, plain);
            } else {
                OFX::ofxsFilterInterpolate2DSuper<float, 4, OFX::eFilterBox, false>(c.fx, c.fy, c.J[0], c.J[1], c.J[2], c.J[3],
                                                                                   src.image.get(), blackOutside, super);
                OFX::ofxsFilterInterpolate2D<float, 4, OFX::eFilterBox, false>(c.fx, c.fy, src.image.get(), blackOutside, plain);
            }
            bool finite = true;
            for (float v : super) {
                finite = finite && std::isfinite(v);
            }
            if ( SxCheck::fails((std::memcmp( super, plain, sizeof(super) ) != 0) || ( std::isfinite(c.fx) && std::isfinite(c.fy) && !finite )) ) {
                std::printf("FAIL box, not finite: %s, Clamp %d, Black Outside %d: (%g, %g, %g, %g), the plain filter's (%g, %g, %g, %g)\n",
                            c.name, (int)clamp, (int)blackOutside, super[0], super[1], super[2], super[3], plain[0], plain[1], plain[2],
                            plain[3]);
            }
        }
    }
    // a huge footprint whose area is still a float (1e38): integrated, finite
    for (int k = 0; k < 4; ++k) {
        const bool clamp = k & 1, blackOutside = k & 2;
        float huge[4] = { 0.f, 0.f, 0.f, 0.f };
        if (clamp) {
            OFX::ofxsFilterInterpolate2DSuper<float, 4, OFX::eFilterBox, true>(10.3, 8.7, 1e19, 0., 0., 1e19, src.image.get(), blackOutside, huge);
        } else {
            OFX::ofxsFilterInterpolate2DSuper<float, 4, OFX::eFilterBox, false>(10.3, 8.7, 1e19, 0., 0., 1e19, src.image.get(), blackOutside, huge);
        }
        if ( SxCheck::fails(!std::isfinite(huge[0]) || !std::isfinite(huge[1]) || !std::isfinite(huge[2]) || !std::isfinite(huge[3])) ) {
            std::printf("FAIL box, huge footprint (1e19), Clamp %d, Black Outside %d: (%g, %g, %g, %g), not finite\n", (int)clamp,
                        (int)blackOutside, huge[0], huge[1], huge[2], huge[3]);
        }
    }
    // ofxsFilterResize2d (openfx-misc's ContactSheet) draws nothing from a source area that is not finite
    const OfxRectD froms[] = { { nan, 0., 10., 10. }, { 0., 0., nan, 10. }, { 0., nan, 10., 10. }, { -inf, 0., 10., 10. },
                               { 0., 0., 10., inf }, { -inf, -inf, inf, inf } };
    const OfxRectI bounds = src.image->getBounds();
    const size_t aw = bounds.x2 - bounds.x1, ah = bounds.y2 - bounds.y1;
    for (const OfxRectD& from : froms) {
        std::vector<float> b(8 * 8 * 4, -3.f);
        OFX::ofxsFilterResize2d( &src.data[0], aw, ah, 4, (std::ptrdiff_t)aw * 4, 4, from, false,
                                 &b[0], 8, 8, 4, 8 * 4, OfxRectI{0, 0, 8, 8} );
        if ( SxCheck::fails(std::any_of(b.begin(), b.end(), [](float v) { return v != -3.f; })) ) {
            std::printf("FAIL resize2d, not finite: from (%g, %g, %g, %g) drew\n", from.x1, from.y1, from.x2, from.y2);
        }
    }
    std::printf("box, not finite: Supersampling with Box takes the plain filter on %d NaN, infinite or float-overflowing footprints (side or area), "
                "integrates a footprint of 1e19 to a finite value, and ofxsFilterResize2d draws nothing from %d areas that are not finite\n",
                (int)( sizeof(cases) / sizeof(cases[0]) ) * 4, (int)( sizeof(froms) / sizeof(froms[0]) ));
}

// Where one step along the output row of the inverse transform H, at its origin, is one source pixel forward, so that
// Rows (compat) reads no sample of weight 0 along the row (ofxsFilterRowsZeroTapsPixel): dfx/dx = 1 where the row
// follows the source rows, dfy/dx = 1 where it follows its columns
bool
rowsCompatStepsForward(const OFX::Matrix3x3& H)
{
    const bool rows = !( std::abs( H(0,0) ) < std::abs( H(1,0) ) );

    return (rows ? H(0,0) : H(1,0)) == 1.;
}

// A render of the plug-in whose window win of the render whole (of kWin) differs from it, as check() compares (every NaN
// as one value): the index of the first differing value of the window, or the window's size if none differs
size_t
firstTileDifference(const std::vector<float>& whole,
                    const std::vector<float>& tile,
                    const OfxRectI& win)
{
    const int w = win.x2 - win.x1, W = kWin.x2 - kWin.x1;
    for (int y = win.y1; y < win.y2; ++y) {
        const size_t o = ( (size_t)(y - kWin.y1) * W + (win.x1 - kWin.x1) ) * 4;
        const size_t t = (size_t)(y - win.y1) * w * 4;
        const size_t i = SxNaN::firstDifference(&whole[o], &tile[t], (size_t)w * 4);
        if ( i != (size_t)w * 4 ) {
            return t + i;
        }
    }

    return tile.size();
}

// Rows (compat) on a source with an infinity and a NaN (transform3x3RowsFootprint): each render window, and each tile of
// it, tests the source pixels that it may read, the samples of weight 0 included, and renders per pixel with them
// where one is not finite (Transform3x3Sampling::rowsFinite), through the row buffer (a rotation scaled down by 2, and a
// skew, Impulse's ties on a translation by half pixels), the aligned path (scales by 1/2 and 1.7, compatRow.finite)
// and the pixel maps (a flip and a quarter turn whose step along the row is -1 source pixel, which read the samples of
// weight 0 and so are not copied, transform3x3PixelMapCopiesRowsCompat, and a quarter turn whose step is +1, copied),
// with Impulse, Bilinear, Cubic, Mitchell and Lanczos4: each render is the per-pixel reference's, which reads them at
// every pixel (the same class, within a few ulp), on the whole window and on 4 x 4 tiles. The non-finite samples are
// where only the samples of weight 0 of some tiles reach them, so that a footprint too small gives a finite pixel where
// the reference is NaN. With Bilinear and Cubic, the render gives NaN where Rows gives a finite value (0 x inf), but
// where a step along the row is one source pixel forward (the translation, the second quarter turn).
// Then:
// - the pixel maps on a source with infinities and no NaN, against the interpolating reference: copied where a step
//   along the row is one source pixel forward, with no NaN, and NaN beside the infinity with Bilinear and Cubic where
//   it is -1;
// - a sample of 1e30, finite: Mitchell and Parzen, widened, give it the reference's weights at the entry -128
//   (ofxsFilterRowsResidue), some -1e14 and 3e13 where its own weight is 0, which the render takes per pixel
//   from a magnitude of 2^24 (transform3x3SourceTame): each render is the per-pixel reference's;
// - motion blur over a skew that moves by 10 source pixels along x, more than the footprint's margins
//   (renderRowsMotionBlur, whose footprint is that of every sample's inverse transform): each 4 x 4 tile is the whole window's render, and Bilinear and Cubic give NaN
//   where Rows does not.
void
testRowsCompatNonFinite(Instance& in)
{
    const double c = std::cos(0.5), s = std::sin(0.5);
    const Transform transforms[] = {
        { "Rows (compat), rotation, downscale by 2", affine(2. * c, -2. * s, 6., 2. * s, 2. * c, -4.), false },
        { "Rows (compat), skew", affine(1.3, 0.4, -1., 0.2, 1.1, 1.5), false },
        { "Rows (compat), downscale by 2 (aligned)", affine(2., 0., -10.3, 0., 2., -8.6), false },
        { "Rows (compat), upscale by 1.7 (aligned)", affine(1. / 1.7, 0., 3.2, 0., 1. / 1.7, 2.4), false },
        // Impulse's ties on a translation (ofxsFilterRowsImpulseCompat)
        { "Rows (compat), translation by half pixels", affine(1., 0., -0.5, 0., 1., 1.5), false },
        // pixel maps: the rows along -x, along -y, and along +y
        { "Rows (compat), flip", affine(-1., 0., 40., 0., 1., 0.), false },
        { "Rows (compat), quarter turn, rows along -y", affine(0., 1., 0., -1., 0., 30.), false },
        { "Rows (compat), quarter turn, rows along +y", affine(0., -1., 40., 1., 0., 0.), false },
    };
    TestImage<float> src(kSrcB, 4, eSamplesRandom, 4242);
    TestImage<float> mask(kSrcB, 1, eSamplesZero);
    const int w = kSrcB.x2 - kSrcB.x1;
    for (const int p : { 17 + 12 * w, 31 + 21 * w }) {
        src.data[(size_t)p * 4] = INFINITY;
        src.data[(size_t)p * 4 + 2] = NAN;
    }
    const int tw = (kWin.x2 - kWin.x1 + 3) / 4, th = (kWin.y2 - kWin.y1 + 3) / 4;
    std::vector<OfxRectI> tiles;
    for (int ty = kWin.y1; ty < kWin.y2; ty += th) {
        for (int tx = kWin.x1; tx < kWin.x2; tx += tw) {
            tiles.push_back( { tx, ty, (std::min)(tx + tw, kWin.x2), (std::min)(ty + th, kWin.y2) } );
        }
    }
    // the values where Rows (compat) is NaN and Rows is not, in the plug-in's render of r over t
    const auto nanOverRowsOf = [&](const Transform& t, const Render& r, const std::vector<float>& compat) {
        Render rows = r;
        rows.rowsCompat = false;
        rows.rows = true;
        TestImage<float> dst(kWin, 4, eSamplesZero);
        renderPlugin<float>(in, t.H, rows, src, mask, dst, kWin);
        gImages.clear();
        int more = 0;
        for (size_t i = 0; i < compat.size(); ++i) {
            more += std::isnan(compat[i]) && !std::isnan(dst.data[i]);
        }

        return more;
    };
    int nanOverRows = 0;
    for (const Transform& t : transforms) {
        for (const OFX::FilterEnum f : { OFX::eFilterImpulse, OFX::eFilterBilinear, OFX::eFilterCubic, OFX::eFilterMitchell,
                                         OFX::eFilterLanczos4 }) {
            Render r = {};
            r.filter = f;
            r.rowsCompat = true;
            r.nonFinite = true;
            r.nanSamples = true;
            const std::vector<float> ref = check<float>(in, t, r, src, mask, "an infinity and a NaN");
            for (const OfxRectI& tile : tiles) {
                check<float>(in, t, r, src, mask, "an infinity and a NaN, a tile", NULL, NULL, tile);
            }
            const int more = nanOverRowsOf(t, r, ref);
            nanOverRows += more;
            // Bilinear and Cubic, of radius 1, read the samples of weight 0 up to 2 (ofxsFilterRowsZeroReach), but not
            // where a step along the row is one source pixel forward
            if ( ( (f != OFX::eFilterBilinear) && (f != OFX::eFilterCubic) ) || rowsCompatStepsForward(t.H) ) {
                continue;
            }
            if ( SxCheck::fails(more == 0) ) {
                std::printf("FAIL %s, filter %d: Rows (compat) is NaN where Rows is not (0 x inf)\n", t.name, (int)f);
            }
        }
    }
    // the pixel maps on a source with infinities and no NaN (nanSamples false: the reference interpolates): where a
    // step along the row is one source pixel forward (an integer translation, a flip of y, the quarter turn whose rows
    // run along +y), Rows (compat) reads no sample of weight 0 and copies the pixels, which its interpolation gives too,
    // with no NaN; where the step is -1 (a flip of x, the quarter turn whose rows run along -y), it renders per pixel,
    // and Bilinear and Cubic give NaN beside the infinity (0 x inf)
    TestImage<float> inf(kSrcB, 4, eSamplesRandom, 4242);
    for (const int p : { 17 + 12 * w, 31 + 21 * w }) {
        inf.data[(size_t)p * 4] = INFINITY;
        inf.data[(size_t)p * 4 + 2] = INFINITY;
    }
    const Transform maps[] = {
        { "Rows (compat), integer translation, infinities only", affine(1., 0., -3., 0., 1., 2.), false },
        { "Rows (compat), flip of y, infinities only", affine(1., 0., 0., 0., -1., 30.), false },
        { "Rows (compat), quarter turn, rows along +y, infinities only", affine(0., -1., 40., 1., 0., 0.), false },
        { "Rows (compat), flip of x, infinities only", affine(-1., 0., 40., 0., 1., 0.), false },
        { "Rows (compat), quarter turn, rows along -y, infinities only", affine(0., 1., 0., -1., 0., 30.), false },
    };
    for (size_t ti = 0; ti < sizeof(maps) / sizeof(maps[0]); ++ti) {
        const Transform& t = maps[ti];
        const bool forward = ti < 3;
        for (const OFX::FilterEnum f : { OFX::eFilterBilinear, OFX::eFilterCubic, OFX::eFilterMitchell, OFX::eFilterLanczos4 }) {
            Render r = {};
            r.filter = f;
            r.rowsCompat = true;
            r.nonFinite = true;
            const std::vector<float> ref = check<float>(in, t, r, inf, mask, "infinities only");
            const size_t nans = (size_t)std::count_if(ref.begin(), ref.end(), [](float v) { return std::isnan(v); });
            if ( forward ? SxCheck::fails(nans != 0) :
                 ( ( (f == OFX::eFilterBilinear) || (f == OFX::eFilterCubic) ) && SxCheck::fails(nans == 0) ) ) {
                std::printf("FAIL %s, filter %d: %zu values NaN, %s\n", t.name, (int)f, nans,
                            forward ? "where the copy gives none" : "where the samples of weight 0 give some (0 x inf)");
            }
        }
    }
    // a sample of 1e30
    TestImage<float> big(kSrcB, 4, eSamplesRandom, 4242);
    big.data[(size_t)(13 + 13 * w) * 4] = 1e30f;
    int residues = 0;
    // the output column 16 of the scale by 1/2 reads the source column 13 at -127.68 entries, the entry -128 (as the
    // scene big0/s2cx15.51 of functional_rows_compat)
    const Transform residue = { "Rows (compat), downscale by 2, the entry -128", affine(2., 0., -15.51, 0., 2., -16.), false };
    for (const Transform& t : { transforms[0], residue }) {
        for (const OFX::FilterEnum f : { OFX::eFilterMitchell, OFX::eFilterParzen }) {
            Render r = {};
            r.filter = f;
            r.rowsCompat = true;
            const std::vector<float> ref = check<float>(in, t, r, big, mask, "a sample of 1e30");
            for (const float v : ref) {
                // the residue alone: far above the source's values, far below the sample's
                residues += (std::abs(v) > 1e6f) && (std::abs(v) < 1e20f);
            }
            for (const OfxRectI& tile : tiles) {
                check<float>(in, t, r, big, mask, "a sample of 1e30, a tile", NULL, NULL, tile);
            }
        }
    }
    if ( SxCheck::fails(residues == 0) ) {
        std::printf("FAIL Rows (compat), a sample of 1e30: no pixel holds the residue alone\n");
    }
    // motion blur
    const Transform blurred = { "Rows (compat), skew, motion blur", affine(1.3, 0.4, -1., 0.2, 1.1, 1.5), false };
    in.plugin->moveX = 10.;
    int blurNaNOverRows = 0;
    for (const OFX::FilterEnum f : { OFX::eFilterBilinear, OFX::eFilterCubic, OFX::eFilterMitchell, OFX::eFilterLanczos4 }) {
        Render r = {};
        r.filter = f;
        r.rowsCompat = true;
        r.blur = true;
        TestImage<float> whole(kWin, 4, eSamplesZero);
        renderPlugin<float>(in, blurred.H, r, src, mask, whole, kWin);
        gImages.clear();
        for (const OfxRectI& tile : tiles) {
            TestImage<float> part(tile, 4, eSamplesZero);
            renderPlugin<float>(in, blurred.H, r, src, mask, part, tile);
            gImages.clear();
            const size_t i = firstTileDifference(whole.data, part.data, tile);
            if ( SxCheck::fails( i != part.data.size() ) ) {
                std::printf("FAIL %s, filter %d, tile (%d, %d): value %zu of the tile, %g, differs from the whole window's render\n",
                            blurred.name, (int)f, tile.x1, tile.y1, i, (double)part.data[i]);
            }
        }
        const int more = nanOverRowsOf(blurred, r, whole.data);
        blurNaNOverRows += more;
        if ( ( (f == OFX::eFilterBilinear) || (f == OFX::eFilterCubic) ) && SxCheck::fails(more == 0) ) {
            std::printf("FAIL %s, filter %d: Rows (compat) is NaN where Rows is not (0 x inf)\n", blurred.name, (int)f);
        }
    }
    in.plugin->moveX = 0.;
    in.set(kParamTransform3x3MotionBlur, 0.);
    in.set(kParamShutter, 0.);
    std::printf("Rows (compat), non-finite samples: the renders and their 4 x 4 tiles are the per-pixel reference's, which reads the "
                "samples of weight 0; %d values NaN where Rows' are not; %d values of the residues of a sample of 1e30; with motion "
                "blur, the tiles are the whole render, %d values NaN where Rows' are not\n", nanOverRows, residues, blurNaNOverRows);
}

// Rows (compat)'s scan (transform3x3SourceTame) flags the samples of 2^24 or more in magnitude, the infinities and NaN,
// on float sources at each of the four components of a pixel, and never flags an integer source: a float sample of
// 2^24, or -2^24, is flagged, the float just below 2^24 (and its negative) is not, nor is 0
void
testRowsCompatTame()
{
    const OfxRectI b = { 0, 0, 3, 2 };
    struct Case
    {
        float v;
        bool tame;
    };
    const float below = std::nextafter(0x1p24f, 0.f);
    const Case cases[] = {
        { 0.f, true }, { below, true }, { -below, true }, { 0x1p24f, false }, { -0x1p24f, false }, { 1e30f, false },
        { INFINITY, false }, { -INFINITY, false }, { NAN, false },
    };
    for (const Case& k : cases) {
        for (int c = 0; c < 4; ++c) {
            TestImage<float> img(b, 4, eSamplesZero);
            img.data[(size_t)(1 * 3 + 2) * 4 + c] = k.v; // the last pixel of the last row
            const bool tame = OFX::transform3x3SourceTame<float, 4>(img.image.get(), b);
            if ( SxCheck::fails(tame != k.tame) ) {
                std::printf("FAIL Rows (compat) scan: a float sample of %a in component %d is %s, not %s\n", (double)k.v, c,
                            tame ? "tame" : "flagged", k.tame ? "tame" : "flagged");
            }
        }
    }
    TestImage<unsigned short> shorts(b, 4, eSamplesZero);
    std::fill(shorts.data.begin(), shorts.data.end(), (unsigned short)65535);
    if ( SxCheck::fails( !OFX::transform3x3SourceTame<unsigned short, 4>(shorts.image.get(), b) ) ) {
        std::printf("FAIL Rows (compat) scan: an integer source is flagged\n");
    }
    std::printf("Rows (compat) scan: %d float samples around 2^24, infinite or NaN, and an integer source\n",
                (int)( sizeof(cases) / sizeof(cases[0]) ) * 4);
}

// Rows (compat) with a sample of 1e30 (2^99.7) on a background of 0, rendered through the plug-in at the scale (1/2, 1),
// and its transpose at (1, 1/2) on the transposed source, without Black Outside, with Mitchell and Parzen: the renders
// are each other's transpose, within a few ulp. The first gets the weights at -128 of the sample along the row
// (ofxsFilterRowsResidue: the row is widened), the second across it (the row is not widened, the columns are), which
// ofxsFilterRowsZeroTapsPixel adds in its own branch; each holds values that are the residue alone.
void
testRowsCompatTransposed(Instance& in)
{
    const OfxRectI bx = { 0, 0, 40, 30 }, by = { 0, 0, 30, 40 };
    TestImage<float> sx(bx, 4, eSamplesZero), sy(by, 4, eSamplesZero);
    sx.data[(size_t)(13 * 40 + 13) * 4] = 1e30f;
    sy.data[(size_t)(13 * 30 + 13) * 4] = 1e30f;
    TestImage<float> mask(bx, 1, eSamplesZero), masky(by, 1, eSamplesZero);
    const OfxRectI wx = { 4, 0, 24, 30 }, wy = { 0, 4, 30, 24 };
    const Transform tx = { "Rows (compat), scale (1/2, 1)", affine(2., 0., -15.51, 0., 1., -0.3), false };
    const Transform ty = { "Rows (compat), scale (1, 1/2)", affine(1., 0., -0.3, 0., 2., -15.51), false };
    int residues = 0;
    for (const OFX::FilterEnum f : { OFX::eFilterMitchell, OFX::eFilterParzen }) {
        Render r = {};
        r.filter = f;
        r.rowsCompat = true;
        TestImage<float> dx(wx, 4, eSamplesZero), dy(wy, 4, eSamplesZero);
        renderPlugin<float>(in, tx.H, r, sx, mask, dx, wx);
        renderPlugin<float>(in, ty.H, r, sy, masky, dy, wy);
        gImages.clear();
        // dy transposed, into the layout of dx
        std::vector<float> t(dx.data.size());
        const int w = wx.x2 - wx.x1, h = wx.y2 - wx.y1;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                for (int c = 0; c < 4; ++c) {
                    t[( (size_t)y * w + x ) * 4 + c] = dy.data[( (size_t)x * h + y ) * 4 + c];
                }
            }
        }
        for (size_t i = 0; i < t.size(); i += 4) {
            residues += (std::abs(dx.data[i]) > 1e6f) && (std::abs(dx.data[i]) < 1e20f);
        }
        const size_t j = SxNaN::firstBeyondUlps( dx.data.data(), t.data(), t.size(), SxNaN::kFewUlps );
        if ( SxCheck::fails( j != t.size() ) ) {
            std::printf("FAIL Rows (compat), a sample of 1e30, filter %d: the render at (1, 1/2) is not the transpose of that at (1/2, 1): "
                        "value %zu is %g, not %g\n", (int)f, j, (double)t[j], (double)dx.data[j]);
        }
    }
    if ( SxCheck::fails(residues == 0) ) {
        std::printf("FAIL Rows (compat), a sample of 1e30, transposed: no value holds the residue alone\n");
    }
    std::printf("Rows (compat), a sample of 1e30: the renders at (1/2, 1) and (1, 1/2) are each other's transpose, with %d values "
                "of the residue alone\n", residues);
}

// Rows (compat): the footprint that a render tests (transform3x3RowsFootprint) holds every source pixel that it reads,
// the samples of weight 0 included. On a source with a NaN inside the footprint of the window, at its corner, so that
// the render reads them (per pixel), setting every source pixel outside that footprint to NaN leaves the render
// unchanged (every number the same, NaN where it is), for affine transforms (the row buffer: a rotation scaled down by
// 2, one by 45 degrees, whose line shifts across the row by the whole reach along it, and a skew; the aligned path:
// scales by 1/2 and 1.7; a flip), a perspective, and motion blur over a skew that moves by 10 source pixels (the
// footprint of every sample's inverse transform, getRenderInverseTransforms), with Bilinear, Cubic, Mitchell and
// Lanczos6, with and without Black Outside, on the whole window and on 4 x 4 tiles. A footprint short of the reach of
// any of these taps, along the row or across it, gives a NaN that the render on the source has not. The windows whose
// footprint is the whole source are skipped, and counted.
void
testRowsCompatFootprint(Instance& in)
{
    const double c = std::cos(0.5), s = std::sin(0.5);
    OFX::Matrix3x3 perspective = affine(1.1 * std::cos(0.3), -1.1 * std::sin(0.3), 4., 1.1 * std::sin(0.3), 1.1 * std::cos(0.3), -3.);
    perspective(2,0) = 0.004;
    perspective(2,1) = 0.002;
    struct Case
    {
        Transform t;
        bool blur;
    };
    const Case cases[] = {
        { { "rotation, downscale by 2", affine(2. * c, -2. * s, 6., 2. * s, 2. * c, -4.), false }, false },
        // a slope of 1: the line shifts across the row by the whole reach along it
        { { "rotation by 45 degrees", affine(std::sqrt(0.5), -std::sqrt(0.5), 20., std::sqrt(0.5), std::sqrt(0.5), -10.), false }, false },
        { { "skew", affine(1.3, 0.4, -1., 0.2, 1.1, 1.5), false }, false },
        { { "downscale by 2 (aligned)", affine(2., 0., -10.3, 0., 2., -8.6), false }, false },
        { { "upscale by 1.7 (aligned)", affine(1. / 1.7, 0., 3.2, 0., 1. / 1.7, 2.4), false }, false },
        { { "flip", affine(-1., 0., 40., 0., 1., 0.), false }, false },
        { { "perspective", perspective, false }, false },
        // more than the footprint's margins, so that the footprint of one sample's transform falls short
        { { "skew, motion blur", affine(1.3, 0.4, -1., 0.2, 1.1, 1.5), false }, true },
    };
    const TestImage<float> base(kSrcB, 4, eSamplesRandom, 99);
    TestImage<float> mask(kSrcB, 1, eSamplesZero);
    std::vector<OfxRectI> windows = { kWin };
    const int tw = (kWin.x2 - kWin.x1 + 3) / 4, th = (kWin.y2 - kWin.y1 + 3) / 4;
    for (int ty = kWin.y1; ty < kWin.y2; ty += th) {
        for (int tx = kWin.x1; tx < kWin.x2; tx += tw) {
            windows.push_back( { tx, ty, (std::min)(tx + tw, kWin.x2), (std::min)(ty + th, kWin.y2) } );
        }
    }
    const int w = kSrcB.x2 - kSrcB.x1;
    int compared = 0, whole = 0;
    for (const Case& k : cases) {
        in.plugin->inverse = k.t.H;
        in.plugin->moveX = k.blur ? 10. : 0.;
        in.set(kParamTransform3x3MotionBlur, k.blur ? 1. : 0.);
        in.set(kParamShutter, k.blur ? 1. : 0.);
        const std::vector<OFX::Matrix3x3> H = in.plugin->getRenderInverseTransforms(0., 0, OfxPointD{1., 1.}, false, 1., 1.).invtransform;
        if ( SxCheck::fails( k.blur && (H.size() < 2) ) ) {
            std::printf("FAIL Rows (compat) footprint, %s: %zu inverse transforms\n", k.t.name, H.size());
        }
        for (const OFX::FilterEnum f : { OFX::eFilterBilinear, OFX::eFilterCubic, OFX::eFilterMitchell, OFX::eFilterLanczos6 }) {
            for (const bool blackOutside : { false, true }) {
                for (const OfxRectI& win : windows) {
                    const OfxRectI fp = OFX::transform3x3RowsFootprint(H.data(), H.size(), f, win, kSrcB, kSrcB);
                    if ( (fp.x1 == kSrcB.x1) && (fp.y1 == kSrcB.y1) && (fp.x2 == kSrcB.x2) && (fp.y2 == kSrcB.y2) ) {
                        ++whole;
                        continue;
                    }
                    TestImage<float> a(kSrcB, 4, eSamplesZero), b(kSrcB, 4, eSamplesZero);
                    // (in place: the images point to their data)
                    std::copy( base.data.begin(), base.data.end(), a.data.begin() );
                    a.data[( (size_t)(fp.y1 - kSrcB.y1) * w + (fp.x1 - kSrcB.x1) ) * 4 + 1] = NAN;
                    std::copy( a.data.begin(), a.data.end(), b.data.begin() );
                    for (int y = kSrcB.y1; y < kSrcB.y2; ++y) {
                        for (int x = kSrcB.x1; x < kSrcB.x2; ++x) {
                            if ( (x < fp.x1) || (x >= fp.x2) || (y < fp.y1) || (y >= fp.y2) ) {
                                for (int ch = 0; ch < 4; ++ch) {
                                    b.data[( (size_t)(y - kSrcB.y1) * w + (x - kSrcB.x1) ) * 4 + ch] = NAN;
                                }
                            }
                        }
                    }
                    Render r = {};
                    r.filter = f;
                    r.blackOutside = blackOutside;
                    r.rowsCompat = true;
                    r.blur = k.blur;
                    TestImage<float> da(win, 4, eSamplesZero), db(win, 4, eSamplesZero);
                    renderPlugin<float>(in, k.t.H, r, a, mask, da, win);
                    renderPlugin<float>(in, k.t.H, r, b, mask, db, win);
                    gImages.clear();
                    ++compared;
                    const size_t i = SxNaN::firstDifference( da.data.data(), db.data.data(), da.data.size() );
                    if ( SxCheck::fails( i != da.data.size() ) ) {
                        std::printf("FAIL Rows (compat) footprint, %s, filter %d, Black Outside %d, window (%d %d %d %d), footprint (%d %d %d %d): "
                                    "value %zu is %g, %g with NaN outside the footprint\n", k.t.name, (int)f, (int)blackOutside, win.x1, win.y1,
                                    win.x2, win.y2, fp.x1, fp.y1, fp.x2, fp.y2, i, (double)da.data[i], (double)db.data[i]);
                    }
                }
            }
        }
    }
    in.plugin->moveX = 0.;
    in.set(kParamTransform3x3MotionBlur, 0.);
    in.set(kParamShutter, 0.);
    if ( SxCheck::fails(compared < 100) ) {
        std::printf("FAIL Rows (compat) footprint: only %d windows have a footprint smaller than the source\n", compared);
    }
    std::printf("Rows (compat) footprint: %d windows render the same with NaN outside their footprint (%d windows whose footprint is "
                "the whole source skipped)\n", compared, whole);
}

} // namespace

// The filters of testInfiniteLimits: one per code path of the limits. Impulse and Box (no kernel; Box integrates in
// Supersampling); Bilinear and Cubic (ofxsFilterLinearCubic2D, each its formula); Keys, a (B,C) cubic with negative
// weights, which Clamp clips (ofxsFilterUsesClamp), and Parzen, whose weights are not negative and which Clamp
// leaves (Simon, Rifman and Mitchell take Keys' path, Notch Parzen's, with other weights); Lanczos6, a windowed sinc of
// radius 3, and Sinc4, the sinc of radius 2 without a window (Lanczos4 is a windowed sinc of radius 2). The limits
// are taken in the sums, whatever the weights.
const OFX::FilterEnum kInfiniteFilters[] = { OFX::eFilterImpulse, OFX::eFilterBox,     OFX::eFilterBilinear,
                                             OFX::eFilterCubic,   OFX::eFilterKeys,    OFX::eFilterParzen,
                                             OFX::eFilterLanczos6, OFX::eFilterSinc4 };

// Infinite samples never make a NaN (the operation that would make 0 x inf or inf - inf takes its limit,
// OfxsFilterLimit), and every path takes the limits of the per-pixel render: float RGBA sources with infinite pixels
// and no NaN (pairs of pixels +inf, -inf side by side, eSamplesInfinite, and blocks of +inf and -inf,
// eSamplesInfiniteBlocks), rendered with one filter of each code path (kInfiniteFilters), Clamp and Deringing, Black
// Outside, and Downscale Filtering (Supersampling, Exact, Feline, Rows, None), on transforms that take every path (per
// pixel, two passes, the prefilter's two passes, Rows' row buffer and its aligned path, Feline's lazy render, with
// anisotropic rotations whose probes meet both infinities, the pixel copy), and with motion blur over a transform that
// moves (whose samples meet both infinities), and ofxsFilterResize2d: no output value is NaN, and each render but the
// motion blur's is the per-pixel reference's (check(): the same class and within a few ulp; Feline's lazy render, whose
// passes are not the reference's, within its counted differences of class). Rows (compat) keeps its plain sums and is
// not rendered here.
void
testInfiniteLimits(Instance* inst[2])
{
    const double c = std::cos(0.3), s = std::sin(0.3);
    OFX::Matrix3x3 perspective = affine(1.1 * c, -1.1 * s, 4., 1.1 * s, 1.1 * c, -3.);
    perspective(2,0) = 0.004; perspective(2,1) = 0.002;
    const double r4c = 4. * std::cos(0.6), r4s = 4. * std::sin(0.6);
    const Transform transforms[] = {
        { "rotation, downscale", affine(2.3 * c, -2.3 * s, 4., 2.3 * s, 2.3 * c, -3.), false },
        { "rotation, upscale", affine(0.6 * c, 0.6 * s, 10., -0.6 * s, 0.6 * c, 8.), false },
        { "perspective", perspective, false },
        { "fractional translation", affine(1., 0., 2.25, 0., 1., -1.75), false },
        { "upscale", affine(0.6, 0., 3.3, 0., 0.9, -2.7), false },
        { "90 degrees, upscale", affine(0., -0.75, 25.3, 0.6, 0., 3.1), false },
        { "downscale x by 3.5, upscale y", affine(3.5, 0., 1.25, 0., 0.7, 0.5), false },
        { "upscale x, downscale y by 3.5", affine(0.7, 0., 1.25, 0., 3.5, 0.5), false },
        { "rotated 1/4", affine(r4c, -r4s, 20. - 20. * r4c + 15. * r4s, r4s, r4c, 15. - 20. * r4s - 15. * r4c), false },
        { "translation", affine(1., 0., 3., 0., 1., -2.), false },
        // anisotropic rotations: Feline's lazy probes meet opposite infinities
        { "rotated, 4:0.8", affine(4. * std::cos(0.5), -0.8 * std::sin(0.5), 12., 4. * std::sin(0.5), 0.8 * std::cos(0.5), -4.), false },
        { "rotated, 0.7:3.5", affine(0.7 * std::cos(0.9), -3.5 * std::sin(0.9), 25., 0.7 * std::sin(0.9), 3.5 * std::cos(0.9), 2.), false },
    };
    TestImage<float> mask(kSrcB, 1, eSamplesRandom, 777);
    int renders = 0, nanRenders = 0;
    for (SamplesEnum samples : { eSamplesInfinite, eSamplesInfiniteBlocks }) {
        TestImage<float> src(kSrcB, 4, samples);
        const char* const name = (samples == eSamplesInfinite) ? "infinite pairs" : "infinite blocks";
        for (const Transform& t : transforms) {
            for (const OFX::FilterEnum filter : kInfiniteFilters) {
                for (int d = 0; d < 5; ++d) {
                    for (int k = 0; k < 6; ++k) {
                        Render r;
                        r.filter = filter;
                        r.nonFinite = true;
                        r.prefilter = (d == 1) || (d == 2); r.feline = d == 2; r.rows = d == 3; r.none = d == 4;
                        r.masked = false;
                        r.blackOutside = (filter + d + k) & 1;
                        // Clamp, then eFilterClampNegative's Clamp, Deringing and both, and motion blur (k = 5)
                        r.clamp = (k == 1) || (k == 2) || (k == 4);
                        r.clampMode = (k >= 2) && (k <= 4) ? OFX::FilterClampEnum::eFilterClampNegative : OFX::FilterClampEnum::eFilterClampSourceRange;
                        r.deringing = (k == 3) || (k == 4);
                        r.blur = k == 5;
                        inst[0]->plugin->moveX = r.blur ? 1.5 : 0.;
                        TestImage<float> dst(kWin, 4, eSamplesZero);
                        renderPlugin<float>(*inst[0], t.H, r, src, mask, dst, kWin);
                        ++renders;
                        int nan = 0;
                        for (float v : dst.data) {
                            nan += std::isnan(v);
                        }
                        if (nan) {
                            ++nanRenders;
                            if ( SxCheck::fails(true) ) {
                                std::printf("FAIL infinite samples, %s, %s: filter %d, Clamp %d (mode %d, Deringing %d), Black Outside %d, "
                                            "Downscale %d, blur %d: %d NaN values\n", name, t.name, filter, r.clamp, (int)r.clampMode,
                                            r.deringing, r.blackOutside, d, r.blur, nan);
                            }
                        } else {
                            SxCheck::count(true);
                        }
                        if (!r.blur) {
                            check<float>(*inst[0], t, r, src, mask, name);
                        }
                    }
                }
            }
        }
    }
    inst[0]->plugin->moveX = 0.;
    // ofxsFilterResize2d (openfx-misc's ContactSheet) integrates partial pixels as Box does
    TestImage<float> src(kSrcB, 4, eSamplesInfinite);
    const size_t aw = kSrcB.x2 - kSrcB.x1, ah = kSrcB.y2 - kSrcB.y1;
    for (int zeroOutside = 0; zeroOutside < 2; ++zeroOutside) {
        std::vector<float> b(8 * 8 * 4, 0.f);
        OFX::ofxsFilterResize2d( &src.data[0], aw, ah, 4, (std::ptrdiff_t)aw * 4, 4, OfxRectD{ -1.3, 0.6, 37.7, 31.2 }, (bool)zeroOutside,
                                 &b[0], 8, 8, 4, 8 * 4, OfxRectI{0, 0, 8, 8} );
        ++renders;
        const long nan = static_cast<long>( std::count_if(b.begin(), b.end(), [](float v) { return std::isnan(v); }) );
        if (nan) {
            ++nanRenders;
            if ( SxCheck::fails(true) ) {
                std::printf("FAIL infinite samples, resize2d, zero outside %d: %ld NaN values\n", zeroOutside, nan);
            }
        } else {
            SxCheck::count(true);
        }
    }
    // Supersampling's mean: on +inf with a -inf pixel at the centre, the 3 x 3 samples at a downscale of 3 are the centre
    // (-inf) and 8 neighbours (+inf), whose limit is +inf
    {
        TestImage<float> one(OfxRectI{ 0, 0, 9, 9 }, 4, eSamplesZero);
        std::fill(one.data.begin(), one.data.end(), INFINITY);
        std::fill(&one.data[(4 * 9 + 4) * 4], &one.data[(4 * 9 + 4) * 4 + 4], -INFINITY);
        float v[4];
        OFX::ofxsFilterInterpolate2DSuper<float, 4, OFX::eFilterBilinear, false>(4.5, 4.5, 3., 0., 0., 3., one.image.get(), false, v);
        ++renders;
        if ( SxCheck::fails( !(v[0] == INFINITY && v[1] == INFINITY && v[2] == INFINITY && v[3] == INFINITY) ) ) {
            ++nanRenders;
            std::printf("FAIL infinite samples, supersampling: (%g, %g, %g, %g), not +inf\n", v[0], v[1], v[2], v[3]);
        }
    }
    std::printf("infinite samples: %d renders, %d with a NaN; Feline lazy: %ld values of another class than the per-pixel "
                "render's (at most %ld)\n", renders, nanRenders, gLazyClassDiffer, kLazyClassDifferMax);
    if ( SxCheck::fails(gLazyClassDiffer > kLazyClassDifferMax) ) {
        std::printf("FAIL Feline lazy: %ld values of another class than the per-pixel render's, more than %ld\n", gLazyClassDiffer,
                    kLazyClassDifferMax);
    }
}

// ofxsFilterTransformPixel where the point is behind the camera: false, with the derivatives 0, not left as they were
// (OfxsFilterPrefilterSeparable copies the line's derivatives whether or not the point has an image)
static void
testTransformPixelBehind()
{
    // z = 1 - x: the centre of pixel (2, 0) (x = 2.5) is behind the camera
    const OFX::Matrix3x3 H(1., 0., 0., 0., 1., 0., -1., 0., 1.);
    double fx = 0., fy = 0., J[4] = { NAN, NAN, NAN, NAN };
    const bool ok = OFX::ofxsFilterTransformPixel(H, 2, 0, OfxRectI{ 0, 0, 8, 8 }, false, &fx, &fy, J);
    if ( SxCheck::fails( ok || !(J[0] == 0. && J[1] == 0. && J[2] == 0. && J[3] == 0.) ) ) {
        std::printf("FAIL transform pixel behind the camera: %s, J (%g, %g, %g, %g), not false and 0\n", ok ? "true" : "false",
                    J[0], J[1], J[2], J[3]);
    }
}

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    static OfxImageEffectSuiteV1 es = *OFX::Private::gEffectSuite;
    es.clipGetImage = clipGetImage;
    es.abort = neverAbort;
    es.clipGetRegionOfDefinition = clipGetRegionOfDefinition;
    OFX::Private::gEffectSuite = &es;
    Instance unmasked(false), masked(true);
    Instance* inst[2] = { &unmasked, &masked };
    Instance unmaskedNegative(false, false, true), maskedNegative(true, false, true);
    gNegative[0] = &unmaskedNegative;
    gNegative[1] = &maskedNegative;
    Instance options(true, true);
    testRowDriver(inst);
    testPixelCopy(inst);
    testTwoPass(inst);
    testIsotropic(inst);
    testFelineAffine(inst);
    testWideClip(inst);
    testFlippedRows(inst);
    testFringe(options);
    testMaskClamp(options);
    testChannels(options);
    testMixClamp(options);
    testNonFiniteRegions(unmasked);
    testRowsCompatNonFinite(unmasked);
    testRowsCompatFootprint(unmasked);
    testRowsCompatTame();
    testRowsCompatTransposed(unmasked);
    testRowsTiles(unmasked, OFX::eFilterDownscaleRowsCompat);
    for (OFX::FilterDownscaleEnum d : { OFX::eFilterDownscaleRows, OFX::eFilterDownscaleSupersampling, OFX::eFilterDownscaleExact, OFX::eFilterDownscaleFeline }) {
        testRowsRoD(unmasked, d);
        testRowsTiles(unmasked, d);
    }
    testRowsEdge(unmasked, unmaskedNegative);
    for (OFX::FilterDownscaleEnum d : { OFX::eFilterDownscaleSupersampling, OFX::eFilterDownscaleExact, OFX::eFilterDownscaleFeline }) {
        testEdge(unmasked, d);
    }
    for (OFX::FilterDownscaleEnum d : { OFX::eFilterDownscaleSupersampling, OFX::eFilterDownscaleExact, OFX::eFilterDownscaleFeline,
                                        OFX::eFilterDownscaleRows }) {
        testEdgeFields(unmasked, d);
    }
    testBlenderChannels(options);
    testDescribeOptIn();
    testIdentityDeringing(unmaskedNegative);
    testIdentityDeringing(*gNegative[1], true);
    testIdentityPassThrough(inst);
    testPassThroughTerms();
    testThreads(unmasked);
    testVanDerCorput();
    testNone(unmasked);
    testBoxNonFinite();
    testInfiniteLimits(inst);
    testTransformPixelBehind();
    std::printf("transform3x3 paths: %d renders differ from the reference in NaN signs only (every number the same), "
                "%d within %g ulp (at most %g)\n", gNaNSignsOnly, gWithinUlps, SxNaN::kFewUlps, gWithinUlpsMax);
    return SxCheck::summary("transform3x3 paths");
}
