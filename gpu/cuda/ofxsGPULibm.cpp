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
 * The float math functions of the clang-built CUDA kernels (doc/gpu-layer.md, Section 6.5), from LLVM libc's
 * header-only shared math (third_party/llvm-libc, Apache License v2.0 with LLVM Exceptions), which computes each
 * correctly rounded. supportext_gpu_kernels() compiles this file as freestanding C++ for nvptx64-nvidia-cuda into
 * LLVM bitcode, which clang then links into each kernel module (-mlink-builtin-bitcode), so that the PTX calls no
 * external function: the CUDA device library (libdevice) is never read, and no file of NVIDIA's is.
 *
 * Each function has a C name, ofxsCUDA_<name>, that ofxsGPUCUDAClang.h declares for the kernels. errno and the
 * floating-point exception flags, which device code has no use for, are left out (LIBC_MATH). The vendored files are
 * unchanged; the assert.h next to this file stands for the C library's, which a freestanding compile doesn't have.
 */

#define LIBC_MATH (LIBC_MATH_NO_ERRNO | LIBC_MATH_NO_EXCEPT)

#include "shared/math/atan2f.h"
#include "shared/math/cosf.h"
#include "shared/math/exp2f.h"
#include "shared/math/expf.h"
#include "shared/math/fmodf.h"
#include "shared/math/log2f.h"
#include "shared/math/logf.h"
#include "shared/math/powf.h"
#include "shared/math/sinf.h"
#include "shared/math/sinpif.h"
#include "shared/math/cospif.h"

namespace libm = LIBC_NAMESPACE::shared;

extern "C" {
float ofxsCUDA_expf(float x) { return libm::expf(x); }
float ofxsCUDA_exp2f(float x) { return libm::exp2f(x); }
float ofxsCUDA_logf(float x) { return libm::logf(x); }
float ofxsCUDA_log2f(float x) { return libm::log2f(x); }
float ofxsCUDA_powf(float x, float y) { return libm::powf(x, y); }
float ofxsCUDA_sinf(float x) { return libm::sinf(x); }
float ofxsCUDA_cosf(float x) { return libm::cosf(x); }
float ofxsCUDA_sinpif(float x) { return libm::sinpif(x); }
float ofxsCUDA_cospif(float x) { return libm::cospif(x); }
float ofxsCUDA_atan2f(float y, float x) { return libm::atan2f(y, x); }
float ofxsCUDA_fmodf(float x, float y) { return libm::fmodf(x, y); }
}
