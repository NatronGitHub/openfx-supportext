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
 * The subset of the OpenCL 1.2 API that SupportExt's GPU layer uses, declared from the Khronos OpenCL 1.2
 * specification (doc/gpu-layer.md, Section 6.2), so that no OpenCL SDK is needed at build time: the library is
 * loaded at run time and its functions looked up by name (ofxsGPUOpenCL.cpp); and the layer's choice of a launch's
 * local size (launchLocalSize()), here so that the tests check it without a device. Internal to the component GPU and
 * to its tests; every constant cites the section of the specification that defines it.
 */

#ifndef openfx_supportext_ofxsGPUOpenCLAPI_h
#define openfx_supportext_ofxsGPUOpenCLAPI_h

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

// the calling convention of the API and of its callbacks: __stdcall on 32-bit Windows, which the plug-ins don't
// target, the default elsewhere
#if defined(_WIN32) && !defined(_WIN64)
#define OFXS_CL_API __stdcall
#else
#define OFXS_CL_API
#endif

namespace OFX {
namespace GPUOpenCL {
// the scalar types (Section 6.1.1, Table 6.1, as the host API sees them) and the opaque handles (Section 4)
typedef std::int32_t cl_int;
typedef std::uint32_t cl_uint;
typedef std::uint64_t cl_ulong;
typedef cl_ulong cl_bitfield;
typedef cl_uint cl_bool;
typedef struct _cl_platform_id* cl_platform_id;
typedef struct _cl_device_id* cl_device_id;
typedef struct _cl_context* cl_context;
typedef struct _cl_command_queue* cl_command_queue;
typedef struct _cl_mem* cl_mem;
typedef struct _cl_program* cl_program;
typedef struct _cl_kernel* cl_kernel;
typedef struct _cl_event* cl_event;
typedef std::intptr_t cl_context_properties;

// error codes (Appendix D)
const cl_int CL_SUCCESS = 0;
const cl_int CL_DEVICE_NOT_FOUND = -1;
const cl_int CL_MEM_OBJECT_ALLOCATION_FAILURE = -4;
const cl_int CL_OUT_OF_RESOURCES = -5;
const cl_int CL_OUT_OF_HOST_MEMORY = -6;
const cl_int CL_BUILD_PROGRAM_FAILURE = -11;
const cl_int CL_INVALID_BUFFER_SIZE = -61;

const cl_bool CL_FALSE = 0; // Section 6.1.1
const cl_bool CL_TRUE = 1;

// platform and device queries (Section 4.1, Table 4.1; Section 4.2, Tables 4.2 and 4.3)
const cl_uint CL_PLATFORM_NAME = 0x0902;
const cl_bitfield CL_DEVICE_TYPE_CPU = 1u << 1;
const cl_bitfield CL_DEVICE_TYPE_GPU = 1u << 2;
const cl_bitfield CL_DEVICE_TYPE_ALL = 0xFFFFFFFFu;
const cl_uint CL_DEVICE_TYPE = 0x1000;
const cl_uint CL_DEVICE_MAX_WORK_ITEM_SIZES = 0x1005; // size_t[CL_DEVICE_MAX_WORK_ITEM_DIMENSIONS], at least 3
const cl_uint CL_DEVICE_MAX_MEM_ALLOC_SIZE = 0x1010;
const cl_uint CL_DEVICE_GLOBAL_MEM_SIZE = 0x101F;
const cl_uint CL_DEVICE_SINGLE_FP_CONFIG = 0x101B;
const cl_uint CL_DEVICE_NAME = 0x102B;
const cl_uint CL_DRIVER_VERSION = 0x102D;
const cl_uint CL_DEVICE_PROFILE = 0x102E;
const cl_uint CL_DEVICE_VERSION = 0x102F;
const cl_uint CL_DEVICE_OPENCL_C_VERSION = 0x103D;
const cl_bitfield CL_FP_DENORM = 1u << 0;
const cl_bitfield CL_FP_ROUND_TO_NEAREST = 1u << 2;
const cl_bitfield CL_FP_CORRECTLY_ROUNDED_DIVIDE_SQRT = 1u << 7;

// command queues (Section 5.1, Tables 5.1 and 5.2)
const cl_uint CL_QUEUE_CONTEXT = 0x1090;
const cl_uint CL_QUEUE_DEVICE = 0x1091;
const cl_uint CL_QUEUE_PROPERTIES = 0x1093;
const cl_bitfield CL_QUEUE_OUT_OF_ORDER_EXEC_MODE_ENABLE = 1u << 0;

// buffers and memory objects (Section 5.2.1, Table 5.3; Section 5.4.5, Table 5.12)
const cl_bitfield CL_MEM_READ_WRITE = 1u << 0;
const cl_bitfield CL_MEM_READ_ONLY = 1u << 2;
const cl_bitfield CL_MEM_COPY_HOST_PTR = 1u << 5;
const cl_uint CL_MEM_SIZE = 0x1102;

// programs (Section 5.6.7, Table 5.15) and events (Section 5.9, Table 5.21: a negative execution status is an error)
const cl_uint CL_PROGRAM_BUILD_LOG = 0x1183;
const cl_uint CL_KERNEL_WORK_GROUP_SIZE = 0x11B0; // kernels (Section 5.7.3, Table 5.17)
const cl_uint CL_EVENT_COMMAND_EXECUTION_STATUS = 0x11D3;
const cl_int CL_COMPLETE = 0x0;

// the functions, as pointer types (Sections 4.1 to 5.10)
typedef cl_int (OFXS_CL_API * PFN_clGetPlatformIDs)(cl_uint, cl_platform_id*, cl_uint*);
typedef cl_int (OFXS_CL_API * PFN_clGetPlatformInfo)(cl_platform_id, cl_uint, std::size_t, void*, std::size_t*);
typedef cl_int (OFXS_CL_API * PFN_clGetDeviceIDs)(cl_platform_id, cl_bitfield, cl_uint, cl_device_id*, cl_uint*);
typedef cl_int (OFXS_CL_API * PFN_clGetDeviceInfo)(cl_device_id, cl_uint, std::size_t, void*, std::size_t*);
typedef cl_context (OFXS_CL_API * PFN_clCreateContext)(const cl_context_properties*, cl_uint, const cl_device_id*,
                                                       void (OFXS_CL_API*)(const char*, const void*, std::size_t, void*),
                                                       void*, cl_int*);
typedef cl_int (OFXS_CL_API * PFN_clReleaseContext)(cl_context);
typedef cl_command_queue (OFXS_CL_API * PFN_clCreateCommandQueue)(cl_context, cl_device_id, cl_bitfield, cl_int*);
typedef cl_int (OFXS_CL_API * PFN_clReleaseCommandQueue)(cl_command_queue);
typedef cl_int (OFXS_CL_API * PFN_clGetCommandQueueInfo)(cl_command_queue, cl_uint, std::size_t, void*, std::size_t*);
typedef cl_mem (OFXS_CL_API * PFN_clCreateBuffer)(cl_context, cl_bitfield, std::size_t, void*, cl_int*);
typedef cl_int (OFXS_CL_API * PFN_clReleaseMemObject)(cl_mem);
typedef cl_int (OFXS_CL_API * PFN_clGetMemObjectInfo)(cl_mem, cl_uint, std::size_t, void*, std::size_t*);
typedef cl_program (OFXS_CL_API * PFN_clCreateProgramWithSource)(cl_context, cl_uint, const char**, const std::size_t*, cl_int*);
typedef cl_int (OFXS_CL_API * PFN_clBuildProgram)(cl_program, cl_uint, const cl_device_id*, const char*,
                                                  void (OFXS_CL_API*)(cl_program, void*), void*);
typedef cl_int (OFXS_CL_API * PFN_clGetProgramBuildInfo)(cl_program, cl_device_id, cl_uint, std::size_t, void*, std::size_t*);
typedef cl_int (OFXS_CL_API * PFN_clReleaseProgram)(cl_program);
typedef cl_kernel (OFXS_CL_API * PFN_clCreateKernel)(cl_program, const char*, cl_int*);
typedef cl_int (OFXS_CL_API * PFN_clSetKernelArg)(cl_kernel, cl_uint, std::size_t, const void*);
typedef cl_int (OFXS_CL_API * PFN_clReleaseKernel)(cl_kernel);
typedef cl_int (OFXS_CL_API * PFN_clGetKernelWorkGroupInfo)(cl_kernel, cl_device_id, cl_uint, std::size_t, void*, std::size_t*);
typedef cl_int (OFXS_CL_API * PFN_clEnqueueNDRangeKernel)(cl_command_queue, cl_kernel, cl_uint, const std::size_t*, const std::size_t*,
                                                          const std::size_t*, cl_uint, const cl_event*, cl_event*);
typedef cl_int (OFXS_CL_API * PFN_clEnqueueReadBuffer)(cl_command_queue, cl_mem, cl_bool, std::size_t, std::size_t, void*, cl_uint,
                                                       const cl_event*, cl_event*);
typedef cl_int (OFXS_CL_API * PFN_clEnqueueWriteBuffer)(cl_command_queue, cl_mem, cl_bool, std::size_t, std::size_t, const void*,
                                                        cl_uint, const cl_event*, cl_event*);
typedef cl_int (OFXS_CL_API * PFN_clFinish)(cl_command_queue);
typedef cl_int (OFXS_CL_API * PFN_clGetEventInfo)(cl_event, cl_uint, std::size_t, void*, std::size_t*);
typedef cl_int (OFXS_CL_API * PFN_clReleaseEvent)(cl_event);
typedef cl_int (OFXS_CL_API * PFN_clWaitForEvents)(cl_uint, const cl_event*);

/// The OpenCL functions, looked up in the system's OpenCL library (libOpenCL.so.1, OpenCL.dll): null if it doesn't
/// load or lacks a function. Loaded once, never unloaded (the host keeps the library loaded too).
struct Functions
{
    PFN_clGetPlatformIDs getPlatformIDs;
    PFN_clGetPlatformInfo getPlatformInfo;
    PFN_clGetDeviceIDs getDeviceIDs;
    PFN_clGetDeviceInfo getDeviceInfo;
    PFN_clCreateContext createContext;
    PFN_clReleaseContext releaseContext;
    PFN_clCreateCommandQueue createCommandQueue;
    PFN_clReleaseCommandQueue releaseCommandQueue;
    PFN_clGetCommandQueueInfo getCommandQueueInfo;
    PFN_clCreateBuffer createBuffer;
    PFN_clReleaseMemObject releaseMemObject;
    PFN_clGetMemObjectInfo getMemObjectInfo;
    PFN_clCreateProgramWithSource createProgramWithSource;
    PFN_clBuildProgram buildProgram;
    PFN_clGetProgramBuildInfo getProgramBuildInfo;
    PFN_clReleaseProgram releaseProgram;
    PFN_clCreateKernel createKernel;
    PFN_clSetKernelArg setKernelArg;
    PFN_clReleaseKernel releaseKernel;
    PFN_clGetKernelWorkGroupInfo getKernelWorkGroupInfo; // the launches' local size (doc/gpu-layer.md, Section 6.3)
    PFN_clEnqueueNDRangeKernel enqueueNDRangeKernel;
    PFN_clEnqueueReadBuffer enqueueReadBuffer;
    PFN_clEnqueueWriteBuffer enqueueWriteBuffer;
    PFN_clFinish finish;
    PFN_clGetEventInfo getEventInfo; // never clSetEventCallback: no driver callback (doc/gpu-layer.md, Section 7)
    PFN_clReleaseEvent releaseEvent;
    PFN_clWaitForEvents waitForEvents; // only where host memory that a pending write reads is freed (Section 4.3)
};

/// The functions of the system's OpenCL library, or null if it can't be loaded or lacks one (ofxsGPUOpenCL.cpp)
const Functions* functions();

/// The local size of a launch (doc/gpu-layer.md, Section 6.3): 16 x 16 work-items, each side at most the device's
/// CL_DEVICE_MAX_WORK_ITEM_SIZES for it (deviceMostX, deviceMostY), then the larger side (y first) halved until the
/// product is at most kernelMost, the kernel's CL_KERNEL_WORK_GROUP_SIZE on that device, and on a CPU device (cpu:
/// CL_DEVICE_TYPE_CPU) at most 64 (8 x 8); 1 x 1 at least.
/// Never the driver's choice: PoCL's CPU device then takes the whole window as one work-group where the window is
/// small, and runs it on one thread with each work-item's private arrays on that thread's stack (Exact's 386 weights
/// per axis: about 3 KB per work-item, 7 MB for a 59 x 40 window), which overflows it; and it compiles the kernel again
/// for each local size, so for each window size. The CPU bound keeps the group within Windows' default 1 MB thread
/// stack: MotionBlur, the largest kernel, takes about 8.4 KB per work-item (NVIDIA's count), so 64 take about 0.54 MB.
inline std::array<std::size_t, 2>
launchLocalSize(std::size_t kernelMost,
                std::size_t deviceMostX,
                std::size_t deviceMostY,
                bool cpu)
{
    const std::size_t side = 16;
    const std::size_t cpuMost = 64;
    if (cpu) {
        kernelMost = (std::min)(kernelMost, cpuMost);
    }
    std::array<std::size_t, 2> local = { { (std::min)( side, (std::max)(deviceMostX, std::size_t(1)) ),
                                           (std::min)( side, (std::max)(deviceMostY, std::size_t(1)) ) } };
    while ( (local[0] * local[1] > kernelMost) && (local[0] * local[1] > 1) ) {
        std::size_t& larger = (local[1] >= local[0]) ? local[1] : local[0];
        larger /= 2;
    }

    return local;
}
} // namespace GPUOpenCL
} // namespace OFX

#endif // openfx_supportext_ofxsGPUOpenCLAPI_h
