// functional_mock_host: the fake host of common/MockHost.h sets a multi-dimension property as a host does: the N
// setters (propSetStringN and the others) give the property exactly the values given, so that it can shrink.
//
// What it checks, through the Support library's ChoiceParam on the fake host:
// - three appendOption calls give three options;
// - resetOptions() then gives none, and an appendOption after it one;
// - resetOptions() with two new options, after three, gives exactly those two.
// Why: the N setters only overwrote the first values, so that a Choice's options never shrank on the fake host:
// a test of code that rebuilds a menu (resetOptions, then appendOption) saw the old options after the new ones.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <cstdio>
#include <string>
#include <vector>

#include "MockHost.h"

#include "ofxsImageEffect.h"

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

class TestEffect
    : public OFX::ImageEffect
{
public:
    explicit TestEffect(OfxImageEffectHandle handle)
        : OFX::ImageEffect(handle)
    {
    }

private:
    void render(const OFX::RenderArguments& /*args*/) override {}
};
} // namespace

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    SxMock::Effect mock(NULL);
    mock.addClip(kOfxImageEffectOutputClipName);
    SxMock::Param& p = mock.addParam("menu", kOfxParamTypeChoice, std::vector<double>{0.});
    // a Choice param of the host, with no options yet
    p.props.s[kOfxParamPropChoiceOption] = {};
    TestEffect effect( mock.handle() );
    OFX::ChoiceParam* menu = effect.fetchChoiceParam("menu");

    // the options as the host has them (read each time: a reset may remove the property)
    auto options = [&p]() { return p.props.s[kOfxParamPropChoiceOption]; };
    menu->appendOption("a");
    menu->appendOption("b");
    menu->appendOption("c");
    check( (options() == std::vector<std::string>{ "a", "b", "c" }), "three appendOption give three options" );
    menu->resetOptions();
    check(options().empty(), "resetOptions() leaves no option");
    menu->appendOption("d");
    check( (options() == std::vector<std::string>{ "d" }), "an appendOption after resetOptions() gives one option" );
    menu->appendOption("e");
    menu->appendOption("f");
    menu->resetOptions( std::vector<std::string>{ "x", "y" } );
    check( (options() == std::vector<std::string>{ "x", "y" }), "resetOptions with two options, after three, gives those two" );

    std::printf("mock host: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
