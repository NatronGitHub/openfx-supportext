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
//   ofxsFilterDownscaleIsValid (#312), for its Downscale Filtering param, for Off to Feline only.
// Why: the renders that the dispatch selects are bit for bit those of the switches only if it selects the
// same (filter, Clamp) for every value; a mismatch renders another filter, or with Clamp where the
// released plug-ins render without it. ofxsFilter.h is header-only: no component, only the Support library.
//
// Prints one line per failed check, and exits with 0 if all passed.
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
    for (int d : { -1000, -1, 0, 1, 2, 3, 4, 1000 }) {
        check(OFX::ofxsFilterDownscaleIsValid(d) == (d >= 0 && d <= 3), "ofxsFilterDownscaleIsValid", d, false);
    }
    static_assert(OFX::ofxsFilterDownscaleIsValid(3) && !OFX::ofxsFilterDownscaleIsValid(4), "a constant expression");
    testSet<OFX::eFilterSetSinc>();
    testSet<OFX::eFilterSetCubic>();
    std::printf("filter dispatch: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
