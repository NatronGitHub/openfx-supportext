// functional_mask_from_input: the Mask From Input and Inject helpers (ofxsMaskFromInput.h, ofxsInjectProcessor.h), on
// the fake host of common/MockHost.h, with a paramDefine and a plane suite of its own (as functional_multiplane).
//
// What it checks:
// - the hard-coded layers are DisparityLeft, DisparityRight, Backward and Forward, in that order; the color and
//   Inject plane strings; None by its name, or by its label on a host without names;
// - findChannelOption() finds a channel by its name, or by its label: a color channel is its RGBA index in the color
//   layer, another layer's channel its index in that layer; a label is not a name; an unknown layer is missing;
// - getColorChannelComponentIndex(): the RGBA index in RGBA and RGB images, alpha only in Alpha images, R and G in
//   XY images (Natron's two-channel images, motion vectors or a UV pass);
// - the described menu (Factory::describeInContextAddInputChannelChoice()): the literal fixed list (labels, names and
//   hints) without the multiplane suites; None, the 4 color channels and the 8 channels of the hard-coded layers
//   without dynamic choices; None and the 4 color channels with them; the hints "<label> of <input>."; default 0,
//   not animated, a clip preferences slave param;
// - the Inject param (Factory::describeInContextAddInjectParam()): its name "inject", label, default off, not
//   animated, a clip preferences slave param, and its hint, with and without Fringe (Copy's text, byte for byte);
// - hostHasPlaneSuiteV2() and hostHasDynamicChoices() follow the host's multiplane flag, plane suite and dynamic
//   choices;
// - updateInputChannelMenu() lists the input's own layers (a custom one and a hard-coded one), resets an unchanged
//   menu to the same options, and does nothing for the other menus or without dynamic choices;
// - getInputChannel(): None; on the fixed list R, G, B, A of the color layer; a layer that only the input has, by its
//   name and by its label; a layer that the input lost; a hard-coded layer that the input doesn't list, found in the
//   hard-coded layers menu only; the alpha of an RGB input is missing, of a disconnected one
//   is not; the green of an XY input is its Y, its blue missing; a negative value or an index past the options is
//   missing on both kinds of menus;
// - updateInputChannelMenu() keeps the selected option of a layer that the input lost (as
//   FetchChoiceParamOptions::keepMissingOption does), with and without option names: last, once, with its name and
//   label, a custom layer (depth.Z) and a hard-coded one (Forward.U); getInputChannel() gives missing for it; the menu
//   is reset to the same options on the next update; when the layer comes back, it is back in its place, and the
//   input's channel again; while the input is disconnected, the kept option stays and is a channel (a mask of 0);
//   the kept option has the hint of the others; a value that is not an option adds nothing. The fake host keeps the
//   index when the options change; Natron (2.5.0 and 2.6) selects the same option name again, which the test
//   does by hand;
// - the menu of the input's layers is described with kNatronOfxParamPropChoiceKeepsMissingOption, the others without;
//   at a load whose saved option (depth.Z, Forward.U) the input lacks, given by the host after the described options
//   with its name as its label (with option names, as Natron, the host with the property), updateInputChannelMenu()
//   keeps it last, selected, with that label, and missing, with no other layer and with another one; when the input
//   gets the layer back, the option is in its place with its own label, and the input's channel; a preset loaded onto
//   an existing instance whose menu already lists the input's layers: the saved option that the host appends is kept
//   the same way; an input with only the color layer and nothing kept gets its options set too. It sets the options
//   at every update, though they may not change: a host may remove an option that it appended at load unless the
//   plug-in sets that menu's options before the host checks;
// - InjectProcessor writes the mask component into every component of the output, 0 outside the mask image and
//   without one, and 0 for a component index past the mask's pixel (in release builds; debug builds assert).
// Why: these helpers replace the copies in openfx-misc's Copy and HueShift, whose saved projects store the option
// names and the Inject param; a renamed option, a lookup that resolves to another channel, or a read past a mask
// pixel would change their output. A menu rebuilt without the selected option moves its value to another option
// (Natron 2.6 gives the default, None: the Mask input), so the plug-in would mask with another channel instead of
// failing (Natron#3161).
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "MockHost.h"
#include "SxCheck.h"

#include "ofxsInjectProcessor.h"
#include "ofxsMaskFromInput.h"
#include "ofxsMacros.h" // OVERRIDE

#if defined(OFX_EXTENSIONS_NATRON) && !defined(kNatronOfxParamPropChoiceKeepsMissingOption)
// as ofxsMultiPlane.cpp, for an openfx without the property
#define kNatronOfxParamPropChoiceKeepsMissingOption "NatronOfxParamPropChoiceKeepsMissingOption"
#endif

namespace {

using OFX::MultiPlane::ImagePlaneDesc;
using OFX::MultiPlane::InputChannel;
using OFX::MultiPlane::InputChannelMenu;
namespace MP = OFX::MultiPlane;

using SxCheck::check;

bool
isChannel(const InputChannel& c,
          const std::string& plane,
          int index)
{
    return (c.kind == InputChannel::eKindChannel) && (c.plane == plane) && (c.index == index);
}

std::string
channelName(const ImagePlaneDesc& plane,
            int k,
            bool label)
{
    std::string id, l;
    plane.getChannelOption(k, &id, &l);

    return label ? l : id;
}

// the host: the plane suite (only fetched), and paramDefine (the descriptors' params, with option names)
FnOfxImageEffectPlaneSuiteV2 gPlaneSuite;
bool gHasPlaneSuite = true;

const void*
fetchSuite(OfxPropertySetHandle,
           const char* name,
           int version)
{
    return ( gHasPlaneSuite && (std::strcmp(name, kFnOfxImageEffectPlaneSuite) == 0) && (version == 2) ) ? &gPlaneSuite : NULL;
}

OfxHost gHost = { NULL, fetchSuite };

OfxStatus
paramDefine(OfxParamSetHandle paramSet,
            const char* paramType,
            const char* name,
            OfxPropertySetHandle* propertySet)
{
    SxMock::ParamSet* ps = reinterpret_cast<SxMock::ParamSet*>(paramSet);
    std::unique_ptr<SxMock::Param>& p = ps->params[name];
    p.reset(new SxMock::Param);
    p->name = name;
    p->type = paramType;
    if ( std::string(paramType) == kOfxParamTypeChoice ) {
        p->props.s[kOfxParamPropChoiceOption]; // no option yet
        p->props.s[kOfxParamPropChoiceEnum];
#ifdef OFX_EXTENSIONS_TUTTLE
        p->props.s[kOfxParamPropChoiceLabelOption]; // the option hints
#endif
    }
    *propertySet = p->props.handle();

    return kOfxStatOK;
}

int
neverAbort(OfxImageEffectHandle)
{
    return 0;
}

const char* const kMenu = "maskChannelInput";

// an effect instance with the Choice param kMenu and the clip Source
class TestEffect
    : public OFX::ImageEffect
{
public:
    explicit TestEffect(OfxImageEffectHandle handle)
        : OFX::ImageEffect(handle)
        , menu( fetchChoiceParam(kMenu) )
        , source( fetchClip(kOfxImageEffectSimpleSourceClipName) )
    {
    }

    OFX::ChoiceParam* menu;
    OFX::Clip* source;

private:
    void render(const OFX::RenderArguments& /*args*/) OVERRIDE {}
};

void
testPureFunctions()
{
    const std::vector<const ImagePlaneDesc*>& hardCoded = ImagePlaneDesc::getHardCodedNonColorPlanes();
    check(hardCoded.size() == 4 &&
          *hardCoded[0] == ImagePlaneDesc::getDisparityLeftComponents() &&
          *hardCoded[1] == ImagePlaneDesc::getDisparityRightComponents() &&
          *hardCoded[2] == ImagePlaneDesc::getBackwardMotionComponents() &&
          *hardCoded[3] == ImagePlaneDesc::getForwardMotionComponents(),
          "hard-coded layers: DisparityLeft, DisparityRight, Backward, Forward");

    const ImagePlaneDesc& rgba = ImagePlaneDesc::getRGBAComponents();
    const ImagePlaneDesc& forward = ImagePlaneDesc::getForwardMotionComponents();
    const std::string& color = MP::getColorPlaneString();
    check(color == kFnOfxImagePlaneColour, "the color plane string");
    const std::vector<ImagePlaneDesc> planes = {rgba, forward};
    const std::string forwardString = ImagePlaneDesc::mapPlaneToOFXPlaneString(forward);
    for (bool byLabel : {false, true}) {
        for (int k = 0; k < 4; ++k) {
            check(isChannel(MP::findChannelOption(planes, channelName(rgba, k, byLabel), byLabel), color, k),
                  byLabel ? "find: a color channel by its label" : "find: a color channel by its name");
        }
        check(isChannel(MP::findChannelOption(planes, channelName(forward, 1, byLabel), byLabel), forwardString, 1),
              byLabel ? "find: a layer's channel by its label" : "find: a layer's channel by its name");
        check(MP::findChannelOption(planes, "depth.Z", byLabel).kind == InputChannel::eKindMissing,
              "find: a layer that no plane has is missing");
    }
    check(channelName(forward, 0, true) != channelName(forward, 0, false) &&
          MP::findChannelOption(planes, channelName(forward, 0, true), false).kind == InputChannel::eKindMissing,
          "find: a label is not looked up as a name");

    check(MP::isNoneOption("none", false) && MP::isNoneOption("None", true) &&
          !MP::isNoneOption("None", false) && !MP::isNoneOption("", true),
          "None: its name, or its label on a host without names");

    const ImagePlaneDesc inject = ImagePlaneDesc::mapOFXPlaneStringToPlane( MP::getInjectPlaneString() );
    check(inject.getPlaneID() == "mask" && inject.getNumComponents() == 1 && inject.getChannels()[0] == "a",
          "Inject: the one-channel layer mask, channel a");

    using OFX::ePixelComponentAlpha;
    using OFX::ePixelComponentRGB;
    using OFX::ePixelComponentRGBA;
    check(MP::getColorChannelComponentIndex(ePixelComponentRGBA, 0) == 0 && MP::getColorChannelComponentIndex(ePixelComponentRGBA, 3) == 3 &&
          MP::getColorChannelComponentIndex(ePixelComponentRGB, 2) == 2 && MP::getColorChannelComponentIndex(ePixelComponentRGB, 3) == -1 &&
          MP::getColorChannelComponentIndex(ePixelComponentAlpha, 3) == 0 && MP::getColorChannelComponentIndex(ePixelComponentAlpha, 0) == -1 &&
          MP::getColorChannelComponentIndex(ePixelComponentRGBA, 4) == -1 && MP::getColorChannelComponentIndex(ePixelComponentRGBA, -1) == -1 &&
          MP::getColorChannelComponentIndex(OFX::ePixelComponentNone, 0) == -1,
          "the component index of a color channel");
    check(MP::getColorChannelComponentIndex(OFX::ePixelComponentXY, 0) == 0 && MP::getColorChannelComponentIndex(OFX::ePixelComponentXY, 1) == 1 &&
          MP::getColorChannelComponentIndex(OFX::ePixelComponentXY, 2) == -1 && MP::getColorChannelComponentIndex(OFX::ePixelComponentXY, 3) == -1,
          "the component index of a color channel in an XY image: R and G, not B or A");
}

// a property of the fake host, empty if it is not set
std::vector<std::string>
strs(const SxMock::Props& props,
     const char* name)
{
    const auto it = props.s.find(name);

    return ( it == props.s.end() ) ? std::vector<std::string>() : it->second;
}

std::vector<int>
ints(const SxMock::Props& props,
     const char* name)
{
    const auto it = props.i.find(name);

    return ( it == props.i.end() ) ? std::vector<int>() : it->second;
}

bool
isSlave(const SxMock::Effect& mock,
        const std::string& name)
{
    const auto it = mock.props.s.find(kOfxImageEffectPropClipPreferencesSlaveParam);

    return ( it != mock.props.s.end() ) && ( std::find(it->second.begin(), it->second.end(), name) != it->second.end() );
}

void
testDescribe()
{
    for (InputChannelMenu menu : {InputChannelMenu::eFixed, InputChannelMenu::eHardCodedLayers, InputChannelMenu::eInputLayers}) {
        SxMock::Effect mock(NULL);
        OFX::ImageEffectDescriptor desc( mock.handle() );
        MP::Factory::describeInContextAddInputChannelChoice(desc, NULL, kMenu, "Mask From B", "the hint", "B", menu);
        const SxMock::Param& p = *mock.params.params[kMenu];
        const std::vector<std::string> labels = strs(p.props, kOfxParamPropChoiceOption);
        const std::vector<std::string> names = strs(p.props, kOfxParamPropChoiceEnum);
        const std::string what = (menu == InputChannelMenu::eFixed) ? "fixed list" :
                                 (menu == InputChannelMenu::eHardCodedLayers) ? "hard-coded layers" : "input layers";
        if (menu == InputChannelMenu::eFixed) {
            check(labels == std::vector<std::string>{"None", "R", "G", "B", "A"}, "described " + what + ": the labels");
            check(names == std::vector<std::string>{"none", "r", "g", "b", "a"}, "described " + what + ": the names");
#ifdef OFX_EXTENSIONS_TUTTLE
            check(strs(p.props, kOfxParamPropChoiceLabelOption) ==
                  std::vector<std::string>{"No channel.", "The red channel.", "The green channel.", "The blue channel.",
                                           "The alpha channel."}, "described " + what + ": the hints");
#endif
        } else {
            const std::size_t n = (menu == InputChannelMenu::eHardCodedLayers) ? 13 : 5;
            check(labels.size() == n && names.size() == n, "described " + what + ": None, the channels");
            const ImagePlaneDesc& rgba = ImagePlaneDesc::getRGBAComponents();
            check(!labels.empty() && labels[0] == "None" && names[0] == "none", "described " + what + ": None first");
            check(labels.size() == n && labels[4] == channelName(rgba, 3, true) && names[4] == channelName(rgba, 3, false),
                  "described " + what + ": the color alpha, named by getChannelOption()");
            if (menu == InputChannelMenu::eHardCodedLayers) {
                const ImagePlaneDesc& forward = ImagePlaneDesc::getForwardMotionComponents();
                check(labels.size() == n && names[12] == channelName(forward, 1, false),
                      "described " + what + ": Forward's second channel last");
            }
#ifdef OFX_EXTENSIONS_TUTTLE
            const std::vector<std::string> hints = strs(p.props, kOfxParamPropChoiceLabelOption);
            check(hints.size() == n && hints[0] == "No channel." && hints[1] == labels[1] + " of B.",
                  "described " + what + ": the hints");
#endif
        }
        check(ints(p.props, kOfxParamPropDefault) == std::vector<int>{0}, "described " + what + ": default None");
        check(ints(p.props, kOfxParamPropAnimates) == std::vector<int>{0}, "described " + what + ": not animated");
        check(isSlave(mock, kMenu), "described " + what + ": a clip preferences slave param");
#ifdef OFX_EXTENSIONS_NATRON
        // the menu of the input's layers keeps its missing option (updateInputChannelMenu()), so that a host may give
        // it at load
        check(ints(p.props, kNatronOfxParamPropChoiceKeepsMissingOption) ==
              ( (menu == InputChannelMenu::eInputLayers) ? std::vector<int>{1} : std::vector<int>() ),
              "described " + what + ": kNatronOfxParamPropChoiceKeepsMissingOption only for the input layers");
#endif
    }

    for (bool fringe : {true, false}) {
        SxMock::Effect mock(NULL);
        OFX::ImageEffectDescriptor desc( mock.handle() );
        MP::Factory::describeInContextAddInjectParam(desc, NULL, "Mask From B", fringe);
        const auto it = mock.params.params.find("inject");
        check(it != mock.params.params.end(), "Inject: the param is named inject");
        if ( it == mock.params.params.end() ) {
            continue;
        }
        const SxMock::Param& p = *it->second;
        check(p.type == kOfxParamTypeBoolean && strs(p.props, kOfxPropLabel) == std::vector<std::string>{"Inject"},
              "Inject: a Boolean labelled Inject");
        check(ints(p.props, kOfxParamPropDefault) == std::vector<int>{0} && ints(p.props, kOfxParamPropAnimates) == std::vector<int>{0},
              "Inject: off by default, not animated");
        check(isSlave(mock, "inject"), "Inject: a clip preferences slave param");
        // the hint (with Fringe), byte for byte
        const std::string expected = fringe ?
            "Write the mask (as it is, before Invert Mask and Fringe) into the channel mask.a of the output (on "
            "hosts that support custom layers). Without a mask (no Mask input, Mask From B None), nothing is written." :
            "Write the mask (as it is, before Invert Mask) into the channel mask.a of the output (on hosts "
            "that support custom layers). Without a mask (no Mask input, Mask From B None), nothing is written.";
        check(strs(p.props, kOfxParamPropHint) == std::vector<std::string>{expected},
              fringe ? "Inject: the hint with Fringe" : "Inject: the hint without Fringe");
    }
}

void
testHostFlags()
{
    OFX::ImageEffectHostDescription* hd = OFX::getImageEffectHostDescription();
    for (bool multiPlanar : {false, true}) {
        for (bool suite : {false, true}) {
            hd->isMultiPlanar = multiPlanar;
            gHasPlaneSuite = suite;
            check(MP::hostHasPlaneSuiteV2() == (multiPlanar && suite), "hostHasPlaneSuiteV2: multiplanar and the V2 suite");
        }
    }
    gHasPlaneSuite = true;
    hd->isMultiPlanar = true;
    for (bool dynamic : {false, true}) {
        hd->supportsDynamicChoices = dynamic;
        check(MP::hostHasDynamicChoices() == dynamic, "hostHasDynamicChoices: the host's flag");
    }
}

const std::string&
depthPlane()
{
    static const std::string s = ImagePlaneDesc::mapPlaneToOFXPlaneString( ImagePlaneDesc("depth", "depth", "", std::vector<std::string>{"Z"}) );

    return s;
}

// an instance with the menu kMenu (labels, and names unless empty, value) and a Source clip of the components
// (connected unless disconnected) with the color layer, depth.Z and Forward
struct Instance
{
    SxMock::Effect mock;
    SxMock::Param* param;
    SxMock::Props* source;
    std::unique_ptr<TestEffect> effect;

    Instance(const std::vector<std::string>& labels,
             const std::vector<std::string>& names,
             int value,
             const char* components = kOfxImageComponentRGBA,
             bool disconnected = false)
        : mock(NULL)
    {
        param = &mock.addParam(kMenu, kOfxParamTypeChoice, std::vector<double>{(double)value});
        param->props.s[kOfxParamPropChoiceOption] = labels;
        if ( !names.empty() ) {
            param->props.s[kOfxParamPropChoiceEnum] = names;
        }
#ifdef OFX_EXTENSIONS_TUTTLE
        param->props.s[kOfxParamPropChoiceLabelOption] = std::vector<std::string>( labels.size() ); // the hints
#endif
        source = &mock.addClip(kOfxImageEffectSimpleSourceClipName);
        source->s[kOfxImageEffectPropComponents] = { components };
        source->i[kOfxImageClipPropConnected] = { disconnected ? 0 : 1 };
        source->s[kFnOfxImageEffectPropComponentsPresent] = { kFnOfxImagePlaneColour, depthPlane(), kFnOfxImagePlaneForwardMotionVector };
        effect.reset( new TestEffect( mock.handle() ) );
    }

    InputChannel get(InputChannelMenu menu) const
    {
        return MP::getInputChannel(*effect->menu, 0., menu, effect->source);
    }

    // the option names of the menu where the host gives them, else its labels
    const std::vector<std::string>& options(bool names)
    {
        return param->props.s[names ? kOfxParamPropChoiceEnum : kOfxParamPropChoiceOption];
    }

    // selects the option o, as a host that keeps the selected option by name when the menu changes (Natron)
    void select(bool names,
                const std::string& o)
    {
        const std::vector<std::string>& opts = options(names);
        const auto it = std::find(opts.begin(), opts.end(), o);
        param->value = std::vector<double>{ (it == opts.end()) ? -1. : (double)(it - opts.begin()) };
    }

    void update()
    {
        MP::updateInputChannelMenu(*effect->menu, InputChannelMenu::eInputLayers, effect->source, "the input");
    }
};

void
testMenuAndLookup()
{
    OFX::ImageEffectHostDescription* hd = OFX::getImageEffectHostDescription();
    hd->supportsDynamicChoices = true;
    const std::string& color = MP::getColorPlaneString();
    const ImagePlaneDesc depth = ImagePlaneDesc::mapOFXPlaneStringToPlane( depthPlane() );
    const ImagePlaneDesc& rgba = ImagePlaneDesc::getRGBAComponents();
    const ImagePlaneDesc& forward = ImagePlaneDesc::getForwardMotionComponents();

    // the menu of the input's layers: None, RGBA, depth.Z, Forward.U, Forward.V
    Instance m({"None", "old"}, {"none", "old"}, 0);
    MP::updateInputChannelMenu(*m.effect->menu, InputChannelMenu::eInputLayers, m.effect->source, "the input");
    const std::vector<std::string> labels = m.param->props.s[kOfxParamPropChoiceOption];
    const std::vector<std::string> names = m.param->props.s[kOfxParamPropChoiceEnum];
    check(labels.size() == 8 && names.size() == 8 && labels[0] == "None" && names[0] == "none" &&
          labels[1] == channelName(rgba, 0, true) && names[5] == channelName(depth, 0, false) &&
          names[6] == channelName(forward, 0, false),
          "update: None, the color channels, then the input's layers in its order");
    // an unchanged menu is reset to the same options (resetOptions() clears the UI order, which these menus don't set)
    m.param->props.i[kOfxParamPropChoiceOrder] = {7, 6, 5, 4, 3, 2, 1, 0};
    MP::updateInputChannelMenu(*m.effect->menu, InputChannelMenu::eInputLayers, m.effect->source, "the input");
    check(m.param->props.i[kOfxParamPropChoiceOrder].empty() && m.param->props.s[kOfxParamPropChoiceOption] == labels,
          "update: an unchanged menu is reset to the same options");
    // the other menus, and a host without dynamic choices
    Instance f({"None", "R"}, {"none", "r"}, 0);
    MP::updateInputChannelMenu(*f.effect->menu, InputChannelMenu::eFixed, f.effect->source, "the input");
    MP::updateInputChannelMenu(*f.effect->menu, InputChannelMenu::eHardCodedLayers, f.effect->source, "the input");
    hd->supportsDynamicChoices = false;
    MP::updateInputChannelMenu(*f.effect->menu, InputChannelMenu::eInputLayers, f.effect->source, "the input");
    hd->supportsDynamicChoices = true;
    check(f.param->props.s[kOfxParamPropChoiceOption] == std::vector<std::string>{"None", "R"},
          "update: nothing for the fixed list, the hard-coded layers, or without dynamic choices");

    // the lookup, by name and by label
    for (bool withNames : {true, false}) {
        const std::vector<std::string> n = withNames ? names : std::vector<std::string>();
        const std::string by = withNames ? " (by name)" : " (by label)";
        check(Instance(labels, n, 0).get(InputChannelMenu::eInputLayers).kind == InputChannel::eKindNone, "lookup: None" + by);
        check(isChannel(Instance(labels, n, 4).get(InputChannelMenu::eInputLayers), color, 3), "lookup: the color alpha" + by);
        check(isChannel(Instance(labels, n, 5).get(InputChannelMenu::eInputLayers), depthPlane(), 0),
              "lookup: a layer that only the input has" + by);
        check(isChannel(Instance(labels, n, 7).get(InputChannelMenu::eInputLayers), kFnOfxImagePlaneForwardMotionVector, 1),
              "lookup: a hard-coded layer of the input" + by);
        check(Instance(labels, n, 8).get(InputChannelMenu::eInputLayers).kind == InputChannel::eKindMissing,
              "lookup: an index past the options" + by);
        check(Instance(labels, n, -1).get(InputChannelMenu::eInputLayers).kind == InputChannel::eKindMissing,
              "lookup: a negative value" + by);
        // the input lost the layer (the host keeps the option until the menu is refreshed)
        const std::vector<std::string> lostLabels = {"None", "other.Z"}, lostNames = {"none", "other.Z"};
        check(Instance(lostLabels, withNames ? lostNames : std::vector<std::string>(), 1).get(InputChannelMenu::eInputLayers).kind ==
              InputChannel::eKindMissing, "lookup: a layer that the input lacks" + by);
        // an RGB input has no alpha, a disconnected one has every channel
        check(Instance(labels, n, 4, kOfxImageComponentRGB).get(InputChannelMenu::eInputLayers).kind == InputChannel::eKindMissing,
              "lookup: the alpha of an RGB input is missing" + by);
        check(isChannel(Instance(labels, n, 3, kOfxImageComponentRGB).get(InputChannelMenu::eInputLayers), color, 2),
              "lookup: the blue of an RGB input" + by);
        check(isChannel(Instance(labels, n, 4, kOfxImageComponentRGB, true).get(InputChannelMenu::eInputLayers), color, 3),
              "lookup: the alpha of a disconnected input" + by);
        // an XY input has R and G, not B or A
        check(isChannel(Instance(labels, n, 2, kNatronOfxImageComponentXY).get(InputChannelMenu::eInputLayers), color, 1),
              "lookup: the green of an XY input" + by);
        check(Instance(labels, n, 3, kNatronOfxImageComponentXY).get(InputChannelMenu::eInputLayers).kind == InputChannel::eKindMissing,
              "lookup: the blue of an XY input is missing" + by);
        // the hard-coded layers menu (no dynamic choices) finds Forward.U although the input doesn't list Forward; the
        // input layers menu doesn't
        Instance h(labels, n, 6);
        h.source->s[kFnOfxImageEffectPropComponentsPresent] = { kFnOfxImagePlaneColour };
        check(isChannel(h.get(InputChannelMenu::eHardCodedLayers), kFnOfxImagePlaneForwardMotionVector, 0),
              "lookup: a hard-coded layer that the input doesn't list, in the hard-coded layers menu" + by);
        check(h.get(InputChannelMenu::eInputLayers).kind == InputChannel::eKindMissing,
              "lookup: a hard-coded layer that the input doesn't list, in the input layers menu" + by);
    }

    // the fixed list
    const std::vector<std::string> fixed = {"None", "R", "G", "B", "A"};
    check(Instance(fixed, {}, 0).get(InputChannelMenu::eFixed).kind == InputChannel::eKindNone, "fixed list: None");
    for (int i = 1; i <= 4; ++i) {
        check(isChannel(Instance(fixed, {}, i).get(InputChannelMenu::eFixed), color, i - 1), "fixed list: R, G, B, A of the color layer");
    }
    check(Instance(fixed, {}, 5).get(InputChannelMenu::eFixed).kind == InputChannel::eKindMissing, "fixed list: past A is missing");
    check(Instance(fixed, {}, -1).get(InputChannelMenu::eFixed).kind == InputChannel::eKindMissing, "fixed list: -1 is missing");
    check(Instance(fixed, {}, 4, kOfxImageComponentRGB).get(InputChannelMenu::eFixed).kind == InputChannel::eKindMissing,
          "fixed list: the alpha of an RGB input is missing");
}

void
testKeepMissing()
{
    OFX::ImageEffectHostDescription* hd = OFX::getImageEffectHostDescription();
    hd->supportsDynamicChoices = true;
    const ImagePlaneDesc depth = ImagePlaneDesc::mapOFXPlaneStringToPlane( depthPlane() );
    const ImagePlaneDesc& forward = ImagePlaneDesc::getForwardMotionComponents();
    const auto count = [](const std::vector<std::string>& v, const std::string& o) {
        return std::count(v.begin(), v.end(), o);
    };

    for (bool names : {true, false}) {
#ifndef OFX_EXTENSIONS_NATRON
        if (names) {
            continue; // getEnum needs the Natron extensions
        }
#endif
        const std::string by = names ? " (by name)" : " (by label)";
        const std::string z = channelName(depth, 0, !names), u = channelName(forward, 0, !names);
        // None, RGBA, depth.Z, Forward.U, Forward.V
        Instance m( {"None"}, names ? std::vector<std::string>{"none"} : std::vector<std::string>(), 0 );
        m.update();
        const std::size_t n = m.options(names).size();
        check(n == 8, "keep: the full menu" + by);
        const std::vector<std::string> full = m.options(names);

        // Source loses depth: depth.Z stays, last, with its name and label, and is missing
        m.select(names, z);
        m.source->s[kFnOfxImageEffectPropComponentsPresent] = { kFnOfxImagePlaneColour, kFnOfxImagePlaneForwardMotionVector };
        m.update();
        m.select(names, z);
        const std::vector<std::string> lost = m.options(names);
        check(lost.size() == n && !lost.empty() && lost.back() == z && count(lost, z) == 1,
              "keep: the selected depth.Z that the input lost is kept, last" + by);
        check(m.param->props.s[kOfxParamPropChoiceOption].back() == channelName(depth, 0, true) &&
              (!names || m.param->props.s[kOfxParamPropChoiceEnum].back() == channelName(depth, 0, false)),
              "keep: the kept option's name and label" + by);
#ifdef OFX_EXTENSIONS_TUTTLE
        check(m.param->props.s[kOfxParamPropChoiceLabelOption].size() == n &&
              m.param->props.s[kOfxParamPropChoiceLabelOption].back() == channelName(depth, 0, true) + " of the input.",
              "keep: the kept option has the hint of the others" + by);
#endif
        check(m.get(InputChannelMenu::eInputLayers).kind == InputChannel::eKindMissing, "keep: the kept depth.Z is missing" + by);
        // the next update resets the same options (resetOptions() clears the UI order)
        m.param->props.i[kOfxParamPropChoiceOrder] = {7, 6, 5, 4, 3, 2, 1, 0};
        m.update();
        check(m.options(names) == lost && m.param->props.i[kOfxParamPropChoiceOrder].empty(),
              "keep: the next update resets the menu with the kept option to the same options" + by);

        // a value that is not an option (-1, or past the options) adds nothing: depth.Z, no longer selected, goes
        const std::vector<std::string> listed( lost.begin(), lost.end() - 1 );
        for (double v : {-1., (double)n}) {
            m.param->value = std::vector<double>{v};
            bool threw = false;
            try {
                m.update();
            } catch (...) {
                threw = true;
            }
            check(!threw && m.options(names) == listed, "keep: a value that is not an option adds nothing" + by);
        }

        // depth comes back: depth.Z is in its place again, once, and the input's channel
        m.source->s[kFnOfxImageEffectPropComponentsPresent] = { kFnOfxImagePlaneColour, depthPlane(), kFnOfxImagePlaneForwardMotionVector };
        m.update();
        m.select(names, z);
        check(m.options(names) == full, "keep: when the layer is back, the menu is the full one again" + by);
        check(isChannel(m.get(InputChannelMenu::eInputLayers), depthPlane(), 0), "keep: depth.Z is the input's again" + by);

        // a hard-coded layer that the input lost is kept, and missing (not looked up among the hard-coded layers)
        m.select(names, u);
        m.source->s[kFnOfxImageEffectPropComponentsPresent] = { kFnOfxImagePlaneColour, depthPlane() };
        m.update();
        m.select(names, u);
        check(!m.options(names).empty() && m.options(names).back() == u && count(m.options(names), u) == 1,
              "keep: the selected Forward.U that the input lost is kept, last" + by);
        // Forward's label is not its name (unlike depth's)
        check(m.param->props.s[kOfxParamPropChoiceOption].back() == channelName(forward, 0, true) &&
              (!names || m.param->props.s[kOfxParamPropChoiceEnum].back() == channelName(forward, 0, false)),
              "keep: the kept Forward.U's name and label" + by);
        check(m.get(InputChannelMenu::eInputLayers).kind == InputChannel::eKindMissing, "keep: the kept Forward.U is missing" + by);

        // while the input is disconnected, the kept option stays, a channel of 0 (getClipOtherPlanes() is empty):
        // Forward.U, kept above, and depth.Z, selected while connected
        m.source->i[kOfxImageClipPropConnected] = { 0 };
        m.update();
        m.select(names, u);
        check(isChannel(m.get(InputChannelMenu::eInputLayers), kFnOfxImagePlaneForwardMotionVector, 0),
              "keep: the kept Forward.U of a disconnected input is its channel (a mask of 0)" + by);
        m.source->s[kFnOfxImageEffectPropComponentsPresent] = { kFnOfxImagePlaneColour, depthPlane(), kFnOfxImagePlaneForwardMotionVector };
        m.source->i[kOfxImageClipPropConnected] = { 1 };
        m.update();
        m.select(names, z);
        m.source->i[kOfxImageClipPropConnected] = { 0 };
        m.update();
        m.select(names, z);
        check(m.options(names).size() == 6 && m.options(names).back() == z,
              "keep: a disconnected input keeps the selected depth.Z, after the color channels" + by);
        check(m.get(InputChannelMenu::eInputLayers).kind == InputChannel::eKindChannel && m.get(InputChannelMenu::eInputLayers).plane.empty(),
              "keep: the kept depth.Z of a disconnected input is a channel (a mask of 0)" + by);
    }
}

// the described options of an InputChannelMenu::eInputLayers menu: None and the color channels (labels, names)
std::vector<std::string>
describedOptions(bool label)
{
    std::vector<std::string> o = { label ? "None" : "none" };
    for (int k = 0; k < 4; ++k) {
        o.push_back( channelName(ImagePlaneDesc::getRGBAComponents(), k, label) );
    }

    return o;
}

// A load whose saved option the input lacks, on a host that appends it (kNatronOfxParamPropChoiceKeepsMissingOption):
// the described options (None and the color channels), then the saved option, with its name as its label, selected.
// Natron, the host with the property, gives option names: the options are compared by name.
void
testKeepMissingAtLoad()
{
#ifdef OFX_EXTENSIONS_NATRON
    OFX::ImageEffectHostDescription* hd = OFX::getImageEffectHostDescription();
    hd->supportsDynamicChoices = true;
    const ImagePlaneDesc depth = ImagePlaneDesc::mapOFXPlaneStringToPlane( depthPlane() );
    const ImagePlaneDesc& forward = ImagePlaneDesc::getForwardMotionComponents();
    const std::pair<std::string, std::string> layers[] = {
        { channelName(depth, 0, false), depthPlane() },
        { channelName(forward, 0, false), kFnOfxImagePlaneForwardMotionVector },
    };
    for (const auto& layer : layers) {
        const std::string& saved = layer.first;
        std::vector<std::string> labels = describedOptions(true), optNames = describedOptions(false);
        labels.push_back(saved);
        optNames.push_back(saved);
        const std::string what = " (" + saved + ")";
        Instance m(labels, optNames, 5);
        const std::vector<std::string> loaded = m.options(true);

        // no other layer: the options don't change, and are reset all the same (a reset clears the UI order)
        m.source->s[kFnOfxImageEffectPropComponentsPresent] = { kFnOfxImagePlaneColour };
        m.param->props.i[kOfxParamPropChoiceOrder] = {5, 4, 3, 2, 1, 0};
        m.update();
        m.select(true, saved);
        check(m.options(true) == loaded && m.param->props.s[kOfxParamPropChoiceOption].back() == saved &&
              m.param->value == std::vector<double>{5.},
              "load, no other layer: the saved option is kept last, selected, with the host's label" + what);
        check(m.param->props.i[kOfxParamPropChoiceOrder].empty(),
              "load, no other layer: the options are reset, though they don't change" + what);
        check(m.get(InputChannelMenu::eInputLayers).kind == InputChannel::eKindMissing,
              "load, no other layer: the saved option is missing" + what);

        // with another layer, the options change: the saved option stays last, with the host's label
        m.source->s[kFnOfxImageEffectPropComponentsPresent] = { kFnOfxImagePlaneColour, kFnOfxImagePlaneBackwardMotionVector };
        m.update();
        m.select(true, saved);
        check(m.options(true).size() == 8 && m.options(true).back() == saved &&
              m.param->props.s[kOfxParamPropChoiceOption].back() == saved && m.param->value == std::vector<double>{7.},
              "load, other layer: the saved option is kept last, selected, with the host's label" + what);
        check(m.get(InputChannelMenu::eInputLayers).kind == InputChannel::eKindMissing,
              "load, other layer: the saved option is missing" + what);

        // the input gets the layer back: the option is in its place, with its own label, and the input's channel
        m.source->s[kFnOfxImageEffectPropComponentsPresent] = { kFnOfxImagePlaneColour, layer.second };
        m.update();
        const ImagePlaneDesc back = ImagePlaneDesc::mapOFXPlaneStringToPlane(layer.second);
        m.select(true, saved);
        check(m.options(true).size() == 5 + (std::size_t)back.getNumComponents() && m.param->value == std::vector<double>{5.} &&
              m.param->props.s[kOfxParamPropChoiceOption][5] == channelName(back, 0, true),
              "load, layer back: the option in its place, with its own label" + what);
        check(isChannel(m.get(InputChannelMenu::eInputLayers), layer.second, 0),
              "load, layer back: the input's channel" + what);
    }

    // an instance whose input has only the color layer, with nothing kept: its first update rebuilds the described
    // options, and sets them all the same, since a host may remove an option that it appends at a later load (a
    // preset) unless the plug-in has set that menu's options before the host checks
    {
        Instance m(describedOptions(true), describedOptions(false), 0);
        m.source->s[kFnOfxImageEffectPropComponentsPresent] = { kFnOfxImagePlaneColour };
        const std::vector<std::string> described = m.options(true);
        m.param->props.i[kOfxParamPropChoiceOrder] = {4, 3, 2, 1, 0};
        m.update();
        check(m.options(true) == described && m.param->props.i[kOfxParamPropChoiceOrder].empty(),
              "color-only input, nothing kept: the update resets the described options");
    }

    // a preset loaded onto an existing instance, whose menu already lists the input's layers (color and Backward): the
    // host appends the saved depth.Z, which the input lacks, after them; the next update rebuilds the same options and
    // resets them
    {
        const std::string z = channelName(depth, 0, false);
        Instance m( {"None"}, {"none"}, 0 );
        m.source->s[kFnOfxImageEffectPropComponentsPresent] =
            { kFnOfxImagePlaneColour, kFnOfxImagePlaneBackwardMotionVector };
        m.update();
        check(m.options(true).size() == 7, "preset: the existing menu lists the color channels and Backward");
        m.param->props.s[kOfxParamPropChoiceOption].push_back(z);
        m.param->props.s[kOfxParamPropChoiceEnum].push_back(z);
        m.param->value = std::vector<double>{7.};
        const std::vector<std::string> loaded = m.options(true);
        m.param->props.i[kOfxParamPropChoiceOrder] = {7, 6, 5, 4, 3, 2, 1, 0};
        m.update();
        m.select(true, z);
        check(m.options(true) == loaded && m.param->props.s[kOfxParamPropChoiceOption].back() == z &&
              m.param->value == std::vector<double>{7.},
              "preset: the saved depth.Z is kept last, selected, with the host's label");
        check(m.param->props.i[kOfxParamPropChoiceOrder].empty(),
              "preset: the options are reset, though they don't change");
        check(m.get(InputChannelMenu::eInputLayers).kind == InputChannel::eKindMissing,
              "preset: the saved depth.Z is missing");
    }
#endif
}

// a float image of the fake host: one row of w pixels of n components, from x0
struct Row
{
    std::vector<float> data;
    SxMock::Props props;
    std::unique_ptr<OFX::Image> image;

    Row(int x0,
        int w,
        const char* components,
        int n,
        const std::vector<float>& values)
        : data(values)
    {
        data.resize(w * n);
        const OfxRectI rect = { x0, 0, x0 + w, 1 };
        SxMock::setImageProps(props, &data[0], rect, rect, components, kOfxBitDepthFloat, kOfxImageOpaque, "row");
        image.reset( new OFX::Image( props.handle() ) );
    }
};

// the output (3 RGBA pixels, at x = 0, 1, 2) that InjectProcessor writes from component index of mask
std::vector<float>
inject(const Row* mask,
       int index)
{
    Instance inst({"None"}, {"none"}, 0);
    Row dst( 0, 3, kOfxImageComponentRGBA, 4, std::vector<float>(12, -1.f) );
    MP::InjectProcessor<float> processor(*inst.effect, mask ? mask->image.get() : nullptr, index);
    processor.setDstImg( dst.image.get() );
    const OfxRectI window = {0, 0, 3, 1};
    const OfxPointD rs = {1., 1.};
    processor.setRenderWindow(window, rs);
    processor.process();

    return dst.data;
}

void
testInjectProcessor()
{
    // a two-pixel RGB mask at x = 0, 1 (none at x = 2)
    const Row mask( 0, 2, kOfxImageComponentRGB, 3, {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f} );
    check(inject(&mask, 1) == std::vector<float>{0.2f, 0.2f, 0.2f, 0.2f, 0.5f, 0.5f, 0.5f, 0.5f, 0.f, 0.f, 0.f, 0.f},
          "Inject: the mask component in every component, 0 outside the mask");
    check(inject(nullptr, 0) == std::vector<float>(12, 0.f), "Inject: 0 without a mask");
#ifdef NDEBUG
    check(inject(&mask, 3) == std::vector<float>(12, 0.f), "Inject: 0 for an index past the mask's pixel");
#endif
}
} // namespace

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    static OfxImageEffectSuiteV1 es = *OFX::Private::gEffectSuite;
    es.abort = neverAbort;
    OFX::Private::gEffectSuite = &es;
    std::memset( &gPlaneSuite, 0, sizeof(gPlaneSuite) );
    OFX::Private::gHost = &gHost;
    static OfxParameterSuiteV1 prs = *OFX::Private::gParamSuite;
    prs.paramDefine = paramDefine;
    OFX::Private::gParamSuite = &prs;

    testPureFunctions();
    testDescribe();
    testHostFlags();
    testMenuAndLookup();
    testKeepMissing();
    testKeepMissingAtLoad();
    testInjectProcessor();
    return SxCheck::summary("mask from input");
}
