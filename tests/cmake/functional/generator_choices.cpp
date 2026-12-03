// functional_generator_choices: GeneratorPlugin's actions with Choice values that are not options (a corrupt
// project, a buggy host or a script, #327), run through the real getRegionOfDefinition, getClipPreferences and
// changedParam of a minimal subclass on the fake host of common/MockHost.h, in the general context.
//
// What it checks:
// - an Extent value outside GeneratorExtentEnum (-1, 4, 1000) gives the host's region of definition, as Default
//   does (getRegionOfDefinition returns false); a Format extent gives the format in canonical coordinates;
// - a Format value that is not an option (-1, eParamFormatCount, 1000) leaves the size and PAR when it changes,
//   and a valid one sets its own;
// - an Output Components or Output Bit Depth value that is not an option (-1, the map's None entry, entries past
//   it, which the constructor doesn't set, one past the array and far past it) sets no components or depth on the
//   Output clip (the host's), and the valid ones set theirs (RGBA, Alpha; Float); checkComponents (debug builds)
//   accepts the Output Components and Bit Depth, refuses others, and doesn't check an unknown value (5, 9).
// Why: GeneratorPlugin cast the Extent and Format values to their enums (an unknown Format then wrote a PAR of
// -1) and indexed its components map with the Output Components value, all undefined outside the options. Also
// built as functional_generator_choices_sanitize (-fsanitize=enum), which stops at the load of a
// GeneratorExtentEnum or EParamFormat outside its values.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <cstdio>
#include <cstring>
#include <new>
#include <map>
#include <string>
#include <vector>

#include "MockHost.h"

#include "ofxsFormatResolution.h"
#include "ofxsGenerator.h"

namespace {

int gChecks = 0;
int gFailures = 0;

typedef std::vector<double> V;

void
check(bool ok,
      const char* what,
      int value)
{
    ++gChecks;
    if (!ok) {
        ++gFailures;
        std::printf("FAIL: %s (value %d)\n", what, value);
    }
}

class TestGenerator
    : public GeneratorPlugin
{
public:
    explicit TestGenerator(OfxImageEffectHandle handle)
        : GeneratorPlugin(handle, true, true, true, true, true)
    {
    }

    bool rod(OfxRectD& r) { return getRegionOfDefinition(0., r); }

    void clipPreferences(OFX::ClipPreferencesSetter& s) { getClipPreferences(s); }

    // checkComponents (debug builds only: compiled out with NDEBUG) of an Output image of the given depth and
    // components: false if it fails (it throws when they are not those of the Output Components and Bit Depth)
    bool componentsOk(OFX::BitDepthEnum depth,
                      OFX::PixelComponentEnum components)
    {
        try {
            checkComponents(depth, components);
        } catch (const OFX::Exception::Suite&) {
            return false;
        }

        return true;
    }

private:
    void render(const OFX::RenderArguments& /*args*/) OVERRIDE {}
};

// the fake host's generator instance; extent, outputComponents and outputBitDepth are the values of the Choice params.
// The plug-in is built in storage filled with 0x5a bytes, so that a map entry that GeneratorPlugin's constructor
// doesn't set (past the map's None) is not None. In getClipPreferences only some unchecked reads show: the
// Support library's setClipComponents and setClipBitDepth ignore a value that is no enum value (the 0x5a entries),
// but index 10, one past the components map, reads the bit-depth map and sets those components. checkComponents
// sees the 0x5a entries too (in debug builds): they are not the Output image's depth and components.
struct Instance
{
    SxMock::Effect mock;
    alignas(TestGenerator) unsigned char storage[sizeof(TestGenerator)];
    TestGenerator* plugin;

    Instance(int extent,
             int outputComponents,
             int outputBitDepth = 0)
        : mock(NULL)
    {
        mock.props.s[kOfxImageEffectPropContext] = { kOfxImageEffectContextGeneral };
        mock.props.d[kOfxImageEffectPropProjectPixelAspectRatio] = { 1. };
        mock.props.d[kOfxImageEffectPropProjectSize] = { 640., 480. };
        mock.props.d[kOfxImageEffectPropProjectOffset] = { 0., 0. };
        mock.props.d[kOfxImageEffectPropProjectExtent] = { 640., 480. };
        SxMock::Props& out = mock.addClip(kOfxImageEffectOutputClipName);
        out.i[kOfxImageClipPropConnected] = { 0 };
        out.s[kOfxImageEffectPropSupportedComponents] = { kOfxImageComponentRGBA, kOfxImageComponentAlpha };
        mock.addParam(kParamGeneratorExtent, kOfxParamTypeChoice, V{(double)extent});
        mock.addParam(kParamGeneratorFormat, kOfxParamTypeChoice, V{0.});
        mock.addParam(kParamGeneratorSize, kOfxParamTypeInteger2D, V{720., 576.});
        mock.addParam(kParamGeneratorPAR, kOfxParamTypeDouble, V{16. / 15.});
        mock.addParam(kParamRectangleInteractBtmLeft, kOfxParamTypeDouble2D, V{0., 0.});
        mock.addParam(kParamRectangleInteractSize, kOfxParamTypeDouble2D, V{100., 100.});
        mock.addParam(kParamGeneratorCenter, kOfxParamTypePushButton);
        mock.addParam(kParamRectangleInteractInteractive, kOfxParamTypeBoolean, V{0.});
        mock.addParam(kParamGeneratorOutputComponents, kOfxParamTypeChoice, V{(double)outputComponents});
        mock.addParam(kParamGeneratorOutputBitDepth, kOfxParamTypeChoice, V{(double)outputBitDepth});
        mock.addParam(kParamGeneratorRange, kOfxParamTypeInteger2D, V{1., 1.});
        std::memset( storage, 0x5a, sizeof(storage) );
        plugin = new (storage) TestGenerator( mock.handle() );
    }

    ~Instance() { plugin->~TestGenerator(); }

    Instance(const Instance&) = delete;
    Instance& operator=(const Instance&) = delete;

    // the components (or, with depth, the bit depth) that getClipPreferences sets on the Output clip, "(not set)"
    // if it sets none (an unknown one, set by an unchecked index, would be another string, even an empty one)
    std::string outputComponents(bool depth = false)
    {
        SxMock::Props out;
        std::map<std::string, std::string> components, depths, pars;
        components[kOfxImageEffectOutputClipName] = "OfxImageClipPropComponents_Output";
        depths[kOfxImageEffectOutputClipName] = "OfxImageClipPropDepth_Output";
        pars[kOfxImageEffectOutputClipName] = "OfxImageClipPropPAR_Output";
        OFX::ClipPreferencesSetter setter(OFX::PropertySet( out.handle() ), depths, components, pars);
        plugin->clipPreferences(setter);
        const std::string prop = (depth ? depths : components)[kOfxImageEffectOutputClipName];

        return out.s.count(prop) ? out.s[prop][0] : std::string("(not set)");
    }
};
} // namespace

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    // the host supports RGBA and Alpha, so that the components map is RGBA, Alpha
    OFX::ImageEffectHostDescription* hd = OFX::getImageEffectHostDescription();
    hd->_supportedComponents = { OFX::ePixelComponentRGBA, OFX::ePixelComponentAlpha };
    hd->_supportedPixelDepths = { OFX::eBitDepthFloat };
    hd->supportsMultipleClipDepths = true; // for the Output Bit Depth

    for (int value : { -1, (int)eGeneratorExtentDefault + 1, 1000 }) {
        Instance in(value, 0);
        OfxRectD rod = { 1., 2., 3., 4. };
        check(!in.plugin->rod(rod), "an unknown Extent gives the host's RoD (as Default)", value);
    }
    {
        Instance in(eGeneratorExtentDefault, 0);
        OfxRectD rod;
        check(!in.plugin->rod(rod), "Default gives the host's RoD", eGeneratorExtentDefault);
    }
    {
        Instance in(eGeneratorExtentFormat, 0);
        OfxRectD rod = { 0., 0., 0., 0. };
        check(in.plugin->rod(rod) && (rod.x1 == 0.) && (rod.y1 == 0.) && (rod.x2 == 720 * (16. / 15.)) && (rod.y2 == 576.),
              "Format gives the format in canonical coordinates", eGeneratorExtentFormat);
    }

    // a Format change sets the format's size and PAR; an unknown Format value leaves them
    for (int value : { -1, (int)OFX::eParamFormatCount, 1000, (int)OFX::eParamFormatNTSC }) {
        Instance in(eGeneratorExtentFormat, 0);
        in.mock.params.params[kParamGeneratorFormat]->value[0] = value;
        OFX::InstanceChangedArgs args;
        args.reason = OFX::eChangeUserEdit;
        args.time = 0.;
        args.renderScale.x = args.renderScale.y = 1.;
        static_cast<OFX::ImageEffect&>(*in.plugin).changedParam(args, kParamGeneratorFormat);
        const std::vector<double>& size = in.mock.params.params[kParamGeneratorSize]->value;
        const double par = in.mock.params.params[kParamGeneratorPAR]->value[0];
        if (value == OFX::eParamFormatNTSC) {
            check( (size[0] == 720.) && (size[1] == 486.) && (par == 0.91), "Format NTSC sets 720x486, PAR 0.91", value );
        } else {
            check( (size[0] == 720.) && (size[1] == 576.) && (par == 16. / 15.), "an unknown Format leaves the size and PAR", value );
        }
    }

    check(Instance(eGeneratorExtentDefault, 0).outputComponents() == kOfxImageComponentRGBA, "Output Components RGBA", 0);
    check(Instance(eGeneratorExtentDefault, 1).outputComponents() == kOfxImageComponentAlpha, "Output Components Alpha", 1);
    // the maps are RGBA, Alpha, None and Float, None: -1, the None entry, entries past it (unset by the constructor),
    // one past the array (10) and far past it are not options
    for (int value : { -1, 2, 5, 9, 10, 1000 }) {
        check(Instance(eGeneratorExtentDefault, value).outputComponents() == "(not set)",
              "an unknown Output Components sets no components (the host's)", value);
    }
    check(Instance(eGeneratorExtentDefault, 0, 0).outputComponents(true) == kOfxBitDepthFloat, "Output Bit Depth Float", 0);
    for (int value : { -1, 1, 5, 9, 10, 1000 }) {
        check(Instance(eGeneratorExtentDefault, 0, value).outputComponents(true) == "(not set)",
              "an unknown Output Bit Depth sets no depth (the host's)", value);
    }
    // checkComponents (debug builds): the Output image must have the Output Components and Bit Depth, and an unknown
    // value (here entries past the maps' None) is not checked, as getClipPreferences left the host's
    {
        Instance in(eGeneratorExtentDefault, 0, 0);
        check(in.plugin->componentsOk(OFX::eBitDepthFloat, OFX::ePixelComponentRGBA), "checkComponents: RGBA, Float", 0);
#ifndef NDEBUG
        check(!in.plugin->componentsOk(OFX::eBitDepthFloat, OFX::ePixelComponentAlpha), "checkComponents: Alpha is not RGBA", 0);
#endif
    }
    for (int value : { 5, 9 }) {
        check(Instance(eGeneratorExtentDefault, value, 0).plugin->componentsOk(OFX::eBitDepthFloat, OFX::ePixelComponentRGBA),
              "checkComponents: an unknown Output Components is not checked", value);
        check(Instance(eGeneratorExtentDefault, 0, value).plugin->componentsOk(OFX::eBitDepthFloat, OFX::ePixelComponentRGBA),
              "checkComponents: an unknown Output Bit Depth is not checked", value);
    }

    std::printf("generator choices: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
