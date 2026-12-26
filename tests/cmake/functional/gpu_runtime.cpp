// functional_gpu_runtime: the GPU layer's device interface (ofxsGPU.h, doc/gpu-layer.md Sections 5 to 7 and 11) on a
// real device, Metal on Apple's platforms and OpenCL elsewhere (gpu_runtime_device.h), standing in for the host:
// - the kernels embedded by supportext_gpu_kernels() (the basic kernels and gpu_test_kernels.h): inlined, with
//   #line directives, their length and SHA-256;
// - the API of a render (ofxsGPUApiFromArgs), the "supported" properties of the descriptor and of an instance;
// - ofxsGPUCopyMaskMix, the two passes of a separable filter through a scratch buffer, the 2D gather and the pixel
//   functions, rendered through GPURender on the device and compared with the C++ reference build of the same
//   kernels (R12: relative 1e-5, absolute 1e-6, the same NaN and infinity class, one code value for 8 and 16 bits;
//   where a result cancels, within a bound of its terms' size, as in functional_gpu_reference); on a device that
//   flushes subnormals (ofxsGPUProbeSubnormals), the inputs leave subnormals out (R13);
// - the parameter blocks' layout and IEEE semantics on the device, and determinism (two renders, bit-identical);
// - the errors: an output that doesn't contain the window, a buffer smaller than its image's bounds, bad row bytes, a
//   build failure, an unknown kernel, an empty table, a scratch buffer above the allocation limit or whose size wraps,
//   an out-of-order OpenCL queue, a half-float image, a Metal texture render;
// - a render that fails after its first pass (nothing runs on Metal), and the program cache (one build per device
//   and source, a failed build remembered, a rebuild after the last unload); the OpenCL build options;
// - the submissions of the past renders, which the layer polls instead of registering a driver callback: kept,
//   released once finished, bounded, a failure logged at the next render, all released at the last unload.
// With --disabled (run with OFXS_GPU_DISABLE set), it checks that the layer declares and accepts no API instead.
// Without a device, or on a device that the layer refuses, it prints "SKIPPED: <why>", which ctest reports as
// skipped, or fails with SX_GPU_REQUIRE_DEVICE=1.
#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "MockHost.h"
#include "SxCheck.h"

#include "ofxsGPU.h"
#include "ofxsGPUBackend.h" // GPUDetail::programBuilds(), openCLBuildOptions(), the submissions: internal, for these tests
#include "ofxsMacros.h" // OVERRIDE

#include "ofxsGPUReference.h"
OFXS_GPU_REFERENCE_BEGIN
#include "gpu_test_kernels.h"
OFXS_GPU_REFERENCE_END

#include "gpu_runtime_device.h"

OFXS_GPU_DECLARE_KERNELS(sxGPUTestKernels)

namespace {
namespace R = OFX::GPUReference;
using OFX::GPUApiEnum;
using SxCheck::check;

constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

std::string
fmt(const char* f,
    double a,
    double b = 0.,
    double c = 0.)
{
    char s[256];
    std::snprintf(s, sizeof(s), f, a, b, c);

    return s;
}

// R12, or within bound of each other where a result cancels (both not NaN; infinite ones too where the bound is
// beyond the float range): the bound is a few ulp of the terms' size, which the caller gives
bool
close(float g,
      float c,
      double bound = 0.)
{
    if ( std::isnan(c) || std::isnan(g) ) {
        return std::isnan(c) && std::isnan(g);
    }
    const double tol = (std::max)( 1e-5 * std::fabs( (double)c ), 1e-6 ) + bound;
    if ( std::isinf(c) || std::isinf(g) ) {
        return (g == c) || (tol >= FLT_MAX);
    }

    return std::fabs( (double)g - (double)c ) <= tol;
}

template <class PIX>
bool
closeSample(PIX g,
            PIX c,
            double bound)
{
    if constexpr (std::is_same<PIX, float>::value) {
        return close(g, c, bound);
    } else {
        return std::abs( (int)g - (int)c ) <= 1;
    }
}

template <class PIX> constexpr int kMaxValue = std::is_same<PIX, float>::value ? 1 : (int)std::numeric_limits<PIX>::max();
template <class PIX> const char* depthName() { return sizeof(PIX) == 1 ? kOfxBitDepthByte : (sizeof(PIX) == 2 ? kOfxBitDepthShort : kOfxBitDepthFloat); }

unsigned
pick(int x,
     int y,
     int c,
     int seed)
{
    std::uint32_t h = 2166136261u;
    for (int v : { x, y, c, seed }) {
        h = (h ^ (std::uint32_t)v) * 16777619u;
        h ^= h >> 13;
    }

    return h;
}

bool gFlushes = false; // the device flushes subnormals: the inputs leave them out (R13)

template <class PIX>
PIX
poolSample(unsigned k)
{
    if constexpr (std::is_same<PIX, float>::value) {
        static const float pool[] = { 0.f, -0.f, 1e-40f, 1e-8f, 0.25f, 0.5f, 1.f, 1.5f, -0.5f, 2.f, 0.75f, 3e38f, FLT_MAX,
                                      -FLT_MAX, kInf, -kInf, kNaN, 0.3f, 1000.f, -7.5f };
        const float v = pool[k % std::size(pool)];

        return (gFlushes && v == 1e-40f) ? 0.125f : v;
    } else {
        const int m = kMaxValue<PIX>;
        const int pool[] = { 0, 1, 2, m / 3, m / 2, m - 1, m, m, 0, m / 5 };
        return (PIX)pool[k % std::size(pool)];
    }
}

// an image in host memory with two samples of row padding, and its copy in a device buffer, seen by the layer as an
// OFX::Image of the fake host whose data is the buffer
template <class PIX>
struct DeviceImage
{
    SxGPU::Device& dev;
    OfxRectI bounds;
    int n;
    int stride;
    std::vector<PIX> host;
    void* buffer;
    SxMock::Props props;
    std::unique_ptr<OFX::Image> image;

    DeviceImage(SxGPU::Device& d,
                const OfxRectI& b,
                int nComponents,
                int seed)
        : dev(d)
        , bounds(b)
        , n(nComponents)
        , stride( (std::max)(0, b.x2 - b.x1) * nComponents + 2 )
        , host( (std::size_t)stride * (std::size_t)(std::max)(1, b.y2 - b.y1), PIX() )
        , buffer(nullptr)
    {
        for (std::size_t i = 0; i < host.size(); ++i) {
            host[i] = (seed < 0) ? PIX() : poolSample<PIX>( pick( (int)i, 7, n, seed ) );
        }
        buffer = dev.newBuffer( host.size() * sizeof(PIX), host.data() );
        SxMock::setImageProps(props, buffer, b, b,
                              (n == 4) ? kOfxImageComponentRGBA : (n == 3) ? kOfxImageComponentRGB : kOfxImageComponentAlpha,
                              depthName<PIX>(), kOfxImageUnPreMultiplied, "img");
        props.i[kOfxImagePropRowBytes] = { stride * (int)sizeof(PIX) };
        image.reset( new OFX::Image( props.handle() ) );
    }

    ~DeviceImage() { dev.release(buffer); }
    DeviceImage(const DeviceImage&) = delete;
    DeviceImage& operator=(const DeviceImage&) = delete;

    std::vector<PIX> readBack() const
    {
        std::vector<PIX> v( host.size() );
        dev.read( buffer, v.size() * sizeof(PIX), v.data() );

        return v;
    }

    PIX at(const std::vector<PIX>& v, int x, int y, int c) const { return v[(std::size_t)(y - bounds.y1) * stride + (std::size_t)(x - bounds.x1) * n + c]; }
    const std::uint8_t* bytes() const { return reinterpret_cast<const std::uint8_t*>( host.data() ); }
    std::uint8_t* bytes() { return reinterpret_cast<std::uint8_t*>( host.data() ); }
    double maxAbs() const
    {
        double m = 0.;
        for (PIX v : host) {
            if ( std::isfinite( (double)v ) ) {
                m = (std::max)( m, std::fabs( (double)v ) );
            }
        }

        return m;
    }
};

OFX::RenderArguments
renderArgs(SxGPU::Device& dev,
           void* queue)
{
    OFX::RenderArguments a = OFX::RenderArguments();
    a.isEnabledOpenCLRender = (dev.api() == GPUApiEnum::eGPUApiOpenCL);
    a.isEnabledMetalRender = (dev.api() == GPUApiEnum::eGPUApiMetal);
    a.pOpenCLCmdQ = a.isEnabledOpenCLRender ? queue : nullptr;
    a.pMetalCmdQ = a.isEnabledMetalRender ? queue : nullptr;

    return a;
}

// the status of the GPUError that f throws, or 0
template <class F>
OfxStatus
statusOf(F f)
{
    try {
        f();
    } catch (const OFX::GPUError& e) {
        return e.status();
    }

    return 0;
}

// runs a group of checks: an unexpected GPUError (a kernel that doesn't build on this device, say) fails the group
// with its message instead of ending the program, so that the other groups still run
template <class F>
void
guarded(const char* group,
        F f)
{
    try {
        f();
    } catch (const OFX::GPUError& e) {
        check(false, std::string(group) + ": unexpected GPU error: " + e.what());
    }
}

void
checkEmbedding()
{
    const OFX::GPUKernelSource& k = OFX::GPUKernels::sxGPUTestKernels;
    const std::string text(k.text);
    check(text.size() == k.length, "supportext_gpu_kernels: the length is that of the text");
    check(std::strlen(k.sha256) == 64 && std::string(k.sha256).find_first_not_of("0123456789abcdef") == std::string::npos,
          "supportext_gpu_kernels: a SHA-256 in hexadecimal");
    check(text.find("#include \"ofxsGPUDialect.h\"") == std::string::npos && text.find("#include \"ofxsGPUBasics.h\"") == std::string::npos,
          "supportext_gpu_kernels: the quoted includes are inlined");
    check(text.find("#include \"ofxsGPUCompatCPP.h\"") != std::string::npos, "supportext_gpu_kernels: ofxsGPUCompatCPP.h is not inlined");
    check(text.find("#line 1 \"ofxsGPUBasics.h\"") != std::string::npos && text.find("#line 1 \"gpu_test_kernels.h\"") != std::string::npos,
          "supportext_gpu_kernels: #line directives name the inlined files");
    check(text.find("ofxsGPUMixValue(float tmp") == text.rfind("ofxsGPUMixValue(float tmp"), "supportext_gpu_kernels: each file once");
    check(text.find("#line 1 \"/") == std::string::npos && text.find(":\\") == std::string::npos, "supportext_gpu_kernels: no absolute path in the #line directives");
}

void
checkApis(SxGPU::Device& dev,
          SxMock::Effect& mock,
          OFX::ImageEffect& effect)
{
    const GPUApiEnum api = dev.api();
    OFX::RenderArguments none = OFX::RenderArguments();
    check(OFX::ofxsGPUApiFromArgs(none) == GPUApiEnum::eGPUApiNone, "a CPU render: no API");
    OFX::RenderArguments a = renderArgs( dev, dev.queue() );
    check(statusOf([&] { OFX::ofxsGPUApiFromArgs(a); }) == kOfxStatGPURenderFailed, "an API that no describe declared fails");
    {
        SxMock::Effect d(NULL);
        OFX::ImageEffectDescriptor desc( d.handle() );
        OFX::ofxsGPUDescribe(desc, OFX::GPUApiSet{GPUApiEnum::eGPUApiOpenCL, GPUApiEnum::eGPUApiMetal});
        const char* prop = (api == GPUApiEnum::eGPUApiMetal) ? kOfxImageEffectPropMetalRenderSupported : kOfxImageEffectPropOpenCLRenderSupported;
        const char* other = (api == GPUApiEnum::eGPUApiMetal) ? kOfxImageEffectPropOpenCLRenderSupported : kOfxImageEffectPropMetalRenderSupported;
        check(d.props.s[prop] == std::vector<std::string>{ "true" } && d.props.s.count(other) == 0,
              "ofxsGPUDescribe declares the API that this build has, and no other");
    }
    check(OFX::ofxsGPUApiFromArgs(a) == api, "the API that the host enabled");
    OFX::RenderArguments two = a;
    two.isEnabledOpenCLRender = two.isEnabledMetalRender = true;
    check(statusOf([&] { OFX::ofxsGPUApiFromArgs(two); }) == kOfxStatGPURenderFailed, "two APIs enabled fail");
    // as ofxGPURender.h has it: kOfxImageEffectPropMetalTextureEnabled 1 with kOfxImageEffectPropMetalEnabled 0
    OFX::RenderArguments tex = OFX::RenderArguments();
    tex.isEnabledMetalTextureRender = true;
    check(statusOf([&] { OFX::ofxsGPUApiFromArgs(tex); }) == kOfxStatGPURenderFailed, "a Metal texture render fails");
    const char* prop = (api == GPUApiEnum::eGPUApiMetal) ? kOfxImageEffectPropMetalRenderSupported : kOfxImageEffectPropOpenCLRenderSupported;
    OFX::ofxsGPUSetInstanceSupport( effect, OFX::GPUApiSet() );
    check(mock.props.s[prop] == std::vector<std::string>{ "false" }, "ofxsGPUSetInstanceSupport: a CPU-only instance");
    OFX::ofxsGPUSetInstanceSupport( effect, OFX::GPUApiSet{api} );
    check(mock.props.s[prop] == std::vector<std::string>{ "true" }, "ofxsGPUSetInstanceSupport: a GPU instance again");
}

// ofxsGPUCopyMaskMix on the device against the reference
template <class PIX, int nC>
void
checkCopy(SxGPU::Device& dev,
          const OFX::RenderArguments& args)
{
    const OfxRectI window = { -3, 2, 61, 37 };
    DeviceImage<PIX> src(dev, { 0, 0, 50, 40 }, nC, 1), orig(dev, { -5, 0, 64, 39 }, nC, 2), dst(dev, window, nC, -1);
    DeviceImage<float> mask(dev, window, 1, 3);
    int bad = 0;
    int cases = 0;
    for (int v = 0; v < 2 * 2 * 2 * 3 * 2; ++v) {
        const int boundary = v % 2, premult = (v / 2) % 2, domask = (v / 4) % 2, maskClamp = (v / 8) % 3, reference = (v / 24) % 2;
        for (float mix : { 1.f, 0.3f, 2.f }) {
            OfxsGPUCopyParams p;
            std::memset( &p, 0, sizeof(p) );
            OFX::GPUImage s( src.image.get() ), o( orig.image.get() ), m( domask ? mask.image.get() : nullptr ), d( dst.image.get() );
            p.srcDesc = s.desc();
            p.origDesc = o.desc();
            p.maskDesc = m.desc();
            p.dstDesc = d.desc();
            p.srcBoundary = boundary;
            p.mm.premult = premult;
            p.mm.premultChannel = 3;
            p.mm.premultRule = reference ? OFXS_GPU_PREMULT_RULE_REFERENCE : OFXS_GPU_PREMULT_RULE_LEGACY;
            p.mm.domask = domask;
            p.mm.maskClamp = maskClamp;
            p.mm.mixClamp = OFXS_GPU_MIX_CLAMP;
            p.mm.mix = mix;
            {
                OFX::GPURender render(dev.api(), args);
                render.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUCopyMaskMix", p, { s, o, m, OFX::ofxsGPUOutput(d) }, window );
            }
            const std::vector<PIX> g = dst.readBack();
            std::vector<PIX> ref( dst.host.size(), PIX() );
            R::forEachPixel(window, [&](int ix, int iy) {
                R::ofxsGPUCopyMaskMix( &p, src.bytes(), orig.bytes(), domask ? mask.bytes() : nullptr, reinterpret_cast<std::uint8_t*>( ref.data() ), ix, iy );
            });
            // the terms of the mix: M (2 |alpha| + 1), alpha at most |mix| (1 + FLT_MAX) with the mask's samples
            const double scale = (std::max)( src.maxAbs(), orig.maxAbs() ) * ( 2. * std::fabs(mix) * ( 1. + (std::min)( mask.maxAbs(), (double)FLT_MAX ) ) + 1. );
            for (int y = window.y1; y < window.y2; ++y) {
                for (int x = window.x1; x < window.x2; ++x) {
                    for (int c = 0; c < nC; ++c) {
                        const PIX gv = dst.at(g, x, y, c), rv = dst.at(ref, x, y, c);
                        if ( !closeSample( gv, rv, std::ldexp(scale, -22) ) ) {
                            if (++bad <= 5) {
                                std::printf( "FAIL copy %s %d: case %d mix %g (%d, %d) c %d: %.9g, reference %.9g\n", depthName<PIX>(), nC, v, mix, x, y, c,
                                             (double)gv, (double)rv );
                            }
                        }
                    }
                }
            }
            ++cases;
        }
    }
    check(bad == 0, fmt("ofxsGPUCopyMaskMix on the device, %g components, %g cases: ", nC, cases) + depthName<PIX>() + fmt(" (%g samples differ)", bad));
}

// the two passes of a separable filter, through a scratch buffer, and the 2D gather, against the reference; twice,
// bit-identical
void
checkFilters(SxGPU::Device& dev,
             const OFX::RenderArguments& args)
{
    const OfxRectI window = { 0, 0, 70, 45 };
    DeviceImage<float> src(dev, { 3, -2, 66, 40 }, 4, 11), dst(dev, window, 4, -1), dst2(dev, window, 4, -1);
    const std::vector<double> w = { 0.05, -0.1, 0.3, 0.5, 0.3, -0.1, 0.05 };
    const int radius = 3;
    const std::optional<OFX::GPUWeightTable> wt = OFX::ofxsGPUWeightTable(w);
    check(wt.has_value(), "ofxsGPUWeightTable");
    const std::vector<OfxsGPUWeight> table = wt ? wt->weights : std::vector<OfxsGPUWeight>();
    const float scaleUp = wt ? wt->scaleUp : 1.f;
    const OfxRectI& b = src.bounds;
    std::vector<OFX::GPUTapWeight> taps;
    for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 2; ++dx) {
            taps.push_back( { dx, dy, 0.04 + 0.01 * dx - 0.02 * dy } );
        }
    }
    const std::optional<OFX::GPUTapTable> tt = OFX::ofxsGPUTapTable(taps);
    check(tt.has_value(), "ofxsGPUTapTable");
    const std::vector<OfxsGPUTap> tapTable = tt ? tt->taps : std::vector<OfxsGPUTap>();
    const float tapScale = tt ? tt->scaleUp : 1.f;
    double sumW = 0.;
    for (double v : w) {
        sumW += std::fabs(v);
    }
    const double bound = 2. * table.size() * std::ldexp(src.maxAbs() * sumW * sumW, -40);

    // the source's bounds as the edge rectangle, and a larger one, whose rows outside the bounds are black
    for (const OfxRectI& edgeRect : { b, OfxRectI{ b.x1 - 2, b.y1 - 1, b.x2 + 3, b.y2 + 2 } })
    for (int edge : { OFXS_GPU_EDGE_BLACK, OFXS_GPU_EDGE_NEAREST }) {
        const OfxRectI passWindow = OFX::ofxsGPUSeparableFirstPass(window, edgeRect, src.bounds, radius, edge);
        OfxsGPUFilter1DParams h, vp;
        std::memset( &h, 0, sizeof(h) );
        std::memset( &vp, 0, sizeof(vp) );
        OfxsGPUGather2DParams gp;
        std::memset( &gp, 0, sizeof(gp) );
        std::vector<std::vector<float> > results;
        OfxsGPUImageDesc scratchDesc;
        for (int run = 0; run < 2; ++run) {
            {
            OFX::GPURender render(dev.api(), args); // submits its work when destroyed
            OFX::GPUImage s( src.image.get() ), d( dst.image.get() ), d2( dst2.image.get() );
            OFX::GPUBuffer scratch = render.scratch(passWindow, 4);
            OFX::GPUBuffer weights = render.upload( table.data(), table.size() );
            OFX::GPUBuffer tapBuf = render.upload( tapTable.data(), tapTable.size() );
            scratchDesc = scratch.desc();
            h.srcDesc = s.desc();
            h.dstDesc = scratch.desc();
            h.edgeRect = { edgeRect.x1, edgeRect.y1, edgeRect.x2, edgeRect.y2 };
            h.edge = edge;
            h.axis = 0;
            h.radius = radius;
            h.reduction = OFXS_GPU_REDUCE_SUM;
            h.scaleUp = scaleUp;
            vp = h;
            vp.srcDesc = scratch.desc();
            vp.dstDesc = d.desc();
            vp.edgeRect = { passWindow.x1, passWindow.y1, passWindow.x2, passWindow.y2 };
            vp.axis = 1;
            render.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUFilter1D", h, { s, weights, OFX::ofxsGPUOutput(scratch) }, passWindow );
            render.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUFilter1D", vp, { scratch, weights, OFX::ofxsGPUOutput(d) }, window );
            gp.srcDesc = s.desc();
            gp.dstDesc = d2.desc();
            gp.edgeRect = h.edgeRect;
            gp.edge = edge;
            gp.nTaps = (int)tapTable.size();
            gp.scaleUp = tapScale;
            render.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUGather2D", gp, { s, tapBuf, OFX::ofxsGPUOutput(d2) }, window );
            }
            results.push_back( dst.readBack() );
            results.push_back( dst2.readBack() );
        }
        check(std::memcmp( results[0].data(), results[2].data(), results[0].size() * sizeof(float) ) == 0 &&
              std::memcmp( results[1].data(), results[3].data(), results[1].size() * sizeof(float) ) == 0,
              fmt("the filters are deterministic on the device (edge %g, edge rectangle +%g)", edge, edgeRect.x2 - b.x2));
        // the reference: the same passes in host memory
        std::vector<float> scratchHost( (std::size_t)(std::max)(1, scratchDesc.rowStride * (scratchDesc.y2 - scratchDesc.y1)) );
        std::vector<float> ref( dst.host.size() ), ref2( dst2.host.size() );
        R::forEachPixel(passWindow, [&](int ix, int iy) {
            R::ofxsGPUFilter1D( &h, src.bytes(), table.data(), reinterpret_cast<std::uint8_t*>( scratchHost.data() ), ix, iy );
        });
        R::forEachPixel(window, [&](int ix, int iy) {
            R::ofxsGPUFilter1D( &vp, reinterpret_cast<const std::uint8_t*>( scratchHost.data() ), table.data(), reinterpret_cast<std::uint8_t*>( ref.data() ), ix, iy );
            R::ofxsGPUGather2D( &gp, src.bytes(), tapTable.data(), reinterpret_cast<std::uint8_t*>( ref2.data() ), ix, iy );
        });
        int bad = 0;
        int bad2 = 0;
        for (int y = window.y1; y < window.y2; ++y) {
            for (int x = window.x1; x < window.x2; ++x) {
                for (int c = 0; c < 4; ++c) {
                    const bool ok1 = close(dst.at(results[0], x, y, c), dst.at(ref, x, y, c), bound);
                    const bool ok2 = close(dst2.at(results[1], x, y, c), dst2.at(ref2, x, y, c), bound);
                    bad += !ok1;
                    bad2 += !ok2;
                    if ( (!ok1 || !ok2) && (bad + bad2 <= 3) ) {
                        std::printf("FAIL filters edge %d (%d, %d) c %d: 1D %.9g ref %.9g, 2D %.9g ref %.9g\n", edge, x, y, c,
                                    dst.at(results[0], x, y, c), dst.at(ref, x, y, c), dst2.at(results[1], x, y, c), dst2.at(ref2, x, y, c));
                    }
                }
            }
        }
        check(bad == 0, fmt("ofxsGPUFilter1D, two passes through a scratch buffer, on the device (edge %g, edge rectangle +%g, %g samples differ)", edge, edgeRect.x2 - b.x2, bad));
        check(bad2 == 0, fmt("ofxsGPUGather2D on the device (edge %g, edge rectangle +%g, %g samples differ)", edge, edgeRect.x2 - b.x2, bad2));
    }
}

// the pixel functions (sxGPUTestPixel) on the device against the reference
void
checkPixelFunctions(SxGPU::Device& dev,
                    const OFX::RenderArguments& args)
{
    const OfxRectI window = { 0, 0, 40, 30 };
    DeviceImage<float> src(dev, { 0, 0, 38, 30 }, 4, 21), mask(dev, window, 1, 22);
    DeviceImage<float> unp(dev, window, 4, -1), dst(dev, window, 4, -1), dst2(dev, window, 4, -1);
    int bad = 0;
    for (int v = 0; v < 2 * 3 * 2 * 3; ++v) {
        R::SxGPUPixelParams p;
        std::memset( &p, 0, sizeof(p) );
        OFX::GPUImage s( src.image.get() ), m( mask.image.get() ), u( unp.image.get() ), d( dst.image.get() ), d2( dst2.image.get() );
        p.srcDesc = s.desc();
        p.maskDesc = m.desc();
        p.unpDesc = u.desc();
        p.dstDesc = d.desc();
        p.dst2Desc = d2.desc();
        p.mm.premult = v % 2;
        p.mm.premultChannel = 3;
        p.mm.premultRule = ( (v / 2) % 3 == 2 ) ? OFXS_GPU_PREMULT_RULE_REFERENCE : OFXS_GPU_PREMULT_RULE_LEGACY;
        p.mm.premultInvert = ( (v / 2) % 3 == 1 );
        p.mm.domask = (v / 6) % 2;
        p.mm.mixClamp = (v / 12) % 3;
        p.mm.mix = 0.3f;
        {
            OFX::GPURender render(dev.api(), args);
            render.launch( OFX::GPUKernels::sxGPUTestKernels, "sxGPUTestPixel", p,
                           { s, m, OFX::ofxsGPUOutput(u), OFX::ofxsGPUOutput(d), OFX::ofxsGPUOutput(d2) }, window );
        }
        std::vector<float> ru( unp.host.size() ), rd( dst.host.size() ), rd2( dst2.host.size() );
        R::forEachPixel(window, [&](int ix, int iy) {
            R::sxGPUTestPixel( &p, src.bytes(), mask.bytes(), reinterpret_cast<std::uint8_t*>( ru.data() ), reinterpret_cast<std::uint8_t*>( rd.data() ),
                               reinterpret_cast<std::uint8_t*>( rd2.data() ), ix, iy );
        });
        const std::vector<float> gu = unp.readBack(), gd = dst.readBack(), gd2 = dst2.readBack();
        // the unpremultiplied values reach |x| / FLT_EPSILON; the mix's terms that size times 2 |mix| (1 + FLT_MAX) + 1
        const double scale = src.maxAbs() / FLT_EPSILON * (2. * 0.3 * (1. + FLT_MAX) + 1.);
        for (int y = window.y1; y < window.y2; ++y) {
            for (int x = window.x1; x < window.x2; ++x) {
                for (int c = 0; c < 4; ++c) {
                    const bool ok = close( unp.at(gu, x, y, c), unp.at(ru, x, y, c) ) && close( dst.at(gd, x, y, c), dst.at(rd, x, y, c), std::ldexp(scale, -22) ) &&
                                    close( dst2.at(gd2, x, y, c), dst2.at(rd2, x, y, c), std::ldexp(scale, -22) );
                    if ( !ok && (++bad <= 5) ) {
                        std::printf("FAIL pixel functions case %d (%d, %d) c %d: unp %.9g/%.9g dst %.9g/%.9g dst2 %.9g/%.9g\n", v, x, y, c,
                                    unp.at(gu, x, y, c), unp.at(ru, x, y, c), dst.at(gd, x, y, c), dst.at(rd, x, y, c), dst2.at(gd2, x, y, c), dst2.at(rd2, x, y, c));
                    }
                }
            }
        }
    }
    check(bad == 0, fmt("the pixel functions on the device (%g samples differ)", bad));
}

// the subnormal probe, IEEE semantics and the parameter blocks' layout on the device; the results go to float images
// of the test, read back as ints where the kernels write ints
void
checkDeviceSemantics(SxGPU::Device& dev,
                     const OFX::RenderArguments& args)
{
    const float probeIn[] = { 1e-40f, 1.f, 1e-20f, 1e-20f };
    const float values[] = { 0.f, 1.f, -1.f, 1.f + std::ldexp(1.f, -12) };
    DeviceImage<float> probeOut(dev, { 0, 0, 3, 1 }, 1, -1), ieeeOut(dev, { 0, 0, 7, 1 }, 1, -1);
    DeviceImage<float> ints(dev, { 0, 0, 192, 1 }, 1, -1), floats(dev, { 0, 0, 12, 1 }, 1, -1);
    std::vector<int> fields(64);
    for (int i = 0; i < 64; ++i) {
        fields[i] = 1000 + i;
    }
    OfxsGPUCopyParams cp;
    OfxsGPUFilter1DParams fp;
    OfxsGPUGather2DParams gp;
    std::memcpy( &cp, fields.data(), sizeof(cp) );
    std::memcpy( &fp, fields.data(), sizeof(fp) );
    std::memcpy( &gp, fields.data(), sizeof(gp) );
    cp.mm.mix = 0.5f;
    fp.scaleUp = 1.25f;
    gp.scaleUp = 2.75f;
    std::string name;
    {
        OFX::GPURender r(dev.api(), args);
        name = r.deviceName();
        OFX::GPUBuffer in = r.upload(probeIn, 4);
        OFX::GPUBuffer vals = r.upload(values, 4);
        OFX::GPUImage po( probeOut.image.get() ), io( ieeeOut.image.get() ), ii( ints.image.get() ), fi( floats.image.get() );
        OfxsGPUProbeParams pp;
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUProbeSubnormals", pp, { in, po }, OfxRectI{ 0, 0, 1, 1 } );
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "sxGPUTestIEEE", pp, { vals, io }, OfxRectI{ 0, 0, 1, 1 } );
        // the launch writes the window: fields 0 to 3 are 1000 to 1003
        const OfxRectI w = { 1000, 1001, 1002, 1003 };
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "sxGPUTestLayoutCopy", cp, { ii, fi }, w );
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "sxGPUTestLayoutFilter1D", fp, { ii, fi }, w );
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "sxGPUTestLayoutGather2D", gp, { ii, fi }, w );
    }
    int pr[3] = { 0, 0, 0 };
    int ir[7] = { 0 };
    std::vector<int> ib(192);
    std::memcpy( pr, probeOut.readBack().data(), sizeof(pr) );
    std::memcpy( ir, ieeeOut.readBack().data(), sizeof(ir) );
    std::memcpy( ib.data(), ints.readBack().data(), ib.size() * sizeof(int) );
    const std::vector<float> fb = floats.readBack();
    gFlushes = !pr[0] || !pr[1] || !pr[2];
    std::printf( "device: %s (%s), subnormal probe %d %d %d: %s\n", name.c_str(), (dev.api() == GPUApiEnum::eGPUApiMetal) ? "Metal" : "OpenCL",
                 pr[0], pr[1], pr[2], gFlushes ? "flushes subnormals" : "keeps subnormals" );
    static const char* what[] = {
        "0 / 0 is NaN", "1 / 0 and -1 / 0 are +inf and -inf", "comparisons with NaN", "copysign on zeros",
        "fma is exact", "isfinite and isinf", "0 inf and inf - inf are NaN",
    };
    for (int i = 0; i < 7; ++i) {
        check(ir[i] == 1, std::string("IEEE semantics on the device (no fast math): ") + what[i]);
    }
    const int nInts[] = { (int)sizeof(cp) / 4 - 1, (int)sizeof(fp) / 4 - 1, (int)sizeof(gp) / 4 - 1 };
    for (int b = 0; b < 3; ++b) {
        bool ok = true;
        for (int i = 0; i < nInts[b]; ++i) {
            ok = ok && (ib[64 * b + i] == 1000 + i);
        }
        check(ok, fmt("parameter block %g on the device: its int fields read back in order", b));
    }
    check(fb[0] == 0.5f && fb[4] == 1.25f && fb[8] == 2.75f, "parameter blocks on the device: the float fields read back");
}

void
checkErrors(SxGPU::Device& dev,
            const OFX::RenderArguments& args)
{
    DeviceImage<float> src(dev, { 0, 0, 16, 16 }, 4, 31), dst(dev, { 0, 0, 16, 16 }, 4, -1);
    OfxsGPUCopyParams p;
    std::memset( &p, 0, sizeof(p) );
    check(statusOf([&] {
        OFX::GPURender r(dev.api(), args);
        OFX::GPUImage s( src.image.get() ), d( dst.image.get() );
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUCopyMaskMix", p, { s, OFX::GPUImage(nullptr), OFX::GPUImage(nullptr), OFX::ofxsGPUOutput(d) },
                  OfxRectI{ 0, 0, 17, 16 } );
    }) == kOfxStatGPURenderFailed, "an output whose bounds don't contain the window fails");
    // an image whose bounds need more than its buffer holds
    SxMock::Props big = src.props;
    big.i[kOfxImagePropBounds] = { 0, 0, 16, 40 };
    OFX::Image bigImage( big.handle() );
    check(statusOf([&] {
        OFX::GPURender r(dev.api(), args);
        OFX::GPUImage s(&bigImage), d( dst.image.get() );
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUCopyMaskMix", p, { s, OFX::GPUImage(nullptr), OFX::GPUImage(nullptr), OFX::ofxsGPUOutput(d) },
                  OfxRectI{ 0, 0, 16, 16 } );
    }) == kOfxStatGPURenderFailed, "a buffer smaller than its image's bounds fails");
    SxMock::Props half = src.props;
    half.s[kOfxImageEffectPropPixelDepth] = { kOfxBitDepthHalf };
    OFX::Image halfImage( half.handle() );
    check(statusOf([&] { OFX::GPUImage h(&halfImage); }) == kOfxStatGPURenderFailed, "a half-float image fails");
    static const char bad[] = "this is not a kernel";
    const OFX::GPUKernelSource badSource = { bad, sizeof(bad) - 1, "0000000000000000000000000000000000000000000000000000000000000bad" };
    for (int i = 0; i < 2; ++i) {
        check(statusOf([&] {
            OFX::GPURender r(dev.api(), args);
            OFX::GPUImage s( src.image.get() ), d( dst.image.get() );
            r.launch( badSource, "ofxsGPUCopyMaskMix", p, { s, OFX::GPUImage(nullptr), OFX::GPUImage(nullptr), OFX::ofxsGPUOutput(d) }, OfxRectI{ 0, 0, 16, 16 } );
        }) == kOfxStatGPURenderFailed, i ? "a build failure is remembered" : "a build failure fails");
    }
    check(statusOf([&] {
        OFX::GPURender r(dev.api(), args);
        r.scratch(OfxRectI{ 0, 0, 1 << 20, 1 << 20 }, 4);
    }) == kOfxStatGPUOutOfMemory, "a scratch buffer above the allocation limit: out of memory");
    // 4 x 1073758207 x 4294901765 bytes is 2^64 + 589804: the size must not wrap to a small buffer
    check(statusOf([&] {
        OFX::GPURender r(dev.api(), args);
        r.scratch(OfxRectI{ 0, std::numeric_limits<int>::min(), 1073758207, 2147418117 }, 1);
    }) == kOfxStatGPUOutOfMemory, "a scratch buffer whose size wraps in 64 bits: out of memory");
    for (int rowBytes : { 16 * 4 * 4 + 1, -16 * 4 * 4 }) {
        SxMock::Props badRows = src.props;
        badRows.i[kOfxImagePropRowBytes] = { rowBytes };
        OFX::Image badRowsImage( badRows.handle() );
        check(statusOf([&] { OFX::GPUImage b(&badRowsImage); }) == kOfxStatGPURenderFailed,
              fmt("row bytes %g, not a positive multiple of the sample size, fail", rowBytes));
    }
    check(statusOf([&] {
        OFX::GPURender r(dev.api(), args);
        OFX::GPUImage s( src.image.get() ), d( dst.image.get() );
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "sxGPUNoSuchKernel", p, { s, OFX::GPUImage(nullptr), OFX::GPUImage(nullptr), OFX::ofxsGPUOutput(d) },
                  OfxRectI{ 0, 0, 16, 16 } );
    }) == kOfxStatGPURenderFailed, "a kernel that the source doesn't have fails");
    check(statusOf([&] {
        OFX::GPURender r(dev.api(), args);
        const OfxsGPUWeight w = { 1.f, 0.f };
        r.upload(&w, 0);
    }) == kOfxStatGPURenderFailed, "an empty table fails");
    if ( dev.outOfOrderQueue() ) {
        const OFX::RenderArguments ooo = renderArgs( dev, dev.outOfOrderQueue() );
        check(statusOf([&] { OFX::GPURender r(dev.api(), ooo); }) == kOfxStatGPURenderFailed, "an out-of-order OpenCL queue fails");
    }
    check(statusOf([&] {
        OFX::RenderArguments noQueue = args;
        noQueue.pOpenCLCmdQ = noQueue.pMetalCmdQ = nullptr;
        OFX::GPURender r(dev.api(), noQueue);
    }) == kOfxStatGPURenderFailed, "no queue fails");
}

// a render that fails after a first pass: on Metal, nothing of it runs (the command buffer is not committed); on
// OpenCL the first pass, already enqueued, runs (Section 6.6). And the program cache: one build per device and source,
// a failed build remembered, a rebuild after the last unload.
void
checkFailedRenderAndCache(SxGPU::Device& dev,
                          const OFX::RenderArguments& args)
{
    DeviceImage<float> src(dev, { 0, 0, 16, 16 }, 4, 31), dst(dev, { 0, 0, 16, 16 }, 4, -1), smallImg(dev, { 0, 0, 4, 4 }, 4, -1);
    OfxsGPUCopyParams p;
    std::memset( &p, 0, sizeof(p) );
    for (int how = 0; how < 2; ++how) {
        const OfxStatus st = statusOf([&] {
            OFX::GPURender r(dev.api(), args);
            OFX::GPUImage s( src.image.get() ), d( dst.image.get() ), sm( smallImg.image.get() );
            p.srcDesc = s.desc();
            p.dstDesc = d.desc();
            p.mm.mix = 1.f;
            p.mm.mixClamp = OFXS_GPU_MIX_CLAMP;
            r.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUCopyMaskMix", p, { s, OFX::GPUImage(nullptr), OFX::GPUImage(nullptr), OFX::ofxsGPUOutput(d) },
                      OfxRectI{ 0, 0, 16, 16 } );
            if (how == 0) {
                // the second pass fails in the layer: its output doesn't contain the window
                r.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUCopyMaskMix", p, { s, OFX::GPUImage(nullptr), OFX::GPUImage(nullptr), OFX::ofxsGPUOutput(sm) },
                          OfxRectI{ 0, 0, 16, 16 } );
            } else {
                r.scratch(OfxRectI{ 0, 0, 1 << 20, 1 << 20 }, 4); // a later allocation fails
            }
        });
        check(st != 0, fmt("a render that fails after its first pass (case %g) fails", how));
        const std::vector<float> g = dst.readBack();
        const bool ran = std::any_of(g.begin(), g.end(), [](float v) { return v != 0.f; });
        if (dev.api() == GPUApiEnum::eGPUApiMetal) {
            check(!ran, fmt("Metal: nothing of a failed render runs (case %g)", how));
        } else {
            std::printf("OpenCL: the first pass of a failed render (case %d) %s\n", how, ran ? "ran, as Section 6.6 says" : "did not run");
        }
    }
    const unsigned long b0 = OFX::GPUDetail::programBuilds();
    {
        OFX::GPURender r(dev.api(), args);
        OFX::GPUImage s( src.image.get() ), d( dst.image.get() );
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUCopyMaskMix", p, { s, OFX::GPUImage(nullptr), OFX::GPUImage(nullptr), OFX::ofxsGPUOutput(d) },
                  OfxRectI{ 0, 0, 16, 16 } );
    }
    check(OFX::GPUDetail::programBuilds() == b0, "the program cache: no second build of a source on a device");
    static const char bad[] = "this is not a kernel either";
    const OFX::GPUKernelSource badSource = { bad, sizeof(bad) - 1, "00000000000000000000000000000000000000000000000000000000000bad02" };
    for (int i = 0; i < 2; ++i) {
        statusOf([&] {
            OFX::GPURender r(dev.api(), args);
            OFX::GPUImage s( src.image.get() ), d( dst.image.get() );
            r.launch( badSource, "ofxsGPUCopyMaskMix", p, { s, OFX::GPUImage(nullptr), OFX::GPUImage(nullptr), OFX::ofxsGPUOutput(d) }, OfxRectI{ 0, 0, 16, 16 } );
        });
    }
    check(OFX::GPUDetail::programBuilds() == b0 + 1, "the program cache: a failed build is remembered, not tried again");
    // the last unload releases the cache; the next render builds again
    OFX::ofxsGPUUnload();
    OFX::ofxsGPULoad();
    check(statusOf([&] {
        OFX::GPURender r(dev.api(), args);
        OFX::GPUImage s( src.image.get() ), d( dst.image.get() );
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUCopyMaskMix", p, { s, OFX::GPUImage(nullptr), OFX::GPUImage(nullptr), OFX::ofxsGPUOutput(d) },
                  OfxRectI{ 0, 0, 16, 16 } );
    }) == 0 && OFX::GPUDetail::programBuilds() == b0 + 2, "a render after the last unload and a new load builds the program again");
#ifndef __APPLE__
    const std::string options = OFX::GPUDetail::openCLBuildOptions();
    bool relaxed = false;
    for (const char* o : { "-cl-no-signed-zeros", "-cl-mad-enable", "-cl-unsafe-math-optimizations", "-cl-fast-relaxed-math", "-cl-finite-math-only" }) {
        relaxed = relaxed || (options.find(o) != std::string::npos);
    }
    check(!relaxed && options.find("-cl-std=CL1.2") != std::string::npos, "the OpenCL build options name no relaxed-math option: " + options);
#endif
}

// the submissions of the past renders, which replace a driver callback (doc/gpu-layer.md, Section 7): a render keeps
// its submission, and the next render polls them without waiting for those still queued, releases the finished ones
// and logs a failed one; at most Submissions::kMax are kept; the last ofxsGPUUnload() releases them all without
// waiting. The failed and the queued submissions are the device's stand-ins (gpu_runtime_device.h)
void
checkSubmissions(SxGPU::Device& dev,
                 const OFX::RenderArguments& args)
{
    using OFX::GPUDetail::pendingSubmissions;
    const std::size_t kMax = OFX::GPUDetail::Submissions<int>::kMax;
    DeviceImage<float> src(dev, { 0, 0, 16, 16 }, 4, 31), dst(dev, { 0, 0, 16, 16 }, 4, -1);
    OfxsGPUCopyParams p;
    std::memset( &p, 0, sizeof(p) );
    const auto render = [&] {
        OFX::GPURender r(dev.api(), args);
        OFX::GPUImage s( src.image.get() ), d( dst.image.get() );
        p.srcDesc = s.desc();
        p.dstDesc = d.desc();
        p.mm.mix = 1.f;
        p.mm.mixClamp = OFXS_GPU_MIX_CLAMP;
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUCopyMaskMix", p, { s, OFX::GPUImage(nullptr), OFX::GPUImage(nullptr), OFX::ofxsGPUOutput(d) },
                  OfxRectI{ 0, 0, 16, 16 } );
    };
    const auto kept = [] { return static_cast<double>( pendingSubmissions() ); };
    render();
    dst.readBack(); // (waits for the render)
    render();
    // (a render's own submission is released at once if its kernel has already completed)
    check(pendingSubmissions() <= 1, fmt("a render releases the finished submissions (%g kept)", kept()));
    dst.readBack();

    // at most Submissions::kMax are kept: past it, the oldest are released (submissions that stay queued)
    for (std::size_t i = 0; i < kMax + 6; ++i) {
        OFX::GPUDetail::keepSubmission( dev.fakeSubmission(false, nullptr) );
    }
    check(pendingSubmissions() == kMax, fmt("at most Submissions::kMax submissions are kept (%g)", kept()));
    // the last unload releases every submission, the queued ones too, and waits for no queue (no command waits on
    // these stand-ins, OpenCL user events: releasing them is defined)
    OFX::ofxsGPUUnload();
    check(pendingSubmissions() == 0, fmt("the last ofxsGPUUnload() releases every submission, queued ones too (%g kept)", kept()));
    OFX::ofxsGPULoad();

    // a failed submission is logged at the next render, once, and released
    std::string key;
    void* failed = dev.fakeSubmission(true, &key);
    check(failed != nullptr && !OFX::GPUDetail::loggedOnce(key), "a failed submission, not logged yet: " + key);
    OFX::GPUDetail::keepSubmission(failed);
    render();
    check(OFX::GPUDetail::loggedOnce(key), "a failed submission is logged at the next render: " + key);
    check(pendingSubmissions() <= 1, fmt("the failed submission is released (%g kept)", kept()));
    dst.readBack();
}

class TestEffect
    : public OFX::ImageEffect
{
public:
    explicit TestEffect(OfxImageEffectHandle handle)
        : OFX::ImageEffect(handle)
    {
    }

private:
    void render(const OFX::RenderArguments& /*args*/) OVERRIDE {}
};
} // namespace

int
main(int argc,
     char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0); // (a crash keeps the checks before it in the log)
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;

    if ( (argc > 1) && (std::string(argv[1]) == "--disabled") ) {
        // run with OFXS_GPU_DISABLE=1 (or a list of every API that this build has)
        check(OFX::ofxsGPUAvailable(OFX::GPUApiSet{GPUApiEnum::eGPUApiOpenCL, GPUApiEnum::eGPUApiMetal, GPUApiEnum::eGPUApiCUDA}).empty(),
              "OFXS_GPU_DISABLE: no API available");
        SxMock::Effect d(NULL);
        OFX::ImageEffectDescriptor desc( d.handle() );
        OFX::ofxsGPUDescribe(desc, OFX::GPUApiSet{GPUApiEnum::eGPUApiOpenCL, GPUApiEnum::eGPUApiMetal});
        check(d.props.s.count(kOfxImageEffectPropOpenCLRenderSupported) == 0 && d.props.s.count(kOfxImageEffectPropMetalRenderSupported) == 0,
              "OFXS_GPU_DISABLE: ofxsGPUDescribe declares no API");
        OFX::RenderArguments a = OFX::RenderArguments();
        a.isEnabledMetalRender = true;
        check(statusOf([&] { OFX::ofxsGPUApiFromArgs(a); }) == kOfxStatGPURenderFailed, "OFXS_GPU_DISABLE: an enabled API fails");

        return SxCheck::summary("gpu runtime, disabled");
    }

    // no device, or one that the layer refuses: a skip, or a failure with SX_GPU_REQUIRE_DEVICE=1 (the Linux x86-64
    // CI job, which installs PoCL). A check that failed before (the embedding's, the refusal's) fails the test: ctest
    // reports a test whose output matches "SKIPPED: " as skipped whatever its exit status
    const auto noDevice = [](const std::string& why) {
        const char* require = std::getenv("SX_GPU_REQUIRE_DEVICE");
        if ( require && (std::string(require) == "1") ) {
            std::printf("FAIL: no GPU device, and SX_GPU_REQUIRE_DEVICE=1: %s\n", why.c_str());

            return 1;
        }
        std::printf(SxCheck::gFailures ? "no GPU device test, after failed checks: %s\n" : "SKIPPED: %s\n", why.c_str());

        return SxCheck::summary("gpu runtime");
    };
    // SX_GPU_EXPECT_REFUSAL=<text> (the arm64 CI job: CL_FP_CORRECTLY_ROUNDED_DIVIDE_SQRT): a device must open, and the
    // layer must refuse it with a reason that contains the text
    const char* expectEnv = std::getenv("SX_GPU_EXPECT_REFUSAL");
    const std::string expectRefusal = expectEnv ? expectEnv : "";
    checkEmbedding();
    std::string why;
    std::unique_ptr<SxGPU::Device> dev = SxGPU::openDevice(&why);
    if (!dev) {
        check(expectRefusal.empty(), "SX_GPU_EXPECT_REFUSAL: a device opens (" + why + ")");

        return noDevice(why);
    }
    OFX::ofxsGPULoad();
    {
        // a device without what the kernels need (Section 6.3: the full profile, OpenCL C 1.2, correctly rounded
        // division and square root; PoCL's aarch64 CPU device has no correctly rounded division): every render fails
        // with kOfxStatGPURenderFailed, and the host renders on the CPU
        const OFX::RenderArguments probeArgs = renderArgs( *dev, dev->queue() );
        std::string refused;
        const OfxStatus st = statusOf([&] {
            try {
                OFX::GPURender r(dev->api(), probeArgs);
            } catch (const OFX::GPUError& e) {
                refused = e.what();
                throw;
            }
        });
        if (st != 0) {
            check(st == kOfxStatGPURenderFailed, "a device that the layer refuses: its renders fail with kOfxStatGPURenderFailed");
            check(refused.find(expectRefusal) != std::string::npos, "SX_GPU_EXPECT_REFUSAL: the reason contains " + expectRefusal);
            dev.reset();
            OFX::ofxsGPUUnload();

            return noDevice("the layer refuses the device: " + refused);
        }
        check(expectRefusal.empty(), "SX_GPU_EXPECT_REFUSAL: the layer refuses the device");
    }
    guarded("the render arguments", [&] {
        SxMock::Effect mock(NULL);
        mock.addClip(kOfxImageEffectOutputClipName);
        TestEffect effect( mock.handle() );
        checkApis(*dev, mock, effect);
    });
    const OFX::RenderArguments args = renderArgs( *dev, dev->queue() );
    // the first render builds the program (the time is printed for the design document's record, Section 13)
    const auto t0 = std::chrono::steady_clock::now();
    guarded("the device semantics", [&] { checkDeviceSemantics(*dev, args); });
    std::printf( "first render, with the program build: %.0f ms\n",
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() );
    guarded("ofxsGPUCopyMaskMix, 8 bits", [&] { checkCopy<unsigned char, 4>(*dev, args); });
    guarded("ofxsGPUCopyMaskMix, 16 bits", [&] { checkCopy<unsigned short, 1>(*dev, args); });
    guarded("ofxsGPUCopyMaskMix, float RGBA", [&] { checkCopy<float, 4>(*dev, args); });
    guarded("ofxsGPUCopyMaskMix, float RGB", [&] { checkCopy<float, 3>(*dev, args); });
    guarded("the filters", [&] { checkFilters(*dev, args); });
    guarded("the pixel functions", [&] { checkPixelFunctions(*dev, args); });
    guarded("the errors", [&] { checkErrors(*dev, args); });
    guarded("a failed render and the program cache", [&] { checkFailedRenderAndCache(*dev, args); });
    guarded("the submissions of the past renders", [&] { checkSubmissions(*dev, args); });
    OFX::ofxsGPUUnload();

    return SxCheck::summary("gpu runtime");
}
