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
// Prints one line per failed check, and exits with 0 if all passed.
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "ofxsFilter.h"

namespace {

int gChecks = 0;
int gFailures = 0;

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
    ++gChecks;
    if (!ok) {
        ++gFailures;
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
    for (int d : { -1000, -1, 0, 1, 2, 3, 4, 5, 1000 }) {
        check(OFX::ofxsFilterDownscaleIsValid(d) == (d >= 0 && d <= 4), "ofxsFilterDownscaleIsValid", d, false);
    }
    static_assert(OFX::ofxsFilterDownscaleIsValid(4) && !OFX::ofxsFilterDownscaleIsValid(5), "a constant expression");
    testSet<OFX::eFilterSetSinc>();
    testSet<OFX::eFilterSetCubic>();
    testSincAxis<OFX::eFilterLanczos4>();
    testSincAxis<OFX::eFilterLanczos6>();
    testSincAxis<OFX::eFilterSinc4>();
    std::printf("filter dispatch: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
