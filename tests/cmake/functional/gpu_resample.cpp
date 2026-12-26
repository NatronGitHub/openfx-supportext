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
// Supersampling (ofxsGPUTransformSuper, Box and Black Outside's edge included), Exact, Rows and Feline per pixel against
// Transform3x3's CPU render of them, on transforms that scale down, with each path's term and decision ties (Sections
// 3.3, 4.3 and 5), and Feline's constants against the CPU's.
// With --study, the precision study of the design (Section 7.2) on 1920x1080 plates instead, one line per case.
//
// Why: the kernel is the GPU's twin of the CPU's per-pixel interpolation, and the reference build runs the same
// source on every platform, without a GPU, so that its arithmetic is checked in CI.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "SxCheck.h"
#include "gpu_resample_cases.h"
#include "ofxsTransform3x3Processor.h"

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

// the kernel that render() runs: ofxsGPUTransformNone, ofxsGPUTransformSuper, ofxsGPUTransformExact,
// ofxsGPUTransformRows (with gRowsTable, the filter's table: ofxsGPUTransformRowsTable) or ofxsGPUTransformFeline
enum Kernel { eKernelNone = 0, eKernelSuper, eKernelExact, eKernelRows, eKernelFeline };
[[maybe_unused]] constexpr int kKernels = 5; // (the device report's)
Kernel gKernel = eKernelNone;
std::vector<float> gRowsTable( OFX::kOfxsGPURowsTableFloats, 0.f );
// a Box corner within this much (relative, at least 1 pixel's worth) of a source pixel edge may round to either side
// on the two sides: about 2^8 times the float-float positions' error of Section 3.1, which includes the device's
// contraction of their products
constexpr double kBoxCornerEta = 1.4210854715202004e-14; // 2^-46
long gSuperTies = 0; // the ties of Box that the Supersampling and Exact checks found: its corners, its float integral's overflow

// one launch of the reference build over p.win, into d, the output image of p.dstDesc
void
referenceLaunch(const OfxsGPUTransformParams& p,
                const Plate& src,
                std::uint8_t* d)
{
    const OfxRectI win = { p.win.x1, p.win.y1, p.win.x2, p.win.y2 };
    const std::uint8_t* s = reinterpret_cast<const std::uint8_t*>( src.data.data() );
    if (gKernel == eKernelSuper) {
        R::forEachPixel(win, [&](int ix, int iy) { R::ofxsGPUTransformSuper(&p, s, d, ix, iy); });
    } else if (gKernel == eKernelExact) {
        R::forEachPixel(win, [&](int ix, int iy) { R::ofxsGPUTransformExact(&p, s, d, ix, iy); });
    } else if (gKernel == eKernelRows) {
        const float* t = gRowsTable.data();
        R::forEachPixel(win, [&](int ix, int iy) { R::ofxsGPUTransformRows(&p, s, d, t, ix, iy); });
    } else if (gKernel == eKernelFeline) {
        R::forEachPixel(win, [&](int ix, int iy) { R::ofxsGPUTransformFeline(&p, s, d, ix, iy); });
    } else {
        R::forEachPixel(win, [&](int ix, int iy) { R::ofxsGPUTransformNone(&p, s, d, ix, iy); });
    }
}

void
referenceRender(const OfxsGPUTransformParams& p,
                const Plate& src,
                std::vector<float>& out)
{
    out.assign( (std::size_t)(p.win.x2 - p.win.x1) * (p.win.y2 - p.win.y1) * 4, -12345.f );
    referenceLaunch( p, src, reinterpret_cast<std::uint8_t*>( out.data() ) );
}

#ifdef SX_RESAMPLE_DEVICE
const char* const kKernelNames[kKernels] = { "ofxsGPUTransformNone", "ofxsGPUTransformSuper", "ofxsGPUTransformExact",
                                             "ofxsGPUTransformRows", "ofxsGPUTransformFeline" };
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
        if (gKernel == eKernelRows) {
            const OFX::GPUBuffer table = r.upload( gRowsTable.data(), gRowsTable.size() );
            for (int k = 0; k < K; ++k) {
                r.launch( OFX::GPUKernels::sxGPUResampleKernels, kKernelNames[gKernel], p, { s, OFX::ofxsGPUOutput(d), table }, win );
            }
        } else {
            for (int k = 0; k < K; ++k) {
                r.launch( OFX::GPUKernels::sxGPUResampleKernels, kKernelNames[gKernel], p, { s, OFX::ofxsGPUOutput(d) }, win );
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
        OFX::GPURender r(gDev->api(), gArgs);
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

// samples where the device and the reference build differ in class, per kernel (None, Supersampling, Exact, Rows,
// Feline) and content (smooth, noisy, mixed-sign, special), for the device report; only the special plate's overflows
// should differ
long gDeviceRefDiff[kKernels][4] = {};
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
            ++gDeviceRefDiff[gKernel][ (src.content >= 0) ? src.content : 0 ];
        } else if ( std::isfinite(out[i]) ) {
            const double r12 = (std::max)( 1e-5 * std::fabs( (double)ref[i] ), 1e-6 );
            gDeviceRefMax = (std::max)( gDeviceRefMax, std::fabs( (double)out[i] - (double)ref[i] ) / r12 );
        }
    }
}

// The device's part of the device report (doc/gpu-filters.md, Section 10): its class differences with the reference
// build, per kernel and content, the largest difference of the others, and the ties, written as JSON (to
// $SX_GPU_RESAMPLE_REPORT, or gpu_resample_device_report.json in the working directory), so that CI keeps it next to
// functional_gpu_runtime's report and a change in them shows up as a difference between two runs
void
writeReport(const std::string& device)
{
    static const char* const kernels[kKernels] = { "None", "Supersampling", "Exact", "Rows", "Feline" };
    long total = 0;
    std::string j = "{\n  \"device\": \"";
    for (char ch : device) {
        j += ( (ch == '"') || (ch == '\\') || ( (unsigned char)ch < 0x20 ) ) ? ' ' : ch;
    }
    j += "\",\n  \"classDifferencesWithReference\": {";
    for (int k = 0; k < kKernels; ++k) {
        j += std::string(k ? ", " : "") + "\"" + kernels[k] + "\": {";
        for (int c = 0; c < 4; ++c) {
            j += std::string(c ? ", " : "") + "\"" + contentName( (Content)c ) + "\": " + std::to_string(gDeviceRefDiff[k][c]);
            total += gDeviceRefDiff[k][c];
        }
        j += "}";
    }
    char m[64];
    std::snprintf(m, sizeof(m), "%.3g", gDeviceRefMax);
    j += "},\n  \"largestDifferenceWithReferenceR12\": " + std::string(m) + ",\n  \"supersamplingTies\": " +
         std::to_string(gSuperTies) + ",\n  \"failures\": " + std::to_string(SxCheck::gFailures) + "\n}\n";
    std::printf("device against the reference build: %ld samples of another class, largest difference %s R12\n", total, m);
    const char* env = std::getenv("SX_GPU_RESAMPLE_REPORT");
    const std::string path = (env && *env) ? env : "gpu_resample_device_report.json";
    FILE* out = std::fopen(path.c_str(), "w");
    if (out) {
        std::fputs(j.c_str(), out);
        std::fclose(out);
    }
    std::printf("device report: %s\n", path.c_str());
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
        referenceLaunch( q, src, reinterpret_cast<std::uint8_t*>( out.data() ) );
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

// K, the number of terms of the pixel's float sums: Supersampling's samples, or Box's pixels, from the CPU's derivatives
// with and without the edge's (the larger)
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

// Whether the limit coefficient of the infinite samples of channel c under the taps tx and ty (OfxsFilterLimit) is a
// decision tie (Section 3.3): within the weights' error of 0, where opposite infinities of weights that are equal in
// the reals cancel in one arithmetic and leave the sign of a rounding in the other. Column by column (outer = x) or row
// by row (Deringing's limits), each inner sum and then the outer one.
bool
exactLimitTie(const OFX::OfxsFilterPrefilterTaps& tx,
              const OFX::OfxsFilterPrefilterTaps& ty,
              const Plate& src,
              int c,
              bool columns)
{
    const double eps = std::ldexp(1., -18);
    const OFX::OfxsFilterPrefilterTaps& outer = columns ? tx : ty;
    const OFX::OfxsFilterPrefilterTaps& inner = columns ? ty : tx;
    double M = 0., absM = 0.;
    for (int a = 0; a < outer.n; ++a) {
        if (outer.index[a] < 0) {
            continue;
        }
        double m = 0., absm = 0.;
        for (int b = 0; b < inner.n; ++b) {
            if (inner.index[b] < 0) {
                continue;
            }
            const int i = columns ? a : b, j = columns ? b : a;
            const float v = src.data[(std::size_t)ty.index[j] * src.stride + (std::size_t)tx.index[i] * 4 + c];
            if ( std::isinf(v) ) {
                m += (v > 0.f) ? inner.k[b] : -inner.k[b];
                absm += std::fabs(inner.k[b]);
            }
        }
        if (absm == 0.) {
            continue;
        }
        if ( std::fabs(m) <= eps * absm ) {
            return true;
        }
        M += (m > 0.) ? outer.k[a] : -outer.k[a];
        absM += std::fabs(outer.k[a]);
    }

    return (absM > 0.) && ( std::fabs(M) <= eps * absM );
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

// Exact's term for channel c of the output pixel (x, y), from the CPU's taps with and without the edge's derivatives (the
// larger, tapsTerm); and whether the limit of its infinite samples is a decision tie (exactLimitTie), into *limitTie
double
exactTerm(OFX::FilterEnum filter,
          const OFX::Matrix3x3& H,
          int x,
          int y,
          const Plate& src,
          bool blackOutside,
          int c,
          bool* limitTie)
{
    double T = 0.;
    *limitTie = false;
    static OFX::OfxsFilterPrefilterTaps tx, ty;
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
        *limitTie = *limitTie || exactLimitTie(tx, ty, src, c, true) || exactLimitTie(tx, ty, src, c, false);
        T = (std::max)( T, tapsTerm(tx, ty, src, c) );
    }

    return T;
}

// The limits of OfxsFilterLimit, with the decision ties of the GPU's (Section 3.3): e bounds what the weights' rounding
// moves the coefficient m by (sum |k| (|m_x| + e_x) over its terms k x, relative), so that a sign of m, or an order of
// two limits by their m, within 2^-18 of e may be the other on the GPU. tie marks a limit computed from one: it
// propagates through the sums, and a comparison marks both operands. Feline's probes on it (ofxsFilterFelineProbes)
// give, per channel, whether its limit is a decision tie.
struct TieLimit
{
    double f = 0.;
    double m = 0.;
    double e = 0.;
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
        r.tie = x.tie;

        return r;
    }

    bool isNaN() const
    {
        return std::isnan(f) || std::isnan(m);
    }

    static bool near(double d,
                     double e)
    {
        return (e > 0.) && ( std::fabs(d) <= std::ldexp(e, -18) );
    }

    friend bool operator<(const TieLimit& x,
                          const TieLimit& y)
    {
        if ( x.isNaN() || y.isNaN() ) {
            return false;
        }
        if ( near(x.m - y.m, x.e + y.e) ) {
            x.tie = y.tie = true;
        }

        return (x.m < y.m) || ( (x.m == y.m) && (x.f < y.f) );
    }

    double value() const
    {
        if ( !isNaN() && near(m, e) ) {
            tie = true;
        }

        return isNaN() ? (f + m) : (m > 0.) ? HUGE_VAL : (m < 0.) ? -HUGE_VAL : f;
    }
};

// the hooks of ofxsFilter.h's sums on TieLimit (found by argument-dependent lookup)
TieLimit
ofxsFilterPassLimit(const TieLimit& v)
{
    TieLimit r( v.value() );
    r.tie = v.tie;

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
// derivatives (the larger), and whether their limits are decision ties, into limitTie: where it doesn't scale down,
// Exact's (exactTerm, the CPU's fallback); an aligned footprint without Clamp, the taps' term of its axes
// (ofxsFilterFelineAxisTaps, tapsTerm) and exactLimitTie; else the probes' terms (tapsTerm's on each probe's taps,
// ofxsFilterFelineProbeTaps, the clamped probes' included, since Clamp is 1-Lipschitz), weighted, plus 2^-20 of
// sum_p w_p |a_p| for the probes' weights, and the ties of the probes on TieLimit
template <OFX::FilterEnum filter>
void
felineTermsOf(const OFX::Matrix3x3& H,
              int x,
              int y,
              const Plate& src,
              const DownscaleOptions& o,
              double* T,
              bool* limitTie)
{
    for (int c = 0; c < 4; ++c) {
        T[c] = 0.;
        limitTie[c] = false;
    }
    if constexpr ( OFX::ofxsFilterIsKernel(filter) ) {
        const OfxRectI& b = src.bounds;
        const bool clampProbes = o.clamp && OFX::ofxsFilterUsesClamp(filter);
        static OFX::OfxsFilterPrefilterTaps tx, ty;
        static OFX::OfxsFilterFelineProbeTaps px, py;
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
                    limitTie[c] = limitTie[c] || exactLimitTie(tx, ty, src, c, true) || exactLimitTie(tx, ty, src, c, false);
                }
                continue;
            }
            if ( aligned || !OFX::ofxsFilterFelineFootprint(filter, J[0], J[1], J[2], J[3], &fp) ) {
                for (int c = 0; c < 4; ++c) {
                    bool tie = false;
                    T[c] = (std::max)( T[c], exactTerm(filter, H, x, y, src, o.blackOutside, c, &tie) );
                    limitTie[c] = limitTie[c] || tie;
                }
                continue;
            }
            OFX::OfxsFilterFelineGauss g;
            OFX::ofxsFilterFelineGaussCompute(fp.line.variance, &g);
            OFX::ofxsFilterFelineProbeTaps<filter>(fx, fp.ux, fp.line, g, &px);
            OFX::ofxsFilterFelineProbeTaps<filter>(fy, fp.uy, fp.line, g, &py);
            for (int c = 0; c < 4; ++c) {
                double Tc = 0., probes = 0.;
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
                }
                T[c] = (std::max)( T[c], Tc + std::ldexp(probes, -20) );
            }
            TieLimit acc[4];
            (void)OFX::ofxsFilterFelineProbes<float, 4, filter, TieLimit>(fx, fy, fp, g, src.image.get(), o.blackOutside, clampProbes, o.clampMode, acc);
            for (int c = 0; c < 4; ++c) {
                (void)acc[c].value();
                limitTie[c] = limitTie[c] || acc[c].tie;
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
            bool* limitTie)
{
    switch (filter) {
#define SX_CASE(f) case OFX::f: felineTermsOf<OFX::f>(H, x, y, src, o, T, limitTie); return;
    SX_CASE(eFilterImpulse) SX_CASE(eFilterBox) SX_CASE(eFilterBilinear) SX_CASE(eFilterCubic) SX_CASE(eFilterKeys)
    SX_CASE(eFilterSimon) SX_CASE(eFilterRifman) SX_CASE(eFilterMitchell) SX_CASE(eFilterParzen) SX_CASE(eFilterNotch)
    SX_CASE(eFilterLanczos4) SX_CASE(eFilterLanczos6) SX_CASE(eFilterSinc4)
#undef SX_CASE
    }
}

// Rows' term for channel c of the output pixel (x, y), as exactTerm's but from the CPU's taps of Rows
// (ofxsFilterInterpolate2DRows: along the row, then across it in each column, centred on the row's line; the derivatives
// kept everywhere): the weights' error, 2^-20 of sum_i |ka_i| sum_j |p_ij| plus 2^-20 of sum_i |r_i|, and the
// float-float sums', n 2^-44 of sum |ka kc p|; whether the limit of its infinite samples is a decision tie (as
// exactLimitTie: each column's, then the row's of the columns), into *limitTie; and whether the entries of a set of taps
// are a decision tie (Section 3.3), into *entryTie: a position within its error of half an entry from a tap's centre
// (an exact one where a transform maps a pixel centre onto a pixel edge), whose entries are those of either side
template <OFX::FilterEnum filter>
double
rowsTermOf(const OFX::Matrix3x3& H,
           int x,
           int y,
           const Plate& src,
           bool blackOutside,
           int c,
           bool* limitTie,
           bool* entryTie)
{
    *limitTie = false;
    *entryTie = false;
    const auto tie = [](double f, double w) {
        const int entries = OFX::ofxsFilterRowsEntries(w);
        const double t = entries * 0.5 - 0.5 - f * entries;

        return std::fabs( t - std::nearbyint(t) ) <= std::ldexp(1. + std::fabs(f) * entries, -30);
    };
    double fx, fy, J[4];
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
        static OFX::OfxsFilterRowsTaps<filter> ta, tc;
        *entryTie = tie(fa, wa);
        if ( !OFX::ofxsFilterRowsTaps<filter>(fa, wa, blackOutside, rows ? b.x1 : b.y1, rows ? b.x2 : b.y2, rows ? b.x1 : b.y1, rows ? b.x2 : b.y2, &ta) ) {
            return 0.;
        }
        const double eps = std::ldexp(1., -18);
        double M = 0., absM = 0., weights = 0., column = 0., sumWV = 0.;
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
            double r = 0., sumV = 0., m = 0., absm = 0.;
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
                }
                ++n;
            }
            weights += std::fabs(ta.k[i]) * sumV;
            column += std::fabs(r);
            if (absm > 0.) {
                *limitTie = *limitTie || ( std::fabs(m) <= eps * absm );
                M += (m > 0.) ? ta.k[i] : -ta.k[i];
                absM += std::fabs(ta.k[i]);
            }
        }
        *limitTie = *limitTie || ( (absM > 0.) && ( std::fabs(M) <= eps * absM ) );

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
         bool* limitTie,
         bool* entryTie)
{
    switch (filter) {
#define SX_CASE(f) case OFX::f: return rowsTermOf<OFX::f>(H, x, y, src, blackOutside, c, limitTie, entryTie);
    SX_CASE(eFilterImpulse) SX_CASE(eFilterBox) SX_CASE(eFilterBilinear) SX_CASE(eFilterCubic) SX_CASE(eFilterKeys)
    SX_CASE(eFilterSimon) SX_CASE(eFilterRifman) SX_CASE(eFilterMitchell) SX_CASE(eFilterParzen) SX_CASE(eFilterNotch)
    SX_CASE(eFilterLanczos4) SX_CASE(eFilterLanczos6) SX_CASE(eFilterSinc4)
#undef SX_CASE
    }
    *limitTie = false;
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
    long boxCornerTies = 0, boxOverflowTies = 0, boxCornerCandidates = 0, boxOverflowCandidates = 0, boxSuperDiffs = 0, superDiffBad = 0;
    // SX_GPU_RESAMPLE_DUMP: each tie of Box, for the diagnosis of a device's counts
    const bool dump = std::getenv("SX_GPU_RESAMPLE_DUMP") != nullptr;
    const auto dumpTie = [&](const char* kind, int x, int y, int c, float gv, float cv) {
        if (dump) {
            std::printf("box tie | %s | %d %d c %d | GPU %.9g | CPU %.9g\n", kind, x, y, c, gv, cv);
        }
    };
    gKernel = kernel;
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
    for (int ci = 0; ci < nCases; ++ci) {
        const DownscaleCase& cs = cases[ci];
        for (Content content : { Content::eNoisy, Content::eMixedSign, Content::eSpecial }) {
            Plate src(b);
            fill(src, content, 11u);
            for (OFX::FilterEnum filter : kFilters) {
                if (rowsPath) {
                    check(OFX::ofxsGPUTransformRowsTable( filter, gRowsTable.data() ), std::string("Rows' table of ") + filterName(filter));
                }
                for (int opts = 0; opts < 2 * nClamps; ++opts) {
                    const int mode = opts / 2; // 0 off, 1 the range clamp, 2 per pass, 3 clipNegative, 4 both
                    DownscaleOptions o;
                    o.exact = exact;
                    o.feline = feline;
                    o.rows = rowsPath;
                    o.blackOutside = (opts & 1) != 0;
                    o.clamp = (mode == 1) || (mode == 2) || (mode == 4);
                    o.clipNegative = (mode >= 3);
                    o.clampMode = (mode >= 2) ? OFX::FilterClampEnum::eFilterClampNegative : OFX::FilterClampEnum::eFilterClampSourceRange;
                    std::vector<float> cpu;
                    cpuDownscaleRender(filter, cs.H, cs.win, src, o, cpu);
                    for (int arith = 0; arith < 2; ++arith) {
                        OfxsGPUTransformParams p = paramsFor(filter, cs.H, cs.win, src, o.blackOutside, o.clamp, o.clipNegative, arith);
                        OFX::ofxsGPUTransformDownscaleSet(p, cs.H, src.bounds,
                                                          feline ? OFX::eFilterDownscaleFeline : exact ? OFX::eFilterDownscaleExact :
                                                          rowsPath ? OFX::eFilterDownscaleRows : OFX::eFilterDownscaleSupersampling,
                                                          o.clampMode);
                        std::vector<float> g;
                        render(p, src, g);
                        // Exact and Feline render Box as Supersampling, with its setup: the same functions, which the
                        // device's compiler may still contract differently in each kernel (Rows keeps J as its own
                        // filters do, so its Box differs from Supersampling's near the edges)
                        std::vector<float> gs;
                        if ( (filter == OFX::eFilterBox) && exact ) {
                            OfxsGPUTransformParams ps = p;
                            ps.downscale = OFXS_GPU_DOWNSCALE_SUPERSAMPLING;
                            // (a plain launch, outside the device report's counts)
                            const Kernel kk = gKernel;
                            gKernel = eKernelSuper;
#ifdef SX_RESAMPLE_DEVICE
                            DeviceImage si(*gDev, src.bounds, src.data.data());
                            DeviceImage di( *gDev, OfxRectI{ ps.win.x1, ps.win.y1, ps.win.x2, ps.win.y2 }, nullptr );
                            deviceRun(ps, si, di, 1, &gs);
#else
                            referenceRender(ps, src, gs);
#endif
                            gKernel = kk;
                        }
                        long fails = 0, caseTies = 0, caseLimitTies = 0, caseEntryTies = 0;
                        long cornerTies = 0, overflowTies = 0, cornerCandidates = 0, overflowCandidates = 0, superDiffs = 0;
                        std::string first;
                        for (int y = cs.win.y1; y < cs.win.y2; ++y) {
                            for (int x = cs.win.x1; x < cs.win.x2; ++x) {
                                const std::size_t k = ( (std::size_t)(y - cs.win.y1) * (cs.win.x2 - cs.win.x1) + (x - cs.win.x1) ) * 4;
                                // the candidates of Box's ties, from the geometry and the data: a pixel whose box
                                // corner lies within the positions' error of a source pixel edge (under a perspective;
                                // Section 5.2), a sample whose integral's terms reach FLT_MAX
                                bool cornerCandidate = false;
                                bool overflowCandidate[4] = { false, false, false, false };
                                if (filter == OFX::eFilterBox) {
                                    R::OfxsGPUFF gb[4];
                                    if ( !p.affine && R::ofxsGPUCornersBox(&p, x, y, gb) ) {
                                        for (int e = 0; e < 4; ++e) {
                                            const double v = (double)gb[e].hi + (double)gb[e].lo;
                                            cornerCandidate = cornerCandidate ||
                                                              ( std::fabs( v - std::nearbyint(v) ) <= kBoxCornerEta * (std::max)(std::fabs(v), 1.) );
                                        }
                                    }
                                    for (int c = 0; c < 4; ++c) {
                                        overflowCandidate[c] = (content == Content::eSpecial) &&
                                                               (boxAbsSum(cs.H, x, y, src, c) >= 0.99 * (double)FLT_MAX);
                                        overflowCandidates += overflowCandidate[c] ? 1 : 0;
                                        if ( !gs.empty() && std::memcmp(&gs[k + c], &g[k + c], sizeof(float)) ) {
                                            ++superDiffs;
                                            superDiffBad += (overflowCandidate[c] || cornerCandidate) ? 0 : 1;
                                        }
                                    }
                                    cornerCandidates += cornerCandidate ? 4 : 0;
                                }
                                const double K = (content == Content::eSpecial) ? 0. : superTerms(filter, cs.H, x, y, src);
                                bool pixelEntryTie = false;
                                double felineT[4] = { 0., 0., 0., 0. };
                                bool felineTie[4] = { false, false, false, false };
                                if (feline) {
                                    felineTerms(filter, cs.H, x, y, src, o, felineT, felineTie);
                                }
                                for (int c = 0; c < 4; ++c) {
                                    double fpMax = 0.;
                                    bool limitTie = false;
                                    // the centre sample's own term (the plain filter's), and the path's
                                    double T = 0.;
                                    bool exactTie = false, entryTie = false;
                                    const double TE = feline ? felineT[c] :
                                                      exact ? exactTerm(filter, cs.H, x, y, src, o.blackOutside, c, &exactTie) :
                                                      rowsPath ? rowsTerm(filter, cs.H, x, y, src, o.blackOutside, c, &exactTie, &entryTie) : 0.;
                                    exactTie = exactTie || felineTie[c];
                                    if (content != Content::eSpecial) {
                                        T = pathTerm(filter, cs.H, x, y, src, o.blackOutside, c, &fpMax, &limitTie) + TE;
                                        if ( (!exact && !rowsPath) || !OFX::ofxsFilterIsKernel(filter) ) {
                                            T += 2. * K * kU;
                                        }
                                    }
                                    const float gv = g[k + c], cv = cpu[k + c];
                                    bool bad;
                                    if ( classOf(gv) != classOf(cv) ) {
                                        const double fin = std::isfinite(gv) ? gv : cv;
                                        bad = !( std::isfinite(fin) && std::fabs(fin) >= 0.99 * (double)FLT_MAX ); // a class tie
                                        if (bad && exactTie) {
                                            // a decision tie of Exact's or Feline's limit: opposite infinities that
                                            // cancel on one side only
                                            bad = false;
                                            ++caseLimitTies;
                                        }
                                    } else {
                                        bad = std::isfinite(cv) && (content != Content::eSpecial) &&
                                              std::fabs( (double)gv - (double)cv ) > (std::max)( 1e-5 * std::fabs(cv), 1e-6 ) + T;
                                    }
                                    if ( bad && (filter == OFX::eFilterBox) && !p.affine ) {
                                        // a decision tie of Box's corners (Section 3.3): a corner within the
                                        // positions' error of a pixel edge, which the two sides round to either side;
                                        // the CPU's integral over the GPU's box must then give the GPU's value
                                        R::OfxsGPUFF gb[4];
                                        if ( R::ofxsGPUCornersBox(&p, x, y, gb) ) {
                                            const OfxRectD box = { (double)gb[0].hi + gb[0].lo, (double)gb[1].hi + gb[1].lo,
                                                                   (double)gb[2].hi + gb[2].lo, (double)gb[3].hi + gb[3].lo };
                                            float at[4];
                                            if ( OFX::ofxsFilterIntegrateBox<float, 4>(box, src.image.get(), o.blackOutside, at) &&
                                                 ( classOf(at[c]) == classOf(gv) ) &&
                                                 ( !std::isfinite(gv) || (content == Content::eSpecial) ||
                                                   std::fabs( (double)gv - (double)at[c] ) <= (std::max)( 1e-5 * std::fabs(at[c]), 1e-6 ) + T ) ) {
                                                bad = false;
                                                ++caseTies;
                                                ++cornerTies;
                                                dumpTie("corner", x, y, c, gv, cv);
                                            }
                                        }
                                    }
                                    if (bad && entryTie) {
                                        // a decision tie of Rows' entries: the CPU's Rows at the GPU's position and
                                        // derivatives must then give the GPU's value
                                        R::OfxsGPUFF gx, gy, GJ[4];
                                        int jcase = 0;
                                        float at[4] = { 0.f, 0.f, 0.f, 0.f };
                                        if ( R::ofxsGPUDownscaleSetup(&p, x, y, &gx, &gy, GJ, &jcase) ) {
                                            const auto d = [](const R::OfxsGPUFF& v) { return (double)v.hi + (double)v.lo; };
                                            (void)OFX::ofxsFilterDispatch<OFX::eFilterSetSinc>(filter, o.clamp, [&](auto f, auto cl) {
                                                OFX::ofxsFilterInterpolate2DRows<float, 4, decltype(f)::value, decltype(cl)::value>(
                                                    d(gx), d(gy), d(GJ[0]), d(GJ[1]), d(GJ[2]), d(GJ[3]), src.image.get(), o.blackOutside, at,
                                                    o.clampMode, o.clipNegative);
                                            });
                                        }
                                        const float a = (o.clipNegative && (at[c] < 0.f)) ? 0.f : at[c];
                                        if ( ( classOf(a) == classOf(gv) ) &&
                                             ( !std::isfinite(gv) || (content == Content::eSpecial) ||
                                               std::fabs( (double)gv - (double)a ) <= (std::max)( 1e-5 * std::fabs(a), 1e-6 ) + T ) ) {
                                            bad = false;
                                            pixelEntryTie = true;
                                        }
                                    }
                                    if ( bad && (filter == OFX::eFilterBox) && ( classOf(gv) != classOf(cv) ) &&
                                         ( std::isinf(gv) || std::isinf(cv) ) && !std::isnan(gv) && !std::isnan(cv) &&
                                         boxAbsSum(cs.H, x, y, src, c) >= 0.99 * (double)FLT_MAX ) {
                                        // an overflow tie of Box's float integral: its terms reach FLT_MAX, so a
                                        // partial sum may overflow on one side only (fused or separate multiply-adds)
                                        bad = false;
                                        ++caseTies;
                                        ++overflowTies;
                                        dumpTie("overflow", x, y, c, gv, cv);
                                    }
                                    if (bad) {
                                        if ( first.empty() ) {
                                            char m[160];
                                            std::snprintf(m, sizeof(m), " (first: (%d, %d) c %d: GPU %.9g, CPU %.9g, threshold %.3g)", x, y, c, gv, cv,
                                                          (std::max)( 1e-5 * std::fabs(cv), 1e-6 ) + T);
                                            first = m;
                                        }
                                        ++fails;
                                    }
                                }
                                caseEntryTies += pixelEntryTie ? 1 : 0;
                            }
                        }
                        const std::string what = std::string(path) + ", " + cs.name + ", " + contentName(content) + ", " + filterName(filter) +
                                                 (o.clamp ? ( (o.clampMode == OFX::FilterClampEnum::eFilterClampNegative) ? ", Deringing" : ", Clamp" ) : "") +
                                                 (o.clipNegative ? ", clip negative" : "") +
                                                 (o.blackOutside ? ", Black Outside" : "") + (arith ? ", float-float" : ", mixed");
                        check(fails == 0, what + ": the CPU's class, and its value within R12 and the path's term" + first);
                        check(cornerTies <= cornerCandidates, what + ": Box's corner ties, at most the samples of the pixels whose corner is"
                                                                     " within the positions' error of an edge");
                        check(overflowTies <= overflowCandidates, what + ": Box's overflow ties, at most the samples whose terms reach FLT_MAX");
                        boxCornerTies += cornerTies;
                        boxOverflowTies += overflowTies;
                        boxCornerCandidates += cornerCandidates;
                        boxOverflowCandidates += overflowCandidates;
                        boxSuperDiffs += superDiffs;
                        check(caseEntryTies <= 4, what + ": at most 4 pixels on ties of Rows' entries");
                        check(caseLimitTies <= 4, what + ": at most 4 ties of the limit of opposite infinities");
                        ties += caseTies;
                        limitTies += caseLimitTies;
                        entryTies += caseEntryTies;
                    }
                }
            }
        }
    }
    gKernel = eKernelNone;
    gSuperTies += ties;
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
    runDownscaleChecks(eKernelSuper);
    runDownscaleChecks(eKernelExact);
    runDownscaleChecks(eKernelRows);
    runDownscaleChecks(eKernelFeline);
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
    // Exact's eta (Section 5.3; its weights are the same in both arithmetics): lines 64 pixels apart, scaled down along x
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
                    OfxsGPUTransformParams p = paramsFor(filter, H, win, src, false, false, false, OFXS_GPU_ARITH_MIXED);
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
    for (int arith = 0; arith < 2; ++arith) {
        std::printf("%s: %ld samples past R12 alone (accepted by the path's term), largest error %.3g R12\n",
                    arith ? "float-float" : "mixed", pastR12[arith], maxRatio[arith]);
    }
}

// The bands and the cost cap (doc/gpu-filters.md, Section 7.3, ofxsGPUTransformBands): the rows' bounds of |J| and
// |det J| hold at every pixel in front of the camera, and a row reported behind it has no such pixel; Feline's count
// covers the CPU's probes and Gaussian taps at every pixel; the bands cover the window once, from the bottom row and each row from the left, and each reads at most the budget by its own rows' bounds;
// a budget under one pixel's bound is the cost cap; and a render launched over bands, each in its own group, gives
// the one launch's output bit for bit (the kernels' positions are from p's origin, whatever the band)
void
runBandChecks()
{
    const OfxRectI b = { 0, 0, 96, 80 };
    struct BandCase
    {
        const char* name;
        OfxRectI win;
        OFX::Matrix3x3 H;
    };
    const BandCase bandCases[] = {
        { "rotation 17 degrees, scale 1/5", OfxRectI{ -4, -4, 30, 26 }, rotation(17., 1.3, -2.1, 0., 0., 0.2) },
        { "perspective, scale 1/3", OfxRectI{ -4, -4, 36, 30 }, OFX::Matrix3x3(3., 0.2, 0., 0.1, 3., 0., 0.002, 0.003, 1.) },
        { "perspective", OfxRectI{ -6, -5, 50, 40 }, perspective(48., 40.) },
        // a horizon that crosses the rows: w = 0.3 + 0.01 x + 0.02 y
        { "horizon", OfxRectI{ -40, -30, 40, 30 }, OFX::Matrix3x3(1., 0., 0., 0., 1., 0., 0.01, 0.02, 0.3) },
    };
    const Kernel kernels[] = { eKernelNone, eKernelSuper, eKernelExact, eKernelRows, eKernelFeline };
    const OFX::FilterDownscaleEnum paths[] = { OFX::eFilterDownscaleNone, OFX::eFilterDownscaleSupersampling,
                                               OFX::eFilterDownscaleExact, OFX::eFilterDownscaleRows,
                                               OFX::eFilterDownscaleFeline };
    const char* const kKernelLabels[] = { "None", "Supersampling", "Exact", "Rows", "Feline" };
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
            OfxsGPUTransformParams p = paramsFor(filter, H, win, frame, false, false, false, OFXS_GPU_FILTER_ARITH);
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
            pf[fi] = paramsFor(felineFilters[fi], cs.H, cs.win, src, false, false, false, OFXS_GPU_FILTER_ARITH);
            OFX::ofxsGPUTransformDownscaleSet(pf[fi], cs.H, src.bounds, OFX::eFilterDownscaleFeline);
        }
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
                            jFails += ( !front || !( std::fabs(J[k]) <= jb.J[k] * (1. + 1e-12) ) ) ? 1 : 0;
                        }
                        const double det = std::fabs(J[0] * J[3] - J[1] * J[2]);
                        jFails += ( !( det >= jb.det[0] * (1. - 1e-9) ) || !( det <= jb.det[1] * (1. + 1e-9) ) ) ? 1 : 0;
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
        check(jFails == 0, std::string("bands, ") + cs.name + ": the rows' bounds of |J| and |det J| hold");
        check(felineFails == 0, std::string("bands, ") + cs.name + ": Feline's count covers its probes and Gaussians");
        for (int ki = 0; ki < 5; ++ki) {
            gKernel = kernels[ki];
            for (OFX::FilterEnum filter : filters) {
                const std::string what = std::string("bands, ") + cs.name + ", " + kKernelLabels[ki] + ", " + filterName(filter);
                OfxsGPUTransformParams p = paramsFor(filter, cs.H, cs.win, src, false, false, false, OFXS_GPU_FILTER_ARITH);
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
                check(OFX::ofxsGPUTransformBands(p, paths[ki], cs.H, cs.win, HUGE_VAL, &bands) && (bands.size() == 1) &&
                      (bands[0].x1 == cs.win.x1) && (bands[0].y1 == cs.win.y1) && (bands[0].x2 == cs.win.x2) && (bands[0].y2 == cs.win.y2),
                      what + ": one band without a limit");
                check(!OFX::ofxsGPUTransformBands(p, paths[ki], cs.H, cs.win, pixelMax * (1. - 1e-9), &bands) && bands.empty(),
                      what + ": the cost cap");
                // bands of a few rows, and pieces of rows
                std::vector<float> one;
                render(p, src, one);
                for (double budget : { 3.5 * pixelMax * width, 7.5 * pixelMax }) {
                    const bool ok = OFX::ofxsGPUTransformBands(p, paths[ki], cs.H, cs.win, budget, &bands);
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
                    std::vector<float> g;
                    bandedRender(p, bands, src, g);
                    check( (g.size() == one.size()) && !std::memcmp( g.data(), one.data(), g.size() * sizeof(float) ),
                           what + ": the banded render is the one launch's, bit for bit" );
                }
            }
        }
    }
    gKernel = eKernelNone;
    std::printf("bands: %ld bands, %ld of them pieces of rows\n", nBands, nPieces);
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
#ifdef SX_RESAMPLE_DEVICE
    // the launch budget (Section 7.3): each path's kernel time on a noisy 1920 x 1080 source rotated by 17 degrees and
    // scaled to 1/4 (None at scale 1), against its taps as ofxsGPUTransformBands counts them, and the time of one
    // budget's worth of those taps
    {
        Plate src(frame);
        fill(src, Content::eNoisy, 11u);
        DeviceImage ds(*gDev, src.bounds, src.data.data());
        const char* const labels[] = { "None", "Supersampling", "Exact", "Rows", "Feline" };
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
                OfxsGPUTransformParams p = paramsFor(filter, H, win, src, false, false, false, OFXS_GPU_FILTER_ARITH);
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
                deviceRun(p, ds, dd, 1, nullptr);
                std::vector<double> t;
                for (int run = 0; run < 5; ++run) {
                    t.push_back( deviceRun(p, ds, dd, 10, nullptr) / 10. );
                }
                std::sort( t.begin(), t.end() );
                std::printf("budget | %s | %s | %.3g | %.2f | %.2f\n", labels[ki], filterName(filter), taps, t[2],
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
    std::string deviceName;
    try {
        OFX::GPURender r(dev->api(), gArgs);
        deviceName = r.deviceName();
        std::printf( "device: %s\n", deviceName.c_str() );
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
        runBandChecks();
    }
#ifdef SX_RESAMPLE_DEVICE
    if (!study) {
        writeReport(deviceName);
    }
    OFX::ofxsGPUUnload();
#endif

    return study ? 0 : SxCheck::summary("gpu resample");
}
