/* -*- mode: c++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4; -*- */
/* ***** BEGIN LICENSE BLOCK *****
 * This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
 * (C) 2018-2021 The Natron Developers
 * (C) 2013-2018 INRIA
 *
 * openfx-supportext is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * openfx-supportext is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with openfx-supportext.  If not, see <http://www.gnu.org/licenses/gpl-2.0.html>
 * ***** END LICENSE BLOCK ***** */

#include <glad/glad.h>
#if !defined(_WIN32) && !defined(__CYGWIN__) && !defined(__APPLE__) && !defined(__HAIKU__)
#include <glad/gladegl.h>
#endif

#include "ofxsOGLUtilities.h"

#include "ofxsOGLFunctions.h"

#include <cstddef>
#include <cstdio> // std::sscanf
#include <cstdlib> // std::getenv
#include <mutex>
#ifdef __APPLE__
#include <cstring> // std::strcmp
#include <dlfcn.h>
#endif

// a std::mutex, not the host's multithread suite mutex: some hosts have none (e.g. Sony Catalyst
// Edit), and this one is created before any suite is fetched
static std::mutex g_glLoadOnceMutex;
static bool g_glLoaded = false;
static int g_glLoadedVersion = 0; // the highest one: 21 for OpenGL 2.1
#ifdef __APPLE__
static bool g_glLoadedLegacy = false; // also an OpenGL 2.1 context, whose extensions a core profile doesn't have
#endif

// The version of the current context, 21 for OpenGL 2.1, or 0. Something must be loaded.
static int
contextVersion()
{
    int major = 0;
    int minor = 0;
    const char* const version = reinterpret_cast<const char*>( glGetString(GL_VERSION) );
    if (!version || std::sscanf(version, "%d.%d", &major, &minor) != 2) {
        return 0;
    }

    return major * 10 + minor;
}

// The functions of a context of this version have been loaded (up to 3.3, glad's).
static bool
isLoaded(int version)
{
#ifdef __APPLE__
    if (version < 30) {
        return g_glLoadedLegacy;
    }
#endif

    return g_glLoadedVersion >= (version < 33 ? version : 33);
}

// A function of each version after 2.1 is there.
static bool
hasFunctions(int version)
{
    return (version < 30 || glad_glGetStringi) && (version < 31 || glad_glTexBuffer) && (version < 32 || glad_glFenceSync) &&
           (version < 33 || glad_glBindSampler);
}

#ifdef __APPLE__
static void*
frameworkFunction(const char* name)
{
    static void* const framework = dlopen("/System/Library/Frameworks/OpenGL.framework/OpenGL", RTLD_LAZY);

    return framework ? dlsym(framework, name) : nullptr;
}

// On macOS, glBindVertexArray() and the three others are errors in an OpenGL 2.1 context, and the APPLE functions are errors
// in a core profile. These call the ones of the current context. The static pointers belong to the type: the four types
// differ, and another function with one of them would get the same pointers.
template <typename Function>
static Function
vertexArrayFunction(const char* name,
                    const char* legacyName)
{
    static const auto core = reinterpret_cast<Function>( frameworkFunction(name) );
    static const auto legacy = reinterpret_cast<Function>( frameworkFunction(legacyName) );

    return contextVersion() < 30 ? legacy : core;
}

static void
bindVertexArray(GLuint array)
{
    vertexArrayFunction<PFNGLBINDVERTEXARRAYPROC>("glBindVertexArray", "glBindVertexArrayAPPLE")(array);
}

static void
deleteVertexArrays(GLsizei n,
                   const GLuint* arrays)
{
    vertexArrayFunction<PFNGLDELETEVERTEXARRAYSPROC>("glDeleteVertexArrays", "glDeleteVertexArraysAPPLE")(n, arrays);
}

static void
genVertexArrays(GLsizei n,
                GLuint* arrays)
{
    vertexArrayFunction<PFNGLGENVERTEXARRAYSPROC>("glGenVertexArrays", "glGenVertexArraysAPPLE")(n, arrays);
}

static GLboolean
isVertexArray(GLuint array)
{
    return vertexArrayFunction<PFNGLISVERTEXARRAYPROC>("glIsVertexArray", "glIsVertexArrayAPPLE")(array);
}

// The functions above, or those of the system. glad's loader gets them here, so that glad's pointers have no other value during
// a second load, when other threads may be rendering.
static void*
getFunction(const char* name)
{
    const struct
    {
        const char* name;
        void* function;
    } dispatching[] = {
        {"glBindVertexArray", reinterpret_cast<void*>(bindVertexArray)},
        {"glDeleteVertexArrays", reinterpret_cast<void*>(deleteVertexArrays)},
        {"glGenVertexArrays", reinterpret_cast<void*>(genVertexArrays)},
        {"glIsVertexArray", reinterpret_cast<void*>(isVertexArray)}
    };
    for (const auto& entry : dispatching) {
        if (std::strcmp(name, entry.name) == 0) {
            return entry.function;
        }
    }

    return frameworkFunction(name);
}
#endif // __APPLE__

// Loads the functions of the current context.
static bool
load()
{
    // Reasons for failure might be:
    // - opengl32.dll was not found, or libGL.so was not found or OpenGL.framework was not found
    // - glGetString does not return a valid version
    // Note: It does NOT check that required extensions and functions have actually been found
#if !defined(_WIN32) && !defined(__CYGWIN__) && !defined(__APPLE__) && !defined(__HAIKU__)
    const char *onWayland = std::getenv("WAYLAND_DISPLAY");
    const char *disableWayland = std::getenv("NATRON_DISABLE_WAYLAND");
    if (onWayland && onWayland[0] != '\0' && !disableWayland) {
        return gladLoadEGL();
    }
#endif

#ifdef __APPLE__
    return gladLoadGLLoader(getFunction);
#else
    return gladLoadGL();
#endif
}

// Loads the functions of the current context, and keeps what the earlier ones had: the functions, the version of the first (or of
// a lower one), and the versions and extensions that glad has found, which a core profile may not list.
static bool
loadContext()
{
    const struct gladGLversionStruct earlierVersion = GLVersion;
    int* const found[] = {
        &GLAD_GL_VERSION_3_0, &GLAD_GL_VERSION_3_1, &GLAD_GL_VERSION_3_2, &GLAD_GL_VERSION_3_3, &GLAD_GL_APPLE_vertex_array_object,
        &GLAD_GL_ARB_framebuffer_object, &GLAD_GL_ARB_pixel_buffer_object, &GLAD_GL_ARB_texture_float, &GLAD_GL_ARB_texture_rg,
        &GLAD_GL_ARB_vertex_array_object, &GLAD_GL_ARB_vertex_buffer_object, &GLAD_GL_EXT_framebuffer_object
    };
    const std::size_t count = sizeof(found) / sizeof(found[0]);
    int earlier[count];
    for (std::size_t i = 0; i < count; ++i) {
        earlier[i] = *found[i];
    }
    const bool loaded = load();
    for (std::size_t i = 0; i < count; ++i) {
        *found[i] = *found[i] || earlier[i];
    }
    const int version = GLVersion.major * 10 + GLVersion.minor;
    if ( g_glLoaded && (!loaded || earlierVersion.major * 10 + earlierVersion.minor < version) ) {
        GLVersion = earlierVersion;
    }
    if (!loaded) {
        return false;
    }
    g_glLoaded = true;
    if (version > g_glLoadedVersion) {
        g_glLoadedVersion = version;
    }

    // If only EXT_framebuffer is present and not ARB link functions
    if (GLAD_GL_EXT_framebuffer_object && !GLAD_GL_ARB_framebuffer_object && !GLAD_GL_VERSION_3_0) {
        glad_glIsRenderbuffer = glad_glIsRenderbufferEXT;
        glad_glBindRenderbuffer = glad_glBindRenderbufferEXT;
        glad_glDeleteRenderbuffers = glad_glDeleteRenderbuffersEXT;
        glad_glGenRenderbuffers = glad_glGenRenderbuffersEXT;
        glad_glRenderbufferStorage = glad_glRenderbufferStorageEXT;
        glad_glGetRenderbufferParameteriv = glad_glGetRenderbufferParameterivEXT;
        glad_glBindFramebuffer = glad_glBindFramebufferEXT;
        glad_glIsFramebuffer = glad_glIsFramebufferEXT;
        glad_glDeleteFramebuffers = glad_glDeleteFramebuffersEXT;
        glad_glGenFramebuffers = glad_glGenFramebuffersEXT;
        glad_glCheckFramebufferStatus = glad_glCheckFramebufferStatusEXT;
        glad_glFramebufferTexture1D = glad_glFramebufferTexture1DEXT;
        glad_glFramebufferTexture2D = glad_glFramebufferTexture2DEXT;
        glad_glFramebufferTexture3D = glad_glFramebufferTexture3DEXT;
        glad_glFramebufferRenderbuffer = glad_glFramebufferRenderbufferEXT;
        glad_glGetFramebufferAttachmentParameteriv = glad_glGetFramebufferAttachmentParameterivEXT;
        glad_glGenerateMipmap = glad_glGenerateMipmapEXT;
    }

#ifdef __APPLE__
    g_glLoadedLegacy = g_glLoadedLegacy || version < 30;
    // glad loads them only for OpenGL 3.0 (getFunction() gives the same ones)
    glad_glBindVertexArray = bindVertexArray;
    glad_glDeleteVertexArrays = deleteVertexArrays;
    glad_glGenVertexArrays = genVertexArrays;
    glad_glIsVertexArray = isVertexArray;
#endif

    return true;
} // loadContext

namespace OFX {
bool
ofxsLoadOpenGLOnce()
{
    // Ensure that OpenGL functions loading is thread-safe
    std::lock_guard<std::mutex> locker(g_glLoadOnceMutex);

    if (!g_glLoaded) {
        return loadContext();
    }
#ifdef __APPLE__
    // the first context may have been a core-profile one of the plug-in, without the extensions of the host's
    if ( !isLoaded(21) && contextVersion() / 10 == 2 ) {
        loadContext();
    }
#endif

    return true;
}

bool
ofxsLoadOpenGLForContext()
{
    std::lock_guard<std::mutex> locker(g_glLoadOnceMutex);

    if ( !g_glLoaded && !loadContext() ) {
        return false;
    }
    const int version = contextVersion();

    return version != 0 && ( isLoaded(version) || loadContext() ) && hasFunctions(version);
}

int
getOpenGLMajorVersion()
{
    std::lock_guard<std::mutex> locker(g_glLoadOnceMutex);

    return GLVersion.major;
}

int
getOpenGLMinorVersion()
{
    std::lock_guard<std::mutex> locker(g_glLoadOnceMutex);

    return GLVersion.minor;
}

bool
getOpenGLSupportsTextureFloat()
{
    std::lock_guard<std::mutex> locker(g_glLoadOnceMutex);

    return GLAD_GL_ARB_texture_float || GLAD_GL_VERSION_3_0; // (a core profile may not list what OpenGL includes)
}

bool
getOpenGLSupportFramebuffer()
{
    std::lock_guard<std::mutex> locker(g_glLoadOnceMutex);

    return GLAD_GL_ARB_framebuffer_object || GLAD_GL_EXT_framebuffer_object || GLAD_GL_VERSION_3_0;
}

bool
getOpenGLSupportPixelbuffer()
{
    std::lock_guard<std::mutex> locker(g_glLoadOnceMutex);

    return GLAD_GL_ARB_pixel_buffer_object || GLAD_GL_VERSION_2_1;
}

bool
getOpenGLSupportVertexArray()
{
    std::lock_guard<std::mutex> locker(g_glLoadOnceMutex);

    return GLAD_GL_ARB_vertex_array_object || GLAD_GL_APPLE_vertex_array_object || GLAD_GL_VERSION_3_0;
}
} // namespace OFX
