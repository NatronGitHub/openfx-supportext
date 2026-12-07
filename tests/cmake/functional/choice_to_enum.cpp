// functional_choice_to_enum: ofxsChoiceToEnum() (ofxsChoiceToEnum.h, #327) converts a Choice parameter's
// value to an enum only if it is one of the enum's options, 0 to last; ofxsChoiceToEnumForRender() and
// ofxsRenderFailsUnless() fail the render on a value that is not an option (#348), on the fake host of
// common/MockHost.h with a message suite.
//
// What it checks, for an unscoped enum and a scoped one (enum class):
// - 0 to last convert to the enumerator of that value;
// - -1, last + 1, INT_MIN and INT_MAX return no value (the caller then uses its default, with value_or);
// - it is a constant expression, as ofxsFilterIsValid (ofxsFilter.h), which it implements, needs;
// and for the render:
// - an unknown value throws kOfxStatFailed and sets the persistent error message given;
// - the next known value returns its enumerator and clears that message, as ofxsRenderFailsUnless(true) does;
//   the first and the last options too.
// Why: plug-ins cast a Choice's int to an enum, and a value outside the enum (a corrupt project, a buggy
// host or a script) is undefined behaviour, which crashed, left the output unwritten or used an
// uninitialised value; the plug-ins fail the render with an error instead, and openfx-misc's plug-ins share
// that code through these helpers. A host may not render again until the message is cleared, so a known
// value must clear it.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <climits>
#include <cstdarg>
#include <cstdio>
#include <initializer_list>
#include <optional>
#include <string>

#include "MockHost.h"

#include "ofxsChoiceToEnum.h"
#include "ofxsMacros.h" // OVERRIDE

namespace {

int gChecks = 0;
int gFailures = 0;

enum ModeEnum
{
    eModeA,
    eModeB,
    eModeC,
};

enum class ScopedEnum
{
    eFirst,
    eSecond,
};

constexpr bool
convertsInConstantExpression(int value)
{
    const std::optional<ModeEnum> m = OFX::ofxsChoiceToEnum(value, eModeC);

    return m && (*m == static_cast<ModeEnum>(value));
}

static_assert(convertsInConstantExpression(2) && !convertsInConstantExpression(3), "a constant expression");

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

template <class E>
void
testEnum(E last,
         const char* name)
{
    for (int v = 0; v <= static_cast<int>(last); ++v) {
        const std::optional<E> out = OFX::ofxsChoiceToEnum(v, last);
        check(out == std::optional<E>(static_cast<E>(v)), name, v);
    }
    for (int v : { -1, static_cast<int>(last) + 1, INT_MIN, INT_MAX }) {
        const std::optional<E> out = OFX::ofxsChoiceToEnum(v, last);
        check(!out.has_value(), name, v);
    }
}
// the persistent message of the effect ("<type>: <message>"), empty if none
std::string gPersistentMessage;

OfxStatus
setPersistentMessage(void*,
                     const char* type,
                     const char*,
                     const char* format,
                     ...)
{
    char msg[256];
    va_list ap;
    va_start(ap, format);
    std::vsnprintf(msg, sizeof(msg), format, ap);
    va_end(ap);
    gPersistentMessage = std::string(type) + ": " + msg;

    return kOfxStatOK;
}

OfxStatus
clearPersistentMessage(void*)
{
    gPersistentMessage.clear();

    return kOfxStatOK;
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

// the status of ofxsChoiceToEnumForRender(value), and the enumerator it returns
OfxStatus
renderStatus(OFX::ImageEffect& effect,
             int value,
             ModeEnum* mode)
{
    try {
        *mode = OFX::ofxsChoiceToEnumForRender(effect, value, eModeC, "Unknown mode");
    } catch (const OFX::Exception::Suite& e) {
        return e.status();
    }

    return kOfxStatOK;
}

void
testRender()
{
    SxMock::install();
    static OfxMessageSuiteV2 ms;
    ms.setPersistentMessage = setPersistentMessage;
    ms.clearPersistentMessage = clearPersistentMessage;
    OFX::Private::gMessageSuiteV2 = &ms;
    SxMock::Effect mock(NULL);
    mock.addClip(kOfxImageEffectOutputClipName);
    TestEffect effect( mock.handle() );
    const std::string error = std::string(kOfxMessageError) + ": Unknown mode";

    for (int v : { -1, static_cast<int>(eModeC) + 1, INT_MIN, INT_MAX }) {
        gPersistentMessage.clear();
        ModeEnum mode = eModeA;
        check(renderStatus(effect, v, &mode) == kOfxStatFailed, "an unknown value fails the render", v);
        check(gPersistentMessage == error, "an unknown value sets the persistent message", v);
        // the next render with a known value renders it, and clears the message
        check(renderStatus(effect, 1, &mode) == kOfxStatOK && mode == eModeB, "a known value renders", v);
        check(gPersistentMessage.empty(), "a known value clears the error", v);
        // the first and the last options too
        gPersistentMessage = "previous";
        check(renderStatus(effect, 0, &mode) == kOfxStatOK && mode == eModeA && gPersistentMessage.empty(),
              "the first option renders, and clears the message", v);
        gPersistentMessage = "previous";
        check(renderStatus(effect, static_cast<int>(eModeC), &mode) == kOfxStatOK && mode == eModeC,
              "the last option renders", v);
        check(gPersistentMessage.empty(), "a known value clears the persistent message", v);
    }

    // the form for other checks
    bool failed = false;
    try {
        OFX::ofxsRenderFailsUnless(effect, false, "Unknown filter");
    } catch (const OFX::Exception::Suite& e) {
        failed = (e.status() == kOfxStatFailed);
    }
    check(failed && gPersistentMessage == std::string(kOfxMessageError) + ": Unknown filter",
          "ofxsRenderFailsUnless(false) fails with the message", 0);
    OFX::ofxsRenderFailsUnless(effect, true, "Unknown filter");
    check(gPersistentMessage.empty(), "ofxsRenderFailsUnless(true) clears the message", 1);
    OFX::Private::gMessageSuiteV2 = NULL;
}
} // namespace

int
main()
{
    testEnum(eModeC, "unscoped enum");
    testEnum(ScopedEnum::eSecond, "enum class");
    testRender();
    std::printf("choice to enum: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
