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
 * The power of a float-float number, in the GPU kernel dialect (ofxsGPUDialect.h), for the formulas that the CPU
 * computes in double, such as a gamma (doc/gpu-layer.md, Section 3.3). Defines no kernel.
 */

#ifndef openfx_supportext_gpu_ofxsGPUPow_h
#define openfx_supportext_gpu_ofxsGPUPow_h

#include "ofxsGPUDialect.h"

// x^y for float-float x > 0 and y (|lo| at most half an ulp of hi), in float. The caller must keep |y| <= 2^16, which
// isn't checked here: beyond it the error grows (3.7e-5 at 1e6), and a y that is infinite, such as 1 / gamma for a
// gamma of 0, or above about 1e26 can give NaN where the power is 0 or 1.
// It is the device's pow(x.hi, y.hi) times e^d, d = y.hi x.lo / x.hi + y.lo ln(x.hi), by its series to the second
// order. Without that factor, pow(x.hi, y.hi) is off by up to |y| 2^-24 (x.lo) and 104 2^-24 (y.lo, where the result
// is neither 0 nor infinite): 6e-6 for y = 100, whose y.lo is 0. With it, the error of a normal result is pow's own
// (at most 16 ulp in OpenCL and Metal), plus less than 1e-7: |d| < 2^-8 + 104 2^-24, so that the next term, d^3 / 6, is
// below 1.1e-8.
// The result is the plain pow(x.hi, y.hi) where the factor has no meaning: x.hi 0, negative, subnormal, infinite or
// NaN, or a power that is infinite or NaN. So where only the plain pow overflows, the result is infinite though x^y may
// be below FLT_MAX, by up to 0.4 % at y = 2^16; and on a device that flushes subnormals to 0, it is 0 where only the
// plain pow is subnormal. Such a device also loses x.lo where x.hi is below about 2^-102, which makes the 1e-7 above
// 1.5e-7.
OFXS_GPU_FUNC float
ofxsGPUFFPow(OfxsGPUFF x,
             OfxsGPUFF y)
{
    const float p = pow(x.hi, y.hi);

    if ( !(x.hi >= OFXS_GPU_FLT_MIN) || !(x.hi <= OFXS_GPU_FLT_MAX) || !isfinite(p) ) {
        return p;
    }
    float d = y.hi * (x.lo / x.hi);
    if (y.lo != 0.f) {
        d = d + y.lo * log(x.hi);
    }

    return p + p * (d + 0.5f * d * d);
}

#endif // openfx_supportext_gpu_ofxsGPUPow_h
