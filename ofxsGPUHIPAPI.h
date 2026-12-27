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
 * The subset of the HIP runtime API that SupportExt's GPU layer uses, declared from AMD's HIP headers (ROCm 7.2,
 * hip_runtime_api.h, MIT licence) and the HIP API reference (doc/gpu-layer.md, Section 6.6), so that no ROCm SDK is
 * needed to compile the host code: the HIP runtime (libamdhip64.so.7, amdhip64_7.dll) is loaded at run time and its
 * functions looked up by name (ofxsGPUHIP.cpp); only the kernels need a HIP compiler, ahead of time
 * (cmake/SupportExt.cmake, GPU_HIP). The values are those of ROCm 7's ABI, which this layer loads only. Internal to the
 * component GPU_HIP and to its tests.
 */

#ifndef openfx_supportext_ofxsGPUHIPAPI_h
#define openfx_supportext_ofxsGPUHIPAPI_h

#include <cstddef>
#include <cstdint>

namespace OFX {
namespace GPUHIP {
// the handles: opaque pointers, device pointers as void* (hipDeviceptr_t), devices as int (hipDevice_t)
typedef int hipError_t;
typedef int hipDevice_t;
typedef struct ihipStream_t* hipStream_t;
typedef struct ihipModule_t* hipModule_t;
typedef struct ihipModuleSymbol_t* hipFunction_t;
typedef struct ihipEvent_t* hipEvent_t;

// hipError_t (hip_runtime_api.h)
const hipError_t hipSuccess = 0;
const hipError_t hipErrorInvalidValue = 1;
const hipError_t hipErrorOutOfMemory = 2;
const hipError_t hipErrorInvalidDevice = 101;
const hipError_t hipErrorNoBinaryForGpu = 209;
const hipError_t hipErrorNotReady = 600;
const hipError_t hipErrorLaunchFailure = 719;

// hipDeviceAttribute_t (hip_runtime_api.h, ROCm 7.2: the same values on AMD and NVIDIA, checked by the HIP tests on
// NVIDIA, whose runtime passes them to HIP's own headers)
const int hipDeviceAttributeComputeCapabilityMajor = 23;
const int hipDeviceAttributeComputeCapabilityMinor = 61;
const int hipDeviceAttributeUnifiedAddressing = 85;
const int hipDeviceAttributeWarpSize = 87;
const int hipDeviceAttributeMemoryPoolsSupported = 88;

// flags (hip_runtime_api.h)
const unsigned int hipEventDisableTiming = 0x2;

typedef hipError_t (* PFN_hipInit)(unsigned int);
typedef hipError_t (* PFN_hipDriverGetVersion)(int*);
typedef const char* (* PFN_hipGetErrorName)(hipError_t);
typedef hipError_t (* PFN_hipGetDevice)(int*);
typedef hipError_t (* PFN_hipSetDevice)(int);
typedef hipError_t (* PFN_hipDeviceGetName)(char*, int, hipDevice_t);
typedef hipError_t (* PFN_hipDeviceGetAttribute)(int*, int, int);
typedef hipError_t (* PFN_hipDeviceTotalMem)(std::size_t*, hipDevice_t);
typedef hipError_t (* PFN_hipStreamGetDevice)(hipStream_t, hipDevice_t*);
typedef hipError_t (* PFN_hipMemGetAddressRange)(void**, std::size_t*, void*);
typedef hipError_t (* PFN_hipMallocAsync)(void**, std::size_t, hipStream_t);
typedef hipError_t (* PFN_hipFreeAsync)(void*, hipStream_t);
typedef hipError_t (* PFN_hipModuleLoadData)(hipModule_t*, const void*);
typedef hipError_t (* PFN_hipModuleUnload)(hipModule_t);
typedef hipError_t (* PFN_hipModuleGetFunction)(hipFunction_t*, hipModule_t, const char*);
typedef hipError_t (* PFN_hipModuleOccupancyMaxPotentialBlockSize)(int*, int*, hipFunction_t, std::size_t, int);
typedef hipError_t (* PFN_hipModuleLaunchKernel)(hipFunction_t, unsigned int, unsigned int, unsigned int, unsigned int,
                                                  unsigned int, unsigned int, unsigned int, hipStream_t, void**, void**);
typedef hipError_t (* PFN_hipEventCreateWithFlags)(hipEvent_t*, unsigned int);
typedef hipError_t (* PFN_hipEventRecord)(hipEvent_t, hipStream_t);
typedef hipError_t (* PFN_hipEventQuery)(hipEvent_t);
typedef hipError_t (* PFN_hipEventDestroy)(hipEvent_t);

/// The runtime's functions, looked up in the HIP runtime of ROCm 7 (libamdhip64.so.7, amdhip64_7.dll): null if it
/// doesn't load or lacks a function. Loaded once, never unloaded (the host keeps the runtime loaded too).
struct Functions
{
    PFN_hipInit init;
    PFN_hipDriverGetVersion driverGetVersion;
    PFN_hipGetErrorName getErrorName;
    PFN_hipGetDevice getDevice;
    PFN_hipSetDevice setDevice;
    PFN_hipDeviceGetName deviceGetName;
    PFN_hipDeviceGetAttribute deviceGetAttribute;
    PFN_hipDeviceTotalMem deviceTotalMem;
    PFN_hipStreamGetDevice streamGetDevice;
    PFN_hipMemGetAddressRange memGetAddressRange;
    PFN_hipMallocAsync mallocAsync;
    PFN_hipFreeAsync freeAsync;
    PFN_hipModuleLoadData moduleLoadData;
    PFN_hipModuleUnload moduleUnload;
    PFN_hipModuleGetFunction moduleGetFunction;
    PFN_hipModuleOccupancyMaxPotentialBlockSize occupancyMaxPotentialBlockSize;
    PFN_hipModuleLaunchKernel moduleLaunchKernel;
    PFN_hipEventCreateWithFlags eventCreateWithFlags;
    PFN_hipEventRecord eventRecord;
    PFN_hipEventQuery eventQuery; // never hipStreamAddCallback or hipLaunchHostFunc: no runtime callback (Section 7)
    PFN_hipEventDestroy eventDestroy;
};

/// The functions, loaded on the first call (thread-safe), or null
const Functions* functions();
} // namespace GPUHIP
} // namespace OFX

#endif // openfx_supportext_ofxsGPUHIPAPI_h
