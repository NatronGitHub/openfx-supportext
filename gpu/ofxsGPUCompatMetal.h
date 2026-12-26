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
 * The Metal Shading Language 3.0 compatibility header of the GPU kernel dialect (doc/gpu-layer.md, Section 3.2).
 * The math functions of Section 3.4 are those of <metal_stdlib>, which MSL 3.0 needs for isnan and the others; with
 * the compile options of Section 6.4 (mathMode safe, mathFloatingPointFunctions precise) the unqualified names are
 * the precise variants. The kernel's grid position is its last parameter.
 */

#ifndef openfx_supportext_gpu_ofxsGPUCompatMetal_h
#define openfx_supportext_gpu_ofxsGPUCompatMetal_h

#include <metal_stdlib>
using namespace metal;

// a program uses only some of the dialect's helpers: the run-time compiler would print a warning for each of the
// others in the host's log, at every first render
#pragma clang diagnostic ignored "-Wunused-function"

#define OFXS_GPU_FUNC static inline
#define OFXS_GPU_GLOBAL device
#define OFXS_GPU_CONSTANT constant
#define OFXS_GPU_PRIVATE thread
// the zero initializer of a struct, T v = OFXS_GPU_ZERO;
#define OFXS_GPU_ZERO {}
#define OFXS_GPU_KERNEL(name) kernel void name
#define OFXS_GPU_KERNEL_IDS , uint2 ofxsGPUGridPos [[thread_position_in_grid]]
#define OFXS_GPU_ARG_PARAMS(type, name) constant type* name [[buffer(0)]]
#define OFXS_GPU_ARG_BUFFER(type, name, index) device type* name [[buffer(index)]]
#define OFXS_GPU_ID_X ( (int)ofxsGPUGridPos.x )
#define OFXS_GPU_ID_Y ( (int)ofxsGPUGridPos.y )
// a program-scope read-only table, OFXS_GPU_TABLE float name[n] = { ... };
#define OFXS_GPU_TABLE constant
#define OFXS_GPU_INT64 long
#define OFXS_GPU_UINT8 uchar
#define OFXS_GPU_UINT16 ushort
#define OFXS_GPU_FLT_MAX FLT_MAX
#define OFXS_GPU_FLT_MIN FLT_MIN
#define OFXS_GPU_FLT_EPSILON FLT_EPSILON
#define OFXS_GPU_INFINITY INFINITY
#define OFXS_GPU_NAN NAN

#endif // openfx_supportext_gpu_ofxsGPUCompatMetal_h
