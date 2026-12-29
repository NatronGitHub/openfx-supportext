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
 * The OpenCL C 1.2 compatibility header of the GPU kernel dialect (doc/gpu-layer.md, Section 3.2). The math
 * functions of Section 3.4 are OpenCL C's built-ins for float.
 */

#ifndef openfx_supportext_gpu_ofxsGPUCompatOpenCL_h
#define openfx_supportext_gpu_ofxsGPUCompatOpenCL_h

// static: internal linkage, so that the C99 inline rules need no external definition (OpenCL C 1.2, not 1.1)
#define OFXS_GPU_FUNC static inline
#define OFXS_GPU_GLOBAL __global
#define OFXS_GPU_CONSTANT __constant
#define OFXS_GPU_PRIVATE
// the zero initializer of a struct, T v = OFXS_GPU_ZERO; (C's universal one)
#define OFXS_GPU_ZERO { 0 }
// OFXS_GPU_KERNEL takes the name only: OpenCL C 1.2 has no variadic macros (Section 6.9, Restrictions)
#define OFXS_GPU_KERNEL(name) __kernel void name
#define OFXS_GPU_KERNEL_IDS
#define OFXS_GPU_ARG_PARAMS(type, name) __constant type* name
#define OFXS_GPU_ARG_BUFFER(type, name, index) __global type* name
#define OFXS_GPU_ID_X ( (int)get_global_id(0) )
#define OFXS_GPU_ID_Y ( (int)get_global_id(1) )
// a program-scope read-only table, OFXS_GPU_TABLE float name[n] = { ... };
#define OFXS_GPU_TABLE __constant
#define OFXS_GPU_INT64 long
#define OFXS_GPU_UINT8 uchar
#define OFXS_GPU_UINT16 ushort
#define OFXS_GPU_FLT_MAX FLT_MAX
#define OFXS_GPU_FLT_MIN FLT_MIN
#define OFXS_GPU_FLT_EPSILON FLT_EPSILON
#define OFXS_GPU_INFINITY INFINITY
#define OFXS_GPU_NAN NAN

#endif // openfx_supportext_gpu_ofxsGPUCompatOpenCL_h
