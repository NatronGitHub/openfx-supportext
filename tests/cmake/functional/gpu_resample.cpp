// functional_gpu_resample: the C++ reference build of the GPU resampling kernel ofxsGPUTransformNone
// (gpu/ofxsGPUResample.h and the kernel headers gpu/ofxsGPUTransformNone.h to ofxsGPUTransformRows.h,
// doc/gpu-filters.md Sections 3 to 6 and 10) against the CPU render of Downscale Filtering None (gpu_resample_cases.h:
// ofxsFilterTransformCentre and ofxsFilterInterpolate2D).
//
// What it checks, for the 13 filters, with and without Deringing and Black Outside: every output sample within R12
// plus the per-pixel path's term of Section 6, and of the CPU's class (NaN, +-inf, finite) but for class ties at the
// overflow threshold; on noisy, mixed-sign and special-float plates (+-inf, NaN, values near FLT_MAX whose float sums
// overflow where the CPU's double doesn't, subnormals); under the identity, half-pixel translations, a rotation with a
// scale, a perspective, and at x near 7600; and eta, the largest absolute error of the normalized weights, at most
// 2^-20 (Section 4.1). Supersampling (ofxsGPUTransformSuper, Box and Black Outside's edge included), Exact, Rows and
// Feline per pixel against Transform3x3's CPU render of them, on transforms that scale down, with each path's term and
// decision ties (Sections 3.3, 4.3 and 5), on the same plates and a sparse plate of special values, whose values are
// compared wherever the footprint holds no infinity, NaN or value near FLT_MAX; and Feline's constants against the
// CPU's. It prints, per kernel and plate, the samples compared, those past R12 alone (which the path's term accepts),
// the largest error in units of R12, the class ties and the special plates' samples left out of the value comparison.
// The cases run on every core ($SX_GPU_RESAMPLE_THREADS sets the count: 4 under ctest); a device's launches run one
// at a time. With --study, the precision study of the design (Section 7.2) on 1920x1080 plates instead, one line per
// case.
//
// Why: the kernel is the GPU's twin of the CPU's per-pixel interpolation, and the reference build runs the same
// source on every platform, without a GPU, so that its arithmetic is checked in CI.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "SxCheck.h"
#ifdef SX_RESAMPLE_DEVICE
#include "ofxsGPU.h"
#include "gpu_runtime_device.h" // (before gpu_resample_cases.h: DeviceImage)
#endif
#include "gpu_resample_cases.h"
#include "ofxsTransform3x3Processor.h"

#include "ofxsGPUReference.h"
OFXS_GPU_REFERENCE_BEGIN
#include "ofxsGPUTransformNone.h"
#include "ofxsGPUTransformSuper.h"
#include "ofxsGPUTransformExact.h"
#include "ofxsGPUTransformFeline.h"
#include "ofxsGPUTransformRows.h"
OFXS_GPU_REFERENCE_END

#ifdef SX_RESAMPLE_DEVICE
OFXS_GPU_DECLARE_KERNELS(sxGPUResampleKernels)
#endif

namespace {
using SxCheck::check;
using namespace SxResample;
namespace R = OFX::GPUReference;

// the kernel that render() runs: ofxsGPUTransformNone, ofxsGPUTransformSuper, ofxsGPUTransformExact,
// ofxsGPUTransformRows (with gRowsTable, the filter's table: ofxsGPUTransformRowsTable) or ofxsGPUTransformFeline
enum Kernel { eKernelNone = 0, eKernelSuper, eKernelExact, eKernelRows, eKernelFeline };
constexpr int kKernels = 5;
Kernel gKernel = eKernelNone;
std::vector<float> gRowsTable( OFX::kOfxsGPURowsTableFloats, 0.f );
// a Box corner within this much (relative, at least 1 pixel's worth) of a source pixel edge may round to either side
// on the two sides: about 2^8 times the float-float positions' error of Section 3.1, which includes the device's
// contraction of their products
constexpr double kBoxCornerEta = 1.4210854715202004e-14; // 2^-46
long gSuperTies = 0; // the ties of Box that the Supersampling and Exact checks found: its corners, its float integral's overflow

#ifndef SX_RESAMPLE_DEVICE
// one launch of the reference build of kernel (with table, Rows' filter table) over p.win, into d, the output image of
// p.dstDesc
void
referenceLaunch(Kernel kernel,
                const float* table,
                const OfxsGPUTransformParams& p,
                const Plate& src,
                std::uint8_t* d)
{
    const OfxRectI win = { p.win.x1, p.win.y1, p.win.x2, p.win.y2 };
    const std::uint8_t* s = reinterpret_cast<const std::uint8_t*>( src.data.data() );
    if (kernel == eKernelSuper) {
        R::forEachPixel(win, [&](int ix, int iy) { R::ofxsGPUTransformSuper(&p, s, d, ix, iy); });
    } else if (kernel == eKernelExact) {
        R::forEachPixel(win, [&](int ix, int iy) { R::ofxsGPUTransformExact(&p, s, d, ix, iy); });
    } else if (kernel == eKernelRows) {
        R::forEachPixel(win, [&](int ix, int iy) { R::ofxsGPUTransformRows(&p, s, d, table, ix, iy); });
    } else if (kernel == eKernelFeline) {
        R::forEachPixel(win, [&](int ix, int iy) { R::ofxsGPUTransformFeline(&p, s, d, ix, iy); });
    } else {
        R::forEachPixel(win, [&](int ix, int iy) { R::ofxsGPUTransformNone(&p, s, d, ix, iy); });
    }
}

void
referenceRender(Kernel kernel,
                const float* table,
                const OfxsGPUTransformParams& p,
                const Plate& src,
                std::vector<float>& out)
{
    out.assign( (std::size_t)(p.win.x2 - p.win.x1) * (p.win.y2 - p.win.y1) * 4, -12345.f );
    referenceLaunch( kernel, table, p, src, reinterpret_cast<std::uint8_t*>( out.data() ) );
}
#endif

#ifdef SX_RESAMPLE_DEVICE
const char* const kKernelNames[kKernels] = { "ofxsGPUTransformNone", "ofxsGPUTransformSuper", "ofxsGPUTransformExact",
                                             "ofxsGPUTransformRows", "ofxsGPUTransformFeline" };
SxGPU::Device* gDev = nullptr;
SxGPU::Args gArgs;

// K launches of kernel (with table, Rows' filter table) in one render, then the read back of the output: the time in
// ms
double
deviceRun(Kernel kernel,
          const float* table,
          OfxsGPUTransformParams p,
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
        OFX::GPURender r = SxGPU::gpuRender(gDev->api(), gArgs);
        if (kernel == eKernelRows) {
            const OFX::GPUBuffer t = r.upload(table, OFX::kOfxsGPURowsTableFloats);
            for (int k = 0; k < K; ++k) {
                r.launch( OFX::GPUKernels::sxGPUResampleKernels, kKernelNames[kernel], p, { s, OFX::ofxsGPUOutput(d), t }, win );
            }
        } else {
            for (int k = 0; k < K; ++k) {
                r.launch( OFX::GPUKernels::sxGPUResampleKernels, kKernelNames[kernel], p, { s, OFX::ofxsGPUOutput(d) }, win );
            }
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

// one render of p's window launched over bands, each followed by endGroup(), into out
void
deviceBandedRun(const OfxsGPUTransformParams& p,
                const std::vector<OfxRectI>& bands,
                const Plate& src,
                std::vector<float>& out)
{
    DeviceImage si(*gDev, src.bounds, src.data.data());
    DeviceImage di( *gDev, OfxRectI{ p.win.x1, p.win.y1, p.win.x2, p.win.y2 }, nullptr );
    OFX::GPUImage s( si.image.get() ), d( di.image.get() );
    OfxsGPUTransformParams q = p;
    q.srcDesc = s.desc();
    q.dstDesc = d.desc();
    {
        OFX::GPURender r = SxGPU::gpuRender(gDev->api(), gArgs);
        const OFX::GPUBuffer table = r.upload( gRowsTable.data(), gRowsTable.size() );
        for (const OfxRectI& b : bands) {
            if (gKernel == eKernelRows) {
                r.launch( OFX::GPUKernels::sxGPUResampleKernels, kKernelNames[gKernel], q, { s, OFX::ofxsGPUOutput(d), table }, b );
            } else {
                r.launch( OFX::GPUKernels::sxGPUResampleKernels, kKernelNames[gKernel], q, { s, OFX::ofxsGPUOutput(d) }, b );
            }
            r.endGroup();
        }
    }
    out.resize(di.bytes / sizeof(float));
    gDev->read( di.buffer, di.bytes, out.data() );
}

#endif

// the render of p by kernel (with table, Rows' filter table), on the device or by the reference build, which the checks
// compare with the CPU
void
renderAs(Kernel kernel,
         const float* table,
         const OfxsGPUTransformParams& p,
         const Plate& src,
         std::vector<float>& out)
{
#ifdef SX_RESAMPLE_DEVICE
    DeviceImage s(*gDev, src.bounds, src.data.data());
    DeviceImage d( *gDev, OfxRectI{ p.win.x1, p.win.y1, p.win.x2, p.win.y2 }, nullptr );
    deviceRun(kernel, table, p, s, d, 1, &out);
#else
    referenceRender(kernel, table, p, src, out);
#endif
}

void
render(const OfxsGPUTransformParams& p,
       const Plate& src,
       std::vector<float>& out)
{
    renderAs(gKernel, gRowsTable.data(), p, src, out);
}

// Each item's render, then its comparison with the CPU: on a device, the renders first, in order, on this thread, whose
// context and queue they use, then the comparisons on every core; in the reference build, both on every core
template <class Render, class Compare>
void
renderAndCompare(std::size_t n,
                 const Render& renderItem,
                 const Compare& compareItem)
{
#ifdef SX_RESAMPLE_DEVICE
    for (std::size_t i = 0; i < n; ++i) {
        renderItem(i);
    }
    parallelFor(n, compareItem);
#else
    parallelFor(n, [&](std::size_t i) {
        renderItem(i);
        compareItem(i);
    });
#endif
}

// Per kernel and plate content, the samples compared with the CPU (doc/gpu-filters.md, Section 10): the finite ones of
// the CPU's class within the threshold, those past R12 alone (which the path's term accepts) and their largest error
// in units of R12; the ties, the samples of another class or past the threshold that a tie accepts (an overflow, a
// limit of opposite infinities, Box's corners, Rows' entries); and on the special plates, the finite samples of the
// CPU's class left out of the value comparison, whose footprint holds a sample that is not finite or near FLT_MAX
// (downscaleHazard)
struct ContentStats
{
    long compared = 0;
    long pastR12 = 0;
    double largestR12 = 0.;
    long ties = 0;
    long skipped = 0;

    void add(const ContentStats& o)
    {
        compared += o.compared;
        pastR12 += o.pastR12;
        largestR12 = (std::max)(largestR12, o.largestR12);
        ties += o.ties;
        skipped += o.skipped;
    }
};
constexpr int kContents = 5; // (Content's)
ContentStats gStats[kKernels][kContents];
const char* const kKernelLabels[kKernels] = { "None", "Supersampling", "Exact", "Rows", "Feline" };

// the statistics' table, one line per kernel and content that has samples
void
printStats()
{
    std::printf("against the CPU | kernel | content | compared | past R12 alone | largest error / R12 | ties"
                " | special, left out\n");
    for (int k = 0; k < kKernels; ++k) {
        for (int c = 0; c < kContents; ++c) {
            const ContentStats& t = gStats[k][c];
            if (t.compared + t.ties + t.skipped > 0) {
                std::printf("against the CPU | %s | %s | %ld | %ld | %.3g | %ld | %ld\n", kKernelLabels[k], contentName( (Content)c ),
                            t.compared, t.pastR12, t.largestR12, t.ties, t.skipped);
            }
        }
    }
}

#ifdef SX_RESAMPLE_DEVICE
// The device's part of the device report (doc/gpu-filters.md, Section 10): gStats, the ties of Box and the failures,
// written as JSON (to $SX_GPU_RESAMPLE_REPORT, or gpu_resample_device_report.json in the working directory), so that CI
// keeps it next to functional_gpu_runtime's report and a change in them shows up as a difference between two runs
void
writeReport(const std::string& device)
{
    std::string j = "{\n  \"device\": \"";
    for (char ch : device) {
        j += ( (ch == '"') || (ch == '\\') || ( (unsigned char)ch < 0x20 ) ) ? ' ' : ch;
    }
    j += "\",\n  \"againstTheCPU\": {";
    for (int k = 0; k < kKernels; ++k) {
        j += std::string(k ? "," : "") + "\n    \"" + kKernelLabels[k] + "\": {";
        bool any = false;
        for (int c = 0; c < kContents; ++c) {
            const ContentStats& t = gStats[k][c];
            if (t.compared + t.ties + t.skipped == 0) {
                continue;
            }
            char m[256];
            std::snprintf(m, sizeof(m), "\"compared\": %ld, \"pastR12\": %ld, \"largestR12\": %.3g, \"ties\": %ld, \"skipped\": %ld",
                          t.compared, t.pastR12, t.largestR12, t.ties, t.skipped);
            j += std::string(any ? ", " : "") + "\"" + contentName( (Content)c ) + "\": {" + m + "}";
            any = true;
        }
        j += "}";
    }
    j += "\n  },\n  \"supersamplingTies\": " + std::to_string(gSuperTies) + ",\n  \"failures\": " +
         std::to_string(SxCheck::gFailures) + "\n}\n";
    const char* env = std::getenv("SX_GPU_RESAMPLE_REPORT");
    const std::string path = (env && *env) ? env : "gpu_resample_device_report.json";
    FILE* out = std::fopen(path.c_str(), "w");
    if (out) {
        std::fputs(j.c_str(), out);
        std::fclose(out);
    }
    std::printf("device report: %s\n", path.c_str());
}
#endif

// The taps that Box reads at the output pixel (x, y) under a perspective, the limits' second pass included: twice the
// source pixels of the box of the pixel's projected corners; 0 where a corner is beyond the horizon
double
boxCornersTaps(const OFX::Matrix3x3& H,
               int x,
               int y,
               const OfxRectI& b)
{
    OfxRectD r;
    if ( !OFX::ofxsFilterPixelCornersBox(H, x, y, &r) ) {
        return 0.;
    }
    const double w = (std::min)(std::floor(r.x2) + 1., (double)b.x2) - (std::max)(std::floor(r.x1), (double)b.x1);
    const double h = (std::min)(std::floor(r.y2) + 1., (double)b.y2) - (std::max)(std::floor(r.y1), (double)b.y1);

    return 2. * (std::max)(w, 0.) * (std::max)(h, 0.);
}

// p's window rendered by one launch per band
void
bandedRender(const OfxsGPUTransformParams& p,
             const std::vector<OfxRectI>& bands,
             const Plate& src,
             std::vector<float>& out)
{
#ifdef SX_RESAMPLE_DEVICE
    deviceBandedRun(p, bands, src, out);
#else
    out.assign( (std::size_t)(p.win.x2 - p.win.x1) * (p.win.y2 - p.win.y1) * 4, -12345.f );
    for (const OfxRectI& b : bands) {
        OfxsGPUTransformParams q = p;
        q.win.x1 = b.x1;
        q.win.y1 = b.y1;
        q.win.x2 = b.x2;
        q.win.y2 = b.y2;
        referenceLaunch( gKernel, gRowsTable.data(), q, src, reinterpret_cast<std::uint8_t*>( out.data() ) );
    }
#endif
}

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

// Supersampling (ofxsGPUTransformSuper), Exact (ofxsGPUTransformExact), Rows (ofxsGPUTransformRows) and Feline
// (ofxsGPUTransformFeline) against Transform3x3's CPU render of them (transform3x3InterpolateRow), on transforms that
// scale down, isotropic, anisotropic, to 1/40 (729 samples, 240 taps per axis for Exact's Lanczos6) and under a
// perspective (and for Rows, which renders every scale with its filters, a rotation and a magnification), with Black
// Outside (its antialiased edge) and without, and Clamp: Deringing for Supersampling; for Exact and Feline,
// eFilterClampSourceRange's range clamp and eFilterClampNegative's per pass; for Rows, those and clipNegative. The
// class of every sample, and on the noisy and mixed-sign plates (|v| <= 1) the value within R12 plus the path's term:
// the bound of both float sums, 2 K u for K terms (Supersampling, Section 5.2), or the weights' term of both passes
// and the float-float sums' (Exact, Rows and Feline, Section 6)
struct DownscaleOptions
{
    bool exact;
    bool blackOutside;
    bool clamp;
    OFX::FilterClampEnum clampMode;
    bool rows = false; // Rows (ofxsFilterInterpolate2DRows), at every scale
    bool clipNegative = false; // eFilterClampNegative's Clamp (with rows): its first pass and the output clipped
    bool feline = false; // with exact: Feline (ofxsFilterInterpolate2DFeline)
};

template <OFX::FilterEnum filter>
void
cpuDownscaleRenderOf(const OFX::Matrix3x3& H,
                     const OfxRectI& win,
                     const Plate& src,
                     const DownscaleOptions& o,
                     std::vector<float>& out)
{
    OFX::Transform3x3Sampling s = { src.image.get(), src.bounds, o.blackOutside, o.exact, o.clamp };
    s.clampMode = o.clampMode;
    s.rows = o.rows;
    s.clipNegative = o.clipNegative;
    s.feline = o.feline;
    out.assign( (std::size_t)(win.x2 - win.x1) * (win.y2 - win.y1) * 4, 0.f );
    for (int y = win.y1; y < win.y2; ++y) {
        OFX::transform3x3InterpolateRow<float, 4, filter>( s, H, y, win.x1, win.x2, &out[(std::size_t)(y - win.y1) * (win.x2 - win.x1) * 4] );
    }
    if (o.clipNegative) {
        // the caller's clip of the output (Transform3x3Processor), as ofxsGPUDownscaleStore's
        for (float& v : out) {
            v = (v < 0.f) ? 0.f : v;
        }
    }
}

void
cpuDownscaleRender(OFX::FilterEnum filter,
                   const OFX::Matrix3x3& H,
                   const OfxRectI& win,
                   const Plate& src,
                   const DownscaleOptions& o,
                   std::vector<float>& out)
{
    switch (filter) {
#define SX_CASE(f) case OFX::f: cpuDownscaleRenderOf<OFX::f>(H, win, src, o, out); break;
    SX_CASE(eFilterImpulse) SX_CASE(eFilterBox) SX_CASE(eFilterBilinear) SX_CASE(eFilterCubic) SX_CASE(eFilterKeys)
    SX_CASE(eFilterSimon) SX_CASE(eFilterRifman) SX_CASE(eFilterMitchell) SX_CASE(eFilterParzen) SX_CASE(eFilterNotch)
    SX_CASE(eFilterLanczos4) SX_CASE(eFilterLanczos6) SX_CASE(eFilterSinc4)
#undef SX_CASE
    }
}

// K, the number of terms of the pixel's float sums: Supersampling's samples, or Box's pixels, from the CPU's
// derivatives with and without the edge's (the larger)
double
superTerms(OFX::FilterEnum filter,
           const OFX::Matrix3x3& H,
           int x,
           int y,
           const Plate& src)
{
    double K = 1.;
    for (int keep = 0; keep < 2; ++keep) {
        double fx, fy, J[4];
        if ( !OFX::ofxsFilterTransformPixel(H, x, y, keep ? OFX::kOfxsFilterAnywhere : src.bounds, false, &fx, &fy, J) ) {
            continue;
        }
        if (filter == OFX::eFilterBox) {
            // the bounding box, linearized or of the corners (up to twice as wide under these perspectives)
            K = (std::max)( K, ( 2. * ( std::fabs(J[0]) + std::fabs(J[1]) ) + 2. ) * ( 2. * ( std::fabs(J[2]) + std::fabs(J[3]) ) + 2. ) );
        } else {
            const int lx = OFX::ofxsFilterSuperLevel(J[0] * J[0] + J[2] * J[2]);
            const int ly = OFX::ofxsFilterSuperLevel(J[1] * J[1] + J[3] * J[3]);
            K = (std::max)( K, std::pow(3., lx + ly) + 1. );
        }
    }

    return K;
}

// The classes that the limit of a sum with infinite samples (OfxsFilterLimit) may take on the GPU: +inf, -inf, or
// finite, where its coefficient m of the infinities may be 0 (Section 3.3). The weights' rounding moves a coefficient
// by up to 2^-18 of the sum of its terms' absolute values, so m may take the classes of that interval; a pass's limit
// (ofxsFilterPassLimit) takes +1, -1 or 0 by its class, which the next sum's interval spans. A decision tie is a limit
// that may take more than one class; the GPU's class must be one of them.
enum LimitReach { kReachNone = 0, kReachPos = 1, kReachNeg = 2, kReachFinite = 4 };

// the classes of a coefficient within [lo, hi]
int
reachOf(double lo,
        double hi)
{
    return ( (hi > 0.) ? kReachPos : 0 ) | ( (lo < 0.) ? kReachNeg : 0 ) | ( ( (lo <= 0.) && (0. <= hi) ) ? kReachFinite : 0 );
}

// whether a limit may take more than one class
bool
reachTie(int r)
{
    return (r & (r - 1)) != 0;
}

// whether a limit that may take the classes r may give v
bool
reaches(int r,
        float v)
{
    return std::isnan(v) ? false : std::isinf(v) ? ( r & ( (v > 0.f) ? kReachPos : kReachNeg ) ) != 0 : (r & kReachFinite) != 0;
}

// a pass's limit of the classes r, times k: its bounds, into [*lo, *hi]
void
reachTimes(int r,
           double k,
           double* lo,
           double* hi)
{
    *lo = HUGE_VAL;
    *hi = -HUGE_VAL;
    const auto take = [&](double v) {
        *lo = (std::min)(*lo, v);
        *hi = (std::max)(*hi, v);
    };
    if (r & kReachPos) {
        take(k);
    }
    if (r & kReachNeg) {
        take(-k);
    }
    if (r & kReachFinite) {
        take(0.);
    }
}

// One pass of a limit's sum (a column of Exact's, Rows' or Feline's taps): its outer weight k, the coefficient m of
// its infinite samples and sum |k| over them (absm), and the sum f of its finite samples' terms and their sum |k s| (s)
struct LimitColumn
{
    double k, m, absm, f, s;
};
typedef std::vector<LimitColumn> LimitColumns;

// The classes of the limit of the infinite samples of channel c under the taps tx and ty (kReachNone without
// infinities): column by column (outer = x) or row by row (Deringing's limits), each inner sum's limit, then the outer
// sum of those; and, with passes, those columns (LimitColumn)
int
exactLimitReach(const OFX::OfxsFilterPrefilterTaps& tx,
                const OFX::OfxsFilterPrefilterTaps& ty,
                const Plate& src,
                int c,
                bool columns,
                LimitColumns* passes = nullptr)
{
    const double eps = std::ldexp(1., -18);
    const OFX::OfxsFilterPrefilterTaps& outer = columns ? tx : ty;
    const OFX::OfxsFilterPrefilterTaps& inner = columns ? ty : tx;
    double lo = 0., hi = 0., absM = 0.;
    bool any = false;
    for (int a = 0; a < outer.n; ++a) {
        if (outer.index[a] < 0) {
            continue;
        }
        double m = 0., absm = 0., fa = 0., sa = 0.;
        for (int b = 0; b < inner.n; ++b) {
            if (inner.index[b] < 0) {
                continue;
            }
            const int i = columns ? a : b, j = columns ? b : a;
            const float v = src.data[(std::size_t)ty.index[j] * src.stride + (std::size_t)tx.index[i] * 4 + c];
            if ( std::isinf(v) ) {
                m += (v > 0.f) ? inner.k[b] : -inner.k[b];
                absm += std::fabs(inner.k[b]);
            } else if ( std::isfinite(v) ) {
                fa += inner.k[b] * v;
                sa += std::fabs(inner.k[b] * v);
            }
        }
        if (passes) {
            passes->push_back( { outer.k[a], m, absm, fa, sa } );
        }
        if (absm == 0.) {
            continue;
        }
        any = true;
        double l, h;
        reachTimes(reachOf(m - eps * absm, m + eps * absm), outer.k[a], &l, &h);
        lo += l;
        hi += h;
        absM += std::fabs(outer.k[a]);
    }

    return any ? reachOf(lo - eps * absM, hi + eps * absM) : kReachNone;
}

// A bound of the absolute value of a finite limit of channel c under the taps tx and ty: its finite samples' terms,
// in any subset and either order, sum to at most sum |kx ky s| over them; with Deringing's or Clamp's per-pass range,
// a pass's result is its sum or one of its samples, so at most the larger of its row's or column's sum |k s| and
// max |s|, and the outer sum of those at most sum |k| of the outer taps times that
double
finiteBound(const OFX::OfxsFilterPrefilterTaps& tx,
            const OFX::OfxsFilterPrefilterTaps& ty,
            const Plate& src,
            int c)
{
    double S = 0., maxV = 0., maxRow = 0., maxColumn = 0., Lx = 0., Ly = 0.;
    thread_local std::vector<double> columns;
    columns.assign(tx.n, 0.);
    for (int j = 0; j < ty.n; ++j) {
        if (ty.index[j] < 0) {
            continue;
        }
        Ly += std::fabs(ty.k[j]);
        double row = 0.;
        for (int i = 0; i < tx.n; ++i) {
            if (tx.index[i] < 0) {
                continue;
            }
            const double v = src.data[(std::size_t)ty.index[j] * src.stride + (std::size_t)tx.index[i] * 4 + c];
            if ( !std::isfinite(v) ) {
                continue;
            }
            S += std::fabs(tx.k[i] * ty.k[j] * v);
            row += std::fabs(tx.k[i] * v);
            columns[i] += std::fabs(ty.k[j] * v);
            maxV = (std::max)( maxV, std::fabs(v) );
        }
        maxRow = (std::max)(maxRow, row);
    }
    for (int i = 0; i < tx.n; ++i) {
        if (tx.index[i] >= 0) {
            Lx += std::fabs(tx.k[i]);
            maxColumn = (std::max)(maxColumn, columns[i]);
        }
    }
    const double pass = (std::max)( (std::max)(maxRow, maxColumn), maxV );

    return (std::max)( S, (std::max)(Lx, Ly) * pass );
}

// The classes that a limit of channel c may take (LimitReach), and a bound of its absolute value where it is finite
// (finiteBound)
struct LimitInfo
{
    int reach = kReachNone;
    double bound = 0.;
    // with sets, the passes of each of the limit's sums (exactLimitReach's, Rows'), for finiteOutcome; boundOnly where
    // a sum has no such passes (Feline's probes)
    std::vector<LimitColumns>* sets = nullptr;
    bool boundOnly = false;

    void join(int r,
              double b)
    {
        reach |= r;
        bound = (std::max)(bound, b);
    }
};

// whether a finite value v lies within a limit's bound b, with room for the GPU's rounding of its sums
bool
withinFiniteBound(float v,
                  double b)
{
    return std::fabs( (double)v ) <= b * (1. + std::ldexp(1., -10) ) + 1e-6;
}

// Whether a finite value v is a finite outcome of the limit over the passes: the passes whose coefficient may be 0
// (within 2^-18 of their sum |k|) are finite or infinite on the GPU, each choice of them whose infinite passes' outer
// coefficient may be 0 gives the sum of the finite passes' k f, and v must be one of those, within 2^-18 of their
// sum |k| s plus R12 (Section 3.3). More than 12 such passes: true (the finite bound alone decides), counted in
// gLimitFallbacks.
std::atomic<long> gLimitFallbacks(0);
bool
finiteOutcome(const LimitColumns& passes,
              float v)
{
    const double eps = std::ldexp(1., -18);
    double fixedF = 0., fixedS = 0.;
    std::vector<int> either;
    for (int a = 0; a < (int)passes.size(); ++a) {
        const LimitColumn& p = passes[a];
        if (p.absm == 0.) {
            fixedF += p.k * p.f;
            fixedS += std::fabs(p.k) * p.s;
        } else if ( reachOf(p.m - eps * p.absm, p.m + eps * p.absm) & kReachFinite ) {
            either.push_back(a);
        }
    }
    if (either.size() > 12) {
        ++gLimitFallbacks;

        return true;
    }
    for (unsigned mask = 0; mask < (1u << either.size()); ++mask) {
        double F = fixedF, S = fixedS, lo = 0., hi = 0., absM = 0.;
        bool possible = true, infinite = false;
        std::size_t e = 0;
        for (int a = 0; a < (int)passes.size() && possible; ++a) {
            const LimitColumn& p = passes[a];
            if (p.absm == 0.) {
                continue;
            }
            const bool isEither = (e < either.size()) && (either[e] == a);
            const bool finite = isEither && ( mask & (1u << e) );
            e += isEither ? 1 : 0;
            if (finite) {
                F += p.k * p.f;
                S += std::fabs(p.k) * p.s;
                continue;
            }
            const int r = reachOf(p.m - eps * p.absm, p.m + eps * p.absm) & ~kReachFinite;
            if (r == kReachNone) {
                possible = false;
                break;
            }
            double l, h;
            reachTimes(r, p.k, &l, &h);
            lo += l;
            hi += h;
            absM += std::fabs(p.k);
            infinite = true;
        }
        if ( !possible || ( infinite && !( reachOf(lo - eps * absM, hi + eps * absM) & kReachFinite ) ) ) {
            continue;
        }
        if ( std::fabs( (double)v - F ) <= eps * S + (std::max)( 1e-5 * std::fabs(F), 1e-6 ) ) {
            return true;
        }
    }

    return false;
}

// The term of the separable sum of channel c under the taps tx and ty: the weights' error, 2^-20 of
// sum_j |ky_j| sum_i |p_ij| (the rows) plus 2^-20 of sum_j |r_j| (the column), and the float-float sums', n 2^-44 of
// sum |kx ky p|, n the taps (Section 6); and that sum, into *sum
double
tapsTerm(const OFX::OfxsFilterPrefilterTaps& tx,
         const OFX::OfxsFilterPrefilterTaps& ty,
         const Plate& src,
         int c,
         double* sum = nullptr)
{
    double rows = 0., column = 0., sumWV = 0., a = 0.;
    for (int j = 0; j < ty.n; ++j) {
        if (ty.index[j] < 0) {
            continue;
        }
        double r = 0., sumV = 0.;
        for (int i = 0; i < tx.n; ++i) {
            if (tx.index[i] < 0) {
                continue;
            }
            const double v = src.data[(std::size_t)ty.index[j] * src.stride + (std::size_t)tx.index[i] * 4 + c];
            r += tx.k[i] * v;
            sumV += std::fabs(v);
            sumWV += std::fabs(tx.k[i] * ty.k[j] * v);
        }
        rows += std::fabs(ty.k[j]) * sumV;
        column += std::fabs(r);
        a += ty.k[j] * r;
    }
    if (sum) {
        *sum = a;
    }

    return std::ldexp(rows + column, -20) + std::ldexp( (double)(tx.n * ty.n) * sumWV, -44 );
}

// Exact's term for channel c of the output pixel (x, y), from the CPU's taps with and without the edge's derivatives
// (the larger, tapsTerm); and the classes that the limit of its infinite samples may take (exactLimitReach, both
// orders) and its finite bound (finiteBound), into *limit
double
exactTerm(OFX::FilterEnum filter,
          const OFX::Matrix3x3& H,
          int x,
          int y,
          const Plate& src,
          bool blackOutside,
          int c,
          LimitInfo* limit)
{
    double T = 0.;
    std::vector<LimitColumns>* sets = limit->sets;
    *limit = LimitInfo();
    limit->sets = sets;
    thread_local OFX::OfxsFilterPrefilterTaps tx, ty; // (large; one per thread)
    for (int keep = 0; keep < 2; ++keep) {
        double fx, fy, J[4];
        if ( !OFX::ofxsFilterTransformPixel(H, x, y, keep ? OFX::kOfxsFilterAnywhere : src.bounds, blackOutside && !keep, &fx, &fy, J) ||
             !OFX::ofxsFilterIsKernel(filter) ) {
            continue;
        }
        const double wx = OFX::ofxsFilterPrefilterClampWidth( OFX::ofxsFilterPrefilterWidth(J[0], J[1]) );
        const double wy = OFX::ofxsFilterPrefilterClampWidth( OFX::ofxsFilterPrefilterWidth(J[2], J[3]) );
        if ( !OFX::ofxsFilterPrefilterTaps(filter, fx, wx, blackOutside, src.bounds.x1, src.bounds.x2, src.bounds.x1, src.bounds.x2, &tx) ||
             !OFX::ofxsFilterPrefilterTaps(filter, fy, wy, blackOutside, src.bounds.y1, src.bounds.y2, src.bounds.y1, src.bounds.y2, &ty) ) {
            continue;
        }
        limit->join( exactLimitReach(tx, ty, src, c, true) | exactLimitReach(tx, ty, src, c, false), finiteBound(tx, ty, src, c) );
        if (sets) {
            for (int order = 0; order < 2; ++order) {
                sets->emplace_back();
                (void)exactLimitReach(tx, ty, src, c, order == 0, &sets->back());
            }
        }
        T = (std::max)( T, tapsTerm(tx, ty, src, c) );
    }

    return T;
}

// The limits of OfxsFilterLimit, with the classes that the GPU's may take (Section 3.3): e bounds what the weights'
// rounding moves the coefficient m by (sum |k| (|m_x| + e_x) over its terms k x, relative), within 2^-18 of which m
// may have another sign on the GPU; [m + lo, m + hi] spans the coefficients that the earlier passes' other classes
// give (lo <= 0 <= hi). A comparison of two limits whose intervals meet may go either way: it marks both operands and
// widens each to both intervals. tie marks a limit computed from one. Feline's probes on it (ofxsFilterFelineProbes)
// give, per channel, the classes of its limit (reach).
struct TieLimit
{
    double f = 0.;
    double m = 0.;
    double e = 0.;
    mutable double lo = 0.;
    mutable double hi = 0.;
    mutable bool tie = false;

    TieLimit(double v = 0.) // implicit, as OfxsFilterLimit's
        : f( std::isinf(v) ? 0. : v )
        , m( std::isinf(v) ? ( (v > 0.) ? 1. : -1. ) : 0. )
    {
    }

    TieLimit& operator+=(const TieLimit& y)
    {
        f += y.f;
        m += y.m;
        e += y.e;
        lo += y.lo;
        hi += y.hi;
        tie = tie || y.tie;

        return *this;
    }

    friend TieLimit operator+(TieLimit x,
                              const TieLimit& y)
    {
        return x += y;
    }

    friend TieLimit operator*(double k,
                              const TieLimit& x)
    {
        TieLimit r;
        r.f = k * x.f;
        r.m = k * x.m;
        r.e = std::fabs(k) * ( std::fabs(x.m) + x.e );
        r.lo = (std::min)(k * x.lo, k * x.hi);
        r.hi = (std::max)(k * x.lo, k * x.hi);
        r.tie = x.tie;

        return r;
    }

    bool isNaN() const
    {
        return std::isnan(f) || std::isnan(m);
    }

    // the coefficients that the GPU's m may take
    double low() const
    {
        return m + lo - std::ldexp(e, -18);
    }

    double high() const
    {
        return m + hi + std::ldexp(e, -18);
    }

    friend bool operator<(const TieLimit& x,
                          const TieLimit& y)
    {
        if ( x.isNaN() || y.isNaN() ) {
            return false;
        }
        if ( ( (x.e > 0.) || (y.e > 0.) || (x.lo < x.hi) || (y.lo < y.hi) ) &&
             ( x.low() <= y.high() ) && ( y.low() <= x.high() ) ) {
            const double l = (std::min)( x.m + x.lo, y.m + y.lo ), h = (std::max)( x.m + x.hi, y.m + y.hi );
            x.lo = l - x.m;
            x.hi = h - x.m;
            y.lo = l - y.m;
            y.hi = h - y.m;
            x.tie = y.tie = true;
        }

        return (x.m < y.m) || ( (x.m == y.m) && (x.f < y.f) );
    }

    // the classes that the GPU's limit may take (LimitReach); a NaN, none
    int reach() const
    {
        return isNaN() ? kReachNone : reachOf( low(), high() );
    }

    double value() const
    {
        if ( reachTie( reach() ) ) {
            tie = true;
        }

        return isNaN() ? (f + m) : (m > 0.) ? HUGE_VAL : (m < 0.) ? -HUGE_VAL : f;
    }
};

// the hooks of ofxsFilter.h's sums on TieLimit (found by argument-dependent lookup): a pass's limit takes +1, -1 or 0
// by its class, and spans the others that it may take
TieLimit
ofxsFilterPassLimit(const TieLimit& v)
{
    TieLimit r( v.value() );
    r.tie = v.tie;
    const int k = v.reach();
    if (k != kReachNone) {
        double l, h;
        reachTimes(k, 1., &l, &h);
        r.lo = l - r.m;
        r.hi = h - r.m;
    }

    return r;
}

bool
ofxsFilterIsNaN(const TieLimit& v)
{
    return v.isNaN();
}

template <int n>
bool
ofxsFilterAnyNaN(const TieLimit* v)
{
    for (int c = 0; c < n; ++c) {
        if ( v[c].isNaN() ) {
            return true;
        }
    }

    return false;
}

template <class A>
A
ofxsFilterAcc(const TieLimit& x)
{
    return x;
}

// Feline's terms T of the 4 channels of the output pixel (x, y), from the CPU's footprint with and without the edge's
// derivatives (the larger), and the classes that their limits may take with their finite bounds, into limit: where it doesn't scale down,
// Exact's (exactTerm, the CPU's fallback); an aligned footprint without Clamp, the taps' term of its axes
// (ofxsFilterFelineAxisTaps, tapsTerm) and exactLimitReach; else the probes' terms (tapsTerm's on each probe's taps,
// ofxsFilterFelineProbeTaps, the clamped probes' included, since Clamp is 1-Lipschitz), weighted, plus 2^-20 of
// sum_p w_p |a_p| for the probes' weights, and the classes of the probes' limit on TieLimit, whose finite bound is
// the larger of sum_p |w_p| B_p and max_p B_p, B_p each probe's finiteBound
template <OFX::FilterEnum filter>
void
felineTermsOf(const OFX::Matrix3x3& H,
              int x,
              int y,
              const Plate& src,
              const DownscaleOptions& o,
              double* T,
              LimitInfo* limit)
{
    for (int c = 0; c < 4; ++c) {
        T[c] = 0.;
        std::vector<LimitColumns>* sets = limit[c].sets;
        limit[c] = LimitInfo();
        limit[c].sets = sets;
    }
    if constexpr ( OFX::ofxsFilterIsKernel(filter) ) {
        const OfxRectI& b = src.bounds;
        const bool clampProbes = o.clamp && OFX::ofxsFilterUsesClamp(filter);
        thread_local OFX::OfxsFilterPrefilterTaps tx, ty; // (large; one per thread)
        thread_local OFX::OfxsFilterFelineProbeTaps px, py;
        for (int keep = 0; keep < 2; ++keep) {
            double fx, fy, J[4];
            if ( !OFX::ofxsFilterTransformPixel(H, x, y, keep ? OFX::kOfxsFilterAnywhere : b, o.blackOutside && !keep, &fx, &fy, J) ) {
                continue;
            }
            OFX::OfxsFilterFelineFootprint fp;
            const double wx = OFX::ofxsFilterPrefilterWidth(J[0], J[1]);
            const double wy = OFX::ofxsFilterPrefilterWidth(J[2], J[3]);
            const bool aligned = OFX::ofxsFilterFelineFootprint(filter, J[0], J[1], J[2], J[3], &fp) && fp.aligned && !clampProbes;
            if ( aligned &&
                 OFX::ofxsFilterFelineAxisTaps(filter, fx, wx, wy, o.blackOutside, b.x1, b.x2, b.x1, b.x2, &tx, nullptr) &&
                 OFX::ofxsFilterFelineAxisTaps(filter, fy, wy, wx, o.blackOutside, b.y1, b.y2, b.y1, b.y2, &ty, nullptr) ) {
                for (int c = 0; c < 4; ++c) {
                    T[c] = (std::max)( T[c], tapsTerm(tx, ty, src, c) );
                    limit[c].join( exactLimitReach(tx, ty, src, c, true) | exactLimitReach(tx, ty, src, c, false),
                                   finiteBound(tx, ty, src, c) );
                    if (limit[c].sets) {
                        for (int order = 0; order < 2; ++order) {
                            limit[c].sets->emplace_back();
                            (void)exactLimitReach(tx, ty, src, c, order == 0, &limit[c].sets->back());
                        }
                    }
                }
                continue;
            }
            if ( aligned || !OFX::ofxsFilterFelineFootprint(filter, J[0], J[1], J[2], J[3], &fp) ) {
                for (int c = 0; c < 4; ++c) {
                    LimitInfo r;
                    r.sets = limit[c].sets;
                    T[c] = (std::max)( T[c], exactTerm(filter, H, x, y, src, o.blackOutside, c, &r) );
                    limit[c].join(r.reach, r.bound);
                }
                continue;
            }
            OFX::OfxsFilterFelineGauss g;
            OFX::ofxsFilterFelineGaussCompute(fp.line.variance, &g);
            OFX::ofxsFilterFelineProbeTaps<filter>(fx, fp.ux, fp.line, g, &px);
            OFX::ofxsFilterFelineProbeTaps<filter>(fy, fp.uy, fp.line, g, &py);
            double bound[4] = { 0., 0., 0., 0. };
            for (int c = 0; c < 4; ++c) {
                double Tc = 0., probes = 0., sumB = 0., maxB = 0.;
                for (int p = 0; p < fp.line.n; ++p) {
                    tx.n = ty.n = px.n;
                    for (int i = 0; i < px.n; ++i) {
                        tx.k[i] = px.k[p][i];
                        ty.k[i] = py.k[p][i];
                        tx.index[i] = OFX::ofxsFilterPrefilterTapIndex(px.first[p] + i, o.blackOutside, b.x1, b.x2, b.x1, b.x2);
                        ty.index[i] = OFX::ofxsFilterPrefilterTapIndex(py.first[p] + i, o.blackOutside, b.y1, b.y2, b.y1, b.y2);
                    }
                    double a = 0.;
                    Tc += fp.line.w[p] * tapsTerm(tx, ty, src, c, &a);
                    probes += fp.line.w[p] * std::fabs(a);
                    const double Bp = finiteBound(tx, ty, src, c);
                    sumB += std::fabs(fp.line.w[p]) * Bp;
                    maxB = (std::max)(maxB, Bp);
                }
                T[c] = (std::max)( T[c], Tc + std::ldexp(probes, -20) );
                bound[c] = (std::max)(sumB, maxB);
            }
            TieLimit acc[4];
            (void)OFX::ofxsFilterFelineProbes<float, 4, filter, TieLimit>(fx, fy, fp, g, src.image.get(), o.blackOutside, clampProbes, o.clampMode, acc);
            for (int c = 0; c < 4; ++c) {
                limit[c].join(acc[c].reach(), bound[c]);
                limit[c].boundOnly = true;
            }
        }
    }
}

void
felineTerms(OFX::FilterEnum filter,
            const OFX::Matrix3x3& H,
            int x,
            int y,
            const Plate& src,
            const DownscaleOptions& o,
            double* T,
            LimitInfo* limit)
{
    switch (filter) {
#define SX_CASE(f) case OFX::f: felineTermsOf<OFX::f>(H, x, y, src, o, T, limit); return;
    SX_CASE(eFilterImpulse) SX_CASE(eFilterBox) SX_CASE(eFilterBilinear) SX_CASE(eFilterCubic) SX_CASE(eFilterKeys)
    SX_CASE(eFilterSimon) SX_CASE(eFilterRifman) SX_CASE(eFilterMitchell) SX_CASE(eFilterParzen) SX_CASE(eFilterNotch)
    SX_CASE(eFilterLanczos4) SX_CASE(eFilterLanczos6) SX_CASE(eFilterSinc4)
#undef SX_CASE
    }
}

// Rows' term for channel c of the output pixel (x, y), as exactTerm's but from the CPU's taps of Rows
// (ofxsFilterInterpolate2DRows: along the row, then across it in each column, centred on the row's line; the
// derivatives kept everywhere): the weights' error, 2^-20 of sum_i |ka_i| sum_j |p_ij| plus 2^-20 of sum_i |r_i|, and
// the float-float sums', n 2^-44 of sum |ka kc p|; the classes that the limit of its infinite samples may take (as
// exactLimitReach: each column's, then the row's of the columns) and its finite bound (as finiteBound, each column a
// pass), into *limit; and whether the entries of a set of
// taps are a decision tie (Section 3.3), into *entryTie: a position within its error of half an entry from a tap's
// centre (an exact one where a transform maps a pixel centre onto a pixel edge), whose entries are those of either side
template <OFX::FilterEnum filter>
double
rowsTermOf(const OFX::Matrix3x3& H,
           int x,
           int y,
           const Plate& src,
           bool blackOutside,
           int c,
           LimitInfo* limit,
           bool* entryTie)
{
    std::vector<LimitColumns>* sets = limit->sets;
    *limit = LimitInfo();
    limit->sets = sets;
    *entryTie = false;
    const auto tie = [](double f, double w) {
        const int entries = OFX::ofxsFilterRowsEntries(w);
        const double t = entries * 0.5 - 0.5 - f * entries;

        return std::fabs( t - std::nearbyint(t) ) <= std::ldexp(1. + std::fabs(f) * entries, -30);
    };
    double fx, fy, J[4];
    LimitColumns* passes = nullptr;
    if (limit->sets) {
        limit->sets->emplace_back();
        passes = &limit->sets->back();
    }
    if constexpr ( !OFX::ofxsFilterIsKernel(filter) ) {
        return 0.;
    } else {
        if ( !OFX::ofxsFilterTransformPixel(H, x, y, OFX::kOfxsFilterAnywhere, false, &fx, &fy, J) ) {
            return 0.;
        }
        const bool rows = !( std::fabs(J[0]) < std::fabs(J[2]) );
        const double along = rows ? J[0] : J[2];
        double slope = (along != 0.) ? (rows ? J[2] : J[0]) / along : 0.;
        slope = std::isfinite(slope) ? slope : 0.;
        const double wa = OFX::ofxsFilterPrefilterClampWidth(std::fabs(along), OFX::kOfxsFilterRowsMaxWidth);
        const double wc = OFX::ofxsFilterPrefilterClampWidth(std::fabs(rows ? J[3] : J[1]), OFX::kOfxsFilterRowsMaxWidth);
        const double fa = rows ? fx : fy, fc = rows ? fy : fx;
        const OfxRectI& b = src.bounds;
        thread_local OFX::OfxsFilterRowsTaps<filter> ta, tc;
        *entryTie = tie(fa, wa);
        if ( !OFX::ofxsFilterRowsTaps<filter>(fa, wa, blackOutside, rows ? b.x1 : b.y1, rows ? b.x2 : b.y2, rows ? b.x1 : b.y1, rows ? b.x2 : b.y2, &ta) ) {
            return 0.;
        }
        const double eps = std::ldexp(1., -18);
        double lo = 0., hi = 0., absM = 0., weights = 0., column = 0., sumWV = 0., La = 0., maxPass = 0.;
        bool any = false;
        int n = 0;
        for (int i = 0; i < ta.n; ++i) {
            if ( (ta.k[i] == 0.) || (ta.index[i] < 0) ) {
                continue;
            }
            const double f = fc + slope * (ta.first + i + 0.5 - fa);
            *entryTie = *entryTie || tie(f, wc);
            if ( !OFX::ofxsFilterRowsTaps<filter>(f, wc, blackOutside, rows ? b.y1 : b.x1, rows ? b.y2 : b.x2, rows ? b.y1 : b.x1, rows ? b.y2 : b.x2, &tc) ) {
                continue;
            }
            double r = 0., sumV = 0., m = 0., absm = 0., pass = 0.;
            for (int j = 0; j < tc.n; ++j) {
                if ( (tc.k[j] == 0.) || (tc.index[j] < 0) ) {
                    continue;
                }
                const int ix = rows ? ta.index[i] : tc.index[j], iy = rows ? tc.index[j] : ta.index[i];
                const double v = src.data[(std::size_t)iy * src.stride + (std::size_t)ix * 4 + c];
                if ( std::isinf(v) ) {
                    m += (v > 0.) ? tc.k[j] : -tc.k[j];
                    absm += std::fabs(tc.k[j]);
                } else if ( std::isfinite(v) ) {
                    r += tc.k[j] * v;
                    sumV += std::fabs(v);
                    sumWV += std::fabs(ta.k[i] * tc.k[j] * v);
                    pass += std::fabs(tc.k[j] * v);
                    maxPass = (std::max)( maxPass, std::fabs(v) );
                }
                ++n;
            }
            weights += std::fabs(ta.k[i]) * sumV;
            La += std::fabs(ta.k[i]);
            if (passes) {
                passes->push_back( { ta.k[i], m, absm, r, pass } );
            }
            maxPass = (std::max)(maxPass, pass);
            column += std::fabs(r);
            if (absm > 0.) {
                any = true;
                double l, h;
                reachTimes(reachOf(m - eps * absm, m + eps * absm), ta.k[i], &l, &h);
                lo += l;
                hi += h;
                absM += std::fabs(ta.k[i]);
            }
        }
        limit->join( any ? reachOf(lo - eps * absM, hi + eps * absM) : kReachNone, (std::max)(sumWV, La * maxPass) );

        return std::ldexp(weights + column, -20) + std::ldexp( (double)n * sumWV, -44 );
    }
}

double
rowsTerm(OFX::FilterEnum filter,
         const OFX::Matrix3x3& H,
         int x,
         int y,
         const Plate& src,
         bool blackOutside,
         int c,
         LimitInfo* limit,
         bool* entryTie)
{
    switch (filter) {
#define SX_CASE(f) case OFX::f: return rowsTermOf<OFX::f>(H, x, y, src, blackOutside, c, limit, entryTie);
    SX_CASE(eFilterImpulse) SX_CASE(eFilterBox) SX_CASE(eFilterBilinear) SX_CASE(eFilterCubic) SX_CASE(eFilterKeys)
    SX_CASE(eFilterSimon) SX_CASE(eFilterRifman) SX_CASE(eFilterMitchell) SX_CASE(eFilterParzen) SX_CASE(eFilterNotch)
    SX_CASE(eFilterLanczos4) SX_CASE(eFilterLanczos6) SX_CASE(eFilterSinc4)
#undef SX_CASE
    }
    *limit = LimitInfo();
    *entryTie = false;

    return 0.;
}

// the sum of |v| of channel c over the source pixels of the bounding box of the output pixel (x, y)'s projected corners
// (clamped to the plate), an upper bound of the absolute values of Box's partial sums times its area
double
boxAbsSum(const OFX::Matrix3x3& H,
          int x,
          int y,
          const Plate& src,
          int c)
{
    OfxRectD box = { 0., 0., 0., 0. };
    if ( !OFX::ofxsFilterPixelCornersBox(H, x, y, &box) ) {
        return HUGE_VAL;
    }
    double sum = 0.;
    for (int j = (int)std::floor(box.y1) - 1; j <= (int)std::ceil(box.y2); ++j) {
        for (int i = (int)std::floor(box.x1) - 1; i <= (int)std::ceil(box.x2); ++i) {
            const double v = src.tap(i, j, c, false);
            sum += std::isfinite(v) ? std::fabs(v) : 0.;
        }
    }

    return sum;
}

// Per channel, the samples of a plate that are hazards for a comparison of values: not finite, or near FLT_MAX (at
// least 1e30; the plates hold 2e38, 3e38 and FLT_MAX), whose float sums may overflow on one side only; counted over
// rectangles by summed-area tables
struct Hazards
{
    OfxRectI b;
    std::vector<int> sat[4]; // (width + 1) x (height + 1): the hazards below and left of each corner

    explicit Hazards(const Plate& p)
        : b(p.bounds)
    {
        const int w = b.x2 - b.x1, h = b.y2 - b.y1;
        for (int c = 0; c < 4; ++c) {
            std::vector<int>& t = sat[c];
            t.assign( (std::size_t)(w + 1) * (h + 1), 0 );
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    const float v = p.at(b.x1 + x, b.y1 + y, c);
                    const int hz = ( !std::isfinite(v) || (std::fabs(v) >= 1e30f) ) ? 1 : 0;
                    t[(std::size_t)(y + 1) * (w + 1) + x + 1] = hz + t[(std::size_t)y * (w + 1) + x + 1] + t[(std::size_t)(y + 1) * (w + 1) + x] -
                                                                t[(std::size_t)y * (w + 1) + x];
                }
            }
        }
    }

    // whether the source pixels [x1, x2) x [y1, y2) (x1 < x2, y1 < y2), each clamped to the plate as the edge mode
    // repeats it, hold a hazard of channel c: a rectangle beyond an edge reads that edge's pixels
    bool any(int c,
             int x1,
             int y1,
             int x2,
             int y2) const
    {
        const int w = b.x2 - b.x1;
        const auto clampTo = [](int v, int lo, int hi) { return (std::max)( lo, (std::min)(v, hi) ); };
        x1 = clampTo(x1, b.x1, b.x2 - 1) - b.x1;
        y1 = clampTo(y1, b.y1, b.y2 - 1) - b.y1;
        x2 = clampTo(x2 - 1, b.x1, b.x2 - 1) - b.x1 + 1;
        y2 = clampTo(y2 - 1, b.y1, b.y2 - 1) - b.y1 + 1;
        const std::vector<int>& t = sat[c];

        return t[(std::size_t)y2 * (w + 1) + x2] - t[(std::size_t)y1 * (w + 1) + x2] - t[(std::size_t)y2 * (w + 1) + x1] +
               t[(std::size_t)y1 * (w + 1) + x1] > 0;
    }
};

// Whether the footprint of channel c of the output pixel (x, y) under the downscale paths holds a hazard: a box around
// the source position, per axis (R + 1) (|J_a| + |J_b|) + 2 pixels on either side, R the filter's radius (at least 1),
// with and without the edge's derivatives; it holds the taps of Exact and Rows (R w per side, w at most
// |J_a| + |J_b|), and Supersampling's samples and their filters' taps, which lie in the image of the pixel's disc of
// radius R under J. For Feline (feline), whose probes and their Gaussians reach further, the box is also at least
// ofxsFilterPrefilterFelineReach's, plus 2 pixels. Without Black Outside, the clamped taps are the plate's edge pixels,
// which the clamped box holds; with it, the taps outside are 0, and the clamped box is a superset.
bool
downscaleHazard(OFX::FilterEnum filter,
                const OFX::Matrix3x3& H,
                int x,
                int y,
                const Plate& src,
                const Hazards& hz,
                int c,
                bool feline)
{
    const double R = (std::max)(OFX::ofxsFilterRadius(filter), 1);
    for (int keep = 0; keep < 2; ++keep) {
        double fx, fy, J[4];
        if ( !OFX::ofxsFilterTransformPixel(H, x, y, keep ? OFX::kOfxsFilterAnywhere : src.bounds, false, &fx, &fy, J) ) {
            continue;
        }
        double hx = (R + 1.) * ( std::fabs(J[0]) + std::fabs(J[1]) ) + 2.;
        double hy = (R + 1.) * ( std::fabs(J[2]) + std::fabs(J[3]) ) + 2.;
        if (feline) {
            const OfxPointD reach = OFX::ofxsFilterPrefilterFelineReach( filter, OFX::ofxsFilterPrefilterWidth(J[0], J[1]),
                                                                         OFX::ofxsFilterPrefilterWidth(J[2], J[3]) );
            hx = (std::max)(hx, reach.x + 2.);
            hy = (std::max)(hy, reach.y + 2.);
        }
        const double big = 1e9; // (a footprint wider than any plate)
        const auto lo = [&](double v) { return (int)std::floor( (std::max)(v, -big) ); };
        const auto hi = [&](double v) { return (int)std::ceil( (std::min)(v, big) ) + 1; };
        if ( !std::isfinite(hx) || !std::isfinite(hy) ||
             hz.any( c, lo(fx - hx), lo(fy - hy), hi(fx + hx), hi(fy + hy) ) ) {
            return true;
        }
    }

    return false;
}

// a downscale check's item (runDownscaleChecks): its plate, filter and options, the renders, and the comparison's
// counts and statistics
struct DownscaleItem
{
    const Plate* src = nullptr;
    const Hazards* hazards = nullptr;
    Content content = Content::eNoisy;
    OFX::FilterEnum filter = OFX::eFilterImpulse;
    DownscaleOptions o = {};
    OfxsGPUTransformParams p = {};
    std::vector<float> g, gs;
    long fails = 0, ties = 0, limitTies = 0, entryTies = 0;
    long cornerTies = 0, overflowTies = 0, cornerCandidates = 0, overflowCandidates = 0, superDiffs = 0, superDiffBad = 0;
    ContentStats stats;
    std::string first, dump;
};

// Whether the finite GPU value v of channel c of the output pixel (x, y) can be the limit's (limit, from the path's
// term): within its finite bound (finiteBound), and, where its sums are passes without a clamp (Exact's, Rows' and
// Feline's taps, not Feline's probes, Clamp or Rows' negative clip), one of their finite outcomes (finiteOutcome);
// entryTie: Rows' entries are a decision tie, so that the GPU's passes may be the other entries' (the bound alone)
bool
limitFiniteOutcome(Kernel kernel,
                   const OFX::Matrix3x3& H,
                   int x,
                   int y,
                   const DownscaleItem& it,
                   int c,
                   const LimitInfo& limit,
                   bool entryTie,
                   float v)
{
    const DownscaleOptions& o = it.o;
    if ( !withinFiniteBound(v, limit.bound) ) {
        return false;
    }
    if ( limit.boundOnly || entryTie || (o.clamp && OFX::ofxsFilterUsesClamp(it.filter)) || o.clipNegative ) {
        return true;
    }
    std::vector<LimitColumns> sets;
    if (kernel == eKernelFeline) {
        LimitInfo l[4];
        double T[4];
        l[c].sets = &sets;
        felineTerms(it.filter, H, x, y, *it.src, o, T, l);
        if (l[c].boundOnly) {
            return true;
        }
    } else {
        LimitInfo l;
        l.sets = &sets;
        bool rowsEntryTie = false; // unused here: this pass only collects the limit sets
        if (kernel == eKernelRows) {
            (void)rowsTerm(it.filter, H, x, y, *it.src, o.blackOutside, c, &l, &rowsEntryTie);
        } else {
            (void)exactTerm(it.filter, H, x, y, *it.src, o.blackOutside, c, &l);
        }
    }
    for (const LimitColumns& passes : sets) {
        if ( finiteOutcome(passes, v) ) {
            return true;
        }
    }

    return false;
}

// The comparison of a downscale item's render with the CPU's (runDownscaleChecks), into its counts: the class of every
// sample, and its value within R12 plus the path's term where the footprint holds no hazard (downscaleHazard: on the
// noisy and mixed-sign plates, every sample; on the special plates, the others are left out, and counted), with the
// decision ties of Box's corners, Rows' entries, the limits of opposite infinities and Box's float integral's overflow
void
compareDownscale(Kernel kernel,
                 const OFX::Matrix3x3& H,
                 const OfxRectI& win,
                 DownscaleItem& it,
                 bool dump)
{
    const bool feline = (kernel == eKernelFeline);
    const bool exact = (kernel == eKernelExact) || feline;
    const bool rowsPath = (kernel == eKernelRows);
    const OFX::FilterEnum filter = it.filter;
    const DownscaleOptions& o = it.o;
    const OfxsGPUTransformParams& p = it.p;
    const Plate& src = *it.src;
    const bool special = (it.content == Content::eSpecial) || (it.content == Content::eSpecialSparse);
    const std::vector<float>& g = it.g;
    const std::vector<float>& gs = it.gs;
    std::vector<float> cpu;
    cpuDownscaleRender(filter, H, win, src, o, cpu);
    const auto dumpTie = [&](const char* kind, int x, int y, int c, float gv, float cv) {
        if (dump) {
            char m[160];
            std::snprintf(m, sizeof(m), "box tie | %s | %d %d c %d | GPU %.9g | CPU %.9g\n", kind, x, y, c, gv, cv);
            it.dump += m;
        }
    };
    for (int y = win.y1; y < win.y2; ++y) {
        for (int x = win.x1; x < win.x2; ++x) {
            const std::size_t k = ( (std::size_t)(y - win.y1) * (win.x2 - win.x1) + (x - win.x1) ) * 4;
            // the candidates of Box's ties, from the geometry and the data: a pixel whose box corner lies within the
            // positions' error of a source pixel edge (under a perspective; Section 5.2), a sample whose integral's
            // terms reach FLT_MAX
            bool cornerCandidate = false;
            bool overflowCandidate[4] = { false, false, false, false };
            if (filter == OFX::eFilterBox) {
                R::OfxsGPUFF gb[4];
                if ( !p.m.affine && R::ofxsGPUCornersBox(&p.m, x, y, gb) ) {
                    for (int e = 0; e < 4; ++e) {
                        const double v = (double)gb[e].hi + (double)gb[e].lo;
                        cornerCandidate = cornerCandidate ||
                                          ( std::fabs( v - std::nearbyint(v) ) <= kBoxCornerEta * (std::max)(std::fabs(v), 1.) );
                    }
                }
                for (int c = 0; c < 4; ++c) {
                    overflowCandidate[c] = special && (boxAbsSum(H, x, y, src, c) >= 0.99 * (double)FLT_MAX);
                    it.overflowCandidates += overflowCandidate[c] ? 1 : 0;
                    if ( !gs.empty() && std::memcmp(&gs[k + c], &g[k + c], sizeof(float)) ) {
                        ++it.superDiffs;
                        it.superDiffBad += (overflowCandidate[c] || cornerCandidate) ? 0 : 1;
                    }
                }
                it.cornerCandidates += cornerCandidate ? 4 : 0;
            }
            const double K = superTerms(filter, H, x, y, src);
            bool pixelEntryTie = false;
            double felineT[4] = { 0., 0., 0., 0. };
            LimitInfo felineLimit[4];
            if (feline) {
                felineTerms(filter, H, x, y, src, o, felineT, felineLimit);
            }
            for (int c = 0; c < 4; ++c) {
                // the values are compared where the footprint holds no hazard
                const bool values = !special || !downscaleHazard(filter, H, x, y, src, *it.hazards, c, feline);
                double fpMax = 0.;
                bool limitTie = false;
                // the centre sample's own term (the plain filter's), and the path's
                double T = 0.;
                LimitInfo limit = feline ? felineLimit[c] : LimitInfo();
                bool entryTie = false;
                const double TE = feline ? felineT[c] :
                                  exact ? exactTerm(filter, H, x, y, src, o.blackOutside, c, &limit) :
                                  rowsPath ? rowsTerm(filter, H, x, y, src, o.blackOutside, c, &limit, &entryTie) : 0.;
                const int reach = limit.reach;
                if (values) {
                    T = pathTerm(filter, H, x, y, src, o.blackOutside, c, &fpMax, &limitTie) + TE;
                    if ( (!exact && !rowsPath) || !OFX::ofxsFilterIsKernel(filter) ) {
                        T += 2. * K * kU;
                    }
                }
                const float gv = g[k + c], cv = cpu[k + c];
                const double r12 = (std::max)( 1e-5 * std::fabs(cv), 1e-6 );
                bool bad;
                if ( classOf(gv) != classOf(cv) ) {
                    // a class tie: an overflow, whose finite side is near FLT_MAX and whose other side is an infinity,
                    // or a decision tie of the limit of opposite infinities (Exact's, Rows' or Feline's), which the
                    // GPU's class must be able to take (LimitReach), a finite GPU value one of its finite outcomes
                    // (limitFiniteOutcome); never a NaN
                    const bool nan = std::isnan(gv) || std::isnan(cv);
                    const double fin = std::isfinite(gv) ? gv : cv;
                    bad = nan || !( std::isfinite(fin) && std::fabs(fin) >= 0.99 * (double)FLT_MAX );
                    if ( bad && !nan && reachTie(reach) && reaches(reach, gv) && reaches(reach, cv) &&
                         ( !std::isfinite(gv) || limitFiniteOutcome(kernel, H, x, y, it, c, limit, entryTie, gv) ) ) {
                        bad = false;
                        ++it.limitTies;
                    }
                } else {
                    bad = std::isfinite(cv) && values && std::fabs( (double)gv - (double)cv ) > r12 + T;
                    if ( std::isfinite(cv) && !bad ) {
                        if (values) {
                            const double e = std::fabs( (double)gv - (double)cv ) / r12;
                            ++it.stats.compared;
                            it.stats.pastR12 += (e > 1.) ? 1 : 0;
                            it.stats.largestR12 = (std::max)(it.stats.largestR12, e);
                        } else {
                            ++it.stats.skipped;
                        }
                    }
                }
                const bool beyond = bad; // (past the threshold or of another class, before the decision ties)
                if ( bad && (filter == OFX::eFilterBox) && !p.m.affine ) {
                    // a decision tie of Box's corners (Section 3.3): a corner within the positions' error of a pixel
                    // edge, which the two sides round to either side; the CPU's integral over the GPU's box must then
                    // give the GPU's value
                    R::OfxsGPUFF gb[4];
                    if ( R::ofxsGPUCornersBox(&p.m, x, y, gb) ) {
                        const OfxRectD box = { (double)gb[0].hi + gb[0].lo, (double)gb[1].hi + gb[1].lo,
                                               (double)gb[2].hi + gb[2].lo, (double)gb[3].hi + gb[3].lo };
                        float at[4];
                        if ( OFX::ofxsFilterIntegrateBox<float, 4>(box, src.image.get(), o.blackOutside, at) &&
                             ( classOf(at[c]) == classOf(gv) ) &&
                             ( !std::isfinite(gv) || !values ||
                               std::fabs( (double)gv - (double)at[c] ) <= (std::max)( 1e-5 * std::fabs(at[c]), 1e-6 ) + T ) ) {
                            bad = false;
                            ++it.ties;
                            ++it.cornerTies;
                            dumpTie("corner", x, y, c, gv, cv);
                        }
                    }
                }
                if (bad && entryTie) {
                    // a decision tie of Rows' entries: the CPU's Rows at the GPU's position and derivatives must then
                    // give the GPU's value
                    R::OfxsGPUFF gx, gy, GJ[4];
                    int jcase = 0;
                    float at[4] = { 0.f, 0.f, 0.f, 0.f };
                    if ( R::ofxsGPUDownscaleSetup(&p, &p.m, x, y, &gx, &gy, GJ, &jcase) ) {
                        const auto d = [](const R::OfxsGPUFF& v) { return (double)v.hi + (double)v.lo; };
                        (void)OFX::ofxsFilterDispatch<OFX::eFilterSetSinc>(filter, o.clamp, [&](auto f, auto cl) {
                            OFX::ofxsFilterInterpolate2DRows<float, 4, decltype(f)::value, decltype(cl)::value>(
                                d(gx), d(gy), d(GJ[0]), d(GJ[1]), d(GJ[2]), d(GJ[3]), src.image.get(), o.blackOutside, at,
                                o.clampMode, o.clipNegative);
                        });
                    }
                    const float a = (o.clipNegative && (at[c] < 0.f)) ? 0.f : at[c];
                    if ( ( classOf(a) == classOf(gv) ) &&
                         ( !std::isfinite(gv) || !values ||
                           std::fabs( (double)gv - (double)a ) <= (std::max)( 1e-5 * std::fabs(a), 1e-6 ) + T ) ) {
                        bad = false;
                        pixelEntryTie = true;
                    }
                }
                if ( bad && (filter == OFX::eFilterBox) && ( classOf(gv) != classOf(cv) ) &&
                     ( std::isinf(gv) || std::isinf(cv) ) && !std::isnan(gv) && !std::isnan(cv) &&
                     boxAbsSum(H, x, y, src, c) >= 0.99 * (double)FLT_MAX ) {
                    // an overflow tie of Box's float integral: its terms reach FLT_MAX, so a partial sum may overflow
                    // on one side only (fused or separate multiply-adds)
                    bad = false;
                    ++it.ties;
                    ++it.overflowTies;
                    dumpTie("overflow", x, y, c, gv, cv);
                }
                it.stats.ties += (beyond && !bad) ? 1 : 0;
                if (bad) {
                    if ( it.first.empty() ) {
                        char m[160];
                        std::snprintf(m, sizeof(m), " (first: (%d, %d) c %d: GPU %.9g, CPU %.9g, threshold %.3g)", x, y, c, gv, cv, r12 + T);
                        it.first = m;
                    }
                    ++it.fails;
                }
            }
            it.entryTies += pixelEntryTie ? 1 : 0;
        }
    }
    std::vector<float>().swap(it.g);
    std::vector<float>().swap(it.gs);
}
void
runDownscaleChecks(Kernel kernel)
{
    struct DownscaleCase
    {
        const char* name;
        OfxRectI win;
        OFX::Matrix3x3 H;
    };
    const bool feline = (kernel == eKernelFeline);
    const bool exact = (kernel == eKernelExact) || feline;
    const bool rowsPath = (kernel == eKernelRows);
    const char* const path = feline ? "Feline" : exact ? "Exact" : rowsPath ? "Rows" : "Supersampling";
    const OfxRectI b = { 0, 0, 96, 80 };
    // Rows renders every scale with its filters: also a rotation and a magnification, whose rows slope
    const DownscaleCase cases[] = {
        { "rotation 17 degrees, scale 1/5", OfxRectI{ -4, -4, 30, 26 }, rotation(17., 1.3, -2.1, 0., 0., 0.2) },
        { "scale 1/12 x 1/2", OfxRectI{ -3, -3, 11, 43 }, OFX::Matrix3x3(12., 0., 0.3, 0., 2., -0.2, 0., 0., 1.) },
        { "scale 1/40", OfxRectI{ -2, -2, 5, 5 }, OFX::Matrix3x3(40., 0., 1.7, 0., 40., 0.9, 0., 0., 1.) },
        { "perspective, scale 1/3", OfxRectI{ -4, -4, 36, 30 }, OFX::Matrix3x3(3., 0.2, 0., 0.1, 3., 0., 0.002, 0.003, 1.) },
        { "rotation 30 degrees", OfxRectI{ -6, -5, 50, 40 }, rotation(30., 1.3, -2.1, 48., 40., 1.) },
        { "rotation 70 degrees, magnified 1.7", OfxRectI{ -6, -5, 50, 40 }, rotation(70., 20.3, 7.7, 48., 40., 1.7) },
    };
    const int nCases = rowsPath ? 6 : 4;
    // Supersampling: Clamp (Deringing, the plain filter's) off and on; Exact and Feline: off, the range clamp, and per
    // pass (Feline: its probes clamped, a NaN interpolation kept); Rows: those, and eFilterClampNegative's Clamp
    // (clipNegative) without Deringing and with it
    const int nClamps = exact ? 3 : rowsPath ? 5 : 2;
    long ties = 0, limitTies = 0, entryTies = 0;
    ContentStats sparse; // (the sparse special plate's)
    long boxCornerTies = 0, boxOverflowTies = 0, boxCornerCandidates = 0, boxOverflowCandidates = 0, boxSuperDiffs = 0, superDiffBad = 0;
    // SX_GPU_RESAMPLE_DUMP: each tie of Box, for the diagnosis of a device's counts
    const bool dump = std::getenv("SX_GPU_RESAMPLE_DUMP") != nullptr;
    if (feline) {
        // the kernel's constants: the CPU's doubles to the float-float pairs' precision
        const auto closeFF = [](const float* ff, double d) { return std::fabs( (double)ff[0] + (double)ff[1] - d ) <= std::ldexp(std::fabs(d), -46); };
        for (OFX::FilterEnum filter : kFilters) {
            check(closeFF( R::kOfxsGPUFelineRecon + 2 * (int)filter, OFX::ofxsFilterFelineRecon(filter) ),
                  std::string("Feline's reconstruction of ") + filterName(filter));
        }
        const double c = OFX::kOfxsFilterFelineGaussianSigma;
        check(closeFF(R::kOfxsGPUFelineSigma, c) && closeFF(R::kOfxsGPUFelineSigma + 2, c * c) && closeFF(R::kOfxsGPUFelineSigma + 4, 4. * c),
              "Feline's c, c^2 and 4 c");
    }
    // Rows' tables, per filter
    std::vector<std::vector<float>> tables( std::size(kFilters) );
    if (rowsPath) {
        for (OFX::FilterEnum filter : kFilters) {
            std::vector<float>& t = tables[(std::size_t)filter];
            t.assign(OFX::kOfxsGPURowsTableFloats, 0.f);
            check(OFX::ofxsGPUTransformRowsTable( filter, t.data() ), std::string("Rows' table of ") + filterName(filter));
        }
    }
    // one item per plate, filter and options (DownscaleItem): rendered and compared on every core (renderAndCompare),
    // then checked in order, one case at a time
    for (int ci = 0; ci < nCases; ++ci) {
        const DownscaleCase& cs = cases[ci];
        std::vector<std::unique_ptr<Plate>> plates;
        std::vector<std::unique_ptr<Hazards>> hazards;
        std::vector<DownscaleItem> items;
        for (Content content : { Content::eNoisy, Content::eMixedSign, Content::eSpecial, Content::eSpecialSparse }) {
            plates.emplace_back( new Plate(b) );
            fill(*plates.back(), content, 11u);
            hazards.emplace_back( new Hazards(*plates.back()) );
            for (OFX::FilterEnum filter : kFilters) {
                for (int opts = 0; opts < 2 * nClamps; ++opts) {
                    const int mode = opts / 2; // 0 off, 1 the range clamp, 2 per pass, 3 clipNegative, 4 both
                    DownscaleItem it;
                    it.src = plates.back().get();
                    it.hazards = hazards.back().get();
                    it.content = content;
                    it.filter = filter;
                    DownscaleOptions& o = it.o;
                    o.exact = exact;
                    o.feline = feline;
                    o.rows = rowsPath;
                    o.blackOutside = (opts & 1) != 0;
                    o.clamp = (mode == 1) || (mode == 2) || (mode == 4);
                    o.clipNegative = (mode >= 3);
                    o.clampMode = (mode >= 2) ? OFX::FilterClampEnum::eFilterClampNegative : OFX::FilterClampEnum::eFilterClampSourceRange;
                    it.p = paramsFor(filter, cs.H, cs.win, *it.src, o.blackOutside, o.clamp, o.clipNegative);
                    OFX::ofxsGPUTransformDownscaleSet(it.p, cs.H, b,
                                                      feline ? OFX::eFilterDownscaleFeline : exact ? OFX::eFilterDownscaleExact :
                                                      rowsPath ? OFX::eFilterDownscaleRows : OFX::eFilterDownscaleSupersampling,
                                                      o.clampMode);
                    items.push_back( std::move(it) );
                }
            }
        }
        renderAndCompare(items.size(), [&](std::size_t i) {
            DownscaleItem& it = items[i];
            renderAs(kernel, rowsPath ? tables[(std::size_t)it.filter].data() : nullptr, it.p, *it.src, it.g);
            // Exact and Feline render Box as Supersampling, with its setup: the same functions, which the device's
            // compiler may still contract differently in each kernel (Rows keeps J as its own filters do, so its Box
            // differs from Supersampling's near the edges)
            if ( (it.filter == OFX::eFilterBox) && exact ) {
                OfxsGPUTransformParams ps = it.p;
                ps.downscale = OFXS_GPU_DOWNSCALE_SUPERSAMPLING;
                renderAs(eKernelSuper, nullptr, ps, *it.src, it.gs);
            }
        }, [&](std::size_t i) {
            compareDownscale(kernel, cs.H, cs.win, items[i], dump);
        });
        for (const DownscaleItem& it : items) {
            const std::string what = std::string(path) + ", " + cs.name + ", " + contentName(it.content) + ", " + filterName(it.filter) +
                                     (it.o.clamp ? ( (it.o.clampMode == OFX::FilterClampEnum::eFilterClampNegative) ? ", Deringing" : ", Clamp" ) : "") +
                                     (it.o.clipNegative ? ", clip negative" : "") +
                                     (it.o.blackOutside ? ", Black Outside" : "");
            std::fputs(it.dump.c_str(), stdout);
            check(it.fails == 0, what + ": the CPU's class, and its value within R12 and the path's term" + it.first);
            check(it.cornerTies <= it.cornerCandidates, what + ": Box's corner ties, at most the samples of the pixels whose corner is"
                                                              " within the positions' error of an edge");
            check(it.overflowTies <= it.overflowCandidates, what + ": Box's overflow ties, at most the samples whose terms reach FLT_MAX");
            check(it.entryTies <= 4, what + ": at most 4 pixels on ties of Rows' entries");
            check(it.limitTies <= 4, what + ": at most 4 ties of the limit of opposite infinities");
            boxCornerTies += it.cornerTies;
            boxOverflowTies += it.overflowTies;
            boxCornerCandidates += it.cornerCandidates;
            boxOverflowCandidates += it.overflowCandidates;
            boxSuperDiffs += it.superDiffs;
            superDiffBad += it.superDiffBad;
            ties += it.ties;
            limitTies += it.limitTies;
            entryTies += it.entryTies;
            gStats[kernel][(int)it.content].add(it.stats);
            if (it.content == Content::eSpecialSparse) {
                sparse.add(it.stats);
            }
        }
    }
    gSuperTies += ties;
    // the sparse plate of special values keeps most footprints free of hazards (70 to 86 % of its finite samples
    // compared, measured on every path), so that a change of downscaleHazard can't leave its values unchecked
    check(sparse.compared >= 0.6 * (double)(sparse.compared + sparse.skipped),
          std::string(path) + ": at least 60 % of the sparse special plate's finite samples compared");
    check(superDiffBad == 0, std::string(path) + ": Box's render is Supersampling's, except where its corners or its integral's"
                             " overflow tie");
    std::printf("%s, Box: %ld corner ties (of %ld candidate samples), %ld overflow ties (of %ld), %ld samples that differ from"
                " the Supersampling kernel's\n", path, boxCornerTies, boxCornerCandidates, boxOverflowTies, boxOverflowCandidates,
                boxSuperDiffs);
    std::printf("%s: %ld ties of Box (its corners, or its float integral's overflow), %ld ties of the limit of opposite infinities, "
                "%ld pixels on ties of Rows' entries\n", path, ties, limitTies, entryTies);
}
void
runChecks()
{
    long pastR12 = 0;
    double maxRatio = 0.;
    {
        // the cases' items, rendered and compared on every core (renderAndCompare), then checked in order
        struct Item
        {
            const Case* cs;
            const Plate* src;
            OFX::FilterEnum filter;
            bool deringing;
            bool blackOutside;
            std::vector<float> g;
            Stats s;
        };
        const std::vector<Case> all = cases();
        std::vector<std::unique_ptr<Plate>> plates;
        std::vector<Item> items;
        for (const Case& cs : all) {
            for (Content content : { Content::eNoisy, Content::eMixedSign, Content::eSpecial }) {
                plates.emplace_back( new Plate(cs.bounds) );
                fill(*plates.back(), content, 7u);
                for (OFX::FilterEnum filter : kFilters) {
                    for (int opts = 0; opts < 4; ++opts) {
                        items.push_back( Item{ &cs, plates.back().get(), filter, (opts & 1) != 0, (opts & 2) != 0, {}, {} } );
                    }
                }
            }
        }
        renderAndCompare(items.size(), [&](std::size_t i) {
            Item& it = items[i];
            renderAs(eKernelNone, nullptr, paramsFor(it.filter, it.cs->H, it.cs->win, *it.src, it.blackOutside, it.deringing, false), *it.src, it.g);
        }, [&](std::size_t i) {
            Item& it = items[i];
            std::vector<float> cpu;
            cpuRender(it.filter, it.cs->H, it.cs->win, *it.src, it.blackOutside, it.deringing, false, cpu);
            compare(it.filter, it.cs->H, it.cs->win, *it.src, it.blackOutside, it.g, cpu, it.s);
            std::vector<float>().swap(it.g);
        });
        for (const Item& it : items) {
            const Stats& s = it.s;
            pastR12 += s.pastR12;
            maxRatio = (std::max)(maxRatio, s.maxR12Ratio);
            ContentStats t;
            t.compared = s.compared;
            t.pastR12 = s.pastR12;
            t.largestR12 = s.maxR12Ratio;
            t.ties = s.classTies;
            gStats[eKernelNone][it.src->content].add(t);
            const std::string what = std::string(it.cs->name) + ", " + contentName( (Content)it.src->content ) + ", " +
                                     filterName(it.filter) + (it.deringing ? ", Deringing" : "") +
                                     (it.blackOutside ? ", Black Outside" : "");
            check(s.pastThreshold == 0 && s.classDiff == 0,
                  what + ": within R12 and the path's term, of the CPU's class" +
                  (s.firstFailure.empty() ? std::string() : " (first: " + s.firstFailure + ")"));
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
                std::vector<float> g;
                render(paramsFor(filter, H, win, src, false, deringing != 0, false), src, g);
                Stats s;
                compare(filter, H, win, src, false, g, cpu, s);
                check(s.pastThreshold == 0 && s.classDiff == 0,
                      std::string("near FLT_MAX, ") + filterName(filter) + (deringing ? ", Deringing" : "") +
                      ": the CPU's finite values where the float sums overflow" +
                      (s.firstFailure.empty() ? std::string() : " (first: " + s.firstFailure + ")"));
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
        render(paramsFor(OFX::eFilterLanczos6, H, win, src, false, false, true), src, g);
        Stats s;
        compare(OFX::eFilterLanczos6, H, win, src, false, g, cpu, s);
        check(s.pastThreshold == 0 && s.classDiff == 0 && *std::min_element( g.begin(), g.end() ) >= 0.f,
              "Clamp: negative results are 0, the others the CPU's");
    }
    for (Kernel k : { eKernelSuper, eKernelExact, eKernelRows, eKernelFeline }) {
        const auto t0 = std::chrono::steady_clock::now();
        runDownscaleChecks(k);
        std::printf( "time | %s | %.1f s\n", kKernelLabels[k], std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() );
    }
    // eta, the largest absolute error of the normalized weights (doc/gpu-filters.md, Section 4.1), at most 2^-20:
    // one-pixel vertical lines of 1, 16 pixels apart, under a magnification by 1 - 1/1024 and 8 translations, so that
    // each output next to a line is one weight (times the y weights' sum) at one of 512 offsets; against the CPU's
    // double weights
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
        std::string etas;
        for (OFX::FilterEnum filter : kFilters) {
            double eta = 0.;
            for (int k = 0; k < 8; ++k) {
                const OFX::Matrix3x3 H(1. - 1. / 1024., 0., k / 8. / 64., 0., 1., 0., 0., 0., 1.);
                std::vector<float> cpu, g;
                cpuRender(filter, H, win, src, false, false, false, cpu);
                render(paramsFor(filter, H, win, src, false, false, false), src, g);
                for (std::size_t i = 0; i < g.size(); ++i) {
                    eta = (std::max)( eta, std::fabs( (double)g[i] - (double)cpu[i] ) );
                }
            }
            check(eta <= std::ldexp(1., -20), std::string("weights of ") + filterName(filter) + ": eta at most 2^-20");
            char b[64];
            std::snprintf( b, sizeof(b), "%s%s %.2fu", etas.empty() ? "" : ", ", filterName(filter), eta / std::ldexp(1., -24) );
            etas += b;
        }
        std::printf("weights, eta: %s\n", etas.c_str());
    }
    // Exact's eta (Section 5.3): lines 64 pixels apart, scaled down along x
    // by 2 and by 7.5, each times 1 - 1/1024, so that the footprint (at most 2 R w = 45 pixels) holds one line at most
    // and each output is one widened weight (times the y weights' sum, at width 1)
    {
        Plate src( OfxRectI{ 0, 0, 2624, 4 } );
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 2624; ++x) {
                for (int c = 0; c < 4; ++c) {
                    src.at(x, y, c) = (x % 64 == 32) ? 1.f : 0.f;
                }
            }
        }
        gKernel = eKernelExact;
        std::string etas;
        for (OFX::FilterEnum filter : kFilters) {
            if ( !OFX::ofxsFilterIsKernel(filter) ) {
                continue;
            }
            double eta = 0.;
            for (double w : { 2., 7.5 }) {
                const OfxRectI win = { 8, 2, (int)(2560. / w) - 8, 3 };
                for (int k = 0; k < 8; ++k) {
                    const OFX::Matrix3x3 H(w * (1. - 1. / 1024.), 0., k / 8. / 64., 0., 1., 0., 0., 0., 1.);
                    const DownscaleOptions o = { true, false, false, OFX::FilterClampEnum::eFilterClampSourceRange };
                    std::vector<float> cpu, g;
                    cpuDownscaleRender(filter, H, win, src, o, cpu);
                    OfxsGPUTransformParams p = paramsFor(filter, H, win, src, false, false, false);
                    OFX::ofxsGPUTransformDownscaleSet(p, H, src.bounds, OFX::eFilterDownscaleExact);
                    render(p, src, g);
                    for (std::size_t i = 0; i < g.size(); ++i) {
                        eta = (std::max)( eta, std::fabs( (double)g[i] - (double)cpu[i] ) );
                    }
                }
            }
            check(eta <= std::ldexp(1., -20), std::string("Exact's weights of ") + filterName(filter) + ": eta at most 2^-20");
            char b[64];
            std::snprintf( b, sizeof(b), "%s%s %.2fu", etas.empty() ? "" : ", ", filterName(filter), eta / std::ldexp(1., -24) );
            etas += b;
        }
        gKernel = eKernelNone;
        std::printf("Exact's weights, eta: %s\n", etas.c_str());
    }
    std::printf("%ld samples past R12 alone (accepted by the path's term), largest error %.3g R12\n", pastR12, maxRatio);
}

// how many values are not 0
long
nonZero(const std::vector<float>& v)
{
    return (long)v.size() - (long)std::count(v.begin(), v.end(), 0.f);
}

// The bands and the cost cap (doc/gpu-filters.md, Section 7.3, ofxsGPUTransformBands): the rows' bounds of |J| and
// |det J| hold at every pixel in front of the camera, and a row reported behind it has no such pixel; Feline's count
// covers the CPU's probes and Gaussian taps at every pixel; the bands cover the window once, from the bottom row and
// each row from the left, and each reads at most the budget by its own rows' bounds; a budget under one pixel's bound
// is the cost cap; and a render launched over bands, each in its own group, gives the one launch's output bit for bit
// (the kernels' positions are from p's origin, whatever the band)
//
// On a device, every launch here must be short: a system stops one that runs for too long, and its output is then wrong.
// Rows' Lanczos6 at its full width on both axes reads 387 x 387 taps per pixel, and took 320 ms for the window of the case
// "horizon" on an Apple M5 Pro, in one launch. There, a device only checks its bands, and the reference build renders them.
// A device renders it in the case "horizon across x", which widens one axis only: 16 ms.
void
runBandChecks()
{
    const OfxRectI b = { 0, 0, 96, 80 };
    struct BandCase
    {
        const char* name;
        OfxRectI win;
        OFX::Matrix3x3 H;
        bool wide; // Rows reads its largest count of taps along both axes
    };
    const BandCase bandCases[] = {
        { "rotation 17 degrees, scale 1/5", OfxRectI{ -4, -4, 30, 26 }, rotation(17., 1.3, -2.1, 0., 0., 0.2), false },
        { "perspective, scale 1/3", OfxRectI{ -4, -4, 36, 30 }, OFX::Matrix3x3(3., 0.2, 0., 0.1, 3., 0., 0.002, 0.003, 1.), false },
        { "perspective", OfxRectI{ -6, -5, 50, 40 }, perspective(48., 40.), false },
        // a plane seen nearly edge-on: det H = 1e-9 (1 - 0.001), whose rounding w's margin doesn't cover
        { "nearly edge-on", OfxRectI{ -6, -5, 50, 40 }, OFX::Matrix3x3(1., 0.5, 0.1, 0.7, 0.35 + 1e-9, 0.07, 0.01, 0.02, 1.), false },
        // a horizon that crosses the rows: w = 0.3 + 0.01 x + 0.02 y
        { "horizon", OfxRectI{ -40, -30, 40, 30 }, OFX::Matrix3x3(1., 0., 0., 0., 1., 0., 0.01, 0.02, 0.3), true },
        // one that crosses every row, w = 0.3 + 0.01 x, where the derivatives by y are at most 2
        { "horizon across x", OfxRectI{ -40, -30, 40, 30 }, OFX::Matrix3x3(1., 0., 0., 0.4, 0.01, 12., 0.01, 0., 0.3), false },
    };
    const Kernel kernels[] = { eKernelNone, eKernelSuper, eKernelExact, eKernelRows, eKernelFeline };
    const OFX::FilterDownscaleEnum paths[] = { OFX::eFilterDownscaleNone, OFX::eFilterDownscaleSupersampling,
                                               OFX::eFilterDownscaleExact, OFX::eFilterDownscaleRows,
                                               OFX::eFilterDownscaleFeline };
    const OFX::FilterEnum filters[] = { OFX::eFilterImpulse, OFX::eFilterBox, OFX::eFilterCubic, OFX::eFilterLanczos6 };
    Plate src(b);
    fill(src, Content::eNoisy, 13u);
    long nBands = 0, nPieces = 0;
    // Feline's count on the study's frame (a 1920 x 1080 source rotated by 17 degrees and scaled to 1/4), whose
    // isotropic footprints put the probes' count on an integer, where the CPU's and the bound's roundings differ with
    // the compiler
    {
        const OFX::Matrix3x3 H = rotation(17., 1.3, -2.1, 0., 0., 0.25);
        const OfxRectI win = { 0, 0, 480, 270 };
        Plate frame( OfxRectI{ 0, 0, 1920, 1080 } );
        long fails = 0;
        for (OFX::FilterEnum filter : { OFX::eFilterCubic, OFX::eFilterLanczos6 }) {
            OfxsGPUTransformParams p = paramsFor(filter, H, win, frame, false, false, false);
            OFX::ofxsGPUTransformDownscaleSet(p, H, frame.bounds, OFX::eFilterDownscaleFeline);
            const double r = OFX::ofxsFilterRadius(filter);
            for (int y = win.y1; y < win.y2; ++y) {
                OFX::OfxsGPUJacobianBound jb;
                const bool front = OFX::ofxsGPUTransformRowJacobianBound(H, y, win.x1, win.x2, &jb);
                const double bound = front ? OFX::ofxsGPUTransformPixelTaps(p, OFX::eFilterDownscaleFeline, jb) : 1.;
                for (int x = win.x1; x < win.x2; ++x) {
                    const OFX::Point3D t = H * OFX::Point3D(x + 0.5, y + 0.5, 1.);
                    double J[4];
                    OFX::ofxsFilterHomographyJacobian(H, t, J);
                    OFX::OfxsFilterFelineFootprint fp;
                    if ( OFX::ofxsFilterFelineFootprint(filter, J[0], J[1], J[2], J[3], &fp) ) {
                        const double N = (std::min)( std::ceil( 4. * std::sqrt(fp.line.variance) ),
                                                     (double)OFX::OfxsFilterFelineGauss::kMaxN );
                        const double n = 2. * r + 2. * N + 1.;
                        fails += (bound < 2. * fp.line.n * n * n) ? 1 : 0;
                    }
                }
            }
        }
        check(fails == 0, "bands, the study's frame: Feline's count covers its probes and Gaussians");
    }
    for (const BandCase& cs : bandCases) {
        // the rows' bounds of |J|, over the whole row and over pieces of it, and Feline's count
        long jFails = 0, felineFails = 0;
        OfxsGPUTransformParams pf[2];
        const OFX::FilterEnum felineFilters[2] = { OFX::eFilterCubic, OFX::eFilterLanczos6 };
        for (int fi = 0; fi < 2; ++fi) {
            pf[fi] = paramsFor(felineFilters[fi], cs.H, cs.win, src, false, false, false);
            OFX::ofxsGPUTransformDownscaleSet(pf[fi], cs.H, src.bounds, OFX::eFilterDownscaleFeline);
        }
        // an affine transform's bounds have no margin: two orders of evaluation of its determinant differ by an ulp
        const double detUlps = ( (cs.H(2,0) == 0.) && (cs.H(2,1) == 0.) ) ? 4. * std::numeric_limits<double>::epsilon() : 0.;
        for (int y = cs.win.y1; y < cs.win.y2; ++y) {
            for (int xa = cs.win.x1; xa < cs.win.x2; xa += 7) {
                for (int xb : { xa + 1, xa + 9, cs.win.x2 }) {
                    if (xb > cs.win.x2) {
                        continue;
                    }
                    OFX::OfxsGPUJacobianBound jb;
                    const bool front = OFX::ofxsGPUTransformRowJacobianBound(cs.H, y, xa, xb, &jb);
                    for (int x = xa; x < xb; ++x) {
                        const OFX::Point3D t = cs.H * OFX::Point3D(x + 0.5, y + 0.5, 1.);
                        if ( !(t.z > 0.) ) {
                            continue;
                        }
                        double J[4];
                        OFX::ofxsFilterHomographyJacobian(cs.H, t, J);
                        for (int k = 0; k < 4; ++k) {
                            jFails += ( !front || !(std::fabs(J[k]) <= jb.J[k]) ) ? 1 : 0;
                        }
                        const double det = std::fabs(J[0] * J[3] - J[1] * J[2]);
                        jFails += ( !(det >= jb.det[0] * (1. - detUlps)) || !(det <= jb.det[1] * (1. + detUlps)) ) ? 1 : 0;
                        for (int fi = 0; fi < 2; ++fi) {
                            OFX::OfxsFilterFelineFootprint fp;
                            if ( OFX::ofxsFilterFelineFootprint(felineFilters[fi], J[0], J[1], J[2], J[3], &fp) ) {
                                const double r = OFX::ofxsFilterRadius(felineFilters[fi]);
                                const double N = (std::min)( std::ceil( 4. * std::sqrt(fp.line.variance) ),
                                                             (double)OFX::OfxsFilterFelineGauss::kMaxN );
                                const double n = 2. * r + 2. * N + 1.;
                                felineFails += ( OFX::ofxsGPUTransformPixelTaps(pf[fi], OFX::eFilterDownscaleFeline, jb) <
                                                 2. * fp.line.n * n * n ) ? 1 : 0;
                            }
                        }
                    }
                }
            }
        }
        // Box's serial taps, which the limit of one pixel relies on
        const OfxsGPUTransformParams pb = paramsFor(OFX::eFilterBox, cs.H, cs.win, src, false, false, false);
        long boxFails = 0;
        for (int y = cs.win.y1; y < cs.win.y2; ++y) {
            double serialTaps = 0.;
            OFX::ofxsGPUTransformRowPixelTaps(pb, OFX::eFilterDownscaleSupersampling, cs.H, y, cs.win.x1, cs.win.x2, &serialTaps);
            for (int x = cs.win.x1; x < cs.win.x2; ++x) {
                boxFails += ( serialTaps < boxCornersTaps(cs.H, x, y, src.bounds) ) ? 1 : 0;
            }
        }
        check(boxFails == 0, std::string("bands, ") + cs.name + ": Box's serial taps cover the box of each pixel's corners");
        check(jFails == 0, std::string("bands, ") + cs.name + ": the rows' bounds of |J| and |det J| hold");
        check(felineFails == 0, std::string("bands, ") + cs.name + ": Feline's count covers its probes and Gaussians");
        for (int ki = 0; ki < 5; ++ki) {
            gKernel = kernels[ki];
            for (OFX::FilterEnum filter : filters) {
                const std::string what = std::string("bands, ") + cs.name + ", " + kKernelLabels[ki] + ", " + filterName(filter);
                OfxsGPUTransformParams p = paramsFor(filter, cs.H, cs.win, src, false, false, false);
                if (ki >= 2) {
                    OFX::ofxsGPUTransformDownscaleSet(p, cs.H, src.bounds, paths[ki]);
                }
                if (gKernel == eKernelRows) {
                    check(OFX::ofxsGPUTransformRowsTable( filter, gRowsTable.data() ), std::string("Rows' table of ") + filterName(filter));
                }
                double pixelMax = 0.;
                for (int y = cs.win.y1; y < cs.win.y2; ++y) {
                    pixelMax = (std::max)( pixelMax, OFX::ofxsGPUTransformRowPixelTaps(p, paths[ki], cs.H, y, cs.win.x1, cs.win.x2) );
                }
                const double width = (double)cs.win.x2 - cs.win.x1;
                std::vector<OfxRectI> bands;
                // one band where the budget allows; the cost cap just under one pixel's bound
                check(OFX::ofxsGPUTransformBands(p, paths[ki], cs.H, cs.win, HUGE_VAL, &bands, HUGE_VAL) && (bands.size() == 1) &&
                      (bands[0].x1 == cs.win.x1) && (bands[0].y1 == cs.win.y1) && (bands[0].x2 == cs.win.x2) && (bands[0].y2 == cs.win.y2),
                      what + ": one band without a limit");
                check(!OFX::ofxsGPUTransformBands(p, paths[ki], cs.H, cs.win, pixelMax * (1. - 1e-9), &bands, HUGE_VAL) && bands.empty(),
                      what + ": the cost cap");
                // bands of a few rows, and pieces of rows
#ifdef SX_RESAMPLE_DEVICE
                const bool renders = !( cs.wide && (gKernel == eKernelRows) && (filter == OFX::eFilterLanczos6) );
#else
                const bool renders = true;
#endif
                std::vector<float> one;
                if (renders) {
                    render(p, src, one);
                }
                for (double budget : { 3.5 * pixelMax * width, 7.5 * pixelMax }) {
                    const bool ok = OFX::ofxsGPUTransformBands(p, paths[ki], cs.H, cs.win, budget, &bands, HUGE_VAL);
                    bool order = ok && !bands.empty(), within = true;
                    std::vector<int> cover( (std::size_t)( width * (cs.win.y2 - cs.win.y1) ), 0 );
                    int ny = cs.win.y1, nx = cs.win.x1; // the next pixel, in launch order
                    for (const OfxRectI& bd : bands) {
                        // a band starts at the next pixel: whole rows from the row's start, or a piece of the next row
                        order = order && (bd.y1 == ny) && (bd.x1 == nx) && (bd.x2 > bd.x1) && (bd.y2 > bd.y1) &&
                                ( (bd.y2 == bd.y1 + 1) || ( (bd.x1 == cs.win.x1) && (bd.x2 == cs.win.x2) ) );
                        if (bd.x2 == cs.win.x2) {
                            ny = bd.y2;
                            nx = cs.win.x1;
                        } else {
                            nx = bd.x2;
                        }
                        double taps = 0.;
                        for (int y = bd.y1; y < bd.y2; ++y) {
                            taps += OFX::ofxsGPUTransformRowPixelTaps(p, paths[ki], cs.H, y, bd.x1, bd.x2) * (bd.x2 - bd.x1);
                            for (int x = bd.x1; x < bd.x2; ++x) {
                                ++cover[ (std::size_t)( (y - cs.win.y1) * width + (x - cs.win.x1) ) ];
                            }
                        }
                        within = within && (taps <= budget);
                        nPieces += (bd.x2 - bd.x1 < cs.win.x2 - cs.win.x1) ? 1 : 0;
                    }
                    order = order && (ny == cs.win.y2);
                    nBands += (long)bands.size();
                    check(order && std::all_of( cover.begin(), cover.end(), [](int c) { return c == 1; } ),
                          what + ": the bands cover the window once, in order");
                    check(within, what + ": each band within the budget");
                    if (!renders) {
                        continue;
                    }
                    std::vector<float> g;
                    bandedRender(p, bands, src, g);
                    // (the counts hint at which of the two is not complete, if the device stopped a launch)
                    check( (g.size() == one.size()) && !std::memcmp( g.data(), one.data(), g.size() * sizeof(float) ),
                           what + ": the banded render is the one launch's, bit for bit (values that are not 0: " +
                           std::to_string( nonZero(g) ) + " in " + std::to_string( bands.size() ) + " bands, " + std::to_string( nonZero(one) ) +
                           " in one launch)" );
                }
            }
        }
    }
    gKernel = eKernelNone;
    std::printf("bands: %ld bands, %ld of them pieces of rows\n", nBands, nPieces);
}

// The limit of one pixel's taps (kOfxsGPULaunchSerialTaps, doc/gpu-filters.md, Section 7.3) on 1920 x 1080 sources: a
// render with a pixel that reads more taps one after another than a short launch allows is the cost cap, whatever the
// launches' budget, which splits only the window; every other render has the bands of the budget alone
void
runPixelLimitChecks()
{
    const OfxRectI frame = { 0, 0, 1920, 1080 };
    // scaled down by x and y along two axes that are turned by degrees
    const auto scale = [](double x, double y, double degrees) {
        return rotation(degrees, 960., 540., 0., 0.) * OFX::Matrix3x3(x, 0., 0., 0., y, 0., 0., 0., 1.);
    };
    struct LimitCase
    {
        const char* name;
        OFX::Matrix3x3 H;
        bool lanczos6, box; // within the limit with Exact and Lanczos6; with Box, on every path that scales down
    };
    const LimitCase limitCases[] = {
        { "scale 1/4", scale(4., 4., 17.), true, true },
        { "scale 1/32", scale(32., 32., 30.), true, true },
        { "scale 1/64", scale(64., 64., 0.), false, true },
        { "scale 1/64 by 1/4", scale(64., 4., 0.), true, true },
        { "scale 1/400", scale(400., 400., 0.), false, false },
        // w = 0.02 + 0.005 y: the lowest row is scaled down by 44 along both axes, and its bound is wider along x, where
        // it is sheared
        { "a keystone near its horizon", OFX::Matrix3x3(1., 0., 0., 0., 1., 0., 0., 0.005, 0.02), false, false },
        { "a horizon", OFX::Matrix3x3(1., 0., 0., 0., 1., 0., 0.0002, 0.001, -0.3), false, false },
        // w is 4e-5 at the window's corner and 0.015 at the centre of its first pixel
        { "a horizon less than half a pixel outside", OFX::Matrix3x3(38.027781277484721, 18.310614885056626, -0.54475993376690879,
                                                                     20.757453004290333, 9.9963856282450845, -0.38553082770332864,
                                                                     0.0208, 0.01, 4.15e-5), false, false },
    };
    const OFX::FilterDownscaleEnum paths[] = { OFX::eFilterDownscaleNone, OFX::eFilterDownscaleSupersampling,
                                               OFX::eFilterDownscaleExact, OFX::eFilterDownscaleFeline };
    Plate src(frame);
    {
        // Box at the first pixel of the last case
        const OFX::Matrix3x3& H = limitCases[std::size(limitCases) - 1].H;
        const OfxsGPUTransformParams p = paramsFor(OFX::eFilterBox, H, frame, src, false, false, false);
        double serialTaps = 0.;
        OFX::ofxsGPUTransformRowPixelTaps(p, OFX::eFilterDownscaleSupersampling, H, 0, 0, 1, &serialTaps);
        const double reads = boxCornersTaps(H, 0, 0, frame);
        check( (reads > 1e6) && (serialTaps >= reads), "one pixel's taps, a horizon less than half a pixel outside: Box's serial taps, " +
               std::to_string(serialTaps) + ", at least the " + std::to_string(reads) + " taps of the box of the pixel's corners" );
        std::vector<OfxRectI> bands;
        check(!OFX::ofxsGPUTransformBands(p, OFX::eFilterDownscaleSupersampling, H, OfxRectI{ 0, 0, 1, 1 }, OFX::kOfxsGPULaunchTapBudget, &bands),
              "one pixel's taps, a horizon less than half a pixel outside: the cost cap of its first pixel, Box");
    }
    for (const LimitCase& cs : limitCases) {
        for (OFX::FilterDownscaleEnum path : paths) {
            for (int f = 0; f < 13; ++f) {
                for (bool clamp : { false, true }) {
                    const OFX::FilterEnum filter = (OFX::FilterEnum)f;
                    const OfxsGPUTransformParams p =
                        OFX::ofxsGPUTransformParamsOf(src.image.get(), src.desc(), src.desc(), cs.H, frame, filter, false, clamp,
                                                      false, path, OFX::FilterClampEnum::eFilterClampNegative, true);
                    std::vector<OfxRectI> bands, budgetBands;
                    const bool fits = OFX::ofxsGPUTransformBands(p, path, cs.H, frame, OFX::kOfxsGPULaunchTapBudget, &bands);
                    const bool budgetFits = OFX::ofxsGPUTransformBands(p, path, cs.H, frame, OFX::kOfxsGPULaunchTapBudget,
                                                                       &budgetBands, HUGE_VAL);
                    const bool expected = (path == OFX::eFilterDownscaleNone) ? true : (filter == OFX::eFilterBox) ? cs.box :
                                          !( (path == OFX::eFilterDownscaleExact) && (filter == OFX::eFilterLanczos6) ) || cs.lanczos6;
                    const std::string what = std::string("one pixel's taps, ") + cs.name + ", path " + std::to_string( (int)path ) +
                                             ", " + filterName(filter) + (clamp ? ", Clamp" : "");
                    check( fits == expected, what + (expected ? ": within the limit" : ": the cost cap") );
                    const bool same = (bands.size() == budgetBands.size()) &&
                                      std::equal( bands.begin(), bands.end(), budgetBands.begin(), [](const OfxRectI& a, const OfxRectI& b) {
                        return (a.x1 == b.x1) && (a.y1 == b.y1) && (a.x2 == b.x2) && (a.y2 == b.y2);
                    });
                    check( fits ? (budgetFits && same) : bands.empty(), what + ": the bands of the budget alone, or none" );
                }
            }
        }
    }
}

// --study: the precision of the kernels against the CPU on 1920 x 1080 plates (Section 7.2)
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
    std::printf("study | case | filter | past R12 | largest error / R12 | largest relative | past threshold"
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
            const OfxsGPUTransformParams p = paramsFor(filter, st.H, st.win, src, false, false, false);
            std::vector<float> g;
            double kernelMs = 0.;
#ifdef SX_RESAMPLE_DEVICE
            // the time per launch: the median of 5 renders of 10 launches each, after one to warm up
            deviceRun(gKernel, gRowsTable.data(), p, ds, dd, 1, &g);
            std::vector<double> t;
            for (int run = 0; run < 5; ++run) {
                t.push_back( deviceRun(gKernel, gRowsTable.data(), p, ds, dd, 10, nullptr) / 10. );
            }
            std::sort( t.begin(), t.end() );
            kernelMs = t[2];
#else
            const auto t1 = std::chrono::steady_clock::now();
            referenceRender(gKernel, gRowsTable.data(), p, src, g);
            kernelMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
#endif
            Stats s;
            compare(filter, st.H, st.win, src, false, g, cpu, s);
            std::printf("study | %s | %s | %.3g %% | %.3g | %.3g | %ld | %.1f | %.2f\n", st.name, filterName(filter),
                        100. * s.pastR12 / (double)s.samples, s.maxR12Ratio, s.maxRel, s.pastThreshold + s.classDiff,
                        cpuMs, kernelMs);
        }
    }
#ifdef SX_RESAMPLE_DEVICE
    // the launch budget (Section 7.3): each path's kernel time on a noisy 1920 x 1080 source rotated by 17 degrees and
    // scaled to 1/4 (None at scale 1), against its taps as ofxsGPUTransformBands counts them, and the time of one
    // budget's worth of those taps
    {
        Plate src(frame);
        fill(src, Content::eNoisy, 11u);
        DeviceImage ds(*gDev, src.bounds, src.data.data());
        const OFX::FilterDownscaleEnum paths[] = { OFX::eFilterDownscaleNone, OFX::eFilterDownscaleSupersampling,
                                                   OFX::eFilterDownscaleExact, OFX::eFilterDownscaleRows,
                                                   OFX::eFilterDownscaleFeline };
        std::printf("budget | path | filter | counted taps | kernel ms | ms per budget (%.3g taps)\n", OFX::kOfxsGPULaunchTapBudget);
        for (int ki = 0; ki < 5; ++ki) {
            const OFX::Matrix3x3 H = (ki == 0) ? rotation(17., 1.3, -2.1, 960., 540.) : rotation(17., 1.3, -2.1, 0., 0., 0.25);
            const OfxRectI win = (ki == 0) ? frame : OfxRectI{ 0, 0, 480, 270 };
            DeviceImage dd(*gDev, win, nullptr);
            gKernel = (Kernel)ki;
            for (OFX::FilterEnum filter : { OFX::eFilterCubic, OFX::eFilterLanczos6 }) {
                OfxsGPUTransformParams p = paramsFor(filter, H, win, src, false, false, false);
                if (ki >= 2) {
                    OFX::ofxsGPUTransformDownscaleSet(p, H, src.bounds, paths[ki]);
                }
                if (gKernel == eKernelRows) {
                    OFX::ofxsGPUTransformRowsTable( filter, gRowsTable.data() );
                }
                double taps = 0.;
                for (int y = win.y1; y < win.y2; ++y) {
                    taps += OFX::ofxsGPUTransformRowPixelTaps(p, paths[ki], H, y, win.x1, win.x2) * (win.x2 - win.x1);
                }
                deviceRun(gKernel, gRowsTable.data(), p, ds, dd, 1, nullptr);
                std::vector<double> t;
                for (int run = 0; run < 5; ++run) {
                    t.push_back( deviceRun(gKernel, gRowsTable.data(), p, ds, dd, 10, nullptr) / 10. );
                }
                std::sort( t.begin(), t.end() );
                std::printf("budget | %s | %s | %.3g | %.2f | %.2f\n", kKernelLabels[ki], filterName(filter), taps, t[2],
                            t[2] * OFX::kOfxsGPULaunchTapBudget / taps);
            }
        }
        gKernel = eKernelNone;
    }
#endif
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
    // no device, or one that the layer refuses: a skip, or a failure with SX_GPU_REQUIRE_DEVICE=1, as
    // functional_gpu_runtime's (the CI jobs that install PoCL set it)
    const auto noDevice = [](const std::string& why) {
        const char* require = std::getenv("SX_GPU_REQUIRE_DEVICE");
        if ( require && (std::string(require) == "1") ) {
            std::printf("FAIL: no GPU device, and SX_GPU_REQUIRE_DEVICE=1: %s\n", why.c_str());

            return 1;
        }
        std::printf("SKIPPED: %s\n", why.c_str());

        return 0;
    };
    std::string why;
    std::unique_ptr<SxGPU::Device> dev = SxGPU::openDevice(&why);
    if (!dev) {
        return noDevice(why);
    }
    OFX::ofxsGPULoad();
    gDev = dev.get();
    gArgs = SxGPU::renderArgs( *dev, dev->queue() );
    std::string deviceName;
    try {
        OFX::GPURender r = SxGPU::gpuRender(dev->api(), gArgs);
        deviceName = r.deviceName();
        std::printf( "device: %s\n", deviceName.c_str() );
    } catch (const OFX::GPUError& e) {
        OFX::ofxsGPUUnload();

        return noDevice( std::string("the layer refuses the device: ") + e.what() );
    }
#endif
    if (study) {
        runStudy();
    } else {
        const auto t0 = std::chrono::steady_clock::now();
        runChecks();
        const auto t1 = std::chrono::steady_clock::now();
        runBandChecks();
        runPixelLimitChecks();
        const auto t2 = std::chrono::steady_clock::now();
        std::printf("time | checks, %zu threads | %.1f s | bands | %.1f s\n", checkThreads(),
                    std::chrono::duration<double>(t1 - t0).count(), std::chrono::duration<double>(t2 - t1).count());
        printStats();
        std::printf("limit ties decided by the finite bound alone, more than 12 passes that may cancel: %ld\n", gLimitFallbacks.load());
    }
#ifdef SX_RESAMPLE_DEVICE
    if (!study) {
        writeReport(deviceName);
    }
    OFX::ofxsGPUUnload();
#endif

    return study ? 0 : SxCheck::summary("gpu resample");
}
