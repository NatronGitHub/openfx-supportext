// functional_filter_dispatch: ofxsFilterDispatch() (ofxsFilter.h, #303) calls the render of the filter and
// Clamp that the plug-ins' hand-written switches chose before it, for each filter set:
// - the filter as given, Impulse to Sinc4, with eFilterSetSinc (Transform3x3Plugin);
// - Cubic for Lanczos4, Lanczos6 and Sinc4 with eFilterSetCubic (Distortion and GodRays in openfx-misc,
//   whose Filter list doesn't have them);
// - Clamp only for the filters whose kernel may give values outside the source range, the ones marked (*)
//   in the Filter list: the others' kernels render without it, as before (a render's other stages, such
//   as the Keys stage of Fast Prefiltering, take the plug-in's Clamp themselves, see ofxsFilterUsesClamp);
// - nothing for a value outside FilterEnum, and the dispatch reports it (it returns false, true otherwise):
//   the plug-in then fails the render (#306, functional_transform3x3_roi). ofxsFilterIsValid, which the
//   plug-in checks before casting its Filter param's int to FilterEnum, holds for Impulse to Sinc4 only, and
//   ofxsFilterDownscaleIsValid (#312), for its Downscale Filtering param, for Supersampling to None only.
// Why: the renders that the dispatch selects are bit for bit those of the switches only if it selects the
// same (filter, Clamp) for every value; a mismatch renders another filter, or with Clamp where the
// released plug-ins render without it. ofxsFilter.h is header-only: no component, only the Support library.
//
// It also checks ofxsFilterSincAxis(), the taps and weights of one axis of the sinc-based filters (Lanczos4,
// Lanczos6, Sinc4), which the per-pixel and the two-pass renders share:
// - the weights at a few positions d, against the closed-form kernel (sin(pi x) / (pi x), times
//   sin(pi x / a) / (pi x / a) for Lanczos a), divided by their sum, and their sum, 1;
// - the returned d, and the taps c - R + 1 ... c + R, clamped to [lo, hi) without Black Outside;
// - near the int range limits, with Black Outside, the taps clamped to INT_MIN and INT_MAX.
// Why: since both renders call it, transform3x3_paths, which compares them within a few ulp, no longer checks its
// weights; a wrong weight that is exact at d = 0 and 1 passes every render test but prefilter_feline's.
//
// And the weights of the (B, C) cubic filters (Keys ... Notch, ofxsFilterBCWeights), which every render with them
// shares, against their kernel within 1e-14, exactly 0 at the distance 2, and exactly 0 and 1 at d = 0 and 1 for
// Keys, Simon and Rifman; and the public 1D and 2D filters (ofxsFilterKeys ... ofxsFilterNotch, ofxsFilterKeys2D
// ... ofxsFilterNotch2D) against the kernel's weighted sums, with and without Clamp; and that infinite samples never
// make a NaN in them, in the per-pixel separable sum and in the two-pass axis (the limit of the sum, every infinite
// sample a huge value), while a NaN sample still gives NaN.
//
// And the weights that are computed faster than from their formula (#427), against that formula:
// - ofxsFilterSincWeights (the plain interpolation), from one sine and cosine per axis:
//   within 1e-15 of the normalised ofxsFilterKernel at 999 positions d, and exactly 1 and 0 at d = 0 and 1;
// - Exact's widened sinc taps (ofxsFilterPrefilterTaps), whose sines are rotated from tap to tap: within 1e-15
//   of the normalised ofxsFilterKernel for widths 1 to 64, and exactly 0 at the nonzero integer distances
//   (#317), so that an axis that is not scaled down copies its pixels at a pixel centre;
// - Feline's discrete Gaussian (ofxsFilterFelineGaussCompute, a sampled Gaussian whose width Newton's method
//   finds): for variances from 1e-300 to 40, finite, positive, symmetric, summing to 1, sampled from a Gaussian,
//   of variance v within 1e-13, and attenuating the frequencies of a downscale as the continuous Gaussian does.
// Why: these come out of the render tests' tolerances; a weight that drifts, or an exact zero that is lost,
// changes rendered pixels without failing them.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "SxCheck.h"

#include "ofxsFilter.h"
#include "ofxsTransform3x3Processor.h" // Transform3x3AxisOf

namespace {

// the hint of a filter's option (the second of the kFilter* macro's three strings)
const char*
hint(const char*,
     const char* h,
     const char*)
{
    return h;
}

const char* const kHints[] = {
    hint(kFilterImpulse), hint(kFilterBox), hint(kFilterBilinear), hint(kFilterCubic), hint(kFilterKeys),
    hint(kFilterSimon), hint(kFilterRifman), hint(kFilterMitchell), hint(kFilterParzen), hint(kFilterNotch),
    hint(kFilterLanczos4), hint(kFilterLanczos6), hint(kFilterSinc4)
};

void
check(bool ok,
      const char* what,
      int filter,
      bool clamp)
{
    if ( !SxCheck::count(ok) ) {
        std::printf("FAIL: %s (filter %d, clamp %d)\n", what, filter, (int)clamp);
    }
}

template <OFX::FilterSetEnum filterSet>
void
testSet()
{
    for (int f = OFX::eFilterImpulse; f <= OFX::eFilterSinc4; ++f) {
        for (int cl = 0; cl < 2; ++cl) {
            int calls = 0;
            int gotFilter = -1;
            bool gotClamp = false;
            const bool called = OFX::ofxsFilterDispatch<filterSet>( (OFX::FilterEnum)f, (bool)cl, [&](auto ft, auto ct) {
                // the tags are constant expressions, as the processors' template arguments
                constexpr OFX::FilterEnum F = decltype(ft)::value;
                constexpr bool C = decltype(ct)::value;
                static_assert(!C || OFX::ofxsFilterUsesClamp(F), "Clamp is only instantiated for the filters that use it");
                ++calls;
                gotFilter = F;
                gotClamp = C;
            } );
            const bool sinc = f >= OFX::eFilterLanczos4;
            const int expFilter = (filterSet == OFX::eFilterSetCubic && sinc) ? (int)OFX::eFilterCubic : f;
            const bool expClamp = cl && OFX::ofxsFilterUsesClamp( (OFX::FilterEnum)expFilter );
            check(calls == 1, "one call", f, cl);
            check(called, "returns true", f, cl);
            check(gotFilter == expFilter, filterSet == OFX::eFilterSetCubic ? "filter (cubic set)" : "filter (sinc set)", f, cl);
            check(gotClamp == expClamp, "clamp", f, cl);
        }
    }
    int calls = 0;
    const bool called = OFX::ofxsFilterDispatch<filterSet>( (OFX::FilterEnum)(OFX::eFilterSinc4 + 1), true, [&](auto, auto) { ++calls; } );
    check(calls == 0, "no call outside FilterEnum", OFX::eFilterSinc4 + 1, true);
    check(!called, "returns false outside FilterEnum", OFX::eFilterSinc4 + 1, true);
}
// the closed-form 1D kernel of a sinc-based filter at x (not an integer), independent of ofxsFilterKernel
double
closedForm(OFX::FilterEnum filter,
           double x)
{
    const double a = (filter == OFX::eFilterLanczos6) ? 3. : 2.;
    if ( !(std::abs(x) < a) ) {
        return 0.;
    }
    const double px = OFXS_PI * x;
    const double sinc = std::sin(px) / px;

    return (filter == OFX::eFilterSinc4) ? sinc : sinc * std::sin(px / a) / (px / a);
}

template <OFX::FilterEnum filter>
void
testSincAxis()
{
    constexpr int R = OFX::ofxsFilterSincRadius(filter);
    // f = c + 0.5 + d, c = 10, in the bounds [0, 64)
    for (double d : { 0.25, 0.5, 0.8 }) {
        const double f = 10.5 + d;
        int tap[2 * R];
        double w[2 * R];
        const double got = OFX::ofxsFilterSincAxis<filter>(f, 0, 64, false, tap, w);
        check(std::abs(got - d) < 1e-15, "sinc axis: d", filter, false);
        double ref[2 * R];
        double refSum = 0.;
        for (int k = 0; k < 2 * R; ++k) {
            ref[k] = closedForm(filter, (f - 10.5) - (k - (R - 1)));
            refSum += ref[k];
        }
        double sum = 0.;
        bool same = true;
        bool taps = true;
        for (int k = 0; k < 2 * R; ++k) {
            same = same && std::abs(w[k] - ref[k] / refSum) < 1e-14;
            sum += w[k];
            taps = taps && tap[k] == 10 + k - (R - 1);
        }
        check(same, "sinc axis: the closed-form weights", filter, false);
        check(std::abs(sum - 1.) < 1e-14, "sinc axis: the weights sum to 1", filter, false);
        check(taps, "sinc axis: the taps c - R + 1 ... c + R", filter, false);
    }
    // the taps at the edges of the bounds [0, 64): clamped without Black Outside, not with it
    for (bool blackOutside : { false, true }) {
        int tap[2 * R];
        double w[2 * R];
        OFX::ofxsFilterSincAxis<filter>(0.25, 0, 64, blackOutside, tap, w); // c = -1
        bool ok = true;
        for (int k = 0; k < 2 * R; ++k) {
            const int t = -1 + k - (R - 1);
            ok = ok && tap[k] == (blackOutside ? t : (std::max)(t, 0));
        }
        OFX::ofxsFilterSincAxis<filter>(63.75, 0, 64, blackOutside, tap, w); // c = 63
        for (int k = 0; k < 2 * R; ++k) {
            const int t = 63 + k - (R - 1);
            ok = ok && tap[k] == (blackOutside ? t : (std::min)(t, 63));
        }
        check(ok, blackOutside ? "sinc axis: the taps at the edges, Black Outside" : "sinc axis: the taps clamped to the bounds",
              filter, blackOutside);
    }
    // near the int range limits (ofxsFloorToPixel clamps c to [INT_MIN + 1, INT_MAX - 2]), with Black Outside:
    // the taps beyond are clamped to the int range, outside any image
    {
        int tap[2 * R];
        double w[2 * R];
        OFX::ofxsFilterSincAxis<filter>(1e300, 0, 64, true, tap, w);
        bool ok = true;
        for (int k = 0; k < 2 * R; ++k) {
            const long long t = (long long)(INT_MAX - 2) + k - (R - 1);
            ok = ok && tap[k] == (int)(std::min)(t, (long long)INT_MAX);
        }
        OFX::ofxsFilterSincAxis<filter>(-1e300, 0, 64, true, tap, w);
        for (int k = 0; k < 2 * R; ++k) {
            const long long t = (long long)(INT_MIN + 1) + k - (R - 1);
            ok = ok && tap[k] == (int)(std::max)(t, (long long)INT_MIN);
        }
        check(ok, "sinc axis: the taps clamped to the int range", filter, true);
    }
}

// the weights from ofxsFilterKernel at the distances x[k], normalised
template <int n>
void
kernelWeights(OFX::FilterEnum filter,
              const double* x,
              double* w)
{
    double sum = 0.;
    for (int k = 0; k < n; ++k) {
        w[k] = OFX::ofxsFilterKernel(filter, x[k]);
        sum += w[k];
    }
    for (int k = 0; k < n; ++k) {
        w[k] /= sum;
    }
}

// ofxsFilterSincWeights against the normalised kernel, and exact at d = 0 and 1
template <OFX::FilterEnum filter>
void
testSincWeights()
{
    constexpr int R = OFX::ofxsFilterSincRadius(filter);
    double worst = 0.;
    for (int i = 1; i < 1000; ++i) {
        const double d = i / 1000.;
        double w[2 * R];
        OFX::ofxsFilterSincWeights<filter>(d, w);
        double x[2 * R];
        for (int k = 0; k < 2 * R; ++k) {
            x[k] = d - (k - (R - 1));
        }
        double ref[2 * R];
        kernelWeights<2 * R>(filter, x, ref);
        for (int k = 0; k < 2 * R; ++k) {
            worst = (std::max)( worst, std::abs(w[k] - ref[k]) );
        }
    }
    check(worst <= 1e-15, "sinc weights: within 1e-15 of the kernel", filter, false);
    bool exact = true;
    for (double d : { 0., 1. }) {
        double w[2 * R];
        OFX::ofxsFilterSincWeights<filter>(d, w);
        for (int k = 0; k < 2 * R; ++k) {
            exact = exact && ( w[k] == ( (k == R - 1 + (int)d) ? 1. : 0. ) );
        }
    }
    check(exact, "sinc weights: exactly 1 and 0 at d = 0 and 1", filter, false);
}

// The 1D and 2D (B, C) cubic filters by name (ofxsFilterKeys ... ofxsFilterNotch, public since Natron 2.5.0)
typedef double (*BC1D)(double, double, double, double, double, bool);
typedef double (*BC2D)(double, double, double, double, double, double, double, double, double, double, double, double,
                       double, double, double, double, double, double, bool);

// x clamped to the range of a and b
double
clampTo(double x,
        double a,
        double b)
{
    return (std::max)( (std::min)(a, b), (std::min)( x, (std::max)(a, b) ) );
}

// ofxsFilterBCWeights, the weights of the (B, C) cubic filters' 4 taps that every path interpolates with, against
// the kernel (ofxsFilterKernel at the distances 1 + d, d, 1 - d, 2 - d); exactly 0 for the taps at the distance 2
// (c + 2 at d = 0, c - 1 at d = 1); exactly 0, 1, 0, 0 at d = 0 and 0, 0, 1, 0 at d = 1 for the interpolating ones
// (B = 0: Keys, Simon, Rifman), whose pixel centres are the pixels. And the public 1D and 2D filters f1 and f2
// against the kernel's weighted sums, with and without Clamp (which only the filters of ofxsFilterUsesClamp apply),
// on distinct samples, so that a swapped tap fails.
template <OFX::FilterEnum filter>
void
testBCWeights(double B,
              double C,
              BC1D f1,
              BC2D f2)
{
    // the (B, C) of the literature (Mitchell and Netravali), not the header's table
    check(OFX::ofxsFilterBCParamB(filter) == B && OFX::ofxsFilterBCParamC(filter) == C, "(B, C) parameters", filter, false);
    double worst = 0.;
    for (int i = 0; i <= 1000; ++i) {
        const double d = i / 1000.;
        double w[4];
        OFX::ofxsFilterBCWeights<filter>(d, w);
        const double x[4] = { 1. + d, d, 1. - d, 2. - d };
        for (int k = 0; k < 4; ++k) {
            worst = (std::max)( worst, std::abs( w[k] - OFX::ofxsFilterKernel(filter, x[k]) ) );
        }
    }
    // (the kernel's cubics in the distance x, evaluated near |x| = 1 and 2, lose a few bits to cancellation: up to
    // 4.1e-15 measured, with Rifman)
    check(worst <= 1e-14, "(B, C) weights: within 1e-14 of the kernel", filter, false);
    double w0[4], w1[4];
    OFX::ofxsFilterBCWeights<filter>(0., w0);
    OFX::ofxsFilterBCWeights<filter>(1., w1);
    check(w0[3] == 0. && w1[0] == 0., "(B, C) weights: exactly 0 at the distance 2", filter, false);
    if (B == 0.) {
        bool exact = true;
        for (int k = 0; k < 4; ++k) {
            exact = exact && ( w0[k] == ( (k == 1) ? 1. : 0. ) ) && ( w1[k] == ( (k == 2) ? 1. : 0. ) );
        }
        check(exact, "(B, C) weights: exactly 1 and 0 at d = 0 and 1", filter, false);
    }

    // the public filters; the second sample set overshoots, so that Clamp changes the result
    const double samples[2][4] = { { 0.3, -1.7, 2.9, 0.45 }, { 5., 0., 1., 5. } };
    // (the weights within 1e-14 of the kernel's, times samples up to 25 in magnitude, over 4 or 16 taps)
    const double tol1 = 1e-13, tol2 = 1e-12;
    bool ok1 = true, ok2 = true;
    for (const double (&I)[4] : samples) {
        for (double d : { 0., 0.137, 0.5, 0.81, 1. }) {
            const double x[4] = { 1. + d, d, 1. - d, 2. - d };
            for (bool clamp : { false, true }) {
                const bool clamps = clamp && OFX::ofxsFilterUsesClamp(filter);
                // 1D
                double e = 0.;
                for (int k = 0; k < 4; ++k) {
                    e += OFX::ofxsFilterKernel(filter, x[k]) * I[k];
                }
                if (clamps) {
                    e = clampTo(e, I[1], I[2]);
                }
                ok1 = ok1 && std::abs(f1(I[0], I[1], I[2], I[3], d, clamp) - e) <= tol1;
                // 2D at (d, 1 - d), on distinct rows (row j, tap i: I[i] * (j + 1) - I[j])
                const double dy = 1. - d;
                const double y[4] = { 1. + dy, dy, 1. - dy, 2. - dy };
                double P[4][4], row[4];
                for (int j = 0; j < 4; ++j) {
                    row[j] = 0.;
                    for (int i = 0; i < 4; ++i) {
                        P[j][i] = I[i] * (j + 1) - I[j];
                        row[j] += OFX::ofxsFilterKernel(filter, x[i]) * P[j][i];
                    }
                    if (clamps) {
                        row[j] = clampTo(row[j], P[j][1], P[j][2]);
                    }
                }
                double e2 = 0.;
                for (int j = 0; j < 4; ++j) {
                    e2 += OFX::ofxsFilterKernel(filter, y[j]) * row[j];
                }
                if (clamps) {
                    e2 = clampTo(e2, row[1], row[2]);
                }
                const double g2 = f2(P[0][0], P[0][1], P[0][2], P[0][3], P[1][0], P[1][1], P[1][2], P[1][3],
                                     P[2][0], P[2][1], P[2][2], P[2][3], P[3][0], P[3][1], P[3][2], P[3][3], d, dy, clamp);
                ok2 = ok2 && std::abs(g2 - e2) <= tol2;
            }
        }
    }
    check(ok1, "(B, C) 1D filter: the kernel's weighted sum", filter, false);
    check(ok2, "(B, C) 2D filter: the kernel's weighted sums, along x then y", filter, false);
}

// The limit of the weighted sum of v with the weights w, every infinite sample being the same huge value (the
// convention of ofxsNonFinite.h's MergeLimit): the net weight of +inf minus -inf decides the sign, and where it is 0
// the finite samples' sum is the result; NaN if a sample is NaN
double
limitSum(const double* w,
         const double* v,
         int n)
{
    double inf = 0., fin = 0.;
    for (int i = 0; i < n; ++i) {
        if ( std::isnan(v[i]) ) {
            return v[i];
        }
        if ( std::isinf(v[i]) ) {
            inf += (v[i] > 0.) ? w[i] : -w[i];
        } else {
            fin += w[i] * v[i];
        }
    }

    return (inf > 0.) ? HUGE_VAL : (inf < 0.) ? -HUGE_VAL : fin;
}

// The two-pass steps (Transform3x3TwoPassSteps: across, down and gather) on two RGBA pixels, with the weights w at
// d: pixel 0 on finite taps, pixel 1 on the samples I in its blue channel (finite elsewhere). True where every value
// is the limit of its taps' sum (limitSum, then with clamps the range of the two nearest taps): the plain sums'
// NaN is found and summed again with the limit, at its pixel and channel.
template <OFX::FilterEnum filter, bool clamp>
bool
twoPassStepsGiveLimits(const double (&w)[4],
                       double d,
                       const double (&I)[4])
{
    typedef OFX::Transform3x3TwoPassSteps<float, 4, filter, clamp> Steps;
    // the source taps 0 ... 7: pixel 1 reads the taps 0 ... 3, pixel 0 the taps 4 ... 7
    double src[8][4];
    float srcf[8][4];
    for (int j = 0; j < 8; ++j) {
        for (int c = 0; c < 4; ++c) {
            src[j][c] = ( (j < 4) && (c == 2) ) ? I[j] : 0.1 * (j + c);
            srcf[j][c] = (float)src[j][c];
        }
    }
    OFX::Transform3x3Axis a[2];
    for (int x = 0; x < 2; ++x) {
        a[x].d = d;
        for (int k = 0; k < 4; ++k) {
            a[x].tap[k] = (x == 0) ? 4 + k : k;
            a[x].w[k] = w[k];
        }
    }
    // down's rows h[k]: the tap k of each pixel
    double hk[4][8];
    const double* h[4];
    for (int k = 0; k < 4; ++k) {
        for (int x = 0; x < 2; ++x) {
            for (int c = 0; c < 4; ++c) {
                hk[k][x * 4 + c] = src[a[x].tap[k]][c];
            }
        }
        h[k] = hk[k];
    }
    double across[8];
    float down[8], gather[8];
    // as transform3x3RenderTwoPass calls them: across, then where down finds a NaN, the limits of the rows and pixels
    Steps::across(&srcf[0][0], 0, 8, a, 2, across);
    Steps::acrossLimit(&srcf[0][0], 0, 8, a, 2, across);
    if ( Steps::down(h, a[0], 2, down) ) {
        Steps::downLimit(h, a[0], 2, down);
    }
    Steps::gather(&src[0][0], 0, 7, 0., a, 2, gather);
    bool ok = true;
    for (int x = 0; x < 2; ++x) {
        for (int c = 0; c < 4; ++c) {
            double v[4];
            for (int k = 0; k < 4; ++k) {
                v[k] = src[a[x].tap[k]][c];
            }
            double e = limitSum(w, v, 4);
            if ( clamp && !std::isnan(e) ) {
                e = clampTo(e, v[1], v[2]);
            }
            for (double g : { across[x * 4 + c], (double)down[x * 4 + c], (double)gather[x * 4 + c] }) {
                ok = ok && ( std::isnan(e) ? std::isnan(g) : std::isinf(e) ? (g == e) :
                             ( std::isfinite(g) && (std::abs(g - e) <= 1e-6 * (1. + std::abs(e))) ) );
            }
        }
    }

    return ok;
}

// Infinite samples never make a NaN (0 x inf where a weight is exactly 0, inf - inf where infinities of both signs
// meet): the 1D filter (ofxsFilterBC, ofxsFilterWeightedSum), the 2D public filter, the per-pixel separable sum in
// both its branches (ofxsFilterSeparable2D: float RGBA, the vector kernel where it exists, and one component, the
// per-channel doubles) and the two-pass steps (twoPassStepsGiveLimits) give the limit (limitSum, then Clamp); a NaN
// sample still gives NaN.
template <OFX::FilterEnum filter>
void
testInfinities(BC1D f1,
               BC2D f2)
{
    const double inf = HUGE_VAL;
    // one +-inf at each tap, both signs at once (of different and of equal weights), and a NaN
    const double sets[][4] = {
        { 0., 1., inf, 0. }, { inf, 1., 0., 0. }, { 0., 1., 0., -inf }, { 0., inf, 0., 0. }, { 0., 1., -inf, 0. },
        { inf, 1., 0., -inf }, { 0., inf, -inf, 0. }, { -inf, 0.5, 0.25, inf }, { inf, inf, -inf, -inf },
    };
    bool ok1 = true, okNaN = true, ok2 = true, okSep = true, okAxis = true;
    for (bool clamp : { false, true }) {
        const bool clamps = clamp && OFX::ofxsFilterUsesClamp(filter);
        for (double d : { 0., 0.3, 0.5, 1. }) {
            double w[4];
            OFX::ofxsFilterBCWeights<filter>(d, w);
            for (const double (&I)[4] : sets) {
                double e = limitSum(w, I, 4);
                if (clamps) {
                    e = clampTo(e, I[1], I[2]);
                }
                const double g = f1(I[0], I[1], I[2], I[3], d, clamp);
                const bool same = std::isinf(e) ? (g == e) : ( std::isfinite(g) && (std::abs(g - e) <= 1e-12) );
                ok1 = ok1 && same;
                okAxis = okAxis && ( clamps ? twoPassStepsGiveLimits<filter, true>(w, d, I) :
                                     twoPassStepsGiveLimits<filter, false>(w, d, I) );
            }
            const double withNaN[4] = { 0., 1., NAN, inf };
            okNaN = okNaN && std::isnan( f1(withNaN[0], withNaN[1], withNaN[2], withNaN[3], d, clamp) );
            okNaN = okNaN && ( clamps ? twoPassStepsGiveLimits<filter, true>(w, d, withNaN) :
                               twoPassStepsGiveLimits<filter, false>(w, d, withNaN) );
            // 2D: one infinite tap (of each sign) at every one of the 16 positions, and two of opposite signs
            for (double dy : { 0., 0.3, 1. }) {
                for (int t = 0; t < 16; ++t) {
                    for (double sign : { 1., -1. }) {
                        double P[16];
                        for (int k = 0; k < 16; ++k) {
                            P[k] = 0.1 * k;
                        }
                        P[t] = sign * inf;
                        P[15 - t] = (t % 3 == 0) ? -sign * inf : P[15 - t];
                        const double g2 = f2(P[0], P[1], P[2], P[3], P[4], P[5], P[6], P[7], P[8], P[9], P[10], P[11],
                                             P[12], P[13], P[14], P[15], d, dy, clamp);
                        ok2 = ok2 && !std::isnan(g2);
                        // the per-pixel separable sum, float RGBA (every channel these taps) and one component
                        float rgba[16][4], one[16];
                        const float* PR[4][4];
                        const float* P1[4][4];
                        for (int k = 0; k < 16; ++k) {
                            for (int c = 0; c < 4; ++c) {
                                rgba[k][c] = (float)P[k];
                            }
                            one[k] = (float)P[k];
                            PR[k / 4][k % 4] = rgba[k];
                            P1[k / 4][k % 4] = &one[k];
                        }
                        double wx[4], wy[4];
                        OFX::ofxsFilterBCWeights<filter>(d, wx);
                        OFX::ofxsFilterBCWeights<filter>(dy, wy);
                        float outRGBA[4], out1[1];
                        if (clamps) {
                            OFX::ofxsFilterSeparable2D<float, 4, 4, true>(PR, wx, wy, outRGBA);
                            OFX::ofxsFilterSeparable2D<float, 1, 4, true>(P1, wx, wy, out1);
                        } else {
                            OFX::ofxsFilterSeparable2D<float, 4, 4, false>(PR, wx, wy, outRGBA);
                            OFX::ofxsFilterSeparable2D<float, 1, 4, false>(P1, wx, wy, out1);
                        }
                        for (int c = 0; c < 4; ++c) {
                            okSep = okSep && !std::isnan(outRGBA[c]) && (outRGBA[c] == outRGBA[0]);
                        }
                        const double g1 = out1[0];
                        okSep = okSep && !std::isnan(g1) && ( (g1 == g2) || (std::abs(g1 - g2) <= 1e-5 * (1. + std::abs(g2))) );
                    }
                }
            }
        }
    }
    check(ok1, "infinite samples, 1D: the limit, never NaN", filter, false);
    check(okNaN, "a NaN sample, 1D and two-pass steps: NaN", filter, false);
    check(ok2, "infinite samples, 2D: never NaN", filter, false);
    check(okSep, "infinite samples, per-pixel separable sum (RGBA and one component): the 2D filter's value", filter, false);
    check(okAxis, "infinite samples, two-pass steps (across, down, gather): the limit, never NaN", filter, false);
}

// Bilinear and Cubic, the public 1D filters (ofxsFilterLinear, ofxsFilterCubic), on infinite samples: the limit of
// their weighted sum, the weights 1 - t and t (t = d for Bilinear, d^2 (3 - 2 d) for Cubic), then Clamp; never NaN,
// and NaN for a NaN sample
void
testLinearCubicInfinities()
{
    const double inf = HUGE_VAL;
    const double sets[][2] = { { 0., inf }, { inf, 0. }, { -inf, 1. }, { inf, -inf }, { -inf, inf }, { inf, inf } };
    bool okL = true, okC = true, okNaN = true;
    for (double d : { 0., 0.25, 0.5, 1. }) {
        for (const double (&v)[2] : sets) {
            const double wl[2] = { 1. - d, d };
            const double el = limitSum(wl, v, 2);
            const double gl = OFX::ofxsFilterLinear(v[0], v[1], d);
            okL = okL && ( std::isinf(el) ? (gl == el) : ( std::isfinite(gl) && (std::abs(gl - el) <= 1e-12) ) );
            const double t = d * d * (3. - 2. * d);
            const double wc[2] = { 1. - t, t };
            for (bool clamp : { false, true }) {
                double ec = limitSum(wc, v, 2);
                if (clamp) {
                    ec = clampTo(ec, v[0], v[1]);
                }
                const double gc = OFX::ofxsFilterCubic(v[0], v[1], d, clamp);
                okC = okC && ( std::isinf(ec) ? (gc == ec) : ( std::isfinite(gc) && (std::abs(gc - ec) <= 1e-12) ) );
            }
        }
        okNaN = okNaN && std::isnan( OFX::ofxsFilterLinear((double)NAN, inf, d) ) && std::isnan( OFX::ofxsFilterCubic(inf, (double)NAN, d, true) );
    }
    check(okL, "infinite samples, Bilinear 1D: the limit, never NaN", OFX::eFilterBilinear, false);
    check(okC, "infinite samples, Cubic 1D: the limit, never NaN", OFX::eFilterCubic, false);
    check(okNaN, "a NaN sample, Bilinear and Cubic 1D: NaN", OFX::eFilterBilinear, false);
}

// Exact's widened sinc taps against the normalised kernel, and exact zeros at the integer distances
template <OFX::FilterEnum filter>
void
testPrefilterSincTaps()
{
    double worst = 0.;
    bool zeros = true;
    for (double w : { 1., 1.25, 2., 3., 4., 7.3, 16., 64. }) {
        for (int i = 0; i < 200; ++i) {
            // pixel centres (every tenth position), where the distances are integers at integer widths
            const double f = 100.5 + ( (i % 10 == 0) ? i / 10 : i * 0.0137 );
            OFX::OfxsFilterPrefilterTaps taps;
            if ( !OFX::ofxsFilterPrefilterTaps<filter>(f, w, false, -10000, 10000, -10000, 10000, &taps) ) {
                check(false, "prefilter sinc taps: no tap", filter, false);
                continue;
            }
            double x[OFX::OfxsFilterPrefilterTaps::capacity];
            for (int k = 0; k < taps.n; ++k) {
                x[k] = (taps.first + k + 0.5 - f) / w;
            }
            double sum = 0.;
            for (int k = 0; k < taps.n; ++k) {
                sum += OFX::ofxsFilterKernel(filter, x[k]);
            }
            for (int k = 0; k < taps.n; ++k) {
                const double r = OFX::ofxsFilterKernel(filter, x[k]) / sum;
                worst = (std::max)( worst, std::abs(taps.k[k] - r) );
                if ( (x[k] != 0.) && ( x[k] == std::floor(x[k]) ) ) {
                    zeros = zeros && (taps.k[k] == 0.);
                }
            }
        }
    }
    check(worst <= 1e-15, "prefilter sinc taps: within 1e-15 of the kernel", filter, false);
    check(zeros, "prefilter sinc taps: exactly 0 at the nonzero integer distances", filter, false);
    // an axis that is not scaled down, at a pixel centre: the pixel itself
    OFX::OfxsFilterPrefilterTaps taps;
    OFX::ofxsFilterPrefilterTaps<filter>(10.5, 1., false, 0, 64, 0, 64, &taps);
    bool copy = true;
    for (int k = 0; k < taps.n; ++k) {
        copy = copy && ( taps.k[k] == ( (taps.first + k == 10) ? 1. : 0. ) );
    }
    check(copy, "prefilter sinc taps: width 1 at a pixel centre is the pixel", filter, false);
}

// Feline's discrete Gaussian (ofxsFilterFelineGaussCompute), for variances from 1e-300 to 40: finite, positive,
// symmetric, summing to 1, a sampled Gaussian (each tap q^(n^2) times the centre, q the ratio of the first tap to
// the centre), of variance v; and, from v = 0.5 on (a downscale of 1/2 and beyond), its transfer function at 1/4 and
// 1/3 cycle per pixel at most that of the continuous Gaussian of variance v, times 1.05 for the periodisation (up
// to 1.035 measured, at v = 0.5) plus 1e-4 for the truncation: the attenuation of the frequencies that a downscale
// must remove, which Lindeberg's discrete Gaussian exp(-v) I_n(v), used before #458, lacked (0.16 against 0.07 at
// 1/3 cycle per pixel and v = 1.2).
void
testFelineGauss()
{
    const double kPi = 3.14159265358979323846;
    bool finite = true, symmetric = true, positive = true;
    double worstSum = 0., worstVar = 0., worstShape = 0., worstResponse = 0.;
    // 1e-300 ... 1 by decades, then the range where N grows to its cap (39.06, N = 25) and the cap's 40, and about
    // the switch from three taps to more (1/16)
    const double large[] = { 0.0625, 0.0626, 0.07, 0.1, 0.2, 0.5, 0.75, 1.21, 2., 5., 10., 20., 30., 38., 39.06, 40. };
    const int nLarge = (int)( sizeof(large) / sizeof(large[0]) );
    for (int i = 0; i < 301 + nLarge; ++i) {
        const double v = (i < 301) ? std::pow(10., -300. + i) : large[i - 301];
        OFX::OfxsFilterFelineGauss g;
        OFX::ofxsFilterFelineGaussCompute(v, &g);
        const int N = g.N;
        double sum = 0., var = 0.;
        for (int n = -N; n <= N; ++n) {
            const double k = g.k[N + n];
            finite = finite && std::isfinite(k);
            positive = positive && (k > 0.);
            symmetric = symmetric && ( k == g.k[N - n] );
            sum += k;
            var += (double)n * n * k;
        }
        worstSum = (std::max)( worstSum, std::abs(sum - 1.) );
        worstVar = (std::max)( worstVar, std::abs(var - v) / v );
        // k[n] / k[0] = q^(n^2), q = k[1] / k[0], relative to k[0] (log q from k[1] alone, so that a large n doesn't
        // scale its rounding)
        if (N >= 2) {
            const double lq = std::log(g.k[N + 1] / g.k[N]);
            for (int n = 2; n <= N; ++n) {
                worstShape = (std::max)( worstShape, std::abs(g.k[N + n] - g.k[N] * std::exp(lq * n * n) ) / g.k[N] );
            }
        }
        if (v >= 0.5) {
            for (double f : { 0.25, 1. / 3. }) {
                double h = 0.;
                for (int n = -N; n <= N; ++n) {
                    h += g.k[N + n] * std::cos(2. * kPi * f * n);
                }
                const double cont = std::exp(-2. * kPi * kPi * v * f * f);
                worstResponse = (std::max)( worstResponse, std::abs(h) / (1.05 * cont + 1e-4) );
            }
        }
    }
    check(finite, "Feline Gaussian: finite", 0, false);
    check(positive, "Feline Gaussian: positive", 0, false);
    check(symmetric, "Feline Gaussian: symmetric", 0, false);
    check(worstSum <= 1e-15, "Feline Gaussian: sums to 1", 0, false);
    check(worstVar <= 1e-13, "Feline Gaussian: of variance v", 0, false);
    check(worstShape <= 1e-12, "Feline Gaussian: a sampled Gaussian", 0, false);
    check(worstResponse <= 1., "Feline Gaussian: attenuates as the continuous Gaussian", 0, false);
    std::printf("Feline Gaussian: sum %.2g, variance %.2g (relative), shape %.2g from 1, response %.3g of its bound\n", worstSum,
                worstVar, worstShape, worstResponse);
}
} // namespace

int
main()
{
    // the filters whose kernel uses Clamp are the ones whose option is marked (*), "may produce values
    // outside of the initial range" (kParamFilterTypeHint): a property of the filter's kernel; the Keys
    // stage of Fast Prefiltering's grid clamps with every filter (#304, functional_transform3x3_roi)
    for (int f = OFX::eFilterImpulse; f <= OFX::eFilterSinc4; ++f) {
        check(OFX::ofxsFilterUsesClamp( (OFX::FilterEnum)f ) == (std::strstr(kHints[f], "(*)") != NULL), "ofxsFilterUsesClamp is the (*) of the hint", f, false);
    }
    for (int f : { -1000, -1, 0, 12, 13, 15, 16, 1000 }) {
        check(OFX::ofxsFilterIsValid(f) == (f >= 0 && f <= 12), "ofxsFilterIsValid", f, false);
    }
    for (int d : { -1000, -1, 0, 1, 2, 3, 4, 5, 6, 1000 }) {
        check(OFX::ofxsFilterDownscaleIsValid(d) == (d >= 0 && d <= 5), "ofxsFilterDownscaleIsValid", d, false);
    }
    static_assert(OFX::ofxsFilterDownscaleIsValid(5) && !OFX::ofxsFilterDownscaleIsValid(6), "a constant expression");
    testSet<OFX::eFilterSetSinc>();
    testSet<OFX::eFilterSetCubic>();
    testSincAxis<OFX::eFilterLanczos4>();
    testSincAxis<OFX::eFilterLanczos6>();
    testSincAxis<OFX::eFilterSinc4>();
    testSincWeights<OFX::eFilterLanczos4>();
    testSincWeights<OFX::eFilterLanczos6>();
    testSincWeights<OFX::eFilterSinc4>();
    testBCWeights<OFX::eFilterKeys>(0., 0.5, &OFX::ofxsFilterKeys<double>, &OFX::ofxsFilterKeys2D<double>);
    testBCWeights<OFX::eFilterSimon>(0., 0.75, &OFX::ofxsFilterSimon<double>, &OFX::ofxsFilterSimon2D<double>);
    testBCWeights<OFX::eFilterRifman>(0., 1., &OFX::ofxsFilterRifman<double>, &OFX::ofxsFilterRifman2D<double>);
    testBCWeights<OFX::eFilterMitchell>(1. / 3., 1. / 3., &OFX::ofxsFilterMitchell<double>, &OFX::ofxsFilterMitchell2D<double>);
    testBCWeights<OFX::eFilterParzen>(1., 0., &OFX::ofxsFilterParzen<double>, &OFX::ofxsFilterParzen2D<double>);
    testBCWeights<OFX::eFilterNotch>(1.5, -0.25, &OFX::ofxsFilterNotch<double>, &OFX::ofxsFilterNotch2D<double>);
    testInfinities<OFX::eFilterKeys>(&OFX::ofxsFilterKeys<double>, &OFX::ofxsFilterKeys2D<double>);
    testInfinities<OFX::eFilterSimon>(&OFX::ofxsFilterSimon<double>, &OFX::ofxsFilterSimon2D<double>);
    testInfinities<OFX::eFilterRifman>(&OFX::ofxsFilterRifman<double>, &OFX::ofxsFilterRifman2D<double>);
    testInfinities<OFX::eFilterMitchell>(&OFX::ofxsFilterMitchell<double>, &OFX::ofxsFilterMitchell2D<double>);
    testInfinities<OFX::eFilterParzen>(&OFX::ofxsFilterParzen<double>, &OFX::ofxsFilterParzen2D<double>);
    testInfinities<OFX::eFilterNotch>(&OFX::ofxsFilterNotch<double>, &OFX::ofxsFilterNotch2D<double>);
    testLinearCubicInfinities();
    testPrefilterSincTaps<OFX::eFilterLanczos4>();
    testPrefilterSincTaps<OFX::eFilterLanczos6>();
    testPrefilterSincTaps<OFX::eFilterSinc4>();
    testFelineGauss();
    return SxCheck::summary("filter dispatch");
}
