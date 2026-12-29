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
 * The C++17 compatibility header of the GPU kernel dialect (doc/gpu-layer.md, Section 3.2): the macros with which
 * a kernel source compiles as C++, for the C++ reference build (ofxsGPUReference.h, Section 10), over the base of the
 * C++-family backends (ofxsGPUCompatCPPFamily.h). Included at global scope, before the kernel sources, which are then
 * included inside namespace OFX::GPUReference: each kernel is an inline function whose last two parameters are its
 * work-item indices.
 *
 * The math functions of Section 3.4 are float-only wrappers in OFX::GPUReference, one per name: the standard
 * overload sets would compute an integer argument in double (pow(v, 2)), where OpenCL C and MSL convert it to float.
 */

#ifndef openfx_supportext_gpu_ofxsGPUCompatCPP_h
#define openfx_supportext_gpu_ofxsGPUCompatCPP_h

#include <cfloat> // the static_assert only
#include <climits> // the static_assert only
#include <cmath>

#include "ofxsGPUCompatCPPFamily.h"

static_assert(CHAR_BIT == 8 && sizeof(OFXS_GPU_UINT16) == 2 && sizeof(OFXS_GPU_INT64) == 8 &&
              OFXS_GPU_FLT_MAX == FLT_MAX && OFXS_GPU_FLT_MIN == FLT_MIN && OFXS_GPU_FLT_EPSILON == FLT_EPSILON,
              "the C++-family base's types and constants");

#define OFXS_GPU_FUNC inline
#define OFXS_GPU_KERNEL(name) inline void name
#define OFXS_GPU_KERNEL_IDS , [[maybe_unused]] int ofxsGPUIdX, [[maybe_unused]] int ofxsGPUIdY
#define OFXS_GPU_ID_X ofxsGPUIdX
#define OFXS_GPU_ID_Y ofxsGPUIdY
// a program-scope read-only table, OFXS_GPU_TABLE float name[n] = { ... }; constexpr, not const, so that the
// spelling OFXS_GPU_TABLE const float is well-formed too (constexpr const is, const const is not)
#define OFXS_GPU_TABLE static constexpr
#define OFXS_GPU_INFINITY HUGE_VALF
#define OFXS_GPU_NAN NAN

namespace OFX {
namespace GPUReference {
inline float fabs(float x) { return std::fabs(x); }
inline float floor(float x) { return std::floor(x); }
inline float ceil(float x) { return std::ceil(x); }
inline float round(float x) { return std::round(x); }
inline float trunc(float x) { return std::trunc(x); }
inline float sqrt(float x) { return std::sqrt(x); }
inline float exp(float x) { return std::exp(x); }
inline float exp2(float x) { return std::exp2(x); }
inline float log(float x) { return std::log(x); }
inline float log2(float x) { return std::log2(x); }
inline float pow(float x, float y) { return std::pow(x, y); }
inline float sin(float x) { return std::sin(x); }
inline float cos(float x) { return std::cos(x); }
// sin(pi x) and cos(pi x), which C++17 lacks: x is reduced exactly in double to r in [-1/2, 1/2] (sin(pi x) =
// +-sin(pi r), cos(pi x) = sin(pi (1/2 - |x mod 2|))), and the double sine of pi r is rounded to float, within an ulp
// and exactly 0 at the zeros (doc/gpu-filters.md, Section 4.1)
inline double sinPiReduced(double r) { return std::sin(3.14159265358979323846 * r); } // |r| <= 1/2
inline double modTwo(float x) { return (double)x - 2. * std::round( (double)x / 2. ); } // in [-1, 1], exact
inline float sinpi(float x) { const double r = modTwo(x); const double a = (std::fabs(r) > 0.5) ? std::copysign(1. - std::fabs(r), r) : r; return (float)sinPiReduced(a); }
inline float cospi(float x) { return (float)sinPiReduced( 0.5 - std::fabs( modTwo(x) ) ); }
inline float atan2(float y, float x) { return std::atan2(y, x); }
inline float copysign(float x, float y) { return std::copysign(x, y); }
inline float fma(float x, float y, float z) { return std::fma(x, y, z); }
inline float fmod(float x, float y) { return std::fmod(x, y); }
inline bool isnan(float x) { return std::isnan(x); }
inline bool isinf(float x) { return std::isinf(x); }
inline bool isfinite(float x) { return std::isfinite(x); }
inline bool signbit(float x) { return std::signbit(x); }
} // namespace GPUReference
} // namespace OFX

#endif // openfx_supportext_gpu_ofxsGPUCompatCPP_h
