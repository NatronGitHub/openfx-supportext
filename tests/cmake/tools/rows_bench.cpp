// rows_bench: the speed of Downscale Filtering's Rows and Rows (compat) through the real
// render of a Transform3x3Plugin subclass with a fixed inverse transform, on the fake host of tests/cmake/common/MockHost.h
// (as functional_transform3x3_paths drives it), one thread, and a hash of each Rows render, to compare two versions of
// the headers.
//
//   rows_bench speed [rounds]  ms per render of each scene, the modes interleaved within each round (7 rounds by
//                              default): CSV "speed;scene;filter;mode;median_ms;min_ms;max_ms;rounds"
//   rows_bench hash            the FNV-1a hash of the bytes of each scene's render in each mode: CSV
//                              "hash;scene;filter;mode;hash"
//
// The scenes, on a 1024 x 1024 float RGBA source (a sum of sinusoids, alpha 1) with Cubic and Lanczos4: a downscale by
// 3, a perspective of about 1/3, a rotation by 20 degrees with a downscale by 2, an upscale by 2, a keystone with Black
// Outside, the rotation with motion blur (rendered per pixel); downscales by 2, 3.7, 8 and 50 (beyond 48, where Rows
// (compat) reads the next entries), a rotation by 30 degrees with a downscale by 3, the perspective, some of them with
// Clamp (which only Lanczos4 uses), and a translation by a fraction of a pixel with Black Outside, past the source's
// edges, and three scenes rendered as 16 tiles of 256 x 256 pixels (a rotation by 20 degrees, an upscale by 2 and a
// downscale by 2), each tile a render call of its own, as a host renders in tiles. Compare two builds by running them alternately (for
// example, 15 times each, one round per run) and taking the medians: see doc/filtering.md, "Rows (compat)".
// Built by tests/cmake on demand (target rows_bench), not by default nor run by its tests.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

#include "MockHost.h"

#include "ofxsFilter.h"
#include "ofxsTransform3x3.h"

namespace {

typedef std::vector<double> V;
const int N = 1024; // the source's size

class TestTransform
    : public OFX::Transform3x3Plugin
{
public:
    explicit TestTransform(OfxImageEffectHandle handle)
        : OFX::Transform3x3Plugin(handle, false, eTransform3x3ParamsTypeMotionBlur, OFX::GPUApiSet())
    {
    }

    bool isIdentity(double /*time*/) OVERRIDE { return false; }

    OFX::Matrix3x3 inverse;
    double moveX = 0.; // source pixels per frame, for motion blur

private:
    bool getInverseTransformCanonical(double time,
                                      int /*view*/,
                                      double /*amount*/,
                                      bool invert,
                                      OFX::Matrix3x3* invtransform) const OVERRIDE
    {
        if (invert) {
            return false;
        }
        *invtransform = inverse;
        (*invtransform)(0,2) += moveX * time;

        return true;
    }
};

struct Instance
{
    SxMock::Effect mock;
    std::unique_ptr<TestTransform> plugin;

    Instance()
        : mock(nullptr)
    {
        mock.addClip(kOfxImageEffectOutputClipName);
        mock.addClip(kOfxImageEffectSimpleSourceClipName);
        mock.addParam(kParamFilterDownscale, kOfxParamTypeChoice, V{(double)OFX::eFilterDownscaleRows});
        mock.addParam(kParamTransform3x3Invert, kOfxParamTypeBoolean, V{0.});
        mock.addParam(kParamTransform3x3MotionBlur, kOfxParamTypeDouble, V{0.});
        mock.addParam(kParamTransform3x3DirectionalBlur, kOfxParamTypeBoolean, V{0.});
        mock.addParam(kParamShutter, kOfxParamTypeDouble, V{0.});
        mock.addParam(kParamShutterOffset, kOfxParamTypeChoice, V{0.});
        mock.addParam(kParamShutterCustomOffset, kOfxParamTypeDouble, V{0.});
        mock.addParam(kParamFilterType, kOfxParamTypeChoice, V{(double)OFX::eFilterCubic});
        mock.addParam(kParamFilterClamp, kOfxParamTypeBoolean, V{0.});
        mock.addParam(kParamFilterBlackOutside, kOfxParamTypeBoolean, V{0.});
        plugin.reset( new TestTransform( mock.handle() ) );
        for (const char* c : { kOfxImageEffectOutputClipName, kOfxImageEffectSimpleSourceClipName }) {
            mock.clips[c]->s[kOfxImageEffectPropComponents] = { kOfxImageComponentRGBA };
            mock.clips[c]->s[kOfxImageEffectPropPixelDepth] = { kOfxBitDepthFloat };
        }
    }

    void set(const char* name,
             double v) { mock.params.params[name]->value[0] = v; }
};

std::map<const void*, SxMock::Props*> gImages;

OfxStatus
clipGetImage(OfxImageClipHandle clip,
             OfxTime,
             const OfxRectD*,
             OfxPropertySetHandle* imageHandle)
{
    const auto it = gImages.find(clip);
    if ( it == gImages.end() ) {
        return kOfxStatFailed;
    }
    *imageHandle = it->second->handle();

    return kOfxStatOK;
}

int
neverAbort(OfxImageEffectHandle) { return 0; }

OfxStatus
clipGetRegionOfDefinition(OfxImageClipHandle,
                          OfxTime,
                          OfxRectD* bounds)
{
    *bounds = { 0., 0., (double)N, (double)N };

    return kOfxStatOK;
}

struct Image
{
    std::vector<float> data;
    SxMock::Props props;
    OfxRectI b;

    explicit Image(const OfxRectI& r)
        : data( (size_t)(r.x2 - r.x1) * (r.y2 - r.y1) * 4, 0.f )
        , b(r)
    {
        SxMock::setImageProps(props, data.data(), b, b, kOfxImageComponentRGBA, kOfxBitDepthFloat, kOfxImagePreMultiplied, "image");
    }
};

struct Scene
{
    const char* name;
    OFX::Matrix3x3 H; // output to source, in pixels
    int w; // the output window, w x w from (0, 0)
    bool blackOutside;
    double motionBlur; // source pixels per frame along x, 0 for none
    bool clamp = false; // Clamp (the filter's range clamp, Lanczos4 only: Cubic has no negative weights)
    int tiles = 1; // rendered as tiles x tiles render calls (a host's tiles), each of its own render window
};

// about the centre of the w x w window, onto the centre of the source: x' = N / 2 + M (x - w / 2)
OFX::Matrix3x3
about(const OFX::Matrix3x3& M,
      int w)
{
    const OFX::Matrix3x3 T1(1., 0., N / 2., 0., 1., N / 2., 0., 0., 1.);
    const OFX::Matrix3x3 T0(1., 0., -w / 2., 0., 1., -w / 2., 0., 0., 1.);

    return T1 * M * T0;
}

std::vector<Scene>
scenes()
{
    const double a = 20. * 3.14159265358979323846 / 180.;
    const OFX::Matrix3x3 rot1(std::cos(a), -std::sin(a), 0., std::sin(a), std::cos(a), 0., 0., 0., 1.);
    const OFX::Matrix3x3 rot(2. * std::cos(a), -2. * std::sin(a), 0., 2. * std::sin(a), 2. * std::cos(a), 0., 0., 0., 1.);
    // a keystone with Black Outside: the source's top edge shrunk to a third of its bottom edge, in the output
    const OFX::Matrix3x3 key(1., 0.4, 0., 0., 1., 0., 0., 2. / 512., 1.);

    const auto scale = [](double s) {
        return OFX::Matrix3x3(s, 0., 0., 0., s, 0., 0., 0., 1.);
    };
    const double b = 30. * 3.14159265358979323846 / 180.;
    const OFX::Matrix3x3 rot3(3. * std::cos(b), -3. * std::sin(b), 0., 3. * std::sin(b), 3. * std::cos(b), 0., 0., 0., 1.);
    // a translation by a fraction of a pixel, the window past the source's edges (where Rows (compat) repeats the edge)
    const OFX::Matrix3x3 shift(1., 0., N / 2. + 0.3 - 520., 0., 1., N / 2. - 0.2 - 520., 0., 0., 1.);

    return {
        { "downscale 1/3", about(scale(3.), 340), 340, false, 0. },
        { "perspective about 1/3", about(OFX::Matrix3x3(3., 0., 0., 0., 3., 0., 0.15 / 256., 0., 1.), 340), 340, false, 0. },
        { "rotation 20, downscale 1/2", about(rot, 512), 512, false, 0. },
        { "upscale 2", about(scale(0.5), 512), 512, false, 0. },
        { "keystone, Black Outside", about(key, 512), 512, true, 0. },
        { "rotation 20, downscale 1/2, motion blur", about(rot, 256), 256, false, 4. },
        { "downscale 1/2", about(scale(2.), 512), 512, false, 0. },
        { "downscale 1/2, Clamp", about(scale(2.), 512), 512, false, 0., true },
        { "downscale 1/3.7", about(scale(3.7), 276), 276, false, 0. },
        { "downscale 1/8", about(scale(8.), 128), 128, false, 0. },
        { "downscale 1/8, Clamp", about(scale(8.), 128), 128, false, 0., true },
        { "downscale 1/50", about(scale(50.), 20), 20, false, 0. },
        { "downscale 1/50, Clamp", about(scale(50.), 20), 20, false, 0., true },
        { "rotation 30, downscale 1/3", about(rot3, 340), 340, false, 0. },
        { "rotation 30, downscale 1/3, Clamp", about(rot3, 340), 340, false, 0., true },
        { "perspective about 1/3, Clamp", about(OFX::Matrix3x3(3., 0., 0., 0., 3., 0., 0.15 / 256., 0., 1.), 340), 340, false, 0., true },
        { "translation 0.3, -0.2, Black Outside", shift, 1040, true, 0. },
        // tiles: 16 render calls of 256 x 256 output pixels each
        { "rotation 20, 16 tiles of 256", about(rot1, 1024), 1024, false, 0., false, 4 },
        { "upscale 2, 16 tiles of 256", about(scale(0.5), 1024), 1024, false, 0., false, 4 },
        { "downscale 1/2, 16 tiles of 256", about(scale(2.), 1024), 1024, false, 0., false, 4 },
    };
}

const OFX::FilterEnum kFilters[] = { OFX::eFilterCubic, OFX::eFilterLanczos4 };
const char* const kFilterNames[] = { "Cubic", "Lanczos4" };
const OFX::FilterDownscaleEnum kModes[] = { OFX::eFilterDownscaleRows, OFX::eFilterDownscaleRowsCompat };
const char* const kModeNames[] = { "Rows", "Rows (compat)" };
const int kModeCount = (int)( sizeof(kModes) / sizeof(kModes[0]) );

void
render(Instance& in,
       const Scene& sc,
       OFX::FilterEnum filter,
       OFX::FilterDownscaleEnum mode,
       Image& src,
       Image& dst)
{
    gImages.clear();
    gImages[in.mock.clips[kOfxImageEffectOutputClipName].get()] = &dst.props;
    gImages[in.mock.clips[kOfxImageEffectSimpleSourceClipName].get()] = &src.props;
    in.plugin->inverse = sc.H;
    in.plugin->moveX = sc.motionBlur;
    in.set(kParamFilterType, filter);
    in.set(kParamFilterDownscale, mode);
    in.set(kParamFilterBlackOutside, sc.blackOutside ? 1. : 0.);
    in.set(kParamFilterClamp, sc.clamp ? 1. : 0.);
    in.set(kParamTransform3x3MotionBlur, sc.motionBlur ? 1. : 0.);
    in.set(kParamShutter, sc.motionBlur ? 1. : 0.);
    const int t = (std::max)(1, sc.tiles);
    for (int ty = 0; ty < t; ++ty) {
        for (int tx = 0; tx < t; ++tx) {
            OFX::RenderArguments args = OFX::RenderArguments();
            args.time = 0.;
            args.renderScale.x = args.renderScale.y = 1.;
            args.renderWindow = { dst.b.x1 + (dst.b.x2 - dst.b.x1) * tx / t, dst.b.y1 + (dst.b.y2 - dst.b.y1) * ty / t,
                                  dst.b.x1 + (dst.b.x2 - dst.b.x1) * (tx + 1) / t, dst.b.y1 + (dst.b.y2 - dst.b.y1) * (ty + 1) / t };
            args.fieldToRender = OFX::eFieldNone;
            args.renderQualityDraft = false;
            static_cast<OFX::ImageEffect&>(*in.plugin).render(args);
        }
    }
}

// a sum of sinusoids across the band, alpha 1
void
fill(Image& src)
{
    const double w[4][4] = { { 0.013, 0.007, 0.3, 0.2 }, { 0.11, -0.05, 1.1, 0.1 }, { 0.31, 0.23, 2.0, 0.05 }, { -0.42, 0.37, 0.7, 0.03 } };
    for (int y = 0; y < N; ++y) {
        for (int x = 0; x < N; ++x) {
            double v = 0.5;
            for (const auto& s : w) {
                v += s[3] * std::cos(2. * 3.14159265358979323846 * ( s[0] * (x + 0.5) + s[1] * (y + 0.5) ) + s[2]);
            }
            float* p = &src.data[( (size_t)y * N + x ) * 4];
            p[0] = (float)v;
            p[1] = (float)(1. - v);
            p[2] = (float)(0.5 * v);
            p[3] = 1.f;
        }
    }
}

double
now()
{
    return std::chrono::duration<double>( std::chrono::steady_clock::now().time_since_epoch() ).count();
}

void
speed(Instance& in,
      Image& src,
      int rounds)
{
    const std::vector<Scene> sc = scenes();
    std::vector<std::vector<double> > t( sc.size() * 2 * kModeCount );
    for (int r = 0; r < rounds; ++r) {
        for (size_t i = 0; i < sc.size(); ++i) {
            for (int fi = 0; fi < 2; ++fi) {
                Image dst( { 0, 0, sc[i].w, sc[i].w } );
                for (int mi = 0; mi < kModeCount; ++mi) {
                    const int m = (mi + r) % kModeCount; // the modes' order rotates every round
                    const double t0 = now();
                    render(in, sc[i], kFilters[fi], kModes[m], src, dst);
                    t[(i * 2 + fi) * kModeCount + m].push_back( (now() - t0) * 1e3 );
                }
            }
        }
    }
    std::printf("speed;scene;filter;mode;median_ms;min_ms;max_ms;rounds\n");
    for (size_t i = 0; i < sc.size(); ++i) {
        for (int fi = 0; fi < 2; ++fi) {
            for (int m = 0; m < kModeCount; ++m) {
                std::vector<double> s = t[(i * 2 + fi) * kModeCount + m];
                std::sort( s.begin(), s.end() );
                std::printf("speed;%s;%s;%s;%.3f;%.3f;%.3f;%d\n", sc[i].name, kFilterNames[fi], kModeNames[m], s[s.size() / 2], s.front(),
                            s.back(), rounds);
            }
        }
    }
}

void
hash(Instance& in,
     Image& src)
{
    std::printf("hash;scene;filter;mode;hash\n");
    for (const Scene& sc : scenes()) {
        for (int fi = 0; fi < 2; ++fi) {
            for (int m = 0; m < kModeCount; ++m) {
                Image dst( { 0, 0, sc.w, sc.w } );
                render(in, sc, kFilters[fi], kModes[m], src, dst);
                std::uint64_t h = 1469598103934665603ull; // FNV-1a
                const unsigned char* p = reinterpret_cast<const unsigned char*>( dst.data.data() );
                for (size_t i = 0; i < dst.data.size() * sizeof(float); ++i) {
                    h = (h ^ p[i]) * 1099511628211ull;
                }
                std::printf("hash;%s;%s;%s;%016llx\n", sc.name, kFilterNames[fi], kModeNames[m], (unsigned long long)h);
            }
        }
    }
}
} // namespace

int
main(int argc,
     char** argv)
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    static OfxImageEffectSuiteV1 es = *OFX::Private::gEffectSuite;
    es.clipGetImage = clipGetImage;
    es.abort = neverAbort;
    es.clipGetRegionOfDefinition = clipGetRegionOfDefinition;
    OFX::Private::gEffectSuite = &es;
    Instance in;
    Image src( { 0, 0, N, N } );
    fill(src);
    if ( (argc >= 2) && (std::strcmp(argv[1], "speed") == 0) ) {
        speed(in, src, (argc >= 3) ? std::atoi(argv[2]) : 7);

        return 0;
    }
    if ( (argc >= 2) && (std::strcmp(argv[1], "hash") == 0) ) {
        hash(in, src);

        return 0;
    }
    std::fprintf(stderr, "usage: rows_bench speed [rounds] | hash\n");

    return 2;
}
