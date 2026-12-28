// The shared library that functional_pin_library_module pins (see pin_library.cpp): a library that
// only the module uses, as libpangoft2 is for openfx-arena's Text plug-in.
#ifdef _WIN32
#define SX_PIN_EXPORT __declspec(dllexport)
#else
#define SX_PIN_EXPORT __attribute__((visibility("default")))
#endif

extern "C" SX_PIN_EXPORT int
sxPinTarget()
{
    return 42;
}
