/* -*- mode: c++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4; -*- */
/* ***** BEGIN LICENSE BLOCK *****
 * This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
 * (C) 2018-2026 The Natron Developers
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

/*
 * Keep a shared library loaded after the plug-in that uses it is unloaded: OFX::ofxsPinLibraryOf().
 *
 * When the host unloads (dlcloses, FreeLibrary) a plug-in binary, the shared libraries that only
 * this binary used are unloaded with it. If such a library started threads that are still in its
 * code (an OpenMP runtime's pool, a "[pango] fontconfig" thread of libpangoft2), the host then
 * crashes. Pinning the library keeps it loaded until the process exits; the plug-in binary itself
 * still unloads, unless it is the binary that gets pinned (below).
 * - ELF systems (Linux, the BSDs) and macOS: dladdr(symbol) gives the object that holds symbol,
 *   which dlopen(RTLD_LAZY | RTLD_NOLOAD | RTLD_NODELETE) opens once more and marks as never
 *   unloaded; the handle is deliberately never closed. If the library is linked statically, that
 *   object is the plug-in binary, which is then never unloaded. Systems without RTLD_NOLOAD or
 *   RTLD_NODELETE (OpenBSD before 7.2): nothing is pinned, and the function returns false.
 * - Windows: GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN) of the DLL named windowsDllName
 *   (e.g. L"libpangoft2-1.0-0.dll"), symbol being then ignored, or, if windowsDllName is null, with
 *   GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, of the module that holds symbol. When the caller's
 *   declaration of a function of another DLL has no dllimport (usual with MinGW; with any compiler
 *   when the library's headers don't declare it), the address of that function is an import thunk
 *   inside the plug-in binary, which would be pinned instead of the library: give the DLL's name then.
 * Each call is independent and keeps no state (calling it again takes one more reference, which is
 * harmless); callers usually call it once per binary, from a function-local static, and warn when it
 * returns false. Whether a platform needs the pin is the caller's decision: ofxsPinOpenMPRuntime()
 * (ofxsThreadSuite.h) doesn't call it on macOS, whose libomp joins its threads when it is unloaded.
 * The code is in ofxsPinLibrary.cpp (cmake/SupportExt.cmake component PIN_LIBRARY, which links
 * ${CMAKE_DL_LIBS}), so that <windows.h> and <dlfcn.h> don't leak into the includer.
 */

#ifndef openfx_supportext_ofxsPinLibrary_h
#define openfx_supportext_ofxsPinLibrary_h

namespace OFX {
/// Keep the shared library that holds symbol (on Windows: the DLL named windowsDllName, if it is
/// not null, and symbol is then ignored) loaded until the process exits (see above). symbol is the
/// address of a function or an object of that library, e.g.
/// reinterpret_cast<const void*>(&pango_fc_font_map_set_config). Returns true if the library is
/// pinned, false if it could not be (a null symbol without a DLL name, a library that is not
/// loaded, or a system without RTLD_NOLOAD or RTLD_NODELETE); prints nothing.
bool ofxsPinLibraryOf(const void* symbol, const wchar_t* windowsDllName = nullptr);
}

#endif // openfx_supportext_ofxsPinLibrary_h
