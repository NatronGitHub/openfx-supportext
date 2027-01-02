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

#ifndef openfx_supportext_ofxsOGLRender_h
#define openfx_supportext_ofxsOGLRender_h

/*
 * OpenGL renders of a plug-in in the kind of context that its shaders are written for, the same code on every system.
 *
 * The plug-in asks for OpenGL 2.1, or for a core profile of some version, and writes its code for that kind only. The
 * render is in the host's context if it can do that, else, on macOS, in a core-profile context of the OGLContext, and
 * the images then go from one context to the other in GPU memory. The plug-in doesn't see which.
 *
 *   // once for each context of the host (contextAttached, or the first render)
 *   std::string error;
 *   context = OFX::OGLContext::create(OFX::OGLContext::eKindCore, 3, 3, error);
 *   if (!context) { show error, or fall back }
 *
 *   // a render; input is an OFX::Texture of the host
 *   std::vector<OFX::OGLInput> inputs(1);
 *   inputs[0].target = input->getTarget();
 *   inputs[0].index = input->getIndex();
 *   inputs[0].isAlpha = (input->getPixelComponents() == OFX::ePixelComponentAlpha);
 *   OFX::OGLRender render(*context, width, height, inputs);
 *   if (!render) { fail, with render.error() }
 *   glActiveTexture(GL_TEXTURE0);
 *   render.bindInput(0);             // then set its filter and wrap modes
 *   glUseProgram(program);           // made in an earlier OGLRender
 *   glDrawArrays(GL_TRIANGLES, 0, 3);
 *   if ( !render.finish() ) { fail, with render.error() } // the host's context is current, in the state that it had
 *
 * - Errors: nothing throws but std::bad_alloc. Each failure leaves the host's context as it was. The functions clear the
 *   OpenGL errors, the earlier ones included.
 * - Objects: what the plug-in makes in an OGLRender (programs, textures, framebuffers) lives from one to the next with the
 *   same OGLContext, also if renders in other threads come between. It is deleted in an OGLRender, and what serves for one
 *   render only, before its finish(): after it, the host's context is current, where the same names may be objects of the
 *   host. An OGLRender can have any number of passes, in framebuffers of the plug-in too: bindOutput() binds the output again.
 * - Output: it is transparent black when a render starts, so that blending, or a pixel that isn't drawn, gives the same on
 *   every system.
 * - Abandoned renders (no finish()): what was drawn in the plug-in's own textures stays, and the output isn't copied. If the
 *   render is in the host's context, the host's framebuffer has what was drawn in the output, or is cleared there.
 * - Position: gl_FragCoord starts at the corner of the viewport that the constructor and bindOutput() set (GL_VIEWPORT), which
 *   is (0,0) in most hosts, and not at that of the image.
 * - The host: don't call it between the constructor of an OGLRender and its finish() or its end, whose context may not be
 *   the host's. (A long render can't ask abort() there.)
 * - Threads: one OGLRender at a time uses an OGLContext.
 * - OpenGL functions: include glad.h, on every system. create() loads those of the context (ofxsLoadOpenGLForContext(), whose
 *   limits are in ofxsOGLUtilities.h), up to OpenGL 3.3. A plug-in that has its own loader can use it instead. Don't use
 *   GL_GPU (ofxsOGLFunctions.h): it keeps the functions of its first use.
 * - OSMesa: not for it. Its context is the plug-in's own, so there is no state of a host to restore.
 *
 * In an OGLRender, as in a new context, nothing is enabled that changes a draw, all the channels are written, polygons are
 * filled, no program, buffer or sampler object is bound, the pixels are uploaded and read as they are (no scale, bias, map
 * or clamp, and GL_PACK_ALIGNMENT and GL_UNPACK_ALIGNMENT are 1; but on Linux and Windows, the host's glClampColor() stays
 * before OpenGL 3.0), the clear color is transparent black, and the matrices are the identity (eKindLegacy, and the texture
 * matrix of unit 0 only). No vertex array of the host is enabled. For eKindLegacy, the default
 * vertex array object is bound, so that glVertexPointer() and glVertexAttribPointer() accept client memory; for eKindCore, a
 * new one, deleted at the end. Other values, such as the blend function, may be the host's.
 *
 * What is restored at the end:
 * - in an OpenGL 2.1 or compatibility context, the attributes of glPushAttrib();
 * - in a core-profile one: the capabilities, blending, depth, stencil, masks, polygon, viewport, scissor and clear values. The
 *   blend functions are those of draw buffer 0 for all of them;
 * - in both: the pixel storage modes, the textures (1D, 2D, 3D, rectangle, cube) of the first 16 units, the program, the
 *   framebuffers, the vertex arrays, the array, element and pixel buffers, the samplers of the first 16 units, the matrices
 *   above, and the parameters that bindInput() lists.
 * The plug-in restores anything else itself. A program that the host has deleted while it was bound is lost: OpenGL frees it
 * as soon as another one is bound.
 */

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace OFX {
/** @brief A context that renders what a plug-in asks for: the host's, or a core-profile one on macOS. */
class OGLContext
{
public:
    enum KindEnum
    {
        eKindLegacy, ///< OpenGL 2.1 and GLSL 1.20, with the fixed-function pipeline
        eKindCore    ///< for code written for a core profile; the context may have a compatibility profile
    };

    /** @brief In the host's context, or none for renders in memory: a context of this kind, and of this version or later
        (at least 2.1 or 3.3). Null if there is none, and error says why, with the version found. Nothing is changed.
        Make one for each context of the host. Destroy it with that context current (contextDetached), and before the plug-in
        is unloaded. */
    static std::unique_ptr<OGLContext> create(KindEnum kind, int major, int minor, std::string& error);

    /** @brief Frees the context, if it is not the host's, with all its objects, the plug-in's included, whatever context is
        current. In the host's context, it deletes its own objects (the copies of inputs) if that one is current. Else it
        calls no OpenGL function, and they stay until the host's context is destroyed; so do the plug-in's. */
    ~OGLContext();

    OGLContext(const OGLContext&) = delete;
    OGLContext& operator=(const OGLContext&) = delete;

    /** @brief Whether the host's current context is the one of create(), or any one if the renders are in a context of the
        OGLContext (macOS). If not, the host has changed it: an OGLRender with the host's images fails, and another OGLContext
        is needed. False if no context is current. On macOS, it is also true if the host has changed to a core profile, and the
        render then fails. It costs next to nothing, and changes nothing. */
    bool isCurrent() const;

    /** @brief Of OpenGL: 21 for 2.1, 41 for 4.1. */
    int version() const;

    /** @brief The names of its extensions, each followed by a space. */
    const std::string& extensions() const;

private:
    friend class OGLRender;
    struct Implementation;
    explicit OGLContext(std::unique_ptr<Implementation> implementation);
    const std::unique_ptr<Implementation> _implementation;
};

/** @brief A texture of the host (OFX::Texture). */
struct OGLInput
{
    unsigned int target = 0; ///< GL_TEXTURE_2D or GL_TEXTURE_RECTANGLE
    unsigned int index = 0; ///< 0 if there is no image
    bool isAlpha = false; ///< an Alpha image: it is read as (0,0,0,a), also if the host's texture is a red or an RGBA one
    bool mipmap = false; ///< make its mipmaps (ignored for a GL_TEXTURE_RECTANGLE with eKindLegacy, which can't have any)
};

/** @brief One render. Its context is current, in the state above, from the constructor to finish() or the end. */
class OGLRender
{
public:
    /** @brief Without the images of the host: a render in memory, whose textures and framebuffer are the plug-in's, or only
        to make or delete objects. */
    explicit OGLRender(OGLContext& context);

    /** @brief For an OpenGL render of the host, in its context: the output, in its framebuffer and at the corner of its
        viewport, has this size, and is bound. */
    OGLRender(OGLContext& context, int width, int height, const std::vector<OGLInput>& inputs);

    /** @brief Without finish(): abandons the render. */
    ~OGLRender();

    /** @brief False on a failure: the host's context is then current. */
    explicit operator bool() const;

    /** @brief Why the constructor or finish() failed, for a message to the user; empty if they didn't. */
    const std::string& error() const;

    /** @brief Binds inputs[i] to the active texture unit, and returns its target: GL_TEXTURE_2D for a copy and for eKindCore,
        else that of the host's texture. If there is no image, it returns 0 and binds texture 0, which shaders read as
        (0,0,0,1), unless the host has given it an image; don't set its parameters, which are the host's. In a render that has
        failed or ended, it returns 0 and does nothing.

        The filters, the wrap modes and the anisotropy are for the plug-in to set. They belong to the texture: an image that
        two inputs share has only one of each. If this is the host's texture, they are restored at the end, with the levels
        and the swizzle. Mipmaps are made in it too: the host's texture keeps these levels, which its restored parameters
        don't use. A copy is made only for the core-profile context of macOS, if a rectangle texture is for eKindCore, or if
        a red or an RGBA texture must be read as Alpha in a context without texture swizzles (OpenGL 2.1 on macOS), or while
        another input reads the same texture as it is. The copy of an 8-bit texture has half floats, and that of a 16-bit
        one 32-bit floats: when it is filtered, the result may differ from that of the host's texture, by up to 1/255 or
        1/65535 in the renders that were compared. */
    unsigned int bindInput(std::size_t i);

    /** @brief In a render in memory: the output is this framebuffer of the plug-in, of this size. It is bound, and cleared to
        transparent black. bindOutput() then works as in a render of the host's images. If it is not complete, only
        glGetError() says so. */
    void setOutput(unsigned int framebuffer, int width, int height);

    /** @brief Binds the framebuffer of the output, and sets its viewport, after passes in other ones. Does nothing in a render
        in memory without setOutput(), or in one that has failed or ended. */
    void bindOutput();

    /** @brief Ends the render: the output is in the host's framebuffer, and the host's context is current and restored.
        False if the output could not be copied there. */
    bool finish();

    OGLRender(const OGLRender&) = delete;
    OGLRender& operator=(const OGLRender&) = delete;

private:
    struct Implementation;
    const std::unique_ptr<Implementation> _implementation;
};
} // namespace OFX

#endif // openfx_supportext_ofxsOGLRender_h
