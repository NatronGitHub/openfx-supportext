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
 * What supportext_gpu_kernels() embeds in a plug-in (cmake/SupportExt.cmake, doc/gpu-layer.md, Section 5): the types of
 * the generated sources, which ofxsGPU.h includes, and the decompression of what they hold, which the backends use at
 * a program's first build or load. It includes no OFX header, since the generated sources include nothing else.
 */

#ifndef openfx_supportext_ofxsGPUKernelSource_h
#define openfx_supportext_ofxsGPUKernelSource_h

#include <cstddef>
#include <string>

namespace OFX {
/// Bytes embedded compressed (Section 5): a raw deflate stream (RFC 1951) of compressedSize bytes, in little-endian
/// words; the size of the bytes it decompresses to, and their CRC-32 (RFC 1952). Null and 0 for none
struct GPUEmbedded
{
    const unsigned long long* words;
    std::size_t compressedSize;
    std::size_t size;
    unsigned int crc32;
};

/// A SYCL kernel of a kernel source (the component GPU_SYCL, Section 6.7): its name, and the function that submits it
/// on an in-order sycl::queue* over width by height, with args the device copy of the parameter block and the
/// buffers, writing its sycl::event to *event; it returns 0, or 1 if nArgs is not the kernel's number of pointers
struct GPUSYCLKernel
{
    const char* name;
    int (*submit)(void* queue, void* const* args, unsigned int nArgs, int width, int height, void* event);
};

/// The SYCL kernels of a kernel source, compiled with the plug-in by the SYCL compiler (Section 6.7)
struct GPUSYCLKernels
{
    const GPUSYCLKernel* kernels;
    unsigned int count;
};

/// The binaries of a kernel source for the backends that compile ahead of time (Sections 5, 6.5 to 6.7), null where the
/// target doesn't build them
struct GPUKernelBinaries
{
    GPUEmbedded cuda; ///< the component GPU_CUDA: clang's PTX, or nvcc's fat binary with SUPPORTEXT_USE_NVCC
    GPUEmbedded hip; ///< the component GPU_HIP: hipcc's code object bundle (AMD), or nvcc's fat binary (NVIDIA)
    const GPUSYCLKernels* sycl; ///< the component GPU_SYCL: the kernels' submissions, or null
};

/// A kernel source embedded by supportext_gpu_kernels() (Section 5): the text with its includes inlined, the SHA-256
/// of the text in hexadecimal, which keys the program caches, and the binaries built from it ahead of time (null: none)
struct GPUKernelSource
{
    GPUEmbedded text;
    const char* sha256;
    const GPUKernelBinaries* binaries;
};

/// Declares OFX::GPUKernels::name, embedded by supportext_gpu_kernels(<target> name SOURCES ...); at global scope
#define OFXS_GPU_DECLARE_KERNELS(name) \
    namespace OFX { namespace GPUKernels { extern const ::OFX::GPUKernelSource name; } }

namespace GPUDetail {
/// Decompresses e into bytes, whose c_str() then ends in a NUL, as PTX text needs. Returns false if e is corrupt, that
/// is, unless its stream decodes to e.size bytes of that CRC-32 and ends at its own size: bytes are then undefined.
/// Throws std::bad_alloc or std::length_error without the memory. Any number of threads may call it at once
bool decompress(const GPUEmbedded& e, std::string* bytes);
} // namespace GPUDetail
} // namespace OFX

#endif // openfx_supportext_ofxsGPUKernelSource_h
