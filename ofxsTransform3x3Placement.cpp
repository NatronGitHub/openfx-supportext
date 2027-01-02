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

// Where a Transform or CornerPin is worth a GPU render (ofxsTransform3x3Placement.h, doc/gpu-filters.md, Section 9.6)

#include "ofxsTransform3x3Placement.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <optional>

namespace OFX {
namespace {
enum class Kind
{
    eUnrotated, // aligned with the axes: a move, a scale, a flip, a turn by a multiple of 90 degrees
    eRotated, // any other transform without perspective
    eTwoScales, // unrotated, scaled down by another factor on each axis: at least as cautious as this row
    ePerspective,
    eMotionBlur,
};

constexpr GPUPlacementEnum G = GPUPlacementEnum::eGPUPlacementGPU;
constexpr GPUPlacementEnum C = GPUPlacementEnum::eGPUPlacementOnlyInChain;
constexpr GPUPlacementEnum P = GPUPlacementEnum::eGPUPlacementCPU;

// The timings as answers, one row per kind and scale (the smaller of the two axes'; the scales of a kind in increasing
// order; beyond the last one, its row; eTwoScales and ePerspective have one row).
//
// Each comment gives, per column, two ratios of times, geometric means over 1920x1080 and 3840x2160 (and over CUDA and
// OpenCL): alone / in a chain. Alone: the GPU, with the copies there and back, over the CPU. In a chain: the GPU over
// the CPU with those copies, which a CPU effect between two GPU effects costs. G where alone is at most 1/1.4 on NVIDIA,
// whose reference CPU is slow, and 0.9 on Metal; P where in a chain is above 1.2; else C. "-" is not timed: the
// comment then says where the answer comes from, the more cautious one where there is a choice.
//
// Source, for every row: SupportExt's timings of 2027-01-02, with Cubic, but for 1/64 with Keys: medians of 5 renders
// of transform3x3ProcessGPU() and of the CPU's processor, the copies timed apart. Timed anew: change the row, its
// comment and, if the date or the machine differs, say so there.
struct Row
{
    Kind kind;
    double scale;
    GPUPlacementEnum none, supersampling, exact, feline;
};

// Tesla T4 (driver 580.196.11), CUDA and OpenCL, against 4 threads of a Xeon Platinum 8259CL
constexpr Row kNVIDIA[] = {
    { Kind::eUnrotated,   0.,      C, C, P, C }, // - : below 1/64, its row, and no G
    { Kind::eUnrotated,   1. / 64, C, G, P, C }, // - (1/10's)   0.34/0.27  15.7/10.3  5.37/0.99
    { Kind::eUnrotated,   0.1,     C, G, C, C }, // 14.8/0.01    0.45/0.14  2.64/0.29  2.74/0.76
    { Kind::eUnrotated,   0.25,    C, G, C, C }, // 3.12/0.04    0.36/0.04  1.82/0.23  1.72/0.56
    { Kind::eUnrotated,   0.5,     C, G, C, C }, // 0.99/0.05    0.13/0.03  1.20/0.27  1.21/0.47
    { Kind::eUnrotated,   0.75,    C, C, C, C }, // 0.81/0.07    0.81/0.07  0.95/0.30  1.01/0.49
    { Kind::eUnrotated,   1.,      C, C, C, C }, // 0.86/0.09    0.86/0.09  0.85/0.08  - (renders as None)
    { Kind::eUnrotated,   1.5,     C, C, C, C }, // 0.86/0.11    0.85/0.11  0.85/0.11  - (renders as None)
    { Kind::eRotated,     0.,      C, C, P, C }, // - : below 1/64, its row, and no G
    { Kind::eRotated,     1. / 64, C, G, P, C }, // - (1/10's)   0.37/0.30  5.54/4.67  4.40/1.00
    { Kind::eRotated,     0.1,     C, G, C, C }, // 7.88/0.02    0.41/0.13  1.10/0.21  0.82/0.39
    { Kind::eRotated,     0.25,    C, G, G, G }, // 1.49/0.05    0.36/0.06  0.67/0.16  0.40/0.22
    { Kind::eRotated,     0.5,     G, G, G, G }, // 0.55/0.04    0.12/0.03  0.38/0.12  0.24/0.13
    { Kind::eRotated,     0.75,    G, G, G, G }, // 0.35/0.04    0.35/0.04  0.31/0.13  0.25/0.14
    { Kind::eRotated,     1.,      G, G, G, G }, // 0.29/0.04    - - - (render as None)
    { Kind::eRotated,     1.5,     G, G, G, G }, // 0.22/0.04    0.22/0.04  0.22/0.04  - (renders as None)
    { Kind::eTwoScales,   0.8,     C, C, C, C }, // 0.75/0.08    0.75/0.08  0.78/0.29  - (3/4's), 1.2 x 0.8
    { Kind::ePerspective, 1.,      G, G, G, G }, // 0.34/0.04    0.40/0.32  0.53/0.32  0.49/0.42, a keystone
    { Kind::eMotionBlur,  0.,      C, C, P, C }, // - : as without blur
    { Kind::eMotionBlur,  1. / 64, C, G, P, C }, // - : as without blur
    { Kind::eMotionBlur,  0.1,     G, G, G, G }, // - : 1/2's (the copies count little beside a blur, and the GPU alone is
                                                 //     2.5 times faster or more when rotated by this scale)
    { Kind::eMotionBlur,  0.5,     G, G, G, G }, // 0.06/0.05    0.06/0.06  0.16/0.15  0.12/0.12, rotated
    { Kind::eMotionBlur,  1.,      G, G, G, G }, // 0.05/0.05    0.04/0.04  0.04/0.04  - (renders as None), a move
};

// Apple M5 Pro, Metal, against its 18 CPU threads
constexpr Row kMetal[] = {
    { Kind::eUnrotated,   0.,      C, P, P, P }, // - : below 1/64, its row
    { Kind::eUnrotated,   1. / 64, C, P, P, P }, // - (1/10's)   1.53/1.47  24.5/21.5  5.64/3.60
    { Kind::eUnrotated,   0.1,     C, C, P, P }, // 6.66/0.20    0.97/0.54  3.56/1.59  5.71/3.83
    { Kind::eUnrotated,   0.25,    C, C, P, P }, // 3.73/0.31    1.04/0.51  3.17/1.46  5.66/3.85
    { Kind::eUnrotated,   0.5,     C, G, P, P }, // 1.93/0.39    0.74/0.56  2.26/1.22  3.43/2.51
    { Kind::eUnrotated,   0.75,    C, C, P, P }, // 2.91/1.07    2.04/0.62  2.19/1.32  2.89/2.24
    { Kind::eUnrotated,   1.,      C, C, C, C }, // 3.27/1.00    2.98/0.75  2.93/0.77  - (renders as None)
    { Kind::eUnrotated,   1.5,     C, C, C, C }, // 3.59/1.02    3.44/0.99  3.61/1.02  - (renders as None)
    { Kind::eRotated,     0.,      C, P, P, P }, // - : below 1/64, its row
    { Kind::eRotated,     1. / 64, C, P, P, P }, // - (1/10's)   1.59/1.53  7.62/7.51  4.65/3.28
    { Kind::eRotated,     0.1,     C, G, C, P }, // 5.83/0.20    0.62/0.38  1.97/1.06  2.67/2.13
    { Kind::eRotated,     0.25,    C, G, C, P }, // 1.50/0.24    0.68/0.34  1.42/0.80  1.90/1.57
    { Kind::eRotated,     0.5,     G, G, C, C }, // 0.76/0.23    0.88/0.65  1.19/0.77  0.92/0.79
    { Kind::eRotated,     0.75,    G, G, C, C }, // 0.78/0.32    0.72/0.28  1.05/0.73  0.97/0.84
    { Kind::eRotated,     1.,      G, G, G, G }, // 0.73/0.33    - - - (render as None)
    { Kind::eRotated,     1.5,     C, C, C, C }, // 1.19/0.54    1.19/0.54  1.21/0.55  - (renders as None)
    { Kind::eTwoScales,   0.8,     C, C, P, P }, // 2.64/0.73    2.93/0.74  3.39/1.75  - (3/4's), 1.2 x 0.8
    { Kind::ePerspective, 1.,      C, P, P, P }, // 1.16/0.44    3.41/3.17  5.43/4.07  6.66/6.13, a keystone
    { Kind::eMotionBlur,  0.,      C, P, P, P }, // - : as without blur
    { Kind::eMotionBlur,  1. / 64, C, P, P, P }, // - : as without blur
    { Kind::eMotionBlur,  0.1,     C, C, P, P }, // - : the more cautious of 1/2's and of the rotated one without blur
    { Kind::eMotionBlur,  0.25,    C, C, P, P }, // - : the same
    { Kind::eMotionBlur,  0.5,     C, C, P, C }, // 0.901/0.87   1.19/1.17  2.31/2.27  1.19/1.19, rotated
    { Kind::eMotionBlur,  1.,      C, G, G, G }, // 1.04/1.02    0.84/0.83  0.82/0.81  0.66/0.65, a move
    { Kind::eMotionBlur,  1.5,     C, C, C, C }, // - : not timed; without blur, an enlargement gains less than scale 1
};

// Two scales closer than this, relatively, are the same one: above the rounding of a matrix
constexpr double kSameScale = 1e-6;

struct Table
{
    const Row* first;
    const Row* last;
};

Table
timingsTable(Transform3x3TimingsEnum timings)
{
    return (timings == Transform3x3TimingsEnum::eTransform3x3TimingsMetal) ? Table{ std::begin(kMetal), std::end(kMetal) }
           : Table{ std::begin(kNVIDIA), std::end(kNVIDIA) };
}

// The more cautious of two answers (GPUPlacementEnum's order)
GPUPlacementEnum
cautious(GPUPlacementEnum a,
         GPUPlacementEnum b)
{
    return (std::max)(a, b);
}

// The answer of a row for a Downscale Filtering and a filter
GPUPlacementEnum
answer(const Row& r,
       FilterDownscaleEnum downscale,
       FilterEnum filter)
{
    if ( (downscale == eFilterDownscaleNone) || (filter == eFilterImpulse) ) { // Impulse renders as None
        return r.none;
    }
    switch (downscale) {
    case eFilterDownscaleSupersampling:

        return r.supersampling;
    case eFilterDownscaleFeline:

        return r.feline;
    default: // Exact
        // in perspective, only Cubic is clearly faster (NVIDIA, Keys: 0.99/0.84); the other filters are not timed
        return ( (r.kind == Kind::ePerspective) && (filter != eFilterCubic) ) ? cautious(r.exact, C) : r.exact;
    }
}

// The answer of a kind at a scale: its row's, or the more cautious of the rows around it
GPUPlacementEnum
lookUp(const Table& t,
       Kind kind,
       double scale,
       FilterDownscaleEnum downscale,
       FilterEnum filter)
{
    std::optional<GPUPlacementEnum> below;
    for (const Row* r = t.first; r != t.last; ++r) {
        if (r->kind != kind) {
            continue;
        }
        const GPUPlacementEnum a = answer(*r, downscale, filter);
        if (std::abs(scale - r->scale) <= kSameScale * r->scale) {
            return a;
        }
        if (scale < r->scale) {
            return below ? cautious(*below, a) : a;
        }
        below = a;
    }

    return below.value_or(C);
}
} // namespace

GPUPlacementEnum
transform3x3Placement(const Matrix3x3& H,
                      FilterDownscaleEnum downscale,
                      FilterEnum filter,
                      bool motionBlur,
                      Transform3x3TimingsEnum timings)
{
    const Table t = timingsTable(timings);
    for (double v : H.m) {
        if ( !std::isfinite(v) ) {
            return C;
        }
    }
    if ( ofxsFilterHasPerspective(H) ) {
        return lookUp(t, Kind::ePerspective, 1., downscale, filter);
    }
    // the singular values of the linear part, from the output to the source: the inverses of the scales
    const double a = H(0,0), b = H(0,1), c = H(1,0), d = H(1,1);
    const double p = std::hypot(a + d, c - b), q = std::hypot(a - d, c + b);
    const double larger = (p + q) / 2. / std::abs( H(2,2) );
    const double smaller = std::abs(p - q) / 2. / std::abs( H(2,2) );
    if ( !(larger > 0.) || !std::isfinite(larger) ) {
        return C;
    }
    const double scale = 1. / larger;
    if (motionBlur) {
        return lookUp(t, Kind::eMotionBlur, scale, downscale, filter);
    }
    const bool twoScales = smaller < larger * (1. - kSameScale);
    if ( !ofxsFilterIsAxisAligned(H) && !ofxsFilterIsAxisSwapped(H) ) {
        // rotated or skewed (a skew has two scales, one on each side of 1)
        const GPUPlacementEnum ret = lookUp(t, Kind::eRotated, scale, downscale, filter);

        return twoScales ? cautious( ret, lookUp(t, Kind::eRotated, 1. / smaller, downscale, filter) ) : ret;
    }
    const GPUPlacementEnum ret = lookUp(t, Kind::eUnrotated, scale, downscale, filter);

    return (twoScales && scale < 1. - kSameScale) ? cautious( ret, lookUp(t, Kind::eTwoScales, scale, downscale, filter) ) : ret;
}

GPUPlacementEnum
transform3x3PlacementVarying(FilterDownscaleEnum downscale,
                             FilterEnum filter,
                             bool motionBlur,
                             bool perspective,
                             Transform3x3TimingsEnum timings)
{
    const Table t = timingsTable(timings);
    if ( perspective && (lookUp(t, Kind::ePerspective, 1., downscale, filter) == P) ) {
        return P;
    }
    std::optional<GPUPlacementEnum> all;
    for (const Row* r = t.first; r != t.last; ++r) {
        const bool used = (r->kind == Kind::ePerspective) ? perspective
                          : (r->scale >= 0.1) && ( (r->kind == Kind::eMotionBlur) == motionBlur );
        if (!used) {
            continue;
        }
        const GPUPlacementEnum a = answer(*r, downscale, filter);
        if (all && (*all != a) ) {
            return C;
        }
        all = a;
    }

    return all.value_or(C);
}
} // namespace OFX
