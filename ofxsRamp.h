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
 * Ramp helpers: the parameters of a two-point ramp (positions, colours, ramp type),
 * the ramp functions (ofxsRampFunc), and an overlay interact to drag the two points.
 */

#ifndef openfx_supportext_ofxsRamp_h
#define openfx_supportext_ofxsRamp_h

#include <cmath>

#include <ofxsInteract.h>
#include <ofxsImageEffect.h>
#include "ofxsMacros.h"
#include "ofxsOGLTextRenderer.h"
#include "ofxsOGLHiDPI.h"
#include "ofxsInteractCursor.h"
#include "ofxsOverlayDraw.h"
#include "ofxsCurves.h"

#define kParamRampPoint0 "rampPoint0"
#define kParamRampPoint0Label "Point 0"

#define kParamRampColor0 "rampColor0"
#define kParamRampColor0Label "Color 0"

#define kParamRampPoint1 "rampPoint1"
#define kParamRampPoint1Label "Point 1"

#define kParamRampColor1 "rampColor1"
#define kParamRampColor1Label "Color 1"

#define kParamRampType "rampType"
#define kParamRampTypeLabel "Ramp Type", "The type of interpolation used to generate the ramp"
#define kParamRampTypeOptionLinear "Linear", "Linear ramp.", "linear"
#define kParamRampTypeOptionPLinear "PLinear", "Perceptually linear ramp in Rec.709.", "plinear"
#define kParamRampTypeOptionEaseIn "Ease-in", "Catmull-Rom spline, smooth start, linear end (a.k.a. smooth0).", "easein"
#define kParamRampTypeOptionEaseOut "Ease-out", "Catmull-Rom spline, linear start, smooth end (a.k.a. smooth1).", "easeout"
#define kParamRampTypeOptionSmooth "Smooth", "Traditional smoothstep ramp.", "smooth"
#define kParamRampTypeOptionNone "None", "No color gradient.", "none"

#define kParamRampInteractOpen "rampInteractOpen"
#define kParamRampInteractOpenLabel "Show Interact", "If checked, the ramp interact is displayed over the image."

#define kParamRampInteractive "rampInteractive"
#define kParamRampInteractiveLabel "Interactive Update", "If checked, update the parameter values during interaction with the image viewer, else update the values when pen is released."

// old names, for the Ramp plugin only
#define kParamRampPoint0Old "point0"
#define kParamRampColor0Old "color0"
#define kParamRampPoint1Old "point1"
#define kParamRampColor1Old "color1"
#define kParamRampTypeOld "type"
#define kParamRampInteractiveOld "interactive"

namespace OFX {
enum RampTypeEnum
{
    eRampTypeLinear = 0,
    eRampTypePLinear,
    eRampTypeEaseIn,
    eRampTypeEaseOut,
    eRampTypeSmooth,
    eRampTypeNone
};

/// The params of a RampInteractHelper: a plug-in whose ramp params have other names, or another Type param (e.g.
/// with None as its first option), gives its own (see RampInteractHelper's constructors). The defaults are the
/// params of ofxsRampDescribeParams(). The overlay reads the number of Type options from the param when it is created:
/// a Type value outside them shows no overlay.
struct RampInteractParams
{
    const char* point0 = kParamRampPoint0;
    const char* point1 = kParamRampPoint1;
    const char* type = kParamRampType;
    int typeNone = eRampTypeNone; // the Type option without a ramp: no overlay; -1 if the menu has none
    const char* interactOpen = kParamRampInteractOpen; // Show Interact, or NULL: the overlay is always shown
    const char* interactive = kParamRampInteractive; // Interactive Update, or NULL: the points are set during the drag
};

class RampInteractHelper
    : private OFX::InteractAbstract
{
    enum InteractState
    {
        eInteractStateIdle = 0,
        eInteractStateDraggingPoint0,
        eInteractStateDraggingPoint1
    };

    Double2DParam* _point0;
    Double2DParam* _point1;
    ChoiceParam* _type;
    int _typeNone; // RampInteractParams::typeNone
    int _typeCount; // the number of Type options, read at construction
    BooleanParam* _interactOpen; // NULL: always shown
    BooleanParam* _interactive; // NULL: Interactive Update
    BooleanParam* _hiDPI;
    OfxPointD _point0DragPos, _point1DragPos;
    // the params' values: read at penDown, then the last values that this drag set, so that a
    // sub-pixel or pressure-only motion sets nothing
    OfxPointD _point0Written, _point1Written;
    // a pen motion of this drag moved the point; its param is set only if, in addition, the
    // rounded point differs from _point0Written or _point1Written
    bool _dragMoved;
    bool _interactiveDrag;
    OfxPointD _lastMousePos;
    InteractState _state;
    OFX::ImageEffect* _effect;
    OFX::Interact* _interact;
    OFX::InteractCursor _cursor;
    Clip *_dstClip;
    OFX::OverlayDrawModeEnum _drawMode; // set by the descriptor that created the interact, see ofxsOverlayDraw.h

    static RampInteractParams paramsOf(bool oldParams)
    {
        RampInteractParams params;
        if (oldParams) {
            params.point0 = kParamRampPoint0Old;
            params.point1 = kParamRampPoint1Old;
            params.type = kParamRampTypeOld;
            params.interactive = kParamRampInteractiveOld;
        }

        return params;
    }

public:
    /// The params of ofxsRampDescribeParams() (with its old names for the Ramp plug-in: oldParams).
    RampInteractHelper(OFX::ImageEffect* effect,
                       OFX::Interact* interact,
                       bool oldParams = false)
        : RampInteractHelper( effect, interact, paramsOf(oldParams) )
    {
    }

    /// The plug-in's own params.
    RampInteractHelper(OFX::ImageEffect* effect,
                       OFX::Interact* interact,
                       const RampInteractParams& params)
        : _point0(NULL)
        , _point1(NULL)
        , _type(NULL)
        , _typeNone(params.typeNone)
        , _typeCount(0)
        , _interactOpen(NULL)
        , _interactive(NULL)
        , _hiDPI(NULL)
        , _point0DragPos()
        , _point1DragPos()
        , _point0Written()
        , _point1Written()
        , _dragMoved(false)
        , _interactiveDrag(false)
        , _lastMousePos()
        , _state(eInteractStateIdle)
        , _effect(effect)
        , _interact(interact)
        , _dstClip(NULL)
        , _drawMode( OFX::ofxsOverlayDrawModeForNewInteract() )
    {
        _point0 = effect->fetchDouble2DParam(params.point0);
        _point1 = effect->fetchDouble2DParam(params.point1);
        _type = effect->fetchChoiceParam(params.type);
        _typeCount = _type->getNOptions();
        if (params.interactive) {
            _interactive = effect->fetchBooleanParam(params.interactive);
            assert(_interactive);
        }
        if ( effect->paramExists(kParamHiDPI) ) {
            _hiDPI = effect->fetchBooleanParam(kParamHiDPI);
            assert(_hiDPI);
            // not slaved yet: the HiDPI rework is deferred (#100)
        }
        if (params.interactOpen) {
            _interactOpen = _effect->fetchBooleanParam(params.interactOpen);
            assert(_interactOpen);
        }
        assert(_point0 && _point1 && _type);
        assert(_effect && _interact);
        _dstClip = _effect->fetchClip(kOfxImageEffectOutputClipName);
        assert(_dstClip);
        // redraw the overlay when these change from the parameter panel (or an animation)
        _interact->addParamToSlaveTo(_point0);
        _interact->addParamToSlaveTo(_point1);
        _interact->addParamToSlaveTo(_type);
        if (_interactOpen) {
            _interact->addParamToSlaveTo(_interactOpen);
        }
    }

    /** @brief virtual destructor */
    virtual ~RampInteractHelper()
    {
        // fetched clips and params are owned and deleted by the ImageEffect and its ParamSet
    }

    /** @brief the function called to draw in the interact */
    virtual bool draw(const DrawArgs &args) OVERRIDE;

    /** @brief the function called to handle pen motion in the interact

       returns true if the interact trapped the action in some sense. This will block the action being passed to
       any other interact that may share the viewer.
     */
    virtual bool penMotion(const PenArgs &args) OVERRIDE;

    /** @brief the function called to handle pen down events in the interact

       returns true if the interact trapped the action in some sense. This will block the action being passed to
       any other interact that may share the viewer.
     */
    virtual bool penDown(const PenArgs &args) OVERRIDE;

    /** @brief the function called to handle pen up events in the interact

       returns true if the interact trapped the action in some sense. This will block the action being passed to
       any other interact that may share the viewer.
     */
    virtual bool penUp(const PenArgs &args) OVERRIDE;

    /** @brief the function called to handle key down events in the interact

       returns true if the interact trapped the action in some sense. This will block the action being passed to
       any other interact that may share the viewer.
     */
    virtual bool keyDown(const KeyArgs & /*args*/) OVERRIDE { return false; };

    /** @brief the function called to handle key up events in the interact

       returns true if the interact trapped the action in some sense. This will block the action being passed to
       any other interact that may share the viewer.
     */
    virtual bool keyUp(const KeyArgs & /*args*/) OVERRIDE { return false; };

    /** @brief the function called to handle key down repeat events in the interact

       returns true if the interact trapped the action in some sense. This will block the action being passed to
       any other interact that may share the viewer.
     */
    virtual bool keyRepeat(const KeyArgs & /*args*/) OVERRIDE { return false; };

    /** @brief Called when the interact is given input focus */
    virtual void gainFocus(const FocusArgs & /*args*/) OVERRIDE {};

    /** @brief Called when the interact is loses input focus */
    virtual void loseFocus(const FocusArgs &args) OVERRIDE;

private:
    /// Show Interact is checked (if the plug-in has it) and Type is a ramp (see ofxsRamp.cpp).
    bool isShown(double time) const;

    /// Set the param of the dragged point (state) to the rounded drag position, unless it already
    /// has it.
    void setDragValue(InteractState state, const OfxPointD& pscale);

    /// Abandon a drag in progress without setting the params, and release the cursor (as
    /// RectangleInteract::abandonDrag()): the overlay hidden, or the focus lost.
    void abandonDrag()
    {
        _state = eInteractStateIdle;
        _interactiveDrag = false;
        _cursor.release(_interact);
    }
};

typedef OverlayInteractFromHelper<RampInteractHelper> RampInteract;

class RampOverlayDescriptor
    : public DefaultEffectOverlayDescriptor<RampOverlayDescriptor, RampInteract>
{
};

/// Draws with the DrawSuite when the host provides it; register with
/// ofxsSetOverlayInteractDescriptorV2(desc, new RampOverlayDescriptorV2)
class RampOverlayDescriptorV2
    : public DefaultEffectOverlayDescriptorV2<RampOverlayDescriptorV2, RampInteract>
{
};

class RampInteractHelperOldParams
    : public RampInteractHelper
{
public:
    RampInteractHelperOldParams(OFX::ImageEffect* effect,
                                OFX::Interact* interact)
        : RampInteractHelper(effect, interact, true) {}
};

typedef OverlayInteractFromHelper<RampInteractHelperOldParams> RampInteractOldParams;

class RampOverlayDescriptorOldParams
    : public DefaultEffectOverlayDescriptor<RampOverlayDescriptorOldParams, RampInteractOldParams>
{
};

/// Draws with the DrawSuite when the host provides it; register with
/// ofxsSetOverlayInteractDescriptorV2(desc, new RampOverlayDescriptorOldParamsV2)
class RampOverlayDescriptorOldParamsV2
    : public DefaultEffectOverlayDescriptorV2<RampOverlayDescriptorOldParamsV2, RampInteractOldParams>
{
};


// the curve of a ramp type (eRampTypeNone has none: its value is always 1)
constexpr OfxsCurveEnum
ofxsRampCurve(RampTypeEnum type)
{
    return (type == eRampTypePLinear) ? OfxsCurveEnum::ePLinear :
           (type == eRampTypeEaseIn) ? OfxsCurveEnum::eSmooth0 :
           (type == eRampTypeEaseOut) ? OfxsCurveEnum::eSmooth1 :
           (type == eRampTypeSmooth) ? OfxsCurveEnum::eSmooth :
           OfxsCurveEnum::eLinear;
}

// the ramp curves are those of http://www.comp-fu.com/2012/01/nukes-smooth-ramp-functions/
// (see OfxsCurveEnum); t is clamped to [0, 1], and a NaN t stays NaN
template<RampTypeEnum type>
double
ofxsRampFunc(double t)
{
    if (type == eRampTypeNone) {
        return 1.;
    }

    return ofxsCurve(ofxsRampCurve(type), t);
} // ofxsRampFunc

template<RampTypeEnum type>
double
ofxsRampFunc(const OfxPointD& p0,
             double nx,
             double ny,
             const OfxPointD& p)
{
    double t = (p.x - p0.x) * nx + (p.y - p0.y) * ny;

    return ofxsRampFunc<type>(t);
}

inline double
ofxsRampFunc(const OfxPointD& p0,
             double nx,
             double ny,
             RampTypeEnum type,
             const OfxPointD& p)
{
    if (type == eRampTypeNone) {
        return 1.;
    }
    double t = (p.x - p0.x) * nx + (p.y - p0.y) * ny;

    return ofxsCurve(ofxsRampCurve(type), t);
}

/// The ramp parameters: Type, Point 0, Color 0, Point 1, Color 1, then the overlay parameters
/// (interactOpen, Interactive Update, the hidden HiDPI). A plug-in that needs another order (e.g. to
/// follow the Nuke node's knob order: Point 0, Point 1, Type, then the colours) calls the parts below
/// instead, each once, in any order. Hosts identify parameters by name, so the order only changes
/// the GUI.
void ofxsRampDescribeParams(OFX::ImageEffectDescriptor &desc,
                            OFX::PageParamDescriptor *page,
                            OFX::GroupParamDescriptor *group,
                            RampTypeEnum defaultType,
                            bool isOpen,
                            bool oldParams);
void ofxsRampDescribeParamType(OFX::ImageEffectDescriptor &desc, OFX::PageParamDescriptor *page,
                               OFX::GroupParamDescriptor *group, RampTypeEnum defaultType, bool oldParams);
void ofxsRampDescribeParamPoint0(OFX::ImageEffectDescriptor &desc, OFX::PageParamDescriptor *page,
                                 OFX::GroupParamDescriptor *group, bool oldParams);
void ofxsRampDescribeParamColor0(OFX::ImageEffectDescriptor &desc, OFX::PageParamDescriptor *page,
                                 OFX::GroupParamDescriptor *group, bool oldParams);
void ofxsRampDescribeParamPoint1(OFX::ImageEffectDescriptor &desc, OFX::PageParamDescriptor *page,
                                 OFX::GroupParamDescriptor *group, bool oldParams);
void ofxsRampDescribeParamColor1(OFX::ImageEffectDescriptor &desc, OFX::PageParamDescriptor *page,
                                 OFX::GroupParamDescriptor *group, bool oldParams);
/// interactOpen, Interactive Update and the hidden HiDPI parameter (the ramp overlay)
void ofxsRampDescribeParamsInteract(OFX::ImageEffectDescriptor &desc, OFX::PageParamDescriptor *page,
                                    OFX::GroupParamDescriptor *group, bool isOpen, bool oldParams);
} // namespace OFX

#endif /* defined(openfx_supportext_ofxsRamp_h) */
