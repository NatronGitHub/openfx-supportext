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
 * The HIP backend of SupportExt's GPU layer (doc/gpu-layer.md, Section 6.6): the component GPU_HIP. The HIP runtime of
 * ROCm 7 is loaded at run time (ofxsGPUHIPAPI.h), the kernels come compiled ahead of time (a code object bundle by
 * hipcc for AMD GPUs, or, in private builds, a CUDA fat binary by nvcc on HIP's NVIDIA platform), and the host flow is the CUDA family's
 * (ofxsGPUCUDAFamily.h), over the adapter below. HIP has no render properties in OFX: the layer declares and reads the
 * provisional ones of ofxsGPUProvisional.h, only where OFXS_GPU_PROVISIONAL_APIS is defined. Not for plug-ins.
 */

#include "ofxsGPUHIPAPI.h"

#ifndef OFXS_GPU_PROVISIONAL_APIS
#error "ofxsGPUHIP.cpp (GPU_HIP): HIP has no OFX properties yet; define OFXS_GPU_PROVISIONAL_APIS (ofxsGPUProvisional.h)"
#endif

#include <string>

#include "ofxsGPUCUDAFamily.h"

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
namespace GPUHIP {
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
    // the runtime that ROCm 7's driver installs in the system directory, never a library next to the host's executable
    void* lib = reinterpret_cast<void*>( LoadLibraryExW(L"amdhip64_7.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) );
#else
    void* lib = dlopen("libamdhip64.so.7", RTLD_NOW | RTLD_LOCAL); // the runtime of ROCm 7, that the host loaded
#endif
    if (!lib) {
        return nullptr;
    }
    static Functions f;
    const bool ok =
        lookUp(lib, "hipInit", &f.init) && lookUp(lib, "hipDriverGetVersion", &f.driverGetVersion) &&
        lookUp(lib, "hipGetErrorName", &f.getErrorName) && lookUp(lib, "hipGetDevice", &f.getDevice) &&
        lookUp(lib, "hipSetDevice", &f.setDevice) && lookUp(lib, "hipDeviceGetName", &f.deviceGetName) &&
        lookUp(lib, "hipDeviceGetAttribute", &f.deviceGetAttribute) && lookUp(lib, "hipDeviceTotalMem", &f.deviceTotalMem) &&
        lookUp(lib, "hipStreamGetDevice", &f.streamGetDevice) && lookUp(lib, "hipMemGetAddressRange", &f.memGetAddressRange) &&
        lookUp(lib, "hipMallocAsync", &f.mallocAsync) && lookUp(lib, "hipFreeAsync", &f.freeAsync) &&
        lookUp(lib, "hipModuleLoadData", &f.moduleLoadData) && lookUp(lib, "hipModuleUnload", &f.moduleUnload) &&
        lookUp(lib, "hipModuleGetFunction", &f.moduleGetFunction) &&
        lookUp(lib, "hipModuleOccupancyMaxPotentialBlockSize", &f.occupancyMaxPotentialBlockSize) &&
        lookUp(lib, "hipModuleLaunchKernel", &f.moduleLaunchKernel) &&
        lookUp(lib, "hipEventCreateWithFlags", &f.eventCreateWithFlags) && lookUp(lib, "hipEventRecord", &f.eventRecord) &&
        lookUp(lib, "hipEventQuery", &f.eventQuery) && lookUp(lib, "hipEventDestroy", &f.eventDestroy);
    if ( !ok || (f.init(0) != hipSuccess) ) {
        return nullptr; // (the library stays loaded)
    }

    return &f;
}
} // namespace

const Functions*
functions()
{
    static const Functions* f = loadFunctions();

    return f;
}
} // namespace GPUHIP

namespace GPUDetail {
namespace {
using namespace GPUHIP;

const Functions&
hip()
{
    return *functions(); // (only after HIPAdapter::load())
}

// the HIP side of the family's adapter (ofxsGPUCUDAFamily.h): work goes to a device, whose primary context HIP uses
struct HIPAdapter
{
    static constexpr GPUApiEnum kApi = GPUApiEnum::eGPUApiHIP;
    static constexpr const char* kName = "HIP";
    static constexpr const char* kKey = "hip";
    // the provisional kOfxImageEffectPropHIPStream is required, as OpenCL's queue is
    static constexpr bool kAllowsNoStream = false;
    static constexpr bool kModuleReadsImage = true; // AMD's runtime keeps the pointer, without a copy (Section 6.6)
    static constexpr int kNotReady = hipErrorNotReady;
    static constexpr int kOutOfMemory = hipErrorOutOfMemory;
    static constexpr int kLaunchFailed = hipErrorLaunchFailure;

    struct Place
    {
        int device = -1;
    };
    using Stream = hipStream_t;
    using Module = hipModule_t;
    using Function = hipFunction_t;
    using Event = hipEvent_t;

    // the place's device made current on this thread for the scope's life, the caller's restored after
    class Scope
    {
    public:
        explicit Scope(const Place& p)
        {
            if ( (p.device < 0) || (hip().getDevice(&_previous) != hipSuccess) ) {
                _status = hipErrorInvalidDevice;
            } else if (_previous != p.device) {
                _status = hip().setDevice(p.device);
                _restore = (_status == hipSuccess);
            }
        }

        ~Scope()
        {
            if (_restore) {
                hip().setDevice(_previous);
            }
        }

        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;

        bool ok() const { return _status == hipSuccess; }
        int status() const { return _status; }

    private:
        int _previous = -1;
        hipError_t _status = hipSuccess;
        bool _restore = false;
    };

    // an event dropped without a call, after Scope refused its place: nothing counted (HIP places are devices)
    static void dropped(int) noexcept {}

    static bool load() { return functions() != nullptr; }
    static std::string loadError() { return "no HIP runtime of ROCm 7 found, or it lacks a function or doesn't initialize"; }

    static std::string errorName(int err)
    {
        const char* s = functions() ? hip().getErrorName(err) : nullptr;

        return s ? std::string(s) : std::to_string(err);
    }

    static bool isOutOfMemory(int err) { return err == hipErrorOutOfMemory; }

    static std::string driverDescription()
    {
        int v = 0;
        hip().driverGetVersion(&v);

        return "HIP driver version " + std::to_string(v);
    }

    static Stream streamOf(void* stream) { return static_cast<hipStream_t>(stream); }

    // the device of the host's stream; without one (the tests' stand-ins), the current device
    static int placeOf(void* stream,
                       Place* p)
    {
        return stream ? hip().streamGetDevice(static_cast<hipStream_t>(stream), &p->device) : hip().getDevice(&p->device);
    }

    static std::uint64_t deviceId(const Place& p) { return static_cast<std::uint64_t>(p.device); }
    static std::uint64_t placeId(const Place& p) { return static_cast<std::uint64_t>(p.device); }

    static int attribute(const Place& p,
                         int a)
    {
        int v = 0;

        return (hip().deviceGetAttribute(&v, a, p.device) == hipSuccess) ? v : 0;
    }

    static std::string deviceName(const Place& p)
    {
        char name[256] = {};
        if (hip().deviceGetName(name, sizeof(name) - 1, p.device) != hipSuccess) {
            return "HIP device " + std::to_string(p.device);
        }

        return name;
    }

    // the compute capability that HIP reports (on AMD GPUs, the major and minor version of the architecture)
    static std::string deviceArch(const Place& p)
    {
        return "compute capability " + std::to_string( attribute(p, hipDeviceAttributeComputeCapabilityMajor) ) + "." +
               std::to_string( attribute(p, hipDeviceAttributeComputeCapabilityMinor) );
    }

    static bool deviceUsable(const Place& p,
                             std::string* why)
    {
        if (attribute(p, hipDeviceAttributeMemoryPoolsSupported) == 0) {
            *why = "no stream-ordered allocation (hipDeviceAttributeMemoryPoolsSupported)";

            return false;
        }
        if (attribute(p, hipDeviceAttributeUnifiedAddressing) == 0) {
            *why = "no unified addressing";

            return false;
        }

        return true;
    }

    static std::uint64_t totalMemory(const Place& p)
    {
        std::size_t bytes = 0;

        return (hip().deviceTotalMem(&bytes, p.device) == hipSuccess) ? bytes : 0;
    }

    static int warpSize(const Place& p)
    {
        const int w = attribute(p, hipDeviceAttributeWarpSize);

        return (w > 0) ? w : 64;
    }

    static int addressRange(std::uint64_t ptr,
                            std::uint64_t* base,
                            std::size_t* size)
    {
        void* b = nullptr;
        const hipError_t err = hip().memGetAddressRange( &b, size, reinterpret_cast<void*>( static_cast<std::uintptr_t>(ptr) ) );
        *base = reinterpret_cast<std::uintptr_t>(b);

        return err;
    }

    static int mallocAsync(const Place&,
                           std::uint64_t* p,
                           std::size_t bytes,
                           Stream s)
    {
        void* d = nullptr;
        const hipError_t err = hip().mallocAsync(&d, bytes, s);
        *p = reinterpret_cast<std::uintptr_t>(d);

        return err;
    }

    static void freeAsync(std::uint64_t p,
                          Stream s) noexcept { hip().freeAsync(reinterpret_cast<void*>( static_cast<std::uintptr_t>(p) ), s); }

    // (the allocations come from the device's default pool, which the driver trims: nothing is kept for reuse)
    static void keepMemory(const Place&,
                           std::size_t,
                           std::uint64_t) {}
    static void trimMemory() {}

    // (never called: HIP renders always have the host's stream, kAllowsNoStream)
    static int streamSynchronize(Stream) { return hipErrorInvalidValue; }

    static const GPUEmbedded& binaryOf(const GPUKernelBinaries& b) { return b.hip; }

    static int moduleLoad(Module* m,
                          const void* image) { return hip().moduleLoadData(m, image); }

    static void moduleUnload(Module m) noexcept { hip().moduleUnload(m); }

    static int moduleGetFunction(Function* f,
                                 Module m,
                                 const char* name) { return hip().moduleGetFunction(f, m, name); }

    static int occupancyBlockSize(Function f,
                                  int* block)
    {
        int minGrid = 0;

        return hip().occupancyMaxPotentialBlockSize(&minGrid, block, f, 0, 0);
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
        return hip().moduleLaunchKernel(f, gx, gy, 1, bx, by, 1, sharedBytes, s, args, nullptr);
    }

    static int eventCreate(Event* e) { return hip().eventCreateWithFlags(e, hipEventDisableTiming); }
    static int eventRecord(Event e,
                           Stream s) { return hip().eventRecord(e, s); }
    static int eventQuery(Event e) { return hip().eventQuery(e); }
    static void eventDestroy(Event e) noexcept { hip().eventDestroy(e); }
};

using HIP = CUDAFamily::Family<HIPAdapter>;
} // namespace

const BackendOps&
hipOps()
{
    return HIP::ops();
}

void
failHIPAllocations(int n)
{
    HIP::allocationFailures() = n;
}

void
failHIPPolls(int n)
{
    HIP::pollFailures() = n;
}
} // namespace GPUDetail
} // namespace OFX
