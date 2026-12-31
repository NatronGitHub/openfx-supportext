// functional_unconnected_clips: the constructors of SupportExt's plug-in base classes accept unconnected clips,
// run on the fake host of common/MockHost.h. Built with assert() enabled (NDEBUG undefined, also in the SupportExt
// sources of the program, see functional/CMakeLists.txt): a constructor assert that reads the components of an
// unconnected clip aborts the program.
//
// What it checks: GenericTrackerPlugin (ofxsTracking.cpp) and Transform3x3Plugin (ofxsTransform3x3.cpp, unmasked
// and masked) are constructed, in the filter context, with
// - an unconnected Source (and Mask) whose components and depth are kOfxImageComponentNone and kOfxBitDepthNone, and
//   a connected RGBA Output;
// - the same, with an unconnected Output that reports None too, as Natron's Output with no node downstream;
// - every clip connected, RGBA and the Mask Alpha (the asserts still hold).
//
// Why: the spec gives an unconnected clip "kOfxImageComponentNone (implying a clip is unconnected)"
// (kOfxImageEffectPropComponents, ofxImageEffect.h), and at createInstance even the mandatory clips are
// unconnected, so a debug build of a plug-in whose constructor asserted the components without checking the
// connection aborted as soon as the host created its instance (openfx-misc#535).
//
// Prints one line per case, and exits with 0 if all passed (an assert that fails aborts).
#ifdef NDEBUG
#error "functional_unconnected_clips needs assert(): build it without NDEBUG"
#endif

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "MockHost.h"
#include "SxCheck.h"

#include "ofxsTracking.h"
#include "ofxsTransform3x3.h"

namespace {

// a tracker that tracks nothing
class TestTracker
    : public OFX::GenericTrackerPlugin
{
public:
    explicit TestTracker(OfxImageEffectHandle handle)
        : OFX::GenericTrackerPlugin(handle)
    {
    }

private:
    void trackRange(const OFX::TrackArguments& /*args*/) OVERRIDE {}
};

// a Transform3x3 plug-in with the identity transform
class TestTransform
    : public OFX::Transform3x3Plugin
{
public:
    TestTransform(OfxImageEffectHandle handle,
                  bool masked)
        : OFX::Transform3x3Plugin(handle, masked, eTransform3x3ParamsTypeNone, OFX::GPUApiSet())
    {
    }

private:
    bool getInverseTransformCanonical(double /*time*/,
                                      int /*view*/,
                                      double /*amount*/,
                                      bool /*invert*/,
                                      OFX::Matrix3x3* invtransform) const OVERRIDE
    {
        *invtransform = OFX::Matrix3x3(1., 0., 0., 0., 1., 0., 0., 0., 1.);

        return true;
    }
};

// add the clip name to the effect, connected (RGBA, or Alpha for a mask), or unconnected with no components and no
// depth
void
addClip(SxMock::Effect& mock,
        const char* name,
        bool connected,
        const char* components = kOfxImageComponentRGBA)
{
    SxMock::Props& clip = mock.addClip(name);
    clip.s[kOfxImageEffectPropComponents] = { components };
    if (!connected) {
        clip.i[kOfxImageClipPropConnected] = { 0 };
        clip.s[kOfxImageEffectPropComponents] = { kOfxImageComponentNone };
        clip.s[kOfxImageEffectPropPixelDepth] = { kOfxBitDepthNone };
    }
}

struct Case
{
    const char* id;
    bool outputConnected;
    bool inputsConnected; // Source, and Mask
};

void
runCase(const Case& c)
{
    {
        SxMock::Effect mock(NULL);
        addClip(mock, kOfxImageEffectOutputClipName, c.outputConnected);
        addClip(mock, kOfxImageEffectSimpleSourceClipName, c.inputsConnected);
        mock.addParam(kParamTrackingBackward, kOfxParamTypePushButton);
        mock.addParam(kParamTrackingPrevious, kOfxParamTypePushButton);
        mock.addParam(kParamTrackingNext, kOfxParamTypePushButton);
        mock.addParam(kParamTrackingForward, kOfxParamTypePushButton);
        mock.addParam(kNatronOfxParamStringSublabelName, kOfxParamTypeString);
        std::unique_ptr<TestTracker> plugin( new TestTracker( mock.handle() ) );
        SxCheck::count(true); // (a failed assert() aborts before)
        std::printf("%s: GenericTrackerPlugin constructed\n", c.id);
    }
    for (int masked = 0; masked < 2; ++masked) {
        SxMock::Effect mock(NULL);
        addClip(mock, kOfxImageEffectOutputClipName, c.outputConnected);
        addClip(mock, kOfxImageEffectSimpleSourceClipName, c.inputsConnected);
        if (masked) {
            addClip(mock, "Mask", c.inputsConnected, kOfxImageComponentAlpha);
        }
        std::unique_ptr<TestTransform> plugin( new TestTransform(mock.handle(), masked != 0) );
        SxCheck::count(true); // (a failed assert() aborts before)
        std::printf("%s: Transform3x3Plugin%s constructed\n", c.id, masked ? " (masked)" : "");
    }
}

} // namespace

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    const Case cases[] = {
        { "unconnected inputs", true, false },
        { "unconnected inputs and Output", false, false },
        { "connected", true, true },
    };
    for (const Case& c : cases) {
        runCase(c);
    }
    return SxCheck::summary("unconnected clips");
}
