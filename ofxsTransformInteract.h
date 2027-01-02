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
 * OFX TransformInteract.
 */

#ifndef openfx_supportext_ofxsTransformInteract_h
#define openfx_supportext_ofxsTransformInteract_h

#include <cmath>
#include <string>

#include "ofxsImageEffect.h"
#include "ofxsMacros.h"
#include "ofxsOverlayDraw.h"
#include "ofxsParamHelpers.h"

#define kParamTransformTranslate "transformTranslate"
#define kParamTransformTranslateLabel "Translate"
#define kParamTransformTranslateHint "Translation along the x and y axes in pixels. Can also be adjusted by clicking and dragging the center handle in the Viewer."
#define kParamTransformRotate "transformRotate"
#define kParamTransformRotateLabel "Rotate"
#define kParamTransformRotateHint "Rotation angle in degrees around the Center. Can also be adjusted by clicking and dragging the rotation bar in the Viewer."
#define kParamTransformScale "transformScale"
#define kParamTransformScaleLabel "Scale"
#define kParamTransformScaleHint "Scale factor along the x and y axes. Can also be adjusted by clicking and dragging the outer circle or the diameter handles in the Viewer."
#define kParamTransformScaleUniform "transformScaleUniform"
#define kParamTransformScaleUniformLabel "Uniform"
#define kParamTransformScaleUniformHint "Use the X scale for both directions"
#define kParamTransformSkewX "transformSkewX"
#define kParamTransformSkewXLabel "Skew X"
#define kParamTransformSkewXHint "Skew along the x axis. Can also be adjusted by clicking and dragging the skew bar in the Viewer."
#define kParamTransformSkewY "transformSkewY"
#define kParamTransformSkewYLabel "Skew Y"
#define kParamTransformSkewYHint "Skew along the y axis."
#define kParamTransformSkewOrder "transformSkewOrder"
#define kParamTransformSkewOrderLabel "Skew Order"
#define kParamTransformSkewOrderHint "The order of the two skews in the transform: XY applies the Y skew to the image first, then the X skew (the matrix Skew X times Skew Y); YX applies the X skew first, then the Y skew."
#define kParamTransformAmount "transformAmount"
#define kParamTransformAmountLabel "Amount"
#define kParamTransformAmountHint "Amount of transform to apply. 0 means the transform is identity, 1 means to apply the full transform."
#define kParamTransformCenter "transformCenter"
#define kParamTransformCenterLabel "Center"
#define kParamTransformCenterHint "Center of rotation and scale."
#define kParamTransformCenterChanged "transformCenterChanged"
#define kParamTransformResetCenter "transformResetCenter"
#define kParamTransformResetCenterLabel "Reset Center"
#define kParamTransformResetCenterHint "Reset the position of the center to the center of the input region of definition"
#define kParamTransformInteractOpen "transformInteractOpen"
#define kParamTransformInteractOpenLabel "Show Interact"
#define kParamTransformInteractOpenHint "If checked, the transform interact is displayed over the image."
#define kParamTransformInteractive "transformInteractive"
#define kParamTransformInteractiveLabel "Interactive Update"
#define kParamTransformInteractiveHint "If checked, update the parameter values during interaction with the image viewer, else update the values when pen is released."

// the page or the group of the transform, see ofxsTransformDescribePage()
#define kParamTransformPage "transformPage"
#define kParamTransformPageHint "The transform. Its handles are shown in the Viewer while this tab is open."
#define kParamTransformGroup "transformGroup"
#define kParamTransformGroupHint "The transform. Its handles are shown in the Viewer while this group is unfolded, or as set by Show Interact."
#define kParamTransformPageLabel "Transform"

// old parameter names (Transform DirBlur and GodRays only)
#define kParamTransformTranslateOld "translate"
#define kParamTransformRotateOld "rotate"
#define kParamTransformScaleOld "scale"
#define kParamTransformScaleUniformOld "uniform"
#define kParamTransformSkewXOld "skewX"
#define kParamTransformSkewYOld "skewY"
#define kParamTransformSkewOrderOld "skewOrder"
#define kParamTransformCenterOld "center"
#define kParamTransformResetCenterOld "resetCenter"
#define kParamTransformInteractiveOld "interactive"

namespace OFX {
struct TransformParams {
    OfxPointD center;
    OfxPointD translate;
    OfxPointD scale;
    bool scaleUniform;
    double rotate;
    double skewX, skewY;
    int skewOrder;
    bool inverted;
    TransformParams() {
        center = {0., 0.};
        translate = {0., 0.};
        scale = {1., 1.};
        scaleUniform = false;
        rotate = 0.;
        skewX = 0.;
        skewY = 0.;
        skewOrder = 0;
        inverted = false;
    }
};

inline void
ofxsTransformGetScale(const OfxPointD &scaleParam,
                      bool scaleUniform,
                      OfxPointD* scale)
{
    const double SCALE_MIN = 0.0001;

    scale->x = scaleParam.x;
    if (std::fabs(scale->x) < SCALE_MIN) {
        scale->x = (scale->x >= 0) ? SCALE_MIN : -SCALE_MIN;
    }
    if (scaleUniform) {
        scale->y = scaleParam.x;
    } else {
        scale->y = scaleParam.y;
    }
    if (std::fabs(scale->y) < SCALE_MIN) {
        scale->y = (scale->y >= 0) ? SCALE_MIN : -SCALE_MIN;
    }
}

/// add Transform params. page and group are optional
void ofxsTransformDescribeParams(OFX::ImageEffectDescriptor &desc, OFX::PageParamDescriptor *page, OFX::GroupParamDescriptor *group, bool isOpen, bool oldParams, bool hasAmount, bool noTranslate);

/// Where ofxsTransformDefinePage() puts the transform: the page of its params, and their group, NULL in Natron.
/// The plug-in adds its other transform params there (setParent() if there is a group, then addChild()).
struct TransformPageDescriptor
{
    OFX::PageParamDescriptor* page;
    OFX::GroupParamDescriptor* group;
};

/// Add the Transform params apart from the others, with an overlay that is shown only while they are:
/// - in Natron, on a page of their own (kParamTransformPage), which is a tab. Natron enables (kOfxParamPropEnabled) only
///   the page whose tab is open;
/// - in the other hosts, in a group (kParamTransformGroup) of page (optional), folded at first, with Show Interact
///   visible in it. OpenFX has no property for the current state of a group (kOfxParamPropGroupOpen is the initial one),
///   so Show Interact follows the folds that the host tells of, and the user can set it where the host tells of none. On
///   a host without kOfxParamPropGroupOpen (before OFX 1.2), which can't fold the group at first, it is checked at first.
///
/// TransformInteractHelper finds the page by itself. For the group, the plug-in also has a TransformGroupFolds: without
/// it, nothing is missing in Natron, but in the other hosts the overlay stays hidden when the user unfolds the group,
/// until Show Interact is checked. The other arguments are those of ofxsTransformDescribeParams(). To put params of the
/// plug-in before the Transform params, see ofxsTransformDefinePage() below.
TransformPageDescriptor ofxsTransformDescribePage(OFX::ImageEffectDescriptor &desc, OFX::PageParamDescriptor *page, bool oldParams, bool hasAmount, bool noTranslate);

/// The two halves of ofxsTransformDescribePage(), for a plug-in that puts params of its own before the Transform params:
/// define the page or the group, add those params to it, then add the Transform params to it. where is what
/// ofxsTransformDefinePage() returned, and the group must stay folded, since the overlay is hidden at first. The second
/// half replaces ofxsTransformDescribeParams(), which would leave Show Interact secret in the group. In the other hosts
/// than Natron, the page returned is the one given, which may be NULL.
TransformPageDescriptor ofxsTransformDefinePage(OFX::ImageEffectDescriptor &desc, OFX::PageParamDescriptor *page);
void ofxsTransformDescribePageParams(OFX::ImageEffectDescriptor &desc, const TransformPageDescriptor &where, bool oldParams, bool hasAmount, bool noTranslate);

/// Sets Show Interact from the folds of the group of ofxsTransformDescribePage(). A member of the effect, which calls its
/// changedParam() from its own. Does nothing in Natron, which has no such group.
///
/// It counts the folds that the host reports, from the state of the group when the instance is created. The count is
/// wrong, and the overlay is then shown while the group is folded and hidden while it is unfolded:
/// - if the host unfolds the group of a saved project, or folds or unfolds it later, without telling;
/// - if an undo, a preset or a reset reports the group without folding it, or checks Show Interact while the group is
///   folded: a host may report these as user edits (kOfxChangeUserEdited, ofxCore.h).
/// The user corrects it by checking Show Interact in the unfolded group: the next folds are then right.
class TransformGroupFolds
{
public:
    explicit TransformGroupFolds(OFX::ImageEffect &effect)
        : _interactOpen( effect.fetchBooleanParam(kParamTransformInteractOpen) )
        // as the instance says, or if the host has no kOfxParamPropGroupOpen (getIsOpen() is then false), as described:
        // the default of Show Interact
        , _unfolded( ( effect.paramExists(kParamTransformGroup) && effect.fetchGroupParam(kParamTransformGroup)->getIsOpen() ) ||
                     _interactOpen->getDefault() )
    {
    }

    /// Returns true if the change was a fold of the group, which needs nothing else. A change of Show Interact returns
    /// false, as any other param.
    bool changedParam(const OFX::InstanceChangedArgs &args,
                      const std::string &paramName)
    {
        if (args.reason != OFX::eChangeUserEdit) {
            return false;
        }
        if (paramName == kParamTransformInteractOpen) {
            // Show Interact is in the group, so the user who checks it has unfolded the group. Unchecking it says less: a
            // reset does it in a folded group too.
            if ( _interactOpen->getValue() ) {
                _unfolded = true;
            }

            return false;
        }
        if (paramName != kParamTransformGroup) {
            return false;
        }
        // counted here, not read from Show Interact, which the user may have changed since the last fold
        _unfolded = !_unfolded;
        _interactOpen->setValue(_unfolded);

        return true;
    }

private:
    OFX::BooleanParam* _interactOpen;
    bool _unfolded;
};

/// Call it last in the constructor of an effect whose parameters come from
/// ofxsTransformDescribeParams(): on a host that ignores normalised defaults (OFX 1.1 hosts, e.g.
/// VEGAS Pro), the untouched default center (0.5, 0.5) is converted to the project centre. The
/// translate default (0, 0) is the same in both coordinate systems.
/// - Don't call it if the plug-in overrides the center default with a canonical value (e.g.
///   openfx-arena ReadSVG's (0, 0)).
/// - The conversion uses setValue(), and the host may send instanceChanged for it (a plug-in
///   edit): a plug-in whose changedParam() records that the user moved the center (e.g. Transform's
///   "center changed" flag, which stops the re-centring on a new source) passes that flag as
///   centerChanged, which keeps the value it had before the call. This works only if the host
///   sends instanceChanged synchronously, from setValue(). NULL (the default) changes nothing.
inline void
ofxsTransformDenormaliseDefaults(OFX::ImageEffect &effect,
                                 bool oldParams = false,
                                 OFX::BooleanParam* centerChanged = NULL)
{
    const bool changed = centerChanged ? centerChanged->getValue() : false;
    const char* name = oldParams ? kParamTransformCenterOld : kParamTransformCenter;
    if ( effect.paramExists(name) ) {
        OFX::Double2DParam* center = effect.fetchDouble2DParam(name);
        if (center) {
            OFX::ofxsDenormaliseUntouchedDefault(effect, *center, /*isPosition=*/true);
        }
    }
    if ( centerChanged && (centerChanged->getValue() != changed) ) {
        centerChanged->setValue(changed);
    }
}

class TransformInteractHelper
    : private OFX::InteractAbstract
{
protected:
    enum DrawStateEnum
    {
        eInActive = 0, //< nothing happening
        eCircleHovered, //< the scale circle is hovered
        eLeftPointHovered, //< the left point of the circle is hovered
        eRightPointHovered, //< the right point of the circle is hovered
        eBottomPointHovered, //< the bottom point of the circle is hovered
        eTopPointHovered, //< the top point of the circle is hovered
        eCenterPointHovered, //< the center point of the circle is hovered
        eRotationBarHovered, //< the rotation bar is hovered
        eSkewXBarHoverered, //< the skew bar is hovered
        eSkewYBarHoverered //< the skew bar is hovered
    };

    enum MouseStateEnum
    {
        eReleased = 0,
        eDraggingCircle,
        eDraggingLeftPoint,
        eDraggingRightPoint,
        eDraggingTopPoint,
        eDraggingBottomPoint,
        eDraggingTranslation,
        eDraggingCenter,
        eDraggingRotationBar,
        eDraggingSkewXBar,
        eDraggingSkewYBar
    };

    enum OrientationEnum
    {
        eOrientationAllDirections = 0,
        eOrientationNotSet,
        eOrientationHorizontal,
        eOrientationVertical
    };

    DrawStateEnum _drawState;
    MouseStateEnum _mouseState;
    // center mode: a plain drag of the center point moves the center, and nothing else (no
    // translate param, or centerIsPivot false); otherwise it moves the translate, and a Control
    // drag moves the center and compensates the translate, so that the image stays in place
    bool _centerMode;
    // Control (center mode: always on without a translate param, or when the center is not a
    // pivot), Shift
    bool ctrlDown() const;
    bool shiftDown() const;
    // a modifier key whose keyDown or keyUp changes what is drawn
    bool isRedrawingModifierKey(const OFX::KeyArgs &args) const;
    OrientationEnum _orientation;
    ImageEffect* _effect;
    Interact* _interact;
    OfxPointD _lastMousePos;
    TransformParams _tpDrag; // the dragged values, unrounded (see roundedDragParams)
    // the params' values: read at penDown, then the last copy that this drag wrote; a drag writes
    // only a copy that differs from it, so that a sub-pixel or pressure-only motion sets nothing
    TransformParams _tpWritten;
    // a pen motion of this drag changed the unrounded values; the params are set only if, in
    // addition, roundedDragParams() differs from _tpWritten
    bool _dragMoved;
    bool _interactiveDrag;
    // rotation bar drag: the pen's angle around the center at the last event (radians, canonical
    // coordinates), and the rotate it gives before the 90-degree snap. The drag adds the change of
    // the pen's angle, so that an event that doesn't move the pen leaves rotate unchanged.
    double _rotationBarAngle;
    double _rotationBarRotate;

public:
    /// centerIsPivot: whether the center is the pivot of the transform (Transform, DirBlur). Pass
    /// false for a plug-in whose center is a position of its own, such as the light of GodRays: a
    /// drag of the center point then moves the center only, even with a translate param, as
    /// without one.
    TransformInteractHelper(OFX::ImageEffect* effect, OFX::Interact* interact, bool oldParams = false, bool centerIsPivot = true);

    /** @brief virtual destructor */
    virtual ~TransformInteractHelper()
    {
        // fetched clips and params are owned and deleted by the ImageEffect and its ParamSet
    }

    // overridden functions from OFX::Interact to do things
    virtual bool draw(const OFX::DrawArgs &args) OVERRIDE;
    virtual bool penMotion(const OFX::PenArgs &args) OVERRIDE;
    virtual bool penDown(const OFX::PenArgs &args) OVERRIDE;
    virtual bool penUp(const OFX::PenArgs &args) OVERRIDE;
    virtual bool keyDown(const OFX::KeyArgs &args) OVERRIDE;
    virtual bool keyUp(const OFX::KeyArgs &args) OVERRIDE;
    virtual bool keyRepeat(const KeyArgs & /*args*/) OVERRIDE { return false; }

    virtual void gainFocus(const FocusArgs & /*args*/) OVERRIDE {}

    virtual void loseFocus(const FocusArgs &args) OVERRIDE;

    /// The colour of the overlay where the host suggests none (kOfxInteractPropSuggestedColour), light grey by default.
    /// For a plug-in whose output hides light grey, such as a black and white pattern: a subclass, or the overlay
    /// that holds this helper, calls it in its constructor. The colours of a hovered or dragged handle don't change.
    void setDefaultColour(const OfxRGBColourD& colour) { _defaultColour = colour; }

protected:
    /// The drawing of draw(), which calls it with the OverlayDraw of this draw action once
    /// d.canDraw() is true. A subclass that draws more, or changes the modelview matrix
    /// around this drawing, overrides it and draws through d only (never with OpenGL
    /// directly), so that the overlay keeps drawing with the DrawSuite only in V2 draws
    /// and with OpenGL only in V1 draws, and draws no shadow if d.usesDrawSuite().
    virtual bool drawOverlay(OFX::OverlayDraw &d, const OFX::DrawArgs &args);

    /// Whether the overlay is shown: while the page of ofxsTransformDescribePage() is enabled (the default of
    /// kOfxParamPropEnabled, for a host without it), or without that page, as Show Interact says. A subclass calls it
    /// rather than read Show Interact, which isn't used with the page.
    ///
    /// draw() and the pen actions call it. A subclass that hides the overlay for a reason of its own overrides it: the
    /// override returns false if the base's does, and the subclass makes the interact a slave of the params that it reads
    /// (addParamToSlaveTo()), so that their changes redraw. A subclass whose pen actions set params itself does so only
    /// if isShown() is true, and calls the base's action in any case: that is what abandons the drag.
    virtual bool isShown(double time) const
    {
        return _page ? _page->getIsEnable() : _interactOpen->getValueAtTime(time);
    }

    /// Abandon a drag in progress without setting the params, and clear the hover state and the
    /// cursor (as RectangleInteract::abandonDrag()): the overlay hidden, or the focus lost.
    /// A subclass with a drag state of its own overrides it to clear that state too, and calls the base's.
    virtual void abandonDrag()
    {
        _mouseState = eReleased;
        _drawState = eInActive;
        _interactiveDrag = false;
        _cursor.release(_interact);
    }

private:
    /// The copy of the drag values (_tpDrag) that a drag writes to the params: the translate of
    /// a translate drag, or the center of a center drag (with the translate that compensates
    /// it), rounded to the pixel scale's power of 10. The drag keeps the unrounded values, so
    /// that the rounding errors don't add up over the pen motions, as in RectangleInteract.
    TransformParams roundedDragParams(const OfxPointD& pscale) const;

    void getTransformParams(double time, TransformParams& tp);

    /// Set the six params of a drag, in one EditBlock: penMotion with Interactive Update,
    /// penUp without.
    void setTransformParams(const TransformParams& tp);

    /// The cursor for the current drag or hover state, or NULL if the pen is
    /// not over a handle.
    const char* cursorName(const TransformParams& tp, const OfxPointD& targetCenter, const OfxPointD& penPos, const OfxPointD& pscale) const;

    /// Report the cursor for the current state (the host reads it after each
    /// pen or key action, trapped or not).
    void updateCursor(const TransformParams& tp, const OfxPointD& penPos, const OfxPointD& pscale);

    InteractCursor _cursor;

    // circle drag: the pen position and the scale (ofxsTransformGetScale) at its penDown. The drag
    // sets Scale from these, not from the previous motion, so that a pass through the center
    // (Scale 0) recovers when the pen moves out again.
    OfxPointD _circleDragPenPos;
    OfxPointD _circleDragScale;

    // NON-GENERIC
    OFX::Double2DParam* _translate;
    OFX::DoubleParam* _rotate;
    OFX::Double2DParam* _scale;
    OFX::BooleanParam* _scaleUniform;
    OFX::DoubleParam* _skewX;
    OFX::DoubleParam* _skewY;
    OFX::ChoiceParam* _skewOrder;
    OFX::Double2DParam* _center;
    OFX::BooleanParam* _invert;
    OFX::BooleanParam* _interactOpen;
    OFX::PageParam* _page; // of ofxsTransformDescribePage(), NULL without it, see isShown()
    OFX::BooleanParam* _interactive;
    OFX::BooleanParam* _hiDPI;
    OFX::OverlayDrawModeEnum _drawMode; // set by the descriptor that created the interact, see ofxsOverlayDraw.h
    OfxRGBColourD _defaultColour = { 0.8, 0.8, 0.8 }; // see setDefaultColour()
};

typedef OverlayInteractFromHelper<TransformInteractHelper> TransformInteract;

class TransformOverlayDescriptor
    : public DefaultEffectOverlayDescriptor<TransformOverlayDescriptor, TransformInteract>
{
};

/// Draws with the DrawSuite when the host provides it; register with
/// ofxsSetOverlayInteractDescriptorV2(desc, new TransformOverlayDescriptorV2)
class TransformOverlayDescriptorV2
    : public DefaultEffectOverlayDescriptorV2<TransformOverlayDescriptorV2, TransformInteract>
{
};

class TransformInteractHelperOldParams
    : public TransformInteractHelper
{
public:
    TransformInteractHelperOldParams(OFX::ImageEffect* effect,
                                     OFX::Interact* interact)
        : TransformInteractHelper(effect, interact, true) {}
};

typedef OverlayInteractFromHelper<TransformInteractHelperOldParams> TransformInteractOldParams;

/// The old parameter names, and a center that is not a pivot (GodRays: the center is the light)
class TransformInteractHelperOldParamsCenterNotPivot
    : public TransformInteractHelper
{
public:
    TransformInteractHelperOldParamsCenterNotPivot(OFX::ImageEffect* effect,
                                                   OFX::Interact* interact)
        : TransformInteractHelper(effect, interact, /*oldParams=*/ true, /*centerIsPivot=*/ false) {}
};

typedef OverlayInteractFromHelper<TransformInteractHelperOldParamsCenterNotPivot> TransformInteractOldParamsCenterNotPivot;

/// Draws with the DrawSuite when the host provides it; register with
/// ofxsSetOverlayInteractDescriptorV2(desc, new TransformOverlayDescriptorOldParamsCenterNotPivotV2)
class TransformOverlayDescriptorOldParamsCenterNotPivotV2
    : public DefaultEffectOverlayDescriptorV2<TransformOverlayDescriptorOldParamsCenterNotPivotV2, TransformInteractOldParamsCenterNotPivot>
{
};

class TransformOverlayDescriptorOldParams
    : public DefaultEffectOverlayDescriptor<TransformOverlayDescriptorOldParams, TransformInteractOldParams>
{
};

/// Draws with the DrawSuite when the host provides it; register with
/// ofxsSetOverlayInteractDescriptorV2(desc, new TransformOverlayDescriptorOldParamsV2)
class TransformOverlayDescriptorOldParamsV2
    : public DefaultEffectOverlayDescriptorV2<TransformOverlayDescriptorOldParamsV2, TransformInteractOldParams>
{
};
} // namespace OFX
#endif /* defined(openfx_supportext_ofxsTransformInteract_h) */
