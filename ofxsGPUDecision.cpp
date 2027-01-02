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
// Sets kNatronOfxImageEffectPropGPUPreference on the instance. Returns whether the host took it: false too where openfx
// lacks it, or without the Natron extensions
bool
setPreference(ImageEffect& effect,
              GPUPlacementEnum placement)
{
#if defined(OFX_EXTENSIONS_NATRON) && defined(kNatronOfxImageEffectPropGPUPreference)
    static_assert( (static_cast<int>(GPUPlacementEnum::eGPUPlacementGPU) == eGPUPreferenceAlone) &&
                   (static_cast<int>(GPUPlacementEnum::eGPUPlacementOnlyInChain) == eGPUPreferenceInChain) &&
                   (static_cast<int>(GPUPlacementEnum::eGPUPlacementCPU) == eGPUPreferenceCPU), "the same values" );

    return effect.setGPUPreference( static_cast<GPUPreferenceEnum>(placement) );
#else
    (void)effect;
    (void)placement;

    return false;
#endif
}
} // namespace

GPUInstanceDecision::GPUInstanceDecision(ImageEffect& effect,
                                         const GPUApiSet& apis)
    : _effect(&effect)
    , _apis(apis)
{
}

void
GPUInstanceDecision::cpuWhen(ChoiceParam& param,
                             std::initializer_list<int> options)
{
    ChoiceParam* const c = &param;
    std::vector<int> o(options);
    cpuWhen( { c }, [c, o](double time) {
        int v = 0;
        c->getValueAtTime(time, v);

        return std::find(o.begin(), o.end(), v) != o.end();
    } );
}

void
GPUInstanceDecision::cpuWhen(std::initializer_list<ValueParam*> params,
                             std::function<bool(double)> needs)
{
    Rule r{ {}, std::move(needs) };
    for (ValueParam* param : params) {
        if (param) {
            r.params.push_back(param);
        }
    }
    _rules.push_back( std::move(r) );
}

void
GPUInstanceDecision::placeWith(const std::vector<ValueParam*>& params,
                               std::function<GPUPlacementEnum(double)> placement)
{
    _placementParams = params;
    _placement = std::move(placement);
}

bool
GPUInstanceDecision::varies(const std::vector<ValueParam*>& params)
{
    for (ValueParam* param : params) {
        if (!param) {
            continue;
        }
        // a host that doesn't know kOfxParamPropIsAnimating: the parameter may vary (the decision is conservative)
        bool animating = true;
        try {
            animating = param->getIsAnimating();
        } catch (const Exception::PropertyUnknownToHost&) {
        }
        if ( animating || (param->getNumKeys() > 0) ) {
            return true;
        }
    }

    return false;
}

bool
GPUInstanceDecision::needsCPU(double time) const
{
    return std::any_of( _rules.begin(), _rules.end(), [time](const Rule& r) { return r.needs(time); } );
}

void
GPUInstanceDecision::update(double time)
{
    if ( _apis.empty() ) {
        return;
    }
    // a rule turns the GPU off only while its own parameters are constant, so the time doesn't matter then
    bool on = std::none_of( _rules.begin(), _rules.end(), [time](const Rule& r) { return !varies(r.params) && r.needs(time); } );
    if (_placement) {
        // a slower GPU render is no reason for "false", which says that the GPU can't render: the host gets the hint, and
        // chooses. Only a host that doesn't take the hint gets "false"
        const GPUPlacementEnum placement = on ? _placement(time) : GPUPlacementEnum::eGPUPlacementGPU;
        const bool hinted = setPreference(*_effect, placement);
        on = on && ( hinted || (placement == GPUPlacementEnum::eGPUPlacementGPU) );
    }
    // written whether the host gave the instance the descriptor's value, its own default or no property at all (the
    // setters don't throw then): what the plug-in declared, not what the instance holds, is what may be on
    if ( _apis.contains(GPUApiEnum::eGPUApiOpenCL) ) {
        _effect->setSupportsOpenCLRender(on);
    }
    if ( _apis.contains(GPUApiEnum::eGPUApiMetal) ) {
        _effect->setSupportsMetalRender(on);
    }
    if ( _apis.contains(GPUApiEnum::eGPUApiCUDA) ) {
        // with its stream, as ofxsGPUDescribe() declares it
        _effect->setSupportsCudaRender(on);
        _effect->setSupportsCudaStream(on);
    }
#ifdef OFXS_GPU_PROVISIONAL_APIS
    // the provisional properties have no setter in the Support library: set directly, without throwing on a host that
    // doesn't know them (every host, for now)
    if ( _apis.contains(GPUApiEnum::eGPUApiHIP) ) {
        _effect->getPropertySet().propSetString(kOfxImageEffectPropHIPRenderSupported, on ? "true" : "false", false);
    }
    if ( _apis.contains(GPUApiEnum::eGPUApiSYCL) ) {
        _effect->getPropertySet().propSetString(kOfxImageEffectPropSYCLRenderSupported, on ? "true" : "false", false);
    }
#endif
}

void
GPUInstanceDecision::changedParam(const InstanceChangedArgs& args,
                                  const std::string& name)
{
    const auto reads = [&name](const std::vector<ValueParam*>& params) {
        return std::any_of( params.begin(), params.end(), [&name](const ValueParam* p) { return p && (p->getName() == name); } );
    };
    if ( reads(_placementParams) ||
         std::any_of( _rules.begin(), _rules.end(), [&reads](const Rule& r) { return reads(r.params); } ) ) {
        update(args.time);
    }
}

void
GPUInstanceDecision::changedClip(const InstanceChangedArgs& args)
{
    update(args.time);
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
    if ( (openCL && !_apis.contains(GPUApiEnum::eGPUApiOpenCL)) || (metal && !_apis.contains(GPUApiEnum::eGPUApiMetal)) ||
         texture || (cuda && !_apis.contains(GPUApiEnum::eGPUApiCUDA)) || needsCPU(args.time) ) {
        throwSuiteStatusException(kOfxStatGPURenderFailed);
    }
}
} // namespace OFX
