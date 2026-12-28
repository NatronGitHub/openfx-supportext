// The module of functional_pin_library (see pin_library.cpp): a plug-in binary that uses the library
// functional_pin_library_target and, if asked, pins it with OFX::ofxsPinLibraryOf() (component
// PIN_LIBRARY). On Windows it pins by DLL name, as openfx-arena does for libpangoft2: the address of
// sxPinTarget, declared without dllimport, is an import thunk in this module.
#include "ofxsPinLibrary.h"

#ifdef _WIN32
#define SX_PIN_EXPORT __declspec(dllexport)
#define SX_PIN_WIDE2(s) L##s
#define SX_PIN_WIDE(s) SX_PIN_WIDE2(s)
#define SX_PIN_TARGET_DLL SX_PIN_WIDE(SX_PIN_TARGET_NAME)
#else
#define SX_PIN_EXPORT __attribute__((visibility("default")))
#define SX_PIN_TARGET_DLL nullptr
#endif

extern "C" int sxPinTarget(); // functional_pin_library_target

// -1 if the library doesn't answer, 0 if not pinned (pin is 0, or the pin failed), 1 if pinned
extern "C" SX_PIN_EXPORT int
sxPinLibraryRun(int pin)
{
    if (sxPinTarget() != 42) { // (a call, so that the module needs the library)
        return -1;
    }
    if (!pin) {
        return 0;
    }

    return OFX::ofxsPinLibraryOf(reinterpret_cast<const void*>(&sxPinTarget), SX_PIN_TARGET_DLL) ? 1 : 0;
}
