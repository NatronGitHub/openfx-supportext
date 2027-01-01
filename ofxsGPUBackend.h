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
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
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
    /// ends a group of launches that fits one launch budget: Metal commits its command buffer, and the next launch
    /// encodes into a new one; on the in-order queues and streams of OpenCL, CUDA, HIP and SYCL, each launch is
    /// already its own command
    virtual void endGroup() = 0;
    /// the render is unwinding (an exception): submit nothing of it where the API allows (Metal, which then commits
    /// nothing of the current group; an enqueued OpenCL command can't be withdrawn)
    virtual void discard() noexcept = 0;
};

/// The operations of a backend that are not per render (Section 6.1): the backends that this build has are in
/// backends(), OpenCL on platforms other than Apple's, Metal on Apple's, and CUDA, HIP and SYCL where their components
/// are built (cmake/SupportExt.cmake: GPU_CUDA, GPU_HIP, GPU_SYCL)
struct BackendOps
{
    GPUApiEnum api;
    const char* name; ///< for the logs and the tests: "OpenCL", "Metal", "CUDA", "HIP", "SYCL"
    /// a backend for one render on the host's queue or stream (null: a CUDA render without a stream)
    std::unique_ptr<Backend> (*open)(void* queue);
    /// polls the submissions of the past renders without waiting, and releases the finished ones; with all (the last
    /// ofxsGPUUnload()), releases every one, finished or not, without waiting for a queue (Section 7)
    void (*retire)(bool all);
    /// releases the buffers kept for reuse (Section 4.3): ofxsGPUPurge(); may wait in the driver
    void (*purge)();
    /// releases the caches (programs, modules, pipelines, pools): the last ofxsGPUUnload(), after retire(true)
    void (*release)();
    /// the number of submissions kept (for the tests)
    std::size_t (*pending)();
    /// keeps a submission that the caller hands over (for the tests: Device::fakeSubmission())
    void (*keep)(void* handle);
    /// the number of program, module or library builds of this process, failed ones included (for the tests)
    unsigned long (*builds)();
};

/// The backends that this build has (above), in the order of GPUApiEnum
const std::vector<const BackendOps*>& backends();
/// The backend of api, or null if this build doesn't have it
const BackendOps* backendOps(GPUApiEnum api);

#ifndef __APPLE__
const BackendOps& openCLOps();
/// for the tests: the bytes of the buffers kept for reuse, the buffers evicted past the cap, the largest total kept
/// since the last purge (not counting the buffers in use), the pools released because an allocation or an enqueue
/// failed for want of memory, and the buffers created
struct OpenCLPoolStats
{
    std::size_t bytes;
    std::size_t evictions;
    std::size_t peakKept;
    std::size_t outOfMemoryPurges;
    std::size_t allocations;
};
OpenCLPoolStats openCLPoolStats();
/// for the tests: the next n buffer allocations fail with CL_MEM_OBJECT_ALLOCATION_FAILURE
void failOpenCLAllocations(int n);
/// for the tests: the next n enqueues (writes and kernel launches) fail with CL_MEM_OBJECT_ALLOCATION_FAILURE
void failOpenCLEnqueues(int n);
/// for the tests: the size of the pool's class of bytes (Section 4.3)
std::size_t openCLSizeClass(std::size_t bytes);
/// the options of every program build (for the tests: they must name no relaxed-math option)
const char* openCLBuildOptions();
#else
const BackendOps& metalOps();
#endif
#ifdef OFXS_GPU_HAVE_CUDA
const BackendOps& cudaOps();
/// for the tests: the next n stream-ordered allocations fail with CUDA_ERROR_OUT_OF_MEMORY
void failCUDAAllocations(int n);
/// for the tests: the next n polls of a render's event, or waits after a kernel of a render without a stream,
/// report CUDA_ERROR_LAUNCH_FAILED
void failCUDAPolls(int n);
/// for the tests: the device memory that the layer's pools hold (Section 6.5)
std::size_t cudaPoolBytes();
/// for the tests: how many events the layer dropped without calling into their context, having found that the host
/// had destroyed or reset it (its id changed)
unsigned long staleCUDAPlaces();
#endif
#ifdef OFXS_GPU_HAVE_HIP
const BackendOps& hipOps();
/// for the tests: the next n stream-ordered allocations fail with hipErrorOutOfMemory
void failHIPAllocations(int n);
/// for the tests: the next n polls of a render's event report hipErrorLaunchFailure
void failHIPPolls(int n);
#endif
#ifdef OFXS_GPU_HAVE_SYCL
const BackendOps& syclOps();
/// for the tests: the next n device allocations fail as malloc_device does for want of memory (a null pointer)
void failSYCLAllocations(int n);
/// for the tests: the bytes of the buffers kept for reuse (Section 4.3)
std::size_t syclPoolBytes();
#endif

/// The number of program, module or library builds of this process, failed ones included, over every backend: for
/// the tests of the caches (one build per device and source, a failure remembered, a rebuild after the last unload)
unsigned long programBuilds();

/// Writes message to the plug-ins' log (stderr) the first time that key is seen: once per device and status
void logOnce(const std::string& key, const std::string& message);
/// Whether logOnce() has seen key (for the tests)
bool loggedOnce(const std::string& key);

/// The submissions of the past renders (an OpenCL render's last event, a Metal command buffer), each holding a
/// reference, under a mutex: the driver never gets a callback, which would be code of the plug-in's binary that it
/// could run after the host unloaded the binary (Section 7). Each GPU render, and the last ofxsGPUUnload(), polls them
/// without waiting: done(s) returns true for a submission that has completed or failed, after logging a failure, and
/// that submission is then released. Every render polls before it adds, so finished submissions never pile up; kMax
/// bounds those that don't finish (a queue that the host never flushes or holds, a hung device) and the renders in
/// flight: past it, add() releases the oldest after a poll, after drop(s) on each (as retire() does with all).
/// Releasing runs no plug-in code, but may wait in the driver
/// (NVIDIA's clReleaseMemObject waits until the buffer's queue has run its queued work, Section 6.3), so the releases
/// happen after the mutex is unlocked, never holding up the other renders.
template <class S>
class Submissions
{
public:
    static constexpr std::size_t kMax = 64;

    template <class Done>
    void add(S s,
             Done done)
    {
        add(std::move(s), done, [](S&) {});
    }

    template <class Done, class Drop>
    void add(S s,
             Done done,
             Drop drop)
    {
        std::deque<S> released; // destroyed after the lock is released
        std::size_t finished = 0;
        {
            std::lock_guard<std::mutex> lock(_mutex);
            _list.push_back( std::move(s) );
            if (_list.size() > kMax) {
                poll(done, &released);
                finished = released.size();
                while (_list.size() > kMax) {
                    released.push_back( std::move( _list.front() ) );
                    _list.pop_front();
                }
            }
        }
        for (std::size_t i = finished; i < released.size(); ++i) {
            drop(released[i]);
        }
    }

    /// polls each submission, and releases those that are done; with all, releases every one, after drop(s) on each
    /// one that isn't done (after the lock is released)
    template <class Done, class Drop>
    void retire(Done done,
                bool all,
                Drop drop)
    {
        std::deque<S> released; // destroyed after the lock is released
        std::size_t finished = 0;
        {
            std::lock_guard<std::mutex> lock(_mutex);
            poll(done, &released);
            finished = released.size();
            if (all) {
                for (S& s : _list) {
                    released.push_back( std::move(s) );
                }
                _list.clear();
            }
        }
        for (std::size_t i = finished; i < released.size(); ++i) {
            drop(released[i]);
        }
    }

    std::size_t size() const
    {
        std::lock_guard<std::mutex> lock(_mutex);

        return _list.size();
    }

private:
    // moves the submissions that are done to *released (with _mutex held)
    template <class Done>
    void poll(Done& done,
              std::deque<S>* released)
    {
        for (auto it = _list.begin(); it != _list.end();) {
            if ( done(*it) ) {
                released->push_back( std::move(*it) );
                it = _list.erase(it);
            } else {
                ++it;
            }
        }
    }

    mutable std::mutex _mutex;
    std::deque<S> _list;
};

/// The submissions of every backend (Submissions above): polled without waiting at the start of each GPU render, and
/// also all released at the last ofxsGPUUnload() (all), which waits for no queue, though the driver may wait in a
/// release
void retireSubmissions(bool all);
/// Keeps a submission of api's backend that the caller hands over: a cl_event whose reference it gives, an object that
/// answers Metal's status and error (an id<MTLCommandBuffer>) turned to void* by __bridge_retained, a CUDA or HIP
/// event. The backends' destructors keep their last submission; the tests also hand over one that failed
void keepSubmission(GPUApiEnum api, void* handle);
/// The number of submissions kept, over every backend (for the tests)
std::size_t pendingSubmissions();

/// The bytes of e, one of source's (its text, or a binary), decompressed (ofxsGPUKernelSource.h); what names them in
/// the error. Throws a GPUError, kOfxStatGPURenderFailed if they are corrupt (logged once) and kOfxStatGPUOutOfMemory
/// without the memory, which no backend remembers: the next render tries again
std::string embeddedBytes(const GPUKernelSource& source, const GPUEmbedded& e, const std::string& what);
/// "#define OFXS_GPU_BACKEND_<backend> 1" followed by the embedded text, for the run-time compilers
std::string sourceWithBackend(const GPUKernelSource& source, const char* backend);
} // namespace GPUDetail
} // namespace OFX

#endif // openfx_supportext_ofxsGPUBackend_h
