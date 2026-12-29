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
//   accepts the Output Components and Bit Depth, refuses others, and doesn't check an unknown value (5, 9);
// - the time domain and From Source, with From Source unchecked and checked, in the general and the generator
//   contexts, without a Source input, with a disconnected one and with a connected one: unchecked, it is Frame Range
//   (Natron 2.5.0's), Source or not, and Frame Range is enabled; checked, it is the connected Source's live frame
//   range, else 1-1, and Frame Range is disabled; in the generator context the host decides (the action is not
//   trapped); checking From Source writes the Source's range into Frame Range (once, in an edit block) and disables
//   it, unchecking enables it; changedClip for Source (a range change, a disconnect, a reconnect) writes the new
//   values, an unchanged Source or another clip writes nothing; the kOfxChangePluginEdited changedClip that
//   follows a project load updates a stale Frame Range; a fractional, infinite, INT_MIN..INT_MAX, ±DBL_MAX or NaN
//   Source range gives the whole frames that contain it, within int (NaN 1-1), the same in the time domain and in
//   Frame Range; the Source clip is read also when getSrcClip() doesn't return it; ofxsGeneratorFrameRangeFromMajor
//   checks From Source by default from the first major given on; generatorDescribeFrameRange defines Frame Range and
//   From Source, with the given default, in the general context only;
// - on a host that supports multiple clip PARs, the output PAR is the Extent's (Format: the Format PAR; Project and
//   Default: the project's; Size with Reformat: 1) and the format, but for Default, uses it; on a host that doesn't,
//   no PAR is set, and the format uses the PAR the output has there, the connected Source's, else the project's;
//   Size without Reformat sets neither; on both, the RoD of Extent Format is the format's canonical extent.
// Why: GeneratorPlugin cast the Extent and Format values to their enums (an unknown Format then wrote a PAR of
// -1) and indexed its components map with the Output Components value, all undefined outside the options. Also
// built as functional_generator_choices_sanitize (-fsanitize=enum), which stops at the load of a
// GeneratorExtentEnum or EParamFormat outside its values. The time domain was always Frame Range (1-1 by default), so a
// generator drawn over a clip reported one frame, where the reference host reports the input's frame range; From Source
// gives that, and the released versions keep it unchecked, so that their projects keep their frames. It set the output
// PAR on hosts without multiple clip PARs, which may refuse it (HostSupport does), and a format computed with that PAR,
// which disagreed with the PAR the output had.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <new>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "MockHost.h"
#include "SxCheck.h"

#include "ofxsFormatResolution.h"
#include "ofxsGenerator.h"

namespace {

typedef std::vector<double> V;

void
check(bool ok,
      const char* what,
      int value)
{
    if ( !SxCheck::count(ok) ) {
        std::printf("FAIL: %s (value %d)\n", what, value);
    }
}

class TestGenerator
    : public GeneratorPlugin
{
public:
    // overridesSrcClip: getSrcClip() returns the Source clip (as Radial), else 0 (as CheckerBoard, which has one)
    TestGenerator(OfxImageEffectHandle handle,
                  bool hasSource,
                  bool overridesSrcClip)
        : GeneratorPlugin(handle, true, true, true, true, true)
        , _srcClip( (hasSource && overridesSrcClip) ? fetchClip(kOfxImageEffectSimpleSourceClipName) : NULL )
    {
    }

    bool rod(OfxRectD& r) { return getRegionOfDefinition(0., r); }

    // the time domain action (GeneratorPlugin's is private and final)
    bool timeDomain(OfxRangeD& r) { return static_cast<OFX::ImageEffect&>(*this).getTimeDomain(r); }

    // the instance changed action for a param edited by the user, or for a clip
    void paramChanged(const std::string& name)
    {
        OFX::InstanceChangedArgs args;
        args.reason = OFX::eChangeUserEdit;
        args.time = 0.;
        changedParam(args, name);
    }

    void clipChanged(const std::string& name,
                     OFX::InstanceChangeReason reason = OFX::eChangeUserEdit)
    {
        OFX::InstanceChangedArgs args;
        args.reason = reason;
        args.time = 0.;
        changedClip(args, name);
    }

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
    OFX::Clip* getSrcClip() const OVERRIDE { return _srcClip; }

    void render(const OFX::RenderArguments& /*args*/) OVERRIDE {}

    OFX::Clip* _srcClip;
};

// the Source input of the fake host's instance: none (as Constant), or one that is not connected or connected
enum class Source
{
    eNone,
    eDisconnected,
    eConnected,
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
             int outputBitDepth = 0,
             Source source = Source::eNone,
             bool fromSource = false,
             const char* context = kOfxImageEffectContextGeneral,
             bool overridesSrcClip = true,
             int reformat = -1) // the Reformat checkbox (only Natron defines it): -1 if not defined
        : mock(NULL)
    {
        mock.props.s[kOfxImageEffectPropContext] = { context };
        mock.props.d[kOfxImageEffectPropProjectPixelAspectRatio] = { 1. };
        mock.props.d[kOfxImageEffectPropProjectSize] = { 640., 480. };
        mock.props.d[kOfxImageEffectPropProjectOffset] = { 0., 0. };
        mock.props.d[kOfxImageEffectPropProjectExtent] = { 640., 480. };
        SxMock::Props& out = mock.addClip(kOfxImageEffectOutputClipName);
        out.i[kOfxImageClipPropConnected] = { 0 };
        out.s[kOfxImageEffectPropSupportedComponents] = { kOfxImageComponentRGBA, kOfxImageComponentAlpha };
        if (source != Source::eNone) {
            SxMock::Props& src = mock.addClip(kOfxImageEffectSimpleSourceClipName);
            src.i[kOfxImageClipPropConnected] = { source == Source::eConnected };
            src.d[kOfxImageEffectPropFrameRange] = { 10., 50. };
            src.d[kOfxImagePropPixelAspectRatio] = { 0.5 };
        }
        mock.addParam(kParamGeneratorExtent, kOfxParamTypeChoice, V{(double)extent});
        mock.addParam(kParamGeneratorFormat, kOfxParamTypeChoice, V{0.});
        mock.addParam(kParamGeneratorSize, kOfxParamTypeInteger2D, V{720., 576.});
        mock.addParam(kParamGeneratorPAR, kOfxParamTypeDouble, V{16. / 15.});
        if (reformat >= 0) {
            mock.addParam(kParamGeneratorReformat, kOfxParamTypeBoolean, V{(double)reformat});
        }
        mock.addParam(kParamRectangleInteractBtmLeft, kOfxParamTypeDouble2D, V{0., 0.});
        mock.addParam(kParamRectangleInteractSize, kOfxParamTypeDouble2D, V{100., 100.});
        mock.addParam(kParamGeneratorCenter, kOfxParamTypePushButton);
        mock.addParam(kParamRectangleInteractInteractive, kOfxParamTypeBoolean, V{0.});
        mock.addParam(kParamGeneratorOutputComponents, kOfxParamTypeChoice, V{(double)outputComponents});
        mock.addParam(kParamGeneratorOutputBitDepth, kOfxParamTypeChoice, V{(double)outputBitDepth});
        // Frame Range and From Source where generatorDescribeFrameRange defines them, the general context
        if (std::strcmp(context, kOfxImageEffectContextGeneral) == 0) {
            mock.addParam(kParamGeneratorRange, kOfxParamTypeInteger2D, V{3., 7.});
            mock.addParam(kParamGeneratorRangeFromSource, kOfxParamTypeBoolean, V{fromSource ? 1. : 0.});
        }
        std::memset( storage, 0x5a, sizeof(storage) );
        plugin = new (storage) TestGenerator(mock.handle(), source != Source::eNone, overridesSrcClip);
    }

    ~Instance() { plugin->~TestGenerator(); }

    // Frame Range's values, and whether it is enabled
    double range(int dim) const { return mock.params.params.at(kParamGeneratorRange)->value[dim]; }

    bool rangeEnabled() const { return mock.params.params.at(kParamGeneratorRange)->props.i.at(kOfxParamPropEnabled)[0] != 0; }

    // the Source clip's properties
    SxMock::Props& source() { return *mock.clips.at(kOfxImageEffectSimpleSourceClipName); }

    Instance(const Instance&) = delete;
    Instance& operator=(const Instance&) = delete;

    // the out args of getClipPreferences, with the Output clip's components, depth and PAR named as HostSupport names
    // them; it writes only what it sets
    SxMock::Props clipPreferences()
    {
        SxMock::Props out;
        std::map<std::string, std::string> components, depths, pars;
        components[kOfxImageEffectOutputClipName] = "OfxImageClipPropComponents_Output";
        depths[kOfxImageEffectOutputClipName] = "OfxImageClipPropDepth_Output";
        pars[kOfxImageEffectOutputClipName] = "OfxImageClipPropPAR_Output";
        OFX::ClipPreferencesSetter setter(OFX::PropertySet( out.handle() ), depths, components, pars);
        plugin->clipPreferences(setter);

        return out;
    }

    // the components (or, with depth, the bit depth) that getClipPreferences sets on the Output clip, "(not set)"
    // if it sets none (an unknown one, set by an unchecked index, would be another string, even an empty one)
    std::string outputComponents(bool depth = false)
    {
        SxMock::Props out = clipPreferences();
        const std::string prop = depth ? "OfxImageClipPropDepth_Output" : "OfxImageClipPropComponents_Output";

        return out.s.count(prop) ? out.s[prop][0] : std::string("(not set)");
    }
};
// paramDefine of the fake host (which has none): the param, in the effect's param set
OfxStatus
paramDefine(OfxParamSetHandle paramSet,
            const char* paramType,
            const char* name,
            OfxPropertySetHandle* propertySet)
{
    std::unique_ptr<SxMock::Param>& p = reinterpret_cast<SxMock::ParamSet*>(paramSet)->params[name];
    p.reset(new SxMock::Param);
    p->name = name;
    p->type = paramType;
    *propertySet = p->props.handle();

    return kOfxStatOK;
}

// generatorDescribeFrameRange defines Frame Range and From Source, with the given default, in the general context only
void
testDescribeFrameRange()
{
    static OfxParameterSuiteV1 prs = *OFX::Private::gParamSuite;
    prs.paramDefine = paramDefine;
    OfxParameterSuiteV1* const saved = OFX::Private::gParamSuite;
    OFX::Private::gParamSuite = &prs;
    for (OFX::ContextEnum context : { OFX::eContextGeneral, OFX::eContextGenerator }) {
        for ( GeneratorFrameRangeEnum frameRangeDefault : { GeneratorFrameRangeEnum::eGeneratorFrameRangeParam,
                                                            GeneratorFrameRangeEnum::eGeneratorFrameRangeFromSource } ) {
            SxMock::Effect mock(NULL);
            OFX::ImageEffectDescriptor desc( mock.handle() );
            OFX::generatorDescribeFrameRange(NULL, desc, context, frameRangeDefault);
            const bool general = (context == OFX::eContextGeneral);
            const auto& params = mock.params.params;
            check( (params.count(kParamGeneratorRange) != 0) == general && (params.count(kParamGeneratorRangeFromSource) != 0) == general,
                   general ? "Frame Range and From Source are defined in the general context" :
                   "Frame Range and From Source are not defined in the generator context", static_cast<int>(frameRangeDefault) );
            if (general && params.count(kParamGeneratorRangeFromSource)) {
                const auto& i = params.at(kParamGeneratorRangeFromSource)->props.i;
                const bool checked = (frameRangeDefault == GeneratorFrameRangeEnum::eGeneratorFrameRangeFromSource);
                check( i.count(kOfxParamPropDefault) && (i.at(kOfxParamPropDefault)[0] != 0) == checked,
                       "From Source's default is the one given", static_cast<int>(frameRangeDefault) );
            }
        }
    }
    OFX::Private::gParamSuite = saved;
}

// From Source on an instance in the general context with a connected Source of range 10-50 and Frame Range 3-7:
// checking it writes 10-50 once, in an edit block, and disables Frame Range; changedClip follows the Source; unchecking
// enables Frame Range, which keeps the values
void
testFromSource(SxMock::Host& host)
{
    Instance in(eGeneratorExtentDefault, 0, 0, Source::eConnected, false);
    OfxRangeD r = { 0., 0. };
    check(in.rangeEnabled() && in.plugin->timeDomain(r) && (r.min == 3.) && (r.max == 7.),
          "unchecked: Frame Range is enabled and gives the time domain", 0);
    in.mock.params.params[kParamGeneratorRangeFromSource]->value[0] = 1.;
    host.writes.clear();
    const int begun = host.editBlocksBegun, ended = host.editBlocksEnded;
    in.plugin->paramChanged(kParamGeneratorRangeFromSource);
    check(!in.rangeEnabled() && (in.range(0) == 10.) && (in.range(1) == 50.) && (host.writes.size() == 1) &&
          (host.editBlocksBegun == begun + 1) && (host.editBlocksEnded == ended + 1),
          "checking From Source disables Frame Range and writes the Source's range once, in an edit block", 0);
    // the same Source again: nothing is written, and no edit block begins
    host.writes.clear();
    in.plugin->clipChanged(kOfxImageEffectSimpleSourceClipName);
    check(host.writes.empty() && (host.editBlocksBegun == begun + 1), "an unchanged Source writes nothing", 0);
    // an upstream range change without changedClip: the time domain is the live range, Frame Range not yet updated
    in.source().d[kOfxImageEffectPropFrameRange] = { 20., 30. };
    check(in.plugin->timeDomain(r) && (r.min == 20.) && (r.max == 30.) && (in.range(0) == 10.),
          "the time domain is the Source's live range", 0);
    // another clip's change writes nothing; Source's writes its range
    in.plugin->clipChanged(kOfxImageEffectOutputClipName);
    check(host.writes.empty(), "another clip's change writes nothing", 0);
    in.plugin->clipChanged(kOfxImageEffectSimpleSourceClipName);
    check( (in.range(0) == 20.) && (in.range(1) == 30.), "changedClip writes the Source's new range", 0 );
    // disconnected: 1-1, in the time domain and in Frame Range
    in.source().i[kOfxImageClipPropConnected] = { 0 };
    in.plugin->clipChanged(kOfxImageEffectSimpleSourceClipName);
    check(in.plugin->timeDomain(r) && (r.min == 1.) && (r.max == 1.) && (in.range(0) == 1.) && (in.range(1) == 1.),
          "a disconnected Source gives 1-1", 0);
    // reconnected to a Source of another range
    in.source().i[kOfxImageClipPropConnected] = { 1 };
    in.source().d[kOfxImageEffectPropFrameRange] = { -5., 12. };
    in.plugin->clipChanged(kOfxImageEffectSimpleSourceClipName);
    check(in.plugin->timeDomain(r) && (r.min == -5.) && (r.max == 12.) && (in.range(0) == -5.) && (in.range(1) == 12.),
          "a reconnected Source gives its own range", 0);
    // unchecked: Frame Range is enabled again and gives the time domain, with the values it shows
    in.mock.params.params[kParamGeneratorRangeFromSource]->value[0] = 0.;
    host.writes.clear();
    in.plugin->paramChanged(kParamGeneratorRangeFromSource);
    in.source().d[kOfxImageEffectPropFrameRange] = { 100., 200. };
    in.plugin->clipChanged(kOfxImageEffectSimpleSourceClipName);
    check(in.rangeEnabled() && host.writes.empty() && in.plugin->timeDomain(r) && (r.min == -5.) && (r.max == 12.),
          "unchecking enables Frame Range, which then gives the time domain and doesn't follow Source", 0);
}

// From Source converts the Source's range to whole frames within int, the same in the time domain and in Frame Range
void
testSourceRanges()
{
    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double imin = std::numeric_limits<int>::min(), imax = std::numeric_limits<int>::max();
    struct Case { double min, max, frameMin, frameMax; const char* what; };
    const Case cases[] = {
        { 0.5, 10.5, 0., 11., "0.5-10.5 gives the frames that contain it, 0-11" },
        { -2.25, -1.75, -3., -1., "-2.25..-1.75 gives -3..-1" },
        { imin, imax, imin, imax, "INT_MIN..INT_MAX (Natron's infinite range) is kept" },
        { -inf, inf, imin, imax, "-inf..inf gives INT_MIN..INT_MAX" },
        { -DBL_MAX, DBL_MAX, imin, imax, "-DBL_MAX..DBL_MAX gives INT_MIN..INT_MAX" },
        { nan, nan, 1., 1., "NaN gives 1-1" },
    };
    for (const Case& c : cases) {
        Instance in(eGeneratorExtentDefault, 0, 0, Source::eConnected, true);
        in.source().d[kOfxImageEffectPropFrameRange] = { c.min, c.max };
        OfxRangeD r = { 0., 0. };
        check(in.plugin->timeDomain(r) && (r.min == c.frameMin) && (r.max == c.frameMax),
              (std::string("time domain: ") + c.what).c_str(), 0);
        in.plugin->clipChanged(kOfxImageEffectSimpleSourceClipName);
        check( (in.range(0) == c.frameMin) && (in.range(1) == c.frameMax), (std::string("Frame Range: ") + c.what).c_str(), 0 );
    }
}

// From Source on a project load, with a Frame Range saved stale (3-7) and Source 10-50: the time domain is the
// Source's at once, and the host's kOfxChangePluginEdited changedClip after the load updates Frame Range, once;
// From Source reads the Source clip of a plug-in whose getSrcClip() doesn't return it (as CheckerBoard); a generator
// without a Source clip gives 1-1
void
testFromSourceLoadAndClips(SxMock::Host& host)
{
    OfxRangeD r = { 0., 0. };
    for (bool overridesSrcClip : { true, false }) {
        Instance in(eGeneratorExtentDefault, 0, 0, Source::eConnected, true, kOfxImageEffectContextGeneral, overridesSrcClip);
        const char* what = overridesSrcClip ? "getSrcClip() is Source" : "getSrcClip() is 0";
        check(in.plugin->timeDomain(r) && (r.min == 10.) && (r.max == 50.) && (in.range(0) == 3.) && !in.rangeEnabled(),
              (std::string("load: the Source's time domain with a stale Frame Range, disabled; ") + what).c_str(), 0);
        host.writes.clear();
        in.plugin->clipChanged(kOfxImageEffectSimpleSourceClipName, OFX::eChangePluginEdit);
        check( (in.range(0) == 10.) && (in.range(1) == 50.) && (host.writes.size() == 1),
               (std::string("load: the kOfxChangePluginEdited changedClip updates Frame Range once; ") + what).c_str(), 0 );
        host.writes.clear();
        in.plugin->clipChanged(kOfxImageEffectSimpleSourceClipName, OFX::eChangePluginEdit);
        check(host.writes.empty(), (std::string("load: a second changedClip writes nothing; ") + what).c_str(), 0);
    }
    {
        Instance in(eGeneratorExtentDefault, 0, 0, Source::eNone, false);
        in.mock.params.params[kParamGeneratorRangeFromSource]->value[0] = 1.;
        in.plugin->paramChanged(kParamGeneratorRangeFromSource);
        check(in.plugin->timeDomain(r) && (r.min == 1.) && (r.max == 1.) && (in.range(0) == 1.) && (in.range(1) == 1.) &&
              !in.rangeEnabled(), "no Source clip: checking From Source gives 1-1", 0);
    }
}
// The output PAR and format that getClipPreferences sets. On a host that supports multiple clip PARs: the Extent's PAR
// and, but for Default, the format with that PAR, with or without a connected Source. On a host that doesn't: no PAR
// (the plug-in may not remap the PARs), and the format with the PAR the output has there, the connected Source's, else
// (no Source, or a disconnected one, whose PAR 0.5 is not used) the project's (ofxClipPreferences.rst: "the smallest on
// all the inputs"). The project's PAR (2) and the Source's (0.5) differ from 1 and from each other, so that each case
// tells them apart. The rule uses only the host's property. The RoD of Extent Format is the format's canonical extent
// on both hosts.
void
testOutputPar()
{
    // the host's property, restored on the way out
    struct HostPARs
    {
        OFX::ImageEffectHostDescription* hd = OFX::getImageEffectHostDescription();
        const bool saved = hd->supportsMultipleClipPARs;
        ~HostPARs() { hd->supportsMultipleClipPARs = saved; }
    } hostPARs;
    struct Format
    {
        int width, height; // 0 x 0 if no format is set
    };
    struct Case
    {
        GeneratorExtentEnum extent;
        int reformat; // the Reformat checkbox, -1 if not defined
        double par; // the PAR set with multiple clip PARs, 0 if none
        Format withPARs; // the format set with multiple clip PARs
        Format project; // without them, and no Source or a disconnected one: the format at the project's PAR (2)
        Format source; // without them, a Source connected: the format at its PAR (0.5)
    };
    // Format: 720x576 at PAR 16/15 (768x576 canonical); Project: 640x480 canonical; Default: the host's RoD, so no
    // format; Size: 100x100 canonical, with PAR 1 and a format only with Reformat
    const Case cases[] = {
        { eGeneratorExtentFormat, -1, 16. / 15., { 720, 576 }, { 384, 576 }, { 1536, 576 } },
        { eGeneratorExtentProject, -1, 2., { 320, 480 }, { 320, 480 }, { 1280, 480 } },
        { eGeneratorExtentDefault, -1, 2., { 0, 0 }, { 0, 0 }, { 0, 0 } },
        { eGeneratorExtentSize, 1, 1., { 100, 100 }, { 50, 100 }, { 200, 100 } },
        { eGeneratorExtentSize, 0, 0., { 0, 0 }, { 0, 0 }, { 0, 0 } },
    };
    for (bool multiplePARs : { false, true }) {
        hostPARs.hd->supportsMultipleClipPARs = multiplePARs;
        for (const Case& c : cases) {
            for (Source source : { Source::eNone, Source::eDisconnected, Source::eConnected }) {
                Instance in(c.extent, 0, 0, source, false, kOfxImageEffectContextGeneral, true, c.reformat);
                in.mock.props.d[kOfxImageEffectPropProjectPixelAspectRatio] = { 2. };
                SxMock::Props out = in.clipPreferences();
                const bool parSet = out.d.count("OfxImageClipPropPAR_Output") != 0;
                const std::string what = std::string(multiplePARs ? "host with" : "host without") + " multiple clip PARs, " +
                                         (source == Source::eConnected ? "Source connected" :
                                          source == Source::eDisconnected ? "Source disconnected" : "no Source") +
                                         (c.reformat == 1 ? ", Reformat" : c.reformat == 0 ? ", no Reformat" : "") + ", Extent";
                if (multiplePARs && (c.par != 0.)) {
                    check(parSet && (out.d["OfxImageClipPropPAR_Output"][0] == c.par), (what + ": the Extent's PAR").c_str(), c.extent);
                } else {
                    check(!parSet, (what + ": no output PAR").c_str(), c.extent);
                }
                // the RoD is the Extent's canonical region on every host (Format: 768x576, the 720x576 format at its
                // PAR): the generators draw in canonical coordinates, so a host that keeps its own PAR gets the format's
                // canonical extent in its own pixels (the format below), not the format's pixel size
                if (c.extent == eGeneratorExtentFormat) {
                    OfxRectD rod = { 0., 0., 0., 0. };
                    check(in.plugin->rod(rod) && (rod.x1 == 0.) && (std::abs(rod.x2 - 768.) < 1e-9) && (rod.y1 == 0.) && (rod.y2 == 576.),
                          (what + ": the RoD is the format's canonical extent").c_str(), c.extent);
                }
                const Format& f = multiplePARs ? c.withPARs : (source == Source::eConnected) ? c.source : c.project;
                if (f.width == 0) {
                    check(out.i.count(kOfxImageClipPropFormat) == 0, (what + ": no format").c_str(), c.extent);
                } else {
                    const std::vector<int> format = { 0, 0, f.width, f.height };
                    check(out.i.count(kOfxImageClipPropFormat) && (out.i[kOfxImageClipPropFormat] == format),
                          (what + ": the format with the output's PAR").c_str(), c.extent);
                }
            }
        }
    }
}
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

    // the time domain: Frame Range (3-7) with From Source unchecked, with it checked the connected Source's frame range
    // (10-50) or 1-1; always the host's in the generator context
    for ( const char* context : { kOfxImageEffectContextGeneral, kOfxImageEffectContextGenerator } ) {
        const bool general = (std::strcmp(context, kOfxImageEffectContextGeneral) == 0);
        for (bool fromSource : { false, true }) {
            for (Source source : { Source::eNone, Source::eDisconnected, Source::eConnected }) {
                Instance in(eGeneratorExtentDefault, 0, 0, source, fromSource, context);
                OfxRangeD range = { 0., 0. };
                const bool trapped = in.plugin->timeDomain(range);
                const std::string what = std::string(general ? "general" : "generator") + " context, From Source " +
                                         (fromSource ? "checked" : "unchecked") + ", Source " +
                                         (source == Source::eNone ? "absent" : source == Source::eConnected ? "connected" : "disconnected");
                if (!general) {
                    check(!trapped, (what + ": the host's time domain").c_str(), 0);
                } else if (!fromSource) {
                    check(trapped && (range.min == 3.) && (range.max == 7.) && in.rangeEnabled(),
                          (what + ": Frame Range, enabled").c_str(), 0);
                } else if (source == Source::eConnected) {
                    check(trapped && (range.min == 10.) && (range.max == 50.) && !in.rangeEnabled(),
                          (what + ": the Source's frame range, Frame Range disabled").c_str(), 0);
                } else {
                    check(trapped && (range.min == 1.) && (range.max == 1.) && !in.rangeEnabled(),
                          (what + ": 1-1, Frame Range disabled").c_str(), 0);
                }
            }
        }
    }
    static_assert(ofxsGeneratorFrameRangeFromMajor(1, 2) == GeneratorFrameRangeEnum::eGeneratorFrameRangeParam &&
                  ofxsGeneratorFrameRangeFromMajor(2, 2) == GeneratorFrameRangeEnum::eGeneratorFrameRangeFromSource &&
                  ofxsGeneratorFrameRangeFromMajor(3, 2) == GeneratorFrameRangeEnum::eGeneratorFrameRangeFromSource,
                  "From Source is checked by default from the first major given on");
    testFromSource(host);
    testSourceRanges();
    testFromSourceLoadAndClips(host);
    testDescribeFrameRange();
    testOutputPar();

    return SxCheck::summary("generator choices");
}
