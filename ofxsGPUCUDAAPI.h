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
 * The subset of the CUDA driver API that SupportExt's GPU layer uses, declared from NVIDIA's CUDA Driver API
 * reference (doc/gpu-layer.md, Sections 6.2 and 6.5), so that no CUDA SDK is needed to compile the host code: the
 * driver library is loaded at run time and its functions looked up by name (ofxsGPUCUDA.cpp); only the kernels need a
 * compiler, ahead of time: clang by default, nvcc with SUPPORTEXT_USE_NVCC (cmake/SupportExt.cmake, GPU_CUDA).
 * Internal to the components GPU_CUDA and to their tests; each group of constants names the section of the reference
 * that defines it.
 */

#ifndef openfx_supportext_ofxsGPUCUDAAPI_h
#define openfx_supportext_ofxsGPUCUDAAPI_h

#include <cstddef>
#include <cstdint>
#include <string>

// the calling convention of the driver API: CUDAAPI, __stdcall on Windows, the default elsewhere
#ifdef _WIN32
#define OFXS_CU_API __stdcall
#else
#define OFXS_CU_API
#endif

namespace OFX {
namespace GPUCUDA {
// the handles (Data types used by CUDA driver): opaque pointers, and device pointers as 64-bit integers (the plug-ins
// target 64-bit platforms only, where CUdeviceptr is an unsigned long long)
typedef int CUresult;
typedef int CUdevice;
typedef struct CUctx_st* CUcontext;
typedef struct CUstream_st* CUstream;
typedef struct CUmod_st* CUmodule;
typedef struct CUfunc_st* CUfunction;
typedef struct CUevent_st* CUevent;
typedef struct CUmemPoolHandle_st* CUmemoryPool;
typedef unsigned long long CUdeviceptr;
typedef std::size_t (OFXS_CU_API * CUoccupancyB2DSize)(int);

// CUresult (Error Handling)
const CUresult CUDA_SUCCESS = 0;
const CUresult CUDA_ERROR_INVALID_VALUE = 1;
const CUresult CUDA_ERROR_OUT_OF_MEMORY = 2;
const CUresult CUDA_ERROR_NOT_INITIALIZED = 3;
const CUresult CUDA_ERROR_INVALID_CONTEXT = 201;
const CUresult CUDA_ERROR_NO_BINARY_FOR_GPU = 209;
const CUresult CUDA_ERROR_INVALID_PTX = 218;
const CUresult CUDA_ERROR_JIT_COMPILER_NOT_FOUND = 221;
const CUresult CUDA_ERROR_UNSUPPORTED_PTX_VERSION = 222;
const CUresult CUDA_ERROR_NOT_FOUND = 500;
const CUresult CUDA_ERROR_NOT_READY = 600;
const CUresult CUDA_ERROR_CONTEXT_IS_DESTROYED = 709;
const CUresult CUDA_ERROR_LAUNCH_FAILED = 719;

// device attributes (CUdevice_attribute)
const int CU_DEVICE_ATTRIBUTE_WARP_SIZE = 10;
const int CU_DEVICE_ATTRIBUTE_UNIFIED_ADDRESSING = 41;
const int CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR = 75;
const int CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR = 76;
const int CU_DEVICE_ATTRIBUTE_MEMORY_POOLS_SUPPORTED = 115; // cuMemAllocAsync and the cuMemPool family

// pointer attributes (CUpointer_attribute)
const int CU_POINTER_ATTRIBUTE_CONTEXT = 1;

// stream-ordered memory pools (Stream Ordered Memory Allocator, CUDA 11.2): the attributes (CUmemPool_attribute), and
// CUmemPoolProps, for pinned memory on a device, without an export handle
const int CU_MEMPOOL_ATTR_RELEASE_THRESHOLD = 4; // (a cuuint64_t, as the next one)
const int CU_MEMPOOL_ATTR_RESERVED_MEM_CURRENT = 5;
const int CU_MEM_ALLOCATION_TYPE_PINNED = 1;
const int CU_MEM_LOCATION_TYPE_DEVICE = 1;
struct CUmemPoolProps
{
    int allocType; // CUmemAllocationType
    int handleTypes; // CUmemAllocationHandleType: 0, none
    int locationType; // CUmemLocation
    int locationId;
    void* win32SecurityAttributes;
    std::size_t maxSize; // 0: the system's default
    unsigned short usage;
    unsigned char reserved[54];
};
static_assert(sizeof(CUmemPoolProps) == 88, "CUmemPoolProps layout");

// event flags (CUevent_flags) and the legacy default stream (CU_STREAM_LEGACY: the NULL stream's synchronizing
// semantics, whatever the compilation's per-thread default)
const unsigned int CU_EVENT_DISABLE_TIMING = 0x2;
inline CUstream legacyStream() { return reinterpret_cast<CUstream>( static_cast<std::uintptr_t>(0x1) ); }

// the functions, as pointer types, under their exported names (the _v2 names are those of cuda.h's macros)
typedef CUresult (OFXS_CU_API * PFN_cuInit)(unsigned int);
typedef CUresult (OFXS_CU_API * PFN_cuDriverGetVersion)(int*);
typedef CUresult (OFXS_CU_API * PFN_cuGetErrorName)(CUresult, const char**);
typedef CUresult (OFXS_CU_API * PFN_cuDeviceGet)(CUdevice*, int);
typedef CUresult (OFXS_CU_API * PFN_cuDeviceGetName)(char*, int, CUdevice);
typedef CUresult (OFXS_CU_API * PFN_cuDeviceGetAttribute)(int*, int, CUdevice);
typedef CUresult (OFXS_CU_API * PFN_cuDeviceTotalMem)(std::size_t*, CUdevice); // cuDeviceTotalMem_v2
typedef CUresult (OFXS_CU_API * PFN_cuCtxGetCurrent)(CUcontext*);
typedef CUresult (OFXS_CU_API * PFN_cuCtxPushCurrent)(CUcontext); // cuCtxPushCurrent_v2
typedef CUresult (OFXS_CU_API * PFN_cuCtxPopCurrent)(CUcontext*); // cuCtxPopCurrent_v2
typedef CUresult (OFXS_CU_API * PFN_cuCtxGetDevice)(CUdevice*);
typedef CUresult (OFXS_CU_API * PFN_cuCtxGetId)(CUcontext, unsigned long long*);
typedef CUresult (OFXS_CU_API * PFN_cuStreamGetCtx)(CUstream, CUcontext*);
typedef CUresult (OFXS_CU_API * PFN_cuStreamSynchronize)(CUstream);
typedef CUresult (OFXS_CU_API * PFN_cuMemGetAddressRange)(CUdeviceptr*, std::size_t*, CUdeviceptr); // _v2
typedef CUresult (OFXS_CU_API * PFN_cuMemPoolCreate)(CUmemoryPool*, const CUmemPoolProps*);
typedef CUresult (OFXS_CU_API * PFN_cuMemPoolSetAttribute)(CUmemoryPool, int, void*);
typedef CUresult (OFXS_CU_API * PFN_cuMemPoolGetAttribute)(CUmemoryPool, int, void*);
typedef CUresult (OFXS_CU_API * PFN_cuMemPoolTrimTo)(CUmemoryPool, std::size_t);
typedef CUresult (OFXS_CU_API * PFN_cuMemAllocFromPoolAsync)(CUdeviceptr*, std::size_t, CUmemoryPool, CUstream);
typedef CUresult (OFXS_CU_API * PFN_cuMemFreeAsync)(CUdeviceptr, CUstream);
typedef CUresult (OFXS_CU_API * PFN_cuModuleLoadData)(CUmodule*, const void*);
typedef CUresult (OFXS_CU_API * PFN_cuModuleUnload)(CUmodule);
typedef CUresult (OFXS_CU_API * PFN_cuModuleGetFunction)(CUfunction*, CUmodule, const char*);
typedef CUresult (OFXS_CU_API * PFN_cuOccupancyMaxPotentialBlockSize)(int*, int*, CUfunction, CUoccupancyB2DSize, std::size_t, int);
typedef CUresult (OFXS_CU_API * PFN_cuLaunchKernel)(CUfunction, unsigned int, unsigned int, unsigned int, unsigned int,
                                                    unsigned int, unsigned int, unsigned int, CUstream, void**, void**);
typedef CUresult (OFXS_CU_API * PFN_cuEventCreate)(CUevent*, unsigned int);
typedef CUresult (OFXS_CU_API * PFN_cuEventRecord)(CUevent, CUstream);
typedef CUresult (OFXS_CU_API * PFN_cuEventQuery)(CUevent);
typedef CUresult (OFXS_CU_API * PFN_cuEventDestroy)(CUevent); // cuEventDestroy_v2

/// The driver's functions, looked up in the system's CUDA driver (libcuda.so.1, nvcuda.dll): null if it doesn't load
/// or lacks a function. Loaded once, never unloaded (the host keeps the driver loaded too).
struct Functions
{
    PFN_cuInit init;
    PFN_cuDriverGetVersion driverGetVersion;
    PFN_cuGetErrorName getErrorName;
    PFN_cuDeviceGet deviceGet;
    PFN_cuDeviceGetName deviceGetName;
    PFN_cuDeviceGetAttribute deviceGetAttribute;
    PFN_cuDeviceTotalMem deviceTotalMem;
    PFN_cuCtxGetCurrent ctxGetCurrent;
    PFN_cuCtxPushCurrent ctxPushCurrent;
    PFN_cuCtxPopCurrent ctxPopCurrent;
    PFN_cuCtxGetDevice ctxGetDevice;
    PFN_cuCtxGetId ctxGetId;
    PFN_cuStreamGetCtx streamGetCtx;
    PFN_cuStreamSynchronize streamSynchronize; // only for a render without a stream (Section 6.5)
    PFN_cuMemGetAddressRange memGetAddressRange;
    PFN_cuMemPoolCreate memPoolCreate;
    PFN_cuMemPoolSetAttribute memPoolSetAttribute;
    PFN_cuMemPoolGetAttribute memPoolGetAttribute; // for the tests
    PFN_cuMemPoolTrimTo memPoolTrimTo;
    PFN_cuMemAllocFromPoolAsync memAllocFromPoolAsync;
    PFN_cuMemFreeAsync memFreeAsync;
    PFN_cuModuleLoadData moduleLoadData;
    PFN_cuModuleUnload moduleUnload;
    PFN_cuModuleGetFunction moduleGetFunction;
    PFN_cuOccupancyMaxPotentialBlockSize occupancyMaxPotentialBlockSize;
    PFN_cuLaunchKernel launchKernel;
    PFN_cuEventCreate eventCreate;
    PFN_cuEventRecord eventRecord;
    PFN_cuEventQuery eventQuery; // never cuStreamAddCallback or cuLaunchHostFunc: no driver callback (Section 7)
    PFN_cuEventDestroy eventDestroy;
};

/// The functions of the system's CUDA driver, initialized (cuInit), or null if it can't be loaded, lacks one or
/// doesn't initialize (ofxsGPUCUDA.cpp)
const Functions* functions();

/// Why functions() is null: the driver's library can't be loaded, it is too old for the functions above (CUDA 12.0, for
/// cuCtxGetId) or lacks one, or cuInit failed. Empty if it isn't
std::string driverError();
} // namespace GPUCUDA
} // namespace OFX

#endif // openfx_supportext_ofxsGPUCUDAAPI_h
