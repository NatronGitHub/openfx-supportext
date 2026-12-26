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
 * The interface between ofxsGPU.cpp and the backends of SupportExt's GPU layer (doc/gpu-layer.md, Section 6):
 * internal to the component GPU, not for plug-ins. A backend wraps the host's queue for one render action; the
 * program caches are the backends' own, released at the last ofxsGPUUnload().
 */

#ifndef openfx_supportext_ofxsGPUBackend_h
#define openfx_supportext_ofxsGPUBackend_h

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "ofxsGPU.h"

namespace OFX {
namespace GPUDetail {
/// A backend for one render action. Its methods throw a GPUError; its destructor submits what was launched and
/// releases its buffers, without waiting and without throwing.
class Backend
{
public:
    virtual ~Backend() = default;

    virtual std::string deviceName() const = 0;
    /// the largest buffer the device allocates (CL_DEVICE_MAX_MEM_ALLOC_SIZE, maxBufferLength)
    virtual std::uint64_t maxAllocation() const = 0;
    /// the size of a buffer of the host (CL_MEM_SIZE, length)
    virtual std::uint64_t bufferSize(void* handle) const = 0;
    /// a device buffer owned by the backend, for writes by the kernels
    virtual void* createScratch(std::size_t bytes) = 0;
    /// a read-only device buffer owned by the backend, holding a copy of data
    virtual void* createUpload(const void* data, std::size_t bytes) = 0;
    /// launches kernelName of source over a width by height grid (both > 0), with the parameter block at index 0 and
    /// the buffers at 1, 2... (null for an absent image)
    virtual void launch(const GPUKernelSource& source, const char* kernelName, const void* params, std::size_t paramBytes,
                        const std::vector<void*>& buffers, int width, int height) = 0;
    /// the render is unwinding (an exception): submit nothing of it where the API allows (Metal, which then commits
    /// nothing; an enqueued OpenCL command can't be withdrawn)
    virtual void discard() noexcept = 0;
};

/// The backends that this build has: OpenCL on platforms other than Apple's, Metal on Apple's
#ifndef __APPLE__
std::unique_ptr<Backend> makeOpenCLBackend(void* queue);
void releaseOpenCLCache();
/// the options of every program build (for the tests: they must name no relaxed-math option)
const char* openCLBuildOptions();
#else
std::unique_ptr<Backend> makeMetalBackend(void* queue);
void releaseMetalCache();
#endif

/// The number of program (OpenCL) or library (Metal) builds of this process, failed ones included: for the tests of
/// the cache (one build per device and source, a failure remembered, a rebuild after the last unload)
unsigned long programBuilds();

/// Writes message to the plug-ins' log (stderr) the first time that key is seen: once per device and status
void logOnce(const std::string& key, const std::string& message);

/// "#define OFXS_GPU_BACKEND_<backend> 1" followed by the embedded text, for the run-time compilers
std::string sourceWithBackend(const GPUKernelSource& source, const char* backend);
} // namespace GPUDetail
} // namespace OFX

#endif // openfx_supportext_ofxsGPUBackend_h
