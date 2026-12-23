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

#include <cassert>

namespace OFX {
namespace MultiPlane {
namespace {

// The hint of the channel option label of inputName.
std::string
getInputChannelHint(const std::string& label,
                    const std::string& inputName)
{
    return label + " of " + inputName + ".";
}

// The options of a None + channels menu of inputName: None, then each channel of planes, named by
// ImagePlaneDesc::getChannelOption(), with the hint getInputChannelHint().
std::vector<ChoiceOption>
getInputChannelOptions(const std::vector<ImagePlaneDesc>& planes,
                       const std::string& inputName)
{
    std::vector<ChoiceOption> options = { {kMultiPlanePlaneParamOptionNone, kMultiPlanePlaneParamOptionNoneLabel, "No channel."} };
    for (const ImagePlaneDesc& plane : planes) {
        for (int k = 0; k < plane.getNumComponents(); ++k) {
            ChoiceOption o;
            plane.getChannelOption(k, &o.name, &o.label);
            o.hint = getInputChannelHint(o.label, inputName);
            options.push_back(o);
        }
    }

    return options;
}

// The layers of clip other than the color layer, in the order the host gives them (none when clip is null or
// not connected).
std::vector<ImagePlaneDesc>
getClipOtherPlanes(const Clip* clip)
{
    std::vector<ImagePlaneDesc> planes;
    if ( !clip || !clip->isConnected() ) {
        return planes;
    }
    std::vector<std::string> present;
    clip->getPlanesPresent(&present);
    for (const std::string& p : present) {
        if ( !ImagePlaneDesc::isColorPlane(p) ) {
            const ImagePlaneDesc plane = ImagePlaneDesc::mapOFXPlaneStringToPlane(p);
            if (plane) {
                planes.push_back(plane);
            }
        }
    }

    return planes;
}

// The layers of an InputChannelMenu::eInputLayers menu: the color layer, then the other layers of input (none when it
// is null or disconnected)
std::vector<ImagePlaneDesc>
getInputLayers(const Clip* input)
{
    std::vector<ImagePlaneDesc> planes = {ImagePlaneDesc::getRGBAComponents()};
    for ( const ImagePlaneDesc& plane : getClipOtherPlanes(input) ) {
        planes.push_back(plane);
    }

    return planes;
}
} // namespace

const std::string&
getColorPlaneString()
{
    static const std::string s = ImagePlaneDesc::mapPlaneToOFXPlaneString( ImagePlaneDesc::getRGBAComponents() );

    return s;
}

int
getColorChannelComponentIndex(PixelComponentEnum components,
                              int rgbaIndex)
{
    switch (components) {
    case ePixelComponentRGBA:
        return (0 <= rgbaIndex && rgbaIndex < 4) ? rgbaIndex : -1;
    case ePixelComponentRGB:
        return (0 <= rgbaIndex && rgbaIndex < 3) ? rgbaIndex : -1;
    case ePixelComponentAlpha:
        return (rgbaIndex == 3) ? 0 : -1;
#ifdef OFX_EXTENSIONS_NATRON
    case ePixelComponentXY:
        // R and G are X and Y
        return (0 <= rgbaIndex && rgbaIndex < 2) ? rgbaIndex : -1;
#endif
    default:
        return -1;
    }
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
            planes.push_back(plane);
        }
    }

    return planes;
}

SelectedOption
getSelectedOption(const ChoiceParam& param,
                  double time)
{
    return getChoiceOption( param, param.getValueAtTime(time) );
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
                // the only color layer of the multiplane menus is RGBA
                assert(c != std::string::npos);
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
                InputChannelMenu menu,
                const Clip* input)
{
    InputChannel r;
    const int i = param.getValueAtTime(time);
    if (i == 0) {
        return r; // None is the first option of every menu
    }
    if (menu == InputChannelMenu::eFixed) {
        // None, R, G, B, A
        if ( (i < 0) || (i > 4) ) {
            r.kind = InputChannel::eKindMissing;

            return r;
        }
        r.kind = InputChannel::eKindChannel;
        r.plane = getColorPlaneString();
        r.index = i - 1;
    } else {
        // None first, then "layer.channel" names
        if ( (i < 0) || ( i >= param.getNOptions() ) ) {
            // also the selected option that is gone (a host with dynamic choices keeps the index when the input
            // loses the layer)
            r.kind = InputChannel::eKindMissing;

            return r;
        }
        const SelectedOption s = getSelectedOption(param, time);
        if ( isNoneOption(s.option, s.byLabel) ) {
            return r;
        }
        if ( !input || !input->isConnected() ) {
            // every channel of a disconnected input is 0, a kept option of a layer that it lost included
            r = findChannelOption(getInputChannelPlanes({}), s.option, s.byLabel);
            r.kind = InputChannel::eKindChannel;

            return r;
        }
        // with the input's layers, only those that the menu lists: a kept option of a layer that the input lost
        // (updateInputChannelMenu()), even a hard-coded one, is missing
        r = findChannelOption( (menu == InputChannelMenu::eInputLayers) ? getInputLayers(input) : getInputChannelPlanes({input}),
                               s.option, s.byLabel );
    }
    // a color channel that the input lacks (a disconnected input gives a mask of 0)
    if ( (r.kind == InputChannel::eKindChannel) && (r.plane == getColorPlaneString()) && input && input->isConnected() &&
         (getColorChannelComponentIndex(input->getPixelComponents(), r.index) < 0) ) {
        r.kind = InputChannel::eKindMissing;
    }

    return r;
}

void
updateInputChannelMenu(ChoiceParam& param,
                       InputChannelMenu menu,
                       const Clip* input,
                       const std::string& inputName)
{
    if ( (menu != InputChannelMenu::eInputLayers) || !hostHasDynamicChoices() ) {
        return;
    }
    // the color channels, and the layers that the input has
    const std::vector<ImagePlaneDesc> layers = getInputLayers(input);
    std::vector<ChoiceOption> options = getInputChannelOptions(layers, inputName);
    // the selected option of a layer that the input lost stays, last, with the hint of the others: the render then fails
    // for it, instead of reading the option that the host would select (Natron 2.6 selects the default, None). The menu
    // is not animated, so its value is the same at any time: getValueAtTime(), since paramGetValue() is only for
    // instanceChanged and interacts (ofxParam.h), and this runs in getClipPreferences().
    const std::size_t nListed = options.size();
    appendMissingSelectedOption( param, param.getValueAtTime(0.), &options );
    if (options.size() > nListed) {
        options.back().hint = getInputChannelHint(options.back().label, inputName);
    }
    std::vector<std::string> labels, hints, names;
    for (const ChoiceOption& o : options) {
        labels.push_back(o.label);
        hints.push_back(o.hint);
        names.push_back(o.name);
    }
    std::vector<std::string> oldLabels, oldNames;
    param.getOptions(&oldLabels, nullptr, &oldNames);
    // A kept option with no other layer: the options are the described ones and that option, which is also what a
    // host gives at load when it appends a saved option that the described ones lack
    // (Factory::setChoiceKeepsMissingOption(), which describeInContextAddInputChannelChoice() calls); Natron then keeps
    // them fixed and removes that option at the end of the load, unless the plug-in sets the options: they are reset
    // though they don't change.
    const bool keptOnDescribed = (options.size() > nListed) && (layers.size() == 1);
    if ( keptOnDescribed || (labels != oldLabels) || ( !oldNames.empty() && (names != oldNames) ) ) {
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
hostHasPlaneSuiteV2()
{
    return getImageEffectHostDescription()->isMultiPlanar && fetchSuite(kFnOfxImageEffectPlaneSuite, 2, true);
}

bool
hostHasDynamicChoices()
{
#ifdef OFX_EXTENSIONS_NATRON
    return getImageEffectHostDescription()->supportsDynamicChoices;
#else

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
                                       InputChannelMenu menu)
{
    // a Choice param, not defineChoiceParamByID(): with the input's layers, updateInputChannelMenu() resets its
    // options at run time, and getInputChannel() reads the selected option by name (getSelectedOption()), not by index
    ChoiceParamDescriptor* param = desc.defineChoiceParam(name);
    param->setLabel(label);
    param->setHint(hint);
    if (menu == InputChannelMenu::eFixed) {
        // the options of getInputChannel() without the multiplane suites
        param->appendOption("None", "No channel.", "none");
        param->appendOption("R", "The red channel.", "r");
        param->appendOption("G", "The green channel.", "g");
        param->appendOption("B", "The blue channel.", "b");
        param->appendOption("A", "The alpha channel.", "a");
    } else {
        std::vector<ImagePlaneDesc> planes = {ImagePlaneDesc::getRGBAComponents()};
        if (menu == InputChannelMenu::eHardCodedLayers) {
            for ( const ImagePlaneDesc* plane : ImagePlaneDesc::getHardCodedNonColorPlanes() ) {
                planes.push_back(*plane);
            }
        }
        for ( const ChoiceOption& o : getInputChannelOptions(planes, inputName) ) {
            param->appendOption(o.label, o.hint, o.name);
        }
    }
    if (menu == InputChannelMenu::eInputLayers) {
        // updateInputChannelMenu() keeps the missing option: a host may give it at load
        setChoiceKeepsMissingOption(param);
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
                                const std::string& maskFromLabel,
                                bool maskFringe)
{
    // the mask layer is a custom layer
    BooleanParamDescriptor* param = desc.defineBooleanParam(kMultiPlaneParamInject);
    param->setLabel(kMultiPlaneParamInjectLabel);
    param->setHint( std::string("Write the mask (as it is, before Invert Mask") + (maskFringe ? " and Fringe" : "") +
                    ") into the channel mask.a of the output (on hosts that support custom layers). "
                    "Without a mask (no Mask input, " + maskFromLabel + " None), nothing is written." );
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
