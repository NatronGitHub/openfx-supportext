// functional_multiview_views: hostHasViews() and clampView() (ofxsMultiView.h), run on the fake host of
// common/MockHost.h, with a host suite fetch (OFX::Private::gHost) that gives the multiview plane suite v2
// (getViewCount), the Vegas stereoscopic suite, or neither.
//
// What it checks:
// - without either suite (an OFX 1.4 host), hostHasViews is false, and clampView returns the index as it is;
// - with the plane suite and three views, hostHasViews is true, and clampView clamps the index to [0, 2];
// - with the plane suite and one view, clampView returns the index as it is;
// - with the Vegas suite only, hostHasViews is true, and the index is not clamped (no view count);
// - a negative index is always 0.
// Why: openfx-misc's Anaglyph, MixViews, OneView and SideBySide hide their view params on hosts without views,
// and fetch the clamped view: a project saved with more views than the host has must fetch an existing view.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <cstdio>
#include <cstring>
#include <vector>

#include "MockHost.h"

#include "ofxsMacros.h" // OVERRIDE
#include "ofxsMultiView.h"
#ifdef OFX_EXTENSIONS_NUKE
#include "nuke/fnOfxExtensions.h"
#endif

#ifndef OFX_EXTENSIONS_NUKE
#error "functional_multiview_views needs OFX_EXTENSIONS_NUKE (openfx::Support's definitions)"
#endif

namespace OFX {
namespace Private {
extern FnOfxImageEffectPlaneSuiteV2* gImageEffectPlaneSuiteV2;
}
}

namespace {

int gChecks = 0;
int gFailures = 0;

void
check(bool ok,
      const char* what)
{
    ++gChecks;
    if (!ok) {
        ++gFailures;
        std::printf("FAIL: %s\n", what);
    }
}

// the host's view count and suites
int gViewCount = 1;
bool gHasPlaneSuite = false;
bool gHasVegasSuite = false;

OfxStatus
getViewCount(OfxImageEffectHandle,
             int* nViews)
{
    *nViews = gViewCount;

    return kOfxStatOK;
}

FnOfxImageEffectPlaneSuiteV2 gPlaneSuite;
int gVegasSuite; // only its address is used

const void*
fetchSuite(OfxPropertySetHandle,
           const char* name,
           int version)
{
    if ( gHasPlaneSuite && (std::strcmp(name, kFnOfxImageEffectPlaneSuite) == 0) && (version == 2) ) {
        return &gPlaneSuite;
    }
#ifdef OFX_EXTENSIONS_VEGAS
    if ( gHasVegasSuite && (std::strcmp(name, kOfxVegasStereoscopicImageEffectSuite) == 0) && (version == 1) ) {
        return &gVegasSuite;
    }
#endif

    return NULL;
}

OfxHost gHost = { NULL, fetchSuite };

// the host has the plane suite (as the Support library fetches it at load) with nViews views, or the Vegas suite
void
setHost(bool planeSuite,
        bool vegasSuite,
        int nViews)
{
    gHasPlaneSuite = planeSuite;
    gHasVegasSuite = vegasSuite;
    gViewCount = nViews;
    OFX::Private::gImageEffectPlaneSuiteV2 = planeSuite ? &gPlaneSuite : NULL;
}

class TestEffect
    : public OFX::ImageEffect
{
public:
    explicit TestEffect(OfxImageEffectHandle handle)
        : OFX::ImageEffect(handle)
    {
    }

private:
    void render(const OFX::RenderArguments& /*args*/) OVERRIDE {}
};
} // namespace

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    std::memset( &gPlaneSuite, 0, sizeof(gPlaneSuite) );
    gPlaneSuite.getViewCount = getViewCount;
    OFX::Private::gHost = &gHost;
    SxMock::Effect mock(NULL);
    mock.addClip(kOfxImageEffectOutputClipName);
    TestEffect effect( mock.handle() );

    // an OFX 1.4 host: no suite
    setHost(false, false, 1);
    check(!OFX::hostHasViews(), "no suite: no views");
    check(OFX::clampView(effect, 5) == 5 && OFX::clampView(effect, 0) == 0, "no suite: the index as it is");
    check(OFX::clampView(effect, -1) == 0, "no suite: a negative index is 0");

    // the plane suite, three views: clamped to [0, 2]
    setHost(true, false, 3);
    check(OFX::hostHasViews(), "plane suite: views");
    check(OFX::clampView(effect, 5) == 2 && OFX::clampView(effect, 2) == 2 && OFX::clampView(effect, 1) == 1,
          "three views: the index clamped to [0, 2]");
    check(OFX::clampView(effect, -1) == 0, "three views: a negative index is 0");

    // the plane suite, one view: the index as it is
    setHost(true, false, 1);
    check(OFX::clampView(effect, 7) == 7 && OFX::clampView(effect, -3) == 0, "one view: the index as it is, a negative one 0");

#ifdef OFX_EXTENSIONS_VEGAS
    // the Vegas stereoscopic suite only: views, no view count
    setHost(false, true, 1);
    check(OFX::hostHasViews(), "Vegas suite: views");
    check(OFX::clampView(effect, 5) == 5 && OFX::clampView(effect, -1) == 0, "Vegas suite: the index as it is, a negative one 0");
#endif

    OFX::Private::gHost = NULL;
    OFX::Private::gImageEffectPlaneSuiteV2 = NULL;
    std::printf("multiview views: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
