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
 * Provisional OFX properties for the GPU APIs that OFX doesn't define yet (doc/gpu-layer.md, Sections 6.6 and 6.7):
 * HIP and SYCL. DRAFT: these names and their values are SupportExt's proposal, not part of any OFX release; a host
 * that doesn't know them ignores them. They are defined only where OFXS_GPU_PROVISIONAL_APIS is defined, which no
 * build option of SupportExt or of its consumers does: the tests define it. They are modelled on the CUDA properties
 * of ofxGPURender.h:
 * - kOfxImageEffectPropHIPRenderSupported: a plug-in or host property, "false" or "true", as
 *   kOfxImageEffectPropCudaRenderSupported;
 * - kOfxImageEffectPropHIPEnabled: an int of the render actions' inArgs, 1 when the host renders the action with
 *   HIP, its images then being HIP device pointers;
 * - kOfxImageEffectPropHIPStream: a pointer of the render actions' inArgs, the hipStream_t that the plug-in enqueues
 *   its work on, always set when kOfxImageEffectPropHIPEnabled is 1; the plug-in doesn't wait for its work;
 * - kOfxImageEffectPropSYCLRenderSupported, kOfxImageEffectPropSYCLEnabled and kOfxImageEffectPropSYCLQueue: the same
 *   for SYCL 2020, the queue a sycl::queue* of an in-order queue, its images USM device pointers of the queue's
 *   context; the host and the plug-in must use the same SYCL implementation, since a sycl::queue is a C++ object.
 * The Support library's RenderArguments carries none of them: a plug-in reads them only where its host library does,
 * and passes the stream or queue to OFX::GPURender(api, queue).
 */

#ifndef openfx_supportext_ofxsGPUProvisional_h
#define openfx_supportext_ofxsGPUProvisional_h

#ifdef OFXS_GPU_PROVISIONAL_APIS
#define kOfxImageEffectPropHIPRenderSupported "OfxImageEffectPropHIPRenderSupported"
#define kOfxImageEffectPropHIPEnabled "OfxImageEffectPropHIPEnabled"
#define kOfxImageEffectPropHIPStream "OfxImageEffectPropHIPStream"
#define kOfxImageEffectPropSYCLRenderSupported "OfxImageEffectPropSYCLRenderSupported"
#define kOfxImageEffectPropSYCLEnabled "OfxImageEffectPropSYCLEnabled"
#define kOfxImageEffectPropSYCLQueue "OfxImageEffectPropSYCLQueue"
#endif

#endif // openfx_supportext_ofxsGPUProvisional_h
