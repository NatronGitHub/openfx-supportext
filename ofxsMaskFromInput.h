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
 * layers on hosts with them, refreshed in getClipPreferences() by updateInputChannelMenu().
 *
 * Inject writes the mask, as it is, into the a channel of the "mask" layer of the output. It is a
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

// An option of a None + channels menu: its label, hint and name (enum).
struct InputChannelOption
{
    std::string label, hint, name;
};

// The options of a None + channels menu of inputName ("B", "the input"): None, then each channel of planes,
// named by ImagePlaneDesc::getChannelOption(), with the hint "<label> of <inputName>.".
std::vector<InputChannelOption> getInputChannelOptions(const std::vector<ImagePlaneDesc>& planes,
                                                       const std::string& inputName);

// The OFX plane string of the color layer.
const std::string& getColorPlaneString();

// The layers of clip other than the color layer, in the order the host gives them (multiplane suites only;
// none when clip is null or not connected).
std::vector<ImagePlaneDesc> getClipOtherPlanes(const Clip* clip);

// The layers that a channel option of the multiplane suites can name: the color layer, the hard-coded ones,
// then those of the clips (null clips are skipped), each once.
std::vector<ImagePlaneDesc> getInputChannelPlanes(const std::vector<const Clip*>& clips);

// The option of param selected at time: its name (enum) on hosts that give names, else its label (*byLabel).
// Empty if the value is not an option.
std::string getSelectedOption(const ChoiceParam& param, double time, bool* byLabel);

// Is option (a name, or a label when byLabel) the None option of the multiplane menus?
bool isNoneOption(const std::string& option, bool byLabel);

// A channel selected in a None + channels menu.
struct InputChannel
{
    enum KindEnum
    {
        eKindNone = 0, // None
        eKindChannel,
        eKindMissing, // an option that names no channel of the candidate layers, or a value that is not an option
    };
    KindEnum kind = eKindNone;
    std::string plane; // its OFX plane string (getColorPlaneString() for the color layer)
    int index = 0; // the RGBA index in the color layer, else the index in the layer
};

// The channel that option (a name, or a label when byLabel) names among planes: eKindChannel, or eKindMissing.
InputChannel findChannelOption(const std::vector<ImagePlaneDesc>& planes, const std::string& option, bool byLabel);

// The channel that a None + channels menu (Factory::describeInContextAddInputChannelChoice()) selects at time.
// multiPlane: the menu was described with the multiplane suites; its options are then looked up among
// getInputChannelPlanes(clips). It does not check that the input has the channel (an RGB input has no alpha).
InputChannel getInputChannel(const ChoiceParam& param, double time, bool multiPlane,
                             const std::vector<const Clip*>& clips);

// Refresh a None + channels menu with the color channels and clip's layers, for hosts with dynamic choices and
// the multiplane suite V2 (call it from getClipPreferences()). The options are reset only when they change: the
// host keeps the selected option by its name.
void updateInputChannelMenu(ChoiceParam& param, const Clip* clip, const std::string& inputName);

// The OFX plane string of the mask layer that Inject writes (kMultiPlaneInjectPlaneID, one channel
// kMultiPlaneInjectPlaneChannel).
const std::string& getInjectPlaneString();

// Does the host have the multiplane suite V2 (custom layers, which Inject writes)? With needDynamicChoices,
// the host must also support dynamic choices (for menus of the input's layers). Call it from describe().
bool hostHasPlaneSuiteV2(bool needDynamicChoices);

namespace Factory {
// A None + channels menu of inputName, None by default, not animated and a clip preferences slave param:
// the fixed list None, R, G, B, A without multiPlane; with it, None and the color channels, then the
// channels of the hard-coded layers when the host has no dynamicChoices (else updateInputChannelMenu() adds
// those of the input).
ChoiceParamDescriptor* describeInContextAddInputChannelChoice(ImageEffectDescriptor& desc,
                                                              PageParamDescriptor* page,
                                                              const std::string& name,
                                                              const std::string& label,
                                                              const std::string& hint,
                                                              const std::string& inputName,
                                                              bool multiPlane,
                                                              bool dynamicChoices);

// The Inject checkbox, off by default, not animated and a clip preferences slave param; maskFromLabel is
// the label of the plug-in's Mask From Input menu, for the hint. Only with hostHasPlaneSuiteV2().
BooleanParamDescriptor* describeInContextAddInjectParam(ImageEffectDescriptor& desc,
                                                        PageParamDescriptor* page,
                                                        const std::string& maskFromLabel);
} // namespace Factory
} // namespace MultiPlane
} // namespace OFX

#endif // openfx_supportext_ofxsMaskFromInput_h
