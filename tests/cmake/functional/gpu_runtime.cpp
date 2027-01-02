// functional_gpu_runtime: the GPU layer's device interface (ofxsGPU.h, doc/gpu-layer.md Sections 5 to 7 and 11) on a
// real device, Metal on Apple's platforms, OpenCL elsewhere, or CUDA (gpu_runtime_device.h: the device is that of the
// file linked), standing in for the host:
// - the kernels embedded by supportext_gpu_kernels() (the basic kernels and gpu_test_kernels.h): inlined, with
//   #line directives, their length and SHA-256;
// - the API of a render (ofxsGPUApiFromArgs), the "supported" properties of the descriptor (an instance's:
//   functional_gpu_decision);
// - ofxsGPUCopyMaskMix, the two passes of a separable filter through a scratch buffer, the 2D gather and the pixel
//   functions, rendered through GPURender on the device and compared with the C++ reference build of the same
//   kernels (R12: relative 1e-5, absolute 1e-6, the same NaN and infinity class, one code value for 8 and 16 bits;
//   where a result cancels, within a bound of the size of its terms at that sample, as in functional_gpu_reference
//   (gpu_compare.h), with the samples so accepted printed); on a device that flushes subnormals
//   (ofxsGPUProbeSubnormals), R13's model: the float copy and the pixel functions are compared with that build run
//   with the CPU's flush-to-zero mode (gpu_compare.h's FlushToZero), the twin of the strict comparison with the C++
//   reference, which is an expected failure there (checkSubnormalPairing()); a platform without that mode prints that
//   it has no twin; the mode itself is checked on the CPU (checkFlushToZero());
// - the parameter blocks' layout and IEEE semantics on the device, and determinism (two renders, bit-identical);
// - the math functions of the dialect that aren't exact, and sqrt, on 2^20 inputs each, against the CPU's in double
//   (R12, the same NaN and infinity class);
// - the power of a float-float number, ofxsGPUFFPow (gpu/ofxsGPUPow.h), against the double power (gpu_pow_cases.h);
// - the errors: an output that doesn't contain the window, a buffer smaller than its image's bounds, bad row bytes, a
//   build failure, an unknown kernel, an empty table, a scratch buffer above the allocation limit or whose size wraps,
//   an out-of-order OpenCL queue, a half-float image, a Metal texture render; a CUDA render without a stream, which
//   returns once its work has completed;
// - a render that fails after its first pass (nothing runs on Metal), and the program cache (one build per device
//   and source, a failed build remembered, a rebuild after the last unload); the OpenCL build options;
// - the submissions of the past renders, which the layer polls instead of registering a driver callback: kept,
//   released once finished, bounded, a failure logged at the next render, all released at the last unload;
// - a render that returns before its kernel has run, timed on a busy kernel;
// - a chain of renders, each reading what the one before writes, on a held queue and on two queues: none waits.
// With --disabled (run with OFXS_GPU_DISABLE set), it checks that the layer declares and accepts no API instead.
// On Apple's platforms, it prints its main thread, on which it renders, as "main thread: <pthread_self()>", for
// functional_gpu_runtime_pools (missing_pools.cmake), which fails if the Objective-C runtime reports an object
// autoreleased with no pool on that thread, other than the one NSObject that it autoreleases there at startup to show
// that the runtime's reports are seen: a host's render thread may have no autorelease pool.
// Without a device, or on a device that the layer refuses, it prints "SKIPPED: <why>", which ctest reports as
// skipped, or fails with SX_GPU_REQUIRE_DEVICE=1.
#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <initializer_list>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#ifdef __APPLE__
#include <pthread.h>
#endif

#include "MockHost.h"
#include "SxCheck.h"
#include "gpu_compare.h"
#include "gpu_embedded.h"

#include "ofxsGPU.h"
#include "ofxsGPUProvisional.h" // the HIP properties (OFXS_GPU_PROVISIONAL_APIS)
#include "ofxsGPUPool.h" // GPUDetail::poolCap(): internal, for these tests
#include "ofxsGPUBackend.h" // GPUDetail::programBuilds(), openCLBuildOptions(), the submissions: internal, for these tests

#include "ofxsGPUReference.h"
OFXS_GPU_REFERENCE_BEGIN
#include "gpu_test_kernels.h"
OFXS_GPU_REFERENCE_END

#include "gpu_pow_cases.h"
#include "gpu_rounding_cases.h"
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

using SxGPUCompare::closeFloat;
using SxGPUCompare::closeMix;
using SxGPUCompare::closeSum;
using SxGPUCompare::mixScale;

// The device report (doc/gpu-layer.md, Section 11, which lists its keys): what the run measured about the device,
// written as JSON at the end (to $SX_GPU_DEVICE_REPORT, or gpu_device_report.json in the working directory), also
// when the layer refuses the device, so that CI keeps it and a driver update that changes the results shows up as a
// difference
struct DeviceReport
{
    std::string backend, device, driver, refused;
    int probe[3] = { -1, -1, -1 };
    bool flushes = false;
    double firstRenderMs = -1.;
    std::string family; // the family of checks running now (guarded())
    std::map<std::string, long> cancellationOnly; // per family that ran, the samples within the cancellation bound only
} gReport;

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

bool gFlushes = false; // the device flushes subnormals (ofxsGPUProbeSubnormals): R13's model, the reference with flush-to-zero

// the float samples of the copy and of the pixel functions that differ from the C++ reference on a device that flushes
// subnormals: the strict comparison of R13's pairing (checkSubnormalPairing())
struct Pairing
{
    int copy = 0;
    int pixel = 0;
};
Pairing gPairing;

template <class PIX>
const std::uint8_t*
bytesOf(const std::vector<PIX>& v)
{
    return reinterpret_cast<const std::uint8_t*>( v.data() );
}

template <class PIX>
std::uint8_t*
bytesOf(std::vector<PIX>& v)
{
    return reinterpret_cast<std::uint8_t*>( v.data() );
}

template <class PIX>
PIX
poolSample(unsigned k)
{
    if constexpr (std::is_same<PIX, float>::value) {
        static const float pool[] = { 0.f, -0.f, 1e-40f, 1e-8f, 0.25f, 0.5f, 1.f, 1.5f, -0.5f, 2.f, 0.75f, 3e38f, FLT_MAX,
                                      -FLT_MAX, kInf, -kInf, kNaN, 0.3f, 1000.f, -7.5f };
        const float v = pool[k % std::size(pool)];

        return v;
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

    // samples of the pool (seed >= 0), or zeros
    DeviceImage(SxGPU::Device& d,
                const OfxRectI& b,
                int nComponents,
                int seed)
        : DeviceImage(d, b, nComponents, std::vector<PIX>(), seed)
    {
    }

    // a row of the given values, one component each
    DeviceImage(SxGPU::Device& d,
                const std::vector<PIX>& values)
        : DeviceImage(d, OfxRectI{ 0, 0, (int)values.size(), 1 }, 1, values, -1)
    {
    }

    // the given samples, laid out as host
    DeviceImage(SxGPU::Device& d,
                const OfxRectI& b,
                int nComponents,
                const std::vector<PIX>& samples)
        : DeviceImage(d, b, nComponents, samples, -1)
    {
    }

    ~DeviceImage() { dev.release(buffer); }
    DeviceImage(const DeviceImage&) = delete;
    DeviceImage& operator=(const DeviceImage&) = delete;

private:
    DeviceImage(SxGPU::Device& d,
                const OfxRectI& b,
                int nComponents,
                const std::vector<PIX>& values,
                int seed)
        : dev(d)
        , bounds(b)
        , n(nComponents)
        , stride( (std::max)(0, b.x2 - b.x1) * nComponents + 2 )
        , host( (std::size_t)stride * (std::size_t)(std::max)(1, b.y2 - b.y1), PIX() )
        , buffer(nullptr)
    {
        std::copy( values.begin(), values.end(), host.begin() );
        for (std::size_t i = values.size(); i < host.size(); ++i) {
            host[i] = (seed < 0) ? PIX() : poolSample<PIX>( pick( (int)i, 7, n, seed ) );
        }
        buffer = dev.newBuffer( host.size() * sizeof(PIX), host.data() );
        SxMock::setImageProps(props, buffer, b, b,
                              (n == 4) ? kOfxImageComponentRGBA : (n == 3) ? kOfxImageComponentRGB : kOfxImageComponentAlpha,
                              depthName<PIX>(), kOfxImageUnPreMultiplied, "img");
        props.i[kOfxImagePropRowBytes] = { stride * (int)sizeof(PIX) };
        image.reset( new OFX::Image( props.handle() ) );
    }

public:

    std::vector<PIX> readBack() const
    {
        std::vector<PIX> v( host.size() );
        dev.read( buffer, v.size() * sizeof(PIX), v.data() );

        return v;
    }

    PIX at(const std::vector<PIX>& v, int x, int y, int c) const { return v[(std::size_t)(y - bounds.y1) * stride + (std::size_t)(x - bounds.x1) * n + c]; }
    // the samples of pixel (x, y) in v, laid out as host, or nullptr outside the bounds
    const PIX* pixel(const std::vector<PIX>& v, int x, int y) const
    {
        const bool inside = (x >= bounds.x1) && (x < bounds.x2) && (y >= bounds.y1) && (y < bounds.y2);

        return inside ? &v[(std::size_t)(y - bounds.y1) * stride + (std::size_t)(x - bounds.x1) * n] : nullptr;
    }
    const std::uint8_t* bytes() const { return reinterpret_cast<const std::uint8_t*>( host.data() ); }
    std::uint8_t* bytes() { return reinterpret_cast<std::uint8_t*>( host.data() ); }
};

using SxGPU::Args;
using SxGPU::gpuRender;
using SxGPU::isHIP;
using SxGPU::isSYCL;
using SxGPU::renderArgs;

#ifdef OFXS_GPU_PROVISIONAL_APIS
const GPUApiEnum kAllApis[] = { GPUApiEnum::eGPUApiOpenCL, GPUApiEnum::eGPUApiMetal, GPUApiEnum::eGPUApiCUDA, GPUApiEnum::eGPUApiHIP,
                                GPUApiEnum::eGPUApiSYCL };
#else
const GPUApiEnum kAllApis[] = { GPUApiEnum::eGPUApiOpenCL, GPUApiEnum::eGPUApiMetal, GPUApiEnum::eGPUApiCUDA };
#endif

OFX::GPUApiSet
allApis()
{
    OFX::GPUApiSet set;
    for (GPUApiEnum a : kAllApis) {
        set.insert(a);
    }

    return set;
}

const char*
apiName(GPUApiEnum api)
{
    const OFX::GPUDetail::BackendOps* b = OFX::GPUDetail::backendOps(api);

    return b ? b->name : "none";
}

const char*
supportedProperty(GPUApiEnum api)
{
    switch (api) {
    case GPUApiEnum::eGPUApiMetal:
        return kOfxImageEffectPropMetalRenderSupported;
    case GPUApiEnum::eGPUApiCUDA:
        return kOfxImageEffectPropCudaRenderSupported;
#ifdef OFXS_GPU_PROVISIONAL_APIS
    case GPUApiEnum::eGPUApiHIP:
        return kOfxImageEffectPropHIPRenderSupported;
    case GPUApiEnum::eGPUApiSYCL:
        return kOfxImageEffectPropSYCLRenderSupported;
#endif
    default:
        return kOfxImageEffectPropOpenCLRenderSupported;
    }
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
    gReport.family = group;
    gReport.cancellationOnly.emplace(group, 0); // every family that ran, 0 included
    try {
        f();
    } catch (const OFX::GPUError& e) {
        check(false, std::string(group) + ": unexpected GPU error: " + e.what());
    }
}

// a JSON string
std::string
quoted(const std::string& s)
{
    std::string q = "\"";
    for (char ch : s) {
        if ( (ch == '"') || (ch == '\\') ) {
            q += '\\';
        }
        q += ( (unsigned char)ch < 0x20 ) ? ' ' : ch;
    }

    return q + "\"";
}

void
writeReport()
{
    const char* env = std::getenv("SX_GPU_DEVICE_REPORT");
    const std::string path = (env && *env) ? env : "gpu_device_report.json";
    std::string j = "{\n  \"backend\": " + quoted(gReport.backend) + ",\n  \"device\": " + quoted(gReport.device) +
                    ",\n  \"driver\": " + quoted(gReport.driver) + ",\n  \"subnormalProbe\": [" +
                    std::to_string(gReport.probe[0]) + ", " + std::to_string(gReport.probe[1]) + ", " + std::to_string(gReport.probe[2]) +
                    "],\n  \"flushesSubnormals\": " + (gReport.flushes ? "true" : "false") +
                    ",\n  \"firstRenderMs\": " + fmt("%.0f", gReport.firstRenderMs) + ",\n  \"cancellationOnly\": {";
    const char* sep = "";
    for (const auto& f : gReport.cancellationOnly) {
        j += sep + quoted(f.first) + ": " + std::to_string(f.second);
        sep = ", ";
    }
    j += "},\n  \"refused\": " + quoted(gReport.refused) + ",\n  \"failures\": " + std::to_string(SxCheck::gFailures) +
         "\n}\n";
    // informative: a report that can't be written is said, not a failed check
    errno = 0;
    FILE* out = std::fopen(path.c_str(), "w");
    bool written = false;
    if (out) {
        written = std::fputs(j.c_str(), out) >= 0;
        written = (std::fclose(out) == 0) && written;
    }
    if (!written) {
        std::printf( "device report: not written to %s (%s)\n", path.c_str(), errno ? std::strerror(errno) : "write error" );

        return;
    }
    std::printf("device report: %s\n", path.c_str());
}

void
checkEmbedding()
{
    const OFX::GPUKernelSource& k = OFX::GPUKernels::sxGPUTestKernels;
    std::string text;
    check(OFX::GPUDetail::decompress(k.text, &text), "supportext_gpu_kernels: the text decompresses");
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
checkApis(SxGPU::Device& dev)
{
    const GPUApiEnum api = dev.api();
    OFX::RenderArguments none = OFX::RenderArguments();
    check(OFX::ofxsGPUApiFromArgs(none) == GPUApiEnum::eGPUApiNone, "a CPU render: no API");
    Args a = renderArgs( dev, dev.queue() );
    // (HIP and SYCL: the render arguments carry neither API, the plug-in learns it from the provisional properties)
    const bool inArgs = !isHIP(api) && !isSYCL(api);
    if (inArgs) {
        check(statusOf([&] { OFX::ofxsGPUApiFromArgs(a); }) == kOfxStatGPURenderFailed, "an API that no describe declared fails");
    }
    {
        SxMock::Effect d(NULL);
        OFX::ImageEffectDescriptor desc( d.handle() );
        OFX::ofxsGPUDescribe(desc, allApis());
        bool ok = true;
        for (GPUApiEnum a : kAllApis) {
            const bool has = OFX::GPUDetail::backendOps(a) != nullptr;
            ok = ok && (has ? (d.props.s[supportedProperty(a)] == std::vector<std::string>{ "true" }) : (d.props.s.count( supportedProperty(a) ) == 0));
        }
        check(ok && OFX::GPUDetail::backendOps(api), "ofxsGPUDescribe declares the APIs that this build has, and no other");
        if (api == GPUApiEnum::eGPUApiCUDA) {
            check(d.props.s[kOfxImageEffectPropCudaStreamSupported] == std::vector<std::string>{ "true" }, "ofxsGPUDescribe declares CUDA streams");
        }
    }
    // ofxsGPUDescribeOnlyInChain: the same APIs, with the property, or nothing on a host that refuses it (or with an
    // openfx that lacks it)
    for (bool takes : { true, false }) {
        const char* const name = "NatronOfxImageEffectPropGPUPreference";
        if (!takes) {
            SxMock::refusedIntProperties().insert(name);
        }
#if defined(OFX_EXTENSIONS_NATRON) && defined(kNatronOfxImageEffectPropGPUPreference)
        const bool chains = takes;
#else
        const bool chains = false;
#endif
        SxMock::Effect d(NULL);
        OFX::ImageEffectDescriptor desc( d.handle() );
        check(OFX::ofxsGPUDescribeOnlyInChain(desc, allApis()) == chains, "ofxsGPUDescribeOnlyInChain tells whether it declared");
        check( (d.props.s[supportedProperty(api)] == std::vector<std::string>{ "true" }) == chains &&
               (d.props.i[name] == std::vector<int>{ 1 }) == chains, "ofxsGPUDescribeOnlyInChain: the API and the property, or neither" );
        check(!OFX::ofxsGPUDescribeOnlyInChain( desc, OFX::GPUApiSet() ), "ofxsGPUDescribeOnlyInChain without an API declares nothing");
        SxMock::refusedIntProperties().clear();
    }
    check(OFX::ofxsGPUApiFromArgs(a) == (inArgs ? api : GPUApiEnum::eGPUApiNone), "the API that the host enabled");
    OFX::RenderArguments two = a;
    two.isEnabledOpenCLRender = two.isEnabledMetalRender = two.isEnabledCudaRender = true;
    check(statusOf([&] { OFX::ofxsGPUApiFromArgs(two); }) == kOfxStatGPURenderFailed, "two APIs enabled fail");
    // as ofxGPURender.h has it: kOfxImageEffectPropMetalTextureEnabled 1 with kOfxImageEffectPropMetalEnabled 0
    OFX::RenderArguments tex = OFX::RenderArguments();
    tex.isEnabledMetalTextureRender = true;
    check(statusOf([&] { OFX::ofxsGPUApiFromArgs(tex); }) == kOfxStatGPURenderFailed, "a Metal texture render fails");
}

// ofxsGPUCopyMaskMix on the device against the reference: the C++ reference build, or, for float on a device that
// flushes subnormals, that build run with flush-to-zero (R13's model; the strict comparison with the C++ reference is
// counted for the pairing, checkSubnormalPairing())
template <class PIX, int nC>
void
checkCopy(SxGPU::Device& dev,
          const Args& args)
{
    const OfxRectI window = { -3, 2, 61, 37 };
    DeviceImage<PIX> src(dev, { 0, 0, 50, 40 }, nC, 1), orig(dev, { -5, 0, 64, 39 }, nC, 2), dst(dev, window, nC, -1);
    DeviceImage<float> mask(dev, window, 1, 3);
    const bool flushing = gFlushes && std::is_same<PIX, float>::value;
    const bool model = flushing && SxGPUCompare::kHaveFlushToZero;
    int bad = 0; // the samples that differ from the model's reference
    int strict = 0; // those that differ from the C++ reference
    int cases = 0;
    int cancelled = 0; // the samples accepted by the cancellation term (closeMix)
    int cancelledStrict = 0; // those of the strict comparison on a flushing device (not printed)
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
                OFX::GPURender render = gpuRender(dev.api(), args);
                render.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUCopyMaskMix", p, { s, o, m, OFX::ofxsGPUOutput(d) }, window );
            }
            const std::vector<PIX> g = dst.readBack();
            auto run = [&](std::vector<PIX>& out) {
                out.assign( dst.host.size(), PIX() );
                R::forEachPixel(window, [&](int ix, int iy) {
                    R::ofxsGPUCopyMaskMix( &p, src.bytes(), orig.bytes(), domask ? mask.bytes() : nullptr, bytesOf(out), ix, iy );
                });
            };
            std::vector<PIX> ref, refFtz;
            run(ref);
            if (model) {
                const SxGPUCompare::FlushToZero ftz;
                run(refFtz);
            }
            for (int y = window.y1; y < window.y2; ++y) {
                for (int x = window.x1; x < window.x2; ++x) {
                    // the pixels that feed the mix: the source's as fetched (black outside its bounds, or the nearest
                    // pixel) and the original's (its bounds contain the window); and the mask sample
                    const OfxRectI& sb = src.bounds;
                    const bool inside = (x >= sb.x1) && (x < sb.x2) && (y >= sb.y1) && (y < sb.y2);
                    const int cx = (std::min)( (std::max)(x, sb.x1), sb.x2 - 1 ), cy = (std::min)( (std::max)(y, sb.y1), sb.y2 - 1 );
                    const PIX* srcPix = (inside || boundary) ? src.pixel(src.host, cx, cy) : nullptr;
                    const PIX* origPix = orig.pixel(orig.host, x, y);
                    const float mk = mask.at(mask.host, x, y, 0);
                    for (int c = 0; c < nC; ++c) {
                        const PIX gv = dst.at(g, x, y, c), rv = dst.at(ref, x, y, c);
                        // the terms of the mix at this sample (mixScale)
                        double scale = 0.;
                        if constexpr (std::is_same<PIX, float>::value) {
                            scale = mixScale( { srcPix, origPix }, c, mix, domask ? (double)mk : 1. );
                        }
                        const bool strictOk = closeMix(gv, rv, scale, flushing ? &cancelledStrict : &cancelled);
                        strict += !strictOk;
                        const PIX mv = model ? dst.at(refFtz, x, y, c) : rv;
                        const bool ok = !flushing ? strictOk : ( !model || closeMix(gv, mv, scale, &cancelled) );
                        if ( !ok && (++bad <= 5) ) {
                            std::printf( "FAIL copy %s %d: case %d mix %g (%d, %d) c %d: %.9g, reference %.9g%s\n", depthName<PIX>(), nC, v, mix, x, y, c,
                                         (double)gv, (double)mv, model ? " (with flush-to-zero)" : "" );
                        }
                    }
                }
            }
            ++cases;
        }
    }
    const std::string what = fmt("ofxsGPUCopyMaskMix on the device, %g components, %g cases: ", nC, cases) + depthName<PIX>();
    if (std::is_same<PIX, float>::value) {
        std::printf("%s: %d samples accepted by the cancellation term\n", what.c_str(), cancelled);
    }
    gReport.cancellationOnly[gReport.family] += cancelled;
    if (flushing) {
        gPairing.copy += strict;
    }
    if (flushing && !model) {
        std::printf("subnormal pairing: no flush-to-zero reference on this platform: %s not compared (%d samples differ from the C++ "
                    "reference)\n", what.c_str(), strict);
    } else {
        check(bad == 0, what + (model ? ", against the reference with flush-to-zero" : "") + fmt(" (%g samples differ)", bad));
    }
}

// the two passes of a separable filter, through a scratch buffer, and the 2D gather, against the reference; twice,
// bit-identical
void
checkFilters(SxGPU::Device& dev,
             const Args& args)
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
    // the scale of the sums' rounding errors at each output sample (closeSum): the same filters, with |w|, on the
    // source's finite samples as |v| 2^-64 (non-finite ones as 0), which keeps the sums of FLT_MAX in the float range
    std::vector<double> wAbs;
    for (double v : w) {
        wAbs.push_back( std::fabs(v) );
    }
    std::vector<OFX::GPUTapWeight> tapsAbs = taps;
    for (OFX::GPUTapWeight& t : tapsAbs) {
        t.w = std::fabs(t.w);
    }
    const std::optional<OFX::GPUWeightTable> wtAbs = OFX::ofxsGPUWeightTable(wAbs);
    const std::optional<OFX::GPUTapTable> ttAbs = OFX::ofxsGPUTapTable(tapsAbs);
    check(wtAbs.has_value() && ttAbs.has_value(), "ofxsGPUWeightTable and ofxsGPUTapTable of |w|");
    const std::vector<OfxsGPUWeight> tableAbs = wtAbs ? wtAbs->weights : std::vector<OfxsGPUWeight>();
    const std::vector<OfxsGPUTap> tapTableAbs = ttAbs ? ttAbs->taps : std::vector<OfxsGPUTap>();
    std::vector<float> srcAbs( src.host.size() );
    for (std::size_t i = 0; i < srcAbs.size(); ++i) {
        srcAbs[i] = std::isfinite(src.host[i]) ? std::ldexp(std::fabs(src.host[i]), -64) : 0.f;
    }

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
            OFX::GPURender render = gpuRender(dev.api(), args); // submits its work when destroyed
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
            if (run == 1) {
                render.endGroup(); // the second run: one group per pass (on Metal, one command buffer each)
            }
            render.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUFilter1D", vp, { scratch, weights, OFX::ofxsGPUOutput(d) }, window );
            if (run == 1) {
                render.endGroup();
            }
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
              fmt("the filters are deterministic on the device, in one group of launches or one per pass (edge %g, edge rectangle +%g)", edge, edgeRect.x2 - b.x2));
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
        // the sums of |w v| 2^-64: two passes, whose bound is that of functional_gpu_reference's two passes, the first
        // pass's terms weighted by the second's plus the second's own (at most as large), and the gather
        OfxsGPUFilter1DParams hAbs = h, vpAbs = vp;
        hAbs.scaleUp = vpAbs.scaleUp = wtAbs ? wtAbs->scaleUp : 1.f;
        OfxsGPUGather2DParams gpAbs = gp;
        gpAbs.nTaps = (int)tapTableAbs.size();
        gpAbs.scaleUp = ttAbs ? ttAbs->scaleUp : 1.f;
        std::vector<float> scratchAbs( scratchHost.size() ), refAbs( dst.host.size() ), ref2Abs( dst2.host.size() );
        R::forEachPixel(passWindow, [&](int ix, int iy) {
            R::ofxsGPUFilter1D( &hAbs, bytesOf(srcAbs), tableAbs.data(), bytesOf(scratchAbs), ix, iy );
        });
        R::forEachPixel(window, [&](int ix, int iy) {
            R::ofxsGPUFilter1D( &vpAbs, bytesOf(scratchAbs), tableAbs.data(), bytesOf(refAbs), ix, iy );
            R::ofxsGPUGather2D( &gpAbs, bytesOf(srcAbs), tapTableAbs.data(), bytesOf(ref2Abs), ix, iy );
        });
        int bad = 0;
        int bad2 = 0;
        int cancelled = 0, cancelled2 = 0; // the samples accepted by the cancellation term (closeSum)
        for (int y = window.y1; y < window.y2; ++y) {
            for (int x = window.x1; x < window.x2; ++x) {
                for (int c = 0; c < 4; ++c) {
                    const bool ok1 = closeSum(dst.at(results[0], x, y, c), dst.at(ref, x, y, c), 2. * std::ldexp( (double)dst.at(refAbs, x, y, c), 64 ),
                                              2 * table.size(), &cancelled);
                    const bool ok2 = closeSum(dst2.at(results[1], x, y, c), dst2.at(ref2, x, y, c), std::ldexp( (double)dst2.at(ref2Abs, x, y, c), 64 ),
                                              tapTable.size(), &cancelled2);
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
        std::printf("the filters on the device, edge %d, edge rectangle +%d: %d two-pass and %d gather samples accepted by the cancellation term\n",
                    edge, edgeRect.x2 - b.x2, cancelled, cancelled2);
        gReport.cancellationOnly[gReport.family] += cancelled + cancelled2;
    }
}

// the pixel functions (sxGPUTestPixel) on the device against the reference: the C++ reference build, or, on a device
// that flushes subnormals, that build run with flush-to-zero (R13's model; the strict comparison with the C++
// reference is counted for the pairing, checkSubnormalPairing())
void
checkPixelFunctions(SxGPU::Device& dev,
                    const Args& args)
{
    const OfxRectI window = { 0, 0, 40, 30 };
    DeviceImage<float> src(dev, { 0, 0, 38, 30 }, 4, 21), mask(dev, window, 1, 22);
    DeviceImage<float> unp(dev, window, 4, -1), dst(dev, window, 4, -1), dst2(dev, window, 4, -1);
    const bool flushing = gFlushes;
    const bool model = flushing && SxGPUCompare::kHaveFlushToZero;
    int bad = 0; // the samples that differ from the model's reference
    int strict = 0; // those that differ from the C++ reference
    int cancelled = 0; // the samples accepted by the cancellation term (closeMix)
    int cancelledStrict = 0; // those of the strict comparison on a flushing device (not printed)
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
            OFX::GPURender render = gpuRender(dev.api(), args);
            render.launch( OFX::GPUKernels::sxGPUTestKernels, "sxGPUTestPixel", p,
                           { s, m, OFX::ofxsGPUOutput(u), OFX::ofxsGPUOutput(d), OFX::ofxsGPUOutput(d2) }, window );
        }
        const std::vector<float> gu = unp.readBack(), gd = dst.readBack(), gd2 = dst2.readBack();
        // the reference's unpremultiplied values and its two outputs
        struct Outputs
        {
            std::vector<float> u, d, d2;
        };
        auto run = [&](Outputs& o) {
            o.u.assign(unp.host.size(), 0.f);
            o.d.assign(dst.host.size(), 0.f);
            o.d2.assign(dst2.host.size(), 0.f);
            R::forEachPixel(window, [&](int ix, int iy) {
                R::sxGPUTestPixel( &p, src.bytes(), mask.bytes(), bytesOf(o.u), bytesOf(o.d), bytesOf(o.d2), ix, iy );
            });
        };
        Outputs ref, refFtz;
        run(ref);
        if (model) {
            const SxGPUCompare::FlushToZero ftz;
            run(refFtz);
        }
        const Outputs& mref = model ? refFtz : ref;
        for (int y = window.y1; y < window.y2; ++y) {
            for (int x = window.x1; x < window.x2; ++x) {
                // the pixels that feed the mix: the source's (black outside its bounds) and the reference's
                // unpremultiplied one; and the mask sample
                const float* srcPix = src.pixel(src.host, x, y);
                const float mk = mask.at(mask.host, x, y, 0);
                for (int c = 0; c < 4; ++c) {
                    // R12 for the unpremultiplied value, and the mix's terms at this sample (mixScale) for the outputs
                    auto same = [&](const Outputs& o, int* n) {
                        const double scale = mixScale( { srcPix, unp.pixel(o.u, x, y) }, c, p.mm.mix, p.mm.domask ? (double)mk : 1. );

                        return closeFloat( unp.at(gu, x, y, c), unp.at(o.u, x, y, c) ) && closeMix(dst.at(gd, x, y, c), dst.at(o.d, x, y, c), scale, n) &&
                               closeMix(dst2.at(gd2, x, y, c), dst2.at(o.d2, x, y, c), scale, n);
                    };
                    const bool strictOk = same(ref, flushing ? &cancelledStrict : &cancelled);
                    strict += !strictOk;
                    const bool ok = !flushing ? strictOk : ( !model || same(refFtz, &cancelled) );
                    if ( !ok && (++bad <= 5) ) {
                        std::printf("FAIL pixel functions case %d (%d, %d) c %d: unp %.9g/%.9g dst %.9g/%.9g dst2 %.9g/%.9g%s\n", v, x, y, c,
                                    unp.at(gu, x, y, c), unp.at(mref.u, x, y, c), dst.at(gd, x, y, c), dst.at(mref.d, x, y, c), dst2.at(gd2, x, y, c),
                                    dst2.at(mref.d2, x, y, c), model ? " (reference with flush-to-zero)" : "");
                    }
                }
            }
        }
    }
    std::printf("the pixel functions on the device: %d samples accepted by the cancellation term\n", cancelled);
    gReport.cancellationOnly[gReport.family] += cancelled;
    if (flushing) {
        gPairing.pixel += strict;
    }
    if (flushing && !model) {
        std::printf("subnormal pairing: no flush-to-zero reference on this platform: the pixel functions not compared (%d samples "
                    "differ from the C++ reference)\n", strict);
    } else {
        check(bad == 0, std::string("the pixel functions on the device") + (model ? ", against the reference with flush-to-zero" : "") +
              fmt(" (%g samples differ)", bad));
    }
}

// R13's pairing, on a device that flushes subnormals: the strict comparison of the float copy and of the pixel
// functions with the C++ reference is an expected failure there (it must fail, so that a device or kernel change
// that removes the difference is seen). Its twin is the comparison of every sample with the reference run with
// flush-to-zero, at R12 and with the same class, which checkCopy() and checkPixelFunctions() make (doc/gpu-layer.md,
// Section 8.4). On a device that keeps subnormals, the C++ reference is the only one, and it is compared strictly.
void
checkSubnormalPairing()
{
    if (!gFlushes) {
        std::printf("subnormal pairing: the device keeps subnormals, compared strictly with the C++ reference\n");

        return;
    }
    std::printf("XFAIL: strict comparison on a device that flushes subnormals: %d copy samples and %d pixel-function samples "
                "differ from the C++ reference\n", gPairing.copy, gPairing.pixel);
    check(gPairing.copy > 0 && gPairing.pixel > 0, "strict comparison fails on a device that flushes subnormals (expected failure; "
                                                   "a pass means the difference is gone: update doc/gpu-layer.md, Section 8.4)");
    std::printf(SxGPUCompare::kHaveFlushToZero ? "subnormal pairing: twin, the device against the reference with flush-to-zero: "
                                                 "compared by the copy and pixel-function checks\n"
                                               : "subnormal pairing: no flush-to-zero reference on this platform: no twin\n");
}

// The flush-to-zero mode (SxGPUCompare::FlushToZero) on the CPU, without a device: subnormals become 0 in it, as
// inputs and as results, and are subnormals again after it, also when an exception ends it
void
checkFlushToZero()
{
    if (!SxGPUCompare::kHaveFlushToZero) {
        std::printf("subnormal pairing: no flush-to-zero reference on this platform\n");

        return;
    }
    volatile float s = 1e-40f, one = 1.f, tiny = 1e-20f;
    // results (FTZ) and a compare with no result, which only reads its input (DAZ)
    auto flushes = [&] { return (s * one == 0.f) && (tiny * tiny == 0.f) && !(s + 0.f > 0.f) && !(s > 0.f); };
    auto keeps = [&] { return (s * one == 1e-40f) && (tiny * tiny > 0.f) && (s + 0.f > 0.f) && (s > 0.f); };
    const bool before = keeps();
    bool inside = false;
    {
        const SxGPUCompare::FlushToZero ftz;
        inside = flushes();
    }
    const bool after = keeps();
    try {
        const SxGPUCompare::FlushToZero ftz;
        throw std::runtime_error("a check that throws");
    } catch (const std::runtime_error&) {
    }
    check(before && inside && after && keeps(), "flush-to-zero on the CPU: subnormals are 0 inside the scope, kept before, after it and after an "
                                                "exception ended it");
}

// the subnormal probe, IEEE semantics and the parameter blocks' layout on the device; the results go to float images
// of the test, read back as ints where the kernels write ints
void
checkDeviceSemantics(SxGPU::Device& dev,
                     const Args& args)
{
    const float probeIn[] = { 1e-40f, 1.f, 1e-20f, 1e-20f };
    const float values[] = { 0.f, 1.f, -1.f, 1.f + std::ldexp(1.f, -12) };
    DeviceImage<float> probeOut(dev, { 0, 0, 3, 1 }, 1, -1), ieeeOut(dev, { 0, 0, 7, 1 }, 1, -1);
    DeviceImage<float> ints(dev, { 0, 0, 192, 1 }, 1, -1), floats(dev, { 0, 0, 12, 1 }, 1, -1);
    DeviceImage<float> tableOut(dev, { 0, 0, 8, 1 }, 1, -1);
    const int tableStart = 1;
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
    const std::vector<float> pairs = SxGPURounding::pairs();
    const int nPairs = static_cast<int>(pairs.size() / 2);
    DeviceImage<float> rounded(dev, { 0, 0, 4 * nPairs, 1 }, 1, -1);
    std::string name;
    {
        OFX::GPURender r = gpuRender(dev.api(), args);
        name = r.deviceName();
        OFX::GPUBuffer pb = r.upload( pairs.data(), pairs.size() );
        OFX::GPUImage ro( rounded.image.get() );
        OfxsGPUProbeParams rp;
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "sxGPUTestRounding", rp, { pb, ro }, OfxRectI{ 0, 0, nPairs, 1 } );
        OFX::GPUBuffer in = r.upload(probeIn, 4);
        OFX::GPUBuffer vals = r.upload(values, 4);
        OFX::GPUImage po( probeOut.image.get() ), io( ieeeOut.image.get() ), ii( ints.image.get() ), fi( floats.image.get() );
        OfxsGPUProbeParams pp;
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUProbeSubnormals", pp, { in, po }, OfxRectI{ 0, 0, 1, 1 } );
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "sxGPUTestIEEE", pp, { vals, io }, OfxRectI{ 0, 0, 1, 1 } );
        OFX::GPUBuffer ts = r.upload(&tableStart, 1);
        OFX::GPUImage to( tableOut.image.get() );
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "sxGPUTestTable", pp, { ts, to }, OfxRectI{ 0, 0, 1, 1 } );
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
    for (int i = 0; i < 3; ++i) {
        gReport.probe[i] = pr[i];
    }
    gReport.flushes = gFlushes;
    gReport.device = name;
    std::printf( "device: %s (%s), subnormal probe %d %d %d: %s\n", name.c_str(), gReport.backend.c_str(), pr[0], pr[1], pr[2],
                 gFlushes ? "flushes subnormals" : "keeps subnormals" );
    static const char* what[] = {
        "0 / 0 is NaN", "1 / 0 and -1 / 0 are +inf and -inf", "comparisons with NaN", "copysign on zeros",
        "fma is exact", "isfinite and isinf", "0 inf and inf - inf are NaN",
    };
    for (int i = 0; i < 7; ++i) {
        check(ir[i] == 1, std::string("IEEE semantics on the device (no fast math): ") + what[i]);
    }
    const std::vector<float> rr = rounded.readBack();
    check(SxGPURounding::bad( pairs, rr.data() ) == 0, "the device rounds to nearest, ties to even (sxGPUTestRounding)");
    const int nInts[] = { (int)sizeof(cp) / 4 - 1, (int)sizeof(fp) / 4 - 1, (int)sizeof(gp) / 4 - 1 };
    for (int b = 0; b < 3; ++b) {
        bool ok = true;
        for (int i = 0; i < nInts[b]; ++i) {
            ok = ok && (ib[64 * b + i] == 1000 + i);
        }
        check(ok, fmt("parameter block %g on the device: its int fields read back in order", b));
    }
    check(fb[0] == 0.5f && fb[4] == 1.25f && fb[8] == 2.75f, "parameter blocks on the device: the float fields read back");
    const std::vector<float> tb = tableOut.readBack();
    bool tableOk = true;
    for (int k = 0; k < 4; ++k) {
        const int i = (tableStart + k) & 3;
        tableOk = tableOk && (std::memcmp(&tb[k], &R::kSxGPUTestTable[i], sizeof(float)) == 0) &&
                  (std::memcmp(&tb[4 + k], &R::kSxGPUTestConstTable[i], sizeof(float)) == 0);
    }
    check(tableOk, "OFXS_GPU_TABLE on the device: both spellings, read directly and through a pointer, equal the host's");
}

// the ulps between two finite floats (+0 and -0 are 0 apart)
std::int64_t
ulpsBetween(float a,
            float b)
{
    const auto ordered = [](float v) {
        std::int32_t i = 0;
        std::memcpy( &i, &v, sizeof(i) );

        return (i < 0) ? -(std::int64_t)(i & 0x7fffffff) : (std::int64_t)i;
    };
    const std::int64_t d = ordered(a) - ordered(b);

    return (d < 0) ? -d : d;
}

// a - 2 round(a / 2), in [-1, 1], exact for a float a (NaN for an infinite one)
double
modTwoCPU(double a)
{
    return a - 2. * std::round(a / 2.);
}

// sin(pi a) in double: a reduced exactly to r in [-1/2, 1/2], sin(pi a) = +-sin(pi r), then the double sine; at an
// integer a, the zero has a's sign (IEEE 754-2019, Section 9.2.1: "sinPi(+n) is +0 and sinPi(-n) is -0 for positive
// integers n"), which the reduction loses
double
sinPiCPU(double a)
{
    const double m = modTwoCPU(a);
    const double r = (std::fabs(m) > 0.5) ? std::copysign(1. - std::fabs(m), m) : m;

    if (r == 0.) {
        return std::copysign(0., a);
    }

    return std::sin(3.14159265358979323846 * r);
}

// the CPU's result of function k of sxGPUTestMath, in double
double
mathCPU(int k,
        double a,
        double b)
{
    switch (k) {
    case 0: return std::exp(a);
    case 1: return std::exp2(a);
    case 2: return std::log(a);
    case 3: return std::log2(a);
    case 4: return std::pow(a, b);
    case 5: return std::sin(a);
    case 6: return std::cos(a);
    case 7: return std::atan2(a, b);
    case 8: return std::fmod(a, b);
    case 9: return std::sqrt(a);
    case 10: return a / b; // (in double, then rounded to float: correctly rounded)
    case 11: return sinPiCPU(a);
    default: return sinPiCPU( 0.5 - std::fabs( modTwoCPU(a) ) ); // cos(pi a) = sin(pi (1/2 - |a mod 2|))
    }
}

float
flushedFloat(float v)
{
    return (std::fabs(v) < FLT_MIN) ? std::copysign(0.f, v) : v;
}

// checkMath()'s verdict on the device's result g of function k at (x, y): R12 against the CPU's rounded result, or, on
// a device that flushes subnormals, against R13's model (the CPU's on the flushed inputs, its result flushed); and the
// distance in ulps (-1: not checked) to the reference, which is the model where an input is subnormal on such a
// device: only a reference below FLT_MIN there leaves the result to R12, never the device's own result, so that a
// device that underflows early fails
struct MathVerdict
{
    bool r12 = false;
    std::int64_t ulps = -1;
};

MathVerdict
mathVerdict(int k,
            float x,
            float y,
            float g,
            bool flushes)
{
    MathVerdict v;
    const float c = (float)mathCPU(k, x, y);
    const bool subnormalInput = flushes && ( (flushedFloat(x) != x) || (flushedFloat(y) != y) );
    const float ref = subnormalInput ? flushedFloat( (float)mathCPU( k, flushedFloat(x), flushedFloat(y) ) ) : c;
    v.r12 = closeFloat(g, c) || ( subnormalInput && closeFloat(g, ref) );
    if ( v.r12 && std::isfinite(ref) && std::isfinite(g) && !( flushes && (std::fabs(ref) < FLT_MIN) ) ) {
        v.ulps = ulpsBetween(g, ref);
    }

    return v;
}

// poolCap(), without a device: the larger of 256 MB and twice the largest working set, and at most 1/8 of the memory
void
checkPoolCap()
{
    using OFX::GPUDetail::poolCap;
    const std::uint64_t MB = std::uint64_t(1) << 20;
    const std::uint64_t large = 16384 * MB;
    check(poolCap(0, large) == 256 * MB && poolCap(128 * MB, large) == 256 * MB, "poolCap: at least 256 MB");
    check(poolCap(129 * MB, large) == 258 * MB && poolCap(1000 * MB, large) == 2000 * MB, "poolCap: twice a larger working set");
    check(poolCap(1025 * MB, large) == 2048 * MB, "poolCap: at most 1/8 of the device's memory");
    check(poolCap(0, 1024 * MB) == 128 * MB, "poolCap: 1/8 of a small device's memory, below 256 MB");
}

// mathVerdict() on the CPU, without a device: on a device that flushes subnormals, a result flushed to 0 where the
// reference is a small normal float (an exp that underflows early) fails the ulp bound, and the model's 0 for a
// subnormal input passes
void
checkMathVerdict()
{
    const float x = -50.f; // exp(-50) = 1.9e-22: normal, well below R12's absolute floor
    const MathVerdict early = mathVerdict(0, x, 0.f, 0.f, true);
    check(early.r12 && early.ulps > 4,
          fmt("mathVerdict: exp(-50) returned as 0 on a flushing device is %g ulp away", (double)early.ulps));
    const MathVerdict right = mathVerdict(0, x, 0.f, (float)std::exp( (double)x ), true);
    check(right.r12 && right.ulps == 0, "mathVerdict: the correctly rounded exp(-50) on a flushing device is 0 ulp away");
    const MathVerdict model = mathVerdict(4, 1e-40f, 0.5f, 0.f, true); // pow(1e-40, 0.5) = 1e-20 on the CPU, 0 flushed
    check(model.r12 && model.ulps == -1, "mathVerdict: pow of a subnormal input, 0 on a flushing device: R13's model, left to R12");
    const MathVerdict log0 = mathVerdict(2, 1e-40f, 0.f, -kInf, true); // log(0) on the device
    check(log0.r12 && log0.ulps == -1, "mathVerdict: log of a subnormal input, -inf on a flushing device, is R13's model");
}

// the math functions of sxGPUTestMath on the device against the CPU's in double, rounded to float (R12, the same NaN
// and infinity class), and within a bound in ulps of each function: those of OpenCL 1.2's full profile (OpenCL 1.2,
// Section 7.4, Table 7.1), which the CUDA, HIP and SYCL backends are held to too, and on Metal those of MSL's precise
// math ([MSL] Section 8.4, Table 8.1), which allows 4 ulp, not 3, for exp, exp2, log and log2; the square root
// correctly rounded everywhere but on SYCL (below), and the division correctly rounded everywhere, as the kernels'
// unpremultiply rules need (doc/gpu-layer.md, Section 8.4). A result counts against the correctly rounded float of the
// CPU's, so a bound of b ulp holds it within b of that float (and within b + 0.5 of the exact result); on a device that
// flushes subnormals, only results whose reference is below FLT_MIN are left to R12 (mathVerdict()). 2^20 inputs, a
// quarter each in [-100, 100] (y in [-10, 10]), of magnitude 2^-20 to 2^20 with both signs, in [0, 10] (y in [-8, 8],
// positive bases of pow), and pairs of 16 special values (zeros, infinities, NaN, subnormals, FLT_MAX, 1, 0.5, 2, the
// limits of exp, 1e4 and pi); on a device that flushes subnormals, a result may also be R13's model, the CPU's with the
// float inputs and the float result flushed to zero (explicitly: the CPU computes in double, where gpu_compare.h's
// FlushToZero would keep a float subnormal, which is a normal double)
void
checkMath(SxGPU::Device& dev,
          const Args& args)
{
    const int n = 1 << 20;
    const float special[16] = { 0.f, -0.f, kInf, -kInf, kNaN, 1e-40f, -1e-40f, FLT_MAX, 1.f, -1.f, 0.5f, 2.f, 88.7f,
                                -103.f, 1e4f, 3.14159265f };
    std::vector<float> xs(n), ys(n);
    std::mt19937 rng(12345);
    auto uniform = [&rng] { return (float)(std::int32_t)rng() * 0x1p-31f; }; // [-1, 1), the same on every platform
    for (int i = 0; i < n; ++i) {
        switch (i % 4) {
        case 0:
            xs[i] = 100.f * uniform();
            ys[i] = 10.f * uniform();
            break;
        case 1:
            xs[i] = std::copysign(std::exp2(20.f * uniform()), uniform());
            ys[i] = std::copysign(std::exp2(20.f * uniform()), uniform());
            break;
        case 2:
            xs[i] = std::fabs(10.f * uniform());
            ys[i] = 8.f * uniform();
            break;
        default:
            xs[i] = special[(i / 4) % 16];
            ys[i] = special[(i / 64) % 16];
            break;
        }
    }
    DeviceImage<float> x(dev, xs), y(dev, ys), out(dev, OfxRectI{ 0, 0, SX_GPU_TEST_MATH_RESULTS * n, 1 }, 1, -1);
    {
        OFX::GPURender r = gpuRender(dev.api(), args);
        OFX::GPUImage xi( x.image.get() ), yi( y.image.get() ), oi( out.image.get() );
        OfxsGPUProbeParams pp;
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "sxGPUTestMath", pp, { xi, yi, OFX::ofxsGPUOutput(oi) },
                  OfxRectI{ 0, 0, n, 1 } ); // (a window that the output's bounds contain)
    }
    const std::vector<float> g = out.readBack();
    static const char* names[SX_GPU_TEST_MATH_RESULTS] = { "exp", "exp2", "log", "log2", "pow", "sin", "cos", "atan2",
                                                           "fmod", "sqrt", "division", "sinpi", "cospi" };
    // OpenCL 1.2's Table 7.1 but for sqrt and the division, which it allows 3 and 2.5 ulp: 0 there, the correctly
    // rounded results that the layer requires (doc/gpu-layer.md, Section 8.4), which OpenCL gives through the build
    // option -cl-fp32-correctly-rounded-divide-sqrt, on a device that reports CL_FP_CORRECTLY_ROUNDED_DIVIDE_SQRT
    // (ofxsGPUOpenCL.cpp builds every program with it, and refuses other devices)
    static const int kUlpOpenCL[SX_GPU_TEST_MATH_RESULTS] = { 3, 3, 3, 3, 16, 4, 4, 6, 0, 0, 0, 4, 4 };
    static const int kUlpMetal[SX_GPU_TEST_MATH_RESULTS] = { 4, 4, 4, 4, 16, 4, 4, 6, 0, 0, 0, 4, 4 };
    // SYCL 2020 leaves the functions' accuracy to the backend (Section 4.17.4), and AdaptiveCpp's sycl::sqrt on an
    // NVIDIA GPU is within 1 ulp, not correctly rounded (doc/gpu-layer.md, Section 6.7)
    static const int kUlpSYCL[SX_GPU_TEST_MATH_RESULTS] = { 3, 3, 3, 3, 16, 4, 4, 6, 0, 1, 0, 4, 4 };
    const int* ulpBound = (dev.api() == GPUApiEnum::eGPUApiMetal) ? kUlpMetal
                          : isSYCL( dev.api() ) ? kUlpSYCL : kUlpOpenCL;
    for (int k = 0; k < SX_GPU_TEST_MATH_RESULTS; ++k) {
        int bad = 0, exact = 0, pastUlp = 0;
        std::int64_t worst = 0;
        for (int i = 0; i < n; ++i) {
            const float gi = g[(std::size_t)SX_GPU_TEST_MATH_RESULTS * i + k];
            const float c = (float)mathCPU(k, xs[i], ys[i]);
            const MathVerdict v = mathVerdict(k, xs[i], ys[i], gi, gFlushes);
            const bool ok = v.r12;
            worst = (std::max)(worst, v.ulps);
            if ( (v.ulps > ulpBound[k]) && (++pastUlp <= 3) ) {
                std::printf("FAIL %s(%.9g, %.9g) on the device: %.9g, on the CPU %.9g, %lld ulp apart\n", names[k], xs[i],
                            ys[i], gi, c, (long long)v.ulps);
            }
            exact += (std::memcmp(&gi, &c, sizeof(float)) == 0) || ( std::isnan(gi) && std::isnan(c) );
            if ( !ok && (++bad <= 3) ) {
                std::printf("FAIL %s(%.9g, %.9g) on the device: %.9g, on the CPU %.9g\n", names[k], xs[i], ys[i], gi, c);
            }
        }
        std::printf("%s: %d of %d results equal to the CPU's rounded result, at most %lld ulp apart\n", names[k], exact, n,
                    (long long)worst);
        check(bad == 0, names[k] + fmt(" on the device against the CPU, R12 (%g results differ)", bad));
        check(pastUlp == 0, names[k] + fmt(" on the device against the CPU, within %g ulp", ulpBound[k]) +
              fmt(" (%g results past it)", pastUlp));
    }
}

// ofxsGPUFFPow (gpu/ofxsGPUPow.h) on the device against the double power, on the cases of gpu_pow_cases.h: within the 16
// ulp that OpenCL and Metal allow the device's pow, each at most 2^-23 of the result, plus the 1e-7 of the correction.
// The plain pow(x.hi, y.hi) is past that bound at an exponent of 100, which the test checks. Then a few
// powers that the correction leaves to the plain pow: of 0, a negative x, infinity and NaN, and an overflow.
void
checkPow(SxGPU::Device& dev,
         const Args& args)
{
    const std::vector<SxGPUPow::Case> cases = SxGPUPow::cases();
    static const struct { float x, xLo, y; } special[] = { { 0.f, 1e-9f, 3.f },  { -0.f, 1e-9f, 3.f }, { kInf, 1e-9f, 3.f },
                                                          { -kInf, 1e-9f, 3.f }, { kNaN, 1e-9f, 3.f }, { -1.f, 1e-9f, 3.f },
                                                          { 10.f, -1e-7f, 100.f } };
    std::vector<float> xy;
    for (const SxGPUPow::Case& c : cases) {
        xy.insert( xy.end(), { c.xHi, c.xLo, c.yHi, c.yLo } );
    }
    for (const auto& s : special) {
        xy.insert( xy.end(), { s.x, s.xLo, s.y, 1e-9f } );
    }
    const int n = (int)(xy.size() / 4);
    DeviceImage<float> in(dev, xy), out(dev, OfxRectI{ 0, 0, 2 * n, 1 }, 1, -1);
    {
        OFX::GPURender r = gpuRender(dev.api(), args);
        OFX::GPUImage ii( in.image.get() ), oi( out.image.get() );
        OfxsGPUProbeParams pp;
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "sxGPUTestPow", pp, { ii, OFX::ofxsGPUOutput(oi) }, OfxRectI{ 0, 0, n, 1 } );
    }
    const std::vector<float> g = out.readBack();
    const double bound = 16. * 0x1p-23 + 1e-7;
    double worst = 0., plain = 0.;
    for (std::size_t i = 0; i < cases.size(); ++i) {
        worst = (std::max)( worst, SxGPUPow::error(g[2 * i], cases[i]) );
        plain = (std::max)( plain, (std::fabs(cases[i].y) <= 101.) ? SxGPUPow::error(g[2 * i + 1], cases[i]) : 0. );
    }
    std::printf("ofxsGPUFFPow: relative error at most %.3g on %d powers (plain pow, up to the exponent 100: %.3g)\n", worst,
                (int)cases.size(), plain);
    check( worst <= bound, fmt("ofxsGPUFFPow on the device: relative error %g, at most %g", worst, bound) );
    check( plain > bound, fmt("the plain pow on the device: relative error %g, past %g", plain, bound) );
    for (std::size_t i = 0; i < std::size(special); ++i) {
        const float a = g[2 * (cases.size() + i)], b = g[2 * (cases.size() + i) + 1];
        check( (a == b) || ( std::isnan(a) && std::isnan(b) ), fmt("ofxsGPUFFPow on the device at x = %g, y = %g: the plain pow", special[i].x, special[i].y) );
    }
}

void
checkErrors(SxGPU::Device& dev,
            const Args& args)
{
    DeviceImage<float> src(dev, { 0, 0, 16, 16 }, 4, 31), dst(dev, { 0, 0, 16, 16 }, 4, -1);
    OfxsGPUCopyParams p;
    std::memset( &p, 0, sizeof(p) );
    check(statusOf([&] {
        OFX::GPURender r = gpuRender(dev.api(), args);
        OFX::GPUImage s( src.image.get() ), d( dst.image.get() );
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUCopyMaskMix", p, { s, OFX::GPUImage(nullptr), OFX::GPUImage(nullptr), OFX::ofxsGPUOutput(d) },
                  OfxRectI{ 0, 0, 17, 16 } );
    }) == kOfxStatGPURenderFailed, "an output whose bounds don't contain the window fails");
    // an image whose bounds need more than its buffer holds (SYCL 2020 has no query of a USM allocation's size: there,
    // a buffer that isn't device memory of the queue's context fails instead)
    SxMock::Props big = src.props;
    big.i[kOfxImagePropBounds] = { 0, 0, 16, 40 };
    OFX::Image bigImage( big.handle() );
    if (!isSYCL( dev.api() )) {
        check(statusOf([&] {
            OFX::GPURender r = gpuRender(dev.api(), args);
            OFX::GPUImage s(&bigImage), d( dst.image.get() );
            r.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUCopyMaskMix", p, { s, OFX::GPUImage(nullptr), OFX::GPUImage(nullptr), OFX::ofxsGPUOutput(d) },
                      OfxRectI{ 0, 0, 16, 16 } );
        }) == kOfxStatGPURenderFailed, "a buffer smaller than its image's bounds fails");
    } else if ( !dev.gpu() ) {
        std::printf("not checked on a SYCL CPU device: a buffer smaller than its image's bounds, or not USM device memory "
                    "(no allocation-size query, and every pointer is host memory there)\n");
    } else {
        std::printf("not checked on SYCL: a buffer smaller than its image's bounds (no allocation-size query)\n");
        float host[16 * 16 * 4] = {};
        SxMock::Props hostProps = src.props;
        hostProps.p[kOfxImagePropData] = { static_cast<void*>(host) };
        OFX::Image hostImage( hostProps.handle() );
        check(statusOf([&] {
            OFX::GPURender r = gpuRender(dev.api(), args);
            OFX::GPUImage s(&hostImage), d( dst.image.get() );
            r.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUCopyMaskMix", p, { s, OFX::GPUImage(nullptr), OFX::GPUImage(nullptr), OFX::ofxsGPUOutput(d) },
                      OfxRectI{ 0, 0, 16, 16 } );
        }) == kOfxStatGPURenderFailed, "a buffer that isn't USM device memory of the queue's context fails");
    }
    SxMock::Props half = src.props;
    half.s[kOfxImageEffectPropPixelDepth] = { kOfxBitDepthHalf };
    OFX::Image halfImage( half.handle() );
    check(statusOf([&] { OFX::GPUImage h(&halfImage); }) == kOfxStatGPURenderFailed, "a half-float image fails");
    const SxGPU::StoredText bad("this is not a kernel");
    const OFX::GPUKernelSource badSource = { bad.embedded(), "0000000000000000000000000000000000000000000000000000000000000bad", nullptr };
    for (int i = 0; i < 2; ++i) {
        check(statusOf([&] {
            OFX::GPURender r = gpuRender(dev.api(), args);
            OFX::GPUImage s( src.image.get() ), d( dst.image.get() );
            r.launch( badSource, "ofxsGPUCopyMaskMix", p, { s, OFX::GPUImage(nullptr), OFX::GPUImage(nullptr), OFX::ofxsGPUOutput(d) }, OfxRectI{ 0, 0, 16, 16 } );
        }) == kOfxStatGPURenderFailed, i ? "a build failure is remembered" : "a build failure fails");
    }
    OFX::GPUKernelSource damaged = OFX::GPUKernels::sxGPUTestKernels;
    OFX::GPUKernelBinaries binaries = damaged.binaries ? *damaged.binaries : OFX::GPUKernelBinaries{};
    const bool fromText = (dev.api() == GPUApiEnum::eGPUApiOpenCL) || (dev.api() == GPUApiEnum::eGPUApiMetal);
    OFX::GPUEmbedded& used = fromText ? damaged.text : (dev.api() == GPUApiEnum::eGPUApiCUDA) ? binaries.cuda : binaries.hip;
    if (used.words) { // (null on SYCL, whose kernels are the plug-in's own code)
        // damaged embedded data fails the render before the driver sees any of it, and a size that no memory holds is a
        // shortage of memory; neither is a build
        damaged.sha256 = "000000000000000000000000000000000000000000000000000000000000dada";
        damaged.binaries = &binaries;
        const OFX::GPUEmbedded whole = used;
        const unsigned long builds = OFX::GPUDetail::programBuilds();
        const auto launched = [&] {
            return statusOf([&] {
                OFX::GPURender r = gpuRender(dev.api(), args);
                OFX::GPUImage s( src.image.get() ), d( dst.image.get() );
                r.launch( damaged, "ofxsGPUCopyMaskMix", p, { s, OFX::GPUImage(nullptr), OFX::GPUImage(nullptr), OFX::ofxsGPUOutput(d) }, OfxRectI{ 0, 0, 16, 16 } );
            });
        };
        used.crc32 ^= 1u;
        check(launched() == kOfxStatGPURenderFailed, "embedded kernels with another CRC-32 fail");
        used = whole;
        used.compressedSize /= 2;
        check(launched() == kOfxStatGPURenderFailed, "embedded kernels cut short fail");
        used = whole;
        used.size = (std::numeric_limits<std::size_t>::max)();
        check(launched() == kOfxStatGPUOutOfMemory, "embedded kernels without the memory to decompress them: out of "
              "memory (and the failures before were not remembered)");
        check(OFX::GPUDetail::programBuilds() == builds, "embedded kernels that don't decompress are not built");
    }
    check(statusOf([&] {
        OFX::GPURender r = gpuRender(dev.api(), args);
        r.scratch(OfxRectI{ 0, 0, 1 << 20, 1 << 20 }, 4);
    }) == kOfxStatGPUOutOfMemory, "a scratch buffer above the allocation limit: out of memory");
    // 4 x 1073758207 x 4294901765 bytes is 2^64 + 589804: the size must not wrap to a small buffer
    check(statusOf([&] {
        OFX::GPURender r = gpuRender(dev.api(), args);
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
        OFX::GPURender r = gpuRender(dev.api(), args);
        OFX::GPUImage s( src.image.get() ), d( dst.image.get() );
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "sxGPUNoSuchKernel", p, { s, OFX::GPUImage(nullptr), OFX::GPUImage(nullptr), OFX::ofxsGPUOutput(d) },
                  OfxRectI{ 0, 0, 16, 16 } );
    }) == kOfxStatGPURenderFailed, "a kernel that the source doesn't have fails");
    check(statusOf([&] {
        OFX::GPURender r = gpuRender(dev.api(), args);
        const OfxsGPUWeight w = { 1.f, 0.f };
        r.upload(&w, 0);
    }) == kOfxStatGPURenderFailed, "an empty table fails");
    if ( dev.outOfOrderQueue() ) {
        const Args ooo = renderArgs( dev, dev.outOfOrderQueue() );
        check(statusOf([&] { OFX::GPURender r = gpuRender(dev.api(), ooo); }) == kOfxStatGPURenderFailed, "an out-of-order OpenCL queue fails");
    }
    Args noQueue = args;
    noQueue.pOpenCLCmdQ = noQueue.pMetalCmdQ = noQueue.pCudaStream = noQueue.hipStream = noQueue.syclQueue = nullptr;
    if (dev.api() == GPUApiEnum::eGPUApiCUDA) {
        // a host without CUDA streams: the render uses the current context's default stream (checkReturnTime: and
        // completes before it returns)
        check(statusOf([&] { OFX::GPURender r = gpuRender(dev.api(), noQueue); }) == 0, "a CUDA render without a stream");
    } else {
        check(statusOf([&] { OFX::GPURender r = gpuRender(dev.api(), noQueue); }) == kOfxStatGPURenderFailed, "no queue fails");
    }
}

// a render that fails after a first pass: on Metal, nothing of it runs (the command buffer is not committed), unless
// the first pass ended a group of launches (GPURender::endGroup), which then runs; on OpenCL the first pass, already
// enqueued, runs (Section 6.8). And the program cache: one build per device and source,
// a failed build remembered, a rebuild after the last unload.
void
checkFailedRenderAndCache(SxGPU::Device& dev,
                          const Args& args)
{
    DeviceImage<float> src(dev, { 0, 0, 16, 16 }, 4, 31), dst(dev, { 0, 0, 16, 16 }, 4, -1), smallImg(dev, { 0, 0, 4, 4 }, 4, -1);
    OfxsGPUCopyParams p;
    std::memset( &p, 0, sizeof(p) );
    for (int how = 0; how < 3; ++how) {
        DeviceImage<float> out(dev, { 0, 0, 16, 16 }, 4, -1); // zeros: a pass that ran leaves non-zero values
        const OfxStatus st = statusOf([&] {
            OFX::GPURender r = gpuRender(dev.api(), args);
            OFX::GPUImage s( src.image.get() ), d( out.image.get() ), sm( smallImg.image.get() );
            p.srcDesc = s.desc();
            p.dstDesc = d.desc();
            p.mm.mix = 1.f;
            p.mm.mixClamp = OFXS_GPU_MIX_CLAMP;
            r.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUCopyMaskMix", p, { s, OFX::GPUImage(nullptr), OFX::GPUImage(nullptr), OFX::ofxsGPUOutput(d) },
                      OfxRectI{ 0, 0, 16, 16 } );
            if (how == 2) {
                r.endGroup(); // committed on Metal: it runs although the render fails
            }
            if (how != 1) {
                // the second pass fails in the layer: its output doesn't contain the window
                r.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUCopyMaskMix", p, { s, OFX::GPUImage(nullptr), OFX::GPUImage(nullptr), OFX::ofxsGPUOutput(sm) },
                          OfxRectI{ 0, 0, 16, 16 } );
            } else {
                r.scratch(OfxRectI{ 0, 0, 1 << 20, 1 << 20 }, 4); // a later allocation fails
            }
        });
        check(st != 0, fmt("a render that fails after its first pass (case %g) fails", how));
        const std::vector<float> g = out.readBack();
        const bool ran = std::any_of(g.begin(), g.end(), [](float v) { return v != 0.f; });
        if (dev.api() == GPUApiEnum::eGPUApiMetal) {
            check(ran == (how == 2), fmt("Metal: nothing of a failed render runs but the groups it ended (case %g)", how));
        } else {
            std::printf("%s: the first pass of a failed render (case %d) %s\n", apiName( dev.api() ), how, ran ? "ran, as Section 6.8 says" : "did not run");
        }
    }
    const unsigned long b0 = OFX::GPUDetail::programBuilds();
    {
        OFX::GPURender r = gpuRender(dev.api(), args);
        OFX::GPUImage s( src.image.get() ), d( dst.image.get() );
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUCopyMaskMix", p, { s, OFX::GPUImage(nullptr), OFX::GPUImage(nullptr), OFX::ofxsGPUOutput(d) },
                  OfxRectI{ 0, 0, 16, 16 } );
    }
    check(OFX::GPUDetail::programBuilds() == b0, "the program cache: no second build of a source on a device");
    const SxGPU::StoredText bad("this is not a kernel either");
    const OFX::GPUKernelSource badSource = { bad.embedded(), "00000000000000000000000000000000000000000000000000000000000bad02", nullptr };
    for (int i = 0; i < 2; ++i) {
        statusOf([&] {
            OFX::GPURender r = gpuRender(dev.api(), args);
            OFX::GPUImage s( src.image.get() ), d( dst.image.get() );
            r.launch( badSource, "ofxsGPUCopyMaskMix", p, { s, OFX::GPUImage(nullptr), OFX::GPUImage(nullptr), OFX::ofxsGPUOutput(d) }, OfxRectI{ 0, 0, 16, 16 } );
        });
    }
    check(OFX::GPUDetail::programBuilds() == b0 + 1, "the program cache: a failed build is remembered, not tried again");
    // the last unload releases the cache; the next render builds again
    OFX::ofxsGPUUnload();
    OFX::ofxsGPULoad();
    check(statusOf([&] {
        OFX::GPURender r = gpuRender(dev.api(), args);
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

// a chain: each render reads the image that the one before writes, in two images used in turn, while the queue is held, so
// that no render has run when the last one returns. The result is that of the same renders with a wait after each, bit for
// bit. Each render is a separable filter with its own weights, in a scratch buffer and an uploaded one, which the layer may
// take back from the render before. The chain is on one queue, then on two in turn, which the host orders on the device
void
checkChain(SxGPU::Device& dev,
           const Args& args)
{
    const int count = 7; // (odd: the last render is on the first queue)
    const OfxRectI window = { 0, 0, 317, 211 };
    const int radius = 2;
    std::vector<float> samples( (std::size_t)(window.x2 * 4 + 2) * window.y2 );
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = pick( (int)i, 3, 4, 77 ) % 1024 / 1024.f;
    }
    void* const queues[2] = { dev.queue(), dev.otherQueue() };
    const Args queueArgs[2] = { args, renderArgs(dev, queues[1]) };
    const auto render = [&](const Args& a, int i, DeviceImage<float>& src, DeviceImage<float>& dst) {
        const std::vector<double> w = { 0.1 + 0.01 * i, 0.2, 0.4 - 0.03 * i, 0.15, 0.15 + 0.02 * i };
        const std::optional<OFX::GPUWeightTable> table = OFX::ofxsGPUWeightTable(w);
        OFX::GPURender r = gpuRender(dev.api(), a);
        OFX::GPUImage s( src.image.get() ), d( dst.image.get() );
        OFX::GPUBuffer scratch = r.scratch(window, 4);
        OFX::GPUBuffer weights = r.upload( table->weights.data(), table->weights.size() );
        OfxsGPUFilter1DParams p;
        std::memset( &p, 0, sizeof(p) );
        p.srcDesc = s.desc();
        p.dstDesc = scratch.desc();
        p.edgeRect = { window.x1, window.y1, window.x2, window.y2 };
        p.edge = OFXS_GPU_EDGE_NEAREST;
        p.radius = radius;
        p.reduction = OFXS_GPU_REDUCE_SUM;
        p.scaleUp = table->scaleUp;
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUFilter1D", p, { s, weights, OFX::ofxsGPUOutput(scratch) }, window );
        p.srcDesc = scratch.desc();
        p.dstDesc = d.desc();
        p.axis = 1;
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUFilter1D", p, { scratch, weights, OFX::ofxsGPUOutput(d) }, window );
    };
    std::vector<float> expected;
    {
        DeviceImage<float> a(dev, window, 4, samples), b(dev, window, 4, -1);
        for (int i = 0; i < count; ++i) {
            DeviceImage<float>& dst = (i % 2) ? a : b;
            render(args, i, (i % 2) ? b : a, dst);
            expected = dst.readBack(); // (waits for the render)
        }
    }
    const auto distinct = std::minmax_element( expected.begin(), expected.end() );
    check(*distinct.second > *distinct.first && std::isfinite(*distinct.second), "a chain of renders: the renders one at a time");
    for (int nQueues = 1; nQueues <= 2; ++nQueues) {
        const std::string name = (nQueues == 1) ? "a chain of renders on a held queue" : "a chain of renders on two queues, the first one held";
        if ( (nQueues == 2) && !dev.canOrderQueues() ) {
            std::printf( "%s: not tested with this API\n", name.c_str() );
            break;
        }
        bool ordered = true;
        bool held = false;
        for (int factor = 1; (factor <= 2) && !held && ordered; factor *= 2) { // (see checkSubmissions())
            DeviceImage<float> a(dev, window, 4, samples), b(dev, window, 4, -1);
            // (on NVIDIA, the first kernel that takes an OpenCL buffer made with CL_MEM_COPY_HOST_PTR, as the test's are,
            // waits for the queue: doc/gpu-layer.md, Section 6.3)
            render(args, 0, a, b);
            b.readBack();
            void* gate = dev.holdQueue(factor);
            check(gate != nullptr, name + ": the test holds the queue");
            if (!gate) {
                return;
            }
            SxGPU::GateWatchdog watchdog(dev, gate);
            const auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < count && ordered; ++i) {
                const int q = i % nQueues;
                if ( (nQueues == 2) && (i > 0) ) {
                    ordered = dev.orderQueues(queues[q], queues[1 - q]);
                }
                if (ordered) {
                    render(queueArgs[q], i, (i % 2) ? b : a, (i % 2) ? a : b);
                }
            }
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            held = !watchdog.open();
            const std::vector<float> got = ( (count % 2) ? b : a ).readBack();
            check(ordered, name + ": the test orders the queues");
            if (ordered) {
                std::printf("%s: %d renders returned in %.3f ms\n", name.c_str(), count, ms);
                check(std::memcmp( got.data(), expected.data(), got.size() * sizeof(float) ) == 0, name + ": the result of the renders one at a time");
            }
        }
        check(held || !ordered, name + ": no render waits for the one before");
    }
}

// the submissions of the past renders, which replace a driver callback (doc/gpu-layer.md, Section 7): a render keeps
// its submission, and the next render polls them without waiting for those still queued (a held queue), releases the
// finished ones and logs a failed one; at most Submissions::kMax are kept; the last ofxsGPUUnload() releases them all
// without waiting. The failed and the kept-queued submissions beyond a held queue's are the device's stand-ins
// (gpu_runtime_device.h)
void
checkSubmissions(SxGPU::Device& dev,
                 const Args& args)
{
    using OFX::GPUDetail::pendingSubmissions;
    const std::size_t kMax = OFX::GPUDetail::Submissions<int>::kMax;
    DeviceImage<float> src(dev, { 0, 0, 16, 16 }, 4, 31), dst(dev, { 0, 0, 16, 16 }, 4, -1);
    OfxsGPUCopyParams p;
    std::memset( &p, 0, sizeof(p) );
    const auto render = [&] {
        OFX::GPURender r = gpuRender(dev.api(), args);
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

    // a held queue (Device::holdQueue()): the renders return, keep their queued submissions, and each polls them
    // without waiting (a few: a Metal queue blocks a new command buffer while 64 are uncompleted, its default
    // maxCommandBufferCount). A hold that ends before the renders have returned (OpenCL's busy kernel, too short on the
    // device, or renders that waited for it) is tried once more, twice as long; Metal's watchdog opens the queue after
    // 20 s if a render waits for it. No render waits, even the first, whose start releases the previous render's
    // submission: on OpenCL its buffers go to the pool, whereas NVIDIA's release of a buffer used on the queue would
    // wait until the hold has run (Sections 4.3 and 6.3; without the pool, that first render took the whole hold).
    bool held = false;
    double slowest = 0.;
    for (int factor = 1; (factor <= 2) && !held; factor *= 2) {
        void* gate = dev.holdQueue(factor);
        check(gate != nullptr, "the test holds the queue");
        if (!gate) {
            break;
        }
        SxGPU::GateWatchdog watchdog(dev, gate);
        slowest = 0.;
        for (int i = 0; i < 8; ++i) {
            const auto t0 = std::chrono::steady_clock::now();
            render();
            slowest = std::max( slowest, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() );
        }
        const double n = kept();
        held = !watchdog.open();
        if (held) {
            check(n == 8, fmt("the renders on a held queue keep their queued submissions (%g kept)", n));
        } else if (factor == 1) {
            std::printf("the hold ended before the renders on it returned: once more, twice as long\n");
        }
        dst.readBack();
    }
    check(held, "the renders on a held queue return without waiting for it (the hold outlasted them)");
    std::printf("renders on a held queue: the slowest returned in %.3f ms\n", slowest);
    check(slowest < 100., fmt("no render on a held queue waits, the first included (the slowest took %g ms)", slowest));

    // the finished renders' buffers are kept for reuse (OpenCL), and ofxsGPUPurge() releases them and the finished
    // submissions
    OFX::GPUDetail::retireSubmissions(false);
#ifndef __APPLE__
    if (dev.api() == GPUApiEnum::eGPUApiOpenCL) {
        check(OFX::GPUDetail::openCLPoolStats().bytes > 0, "the finished renders' buffers are kept for reuse");
    }
#endif
#ifdef OFXS_GPU_HAVE_SYCL
    if (isSYCL( dev.api() )) {
        check(OFX::GPUDetail::syclPoolBytes() > 0, "the finished renders' buffers are kept for reuse");
    }
#endif
    render();
    dst.readBack();
    OFX::ofxsGPUPurge();
    check(pendingSubmissions() == 0, fmt("ofxsGPUPurge() releases the finished submissions (%g kept)", kept()));
#ifndef __APPLE__
    if (dev.api() == GPUApiEnum::eGPUApiOpenCL) {
        check(OFX::GPUDetail::openCLPoolStats().bytes == 0, "ofxsGPUPurge() releases the buffers kept for reuse");
    }
#endif
#ifdef OFXS_GPU_HAVE_SYCL
    if (isSYCL( dev.api() )) {
        check(OFX::GPUDetail::syclPoolBytes() == 0, "ofxsGPUPurge() releases the buffers kept for reuse");
    }
#endif

    // at most Submissions::kMax are kept: past it, the oldest are released (submissions that stay queued)
    for (std::size_t i = 0; i < kMax + 6; ++i) {
        OFX::GPUDetail::keepSubmission( dev.api(), dev.fakeSubmission(false, nullptr) );
    }
    check(pendingSubmissions() == kMax, fmt("at most Submissions::kMax submissions are kept (%g)", kept()));
    // the last unload releases every submission, the queued ones too, and waits for no queue (no command waits on
    // these stand-ins, OpenCL user events: releasing them is defined); on SYCL, it waits for them, since AdaptiveCpp's
    // runtime calls the plug-in's kernel launchers until they have run (Section 6.7): the stand-ins run first
    if (isSYCL( dev.api() )) {
        std::printf("SYCL: the last unload waits for the queued submissions: the stand-ins run first\n");
        dst.readBack();
    }
    OFX::ofxsGPUUnload();
    check(pendingSubmissions() == 0, fmt("the last ofxsGPUUnload() releases every submission, queued ones too (%g kept)", kept()));
    OFX::ofxsGPULoad();

    // a failed submission is logged at the next render, once, and released (SYCL events carry no error status: a
    // kernel's fault reaches the host's asynchronous handler only)
    if (isSYCL( dev.api() )) {
        std::printf("not checked on SYCL: a failed submission (SYCL events carry no error)\n");

        return;
    }
    std::string key;
    void* failed = dev.fakeSubmission(true, &key);
    check(failed != nullptr && !OFX::GPUDetail::loggedOnce(key), "a failed submission, not logged yet: " + key);
    OFX::GPUDetail::keepSubmission(dev.api(), failed);
    render();
    check(OFX::GPUDetail::loggedOnce(key), "a failed submission is logged at the next render: " + key);
    check(pendingSubmissions() <= 1, fmt("the failed submission is released (%g kept)", kept()));
    dst.readBack();
}

#ifdef OFXS_GPU_HAVE_SYCL
// the SYCL buffer pool (Section 6.7, the pool of Section 4.3): a render whose buffers are of a size class that the
// pool has takes them; an allocation that fails releases the pool and is tried once more, then fails with
// kOfxStatGPUOutOfMemory
void
checkSYCLPool(SxGPU::Device& dev,
              const Args& args)
{
    using OFX::GPUDetail::syclPoolBytes;
    DeviceImage<float> probe(dev, { 0, 0, 1, 1 }, 1, -1);
    const auto render = [&](const OfxRectI& window) {
        OFX::GPURender r = gpuRender(dev.api(), args);
        OFX::GPUBuffer out = r.scratch(window, 4);
        R::SxGPUBusyParams p;
        p.iterations = 1;
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "sxGPUTestBusy", p, { OFX::ofxsGPUOutput(out) }, window );
    };
    OFX::ofxsGPUPurge();
    render( OfxRectI{ 0, 0, 1000, 700 } );
    probe.readBack();
    OFX::GPUDetail::retireSubmissions(false);
    const std::size_t pooled = syclPoolBytes();
    {
        OFX::GPURender r = gpuRender(dev.api(), args);
        static_cast<void>( r.scratch(OfxRectI{ 0, 0, 990, 690 }, 4) ); // (allocated, not used)
        check(pooled > 0 && syclPoolBytes() < pooled, "a render takes the pool's buffers of its size classes");
    }
    probe.readBack();
    OFX::GPUDetail::retireSubmissions(false);
    OFX::GPUDetail::failSYCLAllocations(1);
    check(statusOf([&] { render( OfxRectI{ 0, 0, 300, 200 } ); }) == 0 && syclPoolBytes() == 0,
          "an allocation that fails releases the pool, and succeeds when tried once more");
    probe.readBack();
    OFX::GPUDetail::retireSubmissions(false);
    OFX::ofxsGPUPurge();
    OFX::GPUDetail::failSYCLAllocations(2);
    check(statusOf([&] { render( OfxRectI{ 0, 0, 300, 200 } ); }) == kOfxStatGPUOutOfMemory,
          "an allocation that fails twice: kOfxStatGPUOutOfMemory");
    OFX::GPUDetail::failSYCLAllocations(0);
    probe.readBack();
    OFX::ofxsGPUPurge();
}
#endif

#ifndef __APPLE__
// the OpenCL buffer pool (Section 4.3): the size classes are at most 2^(1/2) apart; a render reuses a buffer of its
// class, and takes only the buffers of its own queue; an allocation that fails for want of memory releases the
// context's pool and is tried once more, then fails with kOfxStatGPUOutOfMemory; an enqueue that fails so releases
// the pool. On a GPU, or with SX_GPU_POOL_STUDY=1, renders whose windows vary are measured (no check): the median and
// the slowest render, the evictions and allocations during the slowest, the evictions past the cap and the pool's peak
void
checkPool(SxGPU::Device& dev,
          const Args& args)
{
    using OFX::GPUDetail::openCLPoolStats;
    DeviceImage<float> probe(dev, { 0, 0, 1, 1 }, 1, -1);
    const auto render = [&](const Args& a,
                            const OfxRectI& window) {
        OFX::GPURender r = gpuRender(dev.api(), a);
        OFX::GPUBuffer out = r.scratch(window, 4);
        R::SxGPUBusyParams p;
        p.iterations = 1;
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "sxGPUTestBusy", p, { OFX::ofxsGPUOutput(out) }, window );
    };
    const OfxRectI w{ 0, 0, 300, 200 };
    OFX::ofxsGPUPurge();

    // the size classes: at least the size asked for, at most 2^(1/2) larger past the rounding to 256 bytes, and both
    // 2^n and 2^(n+1/2) classes
    {
        using OFX::GPUDetail::openCLSizeClass;
        bool bounded = true;
        std::size_t halfSteps = 0, powers = 0;
        unsigned int seed = 777;
        for (int i = 0; i < 100000; ++i) {
            seed = seed * 1664525u + 1013904223u;
            // sizes from 1 byte to 2^31, spread over the exponents
            const std::size_t bytes = std::max<std::size_t>( 1, static_cast<std::size_t>( std::ldexp( 1. + (seed >> 8) / 16777216., (seed >> 3) % 31 ) ) );
            const std::size_t c = openCLSizeClass(bytes);
            bounded = bounded && (c >= bytes) && (c <= 1.415 * bytes + 256) && ( (bytes < (1u << 20)) || (c <= 1.415 * bytes) );
            ( (c & (c - 1)) == 0 ? powers : halfSteps ) += 1;
        }
        check(bounded, "a size class holds its size, and is at most 2^(1/2) larger (past the rounding to 256 bytes)");
        check(halfSteps > 0 && powers > 0, fmt("both 2^n and 2^(n+1/2) classes occur (%g half steps)", static_cast<double>(halfSteps)));
        check(openCLSizeClass(700) == 768 && openCLSizeClass(1048577) == 1482752, "the classes of 700 and of 2^20 + 1 bytes");
    }

    // two windows of one class (1000x700 and 990x690, float RGBA): the second render allocates nothing
    render(args, OfxRectI{ 0, 0, 1000, 700 });
    probe.readBack();
    OFX::GPUDetail::retireSubmissions(false);
    {
        const std::size_t allocations = openCLPoolStats().allocations;
        render(args, OfxRectI{ 0, 0, 990, 690 });
        check(openCLPoolStats().allocations == allocations, "a render reuses the pool's buffers of its size classes");
    }
    probe.readBack();
    OFX::ofxsGPUPurge();

    // two queues of one context: a render on the second takes none of the first's buffers
    void* other = dev.otherQueue();
    check(other != nullptr, "a second in-order queue of the context");
    if (other) {
        const Args args2 = renderArgs(dev, other);
        render(args, w);
        probe.readBack();
        OFX::GPUDetail::retireSubmissions(false);
        const std::size_t pooled = openCLPoolStats().bytes;
        {
            OFX::GPURender r = gpuRender(dev.api(), args2);
            static_cast<void>( r.scratch(w, 4) ); // (allocated, not used)
            check(openCLPoolStats().bytes == pooled, "a render on another queue takes none of the first queue's buffers");
        }
        const std::size_t both = openCLPoolStats().bytes; // (the second queue's render gave its buffer to the pool)
        {
            OFX::GPURender r = gpuRender(dev.api(), args);
            static_cast<void>( r.scratch(w, 4) ); // (allocated, not used)
            check(openCLPoolStats().bytes < both, "a render on the first queue reuses its buffers");
        }
        OFX::ofxsGPUPurge();
    }

    // out of memory: the pool is released and the allocation tried once more
    render(args, w);
    probe.readBack();
    OFX::GPUDetail::retireSubmissions(false);
    const std::size_t purges = openCLPoolStats().outOfMemoryPurges;
    const OfxRectI w2{ 0, 0, 1000, 700 }; // (a size class that the pool doesn't have)
    OFX::GPUDetail::failOpenCLAllocations(1);
    check(statusOf([&] { render(args, w2); }) == 0 && openCLPoolStats().outOfMemoryPurges == purges + 1,
          "an allocation that fails for want of memory releases the pool, and succeeds when tried once more");
    probe.readBack();
    OFX::GPUDetail::retireSubmissions(false);
    OFX::ofxsGPUPurge(); // (else the render could take the previous one's buffer from the pool, and allocate nothing)
    OFX::GPUDetail::failOpenCLAllocations(2);
    check(statusOf([&] { render(args, w2); }) == kOfxStatGPUOutOfMemory,
          "an allocation that fails twice for want of memory: kOfxStatGPUOutOfMemory");
    OFX::GPUDetail::failOpenCLAllocations(0);
    probe.readBack();

    // an enqueue that fails for want of memory (NVIDIA reports a shortage at the first write or launch that uses a
    // buffer): kOfxStatGPUOutOfMemory, and the context's pool is released for the host's retry. The pool keeps the
    // scratch of a 1000x700 render, which the failed 300x200 render doesn't use: only the failed render's own buffers
    // are kept after it
    OFX::ofxsGPUPurge();
    render(args, w2);
    probe.readBack();
    OFX::GPUDetail::retireSubmissions(false);
    {
        const std::size_t large = OFX::GPUDetail::openCLSizeClass(std::size_t(1000) * 700 * 4 * sizeof(float));
        const std::size_t before = openCLPoolStats().outOfMemoryPurges;
        const bool kept = openCLPoolStats().bytes >= large;
        OFX::GPUDetail::failOpenCLEnqueues(1);
        const OfxStatus st = statusOf([&] { render(args, w); });
        OFX::GPUDetail::failOpenCLEnqueues(0);
        check(kept && st == kOfxStatGPUOutOfMemory && openCLPoolStats().outOfMemoryPurges == before + 1 &&
              openCLPoolStats().bytes < large,
              "an enqueue that fails for want of memory: kOfxStatGPUOutOfMemory, and the pool is released");
    }
    probe.readBack();
    const char* studyEnv = std::getenv("SX_GPU_POOL_STUDY");
    if ( !dev.gpu() && !( studyEnv && (std::string(studyEnv) == "1") ) ) {
        std::printf("renders of varying windows: not measured on a CPU device (SX_GPU_POOL_STUDY=1 measures them)\n");
        OFX::ofxsGPUPurge();

        return;
    }

    // renders whose windows vary: random windows over the whole range, and a viewer's pans and zooms (windows from
    // 960x540 to 1920x1080)
    const auto study = [&](const char* what,
                           int w0,
                           int w1,
                           int h0,
                           int h1) {
        OFX::ofxsGPUPurge();
        const std::size_t evictions = openCLPoolStats().evictions;
        unsigned int seed = 12345;
        const auto next = [&seed](int lo, int hi) {
            seed = seed * 1664525u + 1013904223u;

            return lo + static_cast<int>( (seed >> 8) % static_cast<unsigned int>(hi - lo + 1) );
        };
        std::vector<double> times;
        double slowest = -1.;
        std::size_t slowEvictions = 0, slowAllocations = 0; // (during the slowest render)
        for (int i = 0; i < 200; ++i) {
            const OfxRectI win{ 0, 0, next(w0, w1), next(h0, h1) };
            const OFX::GPUDetail::OpenCLPoolStats s0 = openCLPoolStats();
            const auto t0 = std::chrono::steady_clock::now();
            render(args, win);
            times.push_back( std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() );
            const OFX::GPUDetail::OpenCLPoolStats s1 = openCLPoolStats();
            if (times.back() > slowest) {
                slowest = times.back();
                slowEvictions = s1.evictions - s0.evictions;
                slowAllocations = s1.allocations - s0.allocations;
            }
        }
        probe.readBack();
        std::sort( times.begin(), times.end() );
        const OFX::GPUDetail::OpenCLPoolStats st = openCLPoolStats();
        std::printf("200 renders of %s (float RGBA): the median returned in %.3f ms, the slowest in %.3f ms (%zu buffers "
                    "evicted and %zu created during it), %zu buffers evicted past the cap, a peak of %.1f MB kept\n",
                    what, times[100], slowest, slowEvictions, slowAllocations, st.evictions - evictions, st.peakKept / 1048576.);
    };
    study("random windows from 64x64 to 3840x2160", 64, 3840, 64, 2160);
    study("a viewer's windows from 960x540 to 1920x1080", 960, 1920, 540, 1080);
    OFX::ofxsGPUPurge();
}
#endif

// a render returns without waiting for its kernels (Sections 6.3 and 6.4): a busy kernel over 1920x1080, longer until
// the render and the wait after it take 40 ms or more; then three more renders of that kernel, the best of which must
// return in less than half of its time (a render that waits always does; one stalled by another process using the
// device only sometimes). On NVIDIA's OpenCL, releasing a buffer that a queued kernel uses waits for the kernel.
#ifdef OFXS_GPU_HAVE_CUDA
// a copy of 16x16 float RGBA pixels from src to dst, in a render of its own: its status
int
renderCopy(SxGPU::Device& dev,
           const Args& a,
           DeviceImage<float>& src,
           DeviceImage<float>& dst)
{
    return statusOf([&] {
        OFX::GPURender r = gpuRender(dev.api(), a);
        OFX::GPUImage s( src.image.get() ), d( dst.image.get() );
        OfxsGPUCopyParams p;
        std::memset( &p, 0, sizeof(p) );
        p.srcDesc = s.desc();
        p.dstDesc = d.desc();
        p.mm.mix = 1.f;
        p.mm.mixClamp = OFXS_GPU_MIX_CLAMP;
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "ofxsGPUCopyMaskMix", p,
                  { s, OFX::GPUImage(nullptr), OFX::GPUImage(nullptr), OFX::ofxsGPUOutput(d) },
                  OfxRectI{ 0, 0, 16, 16 } );
    });
}

// the submissions left once the device has run its work: none ("the queued work" of dst, then ofxsGPUPurge())
std::size_t
settledSubmissions(const DeviceImage<float>& dst)
{
    dst.readBack();
    OFX::ofxsGPUPurge();

    return OFX::GPUDetail::pendingSubmissions();
}

// CUDA: the layer's memory pool (doc/gpu-layer.md, Section 6.5): the device memory of a finished render's buffers stays
// with the pool when the host synchronizes, all of it even past the floor of 256 MB, and the next renders reuse it;
// ofxsGPUPurge() and the last unload give it back; a shortage of memory fails the render with kOfxStatGPUOutOfMemory,
// and the next one renders
void
checkCUDAPool(SxGPU::Device& dev,
              const Args& args)
{
    using OFX::GPUDetail::cudaPoolBytes;
    const OfxRectI window = { 0, 0, 3840, 2160 };
    const std::size_t kBuffer = std::size_t(3840) * 2160 * 16; // (bytes: 133 MB)
    DeviceImage<float> probe(dev, { 0, 0, 1, 1 }, 1, -1);
    const auto render = [&](int buffers) {
        OFX::GPURender r = gpuRender(dev.api(), args);
        R::SxGPUBusyParams p;
        p.iterations = 1;
        for (int i = 0; i < buffers; ++i) {
            OFX::GPUBuffer out = r.scratch(window, 4);
            r.launch( OFX::GPUKernels::sxGPUTestKernels, "sxGPUTestBusy", p, { OFX::ofxsGPUOutput(out) }, window );
        }
    };
    const auto megabytes = [](std::size_t bytes) { return static_cast<double>(bytes) / 1e6; };
    probe.readBack(); // (waits for the past renders)
    OFX::ofxsGPUPurge();
    check(cudaPoolBytes() == 0, fmt("ofxsGPUPurge() empties the pool (%g MB kept)", megabytes( cudaPoolBytes() )));
    for (int buffers : { 1, 3 }) { // (3: 398 MB, more than the floor)
        // (the driver may hold a little more than the buffers)
        const std::uint64_t cap = OFX::GPUDetail::poolCap( buffers * kBuffer, dev.memory() );
        if (cap < buffers * kBuffer * 9 / 8) {
            std::printf("the pool with %g MB of buffers: not checked, its bound on this device is %g MB\n",
                        megabytes(buffers * kBuffer), megabytes( static_cast<std::size_t>(cap) ));
            continue;
        }
        render(buffers);
        probe.readBack();
        const std::size_t kept = cudaPoolBytes();
        check(kept >= buffers * kBuffer, fmt("the pool keeps a finished render's buffers (%g MB)", megabytes(kept)));
        for (int i = 0; i < 4; ++i) {
            render(buffers);
            probe.readBack();
        }
        check(cudaPoolBytes() == kept, fmt("the next renders reuse them (%g MB)", megabytes( cudaPoolBytes() )));
    }
    OFX::GPUDetail::failCUDAAllocations(1);
    check(statusOf([&] { render(1); }) == kOfxStatGPUOutOfMemory, "an allocation that fails: kOfxStatGPUOutOfMemory");
    check(statusOf([&] { render(1); }) == 0, "the next render finds the memory");
    probe.readBack();
    OFX::ofxsGPUPurge();
    check(cudaPoolBytes() == 0, fmt("ofxsGPUPurge() gives the memory back (%g MB kept)", megabytes( cudaPoolBytes() )));
    render(1);
    probe.readBack();
    OFX::ofxsGPUUnload();
    check(cudaPoolBytes() == 0, "the last ofxsGPUUnload() empties the pool");
    OFX::ofxsGPULoad();
    check(statusOf([&] { render(1); }) == 0, "a render after that unload");
    probe.readBack();
}

// CUDA: a host may destroy a context after the layer has kept a render's submission and its module there, and
// render again in another context (doc/gpu-layer.md, Section 6.5, "Context"): the layer drops them without calling
// into the destroyed context, at the next render and at the last unload; and a render without a stream whose kernel
// faults fails, so that the host renders on the CPU. (The driver itself refuses a destroyed context's event, so this
// checks the layer's survival; checkResetContext() checks the context-id check.)
void
checkHostContexts(SxGPU::Device& dev,
                  const Args& args)
{
    void* q = dev.transientQueue();
    if (!q) {
        std::printf("a destroyed host context: not checked, no context of the test's own\n");

        return;
    }
    const Args transient = renderArgs(dev, q);
    {
        DeviceImage<float> src(dev, { 0, 0, 16, 16 }, 4, 31), dst(dev, { 0, 0, 16, 16 }, 4, -1);
        check(renderCopy(dev, transient, src, dst) == 0, "a render in a context that the host made (its module loads)");
        void* gate = dev.holdTransient();
        check(gate != nullptr, "the test holds the stream of the host's context");
        check(renderCopy(dev, transient, src, dst) == 0 && OFX::GPUDetail::pendingSubmissions() >= 1,
              "a render on that held stream keeps its submission");
        if (gate) {
            dev.openGate(gate);
        }
    }
    dev.destroyTransient(); // (the kept submission's event and the module go with the context)
    {
        DeviceImage<float> src(dev, { 0, 0, 16, 16 }, 4, 31), dst(dev, { 0, 0, 16, 16 }, 4, -1);
        check(renderCopy(dev, args, src, dst) == 0,
              "a render after the host destroyed a context with a kept submission");
        const std::size_t kept = settledSubmissions(dst);
        check(kept == 0, fmt("the destroyed context's submission is released (%g kept)", (double)kept));
        // a render without a stream, whose kernel's fault (failCUDAPolls(): the wait after the kernel reports one)
        // fails it
        Args noStream = args;
        noStream.pCudaStream = nullptr;
        OFX::GPUDetail::failCUDAPolls(1);
        check(renderCopy(dev, noStream, src, dst) == kOfxStatGPURenderFailed,
              "a render without a stream whose kernel faults fails with kOfxStatGPURenderFailed");
        check(renderCopy(dev, noStream, src, dst) == 0,
              "the next render without a stream loads the kernels again and renders");
    }
    OFX::ofxsGPUUnload(); // (the destroyed context's module: dropped, not unloaded)
    OFX::ofxsGPULoad();
    {
        DeviceImage<float> src(dev, { 0, 0, 16, 16 }, 4, 31), dst(dev, { 0, 0, 16, 16 }, 4, -1);
        check(renderCopy(dev, args, src, dst) == 0 && settledSubmissions(dst) == 0,
              "a render after the last unload that followed the destroyed context's");
    }
}

// CUDA: a host that resets its device (cuDevicePrimaryCtxReset, as the runtime's cudaDeviceReset does) keeps the
// primary context's handle, which gets another id, and the reset releases the module and the event that the layer
// kept from before. Pushing the context still succeeds, so only the layer's id check (doc/gpu-layer.md, Section 6.5,
// "Context") keeps it from calling into them: the layer must count the kept event that it drops without a call, and
// keep nothing of the context. Run at the end, since the reset releases every buffer and stream of the context.
void
checkResetContext(SxGPU::Device& dev,
                  const Args& args)
{
    {
        DeviceImage<float> src(dev, { 0, 0, 16, 16 }, 4, 31), dst(dev, { 0, 0, 16, 16 }, 4, -1);
        check(renderCopy(dev, args, src, dst) == 0, "a render in the primary context before its reset");
        void* gate = dev.holdQueue(1);
        check(gate != nullptr, "the test holds the primary context's stream");
        check(renderCopy(dev, args, src, dst) == 0 && OFX::GPUDetail::pendingSubmissions() >= 1,
              "a render on that held stream keeps its submission");
        if (gate) {
            dev.openGate(gate);
        }
        dst.readBack(); // (the buffers go before the reset, which releases them)
    }
    const unsigned long before = OFX::GPUDetail::staleCUDAPlaces();
    const int reset = dev.resetContext();
    if (reset == 0) {
        std::printf("a reset host context: not checked, the driver kept the context's id\n");

        return;
    }
    check(reset == 1, "the test resets the primary context");
    if (reset != 1) {
        return;
    }
    const Args after = renderArgs( dev, dev.queue() );
    {
        DeviceImage<float> src(dev, { 0, 0, 16, 16 }, 4, 31), dst(dev, { 0, 0, 16, 16 }, 4, -1);
        check(renderCopy(dev, after, src, dst) == 0,
              "a render after the host reset the context (its module loads again)");
        const std::size_t kept = settledSubmissions(dst);
        check(OFX::GPUDetail::staleCUDAPlaces() > before,
              "the layer found the kept submission's context reset (another id), and dropped it without a call");
        check(kept == 0, fmt("nothing of the reset context is kept (%g submissions)", (double)kept));
    }
    OFX::ofxsGPUUnload(); // (the reset context's modules: dropped, not unloaded)
    OFX::ofxsGPULoad();
    {
        DeviceImage<float> src(dev, { 0, 0, 16, 16 }, 4, 31), dst(dev, { 0, 0, 16, 16 }, 4, -1);
        check(renderCopy(dev, after, src, dst) == 0 && settledSubmissions(dst) == 0,
              "a render after the last unload that followed the reset");
    }
}
#endif

void
checkReturnTime(SxGPU::Device& dev,
                const Args& args)
{
    DeviceImage<float> probe(dev, { 0, 0, 1, 1 }, 1, -1);
    // the time of the render's return and of the render and its kernel, in ms
    const auto timedWith = [&](const Args& a,
                               int iterations) {
        const auto t0 = std::chrono::steady_clock::now();
        {
            OFX::GPURender r = gpuRender(dev.api(), a);
            OFX::GPUBuffer out = r.scratch(OfxRectI{ 0, 0, 1920, 1080 }, 1);
            R::SxGPUBusyParams p;
            p.iterations = iterations;
            r.launch( OFX::GPUKernels::sxGPUTestKernels, "sxGPUTestBusy", p, { OFX::ofxsGPUOutput(out) }, OfxRectI{ 0, 0, 1920, 1080 } );
        }
        const auto t1 = std::chrono::steady_clock::now();
        probe.readBack(); // waits for the queue

        return std::make_pair( std::chrono::duration<double, std::milli>(t1 - t0).count(),
                               std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() );
    };
    const auto timed = [&](int iterations) { return timedWith(args, iterations); };
    // the calibration: the smallest number of iterations, from 256, whose render and kernel take at least 40 ms in the
    // median of three runs, so that one run slowed by a loaded host doesn't stop it early; then the best of four runs,
    // which must still take 40 ms (else the calibration goes on, from four times the iterations)
    const auto median3 = [&](int iterations) {
        std::pair<double, double> r[3] = { timed(iterations), timed(iterations), timed(iterations) };
        std::sort( std::begin(r), std::end(r), [](const std::pair<double, double>& a, const std::pair<double, double>& b) {
            return a.second < b.second;
        } );

        return r[1];
    };
    int iterations = 256;
    std::pair<double, double> t;
    for (;;) {
        t = median3(iterations);
        while ( (t.second < 40.) && (iterations < (1 << 20)) ) {
            iterations *= 4;
            t = median3(iterations);
        }
        if (t.second < 40.) {
            // (a device so fast that 2^20 iterations per pixel take under 40 ms: nothing to compare)
            std::printf("the return of a render: not measured, the longest busy kernel took %.3f ms in all\n", t.second);

            return;
        }
        for (int i = 0; i < 3; ++i) {
            const std::pair<double, double> u = timed(iterations);
            if (u.first / u.second < t.first / t.second) {
                t = u;
            }
        }
        if ( (t.second >= 40.) || (iterations >= (1 << 20)) ) {
            break;
        }
        iterations *= 4;
    }
    std::printf("a render of %d iterations per pixel over 1920x1080 returned in %.3f ms, its kernel ran until %.3f ms (the best of 4)\n",
                iterations, t.first, t.second);
    check(t.first < t.second / 2, fmt("the render returns before its kernel has run (%g ms", t.first) + fmt(" of %g ms)", t.second));
    if (dev.api() == GPUApiEnum::eGPUApiCUDA) {
        // a host without CUDA streams: OFX asks the render to complete its work before it returns
        Args noStream = args;
        noStream.pCudaStream = nullptr;
        const std::pair<double, double> u = timedWith(noStream, iterations);
        std::printf("the same render without a stream returned in %.3f ms, its kernel ran until %.3f ms\n", u.first, u.second);
        check(u.first > 0.9 * u.second, fmt("a CUDA render without a stream returns once its kernel has run (%g ms", u.first) + fmt(" of %g ms)", u.second));
    }
}

} // namespace

int
main(int argc,
     char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0); // (a crash keeps the checks before it in the log)
#ifdef __APPLE__
    std::printf( "main thread: %p\n", static_cast<void*>( pthread_self() ) ); // (the runtime's own format, %p)
    SxGPU::autoreleaseCanary(); // (the one object that functional_gpu_runtime_pools expects on this thread)
#endif
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;

    if ( (argc > 1) && (std::string(argv[1]) == "--disabled") ) {
        // run with OFXS_GPU_DISABLE=1 (or a list of every API that this build has)
        check(OFX::ofxsGPUAvailable(allApis()).empty(),
              "OFXS_GPU_DISABLE: no API available");
        SxMock::Effect d(NULL);
        OFX::ImageEffectDescriptor desc( d.handle() );
        OFX::ofxsGPUDescribe(desc, allApis());
        bool none = true;
        for (GPUApiEnum api : kAllApis) {
            none = none && (d.props.s.count( supportedProperty(api) ) == 0);
        }
        check(none, "OFXS_GPU_DISABLE: ofxsGPUDescribe declares no API");
        OFX::RenderArguments a = OFX::RenderArguments();
        a.isEnabledMetalRender = true;
        check(statusOf([&] { OFX::ofxsGPUApiFromArgs(a); }) == kOfxStatGPURenderFailed, "OFXS_GPU_DISABLE: an enabled API fails");

        return SxCheck::summary("gpu runtime, disabled");
    }

    // no device, or one that the layer refuses: a skip, or a failure with SX_GPU_REQUIRE_DEVICE=1 (the Linux x86-64
    // and Windows MSYS2 CI jobs, which install PoCL). A check that failed before (the embedding's, the refusal's)
    // fails the test: ctest reports a test whose output matches "SKIPPED: " as skipped whatever its exit status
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
    checkFlushToZero();
    checkMathVerdict();
    checkPoolCap();
    std::string why;
    std::unique_ptr<SxGPU::Device> dev = SxGPU::openDevice(&why);
    if (!dev) {
        check(expectRefusal.empty(), "SX_GPU_EXPECT_REFUSAL: a device opens (" + why + ")");

        return noDevice(why);
    }
    gReport.backend = apiName( dev->api() );
    gReport.driver = dev->driverVersion();
    OFX::ofxsGPULoad();
    {
        // a device without what the kernels need (Section 6.3: the full profile, OpenCL C 1.2, correctly rounded
        // division and square root; PoCL's aarch64 CPU device has no correctly rounded division): every render fails
        // with kOfxStatGPURenderFailed, and the host renders on the CPU
        const Args probeArgs = renderArgs( *dev, dev->queue() );
        std::string refused;
        const OfxStatus st = statusOf([&] {
            try {
                OFX::GPURender r = gpuRender(dev->api(), probeArgs);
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
            gReport.refused = refused;
            writeReport();

            return noDevice("the layer refuses the device: " + refused);
        }
        check(expectRefusal.empty(), "SX_GPU_EXPECT_REFUSAL: the layer refuses the device");
    }
    guarded("the render arguments", [&] { checkApis(*dev); });
    const Args args = renderArgs( *dev, dev->queue() );
    // the first render builds the program (the time is printed for the design document's record, Section 13)
    const auto t0 = std::chrono::steady_clock::now();
    guarded("the device semantics", [&] { checkDeviceSemantics(*dev, args); });
    gReport.firstRenderMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("first render, with the program build: %.0f ms\n", gReport.firstRenderMs);
    guarded("ofxsGPUCopyMaskMix, 8 bits", [&] { checkCopy<unsigned char, 4>(*dev, args); });
    guarded("ofxsGPUCopyMaskMix, 16 bits", [&] { checkCopy<unsigned short, 1>(*dev, args); });
    guarded("ofxsGPUCopyMaskMix, float RGBA", [&] { checkCopy<float, 4>(*dev, args); });
    guarded("ofxsGPUCopyMaskMix, float RGB", [&] { checkCopy<float, 3>(*dev, args); });
    guarded("the filters", [&] { checkFilters(*dev, args); });
    guarded("the pixel functions", [&] { checkPixelFunctions(*dev, args); });
    guarded("the strict comparison on a device that flushes subnormals", [&] { checkSubnormalPairing(); });
    guarded("the math functions", [&] { checkMath(*dev, args); });
    guarded("the power of a float-float number", [&] { checkPow(*dev, args); });
    guarded("the errors", [&] { checkErrors(*dev, args); });
    guarded("a failed render and the program cache", [&] { checkFailedRenderAndCache(*dev, args); });
    guarded("a chain of renders", [&] { checkChain(*dev, args); });
    guarded("the submissions of the past renders", [&] { checkSubmissions(*dev, args); });
    guarded("the return of a render", [&] { checkReturnTime(*dev, args); });
#ifndef __APPLE__
    if (dev->api() == GPUApiEnum::eGPUApiOpenCL) {
        guarded("the buffer pool", [&] { checkPool(*dev, args); });
    }
#endif
#ifdef OFXS_GPU_HAVE_CUDA
    if (dev->api() == GPUApiEnum::eGPUApiCUDA) {
        guarded("the CUDA memory pool", [&] { checkCUDAPool(*dev, args); });
        // (last on CUDA: the reset releases the context's buffers and streams, which the device makes again; first the
        // reset, whose check fails without the layer's context-id check, which the destroyed context can then crash)
        guarded("a reset of the host's context", [&] { checkResetContext(*dev, args); });
        guarded("the host's contexts", [&] { checkHostContexts( *dev, renderArgs( *dev, dev->queue() ) ); });
    }
#endif
#ifdef OFXS_GPU_HAVE_SYCL
    if (isSYCL( dev->api() )) {
        guarded("the SYCL buffer pool", [&] { checkSYCLPool(*dev, args); });
    }
#endif
    OFX::ofxsGPUUnload();
    writeReport();

    return SxCheck::summary("gpu runtime");
}
