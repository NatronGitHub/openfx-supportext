/* -*- mode: c++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4; -*- */
/* ***** BEGIN LICENSE BLOCK *****
 * This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
 * (C) 2018-2021 The Natron Developers
 * (C) 2013-2018 INRIA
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
 * Mask From Input and Inject (see ofxsMaskFromInput.h).
 */

#include "ofxsMaskFromInput.h"

#include <algorithm>

namespace OFX {
namespace MultiPlane {

std::vector<InputChannelOption>
getInputChannelOptions(const std::vector<ImagePlaneDesc>& planes,
                       const std::string& inputName)
{
    std::vector<InputChannelOption> options = { {kMultiPlanePlaneParamOptionNoneLabel, "No channel.", kMultiPlanePlaneParamOptionNone} };
    for (const ImagePlaneDesc& plane : planes) {
        for (int k = 0; k < plane.getNumComponents(); ++k) {
            InputChannelOption o;
            plane.getChannelOption(k, &o.name, &o.label);
            o.hint = o.label + " of " + inputName + ".";
            options.push_back(o);
        }
    }

    return options;
}

const std::string&
getColorPlaneString()
{
    static const std::string s = ImagePlaneDesc::mapPlaneToOFXPlaneString( ImagePlaneDesc::getRGBAComponents() );

    return s;
}

std::vector<ImagePlaneDesc>
getClipOtherPlanes(const Clip* clip)
{
    std::vector<ImagePlaneDesc> planes;
#ifdef OFX_EXTENSIONS_NUKE
    if ( !clip || !clip->isConnected() ) {
        return planes;
    }
    std::vector<std::string> present;
    clip->getPlanesPresent(&present);
    for (const std::string& p : present) {
        if ( !ImagePlaneDesc::isColorPlane(p) && ( p != getColorPlaneString() ) ) {
            const ImagePlaneDesc plane = ImagePlaneDesc::mapOFXPlaneStringToPlane(p);
            if (plane) {
                planes.push_back(plane);
            }
        }
    }
#else
    unused(clip);
#endif

    return planes;
}

std::vector<ImagePlaneDesc>
getInputChannelPlanes(const std::vector<const Clip*>& clips)
{
    std::vector<ImagePlaneDesc> planes = {ImagePlaneDesc::getRGBAComponents()};
    for ( const ImagePlaneDesc* plane : ImagePlaneDesc::getHardCodedNonColorPlanes() ) {
        planes.push_back(*plane);
    }
    for (const Clip* clip : clips) {
        for ( const ImagePlaneDesc& plane : getClipOtherPlanes(clip) ) {
            if ( std::find(planes.begin(), planes.end(), plane) == planes.end() ) {
                planes.push_back(plane);
            }
        }
    }

    return planes;
}

std::string
getSelectedOption(const ChoiceParam& param,
                  double time,
                  bool* byLabel)
{
    const int i = param.getValueAtTime(time);
    std::string option;
    *byLabel = false;
    if ( (i < 0) || ( i >= param.getNOptions() ) ) {
        return option;
    }
#ifdef OFX_EXTENSIONS_NATRON
    param.getEnum(i, option);
#endif
    if ( option.empty() ) {
        param.getOption(i, option);
        *byLabel = true;
    }

    return option;
}

bool
isNoneOption(const std::string& option,
             bool byLabel)
{
    // a host without option names (kOfxParamPropChoiceEnum) gives the label of None
    return (option == kMultiPlanePlaneParamOptionNone) || ( byLabel && (option == kMultiPlanePlaneParamOptionNoneLabel) );
}

InputChannel
findChannelOption(const std::vector<ImagePlaneDesc>& planes,
                  const std::string& option,
                  bool byLabel)
{
    InputChannel r;
    r.kind = InputChannel::eKindMissing; // unless it is found
    for (const ImagePlaneDesc& plane : planes) {
        for (int k = 0; k < plane.getNumComponents(); ++k) {
            std::string id, label;
            plane.getChannelOption(k, &id, &label);
            if ( (byLabel ? label : id) != option ) {
                continue;
            }
            if ( plane.isColorPlane() ) {
                static const std::string rgba = "RGBA";
                const std::size_t c = rgba.find(plane.getChannels()[k]);
                if (c == std::string::npos) {
                    return r;
                }
                r.plane = getColorPlaneString();
                r.index = (int)c;
            } else {
                r.plane = ImagePlaneDesc::mapPlaneToOFXPlaneString(plane);
                r.index = k;
            }
            r.kind = InputChannel::eKindChannel;

            return r;
        }
    }

    return r;
}

InputChannel
getInputChannel(const ChoiceParam& param,
                double time,
                bool multiPlane,
                const std::vector<const Clip*>& clips)
{
    InputChannel r;
    const int i = param.getValueAtTime(time);
    if (!multiPlane) {
        // the fixed list: None, R, G, B, A
        if (i == 0) {
            return r;
        }
        if ( (i < 0) || (i > 4) ) {
            r.kind = InputChannel::eKindMissing;

            return r;
        }
        r.kind = InputChannel::eKindChannel;
        r.plane = getColorPlaneString();
        r.index = i - 1;

        return r;
    }
    // None first, then "layer.channel" names
    if (i <= 0) {
        return r;
    }
    if ( i >= param.getNOptions() ) {
        // the selected option is gone (a host with dynamic choices keeps the index when the input loses the layer)
        r.kind = InputChannel::eKindMissing;

        return r;
    }
    bool byLabel = false;
    const std::string option = getSelectedOption(param, time, &byLabel);
    if ( isNoneOption(option, byLabel) ) {
        return r;
    }

    return findChannelOption(getInputChannelPlanes(clips), option, byLabel);
}

void
updateInputChannelMenu(ChoiceParam& param,
                       const Clip* clip,
                       const std::string& inputName)
{
    // the color channels, and the layers that the input has
    std::vector<ImagePlaneDesc> planes = {ImagePlaneDesc::getRGBAComponents()};
    for ( const ImagePlaneDesc& plane : getClipOtherPlanes(clip) ) {
        planes.push_back(plane);
    }
    std::vector<std::string> labels, hints, names;
    for ( const InputChannelOption& o : getInputChannelOptions(planes, inputName) ) {
        labels.push_back(o.label);
        hints.push_back(o.hint);
        names.push_back(o.name);
    }
    std::vector<std::string> oldLabels, oldNames;
    param.getOptions(&oldLabels, nullptr, &oldNames);
    if ( (labels != oldLabels) || ( !oldNames.empty() && (names != oldNames) ) ) {
        // the host keeps the selected option by its name
        param.resetOptions(labels, hints, names);
    }
}

const std::string&
getInjectPlaneString()
{
    static const std::string s = ImagePlaneDesc::mapPlaneToOFXPlaneString( ImagePlaneDesc(kMultiPlaneInjectPlaneID, kMultiPlaneInjectPlaneID, "", std::vector<std::string>{kMultiPlaneInjectPlaneChannel}) );

    return s;
}

bool
hostHasPlaneSuiteV2(bool needDynamicChoices)
{
#ifdef OFX_EXTENSIONS_NUKE
    const ImageEffectHostDescription* host = getImageEffectHostDescription();
    if (!host->isMultiPlanar) {
        return false;
    }
    if (needDynamicChoices) {
#ifdef OFX_EXTENSIONS_NATRON
        if (!host->supportsDynamicChoices) {
            return false;
        }
#else

        return false;
#endif
    }

    return fetchSuite(kFnOfxImageEffectPlaneSuite, 2, true) != nullptr;
#else
    unused(needDynamicChoices);

    return false;
#endif
}

namespace Factory {
ChoiceParamDescriptor*
describeInContextAddInputChannelChoice(ImageEffectDescriptor& desc,
                                       PageParamDescriptor* page,
                                       const std::string& name,
                                       const std::string& label,
                                       const std::string& hint,
                                       const std::string& inputName,
                                       bool multiPlane,
                                       bool dynamicChoices)
{
    ChoiceParamDescriptor* param = desc.defineChoiceParam(name);
    param->setLabel(label);
    param->setHint(hint);
    if (multiPlane) {
        std::vector<ImagePlaneDesc> planes = {ImagePlaneDesc::getRGBAComponents()};
        if (!dynamicChoices) {
            for ( const ImagePlaneDesc* plane : ImagePlaneDesc::getHardCodedNonColorPlanes() ) {
                planes.push_back(*plane);
            }
        }
        for ( const InputChannelOption& o : getInputChannelOptions(planes, inputName) ) {
            param->appendOption(o.label, o.hint, o.name);
        }
    } else {
        // the options of getInputChannel() without the multiplane suites
        param->appendOption("None", "No channel.", "none");
        param->appendOption("R", "The red channel.", "r");
        param->appendOption("G", "The green channel.", "g");
        param->appendOption("B", "The blue channel.", "b");
        param->appendOption("A", "The alpha channel.", "a");
    }
    param->setDefault(0);
    param->setAnimates(false); // the options change with the input's layers
    // the layers that the render reads (getClipComponents()) depend on it
    desc.addClipPreferencesSlaveParam(*param);
    if (page) {
        page->addChild(*param);
    }

    return param;
}

BooleanParamDescriptor*
describeInContextAddInjectParam(ImageEffectDescriptor& desc,
                                PageParamDescriptor* page,
                                const std::string& maskFromLabel)
{
    // the mask layer is a custom layer
    BooleanParamDescriptor* param = desc.defineBooleanParam(kMultiPlaneParamInject);
    param->setLabel(kMultiPlaneParamInjectLabel);
    param->setHint("Write the mask (as it is, before Invert Mask and Fringe) into the a channel of the mask "
                   "layer of the output (on hosts that support custom layers). Without a mask (no Mask input, " +
                   maskFromLabel + " None), nothing is written.");
    param->setDefault(false);
    param->setAnimates(false);
    desc.addClipPreferencesSlaveParam(*param);
    if (page) {
        page->addChild(*param);
    }

    return param;
}
} // namespace Factory
} // namespace MultiPlane
} // namespace OFX
