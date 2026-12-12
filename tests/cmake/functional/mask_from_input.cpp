// functional_mask_from_input: the Mask From Input and Inject helpers (ofxsMaskFromInput.h), on the fake host of
// common/MockHost.h.
//
// What it checks:
// - the hard-coded layers are DisparityLeft, DisparityRight, Backward and Forward, in that order;
// - the options of a None + channels menu: None first ("None", "No channel.", "none"), then each channel of
//   the layers, named by ImagePlaneDesc::getChannelOption(), with the hint "<label> of <input>.";
// - findChannelOption() finds a channel by its name, or by its label on a host without option names: a color
//   channel is its RGBA index in the color layer, another layer's channel its index in that layer; an option
//   that names no channel is missing;
// - getInputChannel() on the fixed list (no multiplane suites): None, then R, G, B and A of the color layer, and
//   a value outside the list is missing; with the multiplane suites: None by its name or label, a color channel
//   and a hard-coded layer's channel by name and by label, a layer that no candidate has and an index past the
//   options are missing;
// - updateInputChannelMenu() resets the menu to None and the color channels of an input without layers;
// - the Inject plane string maps back to the one-channel layer "mask" with the channel "a".
// Why: these helpers replace the copies in openfx-misc's Copy and HueShift, whose saved projects store the option
// names; a renamed option, or a lookup that resolves to another channel, would change their masks.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <cstdio>
#include <string>
#include <vector>

#include "MockHost.h"

#include "ofxsMaskFromInput.h"
#include "ofxsMacros.h" // OVERRIDE

namespace {

using OFX::MultiPlane::ImagePlaneDesc;
using OFX::MultiPlane::InputChannel;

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

bool
isChannel(const InputChannel& c,
          const std::string& plane,
          int index)
{
    return (c.kind == InputChannel::eKindChannel) && (c.plane == plane) && (c.index == index);
}

// an effect with one Choice param, kMenu
const char* const kMenu = "maskChannelInput";

class TestEffect
    : public OFX::ImageEffect
{
public:
    explicit TestEffect(OfxImageEffectHandle handle)
        : OFX::ImageEffect(handle)
        , menu( fetchChoiceParam(kMenu) )
    {
    }

    OFX::ChoiceParam* menu;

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
    const std::vector<ImagePlaneDesc> planes = {rgba, forward};
    const std::vector<OFX::MultiPlane::InputChannelOption> options = OFX::MultiPlane::getInputChannelOptions(planes, "B");
    check(options.size() == 7, "options: None, 4 color channels, 2 Forward channels");
    if (options.size() == 7) {
        check(options[0].label == "None" && options[0].hint == "No channel." && options[0].name == "none",
              "options: None first");
        std::string id, label;
        rgba.getChannelOption(3, &id, &label);
        check(options[4].name == id && options[4].label == label && options[4].hint == label + " of B.",
              "options: the color alpha, named by getChannelOption()");
        id.clear();
        label.clear();
        forward.getChannelOption(1, &id, &label);
        check(options[6].name == id && options[6].label == label && options[6].hint == label + " of B.",
              "options: Forward's second channel, named by getChannelOption()");
    }

    const std::string& color = OFX::MultiPlane::getColorPlaneString();
    check( color == ImagePlaneDesc::mapPlaneToOFXPlaneString(rgba), "the color plane string" );
    const std::string forwardString = ImagePlaneDesc::mapPlaneToOFXPlaneString(forward);
    for (bool byLabel : {false, true}) {
        for (int k = 0; k < 4; ++k) {
            std::string id, label;
            rgba.getChannelOption(k, &id, &label);
            check(isChannel(OFX::MultiPlane::findChannelOption(planes, byLabel ? label : id, byLabel), color, k),
                  byLabel ? "find: a color channel by its label" : "find: a color channel by its name");
        }
        std::string id, label;
        forward.getChannelOption(1, &id, &label);
        check(isChannel(OFX::MultiPlane::findChannelOption(planes, byLabel ? label : id, byLabel), forwardString, 1),
              byLabel ? "find: a layer's channel by its label" : "find: a layer's channel by its name");
        check(OFX::MultiPlane::findChannelOption(planes, "depth.Z", byLabel).kind == InputChannel::eKindMissing,
              "find: a layer that no plane has is missing");
    }
    // a label is not a name
    std::string id, label;
    forward.getChannelOption(0, &id, &label);
    check(id == label || OFX::MultiPlane::findChannelOption(planes, label, false).kind == InputChannel::eKindMissing,
          "find: a label is not looked up as a name");

    check(OFX::MultiPlane::isNoneOption("none", false) && OFX::MultiPlane::isNoneOption("None", true) &&
          !OFX::MultiPlane::isNoneOption("None", false) && !OFX::MultiPlane::isNoneOption("", true),
          "None: its name, or its label on a host without names");

    const ImagePlaneDesc inject = ImagePlaneDesc::mapOFXPlaneStringToPlane( OFX::MultiPlane::getInjectPlaneString() );
    check(inject.getPlaneID() == "mask" && inject.getNumComponents() == 1 && inject.getChannels()[0] == "a",
          "Inject: the one-channel layer mask, channel a");
}

// the channel that a menu with these labels (and names, unless empty) selects at value
InputChannel
selected(const std::vector<std::string>& labels,
         const std::vector<std::string>& names,
         int value,
         bool multiPlane)
{
    SxMock::Effect mock(NULL);
    SxMock::Param& p = mock.addParam(kMenu, kOfxParamTypeChoice, std::vector<double>{(double)value});
    p.props.s[kOfxParamPropChoiceOption] = labels;
    if ( !names.empty() ) {
        p.props.s[kOfxParamPropChoiceEnum] = names;
    }
    TestEffect effect( mock.handle() );

    return OFX::MultiPlane::getInputChannel(*effect.menu, 0., multiPlane, std::vector<const OFX::Clip*>{nullptr});
}

void
testGetInputChannel()
{
    const std::string& color = OFX::MultiPlane::getColorPlaneString();
    // the fixed list
    const std::vector<std::string> fixed = {"None", "R", "G", "B", "A"};
    check(selected(fixed, {"none", "r", "g", "b", "a"}, 0, false).kind == InputChannel::eKindNone, "fixed list: None");
    for (int i = 1; i <= 4; ++i) {
        check(isChannel(selected(fixed, {}, i, false), color, i - 1), "fixed list: R, G, B, A of the color layer");
    }
    check(selected(fixed, {}, 5, false).kind == InputChannel::eKindMissing, "fixed list: past A is missing");
    check(selected(fixed, {}, -1, false).kind == InputChannel::eKindMissing, "fixed list: -1 is missing");

    // with the multiplane suites: the options of a host without dynamic choices
    std::vector<ImagePlaneDesc> planes = {ImagePlaneDesc::getRGBAComponents()};
    for ( const ImagePlaneDesc* plane : ImagePlaneDesc::getHardCodedNonColorPlanes() ) {
        planes.push_back(*plane);
    }
    std::vector<std::string> labels, names;
    for ( const OFX::MultiPlane::InputChannelOption& o : OFX::MultiPlane::getInputChannelOptions(planes, "the input") ) {
        labels.push_back(o.label);
        names.push_back(o.name);
    }
    const std::string backward = ImagePlaneDesc::mapPlaneToOFXPlaneString( ImagePlaneDesc::getBackwardMotionComponents() );
    // None, RGBA (1-4), DisparityLeft (5, 6), DisparityRight (7, 8), Backward (9, 10), Forward (11, 12)
    for (bool withNames : {true, false}) {
        const std::vector<std::string> n = withNames ? names : std::vector<std::string>();
        check(selected(labels, n, 0, true).kind == InputChannel::eKindNone, "multiplane: None");
        check(isChannel(selected(labels, n, 4, true), color, 3), "multiplane: the color alpha");
        check(isChannel(selected(labels, n, 10, true), backward, 1), "multiplane: Backward's second channel");
        check(selected(labels, n, (int)labels.size(), true).kind == InputChannel::eKindMissing,
              "multiplane: an index past the options is missing");
        // an option whose layer no candidate has (the input lost it)
        std::vector<std::string> gone = labels, goneNames = n;
        gone.push_back("depth.Z");
        if (withNames) {
            goneNames.push_back("depth.Z");
        }
        check(selected(gone, goneNames, (int)labels.size(), true).kind == InputChannel::eKindMissing,
              "multiplane: a layer that the input lacks is missing");
    }
    // None by its label, on a host without option names, at another index than 0
    check(selected({"x", "None"}, {}, 1, true).kind == InputChannel::eKindNone, "multiplane: None by its label");
}

void
testUpdateMenu()
{
    SxMock::Effect mock(NULL);
    SxMock::Param& p = mock.addParam(kMenu, kOfxParamTypeChoice, std::vector<double>{0.});
    p.props.s[kOfxParamPropChoiceOption] = {"None", "old"};
    p.props.s[kOfxParamPropChoiceEnum] = {"none", "old"};
    TestEffect effect( mock.handle() );
    OFX::MultiPlane::updateInputChannelMenu(*effect.menu, nullptr, "the input");
    const std::vector<std::string>& labels = p.props.s[kOfxParamPropChoiceOption];
    std::string id, label;
    ImagePlaneDesc::getRGBAComponents().getChannelOption(0, &id, &label);
    check(labels.size() == 5 && labels[0] == "None" && labels[1] == label,
          "update: None and the color channels of an input without layers");
    const std::vector<std::string>& names = p.props.s[kOfxParamPropChoiceEnum];
    check(names.size() == 5 && names[0] == "none" && names[1] == id, "update: the option names");
}
} // namespace

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    testPureFunctions();
    testGetInputChannel();
    testUpdateMenu();
    std::printf("mask from input: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
