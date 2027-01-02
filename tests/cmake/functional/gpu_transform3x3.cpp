// functional_gpu_transform3x3: Transform3x3's GPU render (gpu/ofxsGPUTransform3x3.h, ofxsTransform3x3GPU.cpp,
// doc/gpu-filters.md Section 8) against its CPU render (Transform3x3Processor), in the C++ reference build of the
// kernels, and with _device, on a device.
//
// What it checks, in the latest majors' Clamp mode (eFilterClampNegative: Clamp clips the negative outputs, Deringing
// clamps the passes):
// - the motion blur (ofxsGPUTransformMotionBlurNone and the other paths' kernels, Section 8.2), on a transform that
//   moves over the shutter (a rotation and a translation, and a perspective), at Motion Blur 1, 10 and 100, on low (in
//   [0, 1]) and high dynamic range plates and, at 1 and 10, on a plate with NaN, +-inf and +-1e20 (whose float square
//   overflows) and on a smooth bright plate (about 100, where the variance's target falls between N_min and N_max), for
//   the paths None (Bilinear and Cubic, whose samples the CPU takes without their limit, then replays with it where the
//   mean is NaN), Supersampling, Exact and Feline. The CPU side is an oracle, renderRowsMotionBlur's loop of one pixel
//   on the plug-in's own sample functions (transform3x3InterpolateRow), which keeps every sample; it must give the
//   processor's render bit for bit. Each case is a strict check and its twin (Section 8.2). The strict check: every GPU
//   value is within max(1e-5 |c|, 1e-6) of the CPU's, of the same class (NaN, +inf, -inf, finite), ties included; where
//   ties are measured (the bright plate at Motion Blur 1 and 10, Feline's classes on a build that fuses multiply-adds),
//   it is an expected failure over the group of cases, which fails the test if it passes. The twin: where the GPU's
//   float-float sums decided a check of the variance otherwise than the CPU's double, the GPU's value is the oracle's
//   output at another count, which the loop reaches with each check's target moved by a little; those outputs and their
//   largest move are counted against bounds per Motion Blur and plate, set just above the measurements, every other
//   output is within the tolerance, and a perturbed e^2 checks that the ties are recognised. The outputs whose samples
//   read a +-1e20 tap have an absolute floor of 2^-20 of it: the float sums of a sample are within 2^-18 of the CPU's
//   double, and the taps' cancellation leaves it (Section 6); the deviations measured stay 3 times below 2^-20. For
//   Feline on the special plate, the twin counts the outputs of another class, and those of their class past R12,
//   against bounds (0 where the CPU doesn't fuse multiply-adds): its probes' limit ties (Section 10) set the class and
//   value of a sample; the loop on the kernel's own samples (with _device, the device's) must give each output, of its
//   class and within R12, which bounds the outputs that the twin counts by the samples' own differences;
// - the batches (Section 7.3): the samples taken a few at a time across launches, on bands of the window that start
//   elsewhere than its corner, give the one launch's output bit for bit; ofxsGPUTransformMotionBlurBands' bands cover
//   the window once, of at least 2^16 pixels where the budget allows, at most 2^20 where a pixel takes several batches,
//   and its bounds per block of rows are at least each row's (the planning time is printed); on a window of a few
//   pixels, a pixel's batch stays within the taps of one pixel (kOfxsGPULaunchSerialTaps). With _device and --bands, the
//   longest launches of the plans are timed instead (Section 7.3's first table), in about 4 minutes; with --frames, whole
//   frames on the CPU and on the GPU (its second table), in one;
// - the copy of a pixel map (ofxsGPUTransformPixelMap): integer translations, a quarter turn and a flip, plain, with
//   Black Outside and with Clamp's clip, give the CPU's copy bit for bit, NaN and -0 included;
// - Feline on the whole-degree rotations at scale 1, which it doesn't scale down whatever their rounding
//   (checkFelineRotations);
// - the choice of None's kernel where the whole render gives None's output (renderedPath, checkRenderedPath): it is the
//   CPU's, and the output there is that of the path's own kernel within a few ulp, and the CPU's within R12, without and
//   with Black Outside; with motion blur too;
// - with _device, the entry point (transform3x3ProcessGPU): the motion blur, with the launches' budget and with one
//   that takes several batches on several bands, bit for bit against the launches; the copy bit for bit against the
//   CPU's; the renders without motion blur on each path bit for bit against a direct launch of the path's kernel, and
//   with Mix 0.6, a mask and an inverted mask, against that launch's output masked and mixed by the reference build's
//   ofxsGPUCopyMaskMix, within R12 and the mix's term (SxGPUCompare::closeMix); an 8-bit output refused with
//   kOfxStatGPURenderFailed, and a render past the limit of one pixel's taps; and each path's kernel on a 61 x 53
//   window, which PoCL's CPU device would run as one work-group if the layer let it choose, at once and in bands of 4
//   rows, bit for bit (a failed launch a failed check); and, before the device opens, Transform3x3GPUApis() has OpenCL,
//   Metal and CUDA where the build has them, CUDA exactly where the kernels' programs hold a CUDA binary
//   (functional_gpu_transform3x3_device_cuda, and not functional_gpu_transform3x3_device), and ofxsGPUDescribe()
//   declares exactly that set; and the programs (transform3x3Kernels): each of the per-pixel paths but None and each
//   motion blur's kernel alone in its program, the small kernels (None, the pixel map's copy, the mask and Mix's copy
//   and the other basic kernels) together, so that a render builds only what it launches (Section 7.4);
// - the OpenCL launches' local size (launchLocalSize), within the device's and the kernel's limits;
// - with _device, a GPU error is a failed check, never an abort; the one known refusal of a device, the virtual GPU of
//   GitHub's macOS runners refusing a motion blur kernel's Metal pipeline, is reported instead: the cases of that
//   path are left out, and one REFUSED line per refused path counts them, while the other paths' cases run
//   (knownRefusal, runMotionBlur).
//
// Why: the motion blur adapts its count of samples to their variance, which the GPU computes in float-float where the
// CPU has double, so a few pixels take another count; the test measures how many, and checks everything else exactly.
//
// Prints one line per failed check, the strict and twin counts per case, the expected failures (XFAIL), and exits with 0 if all passed.
#include <algorithm>
#include <array>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "SxCheck.h"
#include "gpu_compare.h"
#ifdef SX_TRANSFORM3X3_DEVICE
#include "ofxsGPU.h"
#include "gpu_runtime_device.h" // (before gpu_resample_cases.h: DeviceImage)
#include "ofxsTransform3x3GPU.h"
#include "ofxsTransform3x3.h" // Transform3x3GPUApis
#endif
#include "gpu_resample_cases.h"
#include "ofxsGPUOpenCLAPI.h" // launchLocalSize
#include "ofxsGPUTransform.h"
#include "ofxsTransform3x3Processor.h"

#include "ofxsGPUReference.h"
OFXS_GPU_REFERENCE_BEGIN
#include "ofxsGPUBasics.h"
#include "ofxsGPUTransform3x3.h"
#include "ofxsGPUTransformNone.h"
#include "ofxsGPUTransformSuper.h"
#include "ofxsGPUTransformExact.h"
#include "ofxsGPUTransformFeline.h"
#include "ofxsGPUTransformMotionBlurNone.h"
#include "ofxsGPUTransformMotionBlurSuper.h"
#include "ofxsGPUTransformMotionBlurExact.h"
#include "ofxsGPUTransformMotionBlurFeline.h"
#include "ofxsGPUTransformPixelMap.h"
OFXS_GPU_REFERENCE_END

namespace {
using SxCheck::check;
using namespace SxResample;
namespace R = OFX::GPUReference;

typedef OFX::Transform3x3Processor<float, 4, 1> Processor;
constexpr int kTransforms = 1000; // the plug-in's kTransform3x3MotionBlurCount
const OfxRectI kSrc = { 0, 0, 96, 72 };

#ifdef SX_TRANSFORM3X3_DEVICE
SxGPU::Device* gDev = nullptr;
SxGPU::Args gArgs;
std::string gDeviceName; // the layer's name for the device (GPURender::deviceName())
#endif

// A device whose compiler refuses a kernel that every other device builds: GitHub's macOS runners have a virtual GPU,
// "Apple Paravirtual device", whose Metal compiler refused the pipeline of the motion blur ("Compilation failed"), one
// kernel for every path before each path had its own (ofxsGPUTransformMotionBlurNone and the others), and builds the
// other kernels. The layer then fails the render with kOfxStatGPURenderFailed, and a host
// that follows the specification retries on the CPU. On that device, that refusal of a path's kernel is reported
// (REFUSED) and that path's motion blur cases are left out (runMotionBlur); any other error, and any refusal on
// another device, is a failed check. Which of the four kernels that device refuses is known only from its CI runs
const char* const kVirtualGPU = "Apple Paravirtual device";
const char* const kMotionBlurRefusal = "no Metal pipeline for ofxsGPUTransformMotionBlurFeline";

bool
knownRefusal(const std::string& device,
             const std::string& error)
{
    if (device != kVirtualGPU) {
        return false;
    }
    for (const char* path : { "None", "Super", "Exact", "Feline" }) {
        if ( error == std::string("no Metal pipeline for ofxsGPUTransformMotionBlur") + path ) {
            return true;
        }
    }

    return false;
}

// knownRefusal, without a device: only that refusal on that device
void
checkKnownRefusal()
{
    check(knownRefusal(kVirtualGPU, kMotionBlurRefusal), "knownRefusal: the virtual GPU's refusal of the motion blur");
    check(!knownRefusal("Apple M5 Pro", kMotionBlurRefusal), "knownRefusal: not on another device");
    check(knownRefusal(kVirtualGPU, "no Metal pipeline for ofxsGPUTransformMotionBlurNone"),
          "knownRefusal: the virtual GPU's refusal of another path's motion blur");
    check(!knownRefusal(kVirtualGPU, "no Metal pipeline for ofxsGPUTransformExact"),
          "knownRefusal: not for another kernel");
    check(!knownRefusal(kVirtualGPU, "the Metal library did not build on Apple Paravirtual device"),
          "knownRefusal: not for another error");
}

// An effect of the fake host for the processors (abort(), the threads)
class BareEffect
    : public OFX::ImageEffect
{
public:
    using OFX::ImageEffect::ImageEffect;

private:
    void render(const OFX::RenderArguments& /*args*/) OVERRIDE {}
};

std::unique_ptr<SxMock::Effect> gMock;
std::unique_ptr<BareEffect> gEffect;

// the plates: low dynamic range (noise and gradients in [0, 1]), high dynamic range (the noise's exponential, up to
// e^7, and one sample in 64 at 1e4), special (the low range's, one sample in 128 NaN, +-inf or +-1e20, whose float
// square overflows), and bright (100 (1 + a (u - 1/2)) for the noise u: smooth and bright, where the variance's target
// lies between N_min and N_max and the GPU's count may differ from the CPU's, Section 8.2's ties; at Motion Blur 10, the
// amplitude a from 1e-4 to 1e-2 across the left half of the plate, then 1e-2; at Motion Blur 1, where the ties come in
// a narrower band of amplitudes, a from 1.5e-4 to 6e-4 across the plate)
enum class PlateKind { eLDR, eHDR, eSpecial, eBright };
constexpr int kPlates = 4;

const char*
plateName(PlateKind k)
{
    return (k == PlateKind::eLDR) ? "LDR" : (k == PlateKind::eHDR) ? "HDR" : (k == PlateKind::eSpecial) ? "special" : "bright";
}

void
fillPlate(Plate& p,
          PlateKind kind,
          double mb = 10.)
{
    fill(p, Content::eSmooth, 7);
    Plate noise(p.bounds);
    fill(noise, Content::eNoisy, 11);
    static const float special[] = { NAN, HUGE_VALF, -HUGE_VALF, 1e20f, -1e20f };
    for (int y = p.bounds.y1; y < p.bounds.y2; ++y) {
        for (int x = p.bounds.x1; x < p.bounds.x2; ++x) {
            for (int c = 0; c < 4; ++c) {
                const float u = noise.at(x, y, c);
                const std::uint32_t h = hash( (std::uint32_t)x, (std::uint32_t)y, 977u + (std::uint32_t)c );
                float& v = p.at(x, y, c);
                v = 0.5f * (v + u);
                if (kind == PlateKind::eBright) {
                    const double f = (x - p.bounds.x1) / (double)(p.bounds.x2 - p.bounds.x1);
                    const double a = (mb < 5.) ? std::pow(10., -3.82 + 0.6 * f) : std::pow( 10., -4. + 2. * (std::min)(1., 2. * f) );
                    v = (float)( 100. * ( 1. + a * (u - 0.5) ) );
                } else if (kind == PlateKind::eHDR) {
                    v = ( (h & 63u) == 0 ) ? 1e4f : std::exp(9.f * v - 2.f);
                } else if ( (kind == PlateKind::eSpecial) && ( (h & 127u) == 0 ) ) {
                    v = special[(h >> 7) % std::size(special)];
                }
            }
        }
    }
}

// a case of the motion blur
struct Case
{
    OFX::FilterEnum filter;
    OFX::FilterDownscaleEnum path;
    bool blackOutside;
    bool clamp; // in the latest majors' mode, eFilterClampNegative: the negative outputs set to 0
    bool deringing;
    bool perspective;

    // the processor's Clamp of the range (Deringing), and its clip of the negative values
    bool clampsRange() const { return OFX::ofxsFilterClampsRange(clamp, deringing, kMode); }
    bool clips() const { return OFX::ofxsFilterClipsNegative(clamp, kMode); }

    static constexpr OFX::FilterClampEnum kMode = OFX::FilterClampEnum::eFilterClampNegative;
};

const Case kCases[] = {
    { OFX::eFilterBilinear, OFX::eFilterDownscaleNone, false, false, false, false },
    { OFX::eFilterCubic, OFX::eFilterDownscaleNone, true, true, true, true },
    { OFX::eFilterCubic, OFX::eFilterDownscaleSupersampling, true, false, true, false },
    { OFX::eFilterKeys, OFX::eFilterDownscaleExact, false, true, true, true },
    { OFX::eFilterCubic, OFX::eFilterDownscaleFeline, true, true, false, false },
};

const char*
pathName(OFX::FilterDownscaleEnum path)
{
    return (path == OFX::eFilterDownscaleNone) ? "None" : (path == OFX::eFilterDownscaleSupersampling) ? "Supersampling" :
           (path == OFX::eFilterDownscaleExact) ? "Exact" : "Feline";
}

// The inverse transforms of the shutter (output to source, pixel coordinates), at t = i / (kTransforms - 1): a rotation
// by 0.3 t about the source's centre, a scale of 2 (the paths other than None, which then scale the picture down),
// a translation by (7 t, 3 t), and with perspective a homogeneous row (6e-4 t, 3e-4, 1)
std::vector<OFX::Matrix3x3>
shutter(const Case& cs)
{
    std::vector<OFX::Matrix3x3> H(kTransforms);
    const double scale = (cs.path == OFX::eFilterDownscaleNone) ? 1. : 2.;
    const double cx = 0.5 * (kSrc.x2 - kSrc.x1), cy = 0.5 * (kSrc.y2 - kSrc.y1);
    for (int i = 0; i < kTransforms; ++i) {
        const double t = i / (double)(kTransforms - 1);
        const double a = 0.3 * t, c = std::cos(a) * scale, s = std::sin(a) * scale;
        // source = centre + scale R(a) (output - centre / scale) + (7 t, 3 t)
        const double ox = cx / scale, oy = cy / scale;
        H[i] = OFX::Matrix3x3(c, -s, cx - c * ox + s * oy + 7. * t,
                              s, c, cy - s * ox - c * oy + 3. * t,
                              cs.perspective ? 6e-4 * t : 0., cs.perspective ? 3e-4 : 0., 1.);
        if (cs.perspective) {
            // the homogeneous row scales the output; keep the window's centre where it was
            const double w = 1. + H[i](2, 0) * ox + H[i](2, 1) * oy;
            for (int k = 0; k < 6; ++k) {
                H[i].m[k] *= w;
            }
        }
    }

    return H;
}

// The CPU's sample function of the filter: without the limit where sample (Bilinear and Cubic's _sampleRow), else
// transform3x3InterpolateRow
typedef void (*InterpolateRow)(const OFX::Transform3x3Sampling&, const OFX::Matrix3x3&, int, int, int, float*);

InterpolateRow
rowOf(OFX::FilterEnum filter,
      bool sample)
{
    InterpolateRow r = nullptr;
    const bool known = OFX::ofxsFilterDispatch<OFX::eFilterSetSinc>(filter, false, [&](auto f, auto /*c*/) {
        constexpr OFX::FilterEnum F = decltype(f)::value;
        if constexpr ( (F == OFX::eFilterBilinear) || (F == OFX::eFilterCubic) ) {
            r = sample ? &OFX::transform3x3InterpolateRow<float, 4, F, true> : &OFX::transform3x3InterpolateRow<float, 4, F>;
        } else {
            r = &OFX::transform3x3InterpolateRow<float, 4, F>;
        }
    });
    check(known, "the filter is dispatched");

    return r;
}

// the processor of a case, as Transform3x3Plugin::renderInternalForBitDepth makes it (Clamp's range, no Deringing)
std::unique_ptr<Processor>
processorOf(const Case& cs,
            bool masked)
{
    Processor::TwoPassRows twoPass = OFX::transform3x3TwoPassRowsOf<float, 4, OFX::eFilterImpulse>();
    const bool known = OFX::ofxsFilterDispatch<OFX::eFilterSetSinc>(cs.filter, false, [&](auto f, auto /*c*/) {
        twoPass = OFX::transform3x3TwoPassRowsOf<float, 4, decltype(f)::value>();
    });
    check(known, "the filter is dispatched");
    InterpolateRow sample = rowOf(cs.filter, true);
    InterpolateRow interpolate = rowOf(cs.filter, false);
    std::unique_ptr<Processor> p( new Processor(*gEffect, cs.filter, interpolate, twoPass, masked,
                                                cs.clampsRange(),
                                                (sample != interpolate) ? sample : nullptr) );
    p->setFilterClamp( Case::kMode, cs.clips() );
    p->setDownscale(cs.path);

    return p;
}

// the processor's render of win into out (an image of win), with Motion Blur mb over the transforms H, Mix mix
void
cpuRender(Processor& p,
          const std::vector<OFX::Matrix3x3>& H,
          double mb,
          bool blackOutside,
          double mix,
          const OFX::Image* src,
          OFX::Image* dst,
          const OfxRectI& win)
{
    p.setSrcImg(src);
    p.setDstImg(dst);
    p.setRenderWindow( win, OfxPointD{ 1., 1. } );
    p.setValues(H.data(), nullptr, H.size(), blackOutside, mb, mix);
    p.process();
}

// One pixel of renderRowsMotionBlur, as its loop computes it: every sample of the shutter's sequence, plain and with
// its limits, their running sums, and the count that the checks of the variance reach
struct Oracle
{
    int samples = 0; // the samples kept, max(N_max, N_min)
    int minIt = 0;
    int maxIt = 0;
    double maxErr2 = 0.;
    int count = 0; // the CPU's count
    std::vector<float> v; // the samples (4 per sample), plain
    std::vector<float> l; // with their limits (the replay)
    std::vector<double> acc, acc2; // the running sums of the plain samples and of their float squares, after each
    bool clip = false; // the output's negative values set to 0 (row(), with Clamp)

    // the running sums of the samples v, then the count
    void resum()
    {
        acc.resize( (std::size_t)samples * 4 );
        acc2.resize( (std::size_t)samples * 4 );
        double accPix[4] = { 0., 0., 0., 0. }, accPix2[4] = { 0., 0., 0., 0. };
        for (int k = 0; k < samples; ++k) {
            for (int c = 0; c < 4; ++c) {
                const float p = v[(std::size_t)k * 4 + c];
                accPix[c] += p;
                accPix2[c] += p * p;
                acc[(std::size_t)k * 4 + c] = accPix[c];
                acc2[(std::size_t)k * 4 + c] = accPix2[c];
            }
        }
        count = countOf();
    }

    // the output of a channel from the sums of its first n samples, plain and of their limits: the plain mean, its
    // limits' where it is NaN, then the clip
    float output(double sum,
                 const OFX::OfxsFilterLimit& lim,
                 int n) const
    {
        const double mean = sum / n;
        const float out = (float)( std::isnan(mean) ? ( lim / (double)n ).value() : mean );

        return (clip && (out < 0.f)) ? 0.f : out;
    }

    // the output of channel c at count n
    float outputAt(int c,
                   int n) const
    {
        OFX::OfxsFilterLimit lim;
        for (int k = 0; k < n; ++k) {
            lim += OFX::OfxsFilterLimit(l[(std::size_t)k * 4 + c]);
        }

        return output(acc[(std::size_t)(n - 1) * 4 + c], lim, n);
    }

    // The count that renderRowsMotionBlur's checks reach, after each run of samples
    int countOf() const
    {
        int sample = 0, maxsamples = minIt;
        while (sample < maxsamples) {
            sample = maxsamples;
            for (int c = 0; (c < 4) && (sample > 1) && (maxsamples < maxIt); ++c) {
                const std::size_t i = (std::size_t)(sample - 1) * 4 + c;
                const double mean = acc[i] / sample;
                const double n = ( (acc2[i] - mean * mean * sample) / (sample - 1) ) / maxErr2;
                if ( n >= (double)maxIt ) {
                    maxsamples = maxIt;
                } else if ( n > (double)maxsamples ) {
                    maxsamples = (int)n;
                }
            }
        }

        return sample;
    }

    // Whether the GPU's outputs g of the pixel are a tie (Section 8.2): the oracle's outputs, within the bound (floors
    // per channel), at another count m that the loop reaches when the targets var / e^2 of its checks move by at most
    // maxMove each; *d the smallest such move. A check at count k sets the next count from its targets n_c: N_max if
    // one reaches N_max, else the largest floor(n_c) above k, else it stops at k; so the move that a step needs is
    // known in closed form, and the smallest largest move to each count follows check by check (NaN targets, which
    // decide nothing, stay NaN).
    bool tie(const float* g,
             const double* floors,
             double maxMove,
             double* d) const
    {
        const int top = (std::min)(maxIt, samples);
        // reach[k]: the smallest largest move with which a check happens at count k; stop[k]: with which the loop ends
        // at k
        std::vector<double> reach( (std::size_t)top + 1, HUGE_VAL ), stop( (std::size_t)top + 1, HUGE_VAL );
        reach[(std::size_t)minIt] = 0.;
        for (int k = minIt; k < top; ++k) {
            const double r = reach[(std::size_t)k];
            if ( !(r <= maxMove) ) {
                continue;
            }
            double n[4];
            for (int c = 0; c < 4; ++c) {
                const std::size_t i = (std::size_t)(k - 1) * 4 + c;
                const double mean = acc[i] / k;
                n[c] = ( (acc2[i] - mean * mean * k) / (k - 1) ) / maxErr2;
            }
            // the move that brings every target below s + 1, and the one that brings one into [s, s + 1)
            const auto below = [&](double s) {
                double m = 0.;
                for (double nc : n) {
                    if (nc >= s) {
                        m = (std::max)(m, nc - s);
                    }
                }

                return m;
            };
            const auto into = [&](int s) {
                double m = HUGE_VAL;
                for (double nc : n) {
                    if ( std::isnan(nc) ) {
                        continue;
                    }
                    m = (std::min)( m, (nc < s) ? s - nc : (nc >= s + 1) ? nc - (s + 1) : 0. );
                }

                return m;
            };
            stop[(std::size_t)k] = (std::max)( r, below(k + 1) );
            for (int s = k + 1; s < top; ++s) {
                const double m = (std::max)( r, (std::max)( below(s + 1), into(s) ) );
                reach[(std::size_t)s] = (std::min)(reach[(std::size_t)s], m);
            }
            double up = HUGE_VAL; // one target to N_max
            for (double nc : n) {
                if ( !std::isnan(nc) ) {
                    up = (std::min)( up, (std::max)(0., top - nc) );
                }
            }
            reach[(std::size_t)top] = (std::min)( reach[(std::size_t)top], (std::max)(r, up) );
        }
        stop[(std::size_t)top] = reach[(std::size_t)top];
        double best = HUGE_VAL;
        for (int m = minIt; m <= top; ++m) {
            if ( (m == count) || !(stop[(std::size_t)m] <= maxMove) || !(stop[(std::size_t)m] < best) ) {
                continue;
            }
            bool all = true;
            for (int c = 0; all && (c < 4); ++c) {
                all = SxGPUCompare::closeFloat(g[c], outputAt(c, m), 1e-5, floors[c]);
            }
            if (all) {
                best = stop[(std::size_t)m];
            }
        }
        if ( !(best < HUGE_VAL) ) {
            return false;
        }
        *d = best;

        return true;
    }

    // whether a finite sample of channel c is beyond 1e6: its footprint holds a +-1e20 tap of the special plate
    bool huge(int c) const
    {
        for (int k = 0; k < samples; ++k) {
            for (float s : { v[(std::size_t)k * 4 + c], l[(std::size_t)k * 4 + c] }) {
                if ( std::isfinite(s) && (std::fabs(s) > 1e6f) ) {
                    return true;
                }
            }
        }

        return false;
    }
};

struct Sampler
{
    OFX::Transform3x3Sampling s;
    std::vector<OFX::Transform3x3EdgeCut> edgeCuts;
    InterpolateRow sample;
    InterpolateRow interpolate;
    const std::vector<OFX::Matrix3x3>* H;
};

Sampler
samplerOf(const Case& cs,
          const std::vector<OFX::Matrix3x3>& H,
          const Plate& src)
{
    Sampler sp{ { src.image.get(), src.bounds, cs.blackOutside,
                  (cs.path == OFX::eFilterDownscaleExact) || (cs.path == OFX::eFilterDownscaleFeline),
                  cs.clampsRange(), cs.path == OFX::eFilterDownscaleFeline }, {},
                rowOf(cs.filter, true), rowOf(cs.filter, false), &H };
    sp.s.none = (cs.path == OFX::eFilterDownscaleNone);
    sp.s.clampMode = Case::kMode;
    sp.s.clipNegative = cs.clips();
    if (cs.blackOutside) {
        for (const OFX::Matrix3x3& h : H) {
            sp.edgeCuts.push_back( OFX::transform3x3EdgeCutOf(sp.s, h, cs.filter) );
        }
    }

    return sp;
}

Oracle
oracle(const Sampler& sp,
       double mb,
       int x,
       int y)
{
    Oracle o;
    const int maxIt = (int)(mb * 40);
    o.minIt = (std::max)(13, maxIt / 3);
    o.samples = (std::max)(maxIt, o.minIt);
    o.v.resize( (std::size_t)o.samples * 4 );
    o.l.resize( (std::size_t)o.samples * 4 );
    const unsigned int seed0 = R::ofxsGPUMotionBlurHash( R::ofxsGPUMotionBlurHash( x + (unsigned int)(0x10000 * mb) ) + y );
    const std::size_t N = sp.H->size();
    for (int k = 0; k < o.samples; ++k) {
        const unsigned int seed = seed0 + (unsigned int)k;
        const int t = (k < o.minIt) ? (int)( ( k + OFX::ofxsTransform3x3VanDerCorput2(seed) ) * N / (double)o.minIt ) :
                      (int)(OFX::ofxsTransform3x3VanDerCorput2(seed) * N);
        OFX::Transform3x3Sampling s = sp.s;
        s.edgeCut = sp.edgeCuts.empty() ? nullptr : &sp.edgeCuts[(std::size_t)t];
        sp.sample(s, (*sp.H)[(std::size_t)t], y, x, x + 1, &o.v[(std::size_t)k * 4]);
        sp.interpolate(s, (*sp.H)[(std::size_t)t], y, x, x + 1, &o.l[(std::size_t)k * 4]);
    }
    // the running sums, then the count: renderRowsMotionBlur's checks, after each run of samples
    o.maxIt = maxIt;
    o.maxErr2 = (mb / 1000.) * (mb / 1000.);
    o.resum();
    o.clip = sp.s.clipNegative;

    return o;
}

// The motion blur's launches over win: batch samples per launch, on bands, into out (4 floats per pixel of win), in
// the reference build or on the device
void
launchMotionBlur(OfxsGPUMotionBlurParams mb,
                 const std::vector<OfxsGPUTransformMatrix>& table,
                 const std::vector<OfxRectI>& bands,
                 int samples,
                 const Plate& src,
                 const OfxRectI& win,
                 std::vector<float>& out)
{
#ifdef SX_TRANSFORM3X3_DEVICE
    DeviceImage si(*gDev, src.bounds, src.data.data());
    DeviceImage di(*gDev, win, nullptr);
    OFX::GPUImage s( si.image.get() ), d( di.image.get() );
    mb.t.srcDesc = s.desc();
    mb.t.dstDesc = d.desc();
    {
        OFX::GPURender r = SxGPU::gpuRender(gDev->api(), gArgs);
        const OFX::GPUBuffer matrices = r.upload( table.data(), table.size() );
        OFX::transform3x3MotionBlurLaunches(r, mb, s, d, matrices, bands, samples);
    }
    out.resize(di.bytes / sizeof(float));
    gDev->read( di.buffer, di.bytes, out.data() );
#else
    const int launches = (samples + mb.batch - 1) / mb.batch;
    int width = 1, height = 1;
    for (const OfxRectI& b : bands) {
        width = (std::max)(width, b.x2 - b.x1);
        height = (std::max)(height, b.y2 - b.y1);
    }
    Plate dst(win);
    mb.t.srcDesc = src.desc();
    mb.t.dstDesc = dst.desc();
    std::vector<float> st( (std::size_t)width * height * 4 * OFXS_GPU_MB_PLANES, -12345.f );
    mb.stateStride = width;
    mb.statePlane = width * height * 4;
    const std::uint8_t* s = reinterpret_cast<const std::uint8_t*>( src.data.data() );
    std::uint8_t* d = reinterpret_cast<std::uint8_t*>( dst.data.data() );
    // the kernel of the samples' path, as transform3x3MotionBlurLaunches picks it
    const auto kernel = (mb.path == OFXS_GPU_DOWNSCALE_EXACT) ? &R::ofxsGPUTransformMotionBlurExact :
                        (mb.path == OFXS_GPU_DOWNSCALE_FELINE) ? &R::ofxsGPUTransformMotionBlurFeline :
                        (mb.path == OFXS_GPU_DOWNSCALE_SUPERSAMPLING) ? &R::ofxsGPUTransformMotionBlurSuper :
                        &R::ofxsGPUTransformMotionBlurNone;
    for (const OfxRectI& b : bands) {
        mb.win = OfxsGPUWindow{ b.x1, b.y1, b.x2, b.y2 };
        mb.stateX = b.x1;
        mb.stateY = b.y1;
        for (int l = 0; l < launches; ++l) {
            mb.first = (l == 0);
            mb.last = (l == launches - 1);
            R::forEachPixel(b, [&](int ix, int iy) { kernel(&mb, s, d, table.data(), st.data(), ix, iy); });
        }
    }
    out = dst.data;
#endif
}

// the ties' bounds (Section 8.2), for Motion Blur 1, 10, 100 and each plate, just above the largest measured on the
// reference builds (Apple clang arm64, GCC x86-64) and the devices (Metal on an Apple M5 Pro, OpenCL and CUDA on an
// NVIDIA A10G; see the summary lines): the most tied outputs of one case, and the largest move of the targets
// var / e^2 that a tie needs (at Motion Blur 1 on the bright plate, the CPU's float squares' rounding moves them by
// tens and more, so that its twin admits every count and is a bound of their number only). A case whose bound allows
// ties has a strict check that is an expected failure (strictXfails)
struct TieBound
{
    double mb;
    PlateKind plate;
    long ties;
    double distance;
};

const TieBound kTieBounds[] = {
    { 1., PlateKind::eLDR, 0, 0. }, { 1., PlateKind::eHDR, 0, 0. }, { 1., PlateKind::eSpecial, 0, 0. },
    { 1., PlateKind::eBright, 18, HUGE_VAL },
    { 10., PlateKind::eLDR, 0, 0. }, { 10., PlateKind::eHDR, 0, 0. }, { 10., PlateKind::eSpecial, 0, 0. },
    { 10., PlateKind::eBright, 25, 0.55 },
    { 100., PlateKind::eLDR, 0, 0. }, { 100., PlateKind::eHDR, 0, 0. },
};

const TieBound&
tieBound(double mb,
         PlateKind plate)
{
    static const TieBound none = { 0., PlateKind::eLDR, 0, 0. };
    for (const TieBound& b : kTieBounds) {
        if ( (b.mb == mb) && (b.plate == plate) ) {
            return b;
        }
    }

    return none;
}

// Feline under motion blur on the special plate: its outputs of another class than the CPU's, and its finite outputs
// of the CPU's class past R12, at most (the probes' limit ties, Section 10: a sample of another class or value, which
// the mean of the samples and the count of samples carry). The CPU's own samples there depend on whether its compiler
// fuses multiply-adds (Section 8.2): measured, 212 and 490 outputs of another class and 91 and 217 past R12 of a case's
// 3840, at Motion Blur 1 and 10, with the CPU compiled by Apple clang for arm64 or by GCC for x86-64-v3, and none by GCC
// for x86-64. The proxy for a build that fuses: __FMA__ (x86-64 with FMA enabled), __aarch64__ or _M_ARM64; there the
// bounds are just above the largest measured, and the strict check is an expected failure; elsewhere the bounds are 0
// and the strict check passes. A CI platform that measures a little more raises the bound to just above its count; the
// bound is not held down only so that a mutation keeps failing on the builds that fuse
#if defined(__FMA__) || defined(__aarch64__) || defined(_M_ARM64)
constexpr long kFelineClassDiffers = 500;
constexpr long kFelineValueDiffers = 220;
#else
constexpr long kFelineClassDiffers = 0;
constexpr long kFelineValueDiffers = 0;
#endif

// the most ties of one case, and their largest distance, per Motion Blur (1, 10, 100) and plate
long gTiesMax[3][kPlates] = {};
double gDistanceMax[3][kPlates] = {};
long gFelineClassMax = 0, gFelineValueMax = 0;
// the strict checks that are expected failures, per Motion Blur (1, 10, 100) and plate, and Feline's on the special
// plate per Motion Blur: the cases run and their outputs past R12 (or of another class)
struct StrictXfail
{
    int cases;
    long past;
    int refused; // the cases of the group that the device refused (knownRefusal), left out
};
StrictXfail gStrictXfail[3][kPlates] = {};
StrictXfail gFelineStrictXfail[3] = {};
// the absolute bound of the outputs whose samples read a +-1e20 tap of the special plate: 2^-20 of that tap, within
// the float sums' term of a sample's 36 taps (Section 6, 2^-18), which their cancellation leaves, where the output is
// far smaller; about 3 times the largest deviation measured (3.2e-7 of the tap, with the CPU compiled for x86-64-v3)
constexpr double kHugeFloor = 1e20 / 1048576.;
long gOutputs = 0;
long gTies = 0;
double gHugeDeviation = 0.; // the largest |GPU - CPU| of an output under kHugeFloor, relative to 1e20

std::string
motionBlurName(const Case& cs,
               double mb,
               PlateKind plate)
{
    char what[160];
    std::snprintf(what, sizeof(what), "motion blur %g, %s %s, Black Outside %d, Clamp %d, Deringing %d%s, %s", mb,
                  pathName(cs.path), filterName(cs.filter), (int)cs.blackOutside, (int)cs.clamp, (int)cs.deringing,
                  cs.perspective ? ", perspective" : "", plateName(plate));

    return what;
}

// the strict checks' group of a case (checkMotionBlur), or nullptr where its strict check is a plain one
StrictXfail*
strictXfailOf(const Case& cs,
              double mb,
              PlateKind plate)
{
    const int m = (mb < 5.) ? 0 : (mb < 50.) ? 1 : 2;
    const bool classes = (plate == PlateKind::eSpecial) && (cs.path == OFX::eFilterDownscaleFeline);
    if ( classes ? (kFelineClassDiffers > 0) : (tieBound(mb, plate).ties > 0) ) {
        return classes ? &gFelineStrictXfail[m] : &gStrictXfail[m][(int)plate];
    }

    return nullptr;
}

// The motion blur of a case, Motion Blur mb, on plate: the oracle against the processor, the GPU against the oracle
// (ties at another count), the batches against the one launch, and with _device the entry point. With perturb, the
// tie recogniser's own check: the GPU's e^2 times 1 + perturb moves every target by about that much, so that the
// pixels whose output it changes (their count changed) must all be ties within that distance, and some must change
void
checkMotionBlur(const Case& cs,
                double mb,
                PlateKind plate,
                double perturb = 0.)
{
    const std::string what = motionBlurName(cs, mb, plate);
    const OfxRectI win = (mb >= 100.) ? OfxRectI{ 6, 5, 26, 17 } : OfxRectI{ 4, 3, 44, 27 };
    const int W = win.x2 - win.x1, Hh = win.y2 - win.y1;
    Plate src(kSrc);
    fillPlate(src, plate, mb);
    const std::vector<OFX::Matrix3x3> H = shutter(cs);

    // the oracle, and the processor's render
    const Sampler sp = samplerOf(cs, H, src);
    std::vector<Oracle> oracles( (std::size_t)W * Hh );
    parallelFor(oracles.size(), [&](std::size_t i) {
        oracles[i] = oracle(sp, mb, win.x1 + (int)(i % W), win.y1 + (int)(i / W));
    });
    Plate cpu(win);
    std::unique_ptr<Processor> proc = processorOf(cs, false);
    cpuRender(*proc, H, mb, cs.blackOutside, 1., src.image.get(), cpu.image.get(), win);
    long oracleDiffers = 0;
    for (std::size_t i = 0; i < oracles.size(); ++i) {
        for (int c = 0; c < 4; ++c) {
            const float a = cpu.data[i * 4 + c];
            const float m = oracles[i].outputAt(c, oracles[i].count);
            oracleDiffers += !( (a == m) || ( std::isnan(a) && std::isnan(m) ) );
        }
    }
    check(oracleDiffers == 0, what + ": the oracle gives the processor's render bit for bit (" +
          std::to_string(oracleDiffers) + " differ)");

    // the GPU: one launch
    OfxsGPUTransformParams p = OFX::ofxsGPUTransformParamsOf(src.image.get(), src.desc(), src.desc(), H[0], win, cs.filter,
                                                              cs.blackOutside, cs.clampsRange(), cs.clips(), cs.path,
                                                              Case::kMode, true);
    OfxsGPUMotionBlurParams mbp;
    const int samples = OFX::ofxsGPUTransformMotionBlurSet(mbp, p, H.size(), mb, cs.path);
    const std::vector<OfxsGPUTransformMatrix> table =
        OFX::ofxsGPUTransformMotionBlurTable(H.data(), H.size(), win.x1, win.y1, src.bounds, cs.filter, cs.path, true,
                                             cs.blackOutside);
    std::vector<float> one, batched;
    mbp.batch = samples;
    launchMotionBlur(mbp, table, { win }, samples, src, win, one);
    if (perturb != 0.) {
        mbp.maxErr2[0] *= (float)(1. + perturb);
        std::vector<float> g;
        launchMotionBlur(mbp, table, { win }, samples, src, win, g);
        long ties = 0, fails = 0;
        double distance = 0.;
        for (std::size_t i = 0; i < oracles.size(); ++i) {
            const double floors[4] = { 1e-6, 1e-6, 1e-6, 1e-6 };
            int differ = 0; // the outputs that the perturbation changed
            for (int c = 0; c < 4; ++c) {
                differ += !( (g[i * 4 + c] == one[i * 4 + c]) || ( std::isnan(g[i * 4 + c]) && std::isnan(one[i * 4 + c]) ) );
            }
            double d = 0.;
            if ( (differ > 0) && oracles[i].tie(&g[i * 4], floors, 2. * perturb * mbp.maxIt, &d) ) {
                ties += differ;
                distance = (std::max)(distance, d);
            } else {
                fails += differ;
            }
        }
        const double bound = 2. * perturb * mbp.maxIt;
        std::printf("%s, e^2 times 1 + %g: %ld ties, largest move %.3g\n", what.c_str(), perturb, ties, distance);
        check( (fails == 0) && (ties > 0) && (distance <= bound), what + ": the tie recogniser explains every "
               "count that a perturbed e^2 changes (" + std::to_string(ties) + " ties, " + std::to_string(fails) +
               " not, at distances up to " + std::to_string(distance) + ", at most " + std::to_string(bound) + ")" );

        return;
    }
    // the batches: 7 samples per launch, the window in a band of rows and two pieces of a row
    const int mid = win.y1 + Hh / 2;
    mbp.batch = 7;
    launchMotionBlur(mbp, table, { { win.x1, win.y1, win.x2, mid }, { win.x1, mid, win.x1 + W / 3, mid + 1 },
                                   { win.x1 + W / 3, mid, win.x2, mid + 1 }, { win.x1, mid + 1, win.x2, win.y2 } },
                     samples, src, win, batched);
    long batchDiffers = 0;
    for (std::size_t i = 0; i < one.size(); ++i) {
        batchDiffers += !( (one[i] == batched[i]) || ( std::isnan(one[i]) && std::isnan(batched[i]) ) );
    }
    check(batchDiffers == 0, what + ": the batches give the one launch's output bit for bit (" +
          std::to_string(batchDiffers) + " differ)");

    // the GPU against the oracle; Feline on the special plate: its outputs of another class, or of their class past
    // R12, go to its twin
    const TieBound& bound = tieBound(mb, plate);
    const bool classes = (plate == PlateKind::eSpecial) && (cs.path == OFX::eFilterDownscaleFeline);
    long ties = 0, fails = 0, otherClass = 0, otherValue = 0;
    double distance = 0.;
    std::string firstFail;
    for (std::size_t i = 0; i < oracles.size(); ++i) {
        const Oracle& o = oracles[i];
        const float* g = &one[i * 4];
        const float* a = &cpu.data[i * 4];
        double floors[4];
        int differ = 0;
        for (int c = 0; c < 4; ++c) {
            floors[c] = o.huge(c) ? kHugeFloor : 1e-6;
            ++gOutputs;
            const bool close = SxGPUCompare::closeFloat(g[c], a[c], 1e-5, floors[c]);
            // Feline on the special plate: an output of another class, or of its class past R12, goes to the twin
            if (classes && !close) {
                ++( SxGPUCompare::closeFloat(g[c], a[c], HUGE_VAL, HUGE_VAL) ? otherValue : otherClass );
                continue;
            }
            differ += !close;
            if ( close && o.huge(c) && std::isfinite(g[c]) && std::isfinite(a[c]) ) {
                gHugeDeviation = (std::max)( gHugeDeviation, std::fabs( (double)g[c] - a[c] ) / 1e20 );
            }
        }
        if (differ == 0) {
            continue;
        }
        // a tie: the oracle's outputs at the count that one check's target moved across its integer gives
        double d = 0.;
        if ( !classes && o.tie(g, floors, bound.distance, &d) ) {
            ties += differ;
            distance = (std::max)(distance, d);
            continue;
        }
        if ( firstFail.empty() ) {
            int c = 0;
            while ( (c < 3) && SxGPUCompare::closeFloat(g[c], a[c], 1e-5, floors[c]) ) {
                ++c;
            }
            char b[160];
            std::snprintf(b, sizeof(b), " (first: pixel (%d, %d) channel %d, GPU %.9g, CPU %.9g at %d samples)",
                          win.x1 + (int)(i % W), win.y1 + (int)(i / W), c, g[c], a[c], o.count);
            firstFail = b;
        }
        fails += differ;
    }
    if (classes) {
        // each output is the one that the CPU's loop gives from the kernel's own samples, of its class and within R12:
        // the motion blur's sums, classes and count add no difference of their own. The samples are the kernel's sample
        // function (the per-pixel kernel's, whose limit ties functional_gpu_resample checks), in the reference build
        // and, with _device, on the device, through the per-pixel kernel launched with each matrix of the table
        const auto indexOf = [&](int x, int y, int k) {
            const unsigned int seed0 = R::ofxsGPUMotionBlurHash( R::ofxsGPUMotionBlurHash( x + (unsigned int)(0x10000 * mb) ) + y );

            return (std::size_t)R::ofxsGPUMotionBlurIndex(k, seed0 + (unsigned int)k, mbp.matrices, mbp.minIt);
        };
#ifdef SX_TRANSFORM3X3_DEVICE
        std::vector<char> used(table.size(), 0);
        for (std::size_t i = 0; i < oracles.size(); ++i) {
            for (int k = 0; k < oracles[i].samples; ++k) {
                used[indexOf(win.x1 + (int)(i % W), win.y1 + (int)(i / W), k)] = 1;
            }
        }
        std::vector<std::vector<float> > deviceSamples( table.size() );
        DeviceImage si(*gDev, src.bounds, src.data.data());
        for (std::size_t t = 0; t < table.size(); ++t) {
            if (!used[t]) {
                continue;
            }
            DeviceImage di(*gDev, win, nullptr);
            OFX::GPUImage sg( si.image.get() ), dg( di.image.get() );
            OfxsGPUTransformParams tp = mbp.t;
            tp.srcDesc = sg.desc();
            tp.dstDesc = dg.desc();
            tp.win = OfxsGPUWindow{ win.x1, win.y1, win.x2, win.y2 };
            tp.clipNegative = 0; // the motion blur clips the mean, not the samples
            tp.m = table[t];
            {
                OFX::GPURender r = SxGPU::gpuRender(gDev->api(), gArgs);
                r.launch(OFX::transform3x3Kernels("ofxsGPUTransformFeline"), "ofxsGPUTransformFeline", tp, { sg, OFX::ofxsGPUOutput(dg) }, win);
            }
            deviceSamples[t].resize(di.bytes / sizeof(float));
            gDev->read( di.buffer, di.bytes, deviceSamples[t].data() );
        }
#else
        OfxsGPUTransformParams tp = mbp.t;
        tp.srcDesc = src.desc();
        const std::uint8_t* sb = reinterpret_cast<const std::uint8_t*>( src.data.data() );
#endif
        std::vector<long> unexplained(oracles.size(), 0);
        parallelFor(oracles.size(), [&](std::size_t i) {
            Oracle o = oracles[i];
            const int x = win.x1 + (int)(i % W), y = win.y1 + (int)(i / W);
            for (int k = 0; k < o.samples; ++k) {
                float* v = &o.v[(std::size_t)k * 4];
#ifdef SX_TRANSFORM3X3_DEVICE
                std::copy_n(&deviceSamples[indexOf(x, y, k)][i * 4], 4, v);
#else
                const OfxsGPUTransformMatrix m = table[indexOf(x, y, k)];
                R::ofxsGPUMotionBlurSample(&tp, &m, sb, mbp.path, mbp.plain, x, y, 4, v);
#endif
                std::copy_n(v, 4, &o.l[(std::size_t)k * 4]);
            }
            o.resum();
            for (int c = 0; c < 4; ++c) {
                unexplained[i] += !SxGPUCompare::closeFloat(one[i * 4 + c], o.outputAt(c, o.count), 1e-5, o.huge(c) ? kHugeFloor : 1e-6);
            }
        });
        long n = 0;
        for (long u : unexplained) {
            n += u;
        }
        check(n == 0, what + ": every output is the one that the CPU's loop gives from the kernel's samples (" +
              std::to_string(n) + " aren't)");
    }
    // the strict check: every output within R12 of the CPU's, of its class, ties included; an expected failure where
    // the twin's bound allows ties or classes to differ, checked over the group of cases (strictXfails), and a plain
    // check elsewhere. The twin: no output past R12 but the ties (or, for Feline, the outputs of another class), and
    // those within the case's bounds
    const int m = (mb < 5.) ? 0 : (mb < 50.) ? 1 : 2;
    const long past = fails + ties + otherClass + otherValue;
    StrictXfail* const group = strictXfailOf(cs, mb, plate);
    const bool xfail = (group != nullptr);
    if (xfail) {
        ++group->cases;
        group->past += past;
    } else {
        check(past == 0, what + ", strict: " + std::to_string(past) + " outputs past R12 of the CPU's" +
              firstFail);
    }
    check(fails == 0, what + ", twin: every output within R12 of the CPU's but the twin's " +
          (classes ? "outputs of another class or value (" : "ties (") + std::to_string(fails) + " are neither" + firstFail + ")");
    if (classes) {
        gFelineClassMax = (std::max)(gFelineClassMax, otherClass);
        gFelineValueMax = (std::max)(gFelineValueMax, otherValue);
        std::printf("%s: %zu outputs; strict: %ld past R12%s; twin: %ld of another class, %ld of its class past R12\n", what.c_str(),
                    oracles.size() * 4, past, xfail ? " (expected failure)" : "", otherClass, otherValue);
        check( (otherClass <= kFelineClassDiffers) && (otherValue <= kFelineValueDiffers), what + ", twin: " +
               std::to_string(otherClass) + " outputs of another class, at most " + std::to_string(kFelineClassDiffers) +
               ", and " + std::to_string(otherValue) + " of its class past R12, at most " +
               std::to_string(kFelineValueDiffers) );
    } else {
        gTies += ties;
        gTiesMax[m][(int)plate] = (std::max)(gTiesMax[m][(int)plate], ties);
        gDistanceMax[m][(int)plate] = (std::max)(gDistanceMax[m][(int)plate], distance);
        std::printf("%s: %zu outputs; strict: %ld past R12%s; twin: %ld at another count, largest move %.3g\n", what.c_str(),
                    oracles.size() * 4, past, xfail ? " (expected failure)" : "", ties, distance);
        check( (ties <= bound.ties) && (distance <= bound.distance), what + ", twin: " + std::to_string(ties) +
               " outputs at another count, at most " + std::to_string(bound.ties) + ", with targets moved by up to " +
               std::to_string(distance) + ", at most " + std::to_string(bound.distance) );
    }

#ifdef SX_TRANSFORM3X3_DEVICE
    // the entry point, the same render through the processor: with the launches' budget, and with a budget of 3e5
    // taps, which takes a few samples per launch (a batch that doesn't divide the samples) on several bands
    for (double budget : { OFX::kOfxsGPULaunchTapBudget, 3e5 }) {
        DeviceImage si(*gDev, src.bounds, src.data.data());
        DeviceImage di(*gDev, win, nullptr);
        std::unique_ptr<Processor> gp = processorOf(cs, false);
        gp->setSrcImg( si.image.get() );
        gp->setDstImg( di.image.get() );
        gp->setRenderWindow( win, OfxPointD{ 1., 1. } );
        gp->setValues(H.data(), nullptr, H.size(), cs.blackOutside, mb, 1.);
        OFX::transform3x3ProcessGPU(*gp, gArgs, budget);
        std::vector<float> e(di.bytes / sizeof(float));
        gDev->read( di.buffer, di.bytes, e.data() );
        long differs = 0;
        for (std::size_t i = 0; i < e.size(); ++i) {
            differs += !( (e[i] == one[i]) || ( std::isnan(e[i]) && std::isnan(one[i]) ) );
        }
        check(differs == 0, what + ", budget " + std::to_string(budget) +
              ": transform3x3ProcessGPU gives the launches' output bit for bit (" + std::to_string(differs) + " differ)");
    }
#endif
} // checkMotionBlur

// the OpenCL launches' local size (launchLocalSize, doc/gpu-layer.md Section 6.3), without a device: 16 x 16, each
// side within the device's CL_DEVICE_MAX_WORK_ITEM_SIZES (a CPU device of 1024 x 1 work-items), the larger side halved
// (y first) to the kernel's CL_KERNEL_WORK_GROUP_SIZE, 1 x 1 at least; on a CPU device, 64 work-items at most
void
checkLocalSize()
{
    struct LocalCase
    {
        std::size_t kernelMost, deviceX, deviceY;
        bool cpu;
        std::size_t x, y;
    };
    static const LocalCase kLocal[] = {
        { 256, 1024, 1024, false, 16, 16 }, { 1024, 1024, 1, false, 16, 1 }, { 128, 1024, 1024, false, 16, 8 },
        { 64, 1024, 1024, false, 8, 8 }, { 32, 4, 1024, false, 4, 8 }, { 1, 1024, 1024, false, 1, 1 },
        { 0, 1024, 1024, false, 1, 1 }, { 256, 0, 0, false, 1, 1 }, { 4096, 4096, 4096, false, 16, 16 },
        { 4096, 4096, 4096, true, 8, 8 }, { 256, 1024, 1024, true, 8, 8 }, { 4096, 4096, 1, true, 16, 1 },
        { 32, 4096, 4096, true, 8, 4 }, { 0, 4096, 4096, true, 1, 1 },
    };
    for (const LocalCase& c : kLocal) {
        const std::array<std::size_t, 2> local = OFX::GPUOpenCL::launchLocalSize(c.kernelMost, c.deviceX, c.deviceY,
                                                                                  c.cpu);
        check( (local[0] == c.x) && (local[1] == c.y), "launchLocalSize(" + std::to_string(c.kernelMost) + ", " +
               std::to_string(c.deviceX) + ", " + std::to_string(c.deviceY) + (c.cpu ? ", cpu" : ", gpu") + ") = " +
               std::to_string(local[0]) + " x " + std::to_string(local[1]) + ", expected " + std::to_string(c.x) +
               " x " + std::to_string(c.y) );
    }
}

// ofxsGPUTransformMotionBlurBands on a 2000 x 1500 window under a perspective, with Exact: the bands cover the window
// once, each launch within the budget, the batch within the samples, the bands of at least 2^16 pixels where the
// budget allows it; with a small budget, several batches on bands of at most kOfxsGPUMotionBlurBandPixels pixels. The
// block bounds are at least each row's (the rows of every 100th transform); the planning time is printed
void
checkBands()
{
    const Case cs = { OFX::eFilterCubic, OFX::eFilterDownscaleExact, false, false, false, true };
    const std::vector<OFX::Matrix3x3> H = shutter(cs);
    Plate src(kSrc);
    const OfxRectI win = { -300, -200, 1700, 1300 };
    const OfxsGPUTransformParams p = OFX::ofxsGPUTransformParamsOf(src.image.get(), src.desc(), src.desc(), H[0], win, cs.filter,
                                                                    false, false, false, cs.path,
                                                                    Case::kMode, true);
    bool covers = true;
    for (std::size_t t = 0; t < H.size(); t += 100) {
        for (int ya = win.y1; ya < win.y2; ya += OFX::kOfxsGPUMotionBlurRowBlock) {
            const int yb = (std::min)(ya + OFX::kOfxsGPUMotionBlurRowBlock, win.y2);
            const double block = OFX::ofxsGPUTransformBlockPixelTaps(p, cs.path, H[t], ya, yb, win.x1, win.x2);
            for (int y = ya; y < yb; ++y) {
                covers = covers && ( OFX::ofxsGPUTransformRowPixelTaps(p, cs.path, H[t], y, win.x1, win.x2) <= block );
            }
        }
    }
    check(covers, "motion blur bands: each block's bound is at least each of its rows'");
    const double windowPixels = (double)(win.x2 - win.x1) * (win.y2 - win.y1);
    for (double budget : { OFX::kOfxsGPULaunchTapBudget, 1e5 }) {
        int batch = 0;
        std::vector<OfxRectI> bands;
        const auto t0 = std::chrono::steady_clock::now();
        const bool fits = OFX::ofxsGPUTransformMotionBlurBands(p, cs.path, H.data(), H.size(), win, 4000, budget, &batch, &bands);
        const double ms = 1e3 * std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        long long pixels = 0;
        double smallest = HUGE_VAL;
        bool inside = true, bounded = true;
        for (const OfxRectI& b : bands) {
            const double n = (double)(b.x2 - b.x1) * (b.y2 - b.y1);
            pixels += (long long)n;
            smallest = (std::min)(smallest, n);
            inside = inside && (b.x1 >= win.x1) && (b.x2 <= win.x2) && (b.y1 >= win.y1) && (b.y2 <= win.y2);
            bounded = bounded && ( (batch == 4000) || (n <= OFX::kOfxsGPUMotionBlurBandPixels) );
        }
        const long long launches = (long long)bands.size() * ( (4000 + batch - 1) / (std::max)(batch, 1) );
        char what[192];
        std::snprintf(what, sizeof(what), "motion blur bands, budget %g: batch %d, %zu bands (%.0f pixels on average, the "
                      "smallest %.0f), %lld launches, planned in %.1f ms", budget, batch, bands.size(),
                      windowPixels / (std::max)( (double)bands.size(), 1. ), smallest, launches, ms);
        std::printf("%s\n", what);
        check(fits && (batch >= 1) && (batch <= 4000) && inside && bounded && ( pixels == (long long)windowPixels ),
              std::string(what) + ": the bands cover the window once, of at most 2^20 pixels where batched");
        check( (budget > 1e6) || (batch < 4000), std::string(what) + ": the small budget batches" );
        // the limit of one pixel's taps changes nothing on a window of this size
        int freeBatch = 0;
        std::vector<OfxRectI> freeBands;
        check( OFX::ofxsGPUTransformMotionBlurBands(p, cs.path, H.data(), H.size(), win, 4000, budget, &freeBatch, &freeBands,
                                                    HUGE_VAL) && (freeBatch == batch) && ( freeBands.size() == bands.size() ),
               std::string(what) + ": the same without the limit of one pixel's taps" );
        check( (budget < 1e6) || (windowPixels / bands.size() >= OFX::kOfxsGPUMotionBlurMinBandPixels / 2.),
               std::string(what) + ": the bands hold 2^15 pixels or more on average" );
    }
    // a window of a few pixels, whose launches the budget alone would let take every sample: a pixel's batch keeps
    // within the taps of one pixel, as one sample does (the cost cap, here with a limit under one sample's taps)
    for (int side : { 1, 4, 16, 64 }) {
        const OfxRectI corner = { 0, 0, side, side };
        double serialTaps = 0.;
        for (const OFX::Matrix3x3& Hm : H) {
            double d = 0.;
            OFX::ofxsGPUTransformBlockPixelTaps(p, cs.path, Hm, 0, side, 0, side, &d);
            serialTaps = (std::max)(serialTaps, d);
        }
        int batch = 0;
        std::vector<OfxRectI> bands;
        const bool fits = OFX::ofxsGPUTransformMotionBlurBands(p, cs.path, H.data(), H.size(), corner, 4000,
                                                               OFX::kOfxsGPULaunchTapBudget, &batch, &bands);
        const std::string what = "motion blur bands, a window of " + std::to_string(side) + " x " + std::to_string(side) +
                                 ", batch " + std::to_string(batch);
        check( fits && (batch >= 1) && (batch * serialTaps <= OFX::kOfxsGPULaunchSerialTaps), what + ": one pixel's batch within its taps" );
        // the largest such batch, where the window is too small for the budget to bound it
        check( (side > 16) || ( (batch + 1) * serialTaps > OFX::kOfxsGPULaunchSerialTaps ), what + ": the largest" );
        check( !OFX::ofxsGPUTransformMotionBlurBands(p, cs.path, H.data(), H.size(), corner, 4000, OFX::kOfxsGPULaunchTapBudget,
                                                     &batch, &bands, 0.99 * serialTaps) && bands.empty(),
               what + ": the cost cap of one sample" );
    }
}

// the pixel map's copy (ofxsGPUTransformPixelMap) against the processor's renderPixelCopy, bit for bit
void
checkPixelMap()
{
    Plate src(kSrc);
    fill(src, Content::eSpecial, 3);
    const OfxRectI win = { -6, -4, 100, 76 };
    const OFX::Matrix3x3 maps[] = {
        OFX::Matrix3x3(1., 0., 3., 0., 1., -2., 0., 0., 1.), // a translation
        OFX::Matrix3x3(0., -1., 70., 1., 0., 0., 0., 0., 1.), // a quarter turn
        OFX::Matrix3x3(-1., 0., 95., 0., 1., 1., 0., 0., 1.), // a flip
    };
    for (const OFX::Matrix3x3& Hm : maps) {
        for (int option = 0; option < 3; ++option) {
            // Black Outside, then Clamp (the clip of the negative values)
            const int blackOutside = (option == 1) ? 1 : 0;
            const Case cs = { OFX::eFilterCubic, OFX::eFilterDownscaleSupersampling, blackOutside != 0, option == 2, false, false };
            Plate cpu(win);
            std::unique_ptr<Processor> proc = processorOf(cs, false);
            const std::vector<OFX::Matrix3x3> H(1, Hm);
            cpuRender(*proc, H, 0., cs.blackOutside, 1., src.image.get(), cpu.image.get(), win);
            OFX::Transform3x3PixelMap map = { 1, 0, 0, 1, 0, 0 };
            const bool copies = OFX::transform3x3PixelMapOf(Hm, &map);
            OfxsGPUPixelMapParams c;
            std::memset( &c, 0, sizeof(c) );
            c.win = OfxsGPUWindow{ win.x1, win.y1, win.x2, win.y2 };
            c.xx = map.xx;
            c.xy = map.xy;
            c.yx = map.yx;
            c.yy = map.yy;
            c.x0 = (int)map.x0;
            c.y0 = (int)map.y0;
            c.blackOutside = blackOutside;
            c.clipNegative = cs.clips() ? 1 : 0;
            std::vector<float> g;
#ifdef SX_TRANSFORM3X3_DEVICE
            DeviceImage si(*gDev, src.bounds, src.data.data());
            DeviceImage di(*gDev, win, nullptr);
            std::unique_ptr<Processor> gp = processorOf(cs, false);
            gp->setSrcImg( si.image.get() );
            gp->setDstImg( di.image.get() );
            gp->setRenderWindow( win, OfxPointD{ 1., 1. } );
            gp->setValues(H.data(), nullptr, 1, cs.blackOutside, 0., 1.);
            OFX::transform3x3ProcessGPU(*gp, gArgs);
            g.resize(di.bytes / sizeof(float));
            gDev->read( di.buffer, di.bytes, g.data() );
#else
            Plate dst(win);
            c.srcDesc = src.desc();
            c.dstDesc = dst.desc();
            const std::uint8_t* s = reinterpret_cast<const std::uint8_t*>( src.data.data() );
            std::uint8_t* d = reinterpret_cast<std::uint8_t*>( dst.data.data() );
            R::forEachPixel(win, [&](int ix, int iy) { R::ofxsGPUTransformPixelMap(&c, s, d, ix, iy); });
            g = dst.data;
#endif
            long differs = 0;
            for (std::size_t i = 0; i < g.size(); ++i) {
                differs += std::memcmp( &g[i], &cpu.data[i], sizeof(float) ) != 0;
            }
            char what[128];
            std::snprintf(what, sizeof(what), "pixel map (%g %g %g, %g %g %g), Black Outside %d, Clamp %d", Hm(0, 0), Hm(0, 1),
                          Hm(0, 2), Hm(1, 0), Hm(1, 1), Hm(1, 2), blackOutside, (int)cs.clamp);
            check(copies && (differs == 0), std::string(what) + ": the CPU's copy bit for bit, NaN and -0 included (" +
                  std::to_string(differs) + " differ)");
        }
    }
}

#ifdef SX_TRANSFORM3X3_DEVICE
// the per-pixel kernel of a path (in its program: OFX::transform3x3Kernels)
const char*
pathKernel(OFX::FilterDownscaleEnum path)
{
    switch (path) {
    case OFX::eFilterDownscaleSupersampling:
        return "ofxsGPUTransformSuper";
    case OFX::eFilterDownscaleExact:
        return "ofxsGPUTransformExact";
    case OFX::eFilterDownscaleFeline:
        return "ofxsGPUTransformFeline";
    default:
        return "ofxsGPUTransformNone";
    }
}

// The entry point without motion blur, on each path: without a mask and Mix, its output is the path's per-pixel kernel
// launched on its own, bit for bit; with Mix 0.6, a mask, and a mask inverted, it is that output mixed by the layer's
// ofxsGPUCopyMaskMix of the C++ reference build (with the source, the mask and the legacy premultiplication rule),
// within R12 and the mix's term (SxGPUCompare::closeMix), since the device may contract the mix otherwise; and an 8-bit
// output is refused with kOfxStatGPURenderFailed
void
checkEntry()
{
    Plate src(kSrc);
    fillPlate(src, PlateKind::eLDR);
    const OfxRectI win = { -3, -2, 41, 31 };
    const int W = win.x2 - win.x1, Hh = win.y2 - win.y1;
    // the mask: an Alpha ramp over the window, from -0.25 to 1.25 (both clamps' ranges)
    std::vector<float> maskData( (std::size_t)W * Hh );
    for (std::size_t i = 0; i < maskData.size(); ++i) {
        maskData[i] = -0.25f + 1.5f * (float)(i % W) / (float)W;
    }
    SxMock::Props maskProps, maskDevProps;
    SxMock::setImageProps(maskProps, maskData.data(), win, win, kOfxImageComponentAlpha, kOfxBitDepthFloat,
                          kOfxImageUnPreMultiplied, "mask");
    const OFX::Image maskImage( maskProps.handle() );
    void* const maskBuffer = gDev->newBuffer(maskData.size() * sizeof(float), maskData.data());
    SxMock::setImageProps(maskDevProps, maskBuffer, win, win, kOfxImageComponentAlpha, kOfxBitDepthFloat,
                          kOfxImageUnPreMultiplied, "mask");
    const OFX::Image maskDevImage( maskDevProps.handle() );
    for (const Case& cs : kCases) {
        const std::vector<OFX::Matrix3x3> H(1, shutter(cs)[500]);
        // the path's kernel on its own (the shutter's transforms scale the paths other than None down, so that none
        // renders as None)
        std::vector<float> plain;
        {
            DeviceImage si(*gDev, src.bounds, src.data.data());
            DeviceImage di(*gDev, win, nullptr);
            OFX::GPUImage s( si.image.get() ), d( di.image.get() );
            OfxsGPUTransformParams p = OFX::ofxsGPUTransformParamsOf(src.image.get(), s.desc(), d.desc(), H[0], win, cs.filter,
                                                                      cs.blackOutside, cs.clampsRange(), cs.clips(), cs.path,
                                                                      Case::kMode, true);
            {
                OFX::GPURender r = SxGPU::gpuRender(gDev->api(), gArgs);
                r.launch(OFX::transform3x3Kernels( pathKernel(cs.path) ), pathKernel(cs.path), p, { s, OFX::ofxsGPUOutput(d) }, win);
            }
            plain.resize(di.bytes / sizeof(float));
            gDev->read( di.buffer, di.bytes, plain.data() );
        }
        for (int variant = 0; variant < 4; ++variant) {
            // Mix 1, Mix 0.6, the mask, the mask inverted
            const double mix = (variant == 1) ? 0.6 : 1.;
            const bool masked = (variant >= 2), invert = (variant == 3);
            DeviceImage si(*gDev, src.bounds, src.data.data());
            DeviceImage di(*gDev, win, nullptr);
            std::unique_ptr<Processor> gp = processorOf(cs, variant > 0);
            gp->setSrcImg( si.image.get() );
            gp->setDstImg( di.image.get() );
            gp->setRenderWindow( win, OfxPointD{ 1., 1. } );
            gp->setValues(H.data(), nullptr, 1, cs.blackOutside, 0., mix);
            gp->doMasking(masked);
            if (masked) {
                gp->setMaskImg(&maskDevImage, invert);
            }
            OFX::transform3x3ProcessGPU(*gp, gArgs);
            std::vector<float> g(di.bytes / sizeof(float));
            gDev->read( di.buffer, di.bytes, g.data() );
            char what[128];
            std::snprintf(what, sizeof(what), "entry %s %s, Black Outside %d, %s", pathName(cs.path), filterName(cs.filter),
                          (int)cs.blackOutside, (variant == 0) ? "Mix 1" : (variant == 1) ? "Mix 0.6" : invert ? "mask inverted" : "mask");
            long differs = 0;
            if (variant == 0) {
                for (std::size_t i = 0; i < g.size(); ++i) {
                    differs += !( (g[i] == plain[i]) || ( std::isnan(g[i]) && std::isnan(plain[i]) ) );
                }
                check(differs == 0, std::string(what) + ": the path's kernel bit for bit (" + std::to_string(differs) + " differ)");
                continue;
            }
            // the reference build's mask and Mix of the kernel's output
            Plate unmixed(win), mixed(win);
            unmixed.data = plain;
            OfxsGPUCopyParams c;
            std::memset( &c, 0, sizeof(c) );
            c.win = OfxsGPUWindow{ win.x1, win.y1, win.x2, win.y2 };
            c.srcDesc = unmixed.desc();
            c.origDesc = src.desc();
            c.maskDesc = masked ? OFX::GPUImage(&maskImage).desc() : OfxsGPUImageDesc();
            c.dstDesc = mixed.desc();
            c.mm.premultRule = OFXS_GPU_PREMULT_RULE_LEGACY;
            c.mm.domask = masked ? 1 : 0;
            c.mm.maskInvert = invert ? 1 : 0;
            c.mm.maskClamp = OFXS_GPU_MASK_CLAMP_NONE;
            c.mm.mixClamp = OFXS_GPU_MIX_CLAMP;
            c.mm.mix = (float)mix;
            const std::uint8_t* const ub = reinterpret_cast<const std::uint8_t*>( unmixed.data.data() );
            const std::uint8_t* const ob = reinterpret_cast<const std::uint8_t*>( src.data.data() );
            const std::uint8_t* const mbuf = masked ? reinterpret_cast<const std::uint8_t*>( maskData.data() ) : nullptr;
            std::uint8_t* const db = reinterpret_cast<std::uint8_t*>( mixed.data.data() );
            R::forEachPixel(win, [&](int ix, int iy) { R::ofxsGPUCopyMaskMix(&c, ub, ob, mbuf, db, ix, iy); });
            int cancelled = 0;
            for (int y = win.y1; y < win.y2; ++y) {
                for (int x = win.x1; x < win.x2; ++x) {
                    const bool inside = (x >= src.bounds.x1) && (x < src.bounds.x2) && (y >= src.bounds.y1) && (y < src.bounds.y2);
                    const float* sp = inside ? &src.at(x, y, 0) : nullptr;
                    const float m = masked ? maskData[(std::size_t)(y - win.y1) * W + (x - win.x1)] : 1.f;
                    for (int k = 0; k < 4; ++k) {
                        const std::size_t i = ( (std::size_t)(y - win.y1) * W + (x - win.x1) ) * 4 + k;
                        const double scale = SxGPUCompare::mixScale({ &unmixed.data[i - k], sp }, k, mix, m);
                        differs += !SxGPUCompare::closeMix(g[i], mixed.data[i], scale, &cancelled);
                    }
                }
            }
            check(differs == 0, std::string(what) + ": the kernel's output, masked and mixed (" + std::to_string(differs) +
                  " differ)");
        }
    }
    gDev->release(maskBuffer);
    // the entry refuses an 8-bit image, which the instance decision keeps on the CPU, with kOfxStatGPURenderFailed
    {
        DeviceImage si(*gDev, src.bounds, src.data.data());
        const std::vector<unsigned char> bytes( (std::size_t)W * Hh * 4, 0 );
        void* const byteBuffer = gDev->newBuffer( bytes.size(), bytes.data() );
        SxMock::Props byteProps;
        SxMock::setImageProps(byteProps, byteBuffer, win, win, kOfxImageComponentRGBA, kOfxBitDepthByte,
                              kOfxImageUnPreMultiplied, "img");
        const std::unique_ptr<OFX::Image> byteImage( new OFX::Image( byteProps.handle() ) );
        std::unique_ptr<Processor> gp = processorOf(kCases[0], false);
        const std::vector<OFX::Matrix3x3> H(1, shutter(kCases[0])[500]);
        gp->setSrcImg( si.image.get() );
        gp->setDstImg( byteImage.get() );
        gp->setRenderWindow( win, OfxPointD{ 1., 1. } );
        gp->setValues(H.data(), nullptr, 1, kCases[0].blackOutside, 0., 1.);
        OfxStatus status = kOfxStatOK;
        try {
            OFX::transform3x3ProcessGPU(*gp, gArgs);
        } catch (const OFX::Exception::Suite& e) {
            status = e.status();
        }
        gDev->release(byteBuffer);
        check(status == kOfxStatGPURenderFailed, "entry, an 8-bit output: transform3x3ProcessGPU refuses it "
              "(kOfxStatGPURenderFailed)");
    }
    // and the cost cap: Exact with Lanczos6 at 1/64, whose pixels read more serial taps than a launch may, without and
    // with motion blur; the output is left as it was
    for (double mb : { 0., 1. }) {
        const Case cs = { OFX::eFilterLanczos6, OFX::eFilterDownscaleExact, false, false, false, false };
        const std::vector<OFX::Matrix3x3> H(kTransforms, OFX::Matrix3x3(64., 0., 0., 0., 64., 0., 0., 0., 1.));
        const std::vector<float> before( (std::size_t)W * Hh * 4, 0.25f );
        DeviceImage si(*gDev, src.bounds, src.data.data());
        DeviceImage di( *gDev, win, before.data() );
        std::unique_ptr<Processor> gp = processorOf(cs, false);
        gp->setSrcImg( si.image.get() );
        gp->setDstImg( di.image.get() );
        gp->setRenderWindow( win, OfxPointD{ 1., 1. } );
        gp->setValues(H.data(), nullptr, (mb > 0.) ? H.size() : 1, cs.blackOutside, mb, 1.);
        OfxStatus status = kOfxStatOK;
        try {
            OFX::transform3x3ProcessGPU(*gp, gArgs);
        } catch (const OFX::Exception::Suite& e) {
            status = e.status();
        }
        std::vector<float> after( before.size() );
        gDev->read( di.buffer, di.bytes, after.data() );
        check( (status == kOfxStatGPURenderFailed) && (after == before), "entry, Exact Lanczos6 at 1/64, motion blur " +
               std::to_string( (int)mb ) + ": transform3x3ProcessGPU refuses it (kOfxStatGPURenderFailed), the output untouched" );
    }
}

// A window of 61 x 53 pixels (prime sides, below the 4096 work-items that PoCL's CPU device takes as one work-group),
// on each path, launched at once and in bands of 4 rows, bit for bit (doc/gpu-layer.md, R10). With the driver's
// choice of the local size, PoCL ran such a window as one work-group on one thread, each work-item's private arrays on
// its stack (Exact's weights: 3 KB per work-item), and crashed; the layer now sets the local size (Section 6.3)
void
checkOneGroup()
{
    Plate src(kSrc);
    fillPlate(src, PlateKind::eLDR);
    const OfxRectI win = { 0, 0, 61, 53 };
    for (const Case& cs : kCases) {
        const OFX::Matrix3x3 H = shutter(cs)[500];
        const char* const kernel = pathKernel(cs.path);
        std::vector<float> out[2];
        try {
            for (int banded = 0; banded < 2; ++banded) {
                DeviceImage si(*gDev, src.bounds, src.data.data());
                DeviceImage di(*gDev, win, nullptr);
                OFX::GPUImage s( si.image.get() ), d( di.image.get() );
                OfxsGPUTransformParams p =
                    OFX::ofxsGPUTransformParamsOf(src.image.get(), s.desc(), d.desc(), H, win, cs.filter, cs.blackOutside,
                                                  cs.clampsRange(), cs.clips(), cs.path, Case::kMode, true);
                {
                    OFX::GPURender r = SxGPU::gpuRender(gDev->api(), gArgs);
                    for (int y = win.y1; y < win.y2; y += banded ? 4 : win.y2 - win.y1) {
                        const OfxRectI band = { win.x1, y, win.x2, banded ? (std::min)(y + 4, win.y2) : win.y2 };
                        r.launch(OFX::transform3x3Kernels(kernel), kernel, p, { s, OFX::ofxsGPUOutput(d) },
                                 band);
                    }
                }
                out[banded].resize(di.bytes / sizeof(float));
                gDev->read( di.buffer, di.bytes, out[banded].data() );
            }
        } catch (const OFX::GPUError& e) {
            // a failed launch (an invalid local or global size) is a failed check, not the end of the test
            check(false, std::string("one work-group's window, ") + kernel + " " + filterName(cs.filter) + ": " +
                         e.what());
            continue;
        }
        long differs = 0;
        for (std::size_t i = 0; i < out[0].size(); ++i) {
            differs += std::memcmp( &out[0][i], &out[1][i], sizeof(float) ) != 0;
        }
        check(differs == 0, std::string("one work-group's window, ") + kernel + " " + filterName(cs.filter) +
              ": the bands' output bit for bit (" + std::to_string(differs) + " differ)");
    }
}
#endif

// The render of cs with the transforms H (motion blur mb, or 0) over win by the kernels of path, launched on their own, in
// the reference build or on the device; the motion blur's samples take their limit where those of cs.path do
std::vector<float>
launchPath(const Case& cs,
           OFX::FilterDownscaleEnum path,
           const std::vector<OFX::Matrix3x3>& H,
           double mb,
           const Plate& src,
           const OfxRectI& win)
{
    std::vector<float> out;
    OfxsGPUTransformParams p = OFX::ofxsGPUTransformParamsOf(src.image.get(), src.desc(), src.desc(), H[0], win, cs.filter,
                                                              cs.blackOutside, cs.clampsRange(), cs.clips(), path, Case::kMode, true);
    if (mb > 0.) {
        OfxsGPUMotionBlurParams mbp;
        const int samples = OFX::ofxsGPUTransformMotionBlurSet(mbp, p, H.size(), mb, cs.path);
        mbp.path = (path == OFX::eFilterDownscaleNone) ? OFXS_GPU_DOWNSCALE_NONE : (int)path;
        mbp.batch = samples;
        launchMotionBlur(mbp, OFX::ofxsGPUTransformMotionBlurTable(H.data(), H.size(), win.x1, win.y1, src.bounds, cs.filter, path,
                                                                   true, cs.blackOutside), { win }, samples, src, win, out);

        return out;
    }
#ifdef SX_TRANSFORM3X3_DEVICE
    DeviceImage si(*gDev, src.bounds, src.data.data());
    DeviceImage di(*gDev, win, nullptr);
    OFX::GPUImage s( si.image.get() ), d( di.image.get() );
    p.srcDesc = s.desc();
    p.dstDesc = d.desc();
    {
        OFX::GPURender r = SxGPU::gpuRender(gDev->api(), gArgs);
        r.launch(OFX::transform3x3Kernels( pathKernel(path) ), pathKernel(path), p, { s, OFX::ofxsGPUOutput(d) }, win);
    }
    out.resize(di.bytes / sizeof(float));
    gDev->read( di.buffer, di.bytes, out.data() );
#else
    Plate dst(win);
    p.dstDesc = dst.desc();
    p.win = OfxsGPUWindow{ win.x1, win.y1, win.x2, win.y2 };
    const auto kernel = (path == OFX::eFilterDownscaleExact) ? &R::ofxsGPUTransformExact :
                        (path == OFX::eFilterDownscaleFeline) ? &R::ofxsGPUTransformFeline :
                        (path == OFX::eFilterDownscaleSupersampling) ? &R::ofxsGPUTransformSuper : &R::ofxsGPUTransformNone;
    const std::uint8_t* const sb = reinterpret_cast<const std::uint8_t*>( src.data.data() );
    std::uint8_t* const db = reinterpret_cast<std::uint8_t*>( dst.data.data() );
    R::forEachPixel(win, [&](int ix, int iy) { kernel(&p, sb, db, ix, iy); });
    out = dst.data;
#endif

    return out;
}

// Feline at scale 1, on every whole degree of rotation: the larger singular value of the transform is 1 within its
// rounding, and the picture isn't scaled down on either side of 1 (kOfxsFilterScalesDownTolerance). Otherwise Keys,
// Mitchell, Parzen and Notch, which Feline and the filter alone extend differently beyond the source, jump at some
// angles. The window straddles the source's left edge at 0 degrees, and is partly beyond the source at all of them; Keys
// and Notch, without Black Outside, and without Deringing, which hides it with Keys: the CPU's render is None's within a
// few ulp, and Feline's kernel is within R12 of it
void
checkFelineRotations()
{
    Plate src(kSrc);
    fillPlate(src, PlateKind::eLDR);
    const double cx = 0.5 * (kSrc.x1 + kSrc.x2), cy = 0.5 * (kSrc.y1 + kSrc.y2);
    const OfxRectI win = { kSrc.x1 - 12, (int)cy - 5, kSrc.x1 + 12, (int)cy + 5 };
    int above = 0;
    for (OFX::FilterEnum filter : { OFX::eFilterKeys, OFX::eFilterNotch }) {
        const Case feline = { filter, OFX::eFilterDownscaleFeline, false, false, false, false };
        const Case none = { filter, OFX::eFilterDownscaleNone, false, false, false, false };
        long cpuDiffers = 0, gpuDiffers = 0;
        for (int degrees = 0; degrees < 360; ++degrees) {
            const double a = degrees * OFXS_PI / 180., c = std::cos(a), s = std::sin(a);
            const OFX::Matrix3x3 H(c, -s, cx - c * cx + s * cy, s, c, cy - s * cx - c * cy, 0., 0., 1.);
            const std::vector<OFX::Matrix3x3> one(1, H);
            above += (c * c + s * s > 1.);
            Plate cpu(win), plain(win);
            std::unique_ptr<Processor> proc = processorOf(feline, false);
            cpuRender(*proc, one, 0., false, 1., src.image.get(), cpu.image.get(), win);
            proc = processorOf(none, false);
            cpuRender(*proc, one, 0., false, 1., src.image.get(), plain.image.get(), win);
            const std::vector<float> g = launchPath(feline, OFX::eFilterDownscaleFeline, one, 0., src, win);
            for (std::size_t i = 0; i < g.size(); ++i) {
                cpuDiffers += !SxGPUCompare::closeFloat(cpu.data[i], plain.data[i], 8. * FLT_EPSILON, 8. * FLT_EPSILON);
                gpuDiffers += !SxGPUCompare::closeFloat(g[i], cpu.data[i], 1e-5, 1e-6);
            }
        }
        const std::string what = std::string("Feline at scale 1, whole degrees, ") + filterName(filter);
        check(cpuDiffers == 0, what + ": the CPU's render is None's (" + std::to_string(cpuDiffers) + " differ)");
        check(gpuDiffers == 0, what + ": the kernel's render is the CPU's (" + std::to_string(gpuDiffers) + " differ)");
    }
    check(above > 0, "Feline at scale 1: no angle whose cos^2 + sin^2 rounds above 1");
}

// Where the whole render gives None's output (Transform3x3ProcessorBase::renderedPath), the GPU launches None's kernel, as
// the CPU takes None's paths:
// - the choice is the CPU's: for an affine transform, exactly where no pixel of the window is scaled down by the test of
//   the path's own per-pixel render; under a perspective, only where that holds, and for Exact on an enlargement; with
//   motion blur, where every transform of the shutter qualifies;
// - there, without and with Black Outside (the window reaches beyond the source), on a plate in [0, 1] and one with NaN
//   and infinite samples: the CPU's render is the path's per-pixel render within a few ulp, the GPU's (the entry point,
//   or in the reference build None's kernel) is that of the path's own kernel within a few ulp, and the CPU's within R12
void
checkRenderedPath()
{
    const double c = std::cos(0.3), s = std::sin(0.3);
    OFX::Matrix3x3 nearer(0.6, 0., 20., 0., 0.6, 15., 2e-4, 1e-4, 1.), tilted(1., 0., 2., 0., 1., 3., -2e-3, 0., 1.);
    struct
    {
        const char* name;
        OFX::Matrix3x3 H; // output to source
        bool enlarges; // a perspective that enlarges the whole window
    } const transforms[] = {
        { "move by a fraction", OFX::Matrix3x3(1., 0., 0.3, 0., 1., -0.2, 0., 0., 1.), false },
        { "scale 1.5", OFX::Matrix3x3(1. / 1.5, 0., 0.3, 0., 1. / 1.5, 0.2, 0., 0., 1.), false },
        { "rotation", OFX::Matrix3x3(c, -s, 12., s, c, -9., 0., 0., 1.), false },
        { "rotation, scale 1.5", OFX::Matrix3x3(c / 1.5, -s / 1.5, 12., s / 1.5, c / 1.5, 2., 0., 0., 1.), false },
        { "half turn", OFX::Matrix3x3(-1., 0., 96.3, 0., -1., 72.2, 0., 0., 1.), false },
        { "quarter turn", OFX::Matrix3x3(0., -1., 80.3, 1., 0., 0.2, 0., 0., 1.), false },
        { "scale 1.2 x 0.8", OFX::Matrix3x3(1. / 1.2, 0., 0.3, 0., 1. / 0.8, 0.2, 0., 0., 1.), false },
        { "scale 1/1.5", OFX::Matrix3x3(1.5, 0., 0.3, 0., 1.5, 0.2, 0., 0., 1.), false },
        { "rotation, scale 1/2", OFX::Matrix3x3(2. * c, -2. * s, 12., 2. * s, 2. * c, -9., 0., 0., 1.), false },
        // the rows of J shorter than 1, a singular value of 1.15: Exact doesn't scale down, Feline does
        { "skew", OFX::Matrix3x3(0.95, 0.2, 0.3, 0.2, 0.95, 0.2, 0., 0., 1.), false },
        { "perspective, enlarged", nearer, true },
        { "perspective", tilted, false },
        // one source axis at half its step, so that only the other is scaled down, where it nears the horizon
        { "perspective, scaled down in x", OFX::Matrix3x3(1., 0., 2., 0., 0.5, 3., -2e-3, 0., 1.), false },
        { "perspective, scaled down in y", OFX::Matrix3x3(0.5, 0., 2., 0., 1., 3., 0., -2e-3, 1.), false },
    };
    const OfxRectI win = { -7, -6, 110, 84 };
    Plate plates[2] = { Plate(kSrc), Plate(kSrc) };
    fillPlate(plates[0], PlateKind::eLDR);
    fillPlate(plates[1], PlateKind::eSpecial);
    const double ulps = 8. * FLT_EPSILON;
    int chosen = 0, kept = 0;
    for (const auto& t : transforms) {
        for (OFX::FilterDownscaleEnum path : { OFX::eFilterDownscaleSupersampling, OFX::eFilterDownscaleExact, OFX::eFilterDownscaleFeline }) {
            for (OFX::FilterEnum filter : { OFX::eFilterImpulse, OFX::eFilterBox, OFX::eFilterCubic, OFX::eFilterKeys, OFX::eFilterLanczos4 }) {
                const std::string what = std::string("rendered path, ") + t.name + ", " + pathName(path) + " " + filterName(filter);
                // the per-pixel render's own test, at every pixel of the window
                bool down = false;
                for (int y = win.y1; y < win.y2; ++y) {
                    for (int x = win.x1; x < win.x2; ++x) {
                        double fx, fy, J[4];
                        OFX::OfxsFilterFelineFootprint fp;
                        if ( !OFX::ofxsFilterTransformPixel(t.H, x, y, OFX::kOfxsFilterAnywhere, false, &fx, &fy, J) ) {
                            continue;
                        }
                        down = down || ( (path == OFX::eFilterDownscaleExact) ? OFX::ofxsFilterScalesDown(J) :
                                         (path == OFX::eFilterDownscaleFeline) ?
                                         OFX::ofxsFilterFelineFootprint(filter, J[0], J[1], J[2], J[3], &fp) :
                                         (OFX::ofxsFilterSuperLevel(J[0] * J[0] + J[2] * J[2]) > 0) ||
                                         (OFX::ofxsFilterSuperLevel(J[1] * J[1] + J[3] * J[3]) > 0) );
                    }
                }
                const bool affine = OFX::ofxsFilterIsAffine(t.H);
                const bool expected = (filter == OFX::eFilterImpulse) ||
                                      ( (filter != OFX::eFilterBox) && !down &&
                                        ( affine || (t.enlarges && (path == OFX::eFilterDownscaleExact)) ) );
                const std::vector<OFX::Matrix3x3> one(1, t.H);
                bool none = false;
                for (int blackOutside = 0; blackOutside < 2; ++blackOutside) {
                    const Case cs = { filter, path, blackOutside != 0, false, true, !affine };
                    std::unique_ptr<Processor> proc = processorOf(cs, false);
                    proc->setRenderWindow( win, OfxPointD{ 1., 1. } );
                    proc->setValues(one.data(), nullptr, 1, cs.blackOutside, 0., 1.);
                    none = (proc->renderedPath() == OFX::eFilterDownscaleNone);
                    check(none == expected, what + ( none ? ": renders as None, where a pixel needs the path" :
                                                     ": doesn't render as None, where no pixel needs the path" ));
                    check(!(none && down) || (filter == OFX::eFilterImpulse), what + ": renders as None, and a pixel is scaled down");
                    // the shutter: the same transform twice, and with one that scales down by 4
                    for (bool mixed : { false, true }) {
                        const std::vector<OFX::Matrix3x3> two = { t.H, mixed ? OFX::Matrix3x3(4., 0., 0., 0., 4., 0., 0., 0., 1.) : t.H };
                        proc->setValues(two.data(), nullptr, 2, cs.blackOutside, 1., 1.);
                        const bool blurred = (proc->renderedPath() == OFX::eFilterDownscaleNone);
                        check(blurred == (none && ( !mixed || (filter == OFX::eFilterImpulse) )), what + ", motion blur" +
                              (mixed ? " with a transform that scales down" : "") + ": the choice of every transform");
                    }
                    if (!none) {
                        ++kept;
                        continue;
                    }
                    ++chosen;
                    for (int special = 0; special < 2; ++special) {
                        const Plate& src = plates[special];
                        const std::string where = what + ", Black Outside " + std::to_string(blackOutside) + (special ? ", special plate" : "");
                        const double floorOf = special ? kHugeFloor : ulps;
                        // the CPU's render against the path's per-pixel one
                        Plate cpu(win), pixel(win);
                        cpuRender(*proc, one, 0., cs.blackOutside, 1., src.image.get(), cpu.image.get(), win);
                        const Sampler sp = samplerOf(cs, one, src);
                        for (int y = win.y1; y < win.y2; ++y) {
                            sp.interpolate( sp.s, t.H, y, win.x1, win.x2, &pixel.at(win.x1, y, 0) );
                        }
                        // the GPU's against the path's kernel
                        const std::vector<float> own = launchPath(cs, path, one, 0., src, win);
#ifdef SX_TRANSFORM3X3_DEVICE
                        DeviceImage si(*gDev, src.bounds, src.data.data());
                        DeviceImage di(*gDev, win, nullptr);
                        std::unique_ptr<Processor> gp = processorOf(cs, false);
                        gp->setSrcImg( si.image.get() );
                        gp->setDstImg( di.image.get() );
                        gp->setRenderWindow( win, OfxPointD{ 1., 1. } );
                        gp->setValues(one.data(), nullptr, 1, cs.blackOutside, 0., 1.);
                        OFX::transform3x3ProcessGPU(*gp, gArgs);
                        std::vector<float> g(di.bytes / sizeof(float));
                        gDev->read( di.buffer, di.bytes, g.data() );
#else
                        const std::vector<float> g = launchPath(cs, OFX::eFilterDownscaleNone, one, 0., src, win);
#endif
                        long cpuDiffers = 0, ownDiffers = 0, gpuDiffers = 0;
                        for (std::size_t i = 0; i < g.size(); ++i) {
                            cpuDiffers += !SxGPUCompare::closeFloat(cpu.data[i], pixel.data[i], ulps, floorOf);
                            ownDiffers += !SxGPUCompare::closeFloat(g[i], own[i], ulps, ulps);
                            gpuDiffers += !SxGPUCompare::closeFloat(g[i], cpu.data[i], 1e-5, special ? kHugeFloor : 1e-6);
                        }
                        check(cpuDiffers == 0, where + ": the CPU's render is the path's (" + std::to_string(cpuDiffers) + " differ)");
                        check(ownDiffers == 0, where + ": the GPU's render is the path's kernel's (" + std::to_string(ownDiffers) + " differ)");
                        check(gpuDiffers == 0, where + ": the GPU's render is the CPU's (" + std::to_string(gpuDiffers) + " differ)");
                    }
                }
            }
        }
    }
    std::printf("rendered path: None's in %d renders, the path's own in %d\n", chosen, kept);
    // the motion blur with None's kernel and the path's samples, on two shutters: one that enlarges, rotates and moves, and
    // one that moves by whole pixels, whose samples are on the centres of the source's pixels. There, a tap of weight 0 on
    // an infinite pixel is a NaN to Bilinear and Cubic, unless they take their limit, as with Exact and Feline
    std::vector<OFX::Matrix3x3> shutters[2] = { std::vector<OFX::Matrix3x3>(kTransforms), std::vector<OFX::Matrix3x3>(kTransforms) };
    for (int i = 0; i < kTransforms; ++i) {
        const double u = i / (double)(kTransforms - 1), a = 0.3 * u, k = 1. / 1.05;
        shutters[0][i] = OFX::Matrix3x3(k * std::cos(a), -k * std::sin(a), 5. + 7. * u, k * std::sin(a), k * std::cos(a), 3. * u, 0., 0., 1.);
        shutters[1][i] = OFX::Matrix3x3(1., 0., 5. + i % 8, 0., 1., i % 3, 0., 0., 1.);
    }
    const OfxRectI blurWin = { -7, -6, 41, 30 };
    for (OFX::FilterDownscaleEnum path : { OFX::eFilterDownscaleSupersampling, OFX::eFilterDownscaleExact, OFX::eFilterDownscaleFeline }) {
        for (int whole = 0; whole < 2; ++whole) {
            const std::vector<OFX::Matrix3x3>& H = shutters[whole];
            for (OFX::FilterEnum filter : { OFX::eFilterCubic, whole ? OFX::eFilterBilinear : OFX::eFilterLanczos4 }) {
                for (int option = 0; option < 4; ++option) {
                    const Case cs = { filter, path, (option & 1) != 0, false, true, false };
                    const Plate& src = plates[option >> 1];
                    const std::string what = std::string("rendered path, motion blur 10") + (whole ? " by whole pixels, " : ", ") +
                                             pathName(path) + " " + filterName(filter) +
                                             ", Black Outside " + std::to_string(option & 1) + ( (option >> 1) ? ", special plate" : "" );
                    std::unique_ptr<Processor> gp = processorOf(cs, false);
                    gp->setRenderWindow( blurWin, OfxPointD{ 1., 1. } );
                    gp->setValues(H.data(), nullptr, H.size(), cs.blackOutside, 10., 1.);
                    check(gp->renderedPath() == OFX::eFilterDownscaleNone, what + ": renders as None");
                    const std::vector<float> own = launchPath(cs, path, H, 10., src, blurWin);
#ifdef SX_TRANSFORM3X3_DEVICE
                    DeviceImage si(*gDev, src.bounds, src.data.data());
                    DeviceImage di(*gDev, blurWin, nullptr);
                    gp->setSrcImg( si.image.get() );
                    gp->setDstImg( di.image.get() );
                    OFX::transform3x3ProcessGPU(*gp, gArgs);
                    std::vector<float> g(di.bytes / sizeof(float));
                    gDev->read( di.buffer, di.bytes, g.data() );
#else
                    const std::vector<float> g = launchPath(cs, OFX::eFilterDownscaleNone, H, 10., src, blurWin);
#endif
                    long differs = 0;
                    for (std::size_t i = 0; i < g.size(); ++i) {
                        differs += !SxGPUCompare::closeFloat(g[i], own[i], ulps, ulps);
                    }
                    check(differs == 0, what + ": the GPU's render is the path's kernel's (" + std::to_string(differs) + " differ)");
                }
            }
        }
    }
#ifdef SX_TRANSFORM3X3_DEVICE
    // the entry point launches the kernel of the choice: with Impulse and Exact at 1/8, a pixel of None's kernel fits a
    // budget of 40 taps and one of Exact's doesn't, so that the cost cap would fail the render
    const std::vector<OFX::Matrix3x3> eighth(2, OFX::Matrix3x3(8., 0., 0., 0., 8., 0., 0., 0., 1.));
    const OfxRectI corner = { 0, 0, 12, 9 };
    for (double mb : { 0., 1. }) {
        const Case cs = { OFX::eFilterImpulse, OFX::eFilterDownscaleExact, false, false, true, false };
        DeviceImage si(*gDev, plates[0].bounds, plates[0].data.data());
        DeviceImage di(*gDev, corner, nullptr);
        std::unique_ptr<Processor> gp = processorOf(cs, false);
        gp->setSrcImg( si.image.get() );
        gp->setDstImg( di.image.get() );
        gp->setRenderWindow( corner, OfxPointD{ 1., 1. } );
        gp->setValues(eighth.data(), nullptr, (mb > 0.) ? 2 : 1, false, mb, 1.);
        bool launched = true;
        try {
            OFX::transform3x3ProcessGPU(*gp, gArgs, 40.);
        } catch (const OFX::Exception::Suite&) {
            launched = false;
        }
        check(launched, "rendered path: the entry launches None's kernel, motion blur " + std::to_string( (int)mb ));
    }
#endif
}

// the tie recogniser (Oracle::tie) on ties made on purpose: None Bilinear, Motion Blur 10, the bright plate (a case
// without ties of its own), the GPU's e^2 times 1 + 2^-5, which moves each target by at most 2^-5 N_max, 12.5
void
checkTieRecogniser()
{
    checkMotionBlur(kCases[0], 10., PlateKind::eBright, std::ldexp(1., -5));
}

#ifdef SX_TRANSFORM3X3_DEVICE
// the cases left out per path, after the device's known refusal of that path's motion blur kernel (knownRefusal), and
// its message
std::map<std::string, std::pair<int, std::string> > gRefused;
#endif

// run, the checks of a case (checkMotionBlur), or with _device, on the device's known refusal of the case's kernel,
// the case left out and counted (gRefused, and the refused cases of group, its group of strict checks if any), and on
// any other GPU error a failed check
template <typename Check>
void
runMotionBlur(const Case& cs,
              double mb,
              PlateKind plate,
              StrictXfail* group,
              Check run)
{
#ifdef SX_TRANSFORM3X3_DEVICE
    try {
        run();
    } catch (const OFX::GPUError& e) {
        if ( !knownRefusal( gDeviceName, e.what() ) ) {
            check(false, motionBlurName(cs, mb, plate) + ": " + e.what());

            return;
        }
        std::pair<int, std::string>& r = gRefused[pathName(cs.path)];
        ++r.first;
        r.second = e.what();
        if (group) {
            ++group->refused;
        }
    }
#else
    (void)cs;
    (void)mb;
    (void)plate;
    (void)group;
    run();
#endif
}

void checkMotionBlurs();

#ifdef SX_TRANSFORM3X3_DEVICE
// the kernels that a program defines, sorted: its lines that begin with OFXS_GPU_KERNEL(name)
std::vector<std::string>
kernelsOf(const OFX::GPUKernelSource& source)
{
    std::string text;
    check(OFX::GPUDetail::decompress(source.text, &text), "programs: the text decompresses");
    const std::string tag = "OFXS_GPU_KERNEL(";
    std::vector<std::string> names;
    for (std::size_t i = text.find(tag); i != std::string::npos; i = text.find(tag, i + 1)) {
        if ( (i == 0) || (text[i - 1] == '\n') ) {
            const std::size_t end = text.find(')', i);
            names.push_back( text.substr( i + tag.size(), end - i - tag.size() ) );
        }
    }
    std::sort( names.begin(), names.end() );

    return names;
}

// The render's programs (transform3x3Kernels, doc/gpu-filters.md Section 7.4): the program of each kernel that
// builds slowly holds it alone, and the small kernels share one, so that a render builds only what it launches
void
checkPrograms()
{
    const std::vector<std::string> smallKernels = { "ofxsGPUCopyMaskMix", "ofxsGPUFilter1D", "ofxsGPUGather2D",
                                                    "ofxsGPUProbeSubnormals", "ofxsGPUTransformNone",
                                                    "ofxsGPUTransformPixelMap" };
    for (const std::string& k : smallKernels) {
        check(kernelsOf( OFX::transform3x3Kernels( k.c_str() ) ) == smallKernels,
              "programs: " + k + " with the small kernels");
    }
    for (const char* k : { "ofxsGPUTransformSuper", "ofxsGPUTransformExact", "ofxsGPUTransformFeline",
                           "ofxsGPUTransformMotionBlurNone", "ofxsGPUTransformMotionBlurSuper",
                           "ofxsGPUTransformMotionBlurExact", "ofxsGPUTransformMotionBlurFeline" }) {
        check(kernelsOf( OFX::transform3x3Kernels(k) ) == std::vector<std::string>{ k },
              std::string("programs: ") + k + " alone in its program");
    }
    // a name that no program has (Rows' kernel, which Transform3x3 never launches) is an error, not the small program
    bool refused = false;
    try {
        OFX::transform3x3Kernels("ofxsGPUTransformRows");
    } catch (const OFX::GPUError&) {
        refused = true;
    }
    check(refused, "programs: no program for ofxsGPUTransformRows, a GPUError");
}
#endif

#ifdef SX_TRANSFORM3X3_DEVICE
// the transforms of --bands and --frames, on a source of W x H pixels, and the output's window
struct View
{
    const char* name;
    OFX::Matrix3x3 H;
    OfxRectI win;
};

std::vector<View>
timedViews(double W,
           double Hh)
{
    // scaled down by k, the source's centre at the window's
    const auto scaled = [&](double k, double degrees) {
        return rotation(degrees, 0., 0., 0.5 * W, 0.5 * Hh) * OFX::Matrix3x3(k, 0., 0., 0., k, 0., 0., 0., 1.);
    };
    const auto output = [&](double k) { return OfxRectI{ 0, 0, (int)std::ceil(W / k), (int)std::ceil(Hh / k) }; };

    return {
        { "1/4", scaled(4., 17.), output(4.) },
        { "1/40", scaled(40., 30.), output(40.) },
        { "1/64", scaled(64., 0.), output(64.) },
        // w = 0.02 + 0.005 y, and a horizon across the frame
        { "keystone", OFX::Matrix3x3(1., 0., 0., 0., 1., 0., 0., 0.005, 0.02), output(1.) },
        { "horizon", OFX::Matrix3x3(1., 0., 0., 0., 1., 0., 0.0002, 0.001, -0.3), output(1.) },
        { "1/64 rotated", scaled(64., 30.), output(64.) },
        { "1/300 rotated", scaled(300., 30.), output(300.) },
    };
}

// --frames: whole frames, the processor's CPU render on every thread against the GPU's launches of the plan without the
// limit of one pixel's taps: what the limit sends to the CPU, and the same transforms with cheaper filters
void
timeFrames()
{
    const unsigned threads = (std::max)(1u, std::thread::hardware_concurrency());
    struct Frame
    {
        int view;
        OFX::FilterDownscaleEnum path;
        OFX::FilterEnum filter;
    };
    const Frame frames[] = {
        { 3, OFX::eFilterDownscaleExact, OFX::eFilterLanczos6 }, { 3, OFX::eFilterDownscaleExact, OFX::eFilterKeys },
        { 2, OFX::eFilterDownscaleExact, OFX::eFilterLanczos6 }, { 5, OFX::eFilterDownscaleExact, OFX::eFilterLanczos6 },
        { 4, OFX::eFilterDownscaleExact, OFX::eFilterLanczos6 },
        { 3, OFX::eFilterDownscaleSupersampling, OFX::eFilterBox }, { 4, OFX::eFilterDownscaleSupersampling, OFX::eFilterBox },
        { 6, OFX::eFilterDownscaleSupersampling, OFX::eFilterBox },
    };
    for (int size : { 1, 2 }) {
        const double W = 1920. * size, Hh = 1080. * size;
        Plate src( OfxRectI{ 0, 0, 1920 * size, 1080 * size } );
        fill(src, Content::eNoisy, 13u);
        DeviceImage si(*gDev, src.bounds, src.data.data());
        const OFX::GPUImage s( si.image.get() );
        const std::vector<View> views = timedViews(W, Hh);
        for (const Frame& f : frames) {
            const View& v = views[f.view];
            const Case cs = { f.filter, f.path, false, false, false, false };
            const std::vector<OFX::Matrix3x3> H(1, v.H);
            Plate cpu(v.win);
            double cpuMs = HUGE_VAL, gpuMs = HUGE_VAL, longest = 0.;
            SxMock::setThreads(threads);
            for (int run = 0; run < 3; ++run) {
                std::unique_ptr<Processor> proc = processorOf(cs, false);
                const auto t0 = std::chrono::steady_clock::now();
                cpuRender(*proc, H, 0., cs.blackOutside, 1., src.image.get(), cpu.image.get(), v.win);
                cpuMs = (std::min)( cpuMs, 1e3 * std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() );
            }
            SxMock::setThreads(0);
            DeviceImage di(*gDev, v.win, nullptr);
            const OFX::GPUImage d( di.image.get() );
            OfxsGPUTransformParams p = OFX::ofxsGPUTransformParamsOf(src.image.get(), s.desc(), d.desc(), v.H, v.win, f.filter,
                                                                      false, false, false, f.path, Case::kMode, true);
            double serialTaps = 0.;
            for (int y = v.win.y1; y < v.win.y2; ++y) {
                double row = 0.;
                OFX::ofxsGPUTransformRowPixelTaps(p, f.path, v.H, y, v.win.x1, v.win.x2, &row);
                serialTaps = (std::max)(serialTaps, row);
            }
            std::vector<OfxRectI> bands;
            check( OFX::ofxsGPUTransformBands(p, f.path, v.H, v.win, OFX::kOfxsGPULaunchTapBudget, &bands, HUGE_VAL),
                   std::string(v.name) + ": a plan" );
            // the whole frame, as transform3x3ProcessGPU launches it, then each band on its own
            for (int run = 0; run < 3; ++run) {
                const auto t0 = std::chrono::steady_clock::now();
                {
                    OFX::GPURender r = SxGPU::gpuRender(gDev->api(), gArgs);
                    for (const OfxRectI& b : bands) {
                        r.launch(OFX::transform3x3Kernels( pathKernel(f.path) ), pathKernel(f.path), p, { s, OFX::ofxsGPUOutput(d) }, b);
                        r.endGroup();
                    }
                }
                std::vector<float> g(di.bytes / sizeof(float));
                gDev->read( di.buffer, di.bytes, g.data() );
                gpuMs = (std::min)( gpuMs, 1e3 * std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() );
            }
            for (const OfxRectI& b : bands) {
                const auto t0 = std::chrono::steady_clock::now();
                {
                    OFX::GPURender r = SxGPU::gpuRender(gDev->api(), gArgs);
                    r.launch(OFX::transform3x3Kernels( pathKernel(f.path) ), pathKernel(f.path), p, { s, OFX::ofxsGPUOutput(d) }, b);
                }
                float first[4];
                gDev->read( di.buffer, sizeof(first), first );
                longest = (std::max)( longest, 1e3 * std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() );
            }
            std::printf("frame | %.0f x %.0f | %s, %s, %s | CPU %.1f ms on %u threads | GPU %.1f ms in %zu bands, the longest "
                        "%.1f ms | serial taps %.3g%s\n", W, Hh, pathName(f.path), filterName(f.filter), v.name, cpuMs, threads, gpuMs,
                        bands.size(), longest, serialTaps, (serialTaps > OFX::kOfxsGPULaunchSerialTaps) ? ", the cost cap" : "");
            std::fflush(stdout);
        }
    }
}

// --bands: the longest launches of the plans (Section 7.3), on sources of 1920 x 1080 and 3840 x 2160, for each path,
// without and with motion blur, each filter, without and with Clamp: of each plan, the 4 bands whose pixels read the
// most taps and 4 others spread over the window, each timed alone (the shorter of two launches, read back). maxSerialTaps is
// the limit of one pixel's taps, and sizes 1 for the smaller source only
void
timeBands(double maxSerialTaps,
          int sizes)
{
    struct Longest
    {
        double ms = 0.;
        std::string what;
        int capped = 0, plans = 0;
    };
    for (int size = 1; size <= sizes; ++size) {
        const double W = 1920. * size, Hh = 1080. * size;
        Plate src( OfxRectI{ 0, 0, 1920 * size, 1080 * size } );
        fill(src, Content::eNoisy, 13u);
        DeviceImage si(*gDev, src.bounds, src.data.data());
        const OFX::GPUImage s( si.image.get() );
        std::vector<View> views = timedViews(W, Hh);
        views.resize(5); // (the others are --frames')
        for (OFX::FilterDownscaleEnum path : { OFX::eFilterDownscaleNone, OFX::eFilterDownscaleSupersampling,
                                               OFX::eFilterDownscaleExact, OFX::eFilterDownscaleFeline }) {
            for (bool blur : { false, true }) {
                Longest all[2];
                for (int f = 0; f < 13; ++f) {
                    const OFX::FilterEnum filter = (OFX::FilterEnum)f;
                    for (int clamp = 0; clamp < 2; ++clamp) {
                        Longest longest;
                        for (const View& v : views) {
                            // the shutter: the view, moved by up to (20, 10) output pixels
                            std::vector<OFX::Matrix3x3> H(blur ? 100 : 1, v.H);
                            for (std::size_t i = 1; i < H.size(); ++i) {
                                const double t = i / (double)(H.size() - 1);
                                H[i] = v.H * OFX::Matrix3x3(1., 0., 20. * t, 0., 1., 10. * t, 0., 0., 1.);
                            }
                            DeviceImage di(*gDev, v.win, nullptr);
                            const OFX::GPUImage d( di.image.get() );
                            const OfxsGPUTransformParams p =
                                OFX::ofxsGPUTransformParamsOf(src.image.get(), s.desc(), d.desc(), H[0], v.win, filter, false,
                                                              clamp != 0, false, path, Case::kMode, true);
                            OfxsGPUMotionBlurParams mb;
                            const int samples = blur ? OFX::ofxsGPUTransformMotionBlurSet(mb, p, H.size(), 100., path) : 0;
                            int batch = 1;
                            std::vector<OfxRectI> bands;
                            const bool fits = blur ? OFX::ofxsGPUTransformMotionBlurBands(p, path, H.data(), H.size(), v.win, samples,
                                                                                          OFX::kOfxsGPULaunchTapBudget, &batch, &bands,
                                                                                          maxSerialTaps) :
                                              OFX::ofxsGPUTransformBands(p, path, H[0], v.win, OFX::kOfxsGPULaunchTapBudget, &bands,
                                                                         maxSerialTaps);
                            ++longest.plans;
                            if (!fits) {
                                ++longest.capped;
                                continue;
                            }
                            std::vector<std::pair<double, std::size_t> > order;
                            for (std::size_t i = 0; i < bands.size(); ++i) {
                                const OfxRectI& b = bands[i];
                                double serialTaps = 0.;
                                OFX::ofxsGPUTransformBlockPixelTaps(p, path, H[0], b.y1, b.y2, b.x1, b.x2, &serialTaps);
                                order.push_back( { -serialTaps, i } );
                            }
                            std::vector<double> serials; // of one pixel in one launch
                            for (const auto& o : order) {
                                serials.push_back(-o.first * batch);
                            }
                            std::stable_sort( order.begin(), order.end() );
                            std::vector<std::size_t> picked;
                            for (std::size_t i = 0; i < 4; ++i) {
                                picked.push_back( order[(std::min)( i, order.size() - 1 )].second );
                                picked.push_back( (2 * i + 1) * bands.size() / 8 );
                            }
                            std::sort( picked.begin(), picked.end() );
                            picked.erase( std::unique( picked.begin(), picked.end() ), picked.end() );
                            const std::vector<OfxsGPUTransformMatrix> table =
                                OFX::ofxsGPUTransformMotionBlurTable(H.data(), blur ? H.size() : 0, v.win.x1, v.win.y1, src.bounds,
                                                                     filter, path, true, false);
                            for (std::size_t i : picked) {
                                double ms = HUGE_VAL;
                                for (int run = 0; run < 2; ++run) {
                                    const auto t0 = std::chrono::steady_clock::now();
                                    {
                                        OFX::GPURender r = SxGPU::gpuRender(gDev->api(), gArgs);
                                        if (blur) {
                                            mb.batch = batch;
                                            const OFX::GPUBuffer matrices = r.upload( table.data(), table.size() );
                                            OFX::transform3x3MotionBlurLaunches(r, mb, s, d, matrices, { bands[i] }, batch);
                                        } else {
                                            OfxsGPUTransformParams q = p;
                                            r.launch(OFX::transform3x3Kernels( pathKernel(path) ), pathKernel(path), q,
                                                     { s, OFX::ofxsGPUOutput(d) }, bands[i]);
                                        }
                                    }
                                    float first[4];
                                    gDev->read( di.buffer, sizeof(first), first );
                                    ms = (std::min)( ms, 1e3 * std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() );
                                }
                                if (ms > longest.ms) {
                                    longest.ms = ms;
                                    longest.what = std::string(filterName(filter)) + ", " + v.name + ", " + std::to_string( bands.size() ) +
                                                   " bands" + ( blur ? ", batch " + std::to_string(batch) : std::string() ) +
                                                   ", serial taps " + std::to_string( (long)serials[i] );
                                }
                            }
                        }
                        std::printf("bands | %.0f x %.0f | %s%s | %s%s | %.1f ms | %s | %d of %d plans capped\n", W, Hh, pathName(path),
                                    blur ? ", motion blur" : "", filterName(filter), clamp ? ", Clamp" : "", longest.ms,
                                    longest.what.c_str(), longest.capped, longest.plans);
                        std::fflush(stdout);
                        Longest& a = all[clamp];
                        a.capped += longest.capped;
                        a.plans += longest.plans;
                        if (longest.ms > a.ms) {
                            a.ms = longest.ms;
                            a.what = longest.what;
                        }
                    }
                }
                for (int clamp = 0; clamp < 2; ++clamp) {
                    std::printf("longest | %.0f x %.0f | %s%s%s | %.1f ms | %s | %d of %d plans capped\n", W, Hh, pathName(path),
                                blur ? ", motion blur" : "", clamp ? ", Clamp" : "", all[clamp].ms, all[clamp].what.c_str(),
                                all[clamp].capped, all[clamp].plans);
                }
            }
        }
    }
}
#endif

void
runChecks()
{
    checkLocalSize();
    checkKnownRefusal();
    checkBands();
    checkPixelMap();
#ifdef SX_TRANSFORM3X3_DEVICE
    checkEntry();
    checkOneGroup();
#endif
    checkFelineRotations();
    checkRenderedPath();
    checkMotionBlurs();
}

// the motion blur's cases, the tie recogniser, the expected failures of the strict checks and the twins' counts
void
checkMotionBlurs()
{
    for (const Case& cs : kCases) {
        for (double mb : { 1., 10., 100. }) {
            for (PlateKind plate : { PlateKind::eLDR, PlateKind::eHDR, PlateKind::eSpecial, PlateKind::eBright }) {
                // at Motion Blur 100, neither the plate of special values (its samples are those of 10, 1333 per
                // pixel) nor the bright one (every target is far below N_min, as on the low range)
                if ( (mb >= 100.) && ( (plate == PlateKind::eSpecial) || (plate == PlateKind::eBright) ) ) {
                    continue;
                }
                runMotionBlur(cs, mb, plate, strictXfailOf(cs, mb, plate), [&]() { checkMotionBlur(cs, mb, plate); });
            }
        }
    }
    runMotionBlur(kCases[0], 10., PlateKind::eBright, nullptr, [&]() { checkTieRecogniser(); });
#ifdef SX_TRANSFORM3X3_DEVICE
    for (const auto& r : gRefused) {
        std::printf("REFUSED: the motion blur of %s on %s: %s (a known limit of this device: its %d cases are left "
                    "out)\n", r.first.c_str(), gDeviceName.c_str(), r.second.second.c_str(), r.second.first);
    }
#endif
    // the strict checks that are expected failures: each group of cases must fail, so that a change which removes the
    // known difference shows (and its bound is lowered); a group with cases that the device refused is only reported,
    // since the refused cases may be those that fail
    static const double kMotionBlurs[3] = { 1., 10., 100. };
    for (int m = 0; m < 3; ++m) {
        for (int p = -1; p < kPlates; ++p) {
            const StrictXfail& x = (p < 0) ? gFelineStrictXfail[m] : gStrictXfail[m][p];
            if (x.cases == 0) {
                continue;
            }
            char what[128];
            std::snprintf(what, sizeof(what), "motion blur %g, %s, strict, %d cases", kMotionBlurs[m],
                          (p < 0) ? "Feline on the special plate" : plateName( (PlateKind)p ), x.cases);
            if (x.refused > 0) {
                std::printf("XFAIL: %s (%d refused): %ld outputs past R12 of the CPU's (expected failure, not checked)\n",
                            what, x.refused, x.past);
                continue;
            }
            std::printf("XFAIL: %s: %ld outputs past R12 of the CPU's (expected failure)\n", what, x.past);
            check(x.past > 0, std::string(what) + ": expected to fail, but every output is within R12 of the CPU's");
        }
    }
    std::printf("motion blur twins: %ld of %ld outputs at another count; the most of one case (and the largest move of "
                "a target that a tie needs), Motion Blur 1, 10, 100:", gTies, gOutputs);
    for (int p = 0; p < kPlates; ++p) {
        std::printf( " %s %ld (%.3g) %ld (%.3g) %ld (%.3g);", plateName( (PlateKind)p ), gTiesMax[0][p], gDistanceMax[0][p],
                     gTiesMax[1][p], gDistanceMax[1][p], gTiesMax[2][p], gDistanceMax[2][p] );
    }
    std::printf("\nFeline on the special plate: at most %ld outputs of another class and %ld of their class past R12 in a "
                "case; the largest deviation within the 1e20 floor: %.3g of 1e20\n", gFelineClassMax, gFelineValueMax,
                gHugeDeviation);
}
} // namespace

int
main(int argc,
     char** argv)
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    // the processors' abort(), which the fake host doesn't have
    static OfxImageEffectSuiteV1 es = *OFX::Private::gEffectSuite;
    es.abort = [](OfxImageEffectHandle) { return 0; };
    OFX::Private::gEffectSuite = &es;
    gMock.reset( new SxMock::Effect(&host) );
    gEffect.reset( new BareEffect( gMock->handle() ) );
#ifdef SX_TRANSFORM3X3_DEVICE
    const auto noDevice = [](const std::string& why) {
        const char* require = std::getenv("SX_GPU_REQUIRE_DEVICE");
        if ( require && (std::string(require) == "1") ) {
            std::printf("FAIL: no GPU device, and SX_GPU_REQUIRE_DEVICE=1: %s\n", why.c_str());

            return 1;
        }
        if (SxCheck::gFailures > 0) {
            // the checks made before the device (Transform3x3GPUApis()'s) failed: no "SKIPPED: ", whose match ctest
            // takes for a skip whatever the exit status (SKIP_REGULAR_EXPRESSION)
            std::printf("FAIL: no GPU device (%s), after %d failed checks\n", why.c_str(), SxCheck::gFailures);

            return 1;
        }
        std::printf("SKIPPED: %s\n", why.c_str());

        return 0;
    };
    {
        // Transform3x3GPUApis(), the one set that a plug-in version gives to ofxsGPUDescribe() and to its instances'
        // GPU decision, which needs no device (so that it runs where the device test skips): OpenCL, Metal and CUDA,
        // those of them that the build has
        const OFX::GPUApiSet apis = OFX::Transform3x3GPUApis();
        const OFX::GPUApiSet built = OFX::ofxsGPUAvailable( OFX::GPUApiSet{ OFX::GPUApiEnum::eGPUApiOpenCL,
                                                                            OFX::GPUApiEnum::eGPUApiMetal } );
        SxCheck::check(apis.contains(OFX::GPUApiEnum::eGPUApiOpenCL) == built.contains(OFX::GPUApiEnum::eGPUApiOpenCL),
                       "Transform3x3GPUApis() has OpenCL where the build has it");
        SxCheck::check(apis.contains(OFX::GPUApiEnum::eGPUApiMetal) == built.contains(OFX::GPUApiEnum::eGPUApiMetal),
                       "Transform3x3GPUApis() has Metal where the build has it");
        for (const char* k : { "ofxsGPUTransformNone", "ofxsGPUTransformSuper", "ofxsGPUTransformExact",
                               "ofxsGPUTransformFeline", "ofxsGPUTransformMotionBlurNone",
                               "ofxsGPUTransformMotionBlurSuper", "ofxsGPUTransformMotionBlurExact",
                               "ofxsGPUTransformMotionBlurFeline" }) {
            const OFX::GPUKernelBinaries* const b = OFX::transform3x3Kernels(k).binaries;
            SxCheck::check(apis.contains(OFX::GPUApiEnum::eGPUApiCUDA) == (b && b->cuda.words),
                           std::string("Transform3x3GPUApis() has CUDA exactly where the build embeds ") + k + " for CUDA");
#ifdef SX_TRANSFORM3X3_PTX
            // what the driver gets is the PTX file that SupportExtPTXCheck.cmake checked, byte for byte
            const std::string kernel = std::string(k).substr( std::string("ofxsGPUTransform").size() );
            std::ifstream f(SX_TRANSFORM3X3_PTX + (kernel == "None" ? std::string() : kernel) + ".ptx", std::ios::binary);
            const std::string file{ std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>() };
            std::string ptx;
            SxCheck::check( b && OFX::GPUDetail::decompress(b->cuda, &ptx) && (ptx == file) &&
                            (ptx.find("\n.address_size 64\n") != std::string::npos) &&
                            (ptx.find(std::string(".entry ") + k + "(") != std::string::npos),
                            std::string(k) + "'s PTX is embedded whole" );
#endif
        }
#ifdef SX_TRANSFORM3X3_CUDA
        SxCheck::check(apis.contains(OFX::GPUApiEnum::eGPUApiCUDA), "Transform3x3GPUApis() has CUDA with GPU_CUDA");
#else
        SxCheck::check(!apis.contains(OFX::GPUApiEnum::eGPUApiCUDA), "Transform3x3GPUApis() has no CUDA without GPU_CUDA");
#endif
        checkPrograms();
        // the describe declares exactly that set
        SxMock::Effect d(NULL);
        OFX::ImageEffectDescriptor desc( d.handle() );
        OFX::ofxsGPUDescribe(desc, apis);
        const std::vector<std::string> yes{ "true" };
        SxCheck::check( apis.contains(OFX::GPUApiEnum::eGPUApiOpenCL) == (d.props.s[kOfxImageEffectPropOpenCLRenderSupported] == yes) &&
                        apis.contains(OFX::GPUApiEnum::eGPUApiMetal) == (d.props.s[kOfxImageEffectPropMetalRenderSupported] == yes) &&
                        apis.contains(OFX::GPUApiEnum::eGPUApiCUDA) == (d.props.s[kOfxImageEffectPropCudaRenderSupported] == yes) &&
                        apis.contains(OFX::GPUApiEnum::eGPUApiCUDA) == (d.props.s[kOfxImageEffectPropCudaStreamSupported] == yes),
                        "ofxsGPUDescribe(desc, Transform3x3GPUApis()) declares that set" );
    }
    std::string why;
    std::unique_ptr<SxGPU::Device> dev = SxGPU::openDevice(&why);
    if (!dev) {
        return noDevice(why);
    }
    OFX::ofxsGPULoad();
    {
        // the plug-in's describe, which declares the device's API (ofxsGPUApiFromArgs)
        SxMock::Effect d(NULL);
        OFX::ImageEffectDescriptor desc( d.handle() );
        OFX::ofxsGPUDescribe( desc, OFX::GPUApiSet{ dev->api() } );
    }
    gDev = dev.get();
    gArgs = SxGPU::renderArgs( *dev, dev->queue() );
    try {
        OFX::GPURender r = SxGPU::gpuRender(dev->api(), gArgs);
        gDeviceName = r.deviceName();
        std::printf( "device: %s\n", gDeviceName.c_str() );
    } catch (const OFX::GPUError& e) {
        OFX::ofxsGPUUnload();

        return noDevice( std::string("the layer refuses the device: ") + e.what() );
    }
#endif
    const auto t0 = std::chrono::steady_clock::now();
#ifdef SX_TRANSFORM3X3_DEVICE
    try {
        if ( (argc > 1) && !std::strcmp(argv[1], "--bands") ) {
            // --bands [the limit of one pixel's taps [1: the smaller source only]]
            timeBands( (argc > 2) ? std::atof(argv[2]) : OFX::kOfxsGPULaunchSerialTaps, (argc > 3) ? std::atoi(argv[3]) : 2 );
        } else if ( (argc > 1) && !std::strcmp(argv[1], "--frames") ) {
            timeFrames();
        } else {
            runChecks();
        }
    } catch (const OFX::GPUError& e) {
        // a check that a GPU error ended is a failed check, not an abort
        check(false, std::string("a GPU error ended the checks: ") + e.what());
    }
#else
    (void)argc;
    (void)argv;
    runChecks();
#endif
    std::printf( "time | %.1f s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() );
#ifdef SX_TRANSFORM3X3_DEVICE
    gEffect.reset();
    OFX::ofxsGPUUnload();
#endif

    return SxCheck::summary("gpu transform3x3");
}
