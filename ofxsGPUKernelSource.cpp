/* -*- mode: c++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4; -*- */
/* ***** BEGIN LICENSE BLOCK *****
 * This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
 * (C) 2018-2026 The Natron Developers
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
 * The decompression of the embedded kernels (ofxsGPUKernelSource.h, doc/gpu-layer.md, Section 5), by puff
 * (third_party/puff), unmodified. It is compiled here, in an unnamed namespace, so that it defines no symbol: several
 * plug-ins, and hosts, load their own copies of it or of zlib into one process.
 */

#include "ofxsGPUKernelSource.h"

#include <setjmp.h> // before puff.c, which includes it: not in the unnamed namespace

#ifdef _MSC_VER
#pragma warning(push, 0) // among them C4611, setjmp and C++ destructors: puff's frames have none
#endif
namespace {
#include "third_party/puff/puff.c"
}
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace OFX {
namespace GPUDetail {
namespace {
// the CRC-32 of gzip (RFC 1952, Section 8), 4 bits at a time
unsigned int
crc32Of(const std::string& bytes)
{
    static const unsigned int table[16] = {
        0x00000000u, 0x1db71064u, 0x3b6e20c8u, 0x26d930acu, 0x76dc4190u, 0x6b6b51f4u, 0x4db26158u, 0x5005713cu,
        0xedb88320u, 0xf00f9344u, 0xd6d6a3e8u, 0xcb61b38cu, 0x9b64c2b0u, 0x86d3d2d4u, 0xa00ae278u, 0xbdbdf21cu
    };
    unsigned int c = 0xffffffffu;

    for (char b : bytes) {
        c ^= static_cast<unsigned char>(b);
        c = (c >> 4) ^ table[c & 15];
        c = (c >> 4) ^ table[c & 15];
    }

    return ~c;
}

// puff builds the tables of deflate's fixed codes in static variables at the first block that uses them, without a lock:
// an empty block of fixed codes, decoded once before any other, builds them
bool
buildFixedTables()
{
    const unsigned char empty[2] = { 3, 0 };
    unsigned char none = 0;
    unsigned long size = 0, used = sizeof(empty);

    return puff(&none, &size, empty, &used) == 0;
}
} // namespace

bool
decompress(const GPUEmbedded& e,
           std::string* bytes)
{
    static const bool tables = buildFixedTables(); // (by one thread, which the others wait for)

    bytes->assign(e.size, '\0');
    unsigned long size = static_cast<unsigned long>(e.size), used = static_cast<unsigned long>(e.compressedSize);
    const int err = puff(reinterpret_cast<unsigned char*>( &(*bytes)[0] ), &size,
                         reinterpret_cast<const unsigned char*>(e.words), &used);

    return tables && (err == 0) && (size == e.size) && (used == e.compressedSize) && (crc32Of(*bytes) == e.crc32);
}
} // namespace GPUDetail
} // namespace OFX
