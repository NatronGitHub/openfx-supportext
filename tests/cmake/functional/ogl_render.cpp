// functional_ogl_render: the OpenGL renders of ofxsOGLRender.h (component OGL_RENDER), in each context of a host that this
// system can make: OpenGL 2.1 (or a compatibility profile) and a core profile; and the loader (ofxsOGLUtilities.h), whose
// glad.h gives every OpenGL function of this test, as in a plug-in, on macOS too.
// 1. renders: for each kind that the host's context, or macOS's, can render, a texture of the host goes through a pass
//    in a framebuffer of the plug-in, then one in the output, a part of the host's framebuffer. Every value comes back
//    exactly, those outside [0,1], infinities and NaN included, for each format and both targets, and the pixels around the
//    output don't change. The plug-in's objects are those of an earlier render;
// 2. states: in a render, the state is the one that the header gives. After it, the host's state, its texture's
//    parameters and its number of objects are those from before, and no error is pending, also if the host's state is odd
//    (everything that a render sets), if the plug-in leaves it odd, if the render is abandoned, after the failures, and
//    after a std::bad_alloc, for each allocation in turn;
// 3. several inputs, mipmaps, in the host's texture or in a copy, a render in memory, an sRGB output, the output before the
//    first draw, and the destruction of an OGLContext in the host's context, in another one or in none;
// 4. chains: each render reads the texture that the one before drew, with no wait, in one context or in two of a share group,
//    and gives what the same renders give when each output goes through memory;
// 5. what can't be rendered fails before anything changes, and says why, with the version found if it is too old;
// 6. macOS: the lock of the context, a failed switch, the memory of the shared images, and renders in a row that overlap on the
//    GPU;
// 7. the loader: a function that the first context doesn't have is null, until a later context has it. With the argument
//    core_first (functional_ogl_render_core_first), the first context has a core profile. On macOS, another thread calls
//    OpenGL during a second load, and with the argument no_loader (functional_ogl_render_no_loader), this part is left out:
//    the first core profile is then that of an OGLContext, which has to load its functions.
// SX_GL_REQUIRE_CONTEXT, in the environment, names the contexts that the system is expected to make, such as "default
// compatibility core" (CI): each one that is missing, or that can't share its textures with another one, is a failure.
// Without it, the test prints "SKIPPED: " if there is none of OpenGL 2.1 or later. On Linux, the contexts are EGL's, without
// a display; Mesa's environment variable MESA_GL_VERSION_OVERRIDE=2.1 (functional_ogl_render_2_1) gives one of OpenGL 2.1,
// which drivers no longer make: then only the default one is expected, of that version.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <thread>
#include <vector>

#if defined(__APPLE__)
#include <dlfcn.h>
#include <IOSurface/IOSurface.h>
#include <OpenGL/OpenGL.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#include "glad.h"
#include "ofxsOGLUtilities.h"
#ifdef __APPLE__
extern "C" void glClampColorARB(GLenum target, GLenum clamp); // not in glad, nor these ones
#ifndef GL_UNPACK_CLIENT_STORAGE_APPLE
#define GL_UNPACK_CLIENT_STORAGE_APPLE 0x85B2
#endif
#ifndef GL_PACK_ROW_BYTES_APPLE
#define GL_PACK_ROW_BYTES_APPLE 0x8A15
#define GL_UNPACK_ROW_BYTES_APPLE 0x8A16
#endif
#endif
#ifndef GL_ALPHA32F_ARB
#define GL_ALPHA32F_ARB 0x8816
#endif
#ifndef GL_INTENSITY32F_ARB
#define GL_INTENSITY32F_ARB 0x8817
#endif
#ifndef GL_LUMINANCE32F_ARB
#define GL_LUMINANCE32F_ARB 0x8818
#endif
#ifndef GL_VERTEX_PROGRAM_ARB
#define GL_VERTEX_PROGRAM_ARB 0x8620
#endif
#ifndef GL_FRAGMENT_PROGRAM_ARB
#define GL_FRAGMENT_PROGRAM_ARB 0x8804
#endif
#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif

#include "ofxsOGLRender.h"

#include "SxCheck.h"

static int gAllocations = -1; // how many allocations of this program succeed before one throws, or -1 for all

// The code at address is in this program, and not in the OpenGL driver, whose allocations can't fail without a crash.
static bool
isInThisProgram(const void* address)
{
#ifdef _WIN32
    (void)address; // (a library has its own operator new there)

    return true;
#else
    Dl_info caller;
    Dl_info program;

    return dladdr(address, &caller) && dladdr(&gAllocations, &program) && caller.dli_fbase == program.dli_fbase;
#endif
}

#ifdef _MSC_VER
#include <intrin.h>
#define SX_CALLER _ReturnAddress()
#define SX_NOINLINE __declspec(noinline)
#else
#define SX_CALLER __builtin_return_address(0)
#define SX_NOINLINE __attribute__((noinline)) // (GCC warns of free() for what operator new returned, if it sees only one)
#endif

SX_NOINLINE void*
operator new(std::size_t size)
{
    if ( gAllocations >= 0 && isInThisProgram(SX_CALLER) && gAllocations-- == 0 ) {
        throw std::bad_alloc();
    }
    void* const memory = std::malloc(size ? size : 1);
    if (!memory) {
        throw std::bad_alloc();
    }

    return memory;
}

SX_NOINLINE void
operator delete(void* memory) noexcept
{
    std::free(memory);
}

SX_NOINLINE void
operator delete(void* memory,
                std::size_t) noexcept
{
    std::free(memory);
}

#ifdef __APPLE__
// These two replace the system's functions in this program, ofxsOGLRender.cpp included, and call them.
static bool gFailSwitch = false; // CGLSetCurrentContext() fails
static std::vector<IOSurfaceID> gSurfaces; // all those made

extern "C" CGLError
CGLSetCurrentContext(CGLContextObj context)
{
    static const auto system = reinterpret_cast<CGLError (*)(CGLContextObj)>( dlsym(RTLD_NEXT, "CGLSetCurrentContext") );

    return gFailSwitch ? kCGLBadContext : system(context);
}

extern "C" IOSurfaceRef
IOSurfaceCreate(CFDictionaryRef properties)
{
    static const auto system = reinterpret_cast<IOSurfaceRef (*)(CFDictionaryRef)>( dlsym(RTLD_NEXT, "IOSurfaceCreate") );
    const IOSurfaceRef surface = system(properties);
    if (surface) {
        const int allocations = gAllocations;
        gAllocations = -1; // (this one is the test's)
        gSurfaces.push_back( IOSurfaceGetID(surface) );
        gAllocations = allocations;
    }

    return surface;
}
#endif

using OFX::OGLContext;
using OFX::OGLInput;
using OFX::OGLRender;
using SxCheck::check;

namespace {
typedef std::vector<float> Pixels; // RGBA

enum ProfileEnum
{
    eProfileOld, // what the system gives without a version: OpenGL 2.1 on macOS, else often the latest compatibility profile
    eProfileCompatibility, // 3.3 or later (not on macOS)
    eProfileCore // 3.3 or later
};

const char*
profileName(ProfileEnum profile)
{
    const char* const names[] = {"default", "compatibility", "core"};

    return names[profile];
}

// SX_GL_REQUIRE_CONTEXT, or Mesa's override of the version, says that the system can make this context.
bool
isRequired(ProfileEnum profile)
{
    const char* const require = std::getenv("SX_GL_REQUIRE_CONTEXT");
    const std::string required = std::getenv("MESA_GL_VERSION_OVERRIDE") ? "default" : require ? require : "";

    return required.find( profileName(profile) ) != std::string::npos;
}

// A context of a host, current during its lifetime; then none is. It is null if the system can't make it. It shares the
// textures of another one of the same profile, if there is one.
class HostContext
{
public:
    explicit HostContext(ProfileEnum profile, const HostContext* share = nullptr);
    ~HostContext();

    void setCurrent(bool current) const;

    explicit operator bool() const { return _context != nullptr; }

    HostContext(const HostContext&) = delete;
    HostContext& operator=(const HostContext&) = delete;

private:
#if defined(__APPLE__)
    CGLContextObj _context = nullptr;
#elif defined(_WIN32)
    HWND _window = nullptr;
    HDC _device = nullptr;
    HGLRC _context = nullptr;
#else
    void* _context = nullptr;
#endif
};

#if defined(__APPLE__)
HostContext::HostContext(ProfileEnum profile,
                         const HostContext* share)
{
    if (profile == eProfileCompatibility) {
        return;
    }
    const auto version = static_cast<CGLPixelFormatAttribute>(profile == eProfileCore ? kCGLOGLPVersion_3_2_Core : kCGLOGLPVersion_Legacy);
    const auto end = static_cast<CGLPixelFormatAttribute>(0);
    const CGLPixelFormatAttribute hardware[] = {kCGLPFAOpenGLProfile, version, kCGLPFAAccelerated, kCGLPFAAllowOfflineRenderers, end};
    const CGLPixelFormatAttribute any[] = {kCGLPFAOpenGLProfile, version, end};
    CGLPixelFormatObj format = nullptr;
    GLint count = 0;
    if (CGLChoosePixelFormat(hardware, &format, &count) != kCGLNoError || !format) {
        CGLChoosePixelFormat(any, &format, &count);
    }
    if (format) {
        CGLCreateContext(format, share ? share->_context : nullptr, &_context);
        CGLReleasePixelFormat(format);
    }
    setCurrent(true);
}

HostContext::~HostContext()
{
    setCurrent(false);
    if (_context) {
        CGLReleaseContext(_context);
    }
}

void
HostContext::setCurrent(bool current) const
{
    CGLSetCurrentContext(current ? _context : nullptr);
}

#elif defined(_WIN32)
HostContext::HostContext(ProfileEnum profile,
                         const HostContext* share)
{
    _window = CreateWindowA("STATIC", "", WS_POPUP, 0, 0, 8, 8, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    _device = _window ? GetDC(_window) : nullptr;
    PIXELFORMATDESCRIPTOR format = {};
    format.nSize = sizeof(format);
    format.nVersion = 1;
    format.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL;
    format.iPixelType = PFD_TYPE_RGBA;
    format.cColorBits = 24;
    if ( !_device || !SetPixelFormat(_device, ChoosePixelFormat(_device, &format), &format) ) {
        return;
    }
    _context = wglCreateContext(_device);
    if (!_context || profile == eProfileOld) {
        if ( _context && share && !wglShareLists(share->_context, _context) ) {
            std::printf( "context: wglShareLists() failed: error %lu\n", GetLastError() );
            wglDeleteContext(_context);
            _context = nullptr;
        }
        setCurrent(true);

        return;
    }
    setCurrent(true);
    typedef HGLRC (WINAPI * CreateContext)(HDC, HGLRC, const int*);
    const auto create = reinterpret_cast<CreateContext>( reinterpret_cast<void*>( wglGetProcAddress("wglCreateContextAttribsARB") ) );
    wglMakeCurrent(nullptr, nullptr);
    wglDeleteContext(_context);
    // WGL_CONTEXT_MAJOR_VERSION_ARB, WGL_CONTEXT_MINOR_VERSION_ARB, WGL_CONTEXT_PROFILE_MASK_ARB
    const int attributes[] = {0x2091, 3, 0x2092, 3, 0x9126, profile == eProfileCore ? 1 : 2, 0};
    _context = create ? create(_device, share ? share->_context : nullptr, attributes) : nullptr;
    setCurrent(true);
}

HostContext::~HostContext()
{
    setCurrent(false);
    if (_context) {
        wglDeleteContext(_context);
    }
    if (_window) {
        ReleaseDC(_window, _device);
        DestroyWindow(_window);
    }
}

void
HostContext::setCurrent(bool current) const
{
    wglMakeCurrent(current && _context ? _device : nullptr, current ? _context : nullptr);
}

#else
// EGL without a window, opened at run time: the test needs neither its headers nor a display
struct Egl
{
    typedef int Int;
    typedef void* Handle;
    void* library = dlopen("libEGL.so.1", RTLD_NOW | RTLD_GLOBAL);
    Handle display = nullptr;

    template <class Function>
    Function get(const char* name) const
    {
        return reinterpret_cast<Function>( dlsym(library, name) );
    }

    Egl()
    {
        if (!library) {
            return;
        }
        const auto getAddress = get<Handle (*)(const char*)>("eglGetProcAddress");
        const auto getDisplay = reinterpret_cast<Handle (*)(unsigned int, Handle, const Int*)>( getAddress("eglGetPlatformDisplayEXT") );
        const auto getDevices = reinterpret_cast<unsigned int (*)(Int, Handle*, Int*)>( getAddress("eglQueryDevicesEXT") );
        Handle devices[16];
        Int count = 0;
        const auto tryDisplay = [&](unsigned int platform, Handle native) {
                                    const Handle candidate = (display || !getDisplay) ? nullptr : getDisplay(platform, native, nullptr);
                                    if ( candidate && get<unsigned int (*)(Handle, Int*, Int*)>("eglInitialize")(candidate, nullptr, nullptr) ) {
                                        display = candidate;
                                    }
                                };
        // first Mesa: it may crash on the device of a GPU for which it has no driver
        tryDisplay(0x31DD, nullptr); // EGL_PLATFORM_SURFACELESS_MESA
        if (!display && getDevices) {
            getDevices(16, devices, &count);
        }
        for (Int i = 0; i < count; ++i) {
            tryDisplay(0x313F, devices[i]); // EGL_PLATFORM_DEVICE_EXT
        }
        if (display) {
            get<unsigned int (*)(unsigned int)>("eglBindAPI")(0x30A2); // EGL_OPENGL_API, of this thread
        }
    }
};

const Egl&
egl()
{
    static const Egl instance;

    return instance;
}

HostContext::HostContext(ProfileEnum profile,
                         const HostContext* share)
{
    const Egl& e = egl();
    if (!e.display) {
        return;
    }
    e.get<unsigned int (*)(unsigned int)>("eglBindAPI")(0x30A2);
    const int configAttributes[] = {0x3033, 0, 0x3040, 8, 0x3038}; // EGL_SURFACE_TYPE: any; EGL_RENDERABLE_TYPE: EGL_OPENGL_BIT
    void* config = nullptr;
    int count = 0;
    e.get<unsigned int (*)(void*, const int*, void**, int, int*)>("eglChooseConfig")(e.display, configAttributes, &config, 1, &count);
    // EGL_CONTEXT_MAJOR_VERSION, EGL_CONTEXT_MINOR_VERSION, EGL_CONTEXT_OPENGL_PROFILE_MASK
    const int attributes[] = {0x3098, 3, 0x30FB, 3, 0x30FD, profile == eProfileCore ? 1 : 2, 0x3038};
    const int none[] = {0x3038};
    _context = e.get<void* (*)(void*, void*, void*, const int*)>("eglCreateContext")(e.display, count ? config : nullptr, share ? share->_context : nullptr,
                                                                                     profile == eProfileOld ? none : attributes);
    setCurrent(true);
}

HostContext::~HostContext()
{
    setCurrent(false);
    if (_context) {
        egl().get<unsigned int (*)(void*, void*)>("eglDestroyContext")(egl().display, _context);
    }
}

void
HostContext::setCurrent(bool current) const
{
    if (egl().display) {
        egl().get<unsigned int (*)(void*, void*, void*, void*)>("eglMakeCurrent")(egl().display, nullptr, nullptr, current ? _context : nullptr);
    }
}
#endif

GLint
getInteger(GLenum name)
{
    GLint values[4] = {}; // (GL_POLYGON_MODE gives two in a compatibility context)
    glGetIntegerv(name, values);

    return values[0];
}

void
clearErrors()
{
    while (glGetError() != GL_NO_ERROR) {
    }
}

int
glVersion()
{
    int major = 0;
    int minor = 0;
    std::sscanf(reinterpret_cast<const char*>( glGetString(GL_VERSION) ), "%d.%d", &major, &minor);

    return major * 10 + minor;
}

// glClampColor(), where the context has it
void
setClamp(GLenum name,
         GLenum value)
{
    if (glVersion() >= 30) {
        glClampColor(name, value);
    }
#ifdef __APPLE__
    else {
        glClampColorARB(name, value);
    }
#endif
}

const GLenum gCapabilities[] = {
    GL_BLEND, GL_CULL_FACE, GL_DEPTH_TEST, GL_SCISSOR_TEST, GL_STENCIL_TEST, GL_COLOR_LOGIC_OP, GL_POLYGON_OFFSET_FILL,
    GL_SAMPLE_ALPHA_TO_COVERAGE, GL_SAMPLE_COVERAGE, GL_CLIP_PLANE0, GL_CLIP_PLANE1, GL_CLIP_PLANE2, GL_CLIP_PLANE3, GL_CLIP_PLANE4,
    GL_CLIP_PLANE5, GL_CLIP_DISTANCE6, GL_CLIP_DISTANCE7, GL_FRAMEBUFFER_SRGB, GL_RASTERIZER_DISCARD, GL_PRIMITIVE_RESTART, GL_SAMPLE_MASK,
    // not in a core profile
    GL_ALPHA_TEST, GL_COLOR_SUM, GL_FOG, GL_LIGHTING, GL_POLYGON_STIPPLE, GL_TEXTURE_GEN_S, GL_TEXTURE_GEN_T, GL_TEXTURE_GEN_R,
    GL_TEXTURE_GEN_Q, GL_VERTEX_PROGRAM_ARB, GL_FRAGMENT_PROGRAM_ARB
};
const struct
{
    GLenum target;
    GLenum binding;
} gTargets[] = {{GL_TEXTURE_1D, GL_TEXTURE_BINDING_1D}, {GL_TEXTURE_2D, GL_TEXTURE_BINDING_2D}, {GL_TEXTURE_3D, GL_TEXTURE_BINDING_3D},
                {GL_TEXTURE_CUBE_MAP, GL_TEXTURE_BINDING_CUBE_MAP}, {GL_TEXTURE_RECTANGLE, GL_TEXTURE_BINDING_RECTANGLE}};
const GLenum gMatrices[][2] = {{GL_TEXTURE, GL_TEXTURE_MATRIX}, {GL_PROJECTION, GL_PROJECTION_MATRIX}, {GL_MODELVIEW, GL_MODELVIEW_MATRIX}};
// (the alignments first)
const GLenum gPixelStore[] = {
    GL_PACK_ALIGNMENT, GL_UNPACK_ALIGNMENT, GL_PACK_SWAP_BYTES, GL_PACK_LSB_FIRST, GL_PACK_ROW_LENGTH, GL_PACK_IMAGE_HEIGHT,
    GL_PACK_SKIP_ROWS, GL_PACK_SKIP_PIXELS, GL_PACK_SKIP_IMAGES, GL_UNPACK_SWAP_BYTES, GL_UNPACK_LSB_FIRST, GL_UNPACK_ROW_LENGTH,
    GL_UNPACK_IMAGE_HEIGHT, GL_UNPACK_SKIP_ROWS, GL_UNPACK_SKIP_PIXELS, GL_UNPACK_SKIP_IMAGES,
#ifdef __APPLE__
    GL_PACK_ROW_BYTES_APPLE, GL_UNPACK_ROW_BYTES_APPLE, GL_UNPACK_CLIENT_STORAGE_APPLE
#endif
};
const GLenum gBuffers[][2] = {{GL_ARRAY_BUFFER, GL_ARRAY_BUFFER_BINDING}, {GL_PIXEL_PACK_BUFFER, GL_PIXEL_PACK_BUFFER_BINDING},
                              {GL_PIXEL_UNPACK_BUFFER, GL_PIXEL_UNPACK_BUFFER_BINDING}};
const int kUnits = 16;
// OpenGL 2.1's changes of the pixels that are uploaded or read, with the default values
const struct
{
    GLenum name;
    GLfloat value;
} gPixelTransfer[] = {
    {GL_MAP_COLOR, 0.f}, {GL_MAP_STENCIL, 0.f}, {GL_INDEX_SHIFT, 0.f}, {GL_INDEX_OFFSET, 0.f}, {GL_RED_SCALE, 1.f}, {GL_GREEN_SCALE, 1.f},
    {GL_BLUE_SCALE, 1.f}, {GL_ALPHA_SCALE, 1.f}, {GL_DEPTH_SCALE, 1.f}, {GL_RED_BIAS, 0.f}, {GL_GREEN_BIAS, 0.f}, {GL_BLUE_BIAS, 0.f},
    {GL_ALPHA_BIAS, 0.f}, {GL_DEPTH_BIAS, 0.f}
};
const GLenum gClientArrays[] = {GL_VERTEX_ARRAY, GL_NORMAL_ARRAY, GL_COLOR_ARRAY, GL_SECONDARY_COLOR_ARRAY, GL_FOG_COORD_ARRAY,
                                GL_INDEX_ARRAY, GL_EDGE_FLAG_ARRAY};

// the vertex arrays that are enabled in the vertex array object that is bound: a bit for each
int
enabledArrays(bool core)
{
    int enabled = 0;
    for (GLuint i = 0; i < 16; ++i) {
        GLint value[4] = {};
        glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, value);
        enabled |= (value[0] != 0) << i;
    }
    for (int i = 0; i < 7; ++i) {
        enabled |= (glIsEnabled(gClientArrays[i]) != 0) << (16 + i);
    }
    if (!core) {
        const GLint active = getInteger(GL_CLIENT_ACTIVE_TEXTURE);
        for (int i = 0; i < 8 && i < getInteger(GL_MAX_TEXTURE_COORDS); ++i) {
            glClientActiveTexture(GL_TEXTURE0 + i);
            enabled |= (glIsEnabled(GL_TEXTURE_COORD_ARRAY) != 0) << (23 + i);
        }
        glClientActiveTexture( static_cast<GLenum>(active) );
    }

    return enabled;
}

// What a render could change in the current context, with a name for the messages, and its number of textures, framebuffers
// and programs. It leaves no error. (What the context doesn't have is 0.)
struct State
{
    std::vector<std::pair<std::string, double> > values;

    void add(const std::string& name,
             double value)
    {
        values.push_back( std::make_pair(name, value) );
    }

    void get(const std::string& name,
             GLenum query,
             int count = 1)
    {
        GLdouble v[16] = {};
        glGetDoublev(query, v);
        for (int i = 0; i < count; ++i) {
            add(name, v[i]);
        }
    }

    State(GLenum target,
          GLuint texture)
    {
        const struct
        {
            const char* name;
            GLenum query;
            int count;
        } queries[] = {
            {"program", GL_CURRENT_PROGRAM, 1}, {"matrix mode", GL_MATRIX_MODE, 1}, {"active unit", GL_ACTIVE_TEXTURE, 1},
            {"draw framebuffer", GL_DRAW_FRAMEBUFFER_BINDING, 1}, {"read framebuffer", GL_READ_FRAMEBUFFER_BINDING, 1},
            {"draw buffer", GL_DRAW_BUFFER, 1}, {"read buffer", GL_READ_BUFFER, 1}, {"modelview depth", GL_MODELVIEW_STACK_DEPTH, 1},
            {"projection depth", GL_PROJECTION_STACK_DEPTH, 1}, {"attribute depth", GL_ATTRIB_STACK_DEPTH, 1},
            {"client attribute depth", GL_CLIENT_ATTRIB_STACK_DEPTH, 1}, {"clamp", GL_CLAMP_FRAGMENT_COLOR, 1}, {"read clamp", GL_CLAMP_READ_COLOR, 1},
            {"vertex array", GL_VERTEX_ARRAY_BINDING, 1}, {"viewport", GL_VIEWPORT, 4}, {"scissor box", GL_SCISSOR_BOX, 4},
            {"color mask", GL_COLOR_WRITEMASK, 4}, {"color", GL_CURRENT_COLOR, 4}, {"clear color", GL_COLOR_CLEAR_VALUE, 4},
            {"clear depth", GL_DEPTH_CLEAR_VALUE, 1}, {"clear stencil", GL_STENCIL_CLEAR_VALUE, 1}, {"depth mask", GL_DEPTH_WRITEMASK, 1},
            {"depth function", GL_DEPTH_FUNC, 1}, {"depth range", GL_DEPTH_RANGE, 2}, {"blend color", GL_BLEND_COLOR, 4},
            {"blend equation", GL_BLEND_EQUATION_RGB, 1}, {"blend alpha equation", GL_BLEND_EQUATION_ALPHA, 1},
            {"blend source", GL_BLEND_SRC_RGB, 1}, {"blend destination", GL_BLEND_DST_RGB, 1}, {"blend alpha source", GL_BLEND_SRC_ALPHA, 1},
            {"blend alpha destination", GL_BLEND_DST_ALPHA, 1}, {"stencil function", GL_STENCIL_FUNC, 1}, {"stencil reference", GL_STENCIL_REF, 1},
            {"stencil value mask", GL_STENCIL_VALUE_MASK, 1}, {"stencil mask", GL_STENCIL_WRITEMASK, 1}, {"stencil fail", GL_STENCIL_FAIL, 1},
            {"stencil depth fail", GL_STENCIL_PASS_DEPTH_FAIL, 1}, {"stencil pass", GL_STENCIL_PASS_DEPTH_PASS, 1},
            {"back stencil function", GL_STENCIL_BACK_FUNC, 1}, {"back stencil reference", GL_STENCIL_BACK_REF, 1},
            {"back stencil value mask", GL_STENCIL_BACK_VALUE_MASK, 1}, {"back stencil mask", GL_STENCIL_BACK_WRITEMASK, 1},
            {"back stencil fail", GL_STENCIL_BACK_FAIL, 1}, {"back stencil depth fail", GL_STENCIL_BACK_PASS_DEPTH_FAIL, 1},
            {"back stencil pass", GL_STENCIL_BACK_PASS_DEPTH_PASS, 1}, {"cull face", GL_CULL_FACE_MODE, 1}, {"front face", GL_FRONT_FACE, 1},
            {"polygon mode", GL_POLYGON_MODE, 1}, {"polygon factor", GL_POLYGON_OFFSET_FACTOR, 1}, {"polygon units", GL_POLYGON_OFFSET_UNITS, 1},
            {"logic op", GL_LOGIC_OP_MODE, 1}, {"line width", GL_LINE_WIDTH, 1}, {"point size", GL_POINT_SIZE, 1}
        };
        for (const auto& q : queries) {
            get(q.name, q.query, q.count);
        }
        for (GLenum name : gPixelStore) {
            get("pixel store " + std::to_string(name), name);
        }
        for (const auto& transfer : gPixelTransfer) {
            get("pixel transfer " + std::to_string(transfer.name), transfer.name);
        }
        for (const auto& buffer : gBuffers) {
            get("buffer " + std::to_string(buffer[0]), buffer[1]);
        }
        get("element buffer", GL_ELEMENT_ARRAY_BUFFER_BINDING);
        get("client active texture", GL_CLIENT_ACTIVE_TEXTURE);
        add( "enabled arrays", enabledArrays(getInteger(GL_CLIENT_ACTIVE_TEXTURE) == 0) );
        for (GLenum name : {GL_COLOR_ARRAY_SIZE, GL_COLOR_ARRAY_TYPE, GL_COLOR_ARRAY_STRIDE, GL_COLOR_ARRAY_BUFFER_BINDING,
                            GL_VERTEX_ARRAY_SIZE, GL_VERTEX_ARRAY_STRIDE, GL_VERTEX_ARRAY_BUFFER_BINDING}) {
            get("array parameter " + std::to_string(name), name);
        }
        for (GLuint i = 0; i < 16; ++i) { // what OddState and the plug-in's draws set
            for (GLenum name : {GL_VERTEX_ATTRIB_ARRAY_SIZE, GL_VERTEX_ATTRIB_ARRAY_STRIDE, GL_VERTEX_ATTRIB_ARRAY_TYPE,
                                GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, GL_VERTEX_ATTRIB_ARRAY_DIVISOR}) {
                GLint value[4] = {};
                glGetVertexAttribiv(i, name, value);
                add("attribute " + std::to_string(i) + " parameter " + std::to_string(name), value[0]);
            }
            void* pointer = nullptr;
            glGetVertexAttribPointerv(i, GL_VERTEX_ATTRIB_ARRAY_POINTER, &pointer);
            add( "attribute " + std::to_string(i) + " pointer", static_cast<double>( reinterpret_cast<std::size_t>(pointer) ) );
        }
        for (GLenum name : {GL_COLOR_ARRAY_POINTER, GL_VERTEX_ARRAY_POINTER}) {
            void* pointer = nullptr;
            glGetPointerv(name, &pointer);
            add( "array pointer " + std::to_string(name), static_cast<double>( reinterpret_cast<std::size_t>(pointer) ) );
        }
        for (GLuint i = 0; i < 4 && glVersion() >= 30; ++i) {
            GLboolean mask[4] = {};
            glGetBooleani_v(GL_COLOR_WRITEMASK, i, mask);
            add("color mask of a buffer", mask[0] + 2 * mask[1] + 4 * mask[2] + 8 * mask[3]);
            add( "blending of a buffer", glIsEnabledi(GL_BLEND, i) );
        }
        const GLint active = getInteger(GL_ACTIVE_TEXTURE);
        for (int unit = kUnits - 1; unit >= 0; --unit) { // ends with unit 0
            const std::string u = "unit " + std::to_string(unit);
            glActiveTexture(GL_TEXTURE0 + unit);
            for (const auto& t : gTargets) {
                add( u + " enables " + std::to_string(t.target), unit < getInteger(GL_MAX_TEXTURE_UNITS) ? glIsEnabled(t.target) : 0 );
                get(u + " binding " + std::to_string(t.target), t.binding);
            }
            if (glVersion() >= 33) {
                get(u + " sampler", GL_SAMPLER_BINDING);
            }
        }
        for (const auto& matrix : gMatrices) {
            get("matrix " + std::to_string(matrix[0]), matrix[1], 16);
        }
        for (GLenum name : gCapabilities) {
            add( "capability " + std::to_string(name), glIsEnabled(name) );
        }
        const GLint previous = getInteger(target == GL_TEXTURE_2D ? GL_TEXTURE_BINDING_2D : GL_TEXTURE_BINDING_RECTANGLE);
        glBindTexture(target, texture);
        for (GLenum name : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER, GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, GL_TEXTURE_BASE_LEVEL,
                            GL_TEXTURE_MAX_LEVEL, GL_TEXTURE_MAX_ANISOTROPY_EXT}) {
            GLint value = 0;
            glGetTexParameteriv(target, name, &value);
            add("texture parameter " + std::to_string(name), value);
        }
        GLint swizzle[4] = {};
        if (glVersion() >= 33) {
            glGetTexParameteriv(target, GL_TEXTURE_SWIZZLE_RGBA, swizzle);
        }
        for (GLint s : swizzle) {
            add("swizzle", s);
        }
        glBindTexture( target, static_cast<GLuint>(previous) );
        glActiveTexture( static_cast<GLenum>(active) );
        int objects = 0;
        for (GLuint name = 1; name < 2000; ++name) {
            objects += glIsTexture(name) + glIsFramebuffer(name);
        }
        add("number of objects", objects);
        clearErrors();
    }

    // "" if this is the same as before, else the first differences
    std::string differences(const State& before) const
    {
        std::string result;
        for (std::size_t i = 0; i < values.size() && result.size() < 200; ++i) {
            if (values[i].second != before.values[i].second) {
                result += ' ' + values[i].first + ": " + std::to_string(before.values[i].second) + " -> " + std::to_string(values[i].second) + ';';
            }
        }

        return result;
    }
};

void
checkRestored(const std::string& name,
              State before,
              GLenum target,
              GLuint texture,
              int newObjects = 0)
{
    check(glGetError() == GL_NO_ERROR, name, "no OpenGL error is pending");
    before.values.back().second += newObjects;
    const std::string differences = State(target, texture).differences(before);
    check(differences.empty(), name + ": the host's state is restored," + differences);
}

GLuint
makeProgram(const std::string& vertex,
            const std::string& fragment)
{
    const GLuint program = glCreateProgram();
    for (int i = 0; i < 2; ++i) {
        const GLuint shader = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        const GLchar* const source = (i ? fragment : vertex).c_str();
        glShaderSource(shader, 1, &source, nullptr);
        glCompileShader(shader);
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    check(linked != 0, "a test program links");

    return program;
}

// Sets everything in the current context that would change a render, or that a render changes, to unusual values. The
// objects are made once for each context.
class OddState
{
public:
    explicit OddState(bool core)
        : _core(core)
        , _version( glVersion() )
        , _program( core ? makeProgram("#version 330\nvoid main() { gl_Position = vec4(0.); }\n", "#version 330\nout vec4 c;\nvoid main() { c = vec4(9.); }\n") :
                    makeProgram("void main() { gl_Position = gl_Vertex; }\n", "void main() { gl_FragColor = vec4(9.); }\n") )
    {
        glGenTextures(5, _textures);
        glGenBuffers(1, &_buffer);
        glBindBuffer(GL_ARRAY_BUFFER, _buffer);
        glBufferData(GL_ARRAY_BUFFER, 64, nullptr, GL_STATIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        if (_version >= 33) {
            glGenSamplers(1, &_sampler);
        }
        glGenVertexArrays(1, &_vertexArray);
        glGenFramebuffers(1, &_framebuffer);
        // the textures are made by their first binding
        for (int i = 0; i < 5; ++i) {
            glBindTexture(gTargets[i].target, _textures[i]);
            glBindTexture(gTargets[i].target, 0);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, _framebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        clearErrors();
    }

    // For a plug-in or a host, which keeps its framebuffer and the viewport's corner. Without vertexArray, the default vertex
    // array is bound, which has no arrays in a core profile.
    void set(bool plugin,
             bool vertexArray) const
    {
        glBindVertexArray(vertexArray ? _vertexArray : 0);
        if (vertexArray || !_core) {
            glBindBuffer(GL_ARRAY_BUFFER, _buffer);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, _buffer);
            for (GLuint i = 0; i < 16; ++i) {
                glVertexAttribPointer(i, 3, GL_FLOAT, GL_FALSE, 20, reinterpret_cast<const void*>( std::size_t(4) ));
                glEnableVertexAttribArray(i);
                if (_version >= 33) {
                    glVertexAttribDivisor(i, 2);
                }
            }
            if (!_core) {
                glColorPointer(3, GL_FLOAT, 24, reinterpret_cast<const void*>( std::size_t(8) ));
                for (GLenum array : gClientArrays) {
                    glEnableClientState(array);
                }
                for (int i = 0; i < getInteger(GL_MAX_TEXTURE_COORDS); ++i) {
                    glClientActiveTexture(GL_TEXTURE0 + i);
                    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
                }
                glClientActiveTexture(GL_TEXTURE1);
            }
        }
        for (int unit = 0; unit < kUnits; ++unit) {
            glActiveTexture(GL_TEXTURE0 + unit);
            for (int i = 0; i < 5; ++i) {
                glBindTexture(gTargets[i].target, unit % 2 ? _textures[i] : 0); // not the same in all units
                if ( !_core && unit < getInteger(GL_MAX_TEXTURE_UNITS) ) {
                    glEnable(gTargets[i].target);
                }
            }
            if (_version >= 33) {
                glBindSampler(unit, unit % 2 ? _sampler : 0);
            }
        }
        for (GLenum name : gPixelStore) {
            glPixelStorei(name, 2);
        }
        setClamp(GL_CLAMP_READ_COLOR, GL_TRUE);
        for (const auto& buffer : gBuffers) {
            glBindBuffer(buffer[0], _buffer);
        }
        glActiveTexture(GL_TEXTURE0);
        if (!_core) {
            for (const auto& matrix : gMatrices) {
                glMatrixMode(matrix[0]);
                glLoadIdentity();
                glScalef(.5f, .25f, 1.f);
            }
            glAlphaFunc(GL_NEVER, 0.f);
            glColor4f(.1f, .2f, .3f, .4f);
            setClamp(GL_CLAMP_FRAGMENT_COLOR, GL_TRUE);
            for (const auto& transfer : gPixelTransfer) {
                glPixelTransferf(transfer.name, transfer.value + 1.f);
            }
            const GLubyte stipple[128] = {};
            glPolygonStipple(stipple);
        }
        for (GLenum name : gCapabilities) {
            glEnable(name);
        }
        glBlendColor(.1f, .2f, .3f, .4f);
        glBlendEquationSeparate(GL_FUNC_SUBTRACT, GL_MAX);
        glBlendFuncSeparate(GL_ZERO, GL_DST_COLOR, GL_DST_ALPHA, GL_SRC_ALPHA);
        glClearColor(.5f, .25f, .125f, .75f); // (NVIDIA doesn't always return the same value above 1)
        glClearDepth(.5);
        glClearStencil(3);
        glColorMask(GL_FALSE, GL_TRUE, GL_FALSE, GL_TRUE);
        glCullFace(GL_FRONT_AND_BACK);
        glDepthFunc(GL_NEVER);
        glDepthMask(GL_FALSE);
        glDepthRange(.25, .75);
        glFrontFace(GL_CW);
        glLineWidth(.5f);
        glLogicOp(GL_CLEAR);
        glPointSize(3.f);
        glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
        glPolygonOffset(2.f, 3.f);
        glScissor(1, 1, 1, 1);
        glStencilFuncSeparate(GL_FRONT, GL_NEVER, 1, 0x80000001u);
        glStencilFuncSeparate(GL_BACK, GL_GREATER, 2, 0xfffffff3u);
        glStencilMaskSeparate(GL_FRONT, 0x80000005u);
        glStencilMaskSeparate(GL_BACK, 6);
        glStencilOpSeparate(GL_FRONT, GL_ZERO, GL_INCR, GL_DECR);
        glStencilOpSeparate(GL_BACK, GL_INVERT, GL_REPLACE, GL_ZERO);
        glUseProgram(_program);
        if (_version >= 30) { // not the same for all the draw buffers
            glColorMaski(1, GL_TRUE, GL_TRUE, GL_FALSE, GL_FALSE);
            glDisablei(GL_BLEND, 1);
        }
        if (plugin) {
            glBindFramebuffer(GL_FRAMEBUFFER, _framebuffer);
            glViewport(2, 1, 3, 2);
        }
        glActiveTexture(GL_TEXTURE5);
        clearErrors(); // (from what this version doesn't have)
    }

private:
    bool _core;
    int _version;
    GLuint _program;
    GLuint _textures[5];
    GLuint _buffer = 0;
    GLuint _sampler = 0;
    GLuint _vertexArray = 0;
    GLuint _framebuffer = 0;
};

// one kind of image of the host
struct Case
{
    const char* name;
    GLenum target;
    GLint internalFormat;
    GLenum format; // of the texture: GL_RGBA, GL_RGB, GL_RED (an Alpha image); not in a core profile: GL_ALPHA, GL_LUMINANCE, GL_INTENSITY
    bool half; // the special values are those that half floats hold
    double scale; // the values are multiples of 1/scale in [0,1], or if it is 0, the special ones
    int width;
    int height;
};

const Case gCases[] = {
    {"RGBA 32-bit float", GL_TEXTURE_2D, GL_RGBA32F, GL_RGBA, false, 0., 7, 5},
    {"RGBA 32-bit float, rectangle", GL_TEXTURE_RECTANGLE, GL_RGBA32F, GL_RGBA, false, 0., 64, 33},
    {"RGB 32-bit float", GL_TEXTURE_2D, GL_RGB32F, GL_RGB, false, 0., 64, 33},
    {"Alpha 32-bit float", GL_TEXTURE_2D, GL_ALPHA32F_ARB, GL_ALPHA, false, 0., 5, 9},
    {"Alpha as red, 32-bit float", GL_TEXTURE_2D, GL_R32F, GL_RED, false, 0., 5, 9},
    {"Alpha as red, 32-bit float, rectangle", GL_TEXTURE_RECTANGLE, GL_R32F, GL_RED, false, 0., 5, 9},
    {"luminance 32-bit float", GL_TEXTURE_2D, GL_LUMINANCE32F_ARB, GL_LUMINANCE, false, 0., 5, 9},
    {"luminance 32-bit float, rectangle", GL_TEXTURE_RECTANGLE, GL_LUMINANCE32F_ARB, GL_LUMINANCE, false, 0., 5, 9},
    {"intensity 32-bit float, rectangle", GL_TEXTURE_RECTANGLE, GL_INTENSITY32F_ARB, GL_INTENSITY, false, 0., 5, 9},
    {"RGBA 16-bit", GL_TEXTURE_2D, GL_RGBA16, GL_RGBA, false, 65535., 300, 220},
    {"Alpha 16-bit, rectangle", GL_TEXTURE_RECTANGLE, GL_ALPHA16, GL_ALPHA, false, 65535., 300, 220},
    {"RGBA half float", GL_TEXTURE_2D, GL_RGBA16F, GL_RGBA, true, 0., 300, 220},
    {"RGB half float", GL_TEXTURE_2D, GL_RGB16F, GL_RGB, true, 0., 31, 2},
    {"RGBA 8-bit", GL_TEXTURE_2D, GL_RGBA8, GL_RGBA, true, 255., 31, 21},
    {"RGB 8-bit", GL_TEXTURE_2D, GL_RGB8, GL_RGB, true, 255., 31, 21},
    {"Alpha 8-bit", GL_TEXTURE_2D, GL_ALPHA8, GL_ALPHA, true, 255., 31, 21},
};

// The image as a shader reads it: no two neighbours have the same values, so that a shifted or a flipped image fails.
Pixels
makeImage(const Case& c)
{
    const float inf = std::numeric_limits<float>::infinity();
    // exact in half float too; 1/16384 is the least normal number of half floats
    const float half[] = {0.f, 1.f, -0.5f, 1.75f, 1365.f / 4096.f, -100.25f, 65504.f, 1.f / 16384.f, inf, -inf, std::nanf(""), 0.25f, 3.f};
    const float full[] = {0.f, 1.f, -0.4f, 1.75f, 1.f / 3.f, -1e10f, 1e30f, 1e-30f, inf, -inf, std::nanf(""), 65535.f / 65536.f, 3.f};
    Pixels pixels(static_cast<std::size_t>(c.width) * c.height * 4);
    for (std::size_t i = 0; i < pixels.size(); ++i) {
        const std::size_t channel = i % 4;
        const std::size_t k = (c.format == GL_LUMINANCE || c.format == GL_INTENSITY) ? i - channel : i; // one value for all
        if ( (c.format == GL_ALPHA || c.format == GL_RED) && channel != 3 ) {
            pixels[i] = 0.f;
        } else if ( (c.format == GL_RGB || c.format == GL_LUMINANCE) && channel == 3 ) {
            pixels[i] = 1.f;
        } else if (c.scale > 0.) {
            pixels[i] = static_cast<float>( ( (k * 7) % (static_cast<std::size_t>(c.scale) + 1) ) / c.scale );
        } else {
            pixels[i] = (c.half ? half : full)[(k + k / 13) % 13];
        }
    }

    return pixels;
}

// Every value is the expected one (a NaN is equal to any NaN). scale is that of Case: values of an integer texture are
// compared as integers, since OpenGL does not say how they are rounded to float (8-bit ones may have been half floats).
void
compare(const Pixels& got,
        const Pixels& expected,
        double scale,
        const std::string& what)
{
    std::size_t different = 0;
    std::size_t first = 0;
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const bool same = scale > 0. ? std::fabs(got[i] * scale - expected[i] * scale) < (scale > 255. ? 0.01 : 0.13) :
                          ( got[i] == expected[i] || ( std::isnan(got[i]) && std::isnan(expected[i]) ) );
        if (!same && different++ == 0) {
            first = i;
        }
    }
    if ( !SxCheck::count(different == 0) ) {
        std::printf("FAIL %s: %zu of %zu values differ, the first at %zu: %.9g instead of %.9g\n", what.c_str(), different,
                    expected.size(), first, got[first], expected[first]);
    }
}

const int kBorderX = 3; // around the output, in the host's framebuffer
const int kBorderY = 2;
const float kClear = -7.f;

// The host's side of a render: its texture, and its framebuffer, cleared, with a border around the output.
struct HostImages
{
    GLenum target;
    int width;
    int height;
    GLuint texture = 0;
    GLuint outputTexture = 0;
    GLuint framebuffer = 0;
    bool made = false; // false if the context doesn't have the format

    HostImages(GLenum t,
               GLint internalFormat,
               GLenum format,
               int w,
               int h,
               const Pixels& image)
        : target(t)
        , width(w)
        , height(h)
    {
        Pixels channels;
        for (std::size_t i = 0; i < image.size(); ++i) {
            const std::size_t channel = i % 4;
            if (format == GL_RGBA || (format == GL_RGB && channel != 3) || ( (format == GL_RED || format == GL_ALPHA) && channel == 3 ) ||
                ( (format == GL_LUMINANCE || format == GL_INTENSITY) && channel == 0 )) {
                channels.push_back(image[i]);
            }
        }
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glGenTextures(1, &texture);
        glBindTexture(target, texture);
        glTexImage2D( target, 0, internalFormat, width, height, 0, format == GL_INTENSITY ? GL_LUMINANCE : format, GL_FLOAT, channels.data() );
        made = (glGetError() == GL_NO_ERROR);
        // parameters that would spoil a render
        glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
        glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
        if (target == GL_TEXTURE_2D) { // (a rectangle texture has only level 0)
            glTexParameteri(target, GL_TEXTURE_BASE_LEVEL, 1);
            glTexParameteri(target, GL_TEXTURE_MAX_LEVEL, 1);
            glTexParameterf(target, GL_TEXTURE_MAX_ANISOTROPY_EXT, 2.f);
        }
        if (format == GL_RGB && glVersion() >= 33) { // (this changes nothing in an RGB texture)
            const GLint swizzle[] = {GL_RED, GL_GREEN, GL_BLUE, GL_ONE};
            glTexParameteriv(target, GL_TEXTURE_SWIZZLE_RGBA, swizzle);
        }
        glBindTexture(target, 0);
        glGenTextures(1, &outputTexture);
        glBindTexture(GL_TEXTURE_2D, outputTexture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, width + 2 * kBorderX, height + 2 * kBorderY, 0, GL_RGBA, GL_FLOAT, nullptr);
        glBindTexture(GL_TEXTURE_2D, 0);
        glGenFramebuffers(1, &framebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, outputTexture, 0);
        check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "the host's framebuffer");
        glClearColor(kClear, kClear, kClear, kClear);
        glClear(GL_COLOR_BUFFER_BIT);
        glClearColor(0.f, 0.f, 0.f, 0.f);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        clearErrors();
    }

    // as the host does before the render action
    void bind() const
    {
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glViewport(kBorderX, kBorderY, width, height);
    }

    // the whole framebuffer, in any state
    Pixels read() const
    {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        for (std::size_t i = 0; i < sizeof(gPixelStore) / sizeof(gPixelStore[0]); ++i) {
            glPixelStorei(gPixelStore[i], i < 2 ? 1 : 0);
        }
        for (const auto& transfer : gPixelTransfer) {
            glPixelTransferf(transfer.name, transfer.value);
        }
        setClamp(GL_CLAMP_READ_COLOR, GL_FALSE);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        Pixels got(static_cast<std::size_t>(width + 2 * kBorderX) * (height + 2 * kBorderY) * 4);
        glReadPixels( 0, 0, width + 2 * kBorderX, height + 2 * kBorderY, GL_RGBA, GL_FLOAT, got.data() );
        clearErrors();

        return got;
    }

    // what read() returns after a render of image, or of nothing if it is empty
    Pixels expected(const Pixels& image) const
    {
        const int stride = width + 2 * kBorderX;
        Pixels result(static_cast<std::size_t>(stride) * (height + 2 * kBorderY) * 4, kClear);
        for (std::size_t y = 0; !image.empty() && y < static_cast<std::size_t>(height); ++y) {
            std::copy( image.begin() + y * width * 4, image.begin() + (y + 1) * width * 4, result.begin() + ( (y + kBorderY) * stride + kBorderX ) * 4 );
        }

        return result;
    }
};

// The plug-in's side: its programs and the framebuffer of its first pass are made in the first render.
struct Plugin
{
    OGLContext& context;
    bool core; // its code is for a core profile
    bool hasSwizzle; // else, for eKindLegacy, a red texture is read as Alpha in a copy
    bool inHostContext; // it renders there, not in its own context
    mutable int copies = 0; // of inputs, that the last render has left in the host's context
    std::unique_ptr<OddState> odd; // what it leaves after a render
    GLuint programs[2] = {0, 0}; // for GL_TEXTURE_2D and GL_TEXTURE_RECTANGLE
    GLuint chainPrograms[2] = {0, 0}; // the same: twice the input's pixel at gl_FragCoord + offset, plus 1
    GLuint passTexture = 0;
    GLuint passFramebuffer = 0;

    Plugin(OGLContext& c,
           OGLContext::KindEnum kind,
           bool coreContext)
        : context(c)
        , core(kind == OGLContext::eKindCore)
        , hasSwizzle(c.version() >= 33 || c.extensions().find("_texture_swizzle ") != std::string::npos)
        , inHostContext( c.isCurrent() && c.version() == glVersion() )
    {
        const OGLRender render(context);
        check(bool(render), "a render that only makes objects");
        odd.reset( new OddState(coreContext) );
        for (int rectangle = 0; rectangle < (core ? 1 : 2); ++rectangle) {
            const std::string sampler = rectangle ? "Rect" : "";
            programs[rectangle] =
                core ? makeProgram("#version 330\nout vec2 uv;\nvoid main() { uv = vec2(gl_VertexID % 2, gl_VertexID / 2) * 2.; gl_Position = vec4(uv * 2. - 1., 0., 1.); }\n",
                                   "#version 330\nuniform sampler2D image;\nin vec2 uv;\nout vec4 color;\nvoid main() { color = texture(image, uv); }\n") :
                makeProgram("#version 120\nuniform vec2 size;\nvoid main() { gl_TexCoord[0].xy = gl_Vertex.xy * size; gl_Position = gl_ModelViewProjectionMatrix * gl_Vertex; }\n",
                            "#version 120\n" + std::string(rectangle ? "#extension GL_ARB_texture_rectangle : enable\n" : "") +
                            "uniform sampler2D" + sampler + " image;\nvoid main() { gl_FragColor = texture2D" + sampler + "(image, gl_TexCoord[0].xy); }\n");
            chainPrograms[rectangle] =
                core ? makeProgram("#version 330\nvoid main() { gl_Position = vec4(vec2(gl_VertexID % 2, gl_VertexID / 2) * 4. - 1., 0., 1.); }\n",
                                   "#version 330\nuniform sampler2D image;\nuniform vec2 offset;\nout vec4 color;\n"
                                   "void main() { color = texelFetch(image, ivec2(gl_FragCoord.xy + offset), 0) * 2. + 1.; }\n") :
                makeProgram("#version 120\nvoid main() { gl_Position = gl_Vertex; }\n",
                            "#version 120\n" + std::string(rectangle ? "#extension GL_ARB_texture_rectangle : enable\n" : "") + "uniform sampler2D" + sampler +
                            " image;\nuniform vec2 offset;\nuniform vec2 size;\nvoid main() { gl_FragColor = texture2D" + sampler +
                            "(image, (gl_FragCoord.xy + offset) / size) * 2. + 1.; }\n");
        }
        glGenTextures(1, &passTexture);
        glBindTexture(GL_TEXTURE_2D, passTexture); // (this makes it)
        glGenFramebuffers(1, &passFramebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, passFramebuffer);
    }

    // Before a render that needs count copies of its inputs: how many textures it adds to those of the host's context.
    int newCopies(int count) const
    {
        const int before = copies;
        copies = inHostContext ? count : 0;

        return copies - before;
    }

    // A node of a chain: its output is the window of the size (width, height) at (x,y) of an image, and its input is that image.
    // It has nothing to wait for.
    bool renderNode(const OGLInput& input,
                    int x,
                    int y,
                    int width,
                    int height) const
    {
        newCopies(core && input.target == GL_TEXTURE_RECTANGLE);
        OGLRender render( context, width, height, std::vector<OGLInput>(1, input) );
        if (!render) {
            return false;
        }
        const GLenum target = render.bindInput(0);
        const bool rectangle = (target == GL_TEXTURE_RECTANGLE);
        setParameters(target);
        glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        GLint size[2] = {1, 1};
        if (!rectangle) {
            glGetTexLevelParameteriv(target, 0, GL_TEXTURE_WIDTH, &size[0]);
            glGetTexLevelParameteriv(target, 0, GL_TEXTURE_HEIGHT, &size[1]);
        }
        GLint viewport[4]; // gl_FragCoord is that of the framebuffer
        glGetIntegerv(GL_VIEWPORT, viewport);
        const GLuint program = chainPrograms[rectangle];
        glUseProgram(program);
        glUniform2f( glGetUniformLocation(program, "offset"), static_cast<GLfloat>(x - viewport[0]), static_cast<GLfloat>(y - viewport[1]) );
        if (core) {
            glDrawArrays(GL_TRIANGLES, 0, 3);
        } else {
            glUniform2f( glGetUniformLocation(program, "size"), static_cast<GLfloat>(size[0]), static_cast<GLfloat>(size[1]) );
            glRectf(-1.f, -1.f, 1.f, 1.f);
        }

        return render.finish();
    }

    // draws the texture bound to target on the whole viewport
    void draw(GLenum target,
              int width,
              int height) const
    {
        setParameters(target);
        drawAsIs(target, width, height);
    }

    void setParameters(GLenum target) const
    {
        glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameterf(target, GL_TEXTURE_MAX_ANISOTROPY_EXT, 1.f); // (Mesa's software renderer uses it with GL_NEAREST too)
    }

    void drawAsIs(GLenum target,
                  int width,
                  int height) const
    {
        const bool rectangle = (target == GL_TEXTURE_RECTANGLE);
        glUseProgram(programs[rectangle]);
        if (core) {
            glDrawArrays(GL_TRIANGLES, 0, 3);
        } else {
            glUniform2f(glGetUniformLocation(programs[rectangle], "size"), rectangle ? width : 1.f, rectangle ? height : 1.f);
            glMatrixMode(GL_PROJECTION);
            glLoadIdentity();
            glOrtho(0, 1, 0, 1, -1, 1);
            glBegin(GL_QUADS);
            glVertex2f(0.f, 0.f);
            glVertex2f(1.f, 0.f);
            glVertex2f(1.f, 1.f);
            glVertex2f(0.f, 1.f);
            glEnd();
        }
    }

    // the state that the header promises
    void checkState(const std::string& name) const
    {
        for (GLenum capability : gCapabilities) {
            check( !glIsEnabled(capability), name + ": in the render, capability " + std::to_string(capability) + " is disabled" );
        }
        clearErrors();
        GLboolean mask[4] = {};
        glGetBooleanv(GL_COLOR_WRITEMASK, mask);
        check(mask[0] && mask[1] && mask[2] && mask[3] && getInteger(GL_DEPTH_WRITEMASK), name, "in the render, all channels are written");
        check(getInteger(GL_POLYGON_MODE) == GL_FILL, name, "in the render, polygons are filled");
        check(getInteger(GL_CURRENT_PROGRAM) == 0, name, "in the render, no program is bound");
        check( (getInteger(GL_VERTEX_ARRAY_BINDING) != 0) == core, name, "in the render, a vertex array is bound for core code only" );
        check(enabledArrays(core) == 0 && (core || getInteger(GL_CLIENT_ACTIVE_TEXTURE) == GL_TEXTURE0) && getInteger(GL_ELEMENT_ARRAY_BUFFER_BINDING) == 0, name, "in the render, no array is enabled");
        GLfloat clear[4] = {1.f, 1.f, 1.f, 1.f};
        glGetFloatv(GL_COLOR_CLEAR_VALUE, clear);
        check(clear[0] == 0.f && clear[1] == 0.f && clear[2] == 0.f && clear[3] == 0.f, name, "in the render, the clear color");
        for (GLuint i = 0; i < 2 && context.version() >= 30; ++i) {
            glGetBooleani_v(GL_COLOR_WRITEMASK, i, mask);
            check(mask[0] && mask[1] && mask[2] && mask[3] && !glIsEnabledi(GL_BLEND, i), name, "in the render, each draw buffer is written");
        }
        clearErrors();
        for (const auto& transfer : gPixelTransfer) {
            GLfloat value = transfer.value;
            glGetFloatv(transfer.name, &value);
            check( value == transfer.value, name + ": in the render, the default pixel transfer " + std::to_string(transfer.name) );
        }
        for (const auto& buffer : gBuffers) {
            check(getInteger(buffer[1]) == 0, name, "in the render, no buffer is bound");
        }
        for (std::size_t i = 0; i < sizeof(gPixelStore) / sizeof(gPixelStore[0]); ++i) {
            check( getInteger(gPixelStore[i]) == (i < 2 ? 1 : 0), name + ": in the render, the default pixel storage " + std::to_string(gPixelStore[i]) );
        }
        check(getInteger(GL_CLAMP_READ_COLOR) != GL_TRUE, name, "in the render, floats are not clamped when they are read");
        const GLint active = getInteger(GL_ACTIVE_TEXTURE);
        for (int unit = 0; unit < kUnits && context.version() >= 33; ++unit) {
            glActiveTexture(GL_TEXTURE0 + unit);
            check(getInteger(GL_SAMPLER_BINDING) == 0, name, "in the render, no sampler object is bound");
        }
        glActiveTexture(GL_TEXTURE0);
        for (const auto& matrix : gMatrices) {
            GLdouble values[16] = {};
            glGetDoublev(matrix[1], values);
            check(core || (values[0] == 1. && values[5] == 1. && values[12] == 0.), name, "in the render, the matrices are the identity");
        }
        glActiveTexture( static_cast<GLenum>(active) );
        clearErrors();
    }
};

// One render of the host's image, through a first pass in a framebuffer of the plug-in.
void
testRender(const std::string& name,
           const HostImages& host,
           const Pixels& image,
           const Case& c,
           const Plugin& plugin,
           bool leaveOdd,
           bool finish)
{
    host.bind();
    const State before(host.target, host.texture);
    std::vector<OGLInput> inputs(2); // the second one has no image
    inputs[0].target = host.target;
    inputs[0].index = host.texture;
    inputs[0].isAlpha = (c.format == GL_ALPHA || c.format == GL_RED);
    const bool converted = c.format == GL_RED && !plugin.hasSwizzle;
    const int newCopies = plugin.newCopies( converted || (plugin.core && host.target == GL_TEXTURE_RECTANGLE) );
    glEnable(GL_FRONT); // an error of the host is not one of the render
    {
        OGLRender render(plugin.context, host.width, host.height, inputs);
        check(bool(render), name, "the render starts");
        if (!render) {
            return;
        }
        plugin.checkState(name);
        const GLint output = getInteger(GL_DRAW_FRAMEBUFFER_BINDING);
        glBindTexture(GL_TEXTURE_2D, plugin.passTexture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, host.width, host.height, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, plugin.passFramebuffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, plugin.passTexture, 0);
        glViewport(0, 0, host.width, host.height);
        check(render.bindInput(1) == 0 && render.bindInput(2) == 0, name, "an input without an image");
        const GLenum target = render.bindInput(0);
        check(target == (plugin.core || converted ? GL_TEXTURE_2D : host.target), name, "the target of the input");
        glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        plugin.draw(target, host.width, host.height);
        render.bindOutput();
        check(getInteger(GL_DRAW_FRAMEBUFFER_BINDING) == output, name, "bindOutput()");
        glBindTexture(GL_TEXTURE_2D, plugin.passTexture);
        plugin.draw(GL_TEXTURE_2D, host.width, host.height);
        check(glGetError() == GL_NO_ERROR, name, "no OpenGL error in the render");
        if (leaveOdd) {
            plugin.odd->set(true, true);
        }
        if (finish) {
            check(render.error().empty() && render.finish() && render.error().empty(), name, "the render ends");
            check(!render && !render.finish() && !render.error().empty(), name, "it ends once");
            render.bindOutput();
            check(render.bindInput(0) == 0 && render.bindInput(1) == 0, name, "no input after the end");
        }
    }
    checkRestored(name, before, host.target, host.texture, newCopies);
    if (finish) {
        compare(host.read(), host.expected(image), c.scale, name);
    }
}

// The top mipmap level is the mean of the image, and an input without mipmaps is read at level 0 with any filter.
void
testMipmap(const std::string& name,
           const Plugin& plugin,
           GLenum hostTarget)
{
    Pixels image(4 * 4 * 4);
    double mean = 0.;
    for (std::size_t i = 0; i < image.size(); ++i) {
        image[i] = static_cast<float>(i / 4);
        mean += image[i] / image.size();
    }
    const HostImages host(hostTarget, GL_RGBA32F, GL_RGBA, 4, 4, image);
    const bool inPlace = plugin.inHostContext && hostTarget == GL_TEXTURE_2D;
    std::vector<OGLInput> inputs(1);
    inputs[0].target = host.target;
    inputs[0].index = host.texture;
    // the host's texture, or its copy, is used again: in the last render, it has the levels of the second one
    for (int i = 0; i < 3; ++i) {
        inputs[0].mipmap = (i == 1);
        const int newCopies = plugin.newCopies(!inPlace);
        glBindFramebuffer(GL_FRAMEBUFFER, host.framebuffer);
        glViewport(kBorderX, kBorderY, 1, 1);
        const State before(host.target, host.texture);
        {
            OGLRender render(plugin.context, 1, 1, inputs);
            check(bool(render), name, "the render starts");
            const GLenum target = render.bindInput(0);
            glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
            plugin.draw(target, 1, 1);
            check(render.finish(), name, "the render ends");
        }
        checkRestored(name, before, host.target, host.texture, newCopies);
        const Pixels got = host.read();
        const float value = got[(static_cast<std::size_t>(kBorderY) * (4 + 2 * kBorderX) + kBorderX) * 4];
        const double expected = inputs[0].mipmap ? mean : image[(2 * 4 + 2) * 4]; // (the pixel at the upper right of the center)
        check(std::fabs(value - expected) < 1e-4, name + ": the image at its size of 1, " + std::to_string(value) + " for " + std::to_string(expected));
    }
    GLint width = 0;
    glBindTexture(host.target, host.texture);
    if (host.target == GL_TEXTURE_2D) {
        glGetTexLevelParameteriv(host.target, 1, GL_TEXTURE_WIDTH, &width);
    }
    glBindTexture(host.target, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    check(width == (inPlace ? 2 : 0), name, "the host's texture has mipmaps, unless they are in a copy");
}

// An Alpha image in an RGBA texture whose other channels are not 0 is read as (0,0,0,a); the next render, where it is an RGBA
// image, reads it as it is.
void
testAlpha(const std::string& name,
          const Plugin& plugin,
          GLenum hostTarget)
{
    Pixels image(64);
    Pixels alpha(64, 0.f);
    for (std::size_t i = 0; i < image.size(); ++i) {
        image[i] = (i % 16 == 1) ? std::numeric_limits<float>::infinity() : i / 8.f - 2.f;
        if (i % 4 == 3) {
            alpha[i] = image[i];
        }
    }
    const HostImages host(hostTarget, GL_RGBA32F, GL_RGBA, 4, 4, image);
    std::vector<OGLInput> inputs(1);
    inputs[0].target = hostTarget;
    inputs[0].index = host.texture;
    for (bool isAlpha : {true, false}) {
        const std::string what = name + (isAlpha ? ", as Alpha" : ", then as RGBA");
        const int newCopies = plugin.newCopies( (isAlpha && !plugin.hasSwizzle) || (plugin.core && hostTarget == GL_TEXTURE_RECTANGLE) );
        inputs[0].isAlpha = isAlpha;
        host.bind();
        const State before(hostTarget, host.texture);
        {
            OGLRender render(plugin.context, 4, 4, inputs);
            const GLenum target = render.bindInput(0);
            glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            plugin.draw(target, 4, 4);
            check(render.finish(), what, "the render ends");
        }
        checkRestored(what, before, hostTarget, host.texture, newCopies);
        compare(host.read(), host.expected(isAlpha ? alpha : image), 0., what);
    }
}

// The same RGBA texture is the image of an RGBA input and of an Alpha one, in both orders, and both are bound at once: each
// reads its own.
void
testAlphaShared(const std::string& name,
                const Plugin& plugin,
                GLenum hostTarget)
{
    Pixels image(64);
    Pixels alpha(64, 0.f);
    for (std::size_t i = 0; i < image.size(); ++i) {
        image[i] = i / 8.f - 2.f;
        if (i % 4 == 3) {
            alpha[i] = image[i];
        }
    }
    const HostImages host(hostTarget, GL_RGBA32F, GL_RGBA, 4, 4, image);
    std::vector<OGLInput> inputs(2);
    for (int first : {0, 1}) { // the Alpha input
        for (int i = 0; i < 2; ++i) {
            inputs[i].target = hostTarget;
            inputs[i].index = host.texture;
            inputs[i].isAlpha = (i == first);
        }
        host.bind();
        check(OGLRender(plugin.context, 4, 4, inputs).finish(), name, "the render that makes the copies");
        plugin.newCopies(plugin.core && hostTarget == GL_TEXTURE_RECTANGLE ? 2 : 1);
        for (int drawn : {0, 1}) {
            const std::string what = name + (first ? ", RGBA and Alpha" : ", Alpha and RGBA") + ", input " + std::to_string(drawn);
            host.bind();
            const State before(hostTarget, host.texture);
            {
                OGLRender render(plugin.context, 4, 4, inputs);
                GLenum targets[2];
                for (int i = 0; i < 2; ++i) {
                    glActiveTexture(GL_TEXTURE0 + i);
                    targets[i] = render.bindInput(i);
                    glTexParameteri(targets[i], GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                    plugin.setParameters(targets[i]);
                }
                const GLuint program = plugin.programs[targets[drawn] == GL_TEXTURE_RECTANGLE];
                glUseProgram(program);
                glUniform1i(glGetUniformLocation(program, "image"), drawn);
                plugin.drawAsIs(targets[drawn], 4, 4);
                glUniform1i(glGetUniformLocation(program, "image"), 0);
                check(render.finish(), what, "the render ends");
            }
            checkRestored(what, before, hostTarget, host.texture);
            compare(host.read(), host.expected(drawn == first ? alpha : image), 0., what);
        }
    }
}

// Each of several inputs is its own image, also if one has no image, if two have the same one, and if the targets differ.
void
testInputs(const std::string& name,
           const Plugin& plugin)
{
    const HostImages first( GL_TEXTURE_2D, GL_RGBA32F, GL_RGBA, 4, 4, Pixels(64, 1.f) );
    const HostImages second( GL_TEXTURE_2D, GL_RGBA16F, GL_RGBA, 2, 2, Pixels(16, 2.f) );
    const HostImages third( GL_TEXTURE_RECTANGLE, GL_RGBA32F, GL_RGBA, 3, 3, Pixels(36, 3.f) );
    const HostImages* const images[] = {&first, nullptr, &second, &third, &first};
    const float values[] = {1.f, 0.f, 2.f, 3.f, 1.f};
    std::vector<OGLInput> inputs(5);
    for (std::size_t i = 0; i < 5; ++i) {
        if (images[i]) {
            inputs[i].target = images[i]->target;
            inputs[i].index = images[i]->texture;
        }
    }
    inputs[2].mipmap = true; // without its mipmaps, it would be read as 0
    int newObjects = plugin.newCopies(plugin.core); // the copy of the rectangle texture
    for (std::size_t i = 0; i < 5; ++i) {
        if (!images[i]) {
            continue;
        }
        first.bind();
        const State states[] = {State(first.target, first.texture), State(second.target, second.texture), State(third.target, third.texture)};
        {
            OGLRender render(plugin.context, 4, 4, inputs);
            const GLenum target = render.bindInput(i);
            glTexParameteri(target, GL_TEXTURE_MIN_FILTER, inputs[i].mipmap ? GL_NEAREST_MIPMAP_NEAREST : GL_NEAREST);
            plugin.draw(target, images[i]->width, images[i]->height);
            check(render.finish(), name, "the render ends");
        }
        checkRestored(name, states[0], first.target, first.texture, newObjects);
        checkRestored(name, states[1], second.target, second.texture, newObjects);
        checkRestored(name, states[2], third.target, third.texture, newObjects);
        newObjects = 0;
        compare(first.read(), first.expected( Pixels(64, values[i]) ), 0., name + ' ' + std::to_string(i));
    }
    // without an image, a shader doesn't read what is bound to the unit, but black
    Pixels black(64, 0.f);
    for (std::size_t i = 3; i < black.size(); i += 4) {
        black[i] = 1.f;
    }
    for (GLenum target : {GL_TEXTURE_2D, GL_TEXTURE_RECTANGLE}) {
        if (plugin.core && target == GL_TEXTURE_RECTANGLE) { // (it reads a GL_TEXTURE_2D)
            continue;
        }
        first.bind();
        {
            OGLRender render(plugin.context, 4, 4, inputs);
            plugin.setParameters( render.bindInput(3) );
            plugin.setParameters( render.bindInput(0) );
            check(render.bindInput(1) == 0, name, "no image");
            check(getInteger(GL_TEXTURE_BINDING_2D) == 0 && getInteger(GL_TEXTURE_BINDING_RECTANGLE) == 0, name, "no image: no texture is bound");
            plugin.drawAsIs(target, 4, 4);
            check(render.finish(), name, "the render ends");
        }
        compare(first.read(), first.expected(black), 0., name + ", no image");
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

// The output is transparent black before the first draw, also after another render, and the pixels around it don't change.
void
testOutput(const std::string& name,
           const Plugin& plugin)
{
    const HostImages host( GL_TEXTURE_2D, GL_RGBA32F, GL_RGBA, 4, 4, Pixels(64, 1.f) );
    std::vector<OGLInput> inputs(1);
    inputs[0].target = host.target;
    inputs[0].index = host.texture;
    plugin.newCopies(0);
    for (bool draws : {true, false}) {
        host.bind();
        OGLRender render(plugin.context, 4, 4, inputs);
        if (draws) {
            plugin.draw(render.bindInput(0), 4, 4);
        }
        check(render.finish(), name, "the render ends");
        compare(host.read(), host.expected( Pixels(64, draws ? 1.f : 0.f) ), 0., name);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

// OpenGL 2.1 code can draw from client memory, in a host that has arrays and an element buffer, with its own vertex array or the
// default one bound. Neither changes, nor do the host's own arrays in client memory.
void
testClientArrays(const std::string& name,
                 const Plugin& plugin,
                 const HostImages& host)
{
    static const GLfloat vertices[] = {-1.f, -1.f, 1.f, -1.f, 1.f, 1.f, -1.f, 1.f};
    const GLubyte indices[] = {0, 1, 2, 3};
    GLuint program = 0;
    GLint position = -1;
    {
        const OGLRender render(plugin.context);
        program = makeProgram("#version 120\nattribute vec2 position;\nvoid main() { gl_Position = vec4(position, 0., 1.); }\n",
                              "#version 120\nvoid main() { gl_FragColor = vec4(.25); }\n");
        position = glGetAttribLocation(program, "position");
    }
    for (bool vertexArray : {false, true}) {
        for (int i = 0; i < 4; ++i) { // the fixed-function pipeline and a generic attribute, without and with indices
            const std::string id = name + (vertexArray ? ", the host's vertex array, " : ", the default vertex array, ") + std::to_string(i);
            host.bind();
            plugin.odd->set(false, vertexArray);
            // the default vertex array, which the render uses, also has arrays in client memory
            const GLuint hostArray = static_cast<GLuint>( getInteger(GL_VERTEX_ARRAY_BINDING) );
            const GLuint hostBuffer = static_cast<GLuint>( getInteger(GL_ARRAY_BUFFER_BINDING) );
            glBindVertexArray(0);
            glBindBuffer(GL_ARRAY_BUFFER, 0);
            glColorPointer(4, GL_FLOAT, 16, vertices);
            glVertexAttribPointer(5, 2, GL_FLOAT, GL_FALSE, 8, vertices);
            glEnableVertexAttribArray(5);
            glBindBuffer(GL_ARRAY_BUFFER, hostBuffer);
            const State defaultBefore(GL_TEXTURE_2D, host.texture);
            glBindVertexArray(hostArray);
            const State before(GL_TEXTURE_2D, host.texture);
            const int newCopies = plugin.newCopies(0);
            {
                OGLRender render( plugin.context, 4, 4, std::vector<OGLInput>() );
                check(bool(render), id, "the render starts");
                if (i < 2) {
                    glColor4f(.25f, .25f, .25f, .25f);
                    glVertexPointer(2, GL_FLOAT, 0, vertices);
                    glEnableClientState(GL_VERTEX_ARRAY);
                } else {
                    glUseProgram(program);
                    glVertexAttribPointer(position, 2, GL_FLOAT, GL_FALSE, 0, vertices);
                    glEnableVertexAttribArray(position);
                }
                if (i % 2) {
                    glDrawElements(GL_QUADS, 4, GL_UNSIGNED_BYTE, indices);
                } else {
                    glDrawArrays(GL_QUADS, 0, 4);
                }
                check(glGetError() == GL_NO_ERROR, id, "no OpenGL error");
                if (i == 3) { // the arrays and the element buffer that it leaves, in the vertex array of the render or in another one
                    plugin.odd->set(true, !vertexArray);
                }
                check(render.finish(), id, "the render ends");
            }
            checkRestored(id, before, GL_TEXTURE_2D, host.texture, newCopies);
            glBindVertexArray(0);
            checkRestored(id + ", the arrays of the default vertex array", defaultBefore, GL_TEXTURE_2D, host.texture, newCopies);
            glBindVertexArray(hostArray);
            compare(host.read(), host.expected( Pixels(64, .25f) ), 0., id);
        }
    }
    const OGLRender render(plugin.context);
    glDeleteProgram(program);
}

// A std::bad_alloc, for each allocation of an OGLContext and of a render, leaves everything as it was.
void
testAllocations(const std::string& name,
                const Plugin& plugin)
{
    const HostImages image( GL_TEXTURE_2D, GL_RGBA32F, GL_RGBA, 4, 4, Pixels(64, 1.f) );
    const HostImages rectangle( GL_TEXTURE_RECTANGLE, GL_RGBA32F, GL_RGBA, 4, 4, Pixels(64, 1.f) );
    std::vector<OGLInput> inputs(2);
    inputs[0].target = image.target;
    inputs[0].index = image.texture;
    inputs[1].target = rectangle.target;
    inputs[1].index = rectangle.texture;
    image.bind();
    plugin.newCopies(plugin.core);
    for (bool newContext : {true, false}) {
        int failed = 0;
        for (int n = -1;; ++n) { // the first one doesn't fail, and makes the objects that are kept
            const State before(GL_TEXTURE_2D, image.texture);
            bool thrown = false;
            bool ended = false;
#ifdef __APPLE__
            const CGLContextObj current = CGLGetCurrentContext();
#endif
            gAllocations = n;
            try {
                std::unique_ptr<OGLContext> context;
                if (newContext) {
                    std::string error;
                    context = OGLContext::create(plugin.core ? OGLContext::eKindCore : OGLContext::eKindLegacy, 2, 1, error);
                }
                OGLRender render(newContext ? *context : plugin.context, 4, 4, inputs);
                render.bindInput(0);
                ended = render.finish();
            } catch (const std::bad_alloc&) {
                thrown = true;
            }
            gAllocations = -1;
            if (!thrown) {
                check(ended, name, "the render ends");
                clearErrors();
                if (n < 0) {
                    continue;
                }
                break;
            }
            ++failed;
#ifdef __APPLE__
            check(CGLGetCurrentContext() == current, name, "the host's context is current");
#endif
            checkRestored(name + ' ' + std::to_string(n), before, GL_TEXTURE_2D, image.texture);
        }
        check( failed >= (newContext ? 5 : 3), name + ": the allocations that fail, " + std::to_string(failed) );
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

// A texture and a framebuffer of the plug-in, without an image of the host.
void
testMemory(const std::string& name,
           const Plugin& plugin)
{
    const Pixels image = makeImage(gCases[0]);
    Pixels got( image.size() );
    OGLRender render(plugin.context);
    check(bool(render), name, "the render starts");
    GLuint textures[2] = {0, 0};
    GLuint framebuffer = 0;
    glGenTextures(2, textures);
    for (GLuint texture : textures) { // the input is the last one
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA32F, 7, 5, 0, GL_RGBA, GL_FLOAT, image.data() );
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    }
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[0], 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    render.setOutput(framebuffer, 7, 5);
    glReadPixels( 0, 0, 7, 5, GL_RGBA, GL_FLOAT, got.data() );
    compare(got, Pixels(image.size(), 0.f), 0., name + ", before the first draw");
    glBindFramebuffer(GL_FRAMEBUFFER, 0); // another pass
    glViewport(1, 1, 2, 2);
    render.bindOutput();
    plugin.draw(GL_TEXTURE_2D, 7, 5);
    glReadPixels( 0, 0, 7, 5, GL_RGBA, GL_FLOAT, got.data() );
    compare(got, image, 0., name);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(2, textures);
    check(render.finish(), name, "the render ends");
}

int gWaits = 0; // the calls that wait for the GPU, while a WaitCounter lives

// Counts the calls of OGLRender, and of the plug-in, to the OpenGL functions that wait for the GPU: glad.h calls these instead.
class WaitCounter
{
public:
    WaitCounter()
    {
        gWaits = 0;
        glad_glFinish = [] { ++gWaits; };
        glad_glReadPixels = [](GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*) { ++gWaits; };
        glad_glGetTexImage = [](GLenum, GLint, GLenum, GLenum, void*) { ++gWaits; };
        glad_glClientWaitSync = [](GLsync, GLbitfield, GLuint64) -> GLenum {
                                    ++gWaits;

                                    return GL_ALREADY_SIGNALED;
                                };
    }

    ~WaitCounter()
    {
        glad_glFinish = _finish;
        glad_glReadPixels = _readPixels;
        glad_glGetTexImage = _getTexImage;
        glad_glClientWaitSync = _clientWaitSync;
    }

    WaitCounter(const WaitCounter&) = delete;
    WaitCounter& operator=(const WaitCounter&) = delete;

private:
    const PFNGLFINISHPROC _finish = glad_glFinish;
    const PFNGLREADPIXELSPROC _readPixels = glad_glReadPixels;
    const PFNGLGETTEXIMAGEPROC _getTexImage = glad_glGetTexImage;
    const PFNGLCLIENTWAITSYNCPROC _clientWaitSync = glad_glClientWaitSync;
};

// a node, and the host's context that it renders in
struct ChainNode
{
    const HostContext& host;
    const Plugin& plugin;
};

// The output of the last of count nodes, which are those of nodes in turn. The host has two textures: each node reads the one
// that the node before has just drawn, and draws in the other one, whose reader has returned but may not have run. With
// throughMemory, each output goes through memory instead, to a new texture. The render windows get smaller, so that each node
// reads pixels that the host has cleared.
Pixels
renderChain(const std::string& name,
            const std::vector<ChainNode>& nodes,
            int count,
            GLenum target,
            GLint internalFormat,
            bool throughMemory)
{
    const int width = 613;
    const int height = 407;
    Pixels pixels(static_cast<std::size_t>(width) * height * 4);
    for (std::size_t i = 0; i < pixels.size(); ++i) {
        pixels[i] = (i * 7 % 61) / 64.f; // (exact in half float, after all the nodes too)
    }
    const auto makeTexture = [&](const float* data) {
                                 GLuint texture = 0;
                                 glGenTextures(1, &texture);
                                 glBindTexture(target, texture);
                                 glTexImage2D(target, 0, internalFormat, width, height, 0, GL_RGBA, GL_FLOAT, data);
                                 glBindTexture(target, 0);

                                 return texture;
                             };
    const PFNGLFINISHPROC finish = glad_glFinish;
    const HostContext* current = &nodes[0].host;
    current->setCurrent(true);
    GLuint textures[2] = { makeTexture( pixels.data() ), makeTexture(nullptr) };
    std::unique_ptr<WaitCounter> waits(throughMemory ? nullptr : new WaitCounter);
    for (int i = 0; i < count; ++i) {
        const ChainNode& node = nodes[static_cast<std::size_t>(i) % nodes.size()];
        if (&node.host != current) { // the GPU waits, where OpenGL can
            const GLsync fence = glad_glFenceSync ? glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0) : nullptr;
            if (fence) {
                glFlush();
            } else {
                finish();
            }
            current = &node.host;
            current->setCurrent(true);
            if (fence) {
                glWaitSync(fence, 0, GL_TIMEOUT_IGNORED);
                glDeleteSync(fence);
            }
        }
        GLuint framebuffer = 0;
        glGenFramebuffers(1, &framebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, target, textures[1], 0);
        glClearColor(0.f, 0.f, 0.f, 0.f);
        glClear(GL_COLOR_BUFFER_BIT);
        const int x = 2 * i;
        const int y = i;
        const int w = width - 5 * i;
        const int h = height - 3 * i;
        glViewport(x, y, w, h);
        OGLInput input;
        input.target = target;
        input.index = textures[0];
        check(node.plugin.renderNode(input, x, y, w, h), name, "a node renders");
        if (throughMemory || i == count - 1) {
            if (waits) {
                check(gWaits == 0, name + ": the renders wait for the GPU, or read it, " + std::to_string(gWaits) + " times");
                waits.reset();
            }
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            setClamp(GL_CLAMP_READ_COLOR, GL_FALSE);
            glReadPixels( 0, 0, width, height, GL_RGBA, GL_FLOAT, pixels.data() );
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteFramebuffers(1, &framebuffer);
        if (throughMemory) {
            glDeleteTextures(2, textures);
            textures[0] = makeTexture( pixels.data() );
            textures[1] = makeTexture(nullptr);
        } else {
            std::swap(textures[0], textures[1]);
        }
    }
    glDeleteTextures(2, textures);
    check(glGetError() == GL_NO_ERROR, name, "no OpenGL error in the chain");
    nodes[0].host.setCurrent(true);

    return pixels;
}

void
testChain(const std::string& name,
          const std::vector<ChainNode>& nodes)
{
    const int count = 5;
    const struct
    {
        const char* name;
        GLenum target;
        GLint format;
    } images[] = {{", half float", GL_TEXTURE_2D, GL_RGBA16F}, {", float", GL_TEXTURE_2D, GL_RGBA32F}, {", float, rectangle", GL_TEXTURE_RECTANGLE, GL_RGBA32F}};
    for (const auto& image : images) {
        const Pixels expected = renderChain(name + image.name, nodes, count, image.target, image.format, true);
        // all the nodes have drawn: x = 32 x + 31, and the pixels at the corner are outside the last render window
        const std::size_t center = (static_cast<std::size_t>(200) * 613 + 300) * 4;
        check(expected[center] == (center * 7 % 61) / 64.f * 32.f + 31.f && expected[0] == 0.f, name + image.name, "the nodes, one at a time");
        compare(renderChain(name + image.name, nodes, count, image.target, image.format, false), expected, 0., name + image.name);
    }
}

// The nodes of a chain are in turn in two contexts of a share group, each with its own plug-in objects. This checks the
// result, not that the host's fence is needed: a driver may order the contexts without it, as Apple's does, but the
// specification doesn't promise it (OpenGL 3.3, Section D.3).
void
testSharedChain(ProfileEnum profile)
{
    const HostContext first(profile);
    if (!first || glVersion() < 21) {
        return;
    }
    const HostContext second(profile, &first);
    if (!second) {
        std::printf("context: no share group: %s\n", profileName(profile));
        check(!isRequired(profile), std::string("no share group of contexts: ") + profileName(profile));

        return;
    }
    for (OGLContext::KindEnum kind : {OGLContext::eKindLegacy, OGLContext::eKindCore}) {
        const bool core = (kind == OGLContext::eKindCore);
        std::unique_ptr<OGLContext> contexts[2];
        std::unique_ptr<Plugin> plugins[2];
        for (int i = 0; i < 2; ++i) {
            (i ? second : first).setCurrent(true);
            std::string error;
            contexts[i] = OGLContext::create(kind, 2, 1, error);
            if (contexts[i]) {
#ifdef __APPLE__
                plugins[i].reset( new Plugin(*contexts[i], kind, core || profile == eProfileCore) );
#else
                plugins[i].reset( new Plugin(*contexts[i], kind, profile == eProfileCore) );
#endif
            }
        }
        if (plugins[0] && plugins[1]) {
            testChain( std::string(profileName(profile)) + " hosts, " + (core ? "core" : "2.1") + " code, a chain in two contexts",
                       { ChainNode{first, *plugins[0]}, ChainNode{second, *plugins[1]} } );
        }
    }
    second.setCurrent(false);
}

// The values go as they are to an output that the host would convert to sRGB.
void
testSrgb(const std::string& name,
         const Plugin& plugin)
{
    GLuint texture = 0;
    GLuint framebuffer = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    glViewport(0, 0, 4, 4);
    glEnable(GL_FRAMEBUFFER_SRGB);
    {
        plugin.newCopies(0);
        OGLRender render( plugin.context, 4, 4, std::vector<OGLInput>() );
        glClearColor(.25f, .25f, .25f, .25f);
        glClear(GL_COLOR_BUFFER_BIT);
        check(render.finish(), name, "the render ends");
    }
    check(glIsEnabled(GL_FRAMEBUFFER_SRGB), name, "the host's conversion is enabled again");
    glDisable(GL_FRAMEBUFFER_SRGB);
    GLubyte pixel[4] = {};
    glReadPixels(1, 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    check(std::abs(pixel[0] - 64) <= 1, name + ": 64, not " + std::to_string(pixel[0]));
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &texture);
    clearErrors();
}

// Renders that can't start leave everything as it was.
void
testFailures(const std::string& name,
             const Plugin& plugin,
             bool coreContext)
{
    const HostImages host( GL_TEXTURE_2D, GL_RGBA32F, GL_RGBA, 4, 4, Pixels(64, 1.f) );
    GLuint empty = 0;
    glGenTextures(1, &empty);
    glBindTexture(GL_TEXTURE_2D, empty);
    glBindTexture(GL_TEXTURE_2D, 0);
    host.bind();
    std::vector<OGLInput> inputs(1);
    inputs[0].target = GL_TEXTURE_2D;
    const auto fails = [&](const char* what, GLuint texture, const char* reason) {
                           inputs[0].index = texture;
                           const State before(GL_TEXTURE_2D, host.texture);
                           {
                               OGLRender render(plugin.context, 4, 4, inputs);
                               check(!render && !render.finish(), name, what);
                               check(render.error().find(reason) != std::string::npos, name + ", " + what + ": " + render.error());
                               render.bindOutput();
                               check(render.bindInput(0) == 0, name, "no input after a failure");
                               checkRestored(name + ", " + what, before, GL_TEXTURE_2D, host.texture);
                           }
                       };
    fails("a texture without an image", empty, "input 0 (0x0) is empty");
    // the output can't be drawn, or copied there: one of the two says so
    GLuint framebuffer = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glViewport(0, 0, 4, 4);
    {
        const State before(GL_TEXTURE_2D, host.texture);
        inputs[0].index = host.texture;
        const int newCopies = plugin.newCopies(0);
        {
            OGLRender render(plugin.context, 4, 4, inputs);
            check(!render || !render.finish(), name, "a framebuffer that is not complete");
            check(render.error().find("host's framebuffer") != std::string::npos, name + ", a framebuffer that is not complete: " + render.error());
        }
        checkRestored(name + ", a framebuffer that is not complete", before, GL_TEXTURE_2D, host.texture, newCopies);
    }
    glDeleteFramebuffers(1, &framebuffer);
    host.bind();
    if (!coreContext) {
        const GLint levels = getInteger(GL_MAX_ATTRIB_STACK_DEPTH) - getInteger(GL_ATTRIB_STACK_DEPTH);
        for (GLint i = 0; i < levels; ++i) {
            glPushAttrib(GL_ALL_ATTRIB_BITS);
        }
        glViewport(1, 2, 3, 4);
        fails("a full attribute stack", host.texture, "stack");
        for (GLint i = 0; i < levels; ++i) {
            glPopAttrib();
        }
        const GLint clientLevels = getInteger(GL_MAX_CLIENT_ATTRIB_STACK_DEPTH) - getInteger(GL_CLIENT_ATTRIB_STACK_DEPTH);
        for (GLint i = 0; i < clientLevels; ++i) {
            glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);
        }
        GLuint array = 0;
        glGenVertexArrays(1, &array);
        glBindVertexArray(array);
        fails("a full client attribute stack", host.texture, "stack");
        for (GLint i = 0; i < clientLevels; ++i) {
            glPopClientAttrib();
        }
        glDeleteVertexArrays(1, &array);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

#ifdef __APPLE__
// What only the core-profile context that the helper makes has.
void
testOwnContext(const Plugin& plugin)
{
    // its textures and framebuffers: none is made in each render (the first one makes the copy of the input)
    const HostImages host( GL_TEXTURE_2D, GL_RGBA32F, GL_RGBA, 4, 4, Pixels(64, 1.f) );
    std::vector<OGLInput> inputs(1);
    inputs[0].target = GL_TEXTURE_2D;
    inputs[0].index = host.texture;
    int objects[2] = {};
    host.bind();
    for (int i = 0; i < 4; ++i) {
        OGLRender render(plugin.context, 4, 4, inputs);
        int& count = objects[i / 2];
        count = 0;
        for (GLuint name = 1; name < 100; ++name) {
            count += glIsTexture(name) + glIsFramebuffer(name);
        }
        check(render.finish(), "a render in the core-profile context");
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    check(objects[0] > 0 && objects[0] == objects[1], "the core-profile context keeps its number of objects");

    // the texture of an input is freed when a render doesn't use it, but not by a render in memory
    const auto textures = [] {
                              int n = 0;
                              for (GLuint name = 1; name < 100; ++name) {
                                  n += glIsTexture(name);
                              }

                              return n;
                          };
    int kept[3] = {};
    host.bind();
    for (int i = 0; i < 3; ++i) {
        const bool used = (i == 0);
        if (i == 1) {
            const OGLRender memory(plugin.context);
            kept[1] = textures() + 1; // (that of the output is not there)
            continue;
        }
        OGLRender render( plugin.context, 4, 4, used ? inputs : std::vector<OGLInput>(1) );
        kept[i] = textures();
        check(render.finish(), "a render in the core-profile context");
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    check(kept[1] == kept[0] && kept[2] == kept[0] - 1, "the texture of an input that is not used any more is freed");

    {
        host.bind();
        const int limit = getInteger(GL_MAX_RECTANGLE_TEXTURE_SIZE);
        const OGLRender render( plugin.context, limit + 1, 1, std::vector<OGLInput>() );
        check( !render && render.error().find("the output (" + std::to_string(limit + 1) + "x1) is larger than") != std::string::npos,
               "an output that is too large: " + render.error() );
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }

    const CGLContextObj current = CGLGetCurrentContext();
    gFailSwitch = true;
    {
        const OGLRender render(plugin.context);
        check(!render && !render.error().empty() && CGLGetCurrentContext() == current, "a failed switch fails the render, and the host's context stays current");
    }
    gFailSwitch = false;

    std::atomic<bool> entered(false);
    std::thread second;
    {
        const OGLRender render(plugin.context);
        check(CGLGetCurrentContext() != current, "the render has its own context");
        second = std::thread([&] {
            const OGLRender render2(plugin.context);
            entered = bool(render2);
        });
        std::this_thread::sleep_for( std::chrono::milliseconds(100) );
        check(!entered, "a second thread waits for the context");
    }
    second.join();
    check(entered, "then it has the context");
}

// Renders in a row with one OGLContext, whose shared images each render writes again, with nothing waited for: the next
// render writes an image that the GPU may still have to read for this one. Each render has another image and draws slowly in
// its own texture, where the host has drawn slowly too, so that both contexts are late. All are compared at the end.
// Apple doesn't document the order of a read and a later write in two contexts: this test tells if the system keeps it.
void
testOverlap(const Plugin& plugin)
{
    const int count = 16;
    const int size = 256;
    const std::string loop = "; float v = number; for (int i = 0; i < steps; ++i) { v = fract(sin(v * 1.3 + gl_FragCoord.x) * 1.7); } ";
    const GLuint hostProgram = makeProgram("#version 120\nvoid main() { gl_Position = gl_Vertex; }\n",
                                           "#version 120\nuniform int steps;\nuniform float number;\nvoid main() { float unused" + loop + "gl_FragColor = vec4(v); }\n");
    GLuint program = 0;
    {
        const OGLRender render(plugin.context);
        program = makeProgram("#version 330\nvoid main() { gl_Position = vec4(vec2(gl_VertexID % 2, gl_VertexID / 2) * 4. - 1., 0., 1.); }\n",
                              "#version 330\nuniform sampler2D image;\nuniform int steps;\nuniform float number;\nout vec4 color;\n"
                              "void main() { vec4 c = texelFetch(image, ivec2(gl_FragCoord.xy), 0)" + loop + "color = vec4(c.rgb, v < 2. ? number : -1.); }\n");
    }
    const std::string renderer = reinterpret_cast<const char*>( glGetString(GL_RENDERER) );
    const int steps = (renderer.find("Software") != std::string::npos) ? 10 : 20000; // (6 ms on the GPU of an M5 Pro)
    const auto start = [&](GLuint slowProgram, int number) {
                           glUseProgram(slowProgram);
                           glUniform1i(glGetUniformLocation(slowProgram, "steps"), steps);
                           glUniform1f( glGetUniformLocation(slowProgram, "number"), static_cast<GLfloat>(number) );
                       };
    std::vector<Pixels> images;
    std::vector<std::unique_ptr<HostImages> > hosts;
    for (int i = 0; i < count; ++i) {
        images.emplace_back(static_cast<std::size_t>(size) * size * 4);
        for (std::size_t j = 0; j < images.back().size(); ++j) {
            images.back()[j] = (j % 4 == 3) ? i : i + (j % 251) / 256.f;
        }
        hosts.emplace_back( new HostImages(GL_TEXTURE_2D, GL_RGBA32F, GL_RGBA, size, size, images.back()) );
    }
    glFinish();
    {
        const WaitCounter waits;
        for (int i = 0; i < count; ++i) {
            hosts[i]->bind();
            start(hostProgram, i);
            glRectf(-1.f, -1.f, 1.f, 1.f);
            glUseProgram(0);
            std::vector<OGLInput> inputs(1);
            inputs[0].target = GL_TEXTURE_2D;
            inputs[0].index = hosts[i]->texture;
            OGLRender render(plugin.context, size, size, inputs);
            render.bindInput(0);
            start(program, i);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            check(render.finish(), "overlapping renders: a render");
        }
        check(gWaits == 0, "overlapping renders: no wait");
    }
    for (int i = 0; i < count; ++i) {
        compare( hosts[i]->read(), hosts[i]->expected(images[i]), 0., "overlapping renders: render " + std::to_string(i) );
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteProgram(hostProgram);
    const OGLRender render(plugin.context);
    glDeleteProgram(program);
}
#endif

// All the renders in one context of a host. False if it has none, or one older than OpenGL 2.1 (that of Windows without a
// driver is 1.1), where only the failures are tested.
bool
testHost(ProfileEnum profile)
{
    const HostContext hostContext(profile);
    if (!hostContext) {
        std::printf("context: none: %s\n", profileName(profile));

        return false;
    }
    check(OFX::ofxsLoadOpenGLForContext(), "the functions are loaded");
    const int version = glVersion();
    const bool coreContext = (profile == eProfileCore);
    const std::string hostName = std::string(profileName(profile)) + " host (" + std::to_string(version / 10) + '.' + std::to_string(version % 10) + ")";
    std::printf( "context: %s: %s, %s\n", hostName.c_str(), reinterpret_cast<const char*>( glGetString(GL_VERSION) ),
                 reinterpret_cast<const char*>( glGetString(GL_RENDERER) ) );
    if (version < 21) {
        for (OGLContext::KindEnum kind : {OGLContext::eKindLegacy, OGLContext::eKindCore}) {
            std::string error;
            check(!OGLContext::create(kind, 2, 1, error) && error.find("has OpenGL " + std::to_string(version / 10) + '.') != std::string::npos,
                  hostName + ": " + error);
            check(glGetError() == GL_NO_ERROR, hostName, "no error is pending");
        }

        return false;
    }
#ifdef __APPLE__
    const bool rendersCore = true;
#else
    const bool rendersCore = version >= 33;
#endif

    struct Run
    {
        const Case* c;
        Plugin* plugin;
        Pixels image;
        HostImages host;
    };
    std::vector<Run> runs[2]; // for a usual and for an odd state of the host
    std::vector<std::unique_ptr<OGLContext> > contexts;
    std::vector<std::unique_ptr<Plugin> > plugins;
    const OddState odd(coreContext);
    const HostImages any( GL_TEXTURE_2D, GL_RGBA32F, GL_RGBA, 4, 4, Pixels(64, 1.f) );
    for (OGLContext::KindEnum kind : {OGLContext::eKindLegacy, OGLContext::eKindCore}) {
        const bool core = (kind == OGLContext::eKindCore);
        const std::string name = hostName + (core ? ", core code" : ", 2.1 code");
        std::string error;
        const State before(GL_TEXTURE_2D, any.texture);
        std::unique_ptr<OGLContext> context = OGLContext::create(kind, 2, 1, error);
        checkRestored(name + ", create()", before, GL_TEXTURE_2D, any.texture);
        const bool expected = core ? rendersCore : !coreContext;
        check( bool(context) == expected && error.empty() == expected, name + ": create() " + error );
        check(!OGLContext::create(kind, 9, 9, error) && error.find("9.9") != std::string::npos &&
              error.find( std::to_string(version / 10) + '.' + std::to_string(version % 10) ) != std::string::npos,
              name + ": no OpenGL 9.9: " + error);
        checkRestored(name + ", a create() that fails", before, GL_TEXTURE_2D, any.texture);
        if (!context) {
            continue;
        }
        check(context->version() >= (core ? 33 : 21), name, "the version");
        check(!context->extensions().empty() && context->extensions().back() == ' ', name, "the extensions");
#ifdef __APPLE__
        const bool coreRenders = core || coreContext;
#else
        const bool coreRenders = coreContext;
#endif
        plugins.emplace_back( new Plugin(*context, kind, coreRenders) );
        contexts.push_back( std::move(context) );
        Plugin& plugin = *plugins.back();
        testMipmap(name + ", mipmaps", plugin, GL_TEXTURE_2D);
        if (core) { // (a rectangle texture has no mipmaps, but its copy has)
            testMipmap(name + ", mipmaps, rectangle", plugin, GL_TEXTURE_RECTANGLE);
        }
        testInputs(name + ", inputs", plugin);
        testAlpha(name + ", RGBA texture", plugin, GL_TEXTURE_2D);
        testAlpha(name + ", RGBA rectangle texture", plugin, GL_TEXTURE_RECTANGLE);
        testAlphaShared(name + ", one texture", plugin, GL_TEXTURE_2D);
        testAlphaShared(name + ", one rectangle texture", plugin, GL_TEXTURE_RECTANGLE);
        testMemory(name + ", in memory", plugin);
        testOutput(name + ", output", plugin);
        testAllocations(name + ", bad_alloc", plugin);
        testFailures(name, plugin, coreContext);
        testSrgb(name + ", sRGB output", plugin);
        for (const Case& c : gCases) {
            if (coreContext && (c.format == GL_ALPHA || c.format == GL_LUMINANCE || c.format == GL_INTENSITY)) {
                continue;
            }
            for (auto& run : runs) {
                const Pixels image = makeImage(c);
                run.push_back( Run{&c, &plugin, image, HostImages(c.target, c.internalFormat, c.format, c.width, c.height, image)} );
                check(run.back().host.made, name, "the host's texture");
            }
        }
#ifdef __APPLE__
        if (core && !coreContext) {
            testOwnContext(plugin);
            testOverlap(plugin);
        }
#endif
    }
    for (const auto& plugin : plugins) {
        testChain( hostName + (plugin->core ? ", core code" : ", 2.1 code") + ", a chain", { ChainNode{hostContext, *plugin} } );
    }
    if (plugins.size() == 2) {
        testChain( hostName + ", a chain of 2.1 and core code", { ChainNode{hostContext, *plugins[0]}, ChainNode{hostContext, *plugins[1]} } );
    }
    for (int i = 0; i < 2; ++i) {
        for (std::size_t k = 0; k < runs[i].size(); ++k) {
            const Run& run = runs[i][k];
            const std::string name = hostName + (run.plugin->core ? ", core code, " : ", 2.1 code, ") + run.c->name + (i ? ", odd state" : "");
            if (i) {
                odd.set(false, k % 2 != 0);
            }
            if (k == 0) {
                testRender(name + ", abandoned", run.host, run.image, *run.c, *run.plugin, true, false);
            }
            testRender(name, run.host, run.image, *run.c, *run.plugin, i == 0, true);
            if (i && run.c == gCases) {
                odd.set(false, true);
                testMemory(name + ", in memory", *run.plugin);
            }
        }
    }

    for (const auto& plugin : plugins) { // (last: the host's state stays odd)
        if (!plugin->core) {
            testClientArrays(hostName + ", 2.1 code, client memory", *plugin, any);
        }
    }

    // another context than the one of create(), or none; and the destruction in none
    plugins.clear();
    for (const auto& context : contexts) {
        check(context->isCurrent(), hostName, "isCurrent() in the host's context");
    }
    hostContext.setCurrent(false);
    for (const auto& context : contexts) {
#ifdef __APPLE__
        const bool own = !coreContext && context != contexts.front();
#else
        const bool own = false;
#endif
        check(!context->isCurrent(), hostName, "isCurrent() without a context");
        const HostContext other(profile);
        check(context->isCurrent() == own, hostName, "isCurrent() in another context");
        const HostImages output( GL_TEXTURE_2D, GL_RGBA32F, GL_RGBA, 4, 4, Pixels(64, 1.f) );
        output.bind();
        OGLRender render( *context, 4, 4, std::vector<OGLInput>() );
        check(bool(render) == own, hostName, "a render in another context");
        check(own || render.error().find("another OpenGL context") != std::string::npos, hostName + ": " + render.error());
    }
    for (const auto& context : contexts) {
        OGLRender render( *context, 1, 1, std::vector<OGLInput>(1) );
#ifdef __APPLE__
        if (coreContext || context == contexts.front()) // (the other one has its own context, but there is no output)
#endif
        {
            check(!render && render.error().find("no OpenGL context") != std::string::npos, hostName, "no render without a context");
        }
        std::string error;
        const std::unique_ptr<OGLContext> none = OGLContext::create(OGLContext::eKindLegacy, 2, 1, error);
        check(!none && error.find("no OpenGL context") != std::string::npos, hostName + ": without a context, " + error);
    }
    contexts.clear();

    return true;
}

// A host that never calls glClampColor() reads a float output as it is after a render, without binding its framebuffer again;
// also after a render to an 8-bit one. (HostImages::read() would hide a clamped read.)
void
testHostRead(ProfileEnum profile)
{
    for (OGLContext::KindEnum kind : {OGLContext::eKindLegacy, OGLContext::eKindCore}) {
        const HostContext host(profile);
        if (!host) {
            return;
        }
        std::string error;
        const std::unique_ptr<OGLContext> context = OGLContext::create(kind, 2, 1, error);
        if (!context) {
            continue;
        }
        const std::string name = std::string("the host's read, ") + profileName(profile) + " host, " + (kind == OGLContext::eKindCore ? "core" : "2.1") + " code, ";
        GLuint textures[3] = {};
        GLuint framebuffers[3] = {};
        glGenTextures(3, textures);
        glGenFramebuffers(3, framebuffers);
        const auto checkRead = [&](const std::string& what, bool isFloat) {
                                   GLfloat got[4] = {};
                                   glReadPixels(1, 1, 1, 1, GL_RGBA, GL_FLOAT, got);
                                   check(got[0] == (isFloat ? 2.f : 1.f) && got[1] == (isFloat ? -2.f : 0.f), name + what + ": " +
                                         std::to_string(got[0]) + ' ' + std::to_string(got[1]));
                               };
        for (int i = 0; i < 3; ++i) {
            const bool isFloat = (i != 1);
            glBindTexture(GL_TEXTURE_2D, textures[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, isFloat ? GL_RGBA32F : GL_RGBA8, 4, 4, 0, GL_RGBA, GL_FLOAT, nullptr);
            glBindTexture(GL_TEXTURE_2D, 0);
            glBindFramebuffer(GL_FRAMEBUFFER, framebuffers[i]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[i], 0);
            glViewport(0, 0, 4, 4);
            const GLint clamp = getInteger(GL_CLAMP_READ_COLOR);
            clearErrors();
            {
                OGLRender render( *context, 4, 4, std::vector<OGLInput>() );
                glClearColor(2.f, -2.f, 0.f, 1.f);
                glClear(GL_COLOR_BUFFER_BIT);
                check(render.finish(), name, "the render ends");
            }
            check(getInteger(GL_CLAMP_READ_COLOR) == clamp, name, "the host's clamp is restored");
            clearErrors();
            checkRead("image " + std::to_string(i), isFloat);
        }
        for (int i : {1, 0}) {
            glBindFramebuffer(GL_FRAMEBUFFER, framebuffers[i]);
            checkRead("image " + std::to_string(i) + " again", i != 1);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteFramebuffers(3, framebuffers);
        glDeleteTextures(3, textures);
    }
}

// An OGLContext destroyed in another context than the host's leaves that one alone, and keeps its objects in the host's. In
// the host's, it deletes them.
void
testDestruction(ProfileEnum profile)
{
    const HostContext host(profile);
    if (!host || glVersion() < 33) {
        return;
    }
    const auto count = [] {
                           int n = 0;
                           for (GLuint name = 1; name < 100; ++name) {
                               n += glIsVertexArray(name) + glIsTexture(name);
                           }

                           return n;
                       };
    const HostImages output( GL_TEXTURE_2D, GL_RGBA32F, GL_RGBA, 4, 4, Pixels(64, 1.f) );
    output.bind();
    const auto make = [] {
                          std::string error;
                          std::unique_ptr<OGLContext> context = OGLContext::create(OGLContext::eKindCore, 3, 3, error);
                          GLuint texture = 0;
                          glGenTextures(1, &texture);
                          glBindTexture(GL_TEXTURE_RECTANGLE, texture);
                          glTexImage2D(GL_TEXTURE_RECTANGLE, 0, GL_RGBA8, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                          glBindTexture(GL_TEXTURE_RECTANGLE, 0);
                          std::vector<OGLInput> inputs(1);
                          inputs[0].target = GL_TEXTURE_RECTANGLE;
                          inputs[0].index = texture;
                          check(bool( OGLRender(*context, 4, 4, inputs) ), "destruction: a render");
                          glDeleteTextures(1, &texture);

                          return context;
                      };
    const int before = count();
    std::unique_ptr<OGLContext> context = make();
    check(count() == before + 1, "destruction: a copy is kept");
    context.reset();
    check(count() == before, "destruction: it is deleted in the host's context");
    context = make();
    host.setCurrent(false);
    {
        const HostContext other(profile);
        GLuint names[8];
        glGenVertexArrays(8, names);
        for (GLuint name : names) {
            glBindVertexArray(name);
        }
        const int otherBefore = count();
        context.reset();
        check(otherBefore >= 8 && count() == otherBefore && glGetError() == GL_NO_ERROR, "destruction: another context is left alone");
    }
    host.setCurrent(true);
    check(count() == before + 1, "destruction: in another context, the host's objects stay");
    context = make();
    host.setCurrent(false);
    context.reset();
    host.setCurrent(true);
    check(count() == before + 2, "destruction: in no context, the host's objects stay");
}

// Calls load in the current context. On macOS, where it is a second load, another thread makes vertex arrays meanwhile, in a
// context of the given profile: glad's pointers never have a value that fails there.
bool
loadDuringCalls(bool (*load)(),
                ProfileEnum profile,
                const std::string& name)
{
#ifdef __APPLE__
    std::atomic<bool> loaded(false);
    std::atomic<bool> started(false);
    int errors = 0;
    std::thread thread([&] {
                           const HostContext context(profile);
                           clearErrors();
                           do {
                               GLuint array = 0;
                               glGenVertexArrays(1, &array);
                               glBindVertexArray(array);
                               const bool bound = array != 0 && glIsVertexArray(array) && getInteger(GL_VERTEX_ARRAY_BINDING) == static_cast<GLint>(array);
                               glDeleteVertexArrays(1, &array);
                               errors += (!bound || glGetError() != GL_NO_ERROR);
                               started = true;
                           } while (!loaded);
                       });
    while (!started) {
        std::this_thread::yield();
    }
    const bool result = load();
    loaded = true;
    thread.join();
    check(errors == 0, name, "no error in another thread during the load");

    return result;
#else
    static_cast<void>(profile);
    static_cast<void>(name);

    return load();
#endif
}

// A function that the first context of the process doesn't have is null, and is loaded for a later context that has it. A
// later context of a lower version loses nothing, and its own functions work too.
void
testLoader(bool coreFirst)
{
    // makes and deletes a vertex array, whose functions depend on the context on macOS, and a framebuffer
    const auto works = [](const std::string& name) {
                           GLuint array = 0;
                           GLuint framebuffer = 0;
                           clearErrors();
                           glGenVertexArrays(1, &array);
                           glBindVertexArray(array);
                           check(glIsVertexArray(array) && getInteger(GL_VERTEX_ARRAY_BINDING) == static_cast<GLint>(array), name, "a vertex array");
                           glBindVertexArray(0);
                           glDeleteVertexArrays(1, &array);
                           glGenFramebuffers(1, &framebuffer);
                           glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
                           check(glIsFramebuffer(framebuffer), name, "a framebuffer");
                           glBindFramebuffer(GL_FRAMEBUFFER, 0);
                           glDeleteFramebuffers(1, &framebuffer);
                           const int version = glVersion();
                           if (version >= 30) {
                               check(glGetStringi(GL_EXTENSIONS, 0) != nullptr, name, "glGetStringi()");
                           }
                           if (version >= 33) {
                               GLuint sampler = 0;
                               glGenSamplers(1, &sampler);
                               glBindSampler(0, sampler);
                               check(getInteger(GL_SAMPLER_BINDING) == static_cast<GLint>(sampler), name, "glBindSampler()");
                               glDeleteSamplers(1, &sampler);
                           }
                           check(OFX::getOpenGLSupportFramebuffer() && OFX::getOpenGLSupportVertexArray() && OFX::getOpenGLSupportsTextureFloat(),
                                 name, "the getters");
                           check(glGetError() == GL_NO_ERROR, name, "no OpenGL error");
                       };
    if (coreFirst) {
        const HostContext context(eProfileCore);
        if (!context) {
            return;
        }
        check(OFX::ofxsLoadOpenGLOnce(), "loader: the first context, a core profile");
        works("loader: the first context, a core profile");
        check(glad_glUniform1ui && glad_glVertexAttribIPointer, "loader: the functions of OpenGL 3.0");
    }
    const auto extensions = [] {
                                return GLAD_GL_ARB_framebuffer_object + 2 * GLAD_GL_EXT_framebuffer_object + 4 * GLAD_GL_ARB_texture_float +
                                       8 * GLAD_GL_ARB_texture_rg + 16 * GLAD_GL_ARB_vertex_buffer_object + 32 * GLAD_GL_APPLE_vertex_array_object;
                            };
    int oldVersion = 0;
    int oldExtensions = 0;
    {
        const HostContext context(eProfileOld);
        if (!context) {
            return;
        }
        const std::string name = "loader: the default context";
        check(coreFirst ? loadDuringCalls(OFX::ofxsLoadOpenGLOnce, eProfileCore, name) : OFX::ofxsLoadOpenGLOnce(), name);
        oldVersion = glVersion();
        std::printf("loader: the default context: OpenGL %d.%d\n", oldVersion / 10, oldVersion % 10);
        if (oldVersion < 21) {
            return;
        }
        works("loader: the default context");
        oldExtensions = extensions();
        check(glad_glBegin && glad_glPushAttrib, "loader: the functions of OpenGL 2.1");
        if (!coreFirst) {
            check( (glad_glBindSampler != nullptr) == (oldVersion >= 33), "loader: glBindSampler() is null before OpenGL 3.3" );
            check( (glad_glGetStringi != nullptr) == (oldVersion >= 30), "loader: glGetStringi() is null before OpenGL 3.0" );
        }
#ifdef __APPLE__
        check(glad_glGenFramebuffersEXT && GLAD_GL_EXT_framebuffer_object && glad_glBindBufferARB, "loader: the extensions of OpenGL 2.1");
        check(OFX::getOpenGLMajorVersion() == 2, "loader: the version of the OpenGL 2.1 context");
#endif
    }
    bool hasCore = false;
    {
        const HostContext context(eProfileCore);
        hasCore = bool(context);
        if (hasCore) {
            check(loadDuringCalls(OFX::ofxsLoadOpenGLForContext, eProfileOld, "loader: a later context"), "loader: a later context");
            works("loader: a later context");
            check(glad_glUniform1ui && glad_glVertexAttribIPointer, "loader: the functions of OpenGL 3.0 in a later context");
        }
    }
    {
        const HostContext context(eProfileOld);
        check(OFX::ofxsLoadOpenGLForContext() && OFX::ofxsLoadOpenGLOnce(), "loader: then a context of a lower version");
        works("loader: then a context of a lower version");
        check( !hasCore || (glad_glBindSampler && glad_glGetStringi), "loader: it loses nothing" );
        check( (extensions() & oldExtensions) == oldExtensions, "loader: glad.h still has the extensions of the default context" );
        if (!coreFirst) {
            check(OFX::getOpenGLMajorVersion() * 10 + OFX::getOpenGLMinorVersion() == oldVersion, "loader: the version is that of the first context");
        }
    }
#ifdef __APPLE__ // (elsewhere, a call to OpenGL without a context may crash)
    check(!OFX::ofxsLoadOpenGLForContext() && OFX::ofxsLoadOpenGLOnce(), "loader: without a context, what is loaded stays");
#endif
}
} // anonymous namespace

int
main(int argc,
     char** argv)
{
    const std::string order = argc > 1 ? argv[1] : "";
    if (order != "no_loader") {
        testLoader(order == "core_first");
    }
    const char* const require = std::getenv("SX_GL_REQUIRE_CONTEXT");
    const std::string required = require ? require : "";
    bool any = false;
    const char* const version = std::getenv("MESA_GL_VERSION_OVERRIDE");
    if (version) {
        const HostContext context(eProfileOld);
        const std::string got = context ? reinterpret_cast<const char*>( glGetString(GL_VERSION) ) : "none";
        if (got.compare(0, std::string(version).size(), version) != 0) {
            std::printf("%s: no context of OpenGL %s can be made, but: %s\n", required.empty() ? "SKIPPED" : "FAIL", version, got.c_str());

            return !required.empty();
        }
    }
    for (ProfileEnum profile : {eProfileOld, eProfileCompatibility, eProfileCore}) {
        const bool tested = testHost(profile);
        check(tested || !isRequired(profile), std::string("no context of OpenGL 2.1 or later: ") + profileName(profile));
        any = any || tested;
    }
    if (!any && SxCheck::gFailures == 0) {
        std::printf("SKIPPED: no context of OpenGL 2.1 or later can be made\n");

        return 0;
    }
    std::thread([] { testHost(eProfileOld); }).join();
    for (ProfileEnum profile : {eProfileOld, eProfileCompatibility, eProfileCore}) {
        testSharedChain(profile);
    }
    for (ProfileEnum profile : {eProfileOld, eProfileCompatibility, eProfileCore}) {
        testHostRead(profile);
    }
    testDestruction(eProfileCompatibility);
    testDestruction(eProfileCore);

#ifdef __APPLE__
    int freed = 0;
    for (IOSurfaceID id : gSurfaces) {
        const IOSurfaceRef surface = IOSurfaceLookup(id);
        if (surface) {
            CFRelease(surface);
        } else {
            ++freed;
        }
    }
    check( !gSurfaces.empty() && freed == static_cast<int>( gSurfaces.size() ), "the memory of the shared images is freed" );
#endif

    return SxCheck::summary("functional_ogl_render");
}
