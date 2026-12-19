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
// Why: since both renders call it, transform3x3_paths, which compares them bit for bit, no longer checks its
// weights; a wrong weight that is exact at d = 0 and 1 passes every render test but prefilter_feline's.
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
    testPrefilterSincTaps<OFX::eFilterLanczos4>();
    testPrefilterSincTaps<OFX::eFilterLanczos6>();
    testPrefilterSincTaps<OFX::eFilterSinc4>();
    testFelineGauss();
    return SxCheck::summary("filter dispatch");
}
