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
 * The base of the compatibility headers of the C++-family backends of the GPU kernel dialect (doc/gpu-layer.md,
 * Section 3.2): the C++ reference build (ofxsGPUCompatCPP.h), CUDA, HIP and SYCL. On these
 * backends a pointer has no address space and a kernel argument is a plain pointer, so the macros that qualify
 * pointers are empty, and the pointer, argument, integer and constant macros have one spelling for all four. The
 * integer types are built-in types and the float constants decimal literals, so that it needs no standard header:
 * the layer compiles these backends ahead of time, and the kernel inliner (cmake/SupportExtGPUKernels.cmake) leaves
 * their headers out, but a run-time CUDA or HIP compile (NVRTC, hiprtc) would have to inline the backend's header and
 * this base, which is why it includes nothing. Each backend's own header adds what differs: the function qualifier,
 * the entry point and work-item indices, program-scope tables, infinity and NaN, and the math wrappers. Macros only:
 * included at global scope.
 */

#ifndef openfx_supportext_gpu_ofxsGPUCompatCPPFamily_h
#define openfx_supportext_gpu_ofxsGPUCompatCPPFamily_h

// pointer qualifiers only, never the storage of a variable (CUDA's __constant__ is a storage class)
#define OFXS_GPU_GLOBAL
#define OFXS_GPU_CONSTANT
#define OFXS_GPU_PRIVATE
// the zero initializer of a struct, T v = OFXS_GPU_ZERO; (C++'s empty one: { 0 } would leave the other members to
// -Wmissing-field-initializers)
#define OFXS_GPU_ZERO {}
#define OFXS_GPU_ARG_PARAMS(type, name) const type* name
#define OFXS_GPU_ARG_BUFFER(type, name, index) type* name
#define OFXS_GPU_INT64 long long
#define OFXS_GPU_UINT8 unsigned char
#define OFXS_GPU_UINT16 unsigned short
// FLT_MAX, FLT_MIN and FLT_EPSILON with nine significant digits, which identify a float
#define OFXS_GPU_FLT_MAX 3.40282347e+38f
#define OFXS_GPU_FLT_MIN 1.17549435e-38f
#define OFXS_GPU_FLT_EPSILON 1.19209290e-07f

#endif // openfx_supportext_gpu_ofxsGPUCompatCPPFamily_h
