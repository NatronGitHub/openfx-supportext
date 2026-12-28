// functional_pin_library: OFX::ofxsPinLibraryOf() (ofxsPinLibrary.h) keeps a shared library loaded
// after the plug-in binary that uses it is unloaded, as openfx-arena's Text plug-in needs for
// libpangoft2 and ofxsPinOpenMPRuntime() for the OpenMP runtime. The program loads
// functional_pin_library_module, which uses functional_pin_library_target, and unloads it:
// 1. without the pin, the library is unloaded with the module (the control: otherwise the check
//    below would prove nothing);
// 2. with the pin, the module unloads and the library stays loaded: a helper that pinned the module
//    instead (the import thunk of a function declared without dllimport, on Windows) would keep the
//    library loaded through it, and fails. On a system where the helper can't pin (no RTLD_NOLOAD or
//    RTLD_NODELETE, OpenBSD before 7.2), it must return false instead.
// "Loaded" is dlopen(RTLD_NOLOAD) on ELF systems and macOS, GetModuleHandle on Windows.
#include <cstdio>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <algorithm>
#include <string>
#else
#include <climits>
#include <cstdlib>
#include <dlfcn.h>
#endif

#if defined(_WIN32) || (defined(RTLD_NOLOAD) && defined(RTLD_NODELETE))
#define SX_CAN_PIN 1
#else
#define SX_CAN_PIN 0
#endif

namespace {
using RunFn = int (*)(int);

#ifdef _WIN32
// whether the binary of that file name is loaded in this process
bool
loaded(const char* name, const char* /*path*/)
{
    return GetModuleHandleA(name) != nullptr;
}

// loads the module, runs sxPinLibraryRun(pin) and unloads the module: its result, or -2
int
runModule(int pin)
{
    // an absolute path with backslashes, so that the library is looked for in the module's directory
    std::string path(SX_PIN_MODULE);
    std::replace(path.begin(), path.end(), '/', '\\');
    HMODULE module = LoadLibraryExA(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!module) {
        std::printf("FAIL: LoadLibrary(%s): error %lu\n", SX_PIN_MODULE, GetLastError());

        return -2;
    }
    // (through void (*)(): MinGW's -Wcast-function-type)
    const RunFn run = reinterpret_cast<RunFn>(reinterpret_cast<void (*)()>(GetProcAddress(module, "sxPinLibraryRun")));
    const int result = run ? run(pin) : -2;
    if (!run) {
        std::printf("FAIL: no sxPinLibraryRun in %s\n", SX_PIN_MODULE);
    }
    FreeLibrary(module);

    return result;
}
#else
bool
loaded(const char* /*name*/, const char* path)
{
    char real[PATH_MAX];
    void* again = dlopen(realpath(path, real) ? real : path, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
    if (again) {
        dlclose(again);
    }

    return again != nullptr;
}

int
runModule(int pin)
{
    void* module = dlopen(SX_PIN_MODULE, RTLD_NOW | RTLD_LOCAL);
    if (!module) {
        std::printf("FAIL: %s\n", dlerror());

        return -2;
    }
    const RunFn run = reinterpret_cast<RunFn>(dlsym(module, "sxPinLibraryRun"));
    const int result = run ? run(pin) : -2;
    if (!run) {
        std::printf("FAIL: no sxPinLibraryRun in %s\n", SX_PIN_MODULE);
    }
    dlclose(module);

    return result;
}
#endif

bool
targetLoaded()
{
    return loaded(SX_PIN_TARGET_NAME, SX_PIN_TARGET);
}

bool
moduleLoaded()
{
    return loaded(SX_PIN_MODULE_NAME, SX_PIN_MODULE);
}
} // namespace

int
main()
{
    if ( targetLoaded() ) {
        std::printf("FAIL: %s is loaded before the module\n", SX_PIN_TARGET_NAME);

        return 1;
    }
    int result = runModule(0);
    if (result != 0) {
        std::printf("FAIL: the module without the pin returned %d, not 0\n", result);

        return 1;
    }
    if ( moduleLoaded() ) {
        std::printf("FAIL: %s stays loaded after it is unloaded, without the pin: the test can't check the pin\n",
                    SX_PIN_MODULE_NAME);

        return 1;
    }
    if ( targetLoaded() ) {
        std::printf("FAIL: %s stays loaded after the module is unloaded, without the pin: the test can't check the pin\n",
                    SX_PIN_TARGET_NAME);

        return 1;
    }
    result = runModule(1);
#if SX_CAN_PIN
    if (result != 1) {
        std::printf("FAIL: ofxsPinLibraryOf() failed (the module returned %d)\n", result);

        return 1;
    }
    if ( moduleLoaded() ) {
        std::printf("FAIL: %s stays loaded after it is unloaded: ofxsPinLibraryOf() pinned it instead of %s\n",
                    SX_PIN_MODULE_NAME, SX_PIN_TARGET_NAME);

        return 1;
    }
    if ( !targetLoaded() ) {
        std::printf("FAIL: %s was unloaded with the module, although ofxsPinLibraryOf() returned true\n", SX_PIN_TARGET_NAME);

        return 1;
    }
    std::printf("PASS: %s stays loaded after %s is unloaded\n", SX_PIN_TARGET_NAME, SX_PIN_MODULE_NAME);
#else
    if (result != 0) {
        std::printf("FAIL: ofxsPinLibraryOf() can't pin on this system, but the module returned %d, not 0 (false)\n", result);

        return 1;
    }
    std::printf("PASS: ofxsPinLibraryOf() returns false on this system, which has no RTLD_NOLOAD or RTLD_NODELETE\n");
#endif

    return 0;
}
