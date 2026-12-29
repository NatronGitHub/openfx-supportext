// The cases of the GPU resampling tests (doc/gpu-filters.md, Sections 6 and 10), shared by functional_gpu_resample
// (the C++ reference build) and functional_gpu_resample_device (a device), and the plates and device images of
// functional_gpu_transform3x3: the source plates, the device's images, the CPU render of Downscale Filtering None
// (ofxsFilterTransformCentre and ofxsFilterInterpolate2D, the plug-ins' own functions), the threshold of Section 6 per
// output sample, and the statistics of a comparison.
//
// The threshold: R12, max(1e-5 |c|, 1e-6), plus T_path of the per-pixel interpolation, the two passes' float
// weights (2^-20 times the sum of the absolute values of a pass) and float sums (2 n u times the sum of the absolute
// products), the first pass's terms carried into the second by its weights; the class (NaN, +inf, -inf, finite)
// must be the CPU's, but for the class ties: where the CPU's result is within T_path of the float overflow threshold,
// and where the CPU's limit rule takes the sign of opposite infinities from weights equal up to their rounding.
#ifndef SX_TEST_GPU_RESAMPLE_CASES_H
#define SX_TEST_GPU_RESAMPLE_CASES_H

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "MockHost.h"

#include "ofxsFilter.h"
#include "ofxsGPUTransform.h"
#include "ofxsMatrix2D.h"

namespace SxResample {
constexpr double kU = 1. / 16777216.; // 2^-24

const OFX::FilterEnum kFilters[13] = {
    OFX::eFilterImpulse, OFX::eFilterBox, OFX::eFilterBilinear, OFX::eFilterCubic, OFX::eFilterKeys, OFX::eFilterSimon,
    OFX::eFilterRifman, OFX::eFilterMitchell, OFX::eFilterParzen, OFX::eFilterNotch, OFX::eFilterLanczos4,
    OFX::eFilterLanczos6, OFX::eFilterSinc4,
};

inline const char*
filterName(OFX::FilterEnum f)
{
    static const char* const names[13] = { "Impulse", "Box", "Bilinear", "Cubic", "Keys", "Simon", "Rifman",
                                            "Mitchell", "Parzen", "Notch", "Lanczos4", "Lanczos6", "Sinc4" };

    return names[(int)f];
}

// The checks' threads (both GPU resampling tests and functional_gpu_transform3x3): $SX_GPU_RESAMPLE_THREADS, or one per
// hardware thread
inline std::size_t
checkThreads()
{
    const char* env = std::getenv("SX_GPU_RESAMPLE_THREADS");
    const int n = env ? std::atoi(env) : 0;
    const unsigned hw = std::thread::hardware_concurrency();

    return (n > 0) ? (std::size_t)n : (hw > 0) ? (std::size_t)hw : 1;
}

// f(i) for each i in [0, n), on checkThreads() threads, this one included; the first exception is rethrown here
template <class F>
void
parallelFor(std::size_t n,
            const F& f)
{
    std::atomic<std::size_t> next(0);
    std::mutex m;
    std::exception_ptr error;
    const auto worker = [&]() {
        for (std::size_t i = next++; i < n; i = next++) {
            try {
                f(i);
            } catch (...) {
                const std::lock_guard<std::mutex> lock(m);
                error = error ? error : std::current_exception();
            }
        }
    };
    std::vector<std::thread> threads;
    for (std::size_t t = 1; t < (std::min)(checkThreads(), n); ++t) {
        threads.emplace_back(worker);
    }
    worker();
    for (std::thread& t : threads) {
        t.join();
    }
    if (error) {
        std::rethrow_exception(error);
    }
}

// An RGBA float plate of the fake host
struct Plate
{
    OfxRectI bounds;
    int stride; // in floats
    std::vector<float> data;
    int content = -1; // the Content that fill() wrote, -1 before
    SxMock::Props props;
    std::unique_ptr<OFX::Image> image;

    explicit Plate(const OfxRectI& b)
        : bounds(b)
        , stride( (b.x2 - b.x1) * 4 )
        , data( (std::size_t)stride * (std::size_t)(b.y2 - b.y1), 0.f )
    {
        SxMock::setImageProps(props, data.data(), b, b, kOfxImageComponentRGBA, kOfxBitDepthFloat,
                              kOfxImageUnPreMultiplied, "plate");
        image.reset( new OFX::Image( props.handle() ) );
    }

    float& at(int x, int y, int c) { return data[(std::size_t)(y - bounds.y1) * stride + (std::size_t)(x - bounds.x1) * 4 + c]; }
    float at(int x, int y, int c) const { return data[(std::size_t)(y - bounds.y1) * stride + (std::size_t)(x - bounds.x1) * 4 + c]; }
    // the tap of the CPU's edge mode: clamped to the bounds, or black outside with Black Outside
    float tap(std::int64_t x, std::int64_t y, int c, bool blackOutside) const
    {
        if (blackOutside) {
            return (x >= bounds.x1 && x < bounds.x2 && y >= bounds.y1 && y < bounds.y2) ? at( (int)x, (int)y, c ) : 0.f;
        }
        x = (std::max)( (std::int64_t)bounds.x1, (std::min)(x, (std::int64_t)bounds.x2 - 1) );
        y = (std::max)( (std::int64_t)bounds.y1, (std::min)(y, (std::int64_t)bounds.y2 - 1) );

        return at( (int)x, (int)y, c );
    }

    OfxsGPUImageDesc desc() const
    {
        OfxsGPUImageDesc d;
        d.x1 = bounds.x1;
        d.y1 = bounds.y1;
        d.x2 = bounds.x2;
        d.y2 = bounds.y2;
        d.rowStride = stride;
        d.nComponents = 4;
        d.depth = OFXS_GPU_DEPTH_FLOAT;
        d.present = 1;

        return d;
    }
};

inline std::uint32_t
hash(std::uint32_t a,
     std::uint32_t b,
     std::uint32_t c)
{
    std::uint32_t h = 2166136261u;
    for (std::uint32_t v : { a, b, c }) {
        h = (h ^ v) * 16777619u;
        h ^= h >> 15;
        h *= 2246822519u;
        h ^= h >> 13;
    }

    return h;
}

inline float
uniform(std::uint32_t h)
{
    return (float)( (h >> 8) * (1. / 16777216.) );
}

enum class Content
{
    eSmooth, // a smooth plate: gradients and slow waves in [0, 1]
    eNoisy, // uniform noise in [0, 1]
    eMixedSign, // uniform noise in [-1, 1]
    eSpecial, // noise with every special float: +-inf, NaN, near FLT_MAX, subnormals, zeros of both signs
    eSpecialSparse, // the same, 1 sample in 1024 special instead of 1 in 8: footprints of a downscale without hazards
};

inline const char*
contentName(Content c)
{
    return (c == Content::eSmooth) ? "smooth" : (c == Content::eNoisy) ? "noisy" : (c == Content::eMixedSign) ? "mixed-sign" :
           (c == Content::eSpecial) ? "special" : "sparse special";
}

inline void
fill(Plate& p,
     Content content,
     std::uint32_t seed)
{
    static const float special[] = { 0.f, -0.f, 1e-40f, 0.5f, 1.f, -1.f, 3e38f, FLT_MAX, -FLT_MAX, 2e38f, -3e38f,
                                     HUGE_VALF, -HUGE_VALF, NAN, 0.25f, 1e-38f };
    p.content = (int)content;
    for (int y = p.bounds.y1; y < p.bounds.y2; ++y) {
        for (int x = p.bounds.x1; x < p.bounds.x2; ++x) {
            for (int c = 0; c < 4; ++c) {
                const std::uint32_t h = hash( (std::uint32_t)x, (std::uint32_t)y, seed * 4u + (std::uint32_t)c );
                float v = 0.f;
                switch (content) {
                case Content::eSmooth:
                    v = (float)( 0.5 + 0.25 * std::sin(x * 0.013 + c) * std::cos(y * 0.021 - c) + 0.2 * (x - p.bounds.x1) / (p.bounds.x2 - p.bounds.x1) );
                    break;
                case Content::eNoisy:
                    v = uniform(h);
                    break;
                case Content::eMixedSign:
                    v = 2.f * uniform(h) - 1.f;
                    break;
                case Content::eSpecial:
                    v = ( (h & 7u) == 0 ) ? special[(h >> 3) % std::size(special)] : uniform(h);
                    break;
                case Content::eSpecialSparse:
                    v = ( (h & 1023u) == 0 ) ? special[(h >> 10) % std::size(special)] : uniform(h);
                    break;
                }
                p.at(x, y, c) = v;
            }
        }
    }
}

#ifdef SX_GPU_RUNTIME_DEVICE_H
// (with gpu_runtime_device.h, included first: the device programs)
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
#endif

// the CPU render of Downscale Filtering None: the source position of each pixel's centre, interpolated
template <OFX::FilterEnum filter, bool clamp>
void
cpuPixel(const OFX::Matrix3x3& H,
         int x,
         int y,
         const Plate& src,
         bool blackOutside,
         float* pix)
{
    double fx = 0., fy = 0.;
    OFX::Point3D t;
    if ( !OFX::ofxsFilterTransformCentre(H, x, y, &fx, &fy, &t) ) {
        std::fill(pix, pix + 4, 0.f);

        return;
    }
    OFX::ofxsFilterInterpolate2D<float, 4, filter, clamp>(fx, fy, src.image.get(), blackOutside, pix);
}

template <OFX::FilterEnum filter>
void
cpuRenderOf(const OFX::Matrix3x3& H,
            const OfxRectI& win,
            const Plate& src,
            bool blackOutside,
            bool deringing,
            bool clipNegative,
            std::vector<float>& out)
{
    out.assign( (std::size_t)(win.x2 - win.x1) * (win.y2 - win.y1) * 4, 0.f );
    for (int y = win.y1; y < win.y2; ++y) {
        for (int x = win.x1; x < win.x2; ++x) {
            float* pix = &out[( (std::size_t)(y - win.y1) * (win.x2 - win.x1) + (x - win.x1) ) * 4];
            if (deringing) {
                cpuPixel<filter, true>(H, x, y, src, blackOutside, pix);
            } else {
                cpuPixel<filter, false>(H, x, y, src, blackOutside, pix);
            }
            if (clipNegative) {
                for (int c = 0; c < 4; ++c) {
                    pix[c] = (pix[c] < 0.f) ? 0.f : pix[c];
                }
            }
        }
    }
}

inline void
cpuRender(OFX::FilterEnum filter,
          const OFX::Matrix3x3& H,
          const OfxRectI& win,
          const Plate& src,
          bool blackOutside,
          bool deringing,
          bool clipNegative,
          std::vector<float>& out)
{
    switch (filter) {
#define SX_CASE(f) case OFX::f: cpuRenderOf<OFX::f>(H, win, src, blackOutside, deringing, clipNegative, out); break;
    SX_CASE(eFilterImpulse) SX_CASE(eFilterBox) SX_CASE(eFilterBilinear) SX_CASE(eFilterCubic) SX_CASE(eFilterKeys)
    SX_CASE(eFilterSimon) SX_CASE(eFilterRifman) SX_CASE(eFilterMitchell) SX_CASE(eFilterParzen) SX_CASE(eFilterNotch)
    SX_CASE(eFilterLanczos4) SX_CASE(eFilterLanczos6) SX_CASE(eFilterSinc4)
#undef SX_CASE
    }
}

// The 1D weights of the CPU at d, and their number and first tap from c (Bilinear and Cubic: 1 - s and s)
inline int
cpuWeights(OFX::FilterEnum filter,
           double d,
           double* w,
           int* firstOffset)
{
    switch (filter) {
    case OFX::eFilterImpulse:
    case OFX::eFilterBox:
        w[0] = 1.;
        *firstOffset = 0;

        return 1;
    case OFX::eFilterBilinear:
        w[0] = 1. - d;
        w[1] = d;
        *firstOffset = 0;

        return 2;
    case OFX::eFilterCubic: {
        const double s = d * d * (3. - 2. * d);
        w[0] = 1. - s;
        w[1] = s;
        *firstOffset = 0;

        return 2;
    }
#define SX_BC(f) case OFX::f: { double ww[4]; OFX::ofxsFilterBCWeights<OFX::f>(d, ww); std::copy(ww, ww + 4, w); *firstOffset = -1; return 4; }
    SX_BC(eFilterKeys) SX_BC(eFilterSimon) SX_BC(eFilterRifman) SX_BC(eFilterMitchell) SX_BC(eFilterParzen) SX_BC(eFilterNotch)
#undef SX_BC
    case OFX::eFilterLanczos4:
        OFX::ofxsFilterSincWeights<OFX::eFilterLanczos4>(d, w);
        *firstOffset = -1;

        return 4;
    case OFX::eFilterLanczos6:
        OFX::ofxsFilterSincWeights<OFX::eFilterLanczos6>(d, w);
        *firstOffset = -2;

        return 6;
    case OFX::eFilterSinc4:
        OFX::ofxsFilterSincWeights<OFX::eFilterSinc4>(d, w);
        *firstOffset = -1;

        return 4;
    }

    return 0;
}

// T_path of one output sample (Section 6), from the CPU's position, weights and taps: two passes of n taps, float
// weights and float sums, the first pass's terms carried by the second's weights. Box and Impulse have none.
// whether a pass's limit (OfxsFilterLimit, where its sum of infinite samples is NaN) takes its sign from a coefficient
// of M that is 0 up to the weights' rounding: opposite infinities of equal weights, whose float and double weights
// round apart (a decision tie, doc/gpu-filters.md Section 3.3)
inline bool
passLimitTie(const double* w,
             const double* v,
             int n)
{
    double m = 0., mAbs = 0.;
    bool pos = false, neg = false;
    for (int i = 0; i < n; ++i) {
        if ( std::isinf(v[i]) ) {
            m += (v[i] > 0.) ? w[i] : -w[i];
            mAbs += std::fabs(w[i]);
            pos = pos || (v[i] > 0.);
            neg = neg || (v[i] < 0.);
        }
    }

    return pos && neg && (std::fabs(m) <= 1e-5 * mAbs);
}

inline double
pathTerm(OFX::FilterEnum filter,
         const OFX::Matrix3x3& H,
         int x,
         int y,
         const Plate& src,
         bool blackOutside,
         int c,
         double* footprintMax,
         bool* limitTie = nullptr)
{
    *footprintMax = 0.;
    double fx = 0., fy = 0.;
    OFX::Point3D t;
    if ( !OFX::ofxsFilterTransformCentre(H, x, y, &fx, &fy, &t) || (filter == OFX::eFilterImpulse) || (filter == OFX::eFilterBox) ) {
        return 0.;
    }
    const int cx = OFX::ofxsFloorToPixel(fx - 0.5);
    const int cy = OFX::ofxsFloorToPixel(fy - 0.5);
    // Bilinear, Cubic and the (B, C) filters: d from the tap clamped to the bounds without Black Outside
    const bool clampD = !blackOutside && (filter < OFX::eFilterLanczos4);
    const int ccx = clampD ? (std::max)( src.bounds.x1, (std::min)(cx, src.bounds.x2 - 1) ) : cx;
    const int ccy = clampD ? (std::max)( src.bounds.y1, (std::min)(cy, src.bounds.y2 - 1) ) : cy;
    const double dx = (std::max)( 0., (std::min)(fx - 0.5 - ccx, 1.) );
    const double dy = (std::max)( 0., (std::min)(fy - 0.5 - ccy, 1.) );
    double wx[6], wy[6];
    int ox = 0, oy = 0;
    const int n = cpuWeights(filter, dx, wx, &ox);
    cpuWeights(filter, dy, wy, &oy);
    double sumR = 0., sumWR = 0., carried = 0.;
    double rowValues[6];
    for (int j = 0; j < n; ++j) {
        double r = 0., sumV = 0., sumWV = 0.;
        double vs[6];
        for (int i = 0; i < n; ++i) {
            const double v = src.tap( (std::int64_t)cx + ox + i, (std::int64_t)cy + oy + j, c, blackOutside );
            vs[i] = v;
            *footprintMax = (std::max)( *footprintMax, std::fabs(v) );
            r += wx[i] * v;
            sumV += std::fabs(v);
            sumWV += std::fabs(wx[i] * v);
        }
        if ( limitTie && passLimitTie(wx, vs, n) ) {
            *limitTie = true;
        }
        rowValues[j] = std::isnan(r) ? 0. : r;
        if ( std::isnan(r) ) {
            // the row's limit: +-inf by the sign of its coefficient of M, which a tie leaves open
            double m = 0.;
            for (int i = 0; i < n; ++i) {
                m += std::isinf(vs[i]) ? ( (vs[i] > 0.) ? wx[i] : -wx[i] ) : 0.;
            }
            rowValues[j] = (m > 0.) ? HUGE_VAL : (m < 0.) ? -HUGE_VAL : 0.;
        }
        const double rowTerm = std::ldexp(sumV, -20) + 2. * n * kU * sumWV;
        sumR += std::fabs(r);
        sumWR += std::fabs(wy[j] * r);
        carried += std::fabs(wy[j]) * rowTerm;
    }

    if ( limitTie && passLimitTie(wy, rowValues, n) ) {
        *limitTie = true;
    }

    return std::ldexp(sumR, -20) + 2. * n * kU * sumWR + carried;
}

inline int
classOf(float v)
{
    return std::isnan(v) ? 3 : std::isinf(v) ? ( (v > 0.f) ? 1 : 2 ) : 0;
}

// The comparison of a GPU render g with the CPU's c over a window
struct Stats
{
    long samples = 0;
    long compared = 0; // finite samples of the CPU's class
    long pastR12 = 0; // finite samples past R12 alone
    long pastThreshold = 0; // past R12 + T_path (failures)
    long classDiff = 0; // a different class, not a class tie (failures)
    long classTies = 0;
    double maxR12Ratio = 0.; // the largest |g - c| / R12
    double maxRel = 0.; // the largest |g - c| / |c| where |c| > 1e-3
    double maxTermRatio = 0.; // the largest |g - c| / (R12 + T_path)
    std::string firstFailure;
};

inline void
compare(OFX::FilterEnum filter,
        const OFX::Matrix3x3& H,
        const OfxRectI& win,
        const Plate& src,
        bool blackOutside,
        const std::vector<float>& g,
        const std::vector<float>& cpu,
        Stats& s)
{
    for (int y = win.y1; y < win.y2; ++y) {
        for (int x = win.x1; x < win.x2; ++x) {
            const std::size_t k = ( (std::size_t)(y - win.y1) * (win.x2 - win.x1) + (x - win.x1) ) * 4;
            for (int c = 0; c < 4; ++c) {
                const float gv = g[k + c];
                const float cv = cpu[k + c];
                ++s.samples;
                double fpMax = 0.;
                bool limitTie = false;
                const double T = pathTerm(filter, H, x, y, src, blackOutside, c, &fpMax, &limitTie);
                if ( classOf(gv) != classOf(cv) ) {
                    // a class tie: the finite one within T_path of the overflow threshold
                    const double fin = std::isfinite(gv) ? gv : cv;
                    const bool tie = limitTie || ( std::isfinite(fin) && (std::fabs(fin) >= (double)FLT_MAX - T - std::ldexp(1., 104)) );
                    if (tie) {
                        ++s.classTies;
                    } else {
                        ++s.classDiff;
                        if ( s.firstFailure.empty() ) {
                            char b[200];
                            std::snprintf(b, sizeof(b), "(%d, %d) c %d: GPU %.9g, CPU %.9g (class)", x, y, c, gv, cv);
                            s.firstFailure = b;
                        }
                    }
                    continue;
                }
                if ( !std::isfinite(cv) ) {
                    continue;
                }
                const double err = std::fabs( (double)gv - (double)cv );
                const double r12 = (std::max)( 1e-5 * std::fabs(cv), 1e-6 );
                ++s.compared;
                s.maxR12Ratio = (std::max)(s.maxR12Ratio, err / r12);
                if (std::fabs(cv) > 1e-3) {
                    s.maxRel = (std::max)( s.maxRel, err / std::fabs(cv) );
                }
                s.maxTermRatio = (std::max)( s.maxTermRatio, err / (r12 + T) );
                if (err > r12) {
                    ++s.pastR12;
                }
                if (err > r12 + T) {
                    ++s.pastThreshold;
                    if ( s.firstFailure.empty() ) {
                        char b[200];
                        std::snprintf(b, sizeof(b), "(%d, %d) c %d: GPU %.9g, CPU %.9g, threshold %.3g", x, y, c, gv, cv, r12 + T);
                        s.firstFailure = b;
                    }
                }
            }
        }
    }
}

// the transforms of the cases, inverse (output to source, pixel coordinates)
inline OFX::Matrix3x3
rotation(double degrees,
         double tx,
         double ty,
         double cx,
         double cy,
         double scale = 1.)
{
    const double a = degrees * 3.14159265358979323846 / 180.;
    const double c = std::cos(a) / scale, s = std::sin(a) / scale;

    return OFX::Matrix3x3(c, -s, cx - c * cx + s * cy + tx, s, c, cy - s * cx - c * cy + ty, 0., 0., 1.);
}

inline OFX::Matrix3x3
perspective(double cx,
            double cy)
{
    // a mild keystone about (cx, cy): w = 1 + 1e-4 (y - cy)
    return OFX::Matrix3x3(1., 0.05, -0.05 * cy, 0.02, 1., -0.02 * cx, 0., 1e-4, 1. - 1e-4 * cy);
}

inline OfxsGPUTransformParams
paramsFor(OFX::FilterEnum filter,
          const OFX::Matrix3x3& H,
          const OfxRectI& win,
          const Plate& src,
          bool blackOutside,
          bool deringing,
          bool clipNegative)
{
    OfxsGPUTransformParams p;
    std::memset( &p, 0, sizeof(p) );
    p.win.x1 = win.x1;
    p.win.y1 = win.y1;
    p.win.x2 = win.x2;
    p.win.y2 = win.y2;
    p.srcDesc = src.desc();
    p.dstDesc.x1 = win.x1;
    p.dstDesc.y1 = win.y1;
    p.dstDesc.x2 = win.x2;
    p.dstDesc.y2 = win.y2;
    p.dstDesc.rowStride = (win.x2 - win.x1) * 4;
    p.dstDesc.nComponents = 4;
    p.dstDesc.depth = OFXS_GPU_DEPTH_FLOAT;
    p.dstDesc.present = 1;
    p.bounds.x1 = src.bounds.x1;
    p.bounds.y1 = src.bounds.y1;
    p.bounds.x2 = src.bounds.x2;
    p.bounds.y2 = src.bounds.y2;
    OFX::ofxsGPUTransformParamsSet(p, H, win, filter, blackOutside, deringing, clipNegative);

    return p;
}
} // namespace SxResample

#endif // SX_TEST_GPU_RESAMPLE_CASES_H
