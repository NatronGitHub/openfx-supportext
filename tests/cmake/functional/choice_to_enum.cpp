// functional_choice_to_enum: ofxsChoiceToEnum() (ofxsChoiceToEnum.h, #327) converts a Choice parameter's
// value to an enum only if it is one of the enum's options, 0 to last.
//
// What it checks, for an unscoped enum and a scoped one (enum class):
// - 0 to last convert to the enumerator of that value, and the call returns true;
// - -1, last + 1, INT_MIN and INT_MAX return false and leave the output unchanged (the caller's default);
// - it is a constant expression, as ofxsFilterIsValid (ofxsFilter.h), which it implements, needs.
// Why: plug-ins cast a Choice's int to an enum, and a value outside the enum (a corrupt project, a buggy
// host or a script) is undefined behaviour, which crashed, left the output unwritten or used an
// uninitialised value; the plug-ins fail the render with an error instead when the call returns false.
// Header-only and standalone: no component, no Support library.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <climits>
#include <cstdio>
#include <initializer_list>

#include "ofxsChoiceToEnum.h"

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
    ModeEnum m = eModeA;

    return OFX::ofxsChoiceToEnum(value, eModeC, &m) && (m == static_cast<ModeEnum>(value));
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
         E fallback,
         const char* name)
{
    for (int v = 0; v <= static_cast<int>(last); ++v) {
        E out = fallback;
        const bool ok = OFX::ofxsChoiceToEnum(v, last, &out);
        check(ok, name, v);
        check(out == static_cast<E>(v), name, v);
    }
    for (int v : { -1, static_cast<int>(last) + 1, INT_MIN, INT_MAX }) {
        E out = fallback;
        const bool ok = OFX::ofxsChoiceToEnum(v, last, &out);
        check(!ok, name, v);
        check(out == fallback, name, v);
    }
}
} // namespace

int
main()
{
    testEnum(eModeC, eModeB, "unscoped enum");
    testEnum(ScopedEnum::eSecond, ScopedEnum::eSecond, "enum class");
    std::printf("choice to enum: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
