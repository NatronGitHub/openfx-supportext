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
 * The CUDA declarations of the clang-built kernels (doc/gpu-layer.md, Section 6.5), which clang compiles to PTX with
 * -nocudalib -nocudainc: neither the CUDA SDK's headers nor clang's CUDA wrapper headers, so that no file of
 * NVIDIA's is read. ofxsGPUCompatCUDA.h includes it when OFXS_GPU_CUDA_CLANG is defined, and the generated kernel
 * wrapper defines it (cmake/SupportExt.cmake). It declares only what the dialect uses, in its own words, from the
 * public documentation of clang's CUDA support and of the PTX instructions:
 *
 * - the function qualifiers, as clang's attributes;
 * - the work-item index from the PTX special registers %ctaid, %ntid and %tid, through clang's NVVM builtins;
 * - the float bit casts, as __builtin_bit_cast;
 * - the float math: the operations that are PTX instructions through clang's builtins (abs, the roundings, fma,
 *   copysign, and the correctly rounded square root sqrt.rn), and the nine others from LLVM libc
 *   (gpu/cuda/ofxsGPULibm.cpp), which clang links in as bitcode.
 *
 * Every name is ofxsCUDA_<name>: a standard name (expf, sqrtf) would be a library builtin, which clang may turn into
 * an approximate instruction.
 */

#ifndef openfx_supportext_gpu_ofxsGPUCUDAClang_h
#define openfx_supportext_gpu_ofxsGPUCUDAClang_h

#if !defined(__clang__) || !defined(__CUDA__)
#error "ofxsGPUCUDAClang.h is for clang's CUDA device compilation (-x cuda --cuda-device-only)"
#endif

#define __device__ __attribute__( (device) )
#define __global__ __attribute__( (global) )

#define OFXS_CUDA_ID(d) \
    (__nvvm_read_ptx_sreg_ctaid_ ## d() * __nvvm_read_ptx_sreg_ntid_ ## d() + __nvvm_read_ptx_sreg_tid_ ## d() )

__device__ inline float ofxsCUDA_intAsFloat(int x) { return __builtin_bit_cast(float, x); }
__device__ inline unsigned int ofxsCUDA_floatAsUint(float x) { return __builtin_bit_cast(unsigned int, x); }

__device__ inline float ofxsCUDA_fabsf(float x) { return __builtin_fabsf(x); }
__device__ inline float ofxsCUDA_floorf(float x) { return __builtin_floorf(x); }
__device__ inline float ofxsCUDA_ceilf(float x) { return __builtin_ceilf(x); }
__device__ inline float ofxsCUDA_roundf(float x) { return __builtin_roundf(x); }
__device__ inline float ofxsCUDA_truncf(float x) { return __builtin_truncf(x); }
__device__ inline float ofxsCUDA_sqrtf(float x) { return __builtin_sqrtf(x); }
__device__ inline float ofxsCUDA_copysignf(float x, float y) { return __builtin_copysignf(x, y); }
__device__ inline float ofxsCUDA_fmaf(float x, float y, float z) { return __builtin_fmaf(x, y, z); }

extern "C" {
__device__ float ofxsCUDA_expf(float x);
__device__ float ofxsCUDA_exp2f(float x);
__device__ float ofxsCUDA_logf(float x);
__device__ float ofxsCUDA_log2f(float x);
__device__ float ofxsCUDA_powf(float x, float y);
__device__ float ofxsCUDA_sinf(float x);
__device__ float ofxsCUDA_cosf(float x);
__device__ float ofxsCUDA_sinpif(float x);
__device__ float ofxsCUDA_cospif(float x);
__device__ float ofxsCUDA_atan2f(float y, float x);
__device__ float ofxsCUDA_fmodf(float x, float y);
}

#endif // openfx_supportext_gpu_ofxsGPUCUDAClang_h
