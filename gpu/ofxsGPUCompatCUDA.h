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
 * The CUDA compatibility header of the GPU kernel dialect (doc/gpu-layer.md, Sections 3.2 and 6.5), for clang (by
 * default) or nvcc, over the base of the C++-family backends (ofxsGPUCompatCPPFamily.h). supportext_gpu_kernels()
 * compiles a kernel source with it ahead of time, through a wrapper that includes this header and gpu/ofxsGPUParams.h
 * at global scope and then the kernel sources inside namespace OFX::GPUDevice, as the C++ reference includes them in
 * OFX::GPUReference: each kernel is an extern "C" __global__ function, which cuModuleGetFunction finds by its plain
 * name.
 *
 * With clang, which compiles the kernels to PTX without NVIDIA's headers or device library (-nocudalib -nocudainc),
 * the generated wrapper defines OFXS_GPU_CUDA_CLANG, and ofxsGPUCUDAClang.h declares what this header uses; with nvcc
 * (SUPPORTEXT_USE_NVCC, for private builds), nvcc's own headers do.
 *
 * The math functions of Section 3.4 are float-only wrappers in OFX::GPUDevice, one per name, of the f-suffixed
 * device functions (with clang, ofxsGPUCUDAClang.h's, of LLVM libc's correctly rounded functions and of the PTX
 * instructions): CUDA's own overloads of the unsuffixed names would compute an integer argument in double
 * (pow(v, 2)), where OpenCL C and MSL convert it to float. Division and the square root are the IEEE ones (div.rn and
 * sqrt.rn: clang's default, nvcc's -prec-div=true and -prec-sqrt=true); no wrapper calls an intrinsic (__fdividef,
 * __expf...).
 *
 * A kernel takes its parameter block by value, as the launch copies it (OfxsGPUBlock, Section 6.5).
 *
 * The layer's upload kernel, ofxsGPUUploadWords, is defined here, once per module: the host passes up to
 * OFXS_GPU_UPLOAD_WORDS words by value, which the launch copies, and the kernel writes them to a device buffer, so
 * that a table reaches the device without a copy from host memory, which may wait (Section 6.5).
 */

#ifndef openfx_supportext_gpu_ofxsGPUCompatCUDA_h
#define openfx_supportext_gpu_ofxsGPUCompatCUDA_h

#include "ofxsGPUCompatCPPFamily.h"
#ifdef OFXS_GPU_CUDA_CLANG
#include "ofxsGPUCUDAClang.h"
#define OFXS_GPU_CUDA_ID(d) OFXS_CUDA_ID(d)
#define OFXS_GPU_CUDA_F(name) ::ofxsCUDA_ ## name
#define OFXS_GPU_CUDA_INT_AS_FLOAT ::ofxsCUDA_intAsFloat
#define OFXS_GPU_CUDA_FLOAT_AS_UINT ::ofxsCUDA_floatAsUint
#else
#define OFXS_GPU_CUDA_ID(d) (blockIdx.d * blockDim.d + threadIdx.d)
#define OFXS_GPU_CUDA_F(name) ::name
#define OFXS_GPU_CUDA_INT_AS_FLOAT __int_as_float
#define OFXS_GPU_CUDA_FLOAT_AS_UINT __float_as_uint
#endif

// the helpers forced inline, which avoids a defect of the PTX assembler of CUDA 13 (ptxas 13.0.88, and 13.5.79 at -O1
// and above; the 580 driver's JIT): on clang 18's PTX of ofxsGPUTransformFeline with some helpers kept as calls, the
// threads of one warp lost their pixel's store, where ptxas 12.9 assembles the same PTX correctly. LLVM libc's math
// functions (ofxsCUDA_sinpif, ofxsCUDA_cospif, ofxsCUDA_logf) stay calls (doc/gpu-layer.md, Section 3.2)
#define OFXS_GPU_FUNC __device__ inline __attribute__( (always_inline) )
#define OFXS_GPU_KERNEL(name) extern "C" __global__ void name
#define OFXS_GPU_KERNEL_IDS
#define OFXS_GPU_ID_X ( (int)OFXS_GPU_CUDA_ID(x) )
#define OFXS_GPU_ID_Y ( (int)OFXS_GPU_CUDA_ID(y) )
// a program-scope read-only table, OFXS_GPU_TABLE float name[n] = { ... }; constexpr, so that OFXS_GPU_TABLE const
// float is well-formed too, as in the C++ reference
#define OFXS_GPU_TABLE static __device__ constexpr
#define OFXS_GPU_INFINITY OFXS_GPU_CUDA_INT_AS_FLOAT(0x7f800000)
#define OFXS_GPU_NAN OFXS_GPU_CUDA_INT_AS_FLOAT(0x7fffffff)

// the parameter block, passed by value, which the kernel's body uses as the other backends' pointer: p->member, and p
// as an argument of a helper that takes an OFXS_GPU_CONSTANT const T*
template <class T>
struct OfxsGPUBlock
{
    T block;
    OFXS_GPU_FUNC operator const T*() const { return &block; }
    OFXS_GPU_FUNC const T* operator->() const { return &block; }
};
#undef OFXS_GPU_ARG_PARAMS
#define OFXS_GPU_ARG_PARAMS(type, name) const OfxsGPUBlock<type> name

// the words of one upload launch: with the destination pointer and the count, the launch's parameters stay under the
// 4 KB that every device of the CUDA family accepts
#define OFXS_GPU_UPLOAD_WORDS 1000

typedef struct OfxsGPUUploadWords
{
    unsigned int w[OFXS_GPU_UPLOAD_WORDS];
} OfxsGPUUploadWords;

// writes the first n words of words to dst (one thread per word)
extern "C" __global__ void
ofxsGPUUploadWords(unsigned int* dst,
                   OfxsGPUUploadWords words,
                   int n)
{
    const int i = (int)OFXS_GPU_CUDA_ID(x);

    if (i < n) {
        dst[i] = words.w[i];
    }
}

namespace OFX {
namespace GPUDevice {
__device__ inline float fabs(float x) { return OFXS_GPU_CUDA_F(fabsf)(x); }
__device__ inline float floor(float x) { return OFXS_GPU_CUDA_F(floorf)(x); }
__device__ inline float ceil(float x) { return OFXS_GPU_CUDA_F(ceilf)(x); }
__device__ inline float round(float x) { return OFXS_GPU_CUDA_F(roundf)(x); }
__device__ inline float trunc(float x) { return OFXS_GPU_CUDA_F(truncf)(x); }
__device__ inline float sqrt(float x) { return OFXS_GPU_CUDA_F(sqrtf)(x); }
__device__ inline float exp(float x) { return OFXS_GPU_CUDA_F(expf)(x); }
__device__ inline float exp2(float x) { return OFXS_GPU_CUDA_F(exp2f)(x); }
__device__ inline float log(float x) { return OFXS_GPU_CUDA_F(logf)(x); }
__device__ inline float log2(float x) { return OFXS_GPU_CUDA_F(log2f)(x); }
__device__ inline float pow(float x, float y) { return OFXS_GPU_CUDA_F(powf)(x, y); }
__device__ inline float sin(float x) { return OFXS_GPU_CUDA_F(sinf)(x); }
__device__ inline float cos(float x) { return OFXS_GPU_CUDA_F(cosf)(x); }
__device__ inline float sinpi(float x) { return OFXS_GPU_CUDA_F(sinpif)(x); }
__device__ inline float cospi(float x) { return OFXS_GPU_CUDA_F(cospif)(x); }
__device__ inline float atan2(float y, float x) { return OFXS_GPU_CUDA_F(atan2f)(y, x); }
__device__ inline float copysign(float x, float y) { return OFXS_GPU_CUDA_F(copysignf)(x, y); }
__device__ inline float fma(float x, float y, float z) { return OFXS_GPU_CUDA_F(fmaf)(x, y, z); }
__device__ inline float fmod(float x, float y) { return OFXS_GPU_CUDA_F(fmodf)(x, y); }
// the classes from the bits, which no option changes (a NaN compares unequal to itself only without fast math)
__device__ inline bool isnan(float x) { return (OFXS_GPU_CUDA_FLOAT_AS_UINT(x) & 0x7fffffffu) > 0x7f800000u; }
__device__ inline bool isinf(float x) { return (OFXS_GPU_CUDA_FLOAT_AS_UINT(x) & 0x7fffffffu) == 0x7f800000u; }
__device__ inline bool isfinite(float x) { return (OFXS_GPU_CUDA_FLOAT_AS_UINT(x) & 0x7fffffffu) < 0x7f800000u; }
__device__ inline bool signbit(float x) { return (OFXS_GPU_CUDA_FLOAT_AS_UINT(x) >> 31) != 0u; }
} // namespace GPUDevice
} // namespace OFX

#endif // openfx_supportext_gpu_ofxsGPUCompatCUDA_h
