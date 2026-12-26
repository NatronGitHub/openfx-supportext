// functional_gpu_resample: the C++ reference build of the GPU resampling kernel ofxsGPUTransformNone
// (gpu/ofxsGPUResample.h, doc/gpu-filters.md Sections 3 to 6 and 10) against the CPU render of Downscale Filtering
// None (gpu_resample_cases.h: ofxsFilterTransformCentre and ofxsFilterInterpolate2D).
//
// What it checks, for the 13 filters, with and without Deringing and Black Outside, in both arithmetics (mixed and
// float-float): every output sample within R12 plus the per-pixel path's term of Section 6, and of the CPU's class
// (NaN, +-inf, finite) but for class ties at the overflow threshold; on noisy, mixed-sign and special-float plates
// (+-inf, NaN, values near FLT_MAX whose float sums overflow where the CPU's double doesn't, subnormals); under the
// identity, half-pixel translations, a rotation with a scale, a perspective, and at x near 7600. It prints, per
// arithmetic, the samples past R12 alone (which the path's term accepts) and the largest error in units of R12, and
// eta, the largest absolute error of the normalized weights, which must stay at most 2^-20 (Section 4.1).
// With --study, the precision study of the design (Section 7.2) on 1920x1080 plates instead, one line per case.
//
// Why: the kernel is the GPU's twin of the CPU's per-pixel interpolation, and the reference build runs the same
// source on every platform, without a GPU, so that its arithmetic is checked in CI.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "SxCheck.h"
#include "gpu_resample_cases.h"

#include "ofxsGPUReference.h"
OFXS_GPU_REFERENCE_BEGIN
#include "ofxsGPUResample.h"
OFXS_GPU_REFERENCE_END

#ifdef SX_RESAMPLE_DEVICE
#include <algorithm>
#include <memory>

#include "ofxsGPU.h"
#include "gpu_runtime_device.h"

OFXS_GPU_DECLARE_KERNELS(sxGPUResampleKernels)
#endif

namespace {
using SxCheck::check;
using namespace SxResample;
namespace R = OFX::GPUReference;

void
referenceRender(const OfxsGPUTransformParams& p,
                const Plate& src,
                std::vector<float>& out)
{
    out.assign( (std::size_t)(p.win.x2 - p.win.x1) * (p.win.y2 - p.win.y1) * 4, -12345.f );
    const OfxRectI win = { p.win.x1, p.win.y1, p.win.x2, p.win.y2 };
    const std::uint8_t* s = reinterpret_cast<const std::uint8_t*>( src.data.data() );
    std::uint8_t* d = reinterpret_cast<std::uint8_t*>( out.data() );
    R::forEachPixel(win, [&](int ix, int iy) { R::ofxsGPUTransformNone(&p, s, d, ix, iy); });
}

#ifdef SX_RESAMPLE_DEVICE
SxGPU::Device* gDev = nullptr;
OFX::RenderArguments gArgs;

// a float RGBA image of the fake host whose data is a device buffer
struct DeviceImage
{
    SxGPU::Device& dev;
    void* buffer;
    std::size_t bytes;
    SxMock::Props props;
    std::unique_ptr<OFX::Image> image;

    DeviceImage(SxGPU::Device& d,
                const OfxRectI& b,
                const float* init)
        : dev(d)
        , bytes( (std::size_t)(b.x2 - b.x1) * (std::size_t)(b.y2 - b.y1) * 4 * sizeof(float) )
    {
        std::vector<float> zero;
        if (!init) {
            zero.assign(bytes / sizeof(float), -12345.f);
            init = zero.data();
        }
        buffer = dev.newBuffer(bytes, init);
        SxMock::setImageProps(props, buffer, b, b, kOfxImageComponentRGBA, kOfxBitDepthFloat, kOfxImageUnPreMultiplied, "img");
        image.reset( new OFX::Image( props.handle() ) );
    }

    ~DeviceImage() { dev.release(buffer); }
    DeviceImage(const DeviceImage&) = delete;
    DeviceImage& operator=(const DeviceImage&) = delete;
};

// K launches of the kernel in one render, then the read back of the output: the time in ms
double
deviceRun(OfxsGPUTransformParams p,
          DeviceImage& src,
          DeviceImage& dst,
          int K,
          std::vector<float>* out)
{
    OFX::GPUImage s( src.image.get() ), d( dst.image.get() );
    p.srcDesc = s.desc();
    p.dstDesc = d.desc();
    const OfxRectI win = { p.win.x1, p.win.y1, p.win.x2, p.win.y2 };
    const auto t0 = std::chrono::steady_clock::now();
    {
        OFX::GPURender r(gDev->api(), gArgs);
        for (int k = 0; k < K; ++k) {
            r.launch( OFX::GPUKernels::sxGPUResampleKernels, "ofxsGPUTransformNone", p, { s, OFX::ofxsGPUOutput(d) }, win );
        }
    }
    std::vector<float> v(dst.bytes / sizeof(float));
    gDev->read( dst.buffer, dst.bytes, v.data() );
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (out) {
        out->swap(v);
    }

    return ms;
}

long gDeviceRefDiff = 0; // samples where the device and the reference build differ in class
double gDeviceRefMax = 0.; // the largest |device - reference| / R12 of the reference

// the device's render, which the checks compare with the CPU, and its comparison with the reference build: of the same
// class (the device's flushed subnormals aside, which are within the absolute floor)
void
render(const OfxsGPUTransformParams& p,
       const Plate& src,
       std::vector<float>& out)
{
    DeviceImage s(*gDev, src.bounds, src.data.data());
    DeviceImage d( *gDev, OfxRectI{ p.win.x1, p.win.y1, p.win.x2, p.win.y2 }, nullptr );
    deviceRun(p, s, d, 1, &out);
    std::vector<float> ref;
    referenceRender(p, src, ref);
    for (std::size_t i = 0; i < out.size(); ++i) {
        if ( classOf(out[i]) != classOf(ref[i]) ) {
            ++gDeviceRefDiff;
        } else if ( std::isfinite(out[i]) ) {
            const double r12 = (std::max)( 1e-5 * std::fabs( (double)ref[i] ), 1e-6 );
            gDeviceRefMax = (std::max)( gDeviceRefMax, std::fabs( (double)out[i] - (double)ref[i] ) / r12 );
        }
    }
}
#else
void
render(const OfxsGPUTransformParams& p,
       const Plate& src,
       std::vector<float>& out)
{
    referenceRender(p, src, out);
}
#endif

struct Case
{
    const char* name;
    OfxRectI bounds;
    OfxRectI win;
    OFX::Matrix3x3 H;
};

std::vector<Case>
cases()
{
    std::vector<Case> v;
    const OfxRectI b = { 0, 0, 96, 80 };
    const OfxRectI w = { -6, -5, 50, 40 }; // the edges included
    v.push_back( { "identity", b, w, OFX::Matrix3x3() } );
    v.push_back( { "half-pixel translation", b, w, OFX::Matrix3x3(1., 0., 0.5, 0., 1., -0.25, 0., 0., 1.) } );
    v.push_back( { "rotation 17 degrees, scale 0.9", b, w, rotation(17., 3.3, -2.1, 48., 40., 0.9) } );
    v.push_back( { "rotation 2 degrees, magnified 1.7", b, w, rotation(2., 20.3, 7.7, 48., 40., 1.7) } );
    v.push_back( { "perspective", b, w, perspective(48., 40.) } );
    const OfxRectI bf = { 7560, 0, 7656, 80 };
    v.push_back( { "rotation 2 degrees at x ~ 7600", bf, OfxRectI{ 7570, 4, 7630, 50 }, rotation(2., 20.3, 7.7, 7600., 40.) } );

    return v;
}

void
runChecks()
{
    long pastR12[2] = { 0, 0 };
    double maxRatio[2] = { 0., 0. };
    for (const Case& cs : cases()) {
        for (Content content : { Content::eNoisy, Content::eMixedSign, Content::eSpecial }) {
            Plate src(cs.bounds);
            fill(src, content, 7u);
            for (OFX::FilterEnum filter : kFilters) {
                for (int opts = 0; opts < 4; ++opts) {
                    const bool deringing = (opts & 1) != 0;
                    const bool blackOutside = (opts & 2) != 0;
                    std::vector<float> cpu;
                    cpuRender(filter, cs.H, cs.win, src, blackOutside, deringing, false, cpu);
                    for (int arith = 0; arith < 2; ++arith) {
                        const OfxsGPUTransformParams p = paramsFor(filter, cs.H, cs.win, src, blackOutside, deringing, false, arith);
                        std::vector<float> g;
                        render(p, src, g);
                        Stats s;
                        compare(filter, cs.H, cs.win, src, blackOutside, g, cpu, s);
                        pastR12[arith] += s.pastR12;
                        maxRatio[arith] = (std::max)(maxRatio[arith], s.maxR12Ratio);
                        const std::string what = std::string(cs.name) + ", " + contentName(content) + ", " + filterName(filter) +
                                                 (deringing ? ", Deringing" : "") + (blackOutside ? ", Black Outside" : "") +
                                                 (arith ? ", float-float" : ", mixed");
                        check(s.pastThreshold == 0 && s.classDiff == 0,
                              what + ": within R12 and the path's term, of the CPU's class" +
                              (s.firstFailure.empty() ? std::string() : " (first: " + s.firstFailure + ")"));
                    }
                }
            }
        }
    }
    // the overflow recomputation: rows of +-3e38 whose float sums overflow, the exact values in range
    {
        Plate src( OfxRectI{ 0, 0, 24, 24 } );
        for (int y = 0; y < 24; ++y) {
            for (int x = 0; x < 24; ++x) {
                for (int c = 0; c < 4; ++c) {
                    src.at(x, y, c) = ( (x + y + c) % 2 ) ? 3e38f : -3e38f + (float)c * 1e37f;
                }
            }
        }
        const OFX::Matrix3x3 H(1., 0., 0.5, 0., 1., 0.37, 0., 0., 1.);
        const OfxRectI win = { 3, 3, 20, 20 };
        for (OFX::FilterEnum filter : kFilters) {
            for (int deringing = 0; deringing < 2; ++deringing) {
                std::vector<float> cpu;
                cpuRender(filter, H, win, src, false, deringing != 0, false, cpu);
                for (int arith = 0; arith < 2; ++arith) {
                    std::vector<float> g;
                    render(paramsFor(filter, H, win, src, false, deringing != 0, false, arith), src, g);
                    Stats s;
                    compare(filter, H, win, src, false, g, cpu, s);
                    check(s.pastThreshold == 0 && s.classDiff == 0,
                          std::string("near FLT_MAX, ") + filterName(filter) + (deringing ? ", Deringing" : "") +
                          (arith ? ", float-float" : ", mixed") + ": the CPU's finite values where the float sums overflow" +
                          (s.firstFailure.empty() ? std::string() : " (first: " + s.firstFailure + ")"));
                }
            }
        }
    }
    // Clamp (eFilterClampNegative's): negative results are 0
    {
        Plate src( OfxRectI{ 0, 0, 32, 32 } );
        fill(src, Content::eMixedSign, 3u);
        const OFX::Matrix3x3 H = rotation(11., 0.3, 0.2, 16., 16.);
        const OfxRectI win = { 2, 2, 30, 30 };
        std::vector<float> cpu;
        cpuRender(OFX::eFilterLanczos6, H, win, src, false, false, true, cpu);
        std::vector<float> g;
        render(paramsFor(OFX::eFilterLanczos6, H, win, src, false, false, true, OFXS_GPU_ARITH_MIXED), src, g);
        Stats s;
        compare(OFX::eFilterLanczos6, H, win, src, false, g, cpu, s);
        check(s.pastThreshold == 0 && s.classDiff == 0 && *std::min_element( g.begin(), g.end() ) >= 0.f,
              "Clamp: negative results are 0, the others the CPU's");
    }
    // eta, the largest absolute error of the normalized weights (doc/gpu-filters.md, Section 4.1), at most 2^-20: one-pixel
    // vertical lines of 1, 16 pixels apart, under a magnification by 1 - 1/1024 and 8 translations, so that each output
    // next to a line is one weight (times the y weights' sum) at one of 512 offsets; against the CPU's double weights
    {
        Plate src( OfxRectI{ 0, 0, 1040, 4 } );
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 1040; ++x) {
                for (int c = 0; c < 4; ++c) {
                    src.at(x, y, c) = (x % 16 == 8) ? 1.f : 0.f;
                }
            }
        }
        const OfxRectI win = { 8, 2, 1032, 3 };
        for (int arith = 0; arith < 2; ++arith) {
            std::string etas;
            for (OFX::FilterEnum filter : kFilters) {
                double eta = 0.;
                for (int k = 0; k < 8; ++k) {
                    const OFX::Matrix3x3 H(1. - 1. / 1024., 0., k / 8. / 64., 0., 1., 0., 0., 0., 1.);
                    std::vector<float> cpu, g;
                    cpuRender(filter, H, win, src, false, false, false, cpu);
                    render(paramsFor(filter, H, win, src, false, false, false, arith), src, g);
                    for (std::size_t i = 0; i < g.size(); ++i) {
                        eta = (std::max)( eta, std::fabs( (double)g[i] - (double)cpu[i] ) );
                    }
                }
                check(eta <= std::ldexp(1., -20), std::string("weights of ") + filterName(filter) +
                      (arith ? ", float-float" : ", mixed") + ": eta at most 2^-20");
                char b[64];
                std::snprintf( b, sizeof(b), "%s%s %.2fu", etas.empty() ? "" : ", ", filterName(filter), eta / std::ldexp(1., -24) );
                etas += b;
            }
            std::printf("%s weights, eta: %s\n", arith ? "float-float" : "mixed", etas.c_str());
        }
    }
    for (int arith = 0; arith < 2; ++arith) {
        std::printf("%s: %ld samples past R12 alone (accepted by the path's term), largest error %.3g R12\n",
                    arith ? "float-float" : "mixed", pastR12[arith], maxRatio[arith]);
    }
}

// --study: the precision of both arithmetics against the CPU on 1920 x 1080 plates (Section 7.2)
void
runStudy()
{
    const OfxRectI frame = { 0, 0, 1920, 1080 };
    struct StudyCase
    {
        const char* name;
        Content content;
        OfxRectI bounds;
        OfxRectI win;
        OFX::Matrix3x3 H;
    };
    const StudyCase studies[] = {
        { "smooth", Content::eSmooth, frame, frame, rotation(2., 20.3, 7.7, 960., 540.) },
        { "noisy", Content::eNoisy, frame, frame, rotation(2., 20.3, 7.7, 960., 540.) },
        { "mixed-sign noisy", Content::eMixedSign, frame, frame, rotation(2., 20.3, 7.7, 960., 540.) },
        { "noisy, x ~ 7600", Content::eNoisy, OfxRectI{ 7344, 412, 7856, 668 }, OfxRectI{ 7344, 412, 7856, 668 },
          rotation(2., 20.3, 7.7, 7600., 540.) },
        { "mixed-sign, x ~ 7600", Content::eMixedSign, OfxRectI{ 7344, 412, 7856, 668 }, OfxRectI{ 7344, 412, 7856, 668 },
          rotation(2., 20.3, 7.7, 7600., 540.) },
    };
    const OFX::FilterEnum filters[] = { OFX::eFilterCubic, OFX::eFilterKeys, OFX::eFilterLanczos4, OFX::eFilterLanczos6, OFX::eFilterSinc4 };
    std::printf("study | case | filter | arithmetic | past R12 | largest error / R12 | largest relative | past threshold"
                " | CPU ms, one thread | kernel ms\n");
    for (const StudyCase& st : studies) {
        Plate src(st.bounds);
        fill(src, st.content, 11u);
#ifdef SX_RESAMPLE_DEVICE
        DeviceImage ds(*gDev, src.bounds, src.data.data());
        DeviceImage dd(*gDev, st.win, nullptr);
#endif
        for (OFX::FilterEnum filter : filters) {
            std::vector<float> cpu;
            const auto t0 = std::chrono::steady_clock::now();
            cpuRender(filter, st.H, st.win, src, false, false, false, cpu);
            const double cpuMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            for (int arith = 0; arith < 2; ++arith) {
                const OfxsGPUTransformParams p = paramsFor(filter, st.H, st.win, src, false, false, false, arith);
                std::vector<float> g;
                double kernelMs = 0.;
#ifdef SX_RESAMPLE_DEVICE
                // the time per launch: the median of 5 renders of 10 launches each, after one to warm up
                deviceRun(p, ds, dd, 1, &g);
                std::vector<double> t;
                for (int run = 0; run < 5; ++run) {
                    t.push_back( deviceRun(p, ds, dd, 10, nullptr) / 10. );
                }
                std::sort( t.begin(), t.end() );
                kernelMs = t[2];
#else
                const auto t1 = std::chrono::steady_clock::now();
                referenceRender(p, src, g);
                kernelMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
#endif
                Stats s;
                compare(filter, st.H, st.win, src, false, g, cpu, s);
                std::printf("study | %s | %s | %s | %.3g %% | %.3g | %.3g | %ld | %.1f | %.2f\n", st.name, filterName(filter),
                            arith ? "float-float" : "mixed", 100. * s.pastR12 / (double)s.samples, s.maxR12Ratio,
                            s.maxRel, s.pastThreshold + s.classDiff, cpuMs, kernelMs);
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
    const bool study = (argc > 1) && !std::strcmp(argv[1], "--study");
#ifdef SX_RESAMPLE_DEVICE
    SxMock::Host host;
    SxMock::currentHost() = &host;
    std::string why;
    std::unique_ptr<SxGPU::Device> dev = SxGPU::openDevice(&why);
    if (!dev) {
        std::printf("SKIPPED: %s\n", why.c_str());

        return 0;
    }
    OFX::ofxsGPULoad();
    gDev = dev.get();
    gArgs = OFX::RenderArguments();
    gArgs.isEnabledOpenCLRender = (dev->api() == OFX::GPUApiEnum::eGPUApiOpenCL);
    gArgs.isEnabledMetalRender = (dev->api() == OFX::GPUApiEnum::eGPUApiMetal);
    gArgs.pOpenCLCmdQ = gArgs.isEnabledOpenCLRender ? dev->queue() : nullptr;
    gArgs.pMetalCmdQ = gArgs.isEnabledMetalRender ? dev->queue() : nullptr;
    try {
        OFX::GPURender r(dev->api(), gArgs);
        std::printf( "device: %s\n", r.deviceName().c_str() );
    } catch (const OFX::GPUError& e) {
        std::printf("SKIPPED: the layer refuses the device: %s\n", e.what());
        OFX::ofxsGPUUnload();

        return 0;
    }
#endif
    if (study) {
        runStudy();
    } else {
        runChecks();
    }
#ifdef SX_RESAMPLE_DEVICE
    if (!study) {
        std::printf("device against the reference build: %ld samples of another class, largest difference %.3g R12\n",
                    gDeviceRefDiff, gDeviceRefMax);
    }
    OFX::ofxsGPUUnload();
#endif

    return study ? 0 : SxCheck::summary("gpu resample");
}
