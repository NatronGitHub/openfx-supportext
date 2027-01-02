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
 * The APIs come from the plug-in, as its describe declared them (its version's GPUApiSet), never from the instance:
 * OFX 1.5.1 defines the "supported" properties on the descriptor only, and a host may give the instance its own
 * default or none. The rules turn its GPU APIs off while one of them matches and none of that rule's own parameters
 * varies (neither animated, keyed nor driven by an expression: kOfxParamPropIsAnimating, keys, or a host that doesn't
 * know the property). A host may ignore the write (OFX 1.4) or keep the descriptor's value, so the render's
 * check, checkRender(), is the guarantee: it fails a GPU render that a rule refuses at its time, or of an API that the
 * plug-in didn't declare, with kOfxStatGPURenderFailed, before any image is fetched.
 *
 * A plug-in may also tell the host where the GPU is worth it (placeWith(), GPUPlacementEnum). It is a hint: the host
 * chooses the device. It never says whether the GPU can render, and checkRender() doesn't look at it.
 */

#ifndef openfx_supportext_ofxsGPUDecision_h
#define openfx_supportext_ofxsGPUDecision_h

#include <functional>
#include <initializer_list>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "ofxsGPUApi.h"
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

/// Where an instance that the GPU can render is worth rendering (GPUInstanceDecision::placeWith()): a hint to the host,
/// which chooses, in kNatronOfxImageEffectPropGPUPreference (ofxNatron.h), whose values these are
enum class GPUPlacementEnum
{
    eGPUPlacementGPU = 0, ///< on the GPU, even alone between CPU effects
    /// on the GPU only next to effects that render there: alone, the copies to the GPU and back cost more than it saves
    eGPUPlacementOnlyInChain = 1,
    eGPUPlacementCPU = 2, ///< on the CPU: slower on the GPU even next to GPU effects
};

class GPUInstanceDecision
{
public:
    /// apis: the APIs that the plug-in version's describe declared, as ofxsGPUDescribe() declared them (the
    /// APIs of ofxsGPUAvailable(): Transform3x3GPUApis(), say), or the empty set for a version that declares none.
    /// Writes nothing.
    GPUInstanceDecision(ImageEffect& effect, const GPUApiSet& apis);

    /// The CPU is needed where param has one of these option indices
    void cpuWhen(ChoiceParam& param, std::initializer_list<int> options);

    /// The CPU is needed where needs(time) is true. params: the parameters that needs reads, whose changes
    /// changedParam() follows (null entries, parameters that the plug-in doesn't have, are left out). While one of them
    /// varies, this rule doesn't turn the GPU off, but another one can. A predicate that reads a clip (its components,
    /// say) is followed by changedClip().
    void cpuWhen(std::initializer_list<ValueParam*> params, std::function<bool(double)> needs);

    /// Where the instance is worth rendering, for a plug-in whose answer depends on its parameters. At most one placement per
    /// instance, given in the constructor, before its update(). cpuWhen() wins: where a rule needs the CPU, placement is
    /// not asked. One answer for every declared API, since the property has one value.
    /// params: the parameters that placement reads, whose changes changedParam() follows (null entries are left out;
    /// none for a constant answer). What it reads of a clip is followed by changedClip().
    /// placement(time): update() calls it once, with its own time (that of the change, or what the constructor gives),
    /// and the answer holds for the whole instance, at every time, until the next change. So where one of its
    /// parameters varies(), it answers for all the values, or eGPUPlacementOnlyInChain if it can't tell. Some frames
    /// may still be worth another answer: those where nothing moves, in a shot with motion blur.
    void placeWith(const std::vector<ValueParam*>& params, std::function<GPUPlacementEnum(double)> placement);

    /// placeWith() for a plug-in that is worth the GPU only next to GPU effects, whatever its parameters. Its describe
    /// calls ofxsGPUDescribeOnlyInChain() (ofxsGPU.h) with the same APIs
    void placeOnlyInChain() { placeWith( {}, [](double) { return GPUPlacementEnum::eGPUPlacementOnlyInChain; } ); }

    /// Whether one of params (null entries left out) may vary with time: animated (kOfxParamPropIsAnimating, which a
    /// host may also set for an expression or a link), keyed, or on a host that doesn't know the property. False for an
    /// expression or a link that the host doesn't report so: a placement is then that of one time.
    static bool varies(const std::vector<ValueParam*>& params);

    /// Sets the instance's properties of the declared APIs: "false" while a rule whose own parameters don't vary
    /// matches at time, else "true" (CUDA: its stream too). With a placement, kNatronOfxImageEffectPropGPUPreference
    /// is set to it too, or to 0 where the APIs are "false". A host that refuses that property (or a build whose openfx
    /// lacks it) gets no hint: the APIs are then "false" unless the placement is eGPUPlacementGPU, though a host that
    /// reads the descriptor only still renders on the GPU. Without one, it isn't written. Nothing without declared
    /// APIs. OpenGL is not one of these APIs: a plug-in's own OpenGL render keeps its "supported" property, but
    /// kNatronOfxImageEffectPropGPUPreference applies to it too.
    /// Call it from the constructor, changedParam() and changedClip() only (the two functions below), never in a render.
    void update(double time);

    /// update(args.time) if name is the name of a parameter of a rule or of the placement
    void changedParam(const InstanceChangedArgs& args, const std::string& name);

    /// update(args.time), for the plug-in's changedClip(): a predicate may read the clips
    void changedClip(const InstanceChangedArgs& args);

    /// Whether the rules need the CPU at time
    bool needsCPU(double time) const;

    /// The render's check, its first call: throws kOfxStatGPURenderFailed for a GPU render (any GPU API enabled in
    /// args) whose time needs the CPU, of an API that isn't declared, or of Metal textures (the GPU layer declares
    /// buffers only); nothing for a CPU render. The render arguments show no HIP or SYCL render (ofxsGPUProvisional.h),
    /// which starts from its stream or queue: such a render calls needsCPU() itself
    void checkRender(const RenderArguments& args) const;

    /// The declared APIs (Transform3x3Plugin::purgeCaches() asks whether there is any)
    const GPUApiSet& apis() const { return _apis; }
    bool declaresAny() const { return !_apis.empty(); }

private:
    struct Rule
    {
        std::vector<ValueParam*> params; // (not owned)
        std::function<bool(double)> needs;
    };

    ImageEffect* _effect; // (not owned; a pointer, so that the decision copies and moves: C.12)
    GPUApiSet _apis;
    std::vector<Rule> _rules;
    std::vector<ValueParam*> _placementParams; // (not owned)
    std::function<GPUPlacementEnum(double)> _placement; // empty: none
};
} // namespace OFX

#endif // openfx_supportext_ofxsGPUDecision_h
