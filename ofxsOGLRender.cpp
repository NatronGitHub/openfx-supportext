/* -*- mode: c++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4; -*- */
/* ***** BEGIN LICENSE BLOCK *****
 * This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
 * (C) 2018-2027 The Natron Developers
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

/*
 * OpenGL renders of a plug-in in the kind of context that it asks for (ofxsOGLRender.h).
 *
 * The functions are those of SupportExt's loader on every system: one that the contexts don't have is null.
 */

#include "ofxsOGLRender.h"

#if defined(__APPLE__)
#ifndef GL_SILENCE_DEPRECATION
#define GL_SILENCE_DEPRECATION
#endif
#include <CoreFoundation/CoreFoundation.h>
#include <IOSurface/IOSurface.h>
#include <OpenGL/OpenGL.h>
#include <OpenGL/CGLIOSurface.h>
#elif defined(_WIN32) || defined(__CYGWIN__)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h> // wglGetCurrentContext (before glad.h, which else defines APIENTRY)
#else
#include <dlfcn.h>
#endif
#include "glad.h"
#include "ofxsOGLUtilities.h"
#ifdef __APPLE__
extern "C" void glClampColorARB(GLenum target, GLenum clamp); // glad doesn't have this extension, nor these ones
#ifndef GL_UNPACK_CLIENT_STORAGE_APPLE
#define GL_UNPACK_CLIENT_STORAGE_APPLE 0x85B2
#endif
#ifndef GL_PACK_ROW_BYTES_APPLE
#define GL_PACK_ROW_BYTES_APPLE 0x8A15
#define GL_UNPACK_ROW_BYTES_APPLE 0x8A16
#endif
#endif
#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif
#ifndef GL_VERTEX_PROGRAM_ARB
#define GL_VERTEX_PROGRAM_ARB 0x8620
#endif
#ifndef GL_FRAGMENT_PROGRAM_ARB
#define GL_FRAGMENT_PROGRAM_ARB 0x8804
#endif

#include <algorithm>
#include <cstdio>
#include <type_traits>
#include <utility>

namespace OFX {
namespace {
const int kUnits = 16; // the texture units that are saved and restored one by one

// glGetError() returns one error at a time; the limit is for a context that is lost
void
clearErrors()
{
    for (int i = 0; i < 16 && glGetError() != GL_NO_ERROR; ++i) {
    }
}

GLint
getInteger(GLenum name)
{
    GLint value = 0;
    glGetIntegerv(name, &value);

    return value;
}

// returns the current context of this thread, or null (OpenGL calls without one may crash)
typedef void* (*CurrentContextFunction)();

// That of the system that made the current context. On Linux, null if there is no current context.
CurrentContextFunction
findCurrentContextFunction()
{
#if defined(__APPLE__)
    return []() -> void* { return CGLGetCurrentContext(); };
#elif defined(_WIN32) || defined(__CYGWIN__)
    return []() -> void* { return wglGetCurrentContext(); };
#else
    // the host loads libGL or libEGL, or both: a library that it didn't load is not opened
    const struct
    {
        const char* library;
        const char* function;
    } queries[] = {{"libGLX.so.0", "glXGetCurrentContext"}, {"libGL.so.1", "glXGetCurrentContext"}, {"libGL.so", "glXGetCurrentContext"},
                   {"libEGL.so.1", "eglGetCurrentContext"}, {"libEGL.so", "eglGetCurrentContext"}};
    CurrentContextFunction result = nullptr;
    for (const auto& query : queries) {
        if (void* const library = result ? nullptr : dlopen(query.library, RTLD_LAZY | RTLD_NOLOAD)) {
            const auto function = reinterpret_cast<CurrentContextFunction>( dlsym(library, query.function) );
            if ( function && function() ) {
                result = function;
            }
            dlclose(library);
        }
    }

    return result;
#endif
}

// What the current context is.
struct ContextInfo
{
    int version = 0; // 21 for OpenGL 2.1
    bool core = false; // a core profile, without the functions of OpenGL 2.1
    bool hasVertexArrays = false;
    bool hasSwizzle = false; // of textures
    std::string extensions; // each followed by a space

    bool canRender(OGLContext::KindEnum kind, int wanted) const
    {
        return version >= wanted && (kind == OGLContext::eKindCore || !core);
    }
};

// The names of its extensions, each followed by a space.
std::string
contextExtensions(int version)
{
    std::string extensions;
    if (version >= 30) { // the only way in a core profile
        const GLint count = getInteger(GL_NUM_EXTENSIONS);
        for (GLint i = 0; i < count; ++i) {
            if ( const GLubyte* const name = glGetStringi( GL_EXTENSIONS, static_cast<GLuint>(i) ) ) {
                extensions += reinterpret_cast<const char*>(name);
                extensions += ' ';
            }
        }
    } else if ( const GLubyte* const names = glGetString(GL_EXTENSIONS) ) {
        extensions = reinterpret_cast<const char*>(names);
        if (!extensions.empty() && extensions.back() != ' ') {
            extensions += ' ';
        }
    }

    return extensions;
}

ContextInfo
contextInfo()
{
    ContextInfo info;
    int major = 0;
    int minor = 0;
    const char* const version = reinterpret_cast<const char*>( glGetString(GL_VERSION) );
    if (version && std::sscanf(version, "%d.%d", &major, &minor) == 2) {
        info.version = major * 10 + minor;
    }
    if (info.version >= 32) {
        info.core = (getInteger(GL_CONTEXT_PROFILE_MASK) & GL_CONTEXT_CORE_PROFILE_BIT) != 0;
    } else if (info.version == 31) { // no profiles yet
        glPushAttrib(GL_CURRENT_BIT);
        info.core = (glGetError() != GL_NO_ERROR);
        if (!info.core) {
            glPopAttrib();
        }
    }
    info.extensions = contextExtensions(info.version);
    // by their names without the vendor's: ARB, APPLE or EXT
    info.hasVertexArrays = info.version >= 30 || (glGenVertexArrays && info.extensions.find("_vertex_array_object ") != std::string::npos);
    info.hasSwizzle = info.version >= 33 || info.extensions.find("_texture_swizzle ") != std::string::npos;

    return info;
}

std::string
versionName(int version)
{
    return std::to_string(version / 10) + '.' + std::to_string(version % 10);
}

// Why an image could not be copied.
std::string
copyError(const std::string& image,
          int width,
          int height)
{
    const int limit = std::min( getInteger(GL_MAX_TEXTURE_SIZE), getInteger(GL_MAX_RECTANGLE_TEXTURE_SIZE) );
    const std::string size = image + " (" + std::to_string(width) + 'x' + std::to_string(height) + ") ";

    return size + (width <= 0 || height <= 0 ? "is empty" :
                   width > limit || height > limit ? "is larger than OpenGL's limit, " + std::to_string(limit) :
                   "could not be copied, maybe for lack of memory");
}

// What changes a draw when it is enabled, in every context. The clip planes of OpenGL 2.1 are the clip distances of 3.0, which
// has eight of them (GL_CLIP_DISTANCE7 is the last name).
// glPopAttrib() may not restore those from GL_FRAMEBUFFER_SRGB on: each is saved. The last three are not in a core profile
// (but NVIDIA's has the programs).
const GLenum gCapabilities[] = {
    GL_CULL_FACE, GL_DEPTH_TEST, GL_SCISSOR_TEST, GL_STENCIL_TEST, GL_COLOR_LOGIC_OP, GL_POLYGON_OFFSET_FILL, GL_SAMPLE_ALPHA_TO_COVERAGE,
    GL_SAMPLE_COVERAGE, GL_CLIP_PLANE0, GL_CLIP_PLANE1, GL_CLIP_PLANE2, GL_CLIP_PLANE3, GL_CLIP_PLANE4, GL_CLIP_PLANE5,
    GL_CLIP_DISTANCE6, GL_CLIP_DISTANCE7, GL_FRAMEBUFFER_SRGB, GL_RASTERIZER_DISCARD, GL_PRIMITIVE_RESTART, GL_SAMPLE_MASK, GL_COLOR_SUM,
    GL_VERTEX_PROGRAM_ARB, GL_FRAGMENT_PROGRAM_ARB
};
const int kCapabilities = sizeof(gCapabilities) / sizeof(gCapabilities[0]);
// not in a core profile
const GLenum gLegacyCapabilities[] = {
    GL_ALPHA_TEST, GL_FOG, GL_LIGHTING, GL_POLYGON_STIPPLE, GL_TEXTURE_GEN_S, GL_TEXTURE_GEN_T, GL_TEXTURE_GEN_R, GL_TEXTURE_GEN_Q
};
// how OpenGL 2.1 changes the pixels that it uploads and reads back: the default value
const struct
{
    GLenum name;
    GLfloat value;
} gPixelTransfer[] = {
    {GL_MAP_COLOR, 0.f}, {GL_MAP_STENCIL, 0.f}, {GL_INDEX_SHIFT, 0.f}, {GL_INDEX_OFFSET, 0.f}, {GL_RED_SCALE, 1.f}, {GL_GREEN_SCALE, 1.f},
    {GL_BLUE_SCALE, 1.f}, {GL_ALPHA_SCALE, 1.f}, {GL_DEPTH_SCALE, 1.f}, {GL_RED_BIAS, 0.f}, {GL_GREEN_BIAS, 0.f}, {GL_BLUE_BIAS, 0.f},
    {GL_ALPHA_BIAS, 0.f}, {GL_DEPTH_BIAS, 0.f}
};
const GLenum gPixelStore[] = {
    GL_PACK_ALIGNMENT, GL_UNPACK_ALIGNMENT, // the first two are 1 in a render, and the others 0
    GL_PACK_SWAP_BYTES, GL_PACK_LSB_FIRST, GL_PACK_ROW_LENGTH, GL_PACK_IMAGE_HEIGHT, GL_PACK_SKIP_ROWS, GL_PACK_SKIP_PIXELS,
    GL_PACK_SKIP_IMAGES, GL_UNPACK_SWAP_BYTES, GL_UNPACK_LSB_FIRST, GL_UNPACK_ROW_LENGTH, GL_UNPACK_IMAGE_HEIGHT, GL_UNPACK_SKIP_ROWS,
    GL_UNPACK_SKIP_PIXELS, GL_UNPACK_SKIP_IMAGES,
#ifdef __APPLE__
    GL_PACK_ROW_BYTES_APPLE, GL_UNPACK_ROW_BYTES_APPLE, GL_UNPACK_CLIENT_STORAGE_APPLE
#endif
};
// the arrays of OpenGL 2.1, but for the texture coordinates, which each unit has
const GLenum gClientArrays[] = {GL_VERTEX_ARRAY, GL_NORMAL_ARRAY, GL_COLOR_ARRAY, GL_SECONDARY_COLOR_ARRAY, GL_FOG_COORD_ARRAY,
                                GL_INDEX_ARRAY, GL_EDGE_FLAG_ARRAY};
const int kAttributes = 32; // the generic vertex attributes whose divisors are saved (drivers have 16 of them, or 32)
const int kPixelStore = sizeof(gPixelStore) / sizeof(gPixelStore[0]);
const int kTargets = 5;
const struct
{
    GLenum target;
    GLenum binding;
} gTargets[kTargets] = {{GL_TEXTURE_1D, GL_TEXTURE_BINDING_1D}, {GL_TEXTURE_2D, GL_TEXTURE_BINDING_2D}, {GL_TEXTURE_3D, GL_TEXTURE_BINDING_3D},
                {GL_TEXTURE_RECTANGLE, GL_TEXTURE_BINDING_RECTANGLE}, {GL_TEXTURE_CUBE_MAP, GL_TEXTURE_BINDING_CUBE_MAP}};
const GLenum gMatrices[][2] = {{GL_TEXTURE, GL_TEXTURE_MATRIX}, {GL_PROJECTION, GL_PROJECTION_MATRIX}, {GL_MODELVIEW, GL_MODELVIEW_MATRIX}};

GLuint
toUInt(GLdouble value) // a mask of 32 bits may be given as a negative number
{
    return static_cast<GLuint>( static_cast<long long>(value) );
}

// The state of a core profile that glPushAttrib() would save: what to read, count values for each name, and how to set it
// from these values.
const struct
{
    GLenum names[4];
    int count;
    void (*set)(const GLdouble* v);
} gCoreState[] = {
    {{GL_VIEWPORT}, 4, [](const GLdouble* v) { glViewport( GLint(v[0]), GLint(v[1]), GLsizei(v[2]), GLsizei(v[3]) ); }},
    {{GL_SCISSOR_BOX}, 4, [](const GLdouble* v) { glScissor( GLint(v[0]), GLint(v[1]), GLsizei(v[2]), GLsizei(v[3]) ); }},
    {{GL_COLOR_CLEAR_VALUE}, 4, [](const GLdouble* v) { glClearColor( GLfloat(v[0]), GLfloat(v[1]), GLfloat(v[2]), GLfloat(v[3]) ); }},
    {{GL_DEPTH_CLEAR_VALUE}, 1, [](const GLdouble* v) { glClearDepth(v[0]); }},
    {{GL_STENCIL_CLEAR_VALUE}, 1, [](const GLdouble* v) { glClearStencil( GLint(v[0]) ); }},
    {{GL_DEPTH_WRITEMASK}, 1, [](const GLdouble* v) { glDepthMask( GLboolean(v[0]) ); }},
    {{GL_DEPTH_FUNC}, 1, [](const GLdouble* v) { glDepthFunc( GLenum(v[0]) ); }},
    {{GL_DEPTH_RANGE}, 2, [](const GLdouble* v) { glDepthRange(v[0], v[1]); }},
    {{GL_BLEND_COLOR}, 4, [](const GLdouble* v) { glBlendColor( GLfloat(v[0]), GLfloat(v[1]), GLfloat(v[2]), GLfloat(v[3]) ); }},
    {{GL_BLEND_EQUATION_RGB, GL_BLEND_EQUATION_ALPHA}, 1, [](const GLdouble* v) { glBlendEquationSeparate( GLenum(v[0]), GLenum(v[1]) ); }},
    {{GL_BLEND_SRC_RGB, GL_BLEND_DST_RGB, GL_BLEND_SRC_ALPHA, GL_BLEND_DST_ALPHA}, 1, [](const GLdouble* v) {
         glBlendFuncSeparate( GLenum(v[0]), GLenum(v[1]), GLenum(v[2]), GLenum(v[3]) );
     }},
    {{GL_STENCIL_FUNC, GL_STENCIL_REF, GL_STENCIL_VALUE_MASK}, 1, [](const GLdouble* v) {
         glStencilFuncSeparate( GL_FRONT, GLenum(v[0]), GLint(v[1]), toUInt(v[2]) );
     }},
    {{GL_STENCIL_BACK_FUNC, GL_STENCIL_BACK_REF, GL_STENCIL_BACK_VALUE_MASK}, 1, [](const GLdouble* v) {
         glStencilFuncSeparate( GL_BACK, GLenum(v[0]), GLint(v[1]), toUInt(v[2]) );
     }},
    {{GL_STENCIL_FAIL, GL_STENCIL_PASS_DEPTH_FAIL, GL_STENCIL_PASS_DEPTH_PASS}, 1, [](const GLdouble* v) {
         glStencilOpSeparate( GL_FRONT, GLenum(v[0]), GLenum(v[1]), GLenum(v[2]) );
     }},
    {{GL_STENCIL_BACK_FAIL, GL_STENCIL_BACK_PASS_DEPTH_FAIL, GL_STENCIL_BACK_PASS_DEPTH_PASS}, 1, [](const GLdouble* v) {
         glStencilOpSeparate( GL_BACK, GLenum(v[0]), GLenum(v[1]), GLenum(v[2]) );
     }},
    {{GL_STENCIL_WRITEMASK, GL_STENCIL_BACK_WRITEMASK}, 1, [](const GLdouble* v) {
         glStencilMaskSeparate( GL_FRONT, toUInt(v[0]) );
         glStencilMaskSeparate( GL_BACK, toUInt(v[1]) );
     }},
    {{GL_CULL_FACE_MODE}, 1, [](const GLdouble* v) { glCullFace( GLenum(v[0]) ); }},
    {{GL_FRONT_FACE}, 1, [](const GLdouble* v) { glFrontFace( GLenum(v[0]) ); }},
    {{GL_POLYGON_MODE}, 1, [](const GLdouble* v) { glPolygonMode( GL_FRONT_AND_BACK, GLenum(v[0]) ); }},
    {{GL_POLYGON_OFFSET_FACTOR, GL_POLYGON_OFFSET_UNITS}, 1, [](const GLdouble* v) { glPolygonOffset( GLfloat(v[0]), GLfloat(v[1]) ); }},
    {{GL_LOGIC_OP_MODE}, 1, [](const GLdouble* v) { glLogicOp( GLenum(v[0]) ); }},
    {{GL_LINE_WIDTH}, 1, [](const GLdouble* v) { glLineWidth( GLfloat(v[0]) ); }},
    {{GL_POINT_SIZE}, 1, [](const GLdouble* v) { glPointSize( GLfloat(v[0]) ); }},
};
const int kCoreState = sizeof(gCoreState) / sizeof(gCoreState[0]);

// The state of the current context, which its constructor sets as ofxsOGLRender.h says, and its destructor
// restores. It is false, and changes nothing, if the attributes can't be pushed (their stack is full). It allocates no memory,
// so that no exception leaves the attributes pushed.
class SavedState
{
public:
    // With clientArrays, the default vertex array is bound, the only one that takes arrays in client memory (OpenGL 2.1 code);
    // else a new one.
    SavedState(const ContextInfo& info,
               bool clientArrays)
        : _info(info)
        , _clientArrays(clientArrays)
    {
        clearErrors();
        if (_info.hasVertexArrays) {
            _vertexArray = getInteger(GL_VERTEX_ARRAY_BINDING);
        }
        if (!_info.core) {
            glPushAttrib(GL_ALL_ATTRIB_BITS);
            if (glGetError() != GL_NO_ERROR) {
                return;
            }
            if (_clientArrays && _info.hasVertexArrays) {
                glBindVertexArray(0); // the next call saves its arrays
            }
            glPushClientAttrib(_clientArrays ? GL_CLIENT_ALL_ATTRIB_BITS : GL_CLIENT_PIXEL_STORE_BIT);
            if (glGetError() != GL_NO_ERROR) {
                if (_clientArrays && _info.hasVertexArrays) {
                    glBindVertexArray( static_cast<GLuint>(_vertexArray) );
                }
                glPopAttrib();

                return;
            }
        }
        _saved = true;
        _program = getInteger(GL_CURRENT_PROGRAM);
        _drawFramebuffer = getInteger(GL_DRAW_FRAMEBUFFER_BINDING);
        _readFramebuffer = getInteger(GL_READ_FRAMEBUFFER_BINDING);
        if (!_info.core) {
            _clientActiveTexture = static_cast<GLenum>( getInteger(GL_CLIENT_ACTIVE_TEXTURE) );
        }
        if (_clientArrays) {
            resetArrays();
        } else if (_info.hasVertexArrays) {
            // the arrays and the element buffer of the host are in its own one, or in the default one
            glGenVertexArrays(1, &_newVertexArray);
            glBindVertexArray(_newVertexArray);
        }
        _arrayBuffer = getInteger(GL_ARRAY_BUFFER_BINDING);
        for (int i = 0; i < kCapabilities; ++i) {
            _enabled[i] = glIsEnabled(gCapabilities[i]);
        }
        _activeTexture = static_cast<GLenum>( getInteger(GL_ACTIVE_TEXTURE) );
        if (_info.core) {
            saveCore();
        }
        if (!_info.core) {
#ifdef __APPLE__
            _firstUnit = getInteger(GL_MAX_TEXTURE_UNITS); // glPopAttrib() only restores the textures of these units there
#else
            _firstUnit = kUnits;
#endif
        }
        for (int i = _firstUnit; i < kUnits; ++i) {
            glActiveTexture(GL_TEXTURE0 + i);
            for (int k = 0; k < kTargets; ++k) {
                _textures[i][k] = static_cast<GLuint>( getInteger(gTargets[k].binding) );
            }
        }
        if (_info.version >= 33) {
            for (int i = 0; i < kUnits; ++i) {
                glActiveTexture(GL_TEXTURE0 + i);
                _samplers[i] = static_cast<GLuint>( getInteger(GL_SAMPLER_BINDING) );
                glBindSampler(i, 0);
            }
        }
        reset();
        clearErrors(); // from the states that this version doesn't have
    }

    ~SavedState()
    {
        if (!_saved) {
            return;
        }
        // the framebuffers first: the attributes include the draw buffer of the one that is bound
        glBindFramebuffer( GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(_drawFramebuffer) );
        glBindFramebuffer( GL_READ_FRAMEBUFFER, static_cast<GLuint>(_readFramebuffer) );
        for (int i = _firstUnit; i < kUnits; ++i) {
            glActiveTexture(GL_TEXTURE0 + i);
            for (int k = 0; k < kTargets; ++k) {
                glBindTexture(gTargets[k].target, _textures[i][k]);
            }
        }
        if (_info.core) {
            restoreCore();
        } else {
            glActiveTexture(GL_TEXTURE0);
            for (int i = 0; i < 3; ++i) {
                glMatrixMode(gMatrices[i][0]);
                glLoadMatrixf(_matrices[i]);
            }
            if (_clientArrays) {
                restoreArrays();
            }
            glPopClientAttrib();
            if (_clientArrays) {
                glBindBuffer( GL_ELEMENT_ARRAY_BUFFER, static_cast<GLuint>(_elementBuffer) ); // of the default vertex array
            }
            glClientActiveTexture(_clientActiveTexture); // (it belongs to no vertex array)
            glPopAttrib(); // also the matrix mode, the active texture unit and the texture bindings
            // Again: on macOS, glPopAttrib() can leave the host's next glReadPixels() clamped to [0,1], for a float image too,
            // until the read framebuffer is bound (measured). GL_CLAMP_READ_COLOR doesn't show it.
            glBindFramebuffer( GL_READ_FRAMEBUFFER, static_cast<GLuint>(_readFramebuffer) );
        }
        if (_info.hasVertexArrays) {
            glBindVertexArray( static_cast<GLuint>(_vertexArray) );
            glDeleteVertexArrays(1, &_newVertexArray); // (0 is ignored)
        }
        glBindBuffer( GL_ARRAY_BUFFER, static_cast<GLuint>(_arrayBuffer) );
        if (_info.version >= 33) {
            for (int i = 0; i < kUnits; ++i) {
                glBindSampler(i, _samplers[i]);
            }
        }
        glActiveTexture(_activeTexture);
        glUseProgram( static_cast<GLuint>(_program) );
        for (int i = 0; i < kCapabilities; ++i) {
            if (_enabled[i]) {
                glEnable(gCapabilities[i]);
            } else {
                glDisable(gCapabilities[i]);
            }
        }
        clearErrors();
    }

    explicit operator bool() const { return _saved; }

    SavedState(const SavedState&) = delete;
    SavedState& operator=(const SavedState&) = delete;

private:
    // no array of the default vertex array, which is bound, is enabled, and no element buffer is bound
    void resetArrays()
    {
        _elementBuffer = getInteger(GL_ELEMENT_ARRAY_BUFFER_BINDING);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
        for (GLenum array : gClientArrays) {
            glDisableClientState(array);
        }
        for (GLint i = getInteger(GL_MAX_TEXTURE_COORDS) - 1; i >= 0; --i) { // ends with unit 0
            glClientActiveTexture(GL_TEXTURE0 + i);
            glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        }
        const GLint attributes = getInteger(GL_MAX_VERTEX_ATTRIBS);
        for (GLint i = 0; i < attributes; ++i) {
            glDisableVertexAttribArray(i);
        }
        _divisors = (_info.version >= 33) ? std::min(attributes, kAttributes) : 0;
        for (GLint i = 0; i < _divisors; ++i) {
            glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_DIVISOR, &_divisor[i]);
            glVertexAttribDivisor(i, 0);
        }
    }

    // before glPopClientAttrib(), which restores the arrays into the vertex array that is bound
    void restoreArrays()
    {
        if (_info.hasVertexArrays) {
            glBindVertexArray(0);
        }
        for (GLint i = 0; i < _divisors; ++i) {
            glVertexAttribDivisor( i, static_cast<GLuint>(_divisor[i]) );
        }
    }

    void reset()
    {
        for (GLenum name : gCapabilities) {
            glDisable(name);
        }
        glDisable(GL_BLEND); // (of every draw buffer)
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_TRUE);
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        glUseProgram(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        for (int i = 0; i < kPixelStore; ++i) {
            glPixelStorei(gPixelStore[i], i < 2 ? 1 : 0);
        }
        if (!_info.core || getInteger(GL_CLAMP_READ_COLOR) == GL_TRUE) {
            setClamp(GL_CLAMP_READ_COLOR, GL_FALSE); // (glPopAttrib() restores it)
        }
        if (_info.core) {
            return;
        }
        for (GLint i = getInteger(GL_MAX_TEXTURE_UNITS) - 1; i >= 0; --i) { // ends with unit 0
            glActiveTexture(GL_TEXTURE0 + i);
            for (GLenum target : {GL_TEXTURE_1D, GL_TEXTURE_2D, GL_TEXTURE_3D, GL_TEXTURE_CUBE_MAP, GL_TEXTURE_RECTANGLE}) {
                glDisable(target);
            }
        }
        for (GLenum name : gLegacyCapabilities) {
            glDisable(name);
        }
        for (const auto& transfer : gPixelTransfer) {
            glPixelTransferf(transfer.name, transfer.value);
        }
        setClamp(GL_CLAMP_FRAGMENT_COLOR, GL_FALSE); // (restored by glPopAttrib())
        for (int i = 0; i < 3; ++i) {
            glGetFloatv(gMatrices[i][1], _matrices[i]);
            glMatrixMode(gMatrices[i][0]);
            glLoadIdentity();
        }
    }

    // of the colors; does nothing in an OpenGL 2.1 context other than macOS's, which may have it as an extension
    void setClamp(GLenum name,
                  GLenum value) const
    {
        if (_info.version >= 30) {
            glClampColor(name, value);
        }
#ifdef __APPLE__
        else {
            glClampColorARB(name, value);
        }
#endif
    }

    void saveCore()
    {
        for (int i = 0; i < kCoreState; ++i) {
            GLdouble* values = _values[i];
            for (GLenum name : gCoreState[i].names) {
                if (name != 0) {
                    GLdouble v[4] = {}; // (GL_POLYGON_MODE may give two values)
                    glGetDoublev(name, v);
                    values = std::copy(v, v + gCoreState[i].count, values);
                }
            }
        }
        _drawBuffers = std::min(getInteger(GL_MAX_DRAW_BUFFERS), 8);
        for (int i = 0; i < _drawBuffers; ++i) {
            glGetBooleani_v(GL_COLOR_WRITEMASK, i, _colorMasks[i]);
            _blend[i] = glIsEnabledi(GL_BLEND, i);
        }
        _clampRead = static_cast<GLenum>( getInteger(GL_CLAMP_READ_COLOR) );
        _packBuffer = getInteger(GL_PIXEL_PACK_BUFFER_BINDING);
        _unpackBuffer = getInteger(GL_PIXEL_UNPACK_BUFFER_BINDING);
        for (int i = 0; i < kPixelStore; ++i) {
            _pixelStore[i] = getInteger(gPixelStore[i]);
        }
    }

    void restoreCore()
    {
        for (int i = 0; i < kCoreState; ++i) {
            gCoreState[i].set(_values[i]);
        }
        for (int i = 0; i < _drawBuffers; ++i) {
            const GLboolean* const mask = _colorMasks[i];
            glColorMaski(i, mask[0], mask[1], mask[2], mask[3]);
            if (_blend[i]) {
                glEnablei(GL_BLEND, i);
            } else {
                glDisablei(GL_BLEND, i);
            }
        }
        // Only if it has changed: on macOS, GL_FIXED_ONLY clamps or not according to the framebuffer that is bound when it is
        // set (measured), until it is set again.
        if (static_cast<GLenum>( getInteger(GL_CLAMP_READ_COLOR) ) != _clampRead) {
            setClamp(GL_CLAMP_READ_COLOR, _clampRead);
        }
        glBindBuffer( GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(_packBuffer) );
        glBindBuffer( GL_PIXEL_UNPACK_BUFFER, static_cast<GLuint>(_unpackBuffer) );
        for (int i = 0; i < kPixelStore; ++i) {
            glPixelStorei(gPixelStore[i], _pixelStore[i]);
        }
    }

    const ContextInfo& _info;
    const bool _clientArrays;
    bool _saved = false;
    GLint _program = 0;
    GLint _drawFramebuffer = 0;
    GLint _readFramebuffer = 0;
    GLint _vertexArray = 0;
    GLuint _newVertexArray = 0;
    GLenum _clientActiveTexture = GL_TEXTURE0;
    GLint _elementBuffer = 0;
    GLint _divisors = 0;
    GLint _divisor[kAttributes] = {};
    GLint _arrayBuffer = 0;
    GLboolean _enabled[kCapabilities] = {};
    GLenum _activeTexture = GL_TEXTURE0;
    GLuint _samplers[kUnits] = {};
    int _firstUnit = 0;
    GLuint _textures[kUnits][kTargets] = {}; // from this unit
    GLfloat _matrices[3][16] = {};
    // core profile
    GLdouble _values[kCoreState][4] = {}; // (one name with four values, or up to four with one)
    int _drawBuffers = 0;
    GLboolean _colorMasks[8][4] = {};
    GLboolean _blend[8] = {};
    GLenum _clampRead = GL_FIXED_ONLY;
    GLint _packBuffer = 0;
    GLint _unpackBuffer = 0;
    GLint _pixelStore[kPixelStore] = {};
};

// The parameters of a texture of the host that a render changes, restored at its end. The texture is bound to target.
class SavedTexture
{
public:
    SavedTexture(const ContextInfo& info,
                 GLenum target,
                 GLuint index)
        : _hasSwizzle(info.hasSwizzle)
        , _target(target)
        , _index(index)
    {
        for (int i = 0; i < kCount; ++i) {
            glGetTexParameteriv(_target, names()[i], &_values[i]);
        }
        glGetTexParameterfv(_target, GL_TEXTURE_MAX_ANISOTROPY_EXT, &_anisotropy); // (0 without the extension)
        if (_hasSwizzle) {
            glGetTexParameteriv(_target, GL_TEXTURE_SWIZZLE_RGBA, _swizzle);
        }
        clearErrors();
    }

    void restore() const
    {
        glBindTexture(_target, _index);
        for (int i = 0; i < kCount; ++i) {
            glTexParameteri(_target, names()[i], _values[i]);
        }
        if (_anisotropy > 0.f) {
            glTexParameterf(_target, GL_TEXTURE_MAX_ANISOTROPY_EXT, _anisotropy);
        }
        if (_hasSwizzle) {
            glTexParameteriv(_target, GL_TEXTURE_SWIZZLE_RGBA, _swizzle);
        }
    }

    // the host's texture has its own swizzle
    bool isSwizzled() const
    {
        return _swizzle[0] != GL_RED || _swizzle[3] != GL_ALPHA;
    }

private:
    enum
    {
        kCount = 6
    };
    static const GLenum* names()
    {
        static const GLenum n[kCount] = {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER, GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T,
                                         GL_TEXTURE_BASE_LEVEL, GL_TEXTURE_MAX_LEVEL};

        return n;
    }

    bool _hasSwizzle;
    GLenum _target;
    GLuint _index;
    GLint _values[kCount] = {};
    GLfloat _anisotropy = 0.f;
    GLint _swizzle[4] = {GL_RED, GL_GREEN, GL_BLUE, GL_ALPHA};
};

// What a copy of a texture needs to know of it.
struct TextureInfo
{
    GLint width = 0;
    GLint height = 0;
    bool half = false; // half floats hold its values exactly
    bool hasRed = false;
    bool redOnly = false;

    // the texture bound to target
    explicit TextureInfo(GLenum target)
    {
        GLint red = 0;
        GLint green = 0;
        GLint alpha = 0;
        glGetTexLevelParameteriv(target, 0, GL_TEXTURE_WIDTH, &width);
        glGetTexLevelParameteriv(target, 0, GL_TEXTURE_HEIGHT, &height);
        glGetTexLevelParameteriv(target, 0, GL_TEXTURE_RED_SIZE, &red);
        glGetTexLevelParameteriv(target, 0, GL_TEXTURE_GREEN_SIZE, &green);
        glGetTexLevelParameteriv(target, 0, GL_TEXTURE_ALPHA_SIZE, &alpha);
        hasRed = red > 0;
        redOnly = hasRed && green == 0 && alpha == 0;
        // an RGB or a red texture, or one that a core profile doesn't have: Alpha, luminance or intensity
        const GLenum channels[][2] = {{GL_TEXTURE_RED_SIZE, GL_TEXTURE_RED_TYPE}, {GL_TEXTURE_ALPHA_SIZE, GL_TEXTURE_ALPHA_TYPE},
                                      {GL_TEXTURE_LUMINANCE_SIZE, GL_TEXTURE_LUMINANCE_TYPE}, {GL_TEXTURE_INTENSITY_SIZE, GL_TEXTURE_INTENSITY_TYPE}};
        GLint bits = 0;
        GLint type = 0;
        for (int i = 0; i < 4 && bits == 0; ++i) {
            glGetTexLevelParameteriv(target, 0, channels[i][0], &bits);
            glGetTexLevelParameteriv(target, 0, channels[i][1], &type);
        }
        half = bits > 0 && ( bits <= 10 || (bits == 16 && type == GL_FLOAT) );
    }

    // the channel that holds the values of an Alpha image, or 0 if the texture is read as (0,0,0,a) as it is
    GLenum alphaChannel() const { return redOnly ? GL_RED : hasRed ? GL_ALPHA : 0; }
};

// A new framebuffer, bound to target during its lifetime, with this texture as its color buffer. Then the previous one is
// bound again.
class TextureFramebuffer
{
public:
    TextureFramebuffer(GLenum target,
                       GLenum textureTarget,
                       GLuint texture)
        : _target(target)
        , _previous( getInteger( (target == GL_READ_FRAMEBUFFER) ? GL_READ_FRAMEBUFFER_BINDING : GL_DRAW_FRAMEBUFFER_BINDING ) )
    {
        glGenFramebuffers(1, &_framebuffer);
        glBindFramebuffer(_target, _framebuffer);
        glFramebufferTexture2D(_target, GL_COLOR_ATTACHMENT0, textureTarget, texture, 0);
        _complete = texture != 0 && glCheckFramebufferStatus(_target) == GL_FRAMEBUFFER_COMPLETE;
    }

    ~TextureFramebuffer()
    {
        glBindFramebuffer( _target, static_cast<GLuint>(_previous) );
        glDeleteFramebuffers(1, &_framebuffer);
    }

    explicit operator bool() const { return _complete; }

    GLuint name() const { return _framebuffer; }

    TextureFramebuffer(const TextureFramebuffer&) = delete;
    TextureFramebuffer& operator=(const TextureFramebuffer&) = delete;

private:
    GLenum _target;
    GLint _previous;
    GLuint _framebuffer = 0;
    bool _complete = false;
};

#ifdef __APPLE__
struct CFReleaser
{
    void operator()(const void* object) const { CFRelease(object); }
};

typedef std::unique_ptr<std::remove_pointer<CFNumberRef>::type, CFReleaser> NumberPtr;
typedef std::unique_ptr<std::remove_pointer<CFMutableDictionaryRef>::type, CFReleaser> DictionaryPtr;

// An RGBA image, half or float, that two contexts can read and render to: each makes a texture whose storage is the
// image, an IOSurface. CGLIOSurface.h says that what a context has written is what another one reads, after a glFlush()
// and then a new binding of the texture: each function here makes a new texture. What a context has read must not be changed
// by a later write of the other one. Apple doesn't document this, and only the glFlush() is relied on.
class SharedImage
{
public:
    SharedImage() = default;

    SharedImage(SharedImage&& other) noexcept
        : _surface(other._surface)
        , _half(other._half)
        , _width(other._width)
        , _height(other._height)
    {
        other._surface = nullptr;
    }

    ~SharedImage()
    {
        release();
    }

    void release()
    {
        if (_surface) {
            CFRelease(_surface);
            _surface = nullptr;
        }
    }

    // The memory is kept if the image has this format and size. OpenGL's largest size shows only in createTexture().
    bool setSize(bool half,
                 int width,
                 int height)
    {
        if (_surface && half == _half && width == _width && height == _height) {
            return true;
        }
        release();
        _half = half;
        _width = width;
        _height = height;
        if (width <= 0 || height <= 0) {
            return false;
        }
        const int pixelFormat = half ? 'RGhA' : 'RGfA';
        const int bytesPerPixel = half ? 8 : 16;
        const struct
        {
            CFStringRef key;
            const int* value;
        } entries[] = {
            {kIOSurfaceWidth, &width}, {kIOSurfaceHeight, &height},
            {kIOSurfacePixelFormat, &pixelFormat}, {kIOSurfaceBytesPerElement, &bytesPerPixel}
        };
        const DictionaryPtr properties( CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks) );
        for (const auto& entry : entries) {
            const NumberPtr number( CFNumberCreate(nullptr, kCFNumberIntType, entry.value) );
            CFDictionarySetValue( properties.get(), entry.key, number.get() );
        }
        _surface = IOSurfaceCreate( properties.get() );

        return _surface != nullptr;
    }

    int width() const { return _width; }

    int height() const { return _height; }

    // a new GL_TEXTURE_RECTANGLE in the current context, or 0
    GLuint createTexture() const
    {
        GLuint texture = 0;
        const GLint previous = getInteger(GL_TEXTURE_BINDING_RECTANGLE);
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_RECTANGLE, texture);
        const CGLError error = CGLTexImageIOSurface2D(CGLGetCurrentContext(), GL_TEXTURE_RECTANGLE, _half ? GL_RGBA16F : GL_RGBA32F,
                                                      _width, _height, GL_RGBA, _half ? GL_HALF_FLOAT : GL_FLOAT, _surface, 0);
        glBindTexture( GL_TEXTURE_RECTANGLE, static_cast<GLuint>(previous) );
        if (error != kCGLNoError) {
            glDeleteTextures(1, &texture);

            return 0;
        }

        return texture;
    }

    // In the host's OpenGL 2.1 context, in a SavedState: copies the texture bound to target. It is drawn, not blitted, since
    // an Alpha one can't be in a framebuffer there. The fixed-function pipeline copies the values as they are.
    bool copyFromHost(GLenum target,
                      const TextureInfo& info)
    {
        if ( !setSize(info.half, info.width, info.height) ) {
            return false;
        }
        const GLuint texture = createTexture();
        bool copied = false;
        {
            const TextureFramebuffer framebuffer(GL_DRAW_FRAMEBUFFER, GL_TEXTURE_RECTANGLE, texture);
            if (framebuffer) {
                glEnable(target);
                glTexParameteri(target, GL_TEXTURE_BASE_LEVEL, 0);
                glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
                glColor4f(0.f, 0.f, 0.f, 1.f); // the channels that the texture does not have
                glViewport(0, 0, _width, _height);
                const GLfloat s = (target == GL_TEXTURE_RECTANGLE) ? static_cast<GLfloat>(_width) : 1.f;
                const GLfloat t = (target == GL_TEXTURE_RECTANGLE) ? static_cast<GLfloat>(_height) : 1.f;
                glBegin(GL_QUADS);
                glTexCoord2f(0.f, 0.f);
                glVertex2f(-1.f, -1.f);
                glTexCoord2f(s, 0.f);
                glVertex2f(1.f, -1.f);
                glTexCoord2f(s, t);
                glVertex2f(1.f, 1.f);
                glTexCoord2f(0.f, t);
                glVertex2f(-1.f, 1.f);
                glEnd();
                glDisable(target);
                glFlush(); // before the core context reads the image
                copied = (glGetError() == GL_NO_ERROR);
            }
        }
        glDeleteTextures(1, &texture);

        return copied;
    }

    // In the host's context: copies the image to the draw framebuffer, with its lower left corner at (x,y).
    bool copyToHost(int x,
                    int y) const
    {
        return copy([&] {
            // the only states that a blit obeys
            const GLenum states[] = {GL_SCISSOR_TEST, GL_FRAMEBUFFER_SRGB};
            const GLboolean enabled[] = {glIsEnabled(states[0]), glIsEnabled(states[1])};
            glDisable(states[0]);
            glDisable(states[1]);
            glBlitFramebuffer(0, 0, _width, _height, x, y, x + _width, y + _height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            for (int i = 0; i < 2; ++i) {
                if (enabled[i]) {
                    glEnable(states[i]);
                }
            }
            glFlush(); // before the core context's next render into the image
        });
    }

    // In the core context: copies the image to level 0 of the texture bound to GL_TEXTURE_2D, which gets its size.
    bool copyToTexture() const
    {
        return copy([&] { glCopyTexImage2D(GL_TEXTURE_2D, 0, _half ? GL_RGBA16F : GL_RGBA32F, 0, 0, _width, _height, 0); });
    }

    SharedImage(const SharedImage&) = delete;
    SharedImage& operator=(const SharedImage&) = delete;

private:
    // calls function() with the image in the read framebuffer
    template <class Function>
    bool copy(Function function) const
    {
        clearErrors();
        const GLuint texture = createTexture();
        bool copied = false;
        {
            const TextureFramebuffer framebuffer(GL_READ_FRAMEBUFFER, GL_TEXTURE_RECTANGLE, texture);
            if (framebuffer) {
                function();
                copied = (glGetError() == GL_NO_ERROR);
            }
        }
        glDeleteTextures(1, &texture);
        clearErrors();

        return copied;
    }

    IOSurfaceRef _surface = nullptr;
    bool _half = false;
    int _width = 0;
    int _height = 0;
};

// A core-profile context, or null: on the GPU, or else any (a virtual machine may only have the software renderer).
CGLContextObj
createCoreContext()
{
    const auto profile = static_cast<CGLPixelFormatAttribute>(kCGLOGLPVersion_3_2_Core);
    const auto end = static_cast<CGLPixelFormatAttribute>(0);
    const CGLPixelFormatAttribute hardware[] = {kCGLPFAOpenGLProfile, profile, kCGLPFAAccelerated, kCGLPFAAllowOfflineRenderers, end};
    const CGLPixelFormatAttribute any[] = {kCGLPFAOpenGLProfile, profile, end};
    CGLPixelFormatObj pixelFormat = nullptr;
    CGLContextObj context = nullptr;
    GLint count = 0;
    if (CGLChoosePixelFormat(hardware, &pixelFormat, &count) != kCGLNoError || !pixelFormat) {
        CGLChoosePixelFormat(any, &pixelFormat, &count);
    }
    if (pixelFormat) {
        CGLCreateContext(pixelFormat, nullptr, &context);
        CGLReleasePixelFormat(pixelFormat);
    }

    return context;
}
#endif // __APPLE__

// Draws the texture of unit 0, of any of the two targets, on the whole viewport: as it is, or for code for OpenGL 2.1 (legacy,
// GLSL 1.20), its alpha, or its red, as alpha, and the rest as 0; size is that of the texture, or 1 for a rectangle one.
GLuint
makeCopyProgram(bool legacy,
                bool rectangle)
{
    const GLchar* const sources[] = {
        legacy ? "#version 120\nvoid main() { gl_Position = gl_Vertex; }\n" :
        "#version 330\nvoid main() { gl_Position = vec4(vec2(gl_VertexID % 2, gl_VertexID / 2) * 4. - 1., 0., 1.); }\n",
        !legacy && rectangle ? "#version 330\nuniform sampler2DRect image;\nout vec4 color;\n"
        "void main() { color = texelFetch(image, ivec2(gl_FragCoord.xy)); }\n" :
        !legacy ? "#version 330\nuniform sampler2D image;\nout vec4 color;\n"
        "void main() { color = texelFetch(image, ivec2(gl_FragCoord.xy), 0); }\n" :
        rectangle ? "#version 120\n#extension GL_ARB_texture_rectangle : enable\nuniform sampler2DRect image;\nuniform vec2 size;\nuniform bool red;\n"
        "void main() { vec4 c = texture2DRect(image, gl_FragCoord.xy / size); gl_FragColor = vec4(0., 0., 0., red ? c.r : c.a); }\n" :
        "#version 120\nuniform sampler2D image;\nuniform vec2 size;\nuniform bool red;\n"
        "void main() { vec4 c = texture2D(image, gl_FragCoord.xy / size); gl_FragColor = vec4(0., 0., 0., red ? c.r : c.a); }\n"
    };
    const GLuint program = glCreateProgram();
    for (int i = 0; i < 2; ++i) {
        const GLuint shader = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        glShaderSource(shader, 1, &sources[i], nullptr);
        glCompileShader(shader);
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    glLinkProgram(program); // (if this fails, its draw has an error)

    return program;
}

#ifdef __APPLE__
// makes the context that is current at its construction current again
struct CurrentContextRestorer
{
    CGLContextObj previous = CGLGetCurrentContext();

    ~CurrentContextRestorer() { CGLSetCurrentContext(previous); }
};
#endif
} // anonymous namespace

struct OGLContext::Implementation
{
    KindEnum kind = eKindLegacy;
    ContextInfo info;
    void* context = nullptr; // the one of the renders
    CurrentContextFunction currentContext = findCurrentContextFunction(); // (slow on Linux: once)
    bool own = false; // it is not the host's (macOS)
    // its objects, kept for the next render
    std::vector<GLuint> copies; // GL_TEXTURE_2D: the copy of each input, or 0
    GLuint copyPrograms[2] = {0, 0}; // for GL_TEXTURE_2D and GL_TEXTURE_RECTANGLE
#ifdef __APPLE__
    std::vector<SharedImage> sharedInputs;
    SharedImage sharedOutput;
#endif

    // the host's current context is one that this can render for
    bool isCurrent() const
    {
        const void* const host = currentContext ? currentContext() : nullptr;

        return host && (own || host == context);
    }

    ~Implementation()
    {
#ifdef __APPLE__
        if (own) { // with its objects
            CGLReleaseContext( static_cast<CGLContextObj>(context) );

            return;
        }
#endif
        if ( isCurrent() ) { // else they are freed with the host's context
            if ( !copies.empty() ) {
                glDeleteTextures( static_cast<GLsizei>( copies.size() ), copies.data() );
            }
            for (GLuint program : copyPrograms) {
                if (program) {
                    glDeleteProgram(program);
                }
            }
        }
    }
};

OGLContext::OGLContext(std::unique_ptr<Implementation> implementation)
    : _implementation( std::move(implementation) )
{
}

OGLContext::~OGLContext()
{
}

int
OGLContext::version() const
{
    return _implementation->info.version;
}

const std::string&
OGLContext::extensions() const
{
    return _implementation->info.extensions;
}

bool
OGLContext::isCurrent() const
{
    return _implementation->isCurrent();
}

std::unique_ptr<OGLContext>
OGLContext::create(KindEnum kind,
                   int major,
                   int minor,
                   std::string& error)
{
    const int wanted = std::max(major * 10 + minor, kind == eKindCore ? 33 : 21);
    std::unique_ptr<Implementation> result(new Implementation);
    result->kind = kind;
    error = "OpenGL " + versionName(wanted) + (kind == eKindCore ? " or later" : " (not a core profile)") + " is needed, and ";
    result->context = result->currentContext ? result->currentContext() : nullptr;
    if (!result->context) {
        error += "no OpenGL context is current";
    } else {
        if ( !ofxsLoadOpenGLForContext() ) {
            error += "the OpenGL functions could not be loaded";

            return nullptr;
        }
        clearErrors();
        result->info = contextInfo();
        error += "the host's context has OpenGL " + versionName(result->info.version) + (result->info.core ? " (core profile)" : "");
        if (!glBindFramebuffer || !glBlitFramebuffer) {
            error += " without framebuffer objects";

            return nullptr;
        }
    }
    if ( !result->info.canRender(kind, wanted) ) {
#ifdef __APPLE__
        const CGLContextObj core = (kind == eKindCore) ? createCoreContext() : nullptr;
        if (!core) {
            return nullptr;
        }
        result->own = true;
        result->context = core;
        const CurrentContextRestorer restorer;
        if ( CGLSetCurrentContext(core) != kCGLNoError || !ofxsLoadOpenGLForContext() ) {
            return nullptr;
        }
        glClampColor(GL_CLAMP_READ_COLOR, GL_FALSE); // not GL_FIXED_ONLY, for SavedState::restoreCore()
        result->info = contextInfo();
        if ( !result->info.canRender(kind, wanted) ) {
            error += ", and macOS gives " + versionName(result->info.version);

            return nullptr;
        }
#else

        return nullptr;
#endif
    }
    if ( result->currentContext && result->currentContext() ) {
        clearErrors();
    }
    error.clear();

    return std::unique_ptr<OGLContext>( new OGLContext( std::move(result) ) );
}

static const char* const gStackError = "the stack of OpenGL attributes is full";

struct OGLRender::Implementation
{
    OGLContext::Implementation& context;
    bool active = false;
    std::string error;
    bool hostImages = false;
    bool hasOutput = false; // the host's, or that of setOutput()
    int width = 0;
    int height = 0;
    GLint corner[4] = {0, 0, 0, 0}; // of the output, in its framebuffer (GL_VIEWPORT)
    GLuint outputFramebuffer = 0;
    struct Bound
    {
        GLenum target = 0; // 0: no image
        GLuint index = 0;
        bool copy = false;
        bool mipmap = false;
        GLenum alphaChannel = 0; // read as (0,0,0,a) by the swizzle, from this channel
    };
    std::vector<Bound> inputs;
    std::unique_ptr<SavedState> state;
    std::vector<SavedTexture> hostTextures;
#ifdef __APPLE__
    CGLContextObj previous = nullptr;
    bool entered = false;
    GLuint outputTexture = 0;
    std::unique_ptr<TextureFramebuffer> output;
#endif

    explicit Implementation(OGLContext::Implementation& c)
        : context(c)
    {
    }

    ~Implementation()
    {
        leave(); // also if the constructor of the OGLRender throws
    }

    Implementation(const Implementation&) = delete;
    Implementation& operator=(const Implementation&) = delete;

    bool begin(const std::vector<OGLInput>& hostInputs)
    {
        if ( (!context.own || hostImages) && !context.isCurrent() ) {
            error = context.currentContext() ? "another OpenGL context is current" : "no OpenGL context is current";

            return false;
        }
        inputs.resize( hostInputs.size() );
        if (hostImages) {
            glGetIntegerv(GL_VIEWPORT, corner);
        }
#ifdef __APPLE__
        if (context.own) {
            if ( hostImages && !copyFromHost(hostInputs) ) {
                return false;
            }
            previous = CGLGetCurrentContext();
            CGLLockContext( static_cast<CGLContextObj>(context.context) );
            if (CGLSetCurrentContext( static_cast<CGLContextObj>(context.context) ) != kCGLNoError) {
                CGLUnlockContext( static_cast<CGLContextObj>(context.context) );
                error = "the core-profile context could not be made current";

                return false;
            }
            entered = true;
        }
#endif
        state.reset( new SavedState(context.info, context.kind == OGLContext::eKindLegacy) );
        if (!*state) {
            error = gStackError;

            return false;
        }
        glActiveTexture(GL_TEXTURE0);
        context.copies.resize(std::max( context.copies.size(), inputs.size() ), 0);
        if ( !(context.own ? setSharedImages() : setHostTextures(hostInputs)) ) {
            return false;
        }
        if (hostImages) {
            // the copies that this render doesn't need (in the plug-in's context, each image is one)
            for (std::size_t i = 0; i < context.copies.size(); ++i) {
                if ( i >= inputs.size() || !(context.own ? inputs[i].target != 0 : inputs[i].copy) ) {
                    glDeleteTextures(1, &context.copies[i]); // (0 is ignored)
                    context.copies[i] = 0;
                }
            }
            hasOutput = true;
            startOutput();
        }
        const GLenum code = glGetError();
        if (code == GL_INVALID_FRAMEBUFFER_OPERATION) {
            error = "the host's framebuffer is not complete";
        } else if (code != GL_NO_ERROR) {
            error = "OpenGL error " + std::to_string(code);
        }

        return code == GL_NO_ERROR;
    }

    // binds the output, transparent black
    void startOutput()
    {
        bindOutput();
        glScissor(context.own ? 0 : corner[0], context.own ? 0 : corner[1], width, height);
        glEnable(GL_SCISSOR_TEST); // the framebuffer may be larger
        glClearColor(0.f, 0.f, 0.f, 0.f);
        glClear(GL_COLOR_BUFFER_BIT);
        glDisable(GL_SCISSOR_TEST);
    }

    void setOutput(GLuint framebuffer,
                   int w,
                   int h)
    {
        if (active && !hostImages) {
            hasOutput = true;
            outputFramebuffer = framebuffer;
            width = w;
            height = h;
            startOutput();
        }
    }

    // the copies of the inputs, and the output, in the context of the plug-in
    bool setSharedImages()
    {
#ifdef __APPLE__
        for (std::size_t i = 0; i < inputs.size(); ++i) {
            if (inputs[i].target) {
                bindCopy(i);
                if ( !context.sharedInputs[i].copyToTexture() ) {
                    error = copyError( inputName(i), context.sharedInputs[i].width(), context.sharedInputs[i].height() );

                    return false;
                }
                finishCopy(i);
            }
        }
        if (hostImages) {
            if ( !context.sharedOutput.setSize(false, width, height) ) {
                error = copyError("the output", width, height);

                return false;
            }
            outputTexture = context.sharedOutput.createTexture();
            output.reset( new TextureFramebuffer(GL_DRAW_FRAMEBUFFER, GL_TEXTURE_RECTANGLE, outputTexture) );
            outputFramebuffer = output->name();
            if (!*output) {
                error = copyError("the output", width, height);
            }

            return bool(*output);
        }
#endif

        return true;
    }

    static std::string inputName(std::size_t i) { return "input " + std::to_string(i); }

    // the host's textures, or their copies
    bool setHostTextures(const std::vector<OGLInput>& hostInputs)
    {
        outputFramebuffer = static_cast<GLuint>( getInteger(GL_DRAW_FRAMEBUFFER_BINDING) );
        const bool core = (context.kind == OGLContext::eKindCore);
        // all are saved before one is changed: two inputs may have the same texture
        for (const OGLInput& input : hostInputs) {
            if (input.index) {
                glBindTexture(input.target, input.index);
                hostTextures.emplace_back(context.info, input.target, input.index);
            }
        }
        std::size_t saved = 0;
        for (std::size_t i = 0; i < inputs.size(); ++i) {
            const OGLInput& input = hostInputs[i];
            if (!input.index) {
                continue;
            }
            Bound& bound = inputs[i];
            glBindTexture(input.target, input.index);
            const TextureInfo info(input.target);
            if (info.width <= 0 || info.height <= 0) {
                error = copyError(inputName(i), info.width, info.height);

                return false;
            }
            bound.target = input.target;
            bound.index = input.index;
            bound.mipmap = input.mipmap && input.target == GL_TEXTURE_2D;
            const GLenum alphaChannel = ( input.isAlpha && !hostTextures[saved].isSwizzled() ) ? info.alphaChannel() : 0;
            ++saved;
            // the swizzle is the texture's: an input that reads the same one as it is would get it too
            const bool shared = alphaChannel && std::any_of(hostInputs.begin(), hostInputs.end(), [&](const OGLInput& other) {
                return other.index == input.index && !other.isAlpha;
            });
            // code for a core profile gets a GL_TEXTURE_2D
            bound.copy = (core && input.target == GL_TEXTURE_RECTANGLE) || (alphaChannel && !context.info.hasSwizzle) || shared;
            bound.alphaChannel = (bound.copy && !core) ? 0 : alphaChannel; // (that copy is already (0,0,0,a))
            if (bound.copy) {
                bound.mipmap = input.mipmap;
                if ( !copyInContext(i, info) ) {
                    return false;
                }
            } else if (bound.mipmap) {
                glTexParameteri(bound.target, GL_TEXTURE_BASE_LEVEL, 0);
                glTexParameteri(bound.target, GL_TEXTURE_MAX_LEVEL, 1000);
                glGenerateMipmap(bound.target);
            }
        }

        return true;
    }

    // Draws the texture of input i, which is bound, into its copy (see makeCopyProgram()). It is not blitted, since an Alpha
    // texture may not be accepted in a framebuffer.
    bool copyInContext(std::size_t i,
                       const TextureInfo& info)
    {
        const bool legacy = (context.kind == OGLContext::eKindLegacy);
        const GLenum target = inputs[i].target;
        const bool rectangle = (target == GL_TEXTURE_RECTANGLE);
        GLuint& program = context.copyPrograms[rectangle];
        if (!program) {
            program = makeCopyProgram(legacy, rectangle);
        }
        bindCopy(i);
        glTexImage2D(GL_TEXTURE_2D, 0, info.half ? GL_RGBA16F : GL_RGBA32F, info.width, info.height, 0, GL_RGBA, GL_FLOAT, nullptr);
        {
            const TextureFramebuffer framebuffer(GL_DRAW_FRAMEBUFFER, GL_TEXTURE_2D, context.copies[i]);
            if (!framebuffer) {
                error = copyError(inputName(i), info.width, info.height);

                return false;
            }
            glViewport(0, 0, info.width, info.height);
            glUseProgram(program);
            glBindTexture(target, inputs[i].index); // (not the copy, if this is a GL_TEXTURE_2D)
            glTexParameteri(target, GL_TEXTURE_BASE_LEVEL, 0);
            glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            if (legacy) {
                glUniform2f(glGetUniformLocation(program, "size"), rectangle ? 1.f : static_cast<GLfloat>(info.width),
                            rectangle ? 1.f : static_cast<GLfloat>(info.height));
                glUniform1i(glGetUniformLocation(program, "red"), info.redOnly);
                glRectf(-1.f, -1.f, 1.f, 1.f);
            } else {
                glDrawArrays(GL_TRIANGLES, 0, 3);
            }
            bindCopy(i);
            glUseProgram(0);
        }
        finishCopy(i);

        return true;
    }

    void bindCopy(std::size_t i)
    {
        GLuint& copy = context.copies[i];
        if (!copy) {
            glGenTextures(1, &copy);
        }
        glBindTexture(GL_TEXTURE_2D, copy);
    }

    // the copy of input i, which is bound, has its level 0
    void finishCopy(std::size_t i)
    {
        inputs[i].target = GL_TEXTURE_2D;
        inputs[i].index = context.copies[i];
        if (inputs[i].mipmap) {
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 1000); // (0 after an image without mipmaps)
            glGenerateMipmap(GL_TEXTURE_2D);
        }
    }

    unsigned int bindInput(std::size_t i)
    {
        if (i >= inputs.size() || !inputs[i].target) {
            glBindTexture(GL_TEXTURE_2D, 0);
            glBindTexture(GL_TEXTURE_RECTANGLE, 0);

            return 0;
        }
        const Bound& bound = inputs[i];
        glBindTexture(bound.target, bound.index);
        if (bound.target == GL_TEXTURE_2D) {
            glTexParameteri(bound.target, GL_TEXTURE_BASE_LEVEL, 0);
            glTexParameteri(bound.target, GL_TEXTURE_MAX_LEVEL, bound.mipmap ? 1000 : 0);
        }
        if ( bound.alphaChannel || (bound.copy && context.info.hasSwizzle) ) { // (the copies are used again for other images)
            const GLint asAlpha[] = {GL_ZERO, GL_ZERO, GL_ZERO, static_cast<GLint>(bound.alphaChannel)};
            const GLint asIs[] = {GL_RED, GL_GREEN, GL_BLUE, GL_ALPHA};
            glTexParameteriv(bound.target, GL_TEXTURE_SWIZZLE_RGBA, bound.alphaChannel ? asAlpha : asIs);
        }

        return bound.target;
    }

    void bindOutput()
    {
        if (hasOutput) {
            glBindFramebuffer(hostImages ? GL_DRAW_FRAMEBUFFER : GL_FRAMEBUFFER, outputFramebuffer); // (the plug-in's is also read)
            glViewport(context.own ? 0 : corner[0], context.own ? 0 : corner[1], width, height);
        }
    }

#ifdef __APPLE__
    // In the host's context: copies its textures to the shared images.
    bool copyFromHost(const std::vector<OGLInput>& hostInputs)
    {
        if ( !ofxsLoadOpenGLForContext() ) { // (it may not be the context of create())
            error = "the OpenGL functions could not be loaded";

            return false;
        }
        const ContextInfo info = contextInfo();
        if (info.core) { // (the fixed-function pipeline copies)
            error = "another OpenGL context is current, with a core profile";

            return false;
        }
        const SavedState hostState(info, false);
        if (!hostState) {
            error = gStackError;

            return false;
        }
        if ( context.sharedInputs.size() < inputs.size() ) {
            context.sharedInputs.resize( inputs.size() );
        }
        for (std::size_t i = 0; i < context.sharedInputs.size(); ++i) {
            if ( i >= inputs.size() || !hostInputs[i].index ) {
                context.sharedInputs[i].release(); // its memory is not kept for an input that is not used
                continue;
            }
            const OGLInput& input = hostInputs[i];
            glBindTexture(input.target, input.index);
            const TextureInfo texture(input.target);
            const SavedTexture saved(info, input.target, input.index);
            const bool copied = context.sharedInputs[i].copyFromHost(input.target, texture);
            saved.restore();
            if (!copied) {
                error = copyError(inputName(i), texture.width, texture.height);

                return false;
            }
            inputs[i].target = input.target;
            inputs[i].copy = true;
            inputs[i].mipmap = input.mipmap;
            inputs[i].alphaChannel = input.isAlpha ? texture.alphaChannel() : 0;
        }

        return true;
    }
#endif

    // Leaves the context of the plug-in: the host's is current, as it was. Nothing is left to do after the first call.
    void leave()
    {
        if ( !hostTextures.empty() ) {
            glActiveTexture(GL_TEXTURE0); // the textures of this unit are restored after these
        }
        for (const SavedTexture& texture : hostTextures) {
            texture.restore();
        }
        hostTextures.clear();
#ifdef __APPLE__
        output.reset();
        if (outputTexture) {
            glDeleteTextures(1, &outputTexture);
            outputTexture = 0;
        }
#endif
        state.reset();
#ifdef __APPLE__
        if (entered) {
            glFlush(); // before the host's context reads the output
            CGLSetCurrentContext(previous);
            CGLUnlockContext( static_cast<CGLContextObj>(context.context) );
            entered = false;
        }
#endif
        active = false;
    }

    bool finish()
    {
        if (!active) {
            if ( error.empty() ) {
                error = "the render has already ended";
            }

            return false;
        }
        leave();
#ifdef __APPLE__
        if ( context.own && hostImages && !context.sharedOutput.copyToHost(corner[0], corner[1]) ) {
            error = "the output could not be copied to the host's framebuffer";

            return false;
        }
#endif

        return true;
    }

    void start(const std::vector<OGLInput>& hostInputs)
    {
        active = begin(hostInputs);
        if (!active) {
            leave();
        }
        if ( context.currentContext() ) {
            clearErrors();
        }
    }
};

OGLRender::OGLRender(OGLContext& context)
    : _implementation( new Implementation(*context._implementation) )
{
    _implementation->start( std::vector<OGLInput>() );
}

OGLRender::OGLRender(OGLContext& context,
                     int width,
                     int height,
                     const std::vector<OGLInput>& inputs)
    : _implementation( new Implementation(*context._implementation) )
{
    _implementation->hostImages = true;
    _implementation->width = width;
    _implementation->height = height;
    _implementation->start(inputs);
}

OGLRender::~OGLRender()
{
}

OGLRender::operator bool() const
{
    return _implementation->active;
}

const std::string&
OGLRender::error() const
{
    return _implementation->error;
}

unsigned int
OGLRender::bindInput(std::size_t i)
{
    return _implementation->active ? _implementation->bindInput(i) : 0;
}

void
OGLRender::bindOutput()
{
    if (_implementation->active) {
        _implementation->bindOutput();
    }
}

void
OGLRender::setOutput(unsigned int framebuffer,
                     int width,
                     int height)
{
    _implementation->setOutput(framebuffer, width, height);
}

bool
OGLRender::finish()
{
    return _implementation->finish();
}
} // namespace OFX
