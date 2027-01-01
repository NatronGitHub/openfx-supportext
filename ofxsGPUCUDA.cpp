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
 * The CUDA backend of SupportExt's GPU layer (doc/gpu-layer.md, Section 6.5): the component GPU_CUDA. The driver is
 * loaded at run time (ofxsGPUCUDAAPI.h), the kernels come compiled ahead of time (PTX by clang, which the driver
 * compiles at the first load, or, in private builds, a fat binary by nvcc), and the host flow is the CUDA family's
 * (ofxsGPUCUDAFamily.h), over the adapter below. Not for plug-ins.
 */

#include "ofxsGPUCUDAAPI.h"

#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <string>

#include "ofxsGPUCUDAFamily.h"
#include "ofxsGPUPool.h"

// LoadLibraryExW, GetProcAddress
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
namespace GPUCUDA {
namespace {
void*
symbol(void* lib,
       const char* name)
{
#ifdef _WIN32
    return reinterpret_cast<void*>( GetProcAddress(static_cast<HMODULE>(lib), name) );
#else
    return dlsym(lib, name);
#endif
}

template <class F>
bool
lookUp(void* lib,
       const char* name,
       F* f)
{
    *f = reinterpret_cast<F>( symbol(lib, name) );

    return *f != nullptr;
}

const Functions*
loadFunctions()
{
#ifdef _WIN32
    // the system's driver only, never a library next to the host's executable (Section 6.2)
    void* lib = reinterpret_cast<void*>( LoadLibraryExW(L"nvcuda.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) );
#else
    void* lib = dlopen("libcuda.so.1", RTLD_NOW | RTLD_LOCAL); // the driver, that the host loaded
#endif
    if (!lib) {
        return nullptr;
    }
    static Functions f;
    // the _v2 names are the current ABI of the functions whose first version took 32-bit sizes or pointers (the
    // driver's cuda.h maps the plain names to them)
    const bool ok =
        lookUp(lib, "cuInit", &f.init) && lookUp(lib, "cuDriverGetVersion", &f.driverGetVersion) &&
        lookUp(lib, "cuGetErrorName", &f.getErrorName) && lookUp(lib, "cuDeviceGet", &f.deviceGet) &&
        lookUp(lib, "cuDeviceGetName", &f.deviceGetName) && lookUp(lib, "cuDeviceGetAttribute", &f.deviceGetAttribute) &&
        lookUp(lib, "cuDeviceTotalMem_v2", &f.deviceTotalMem) && lookUp(lib, "cuCtxGetCurrent", &f.ctxGetCurrent) &&
        lookUp(lib, "cuCtxPushCurrent_v2", &f.ctxPushCurrent) && lookUp(lib, "cuCtxPopCurrent_v2", &f.ctxPopCurrent) &&
        lookUp(lib, "cuCtxGetDevice", &f.ctxGetDevice) && lookUp(lib, "cuCtxGetId", &f.ctxGetId) &&
        lookUp(lib, "cuStreamGetCtx", &f.streamGetCtx) && lookUp(lib, "cuStreamSynchronize", &f.streamSynchronize) &&
        lookUp(lib, "cuMemGetAddressRange_v2", &f.memGetAddressRange) &&
        lookUp(lib, "cuMemPoolCreate", &f.memPoolCreate) &&
        lookUp(lib, "cuMemPoolSetAttribute", &f.memPoolSetAttribute) &&
        lookUp(lib, "cuMemPoolGetAttribute", &f.memPoolGetAttribute) && lookUp(lib, "cuMemPoolTrimTo", &f.memPoolTrimTo) &&
        lookUp(lib, "cuMemAllocFromPoolAsync", &f.memAllocFromPoolAsync) && lookUp(lib, "cuMemFreeAsync", &f.memFreeAsync) &&
        lookUp(lib, "cuModuleLoadData", &f.moduleLoadData) && lookUp(lib, "cuModuleUnload", &f.moduleUnload) &&
        lookUp(lib, "cuModuleGetFunction", &f.moduleGetFunction) &&
        lookUp(lib, "cuOccupancyMaxPotentialBlockSize", &f.occupancyMaxPotentialBlockSize) &&
        lookUp(lib, "cuLaunchKernel", &f.launchKernel) && lookUp(lib, "cuEventCreate", &f.eventCreate) &&
        lookUp(lib, "cuEventRecord", &f.eventRecord) && lookUp(lib, "cuEventQuery", &f.eventQuery) &&
        lookUp(lib, "cuEventDestroy_v2", &f.eventDestroy);
    if ( !ok || (f.init(0) != CUDA_SUCCESS) ) {
        return nullptr; // (the library stays loaded)
    }

    return &f;
}
} // namespace

const Functions*
functions()
{
    static const Functions* f = loadFunctions(); // (thread-safe: C++11 static initialization)

    return f;
}
} // namespace GPUCUDA

namespace GPUDetail {
namespace {
using namespace GPUCUDA;

const Functions&
cu()
{
    return *functions(); // (only after CUDAAdapter::load())
}

// the layer's memory pools, one per device, from which its stream-ordered allocations come (Section 6.5). The device's
// default pool gives freed memory back to the system at the next synchronization, and each render then maps its scratch
// buffers again, about 4 ms for one of 4K; its threshold is the host's to set, so the layer has pools of its own, whose
// release threshold is the other backends' bound (poolCap()). A pool belongs to the device: it outlives the contexts
class Pools
{
public:
    // an allocation on the stream, from the device's pool
    CUresult allocate(CUdevice device,
                      CUdeviceptr* p,
                      std::size_t bytes,
                      CUstream s)
    {
        CUmemoryPool pool = nullptr;
        {
            std::lock_guard<std::mutex> lock(_mutex);
            Pool& e = _pools[device];
            if (!e.pool) {
                const CUresult err = create(device, &e.pool);
                if (err != CUDA_SUCCESS) {
                    return err;
                }
            }
            pool = e.pool;
        }

        return cu().memAllocFromPoolAsync(p, bytes, pool, s); // (a pool is never destroyed)
    }

    // at the end of a render, before its frees: what the device's pool keeps past the next synchronization
    void keep(CUdevice device,
              std::size_t workingSet,
              std::uint64_t deviceMemory)
    {
        std::lock_guard<std::mutex> lock(_mutex);
        Pool& e = _pools[device];
        if (e.pool && (workingSet > e.largestSet) ) {
            e.largestSet = workingSet;
            std::uint64_t cap = poolCap(workingSet, deviceMemory);
            cu().memPoolSetAttribute(e.pool, CU_MEMPOOL_ATTR_RELEASE_THRESHOLD, &cap);
        }
    }

    // gives the free memory back to the system, without waiting: what the driver knows to be free now, and the rest,
    // such as a render's that no synchronization has followed, at the next one. The last unload does no more, and a pool
    // is never destroyed: the process was seen to crash in cuMemPoolDestroy, called while frees were still queued, at
    // the second load of a plug-in binary (functional_gpu_unload_cuda, driver 580.196.11, on two GPUs; no smaller case
    // reproduced it). The cost is one empty pool per device for each binary that the process unloads; the same binary
    // uses its pool again if it stays loaded
    void trim()
    {
        std::lock_guard<std::mutex> lock(_mutex);
        for (auto& e : _pools) {
            if (e.second.pool) {
                std::uint64_t none = 0;
                cu().memPoolSetAttribute(e.second.pool, CU_MEMPOOL_ATTR_RELEASE_THRESHOLD, &none);
                cu().memPoolTrimTo(e.second.pool, 0);
            }
            e.second.largestSet = 0; // (the next render sets the threshold anew)
        }
    }

    // the memory that the pools hold, in use or not (for the tests)
    std::size_t bytes()
    {
        std::lock_guard<std::mutex> lock(_mutex);
        std::size_t n = 0;
        for (auto& e : _pools) {
            std::uint64_t v = 0;
            if ( e.second.pool && (cu().memPoolGetAttribute(e.second.pool, CU_MEMPOOL_ATTR_RESERVED_MEM_CURRENT, &v) == CUDA_SUCCESS) ) {
                n += static_cast<std::size_t>(v);
            }
        }

        return n;
    }

private:
    struct Pool
    {
        CUmemoryPool pool = nullptr;
        std::size_t largestSet = 0;
    };

    static CUresult create(CUdevice device,
                           CUmemoryPool* pool)
    {
        CUmemPoolProps props = {};
        props.allocType = CU_MEM_ALLOCATION_TYPE_PINNED;
        props.locationType = CU_MEM_LOCATION_TYPE_DEVICE;
        props.locationId = device;

        return cu().memPoolCreate(pool, &props);
    }

    std::mutex _mutex;
    std::map<CUdevice, Pool> _pools;
};

Pools&
pools()
{
    static auto* p = new Pools; // never destroyed: emptied at the last ofxsGPUUnload()

    return *p;
}

// the CUDA side of the family's adapter (ofxsGPUCUDAFamily.h): work goes to a context
struct CUDAAdapter
{
    static constexpr GPUApiEnum kApi = GPUApiEnum::eGPUApiCUDA;
    static constexpr const char* kName = "CUDA";
    static constexpr const char* kKey = "cuda";
    // a host that doesn't support streams: OFX's "the plug-in SHOULD ensure that any asynchronous operations it
    // enqueues have completed before returning from the render action" (ofxGPURender.h, kOfxImageEffectPropCudaStream)
    static constexpr bool kAllowsNoStream = true;
    static constexpr bool kModuleReadsImage = false; // cuModuleLoadData compiles or copies it before it returns
    static constexpr int kNotReady = CUDA_ERROR_NOT_READY;
    static constexpr int kOutOfMemory = CUDA_ERROR_OUT_OF_MEMORY;
    static constexpr int kLaunchFailed = CUDA_ERROR_LAUNCH_FAILED;

    struct Place
    {
        CUcontext context = nullptr;
        CUdevice device = 0;
        unsigned long long id = 0; // cuCtxGetId: unique over the process's life, unlike a CUcontext's address
    };
    using Stream = CUstream;
    using Module = CUmodule;
    using Function = CUfunction;
    using Event = CUevent;

    // the number of events that the layer dropped without a call, after Scope had refused their place because the
    // host had destroyed or reset its context (for the tests: staleCUDAPlaces())
    static std::atomic<unsigned long>& stalePlaces()
    {
        static std::atomic<unsigned long> n(0);

        return n;
    }

    // the place's context made current on this thread for the scope's life, the caller's restored after. A place
    // whose id is known (any but placeOf()'s own) is entered only if its context still has that id: OFX doesn't say
    // how long a host's context lives, and pushing a context that the host has destroyed returns CUDA_SUCCESS but
    // corrupts the driver's state, while cuCtxGetId fails on it (CUDA_ERROR_CONTEXT_IS_DESTROYED), and gives another
    // id for a context reset or created anew at the same address. The events and modules of such a place are dropped
    // without a call: the driver released them with their context (doc/gpu-layer.md, Section 6.5, "Context")
    class Scope
    {
    public:
        explicit Scope(const Place& p)
            : _status( enter(p) )
        {
        }

        ~Scope()
        {
            if (_status == CUDA_SUCCESS) {
                CUcontext c = nullptr;
                cu().ctxPopCurrent(&c);
            }
        }

        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;

        bool ok() const { return _status == CUDA_SUCCESS; }
        int status() const { return _status; }

    private:
        static CUresult enter(const Place& p)
        {
            if (!p.context) {
                return CUDA_ERROR_INVALID_CONTEXT;
            }
            if (p.id != 0) {
                unsigned long long id = 0;
                if ( (cu().ctxGetId(p.context, &id) != CUDA_SUCCESS) || (id != p.id) ) {
                    return CUDA_ERROR_CONTEXT_IS_DESTROYED;
                }
            }

            return cu().ctxPushCurrent(p.context);
        }

        CUresult _status;
    };

    // an event dropped without a call, after Scope refused its place with status
    static void dropped(int status) noexcept
    {
        if (status == CUDA_ERROR_CONTEXT_IS_DESTROYED) {
            ++stalePlaces();
        }
    }

    static bool load() { return functions() != nullptr; }

    static std::string errorName(int err)
    {
        const char* s = nullptr;
        if ( functions() && (cu().getErrorName(err, &s) == CUDA_SUCCESS) && s ) {
            return s;
        }

        return std::to_string(err);
    }

    static bool isOutOfMemory(int err) { return err == CUDA_ERROR_OUT_OF_MEMORY; }

    static std::string driverDescription()
    {
        int v = 0;
        cu().driverGetVersion(&v);

        return "CUDA driver " + std::to_string(v / 1000) + "." + std::to_string( (v % 1000) / 10 );
    }

    // the host's stream, or the legacy default stream when the host gave none
    static Stream streamOf(void* stream) { return stream ? static_cast<CUstream>(stream) : legacyStream(); }

    // the context of the host's stream, or the current context when the host gave no stream
    static int placeOf(void* stream,
                       Place* p)
    {
        CUresult err = stream ? cu().streamGetCtx(static_cast<CUstream>(stream), &p->context) : cu().ctxGetCurrent(&p->context);
        if (err != CUDA_SUCCESS) {
            return err;
        }
        if (!p->context) {
            return CUDA_ERROR_INVALID_CONTEXT;
        }
        Scope scope(*p);
        if ( !scope.ok() ) {
            return scope.status();
        }
        err = cu().ctxGetDevice(&p->device);
        if (err == CUDA_SUCCESS) {
            err = cu().ctxGetId(p->context, &p->id);
        }

        return err;
    }

    static std::uint64_t deviceId(const Place& p) { return static_cast<std::uint64_t>(p.device); }
    static std::uint64_t placeId(const Place& p) { return p.id; }

    static int attribute(const Place& p,
                         int a)
    {
        int v = 0;

        return (cu().deviceGetAttribute(&v, a, p.device) == CUDA_SUCCESS) ? v : 0;
    }

    static std::string deviceName(const Place& p)
    {
        char name[256] = {};
        if (cu().deviceGetName(name, sizeof(name) - 1, p.device) != CUDA_SUCCESS) {
            return "CUDA device " + std::to_string(p.device);
        }

        return name;
    }

    static std::string deviceArch(const Place& p)
    {
        return "sm_" + std::to_string( attribute(p, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR) ) +
               std::to_string( attribute(p, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR) );
    }

    // stream-ordered allocation (CUDA 11.2) and unified addressing, so that an image's pointer finds its allocation
    static bool deviceUsable(const Place& p,
                             std::string* why)
    {
        if (attribute(p, CU_DEVICE_ATTRIBUTE_MEMORY_POOLS_SUPPORTED) == 0) {
            *why = "no stream-ordered allocation (CU_DEVICE_ATTRIBUTE_MEMORY_POOLS_SUPPORTED)";

            return false;
        }
        if (attribute(p, CU_DEVICE_ATTRIBUTE_UNIFIED_ADDRESSING) == 0) {
            *why = "no unified addressing";

            return false;
        }

        return true;
    }

    static std::uint64_t totalMemory(const Place& p)
    {
        std::size_t bytes = 0;

        return (cu().deviceTotalMem(&bytes, p.device) == CUDA_SUCCESS) ? bytes : 0;
    }

    static int warpSize(const Place& p)
    {
        const int w = attribute(p, CU_DEVICE_ATTRIBUTE_WARP_SIZE);

        return (w > 0) ? w : 32;
    }

    static int addressRange(std::uint64_t ptr,
                            std::uint64_t* base,
                            std::size_t* size)
    {
        CUdeviceptr b = 0;
        const CUresult err = cu().memGetAddressRange(&b, size, ptr);
        *base = b;

        return err;
    }

    static int mallocAsync(const Place& place,
                           std::uint64_t* p,
                           std::size_t bytes,
                           Stream s)
    {
        CUdeviceptr d = 0;
        const CUresult err = pools().allocate(place.device, &d, bytes, s);
        *p = d;

        return err;
    }

    static void freeAsync(std::uint64_t p,
                          Stream s) noexcept { cu().memFreeAsync(p, s); }

    static void keepMemory(const Place& p,
                           std::size_t workingSet,
                           std::uint64_t deviceMemory) { pools().keep(p.device, workingSet, deviceMemory); }

    static void trimMemory() { pools().trim(); }

    static int streamSynchronize(Stream s) { return cu().streamSynchronize(s); }

    static const GPUEmbedded& binaryOf(const GPUKernelBinaries& b) { return b.cuda; }

    static int moduleLoad(Module* m,
                          const void* image) { return cu().moduleLoadData(m, image); }

    static void moduleUnload(Module m) noexcept { cu().moduleUnload(m); }

    static int moduleGetFunction(Function* f,
                                 Module m,
                                 const char* name) { return cu().moduleGetFunction(f, m, name); }

    static int occupancyBlockSize(Function f,
                                  int* block)
    {
        int minGrid = 0;

        return cu().occupancyMaxPotentialBlockSize(&minGrid, block, f, nullptr, 0, 0);
    }

    static int launch(Function f,
                      unsigned int gx,
                      unsigned int gy,
                      unsigned int bx,
                      unsigned int by,
                      Stream s,
                      void** args,
                      unsigned int sharedBytes)
    {
        return cu().launchKernel(f, gx, gy, 1, bx, by, 1, sharedBytes, s, args, nullptr);
    }

    static int eventCreate(Event* e) { return cu().eventCreate(e, CU_EVENT_DISABLE_TIMING); }
    static int eventRecord(Event e,
                           Stream s) { return cu().eventRecord(e, s); }
    static int eventQuery(Event e) { return cu().eventQuery(e); }
    static void eventDestroy(Event e) noexcept { cu().eventDestroy(e); }
};

using CUDA = CUDAFamily::Family<CUDAAdapter>;
} // namespace

const BackendOps&
cudaOps()
{
    return CUDA::ops();
}

void
failCUDAAllocations(int n)
{
    CUDA::allocationFailures() = n;
}

void
failCUDAPolls(int n)
{
    CUDA::pollFailures() = n;
}

std::size_t
cudaPoolBytes()
{
    return pools().bytes();
}

unsigned long
staleCUDAPlaces()
{
    return CUDAAdapter::stalePlaces().load();
}
} // namespace GPUDetail
} // namespace OFX
