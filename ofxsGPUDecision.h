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
 * OFX::GPUInstanceDecision (doc/gpu-filters.md, Section 9): the one writer of an instance's GPU "supported"
 * properties, and the render's per-frame check, both from declared rules: a Choice parameter and the options that
 * need the CPU, or a predicate of the render time and the parameters that it reads. Needs only the Support library (no GPU backend), so that a plug-in base class such as
 * Transform3x3Plugin holds one whether or not its plug-ins link the GPU layer.
 *
 * The instance turns its GPU APIs off only while no rule's parameter varies (neither animated, keyed nor driven by an
 * expression: kOfxParamPropIsAnimating, keys, or a host that doesn't know the property) and a rule matches. A host
 * may ignore the write (OFX 1.4) or keep the descriptor's value, so the render's check, checkRender(), is the
 * guarantee: it fails a GPU render that a rule refuses at its time, or whose API the instance doesn't declare, with
 * kOfxStatGPURenderFailed, before any image is fetched.
 */

#ifndef openfx_supportext_ofxsGPUDecision_h
#define openfx_supportext_ofxsGPUDecision_h

#include <functional>
#include <initializer_list>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "ofxsImageEffect.h"

namespace OFX {
namespace ofxsGPUDecisionDetail {
template <class E, class = void>
struct HasInstanceSetters
    : std::false_type
{
};

template <class E>
struct HasInstanceSetters<E, std::void_t<decltype( std::declval<E&>().setSupportsOpenCLImagesRender(false) ),
                                         decltype( std::declval<E&>().setSupportsMetalRender(false) )> >
    : std::true_type
{
};
} // namespace ofxsGPUDecisionDetail
// openfx defines no feature macro for the instance setters, so this is the check (as in ofxsParamHelpers.h)
static_assert(ofxsGPUDecisionDetail::HasInstanceSetters<ImageEffect>::value,
              "SupportExt needs NatronGitHub openfx 74a419e9 (2026-12-26) or later, whose Support library has the "
              "instance setters ImageEffect::setSupportsOpenCLRender() and the others");

class GPUInstanceDecision
{
public:
    /// Reads the instance's inherited GPU "supported" properties (what the descriptor declared; none on a host that
    /// lacks them): the APIs that the instance may declare. Writes nothing.
    explicit GPUInstanceDecision(ImageEffect& effect);

    /// The CPU is needed where param has one of these option indices
    void cpuWhen(ChoiceParam& param, std::initializer_list<int> options);

    /// The CPU is needed where needs(time) is true. params: the parameters that needs reads, which keep the GPU
    /// declared while one of them varies, and whose changes changedParam() follows (null entries, parameters that the
    /// plug-in doesn't have, are left out). A predicate that reads a clip (its components, say) is followed by
    /// changedClip().
    void cpuWhen(std::initializer_list<ValueParam*> params, std::function<bool(double)> needs);

    /// Sets the instance's properties from the rules: "false" for every declared API, both of its modes, while no
    /// rule's parameter varies and a rule matches at time; else "true" for the declared ones. Nothing without rules
    /// or declared APIs.
    void update(double time);

    /// update(args.time) if name is the name of a rule's parameter
    void changedParam(const InstanceChangedArgs& args, const std::string& name);

    /// update(args.time), for the plug-in's changedClip(): a predicate may read the clips
    void changedClip(const InstanceChangedArgs& args);

    /// Whether the rules need the CPU at time
    bool needsCPU(double time) const;

    /// The render's check, its first call: throws kOfxStatGPURenderFailed for a GPU render (any GPU API enabled in
    /// args) whose time needs the CPU, or whose API the instance doesn't declare; nothing for a CPU render
    void checkRender(const RenderArguments& args) const;

    /// Whether the instance may declare a GPU API (its describe declared one; Transform3x3Plugin::purgeCaches() asks)
    bool declaresAny() const
    {
        return _openCL || _openCLImages || _metal || _metalTexture || _cuda || _cudaStream || _hip || _sycl;
    }

    /// the declared APIs, for the tests
    bool declaresOpenCL() const { return _openCL; }
    bool declaresOpenCLImages() const { return _openCLImages; }
    bool declaresMetal() const { return _metal; }
    bool declaresMetalTexture() const { return _metalTexture; }
    bool declaresCuda() const { return _cuda; }
    bool declaresCudaStream() const { return _cudaStream; }
    /// the provisional HIP and SYCL APIs (ofxsGPUProvisional.h): declared only with OFXS_GPU_PROVISIONAL_APIS. The
    /// render arguments carry neither (a HIP or SYCL render starts from its stream or queue), so checkRender() can't
    /// see such a render: its render calls needsCPU() itself
    bool declaresHIP() const { return _hip; }
    bool declaresSYCL() const { return _sycl; }

private:
    struct Rule
    {
        std::vector<ValueParam*> params; // (not owned)
        std::function<bool(double)> needs;
    };

    bool varies() const;

    ImageEffect* _effect; // (not owned; a pointer, so that the decision copies and moves: C.12)
    bool _openCL;
    bool _openCLImages;
    bool _metal;
    bool _metalTexture;
    bool _cuda;
    bool _cudaStream;
    bool _hip = false;
    bool _sycl = false;
    std::vector<Rule> _rules;
};
} // namespace OFX

#endif // openfx_supportext_ofxsGPUDecision_h
