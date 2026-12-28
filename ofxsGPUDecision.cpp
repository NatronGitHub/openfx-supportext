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

// OFX::GPUInstanceDecision (ofxsGPUDecision.h, doc/gpu-filters.md, Section 9)

#include "ofxsGPUDecision.h"

#include <algorithm>

#include "ofxGPURender.h"
#include "ofxsGPUProvisional.h" // the HIP and SYCL properties, with OFXS_GPU_PROVISIONAL_APIS

namespace OFX {
namespace {
// the inherited value of an instance's "supported" property: "true" declares; a host that lacks it declares nothing
bool
declared(ImageEffect& effect,
         const char* property)
{
    return effect.getPropertySet().propGetString(property, false) == "true";
}
} // namespace

GPUInstanceDecision::GPUInstanceDecision(ImageEffect& effect)
    : _effect(&effect)
    , _openCL( declared(effect, kOfxImageEffectPropOpenCLRenderSupported) )
    , _openCLImages( declared(effect, kOfxImageEffectPropOpenCLSupported) )
    , _metal( declared(effect, kOfxImageEffectPropMetalRenderSupported) )
    , _metalTexture( declared(effect, kOfxImageEffectPropMetalTextureSupported) )
    , _cuda( declared(effect, kOfxImageEffectPropCudaRenderSupported) )
    , _cudaStream( declared(effect, kOfxImageEffectPropCudaStreamSupported) )
#ifdef OFXS_GPU_PROVISIONAL_APIS
    , _hip( declared(effect, kOfxImageEffectPropHIPRenderSupported) )
    , _sycl( declared(effect, kOfxImageEffectPropSYCLRenderSupported) )
#endif
{
}

void
GPUInstanceDecision::cpuWhen(ChoiceParam& param,
                             std::initializer_list<int> options)
{
    _rules.push_back( Rule{ &param, std::vector<int>(options) } );
}

bool
GPUInstanceDecision::varies() const
{
    for (const Rule& r : _rules) {
        // a host that doesn't know kOfxParamPropIsAnimating: the parameter may vary (the decision is conservative)
        bool animating = true;
        try {
            animating = r.param->getIsAnimating();
        } catch (const Exception::PropertyUnknownToHost&) {
        }
        if ( animating || (r.param->getNumKeys() > 0) ) {
            return true;
        }
    }

    return false;
}

bool
GPUInstanceDecision::needsCPU(double time) const
{
    for (const Rule& r : _rules) {
        int v = 0;
        r.param->getValueAtTime(time, v);
        if ( std::find(r.options.begin(), r.options.end(), v) != r.options.end() ) {
            return true;
        }
    }

    return false;
}

void
GPUInstanceDecision::update(double time)
{
    if ( _rules.empty() || !(_openCL || _openCLImages || _metal || _metalTexture || _cuda || _hip || _sycl) ) {
        return;
    }
    // the parameters are constant when this turns the GPU off, so the time doesn't matter then
    const bool on = varies() || !needsCPU(time);
    // off: every mode of every declared API, since HostSupport and Natron enable an API when either of its modes is
    // "true" (the setters' documentation); on: each mode as the descriptor declared it
    if (_openCL || _openCLImages) {
        _effect->setSupportsOpenCLRender(on && _openCL);
        _effect->setSupportsOpenCLImagesRender(on && _openCLImages);
    }
    if (_metal || _metalTexture) {
        _effect->setSupportsMetalRender(on && _metal);
        _effect->setSupportsMetalTextureRender(on && _metalTexture);
    }
    if (_cuda) {
        _effect->setSupportsCudaRender(on);
        _effect->setSupportsCudaStream(on && _cudaStream);
    }
#ifdef OFXS_GPU_PROVISIONAL_APIS
    // the provisional properties have no setter in the Support library: set directly, without throwing on a host that
    // doesn't know them (every host, for now)
    if (_hip) {
        _effect->getPropertySet().propSetString(kOfxImageEffectPropHIPRenderSupported, on ? "true" : "false", false);
    }
    if (_sycl) {
        _effect->getPropertySet().propSetString(kOfxImageEffectPropSYCLRenderSupported, on ? "true" : "false", false);
    }
#endif
}

void
GPUInstanceDecision::changedParam(const InstanceChangedArgs& args,
                                  const std::string& name)
{
    for (const Rule& r : _rules) {
        if (r.param->getName() == name) {
            update(args.time);

            return;
        }
    }
}

void
GPUInstanceDecision::checkRender(const RenderArguments& args) const
{
    const bool openCL = args.isEnabledOpenCLRender;
    const bool metal = args.isEnabledMetalRender;
    const bool texture = args.isEnabledMetalTextureRender; // kOfxImageEffectPropMetalEnabled is 0 then (ofxGPURender.h)
    const bool cuda = args.isEnabledCudaRender;
    if ( !(openCL || metal || texture || cuda) ) {
        return;
    }
    if ( (openCL && !_openCL && !_openCLImages) || (metal && !_metal) || (texture && !_metalTexture) || (cuda && !_cuda) ||
         needsCPU(args.time) ) {
        throwSuiteStatusException(kOfxStatGPURenderFailed);
    }
}
} // namespace OFX
