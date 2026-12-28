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
 * The SYCL 2020 compatibility header of the GPU kernel dialect (doc/gpu-layer.md, Sections 3.2 and 6.7), over the base
 * of the C++-family backends (ofxsGPUCompatCPPFamily.h). SYCL is single-source: each kernel is an inline function
 * whose last two parameters are its work-item indices, as in the C++ reference, and supportext_gpu_kernels() generates
 * for each kernel of a source a function that submits it as a parallel_for over a two-dimensional range
 * (OFX::GPUSYCL::Launch below), compiled by the SYCL compiler with the kernels. x is dimension 1 of the range and y
 * dimension 0, since the right-most dimension varies fastest (SYCL 2020, Section 3.11.1).
 *
 * The math functions of Section 3.4 are float wrappers of the precise sycl:: functions, never sycl::native:: or
 * sycl::half_precision::; the classes come from the bits. No kernel may use sub-groups yet (Section 3.5): this header
 * defines no sub-group width, so a kernel that names it doesn't compile.
 */

#ifndef openfx_supportext_gpu_ofxsGPUCompatSYCL_h
#define openfx_supportext_gpu_ofxsGPUCompatSYCL_h

#include <cstddef>
#include <tuple>
#include <utility>

#include <sycl/sycl.hpp>

#include "ofxsGPUCompatCPPFamily.h"

#define OFXS_GPU_FUNC inline
#define OFXS_GPU_KERNEL(name) inline void name
#define OFXS_GPU_KERNEL_IDS , [[maybe_unused]] int ofxsGPUIdX, [[maybe_unused]] int ofxsGPUIdY
#define OFXS_GPU_ID_X ofxsGPUIdX
#define OFXS_GPU_ID_Y ofxsGPUIdY
// a program-scope read-only table, OFXS_GPU_TABLE float name[n] = { ... }; (constexpr, so constant-initialized, as
// SYCL 2020 requires of the variables of static storage that device code uses, Section 5.4, and so that
// OFXS_GPU_TABLE const float is well-formed too)
#define OFXS_GPU_TABLE static constexpr
#define OFXS_GPU_INFINITY ( sycl::bit_cast<float>(0x7f800000u) )
#define OFXS_GPU_NAN ( sycl::bit_cast<float>(0x7fffffffu) )

namespace OFX {
namespace GPUDevice {
inline float fabs(float x) { return sycl::fabs(x); }
inline float floor(float x) { return sycl::floor(x); }
inline float ceil(float x) { return sycl::ceil(x); }
inline float round(float x) { return sycl::round(x); }
inline float trunc(float x) { return sycl::trunc(x); }
inline float sqrt(float x) { return sycl::sqrt(x); }
inline float exp(float x) { return sycl::exp(x); }
inline float exp2(float x) { return sycl::exp2(x); }
inline float log(float x) { return sycl::log(x); }
inline float log2(float x) { return sycl::log2(x); }
inline float pow(float x, float y) { return sycl::pow(x, y); }
inline float sin(float x) { return sycl::sin(x); }
inline float cos(float x) { return sycl::cos(x); }
inline float sinpi(float x) { return sycl::sinpi(x); }
inline float cospi(float x) { return sycl::cospi(x); }
inline float atan2(float y, float x) { return sycl::atan2(y, x); }
inline float copysign(float x, float y) { return sycl::copysign(x, y); }
inline float fma(float x, float y, float z) { return sycl::fma(x, y, z); }
inline float fmod(float x, float y) { return sycl::fmod(x, y); }
// the classes from the bits, which no option changes
inline bool isnan(float x) { return (sycl::bit_cast<unsigned int>(x) & 0x7fffffffu) > 0x7f800000u; }
inline bool isinf(float x) { return (sycl::bit_cast<unsigned int>(x) & 0x7fffffffu) == 0x7f800000u; }
inline bool isfinite(float x) { return (sycl::bit_cast<unsigned int>(x) & 0x7fffffffu) < 0x7f800000u; }
inline bool signbit(float x) { return (sycl::bit_cast<unsigned int>(x) >> 31) != 0u; }
} // namespace GPUDevice

namespace GPUSYCL {
/// The submission of the kernel f (a function of the dialect: the parameter block, the buffers, then the two indices)
/// as a parallel_for over width by height on the in-order sycl::queue queue, with args[0] the device copy of the
/// parameter block and args[1...] the buffers (null for an absent image); *event (a sycl::event) gets its event.
/// Returns 0, or 1 if nArgs isn't the kernel's number of pointers. A sycl::exception propagates.
template <class F, F f>
struct Launch;

template <class... A, void (*f)(A...)>
struct Launch<void (*)(A...), f>
{
    static constexpr std::size_t kPointers = sizeof...(A) - 2; // (the parameter block and the buffers)

    static int submit(void* queue,
                      void* const* args,
                      unsigned int nArgs,
                      int width,
                      int height,
                      void* event)
    {
        if (nArgs != kPointers) {
            return 1;
        }
        *static_cast<sycl::event*>(event) =
            submitWith( *static_cast<sycl::queue*>(queue), args, width, height, std::make_index_sequence<kPointers>() );

        return 0;
    }

private:
    template <std::size_t... I>
    static sycl::event submitWith(sycl::queue& q,
                                  void* const* args,
                                  int width,
                                  int height,
                                  std::index_sequence<I...>)
    {
        using Types = std::tuple<A...>;
        // the pointers, typed on the host and captured by value
        using P = std::tuple<std::tuple_element_t<I, Types>...>;
        const P p( static_cast<std::tuple_element_t<I, Types> >(args[I])... );

        return q.parallel_for( sycl::range<2>( static_cast<std::size_t>(height), static_cast<std::size_t>(width) ),
                               [=](sycl::item<2> it) {
            f( std::get<I>(p)..., static_cast<int>( it.get_id(1) ), static_cast<int>( it.get_id(0) ) );
        } );
    }
};
} // namespace GPUSYCL
} // namespace OFX

#endif // openfx_supportext_gpu_ofxsGPUCompatSYCL_h
