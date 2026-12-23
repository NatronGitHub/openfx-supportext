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
 * Mask From Input and Inject, for plug-ins that have a Mask input (the MULTIPLANE component,
 * ofxsMaskFromInput.cpp).
 *
 * Mask From Input is a "None + channels" menu of an input: None (the Mask input is the mask), or a
 * channel of the input, which is then the mask. Without the multiplane suites (OFX 1.4 hosts), the
 * menu is the fixed list None, R, G, B, A of the color layer. With them, its options are named by
 * ImagePlaneDesc::getChannelOption(): the color channels, then the hard-coded layers
 * (ImagePlaneDesc::getHardCodedNonColorPlanes()) on hosts without dynamic choices, or the input's
 * layers on hosts with them, refreshed in getClipPreferences() by updateInputChannelMenu()
 * (InputChannelMenu).
 *
 * Inject writes the mask, as it is, into the channel mask.a (the a channel of the "mask" layer) of the output. It is a
 * custom layer, so it needs the multiplane suite V2 (hostHasPlaneSuiteV2()). Its writer, InjectProcessor, is
 * in ofxsInjectProcessor.h (it needs ofxsProcessing.H, from openfx's Support/Plugins/include).
 */

#ifndef openfx_supportext_ofxsMaskFromInput_h
#define openfx_supportext_ofxsMaskFromInput_h

#include <string>
#include <vector>

#include "ofxsImageEffect.h"
#include "ofxsMultiPlane.h"

#define kMultiPlaneParamInject "inject"
#define kMultiPlaneParamInjectLabel "Inject"
#define kMultiPlaneInjectPlaneID "mask"
#define kMultiPlaneInjectPlaneChannel "a"

namespace OFX {
namespace MultiPlane {

// The options of a None + channels menu (Factory::describeInContextAddInputChannelChoice()).
enum class InputChannelMenu
{
    eFixed, // None, R, G, B, A of the color layer: hosts without the multiplane suites (OFX 1.4)
    eHardCodedLayers, // None, the color channels and those of the hard-coded layers: no dynamic choices
    eInputLayers, // None, the color channels and those of the input's layers (updateInputChannelMenu())
};

// The OFX plane string of the color layer.
const std::string& getColorPlaneString();

// The component index of RGBA channel rgbaIndex (0 to 3) in an image with these components (Alpha, RGB, RGBA, or XY,
// whose R and G are X and Y), or -1 if it has no such channel.
int getColorChannelComponentIndex(PixelComponentEnum components, int rgbaIndex);

// The layers that a channel option of the multiplane suites can name: the color layer, the hard-coded ones,
// then those of the clips (null or disconnected clips have none), in that order. The first that matches an
// option wins.
std::vector<ImagePlaneDesc> getInputChannelPlanes(const std::vector<const Clip*>& clips);

// The option of a Choice param selected at a time (getChoiceOption() of its value at time).
SelectedOption getSelectedOption(const ChoiceParam& param, double time);

// Is option (a name, or a label when byLabel) the None option of the multiplane menus?
bool isNoneOption(const std::string& option, bool byLabel);

// A channel selected in a None + channels menu.
struct InputChannel
{
    enum KindEnum
    {
        eKindNone = 0, // None
        eKindChannel,
        eKindMissing, // an option that names no channel of the candidate layers or of the input, or a value that
                      // is not an option
    };
    KindEnum kind = eKindNone;
    std::string plane; // its OFX plane string (getColorPlaneString() for the color layer); empty for an option of a
                       // disconnected input that names no color or hard-coded layer (its images are black)
    int index = 0; // the RGBA index in the color layer (getColorChannelComponentIndex() gives its component index),
                   // else the index in the layer
};

// The channel that option (a name, or a label when byLabel) names among planes: eKindChannel, or eKindMissing.
InputChannel findChannelOption(const std::vector<ImagePlaneDesc>& planes, const std::string& option, bool byLabel);

// The channel of input that a None + channels menu, described as menu, selects at time. The options of the
// multiplane menus are looked up among the layers that the menu lists: the color layer and input's layers for
// InputChannelMenu::eInputLayers, getInputChannelPlanes({input}) for eHardCodedLayers. A color channel that a connected
// input lacks (the alpha of an RGB input), or a layer that it lost (the option that updateInputChannelMenu() keeps), is
// eKindMissing: the render fails for it. A disconnected input has every channel (its images are black, a mask of 0).
InputChannel getInputChannel(const ChoiceParam& param, double time, InputChannelMenu menu, const Clip* input);

// Refresh a None + channels menu described as InputChannelMenu::eInputLayers with the color channels and input's
// layers (call it from getClipPreferences()); it does nothing for the other menus, and on hosts without dynamic
// choices (OFX 1.4). The options are reset at every update, even when they don't change (below): the host keeps the
// selected option by its name.
// When input no longer has the selected option (it lost the layer, or it is disconnected), the menu keeps that option,
// with the same name and label, after the others (appendMissingSelectedOption()), as
// FetchChoiceParamOptions::keepMissingOption does and under its conditions: getInputChannel() then gives eKindMissing
// for it (a mask of 0 while input is disconnected), instead of the option that the host would select once it is gone
// (Natron 2.6 selects the default, None). When input gets the layer back, the option moves back to its place. A project
// or a preset loaded while its input already lacks the layer is kept too where the host gives the saved option
// (describeInContextAddInputChannelChoice() calls Factory::setChoiceKeepsMissingOption()), with the host's label
// (Natron's is the option's name) until input gets the layer back. The host may remove an option that it appended at
// load unless the plug-in sets that menu's options before the host checks, so the menu sets its options at every
// update, as the MultiPlane menus do (buildChannelMenus()). Other hosts have replaced the option before the menu is
// first rebuilt (Natron 2.6 without the property gives the default, with a warning).
void updateInputChannelMenu(ChoiceParam& param, InputChannelMenu menu, const Clip* input, const std::string& inputName);

// The OFX plane string of the mask layer that Inject writes (kMultiPlaneInjectPlaneID, one channel
// kMultiPlaneInjectPlaneChannel).
const std::string& getInjectPlaneString();

// Does the host have the multiplane suite V2 (custom layers, which Inject writes)? Call it from describe().
bool hostHasPlaneSuiteV2();

// Does the host support dynamic choices (menus that follow the input's layers)? False without
// OFX_EXTENSIONS_NATRON.
bool hostHasDynamicChoices();

namespace Factory {
// A None + channels menu of inputName ("B", "the input"), None by default, not animated and a clip preferences
// slave param, with the options of menu. The channel options are named by ImagePlaneDesc::getChannelOption(), with
// the hint "<label> of <inputName>.". An InputChannelMenu::eInputLayers menu keeps its missing option
// (Factory::setChoiceKeepsMissingOption()).
ChoiceParamDescriptor* describeInContextAddInputChannelChoice(ImageEffectDescriptor& desc,
                                                              PageParamDescriptor* page,
                                                              const std::string& name,
                                                              const std::string& label,
                                                              const std::string& hint,
                                                              const std::string& inputName,
                                                              InputChannelMenu menu);

// The Inject checkbox, off by default, not animated and a clip preferences slave param, for hosts with
// hostHasPlaneSuiteV2(). maskFromLabel is the label of the plug-in's Mask From Input menu, and maskFringe whether
// it has the Fringe param of ofxsMaskDescribeParams(), for the hint.
BooleanParamDescriptor* describeInContextAddInjectParam(ImageEffectDescriptor& desc,
                                                        PageParamDescriptor* page,
                                                        const std::string& maskFromLabel,
                                                        bool maskFringe);
} // namespace Factory
} // namespace MultiPlane
} // namespace OFX

#endif // openfx_supportext_ofxsMaskFromInput_h
