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
 * The HIP compatibility header of the GPU kernel dialect (doc/gpu-layer.md, Sections 3.2 and 6.6): HIP's kernel
 * language is CUDA's, so this header is CUDA's (ofxsGPUCompatCUDA.h) after HIP's runtime header.
 * supportext_gpu_kernels() compiles a kernel source with it ahead of time, with hipcc for AMD GPUs or with nvcc on
 * HIP's NVIDIA platform (__HIP_PLATFORM_NVIDIA__), through the same wrapper as CUDA's. No kernel uses sub-group
 * operations yet; when one does, the widths are a constant of each code object (Section 3.5).
 */

#ifndef openfx_supportext_gpu_ofxsGPUCompatHIP_h
#define openfx_supportext_gpu_ofxsGPUCompatHIP_h

#include <hip/hip_runtime.h>

#include "ofxsGPUCompatCUDA.h"

#endif // openfx_supportext_gpu_ofxsGPUCompatHIP_h
