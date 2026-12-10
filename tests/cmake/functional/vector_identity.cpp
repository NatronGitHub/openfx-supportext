// functional_vector_identity: the float RGBA vector kernel of ofxsFilterInterpolate2D (OfxsFilterD4, ofxsFilter.h)
// gives the same bytes as the per-channel doubles, with this compiler and its flags.
//
// What it checks: this program is built twice with the same flags, once as is and once with OFXS_FILTER_NO_D4
// (the per-channel doubles), and vector_identity.cmake compares the two outputs line by line. Each line is the
// FNV-1a hash (every NaN as one value, see fnv) of a 48 x 40 float RGBA window rendered by transform3x3InterpolateRow, the kernel of
// Transform3x3Processor's per-pixel rows, for one case:
// - every filter (Impulse to Sinc4), with and without Clamp and Black Outside;
// - a rotation, a perspective, an upscale, a rotation scaled down by 2.5 and one scaled down by 24, rendered with
//   Downscale Filtering Off (supersampling), Exact (the prefilter, and the plain interpolation where it doesn't scale
//   down), Feline and Rows;
// - a random source, and one with -0, NaN and +-inf samples.
// The motion blur and the masked renders call the same kernel. The first line says whether the vector type is
// enabled ("vector 1"), so that a CI job can require it (SX_REQUIRE_VECTOR_KERNEL).
//
// Why: each lane of the vector kernel must round and fuse its multiply-adds as the scalar code does, which depends
// on the compiler (GCC contracts across statements by default) and on the target's FMA instructions: the plug-ins'
// output must not depend on whether the vector type is enabled.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "MockHost.h"
#include "SxNaN.h"

#include "ofxsFilter.h"
#include "ofxsTransform3x3Processor.h"

namespace {

// a float RGBA image of the fake host, its bounds and RoD b
struct Image
{
    std::vector<float> data;
    SxMock::Props props;
    std::unique_ptr<OFX::Image> image;

    Image(const OfxRectI& b,
          bool special)
        : data( static_cast<size_t>(b.x2 - b.x1) * (b.y2 - b.y1) * 4 )
    {
        std::uint32_t h = 12345;
        for (size_t i = 0; i < data.size(); ++i) {
            h = h * 1103515245u + 12345u;
            data[i] = ( (h >> 8) & 0xffff ) / 32768.f - 0.5f;
            if ( special && (i % 37 == 5) ) {
                const float s[4] = { -0.f, NAN, INFINITY, -INFINITY };
                data[i] = s[(i / 37) % 4];
            }
        }
        props.p[kOfxImagePropData] = { static_cast<void*>( data.data() ) };
        props.i[kOfxImagePropRowBytes] = { static_cast<int>( (b.x2 - b.x1) * 4 * sizeof(float) ) };
        props.d[kOfxImagePropPixelAspectRatio] = { 1. };
        props.s[kOfxImageEffectPropComponents] = { kOfxImageComponentRGBA };
        props.s[kOfxImageEffectPropPixelDepth] = { kOfxBitDepthFloat };
        props.s[kOfxImageEffectPropPreMultiplication] = { kOfxImagePreMultiplied };
        props.i[kOfxImagePropRegionOfDefinition] = { b.x1, b.y1, b.x2, b.y2 };
        props.i[kOfxImagePropBounds] = { b.x1, b.y1, b.x2, b.y2 };
        props.s[kOfxImagePropField] = { kOfxImageFieldNone };
        props.s[kOfxImagePropUniqueIdentifier] = { "image" };
        props.d[kOfxImageEffectPropRenderScale] = { 1., 1. };
        image.reset( new OFX::Image( props.handle() ) );
    }
};

// the inverse transform (output to source) x' = a x + b y + tx, y' = c x + d y + ty, w' = p x + q y + 1
OFX::Matrix3x3
inverse(double a,
          double b,
          double tx,
          double c,
          double d,
          double ty,
          double p = 0.,
          double q = 0.)
{
    OFX::Matrix3x3 m;
    m(0,0) = a; m(0,1) = b; m(0,2) = tx;
    m(1,0) = c; m(1,1) = d; m(1,2) = ty;
    m(2,0) = p; m(2,1) = q; m(2,2) = 1.;

    return m;
}

// The FNV-1a hash of the values' bits, every NaN counted as one value (SxNaN.h): every number, -0 and the
// infinities included, must be the same bit for bit
std::uint64_t
fnv(const std::vector<float>& v)
{
    std::uint64_t h = 1469598103934665603ULL;
    for (float f : v) {
        const std::uint32_t u = SxNaN::folded(f);
        for (int k = 0; k < 4; ++k) {
            h = ( h ^ ( (u >> (8 * k)) & 0xffu ) ) * 1099511628211ULL;
        }
    }

    return h;
}
} // namespace

int
main()
{
    SxMock::install();
#ifdef OFXS_FILTER_HAS_D4
    std::printf("vector 1\n");
#else
    std::printf("vector 0\n");
#endif
    const OfxRectI srcB = { 0, 0, 40, 32 };
    const OfxRectI win = { -4, -4, 44, 36 };
    const double c = std::cos(0.3), s = std::sin(0.3);
    const OFX::Matrix3x3 transforms[] = {
        inverse(c, -s, 6., s, c, -5.),
        inverse(0.9 * c, -0.9 * s, 8., 0.9 * s, 0.9 * c, -6., 0.004, 0.002),
        inverse(0.6, 0., 3.3, 0., 0.7, 2.6),
        inverse(2.5 * c, -2.5 * s, 4., 2.5 * s, 2.5 * c, -30.),
        inverse(24. * c, -24. * s, 4., 24. * s, 24. * c, -30.),
    };
    for (bool special : { false, true }) {
        Image src(srcB, special);
        for (size_t t = 0; t < sizeof(transforms) / sizeof(transforms[0]); ++t) {
            for (int filter = OFX::eFilterImpulse; filter <= OFX::eFilterSinc4; ++filter) {
                OFX::Transform3x3Processor<float, 4, 1>::InterpolateRow row = NULL;
                if ( !OFX::ofxsFilterDispatch<OFX::eFilterSetSinc>(static_cast<OFX::FilterEnum>(filter), false, [&](auto f, auto /*c*/) {
                    row = &OFX::transform3x3InterpolateRow<float, 4, decltype(f)::value>;
                }) ) {
                    return 1; // (every filter is known)
                }
                for (int k = 0; k < 16; ++k) {
                    const bool clamp = k & 1, blackOutside = k & 2;
                    const int downscale = k / 4; // Off (supersampling), Exact, Feline, Rows
                    OFX::Transform3x3Sampling smp = { src.image.get(), srcB, blackOutside, downscale != 0,
                                                      clamp && OFX::ofxsFilterUsesClamp( static_cast<OFX::FilterEnum>(filter) ), downscale == 2 };
                    smp.rows = (downscale == 3);
                    std::vector<float> out( static_cast<size_t>(win.x2 - win.x1) * (win.y2 - win.y1) * 4 );
                    for (int y = win.y1; y < win.y2; ++y) {
                        row(smp, transforms[t], y, win.x1, win.x2, &out[static_cast<size_t>(y - win.y1) * (win.x2 - win.x1) * 4]);
                    }
                    std::printf("source %d transform %d filter %d Clamp %d Black Outside %d Downscale %d %016llx\n", static_cast<int>(special),
                                static_cast<int>(t), filter, static_cast<int>(clamp), static_cast<int>(blackOutside), downscale,
                                static_cast<unsigned long long>( fnv(out) ) );
                }
            }
        }
    }

    return 0;
}
