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
 * OFX::ofxsPinLibraryOf(), see ofxsPinLibrary.h. In a source file, so that <windows.h> and
 * <dlfcn.h> don't leak into the plug-in's own code (cmake/SupportExt.cmake component PIN_LIBRARY).
 */

#include "ofxsPinLibrary.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace OFX {
bool
ofxsPinLibraryOf([[maybe_unused]] const void* symbol,
                 [[maybe_unused]] const wchar_t* windowsDllName)
{
#ifdef _WIN32
    HMODULE h = nullptr;
    if (windowsDllName) {
        return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, windowsDllName, &h) != 0;
    }

    return symbol &&
           ( GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                static_cast<LPCWSTR>(symbol), &h) != 0 );
#elif defined(RTLD_NOLOAD) && defined(RTLD_NODELETE)
    // the object that holds symbol: one more reference, deliberately never closed, and never unloaded
    Dl_info info;

    return symbol && ( dladdr(symbol, &info) != 0 ) && info.dli_fname && *info.dli_fname &&
           ( dlopen(info.dli_fname, RTLD_LAZY | RTLD_NOLOAD | RTLD_NODELETE) != nullptr );
#else
    return false; // no RTLD_NOLOAD or RTLD_NODELETE (OpenBSD before 7.2)
#endif
}
} // namespace OFX
