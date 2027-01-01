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

#include "ofxsTransformInteract.h"

#include <memory>
#include <cmath>
#include <cfloat> // FLT_MIN, DBL_MAX
#include <algorithm>
#include <iterator> // std::back_inserter
#include <vector>

#ifdef __APPLE__
#ifndef GL_SILENCE_DEPRECATION
#define GL_SILENCE_DEPRECATION // Yes, we are still doing OpenGL 2.1
#endif
#include <OpenGL/gl.h>
#else
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <GL/gl.h>
#endif

#include "ofxsParamHelpers.h" // the check of defineChoiceParamByID()
#include "ofxsCoords.h" // Coords::fround
#include "ofxsMatrix2D.h"
#include "ofxsTransform3x3.h"
// Not ofxsPositionInteract.h: GCC emits its inline PointsInteract code when optimising,
// which draws text, and TRANSFORM_INTERACT doesn't bring TEXT (openfx-misc#453).

// the parameter ranges and default coordinate systems left to Support (DaVinci Resolve clamps params without a range)
#ifndef OFXS_SUPPORT_HAS_SPEC_PARAM_DEFAULTS
#error "SupportExt needs NatronGitHub openfx 74a419e9 (2026-12-26) or later; this one predates 96a53ac4, whose Support library sets the spec param defaults"
#endif

using namespace OFX;

#define CIRCLE_RADIUS_BASE 30.
#define CIRCLE_RADIUS_MIN 15.
#define CIRCLE_RADIUS_MAX 300.
#define POINT_SIZE 7.
#define ELLIPSE_N_POINTS 50.

namespace OFX {
/// add Transform params. page and group are optional
void
ofxsTransformDescribeParams(ImageEffectDescriptor &desc,
                            PageParamDescriptor *page,
                            GroupParamDescriptor *group,
                            bool isOpen,
                            bool oldParams,
                            bool hasAmount,
                            bool noTranslate)
{
    // translate
    if (!noTranslate) {
        Double2DParamDescriptor* param = desc.defineDouble2DParam(oldParams ? kParamTransformTranslateOld : kParamTransformTranslate);
        param->setLabel(kParamTransformTranslateLabel);
        param->setHint(kParamTransformTranslateHint);
        //param->setDoubleType(eDoubleTypeNormalisedXY); // deprecated in OpenFX 1.2
        param->setDoubleType(eDoubleTypeXYAbsolute);
        ofxsSetDefaultCoordinateSystemNormalised(*param); // OFX 1.1 hosts: see ofxsTransformDenormaliseDefaults()
        //param->setDimensionLabels("x","y");
        param->setDefault(0, 0);
        param->setDisplayRange(-10000, -10000, 10000, 10000); // Resolve requires display range or values are clamped to (-1,1)
        param->setIncrement(10.);
        if (group) {
            param->setParent(*group);
        }
        if (page) {
            page->addChild(*param);
        }
    }

    // rotate
    {
        DoubleParamDescriptor* param = desc.defineDoubleParam(oldParams ? kParamTransformRotateOld : kParamTransformRotate);
        param->setLabel(kParamTransformRotateLabel);
        param->setHint(kParamTransformRotateHint);
        param->setDoubleType(eDoubleTypeAngle);
        param->setDefault(0);
        param->setDisplayRange(-180, 180);
        param->setIncrement(0.1);
        if (group) {
            param->setParent(*group);
        }
        if (page) {
            page->addChild(*param);
        }
    }

    // scale
    {
        Double2DParamDescriptor* param = desc.defineDouble2DParam(oldParams ? kParamTransformScaleOld : kParamTransformScale);
        param->setLabel(kParamTransformScaleLabel);
        param->setHint(kParamTransformScaleHint);
        param->setDoubleType(eDoubleTypeScale);
        //param->setDimensionLabels("w","h");
        param->setDefault(1, 1);
        // no hard range, as in the reference host (#422); set explicitly, for hosts with another default
        param->setRange(-DBL_MAX, -DBL_MAX, DBL_MAX, DBL_MAX);
        param->setDisplayRange(0.1, 0.1, 10, 10);
        param->setIncrement(0.01);
        param->setLayoutHint(eLayoutHintNoNewLine, 1);
        if (group) {
            param->setParent(*group);
        }
        if (page) {
            page->addChild(*param);
        }
    }

    // scaleUniform
    {
        BooleanParamDescriptor* param = desc.defineBooleanParam(oldParams ? kParamTransformScaleUniformOld : kParamTransformScaleUniform);
        param->setLabel(kParamTransformScaleUniformLabel);
        param->setHint(kParamTransformScaleUniformHint);
        // don't check it by default: it is easy to obtain Uniform scaling using the slider or the interact
        param->setDefault(false);
        param->setAnimates(true);
        if (group) {
            param->setParent(*group);
        }
        if (page) {
            page->addChild(*param);
        }
    }

    // skewX
    {
        DoubleParamDescriptor* param = desc.defineDoubleParam(oldParams ? kParamTransformSkewXOld : kParamTransformSkewX);
        param->setLabel(kParamTransformSkewXLabel);
        param->setHint(kParamTransformSkewXHint);
        param->setDefault(0);
        param->setDisplayRange(-1., 1.);
        param->setIncrement(0.01);
        if (group) {
            param->setParent(*group);
        }
        if (page) {
            page->addChild(*param);
        }
    }

    // skewY
    {
        DoubleParamDescriptor* param = desc.defineDoubleParam(oldParams ? kParamTransformSkewYOld : kParamTransformSkewY);
        param->setLabel(kParamTransformSkewYLabel);
        param->setHint(kParamTransformSkewYHint);
        param->setDefault(0);
        param->setDisplayRange(-1., 1.);
        param->setIncrement(0.01);
        if (group) {
            param->setParent(*group);
        }
        if (page) {
            page->addChild(*param);
        }
    }

    // skewOrder
    {
        ChoiceParamDescriptor* param = desc.defineChoiceParamByID(oldParams ? kParamTransformSkewOrderOld : kParamTransformSkewOrder, eChoiceAnimationYes);
        param->setLabel(kParamTransformSkewOrderLabel);
        param->setHint(kParamTransformSkewOrderHint);
        param->setDefault(0);
        // no enum: each option's ID is its label, so these options must never get an enum
        param->appendOption("XY");
        param->appendOption("YX");
        if (group) {
            param->setParent(*group);
        }
        if (page) {
            page->addChild(*param);
        }
    }

    // amount
    if (hasAmount) {
        DoubleParamDescriptor* param = desc.defineDoubleParam(kParamTransformAmount);
        param->setLabel(kParamTransformAmountLabel);
        param->setHint(kParamTransformAmountHint);
        param->setDoubleType(eDoubleTypeScale);
        param->setDefault(1.);
        param->setDisplayRange(0., 1.);
        param->setIncrement(0.01);
        if (group) {
            param->setParent(*group);
        }
        if (page) {
            page->addChild(*param);
        }
    }

    // center
    {
        Double2DParamDescriptor* param = desc.defineDouble2DParam(oldParams ? kParamTransformCenterOld : kParamTransformCenter);
        param->setLabel(kParamTransformCenterLabel);
        param->setHint(kParamTransformCenterHint);
        //param->setDoubleType(eDoubleTypeNormalisedXY); // deprecated in OpenFX 1.2
        //param->setDimensionLabels("x","y");
        param->setDoubleType(eDoubleTypeXYAbsolute);
        ofxsSetDefaultCoordinateSystemNormalised(*param); // OFX 1.1 hosts: see ofxsTransformDenormaliseDefaults()
        param->setDefault(0.5, 0.5);
        param->setDisplayRange(-10000, -10000, 10000, 10000); // Resolve requires display range or values are clamped to (-1,1)
        param->setIncrement(1.);
        param->setLayoutHint(eLayoutHintNoNewLine, 1);
        if (group) {
            param->setParent(*group);
        }
        if (page) {
            page->addChild(*param);
        }
    }

    // resetcenter
    {
        PushButtonParamDescriptor* param = desc.definePushButtonParam(oldParams ? kParamTransformResetCenterOld : kParamTransformResetCenter);
        param->setLabel(kParamTransformResetCenterLabel);
        param->setHint(kParamTransformResetCenterHint);
        if (group) {
            param->setParent(*group);
        }
        if (page) {
            page->addChild(*param);
        }
    }

    // centerChanged
    {
        BooleanParamDescriptor* param = desc.defineBooleanParam(kParamTransformCenterChanged);
        param->setDefault(false);
        param->setIsSecretAndDisabled(true);
        param->setAnimates(false);
        param->setEvaluateOnChange(false);
        if (group) {
            param->setParent(*group);
        }
        if (page) {
            page->addChild(*param);
        }
    }

    // interactOpen
    {
        BooleanParamDescriptor* param = desc.defineBooleanParam(kParamTransformInteractOpen);
        param->setLabel(kParamTransformInteractOpenLabel);
        param->setHint(kParamTransformInteractOpenHint);
        param->setDefault(isOpen); // open by default
        param->setIsSecretAndDisabled(true); // secret by default, but this can be changed for specific hosts
        param->setAnimates(false);
        param->setEvaluateOnChange(false); // it only shows or hides the overlay: nothing to render
        if (group) {
            param->setParent(*group);
        }
        if (page) {
            page->addChild(*param);
        }
    }

    // interactive
    {
        BooleanParamDescriptor* param = desc.defineBooleanParam(oldParams ? kParamTransformInteractiveOld : kParamTransformInteractive);
        param->setLabel(kParamTransformInteractiveLabel);
        param->setHint(kParamTransformInteractiveHint);
        param->setDefault(true);
        param->setEvaluateOnChange(false);
        if (group) {
            param->setParent(*group);
        }
        if (page) {
            page->addChild(*param);
        }
    }

    // HiDPI
    hiDPIDescribeParams(desc, group, page);
} // ofxsTransformDescribeParams

TransformPageDescriptor
ofxsTransformDefinePage(ImageEffectDescriptor &desc,
                        PageParamDescriptor *page)
{
    TransformPageDescriptor ret = { page, NULL };

    if ( getImageEffectHostDescription()->isNatron ) {
        ret.page = desc.definePageParam(kParamTransformPage);
        ret.page->setLabel(kParamTransformPageLabel);
        ret.page->setHint(kParamTransformPageHint);
    } else {
        ret.group = desc.defineGroupParam(kParamTransformGroup);
        ret.group->setLabel(kParamTransformPageLabel);
        ret.group->setHint(kParamTransformGroupHint);
        ret.group->setOpen(false);
        if (page) {
            page->addChild(*ret.group);
        }
    }

    return ret;
} // ofxsTransformDefinePage

void
ofxsTransformDescribePageParams(ImageEffectDescriptor &desc,
                                const TransformPageDescriptor &where,
                                bool oldParams,
                                bool hasAmount,
                                bool noTranslate)
{
    // on a host without the property, the group isn't known to be folded: show the overlay. Not used with the page of
    // Natron, see TransformInteractHelper::isShown()
    const bool isOpen = where.group && (where.group->getPropertySet().propGetDimension(kOfxParamPropGroupOpen, false) <= 0);

    ofxsTransformDescribeParams(desc, where.page, where.group, isOpen, oldParams, hasAmount, noTranslate);
    if (where.group) {
        ParamDescriptor* param = desc.getParamDescriptor(kParamTransformInteractOpen);
        assert(param);
        if (param) {
            param->setIsSecretAndDisabled(false);
        }
    }
} // ofxsTransformDescribePageParams

TransformPageDescriptor
ofxsTransformDescribePage(ImageEffectDescriptor &desc,
                          PageParamDescriptor *page,
                          bool oldParams,
                          bool hasAmount,
                          bool noTranslate)
{
    const TransformPageDescriptor ret = ofxsTransformDefinePage(desc, page);

    ofxsTransformDescribePageParams(desc, ret, oldParams, hasAmount, noTranslate);

    return ret;
}

////////////////////////////////////////////////////////////////////////////////
// stuff for the interact

TransformInteractHelper::TransformInteractHelper(ImageEffect* effect,
                                                 Interact* interact,
                                                 bool oldParams,
                                                 bool centerIsPivot)
    : _drawState(eInActive)
    , _mouseState(eReleased)
    , _centerMode(true)
    , _orientation(eOrientationAllDirections)
    , _effect(effect)
    , _interact(interact)
    , _lastMousePos()
    , _tpDrag()
    , _tpWritten()
    , _dragMoved(false)
    , _interactiveDrag(false)
    , _rotationBarAngle(0.)
    , _rotationBarRotate(0.)
    , _circleDragPenPos()
    , _circleDragScale()
    , _translate(NULL)
    , _rotate(NULL)
    , _scale(NULL)
    , _scaleUniform(NULL)
    , _skewX(NULL)
    , _skewY(NULL)
    , _skewOrder(NULL)
    , _center(NULL)
    , _invert(NULL)
    , _interactOpen(NULL)
    , _page(NULL)
    , _interactive(NULL)
    , _hiDPI(NULL)
    , _drawMode( ofxsOverlayDrawModeForNewInteract() )
{
    assert(_effect && _interact);
    _lastMousePos.x = _lastMousePos.y = 0.;
    // NON-GENERIC
    if (oldParams) {
        if ( _effect->paramExists(kParamTransformTranslateOld) ) {
            _translate = _effect->fetchDouble2DParam(kParamTransformTranslateOld);
            assert(_translate);
        }
        _rotate = _effect->fetchDoubleParam(kParamTransformRotateOld);
        _scale = _effect->fetchDouble2DParam(kParamTransformScaleOld);
        _scaleUniform = _effect->fetchBooleanParam(kParamTransformScaleUniformOld);
        _skewX = _effect->fetchDoubleParam(kParamTransformSkewXOld);
        _skewY = _effect->fetchDoubleParam(kParamTransformSkewYOld);
        _skewOrder = _effect->fetchChoiceParam(kParamTransformSkewOrderOld);
        _center = _effect->fetchDouble2DParam(kParamTransformCenterOld);
        _interactive = _effect->fetchBooleanParam(kParamTransformInteractiveOld);
    } else {
        if ( _effect->paramExists(kParamTransformTranslate) ) {
            _translate = _effect->fetchDouble2DParam(kParamTransformTranslate);
            assert(_translate);
        }
        _rotate = _effect->fetchDoubleParam(kParamTransformRotate);
        _scale = _effect->fetchDouble2DParam(kParamTransformScale);
        _scaleUniform = _effect->fetchBooleanParam(kParamTransformScaleUniform);
        _skewX = _effect->fetchDoubleParam(kParamTransformSkewX);
        _skewY = _effect->fetchDoubleParam(kParamTransformSkewY);
        _skewOrder = _effect->fetchChoiceParam(kParamTransformSkewOrder);
        _center = _effect->fetchDouble2DParam(kParamTransformCenter);
        _interactive = _effect->fetchBooleanParam(kParamTransformInteractive);
    }
    _interactOpen = _effect->fetchBooleanParam(kParamTransformInteractOpen);
    if ( _effect->paramExists(kParamTransformPage) ) {
        _page = _effect->fetchPageParam(kParamTransformPage);
    }
    if ( _effect->paramExists(kParamTransform3x3Invert) ) {
        _invert = _effect->fetchBooleanParam(kParamTransform3x3Invert);
    }
    if ( effect->paramExists(kParamHiDPI) ) {
        _hiDPI = effect->fetchBooleanParam(kParamHiDPI);
    }
    assert(_rotate && _scale && _scaleUniform && _skewX && _skewY && _skewOrder && _center && _interactive);
    if (_translate) {
        _interact->addParamToSlaveTo(_translate);
    }
    if (_rotate) {
        _interact->addParamToSlaveTo(_rotate);
    }
    if (_scale) {
        _interact->addParamToSlaveTo(_scale);
    }
    if (_skewX) {
        _interact->addParamToSlaveTo(_skewX);
    }
    if (_skewY) {
        _interact->addParamToSlaveTo(_skewY);
    }
    if (_skewOrder) {
        _interact->addParamToSlaveTo(_skewOrder);
    }
    if (_center) {
        _interact->addParamToSlaveTo(_center);
    }
    if (_invert) {
        _interact->addParamToSlaveTo(_invert);
    }
    _interact->addParamToSlaveTo(_interactOpen);
    _centerMode = !_translate || !centerIsPivot;
}

void
TransformInteractHelper::getTransformParams(double time, TransformParams& tp)
{
    tp = TransformParams();
    if (_center) {
        _center->getValueAtTime(time, tp.center.x, tp.center.y);
    }
    if (_translate) {
        _translate->getValueAtTime(time, tp.translate.x, tp.translate.y);
    }
    if (_scale) {
        _scale->getValueAtTime(time, tp.scale.x, tp.scale.y);
    }
    if (_scaleUniform) {
        _scaleUniform->getValueAtTime(time, tp.scaleUniform);
    }
    if (_rotate) {
        _rotate->getValueAtTime(time, tp.rotate);
    }
    if (_skewX) {
        _skewX->getValueAtTime(time, tp.skewX);
    }
    if (_skewY) {
        _skewY->getValueAtTime(time, tp.skewY);
    }
    if (_skewOrder) {
        _skewOrder->getValueAtTime(time, tp.skewOrder);
    }
    if (_invert) {
        _invert->getValueAtTime(time, tp.inverted);
    }
}

// As in Nuke: a drag sets translate, rotate, scale, skew and center together (so that, with
// animated params, they all get a key at the current time), not skew order or invert. The scale
// is the one that renders (ofxsTransformGetScale: with Uniform, the X scale for both).
void
TransformInteractHelper::setTransformParams(const TransformParams& tp)
{
    OfxPointD scale;

    ofxsTransformGetScale(tp.scale, tp.scaleUniform, &scale);
    ImageEffect::EditBlock eb(*_effect, "Set Transform");
    _center->setValue(tp.center.x, tp.center.y);
    if (_translate) { // optional: absent with noTranslate (e.g. openfx-arena Text)
        _translate->setValue(tp.translate.x, tp.translate.y);
    }
    _scale->setValue(scale.x, scale.y);
    _rotate->setValue(tp.rotate);
    _skewX->setValue(tp.skewX);
    _skewY->setValue(tp.skewY);
}

// how far from a handle (in screen pixels) the pen hovers or picks it: the same for both (#147)
static const double kHandleTolerance = 5.;

// m * p (a point, z = 1), divided by its z unless that is 0: e.g. the pen position in the frame of the handles
static Point3D
transformPoint(const Matrix3x3& m,
               const Point3D& p)
{
    Point3D q = m * p;

    if (q.z != 0) {
        q.x /= q.z;
        q.y /= q.z;
    }

    return q;
}

static void
getTargetCenter(const OfxPointD &center,
                const OfxPointD &translate,
                OfxPointD *targetCenter)
{
    targetCenter->x = center.x + translate.x;
    targetCenter->y = center.y + translate.y;
}

static void
getTargetRadius(const OfxPointD& scale,
                const OfxPointD& pixelScale,
                OfxPointD* targetRadius)
{
    targetRadius->x = scale.x * CIRCLE_RADIUS_BASE;
    targetRadius->y = scale.y * CIRCLE_RADIUS_BASE;
    // don't draw too small. 15 pixels is the limit
    if ( (std::fabs(targetRadius->x) < CIRCLE_RADIUS_MIN) && (std::fabs(targetRadius->y) < CIRCLE_RADIUS_MIN) ) {
        targetRadius->x = targetRadius->x >= 0 ? CIRCLE_RADIUS_MIN : -CIRCLE_RADIUS_MIN;
        targetRadius->y = targetRadius->y >= 0 ? CIRCLE_RADIUS_MIN : -CIRCLE_RADIUS_MIN;
    } else if ( (std::fabs(targetRadius->x) > CIRCLE_RADIUS_MAX) && (std::fabs(targetRadius->y) > CIRCLE_RADIUS_MAX) ) {
        targetRadius->x = targetRadius->x >= 0 ? CIRCLE_RADIUS_MAX : -CIRCLE_RADIUS_MAX;
        targetRadius->y = targetRadius->y >= 0 ? CIRCLE_RADIUS_MAX : -CIRCLE_RADIUS_MAX;
    } else {
        if (std::fabs(targetRadius->x) < CIRCLE_RADIUS_MIN) {
            if ( (targetRadius->x == 0.) && (targetRadius->y != 0.) ) {
                targetRadius->y = targetRadius->y > 0 ? CIRCLE_RADIUS_MAX : -CIRCLE_RADIUS_MAX;
            } else {
                targetRadius->y *= std::fabs(CIRCLE_RADIUS_MIN / targetRadius->x);
            }
            targetRadius->x = targetRadius->x >= 0 ? CIRCLE_RADIUS_MIN : -CIRCLE_RADIUS_MIN;
        }
        if (std::fabs(targetRadius->x) > CIRCLE_RADIUS_MAX) {
            targetRadius->y *= std::fabs(CIRCLE_RADIUS_MAX / targetRadius->x);
            targetRadius->x = targetRadius->x > 0 ? CIRCLE_RADIUS_MAX : -CIRCLE_RADIUS_MAX;
        }
        if (std::fabs(targetRadius->y) < CIRCLE_RADIUS_MIN) {
            if ( (targetRadius->y == 0.) && (targetRadius->x != 0.) ) {
                targetRadius->x = targetRadius->x > 0 ? CIRCLE_RADIUS_MAX : -CIRCLE_RADIUS_MAX;
            } else {
                targetRadius->x *= std::fabs(CIRCLE_RADIUS_MIN / targetRadius->y);
            }
            targetRadius->y = targetRadius->y >= 0 ? CIRCLE_RADIUS_MIN : -CIRCLE_RADIUS_MIN;
        }
        if (std::fabs(targetRadius->y) > CIRCLE_RADIUS_MAX) {
            targetRadius->x *= std::fabs(CIRCLE_RADIUS_MAX / targetRadius->y);
            targetRadius->y = targetRadius->y > 0 ? CIRCLE_RADIUS_MAX : -CIRCLE_RADIUS_MAX;
        }
        // the ratio-preserving scalings above can push the other radius out of the bounds again
        // (extreme aspect ratios, e.g. scale (1000, 1) or (0.01, 1)): keep both radii within
        // [MIN, MAX], with their signs, so that the handles stay apart and on screen
        if (std::fabs(targetRadius->x) < CIRCLE_RADIUS_MIN) {
            targetRadius->x = targetRadius->x >= 0 ? CIRCLE_RADIUS_MIN : -CIRCLE_RADIUS_MIN;
        } else if (std::fabs(targetRadius->x) > CIRCLE_RADIUS_MAX) {
            targetRadius->x = targetRadius->x > 0 ? CIRCLE_RADIUS_MAX : -CIRCLE_RADIUS_MAX;
        }
        if (std::fabs(targetRadius->y) < CIRCLE_RADIUS_MIN) {
            targetRadius->y = targetRadius->y >= 0 ? CIRCLE_RADIUS_MIN : -CIRCLE_RADIUS_MIN;
        } else if (std::fabs(targetRadius->y) > CIRCLE_RADIUS_MAX) {
            targetRadius->y = targetRadius->y > 0 ? CIRCLE_RADIUS_MAX : -CIRCLE_RADIUS_MAX;
        }
    }
    // the circle axes are not aligned with the images axes, so we cannot use the x and y scales separately
    double meanPixelScale = (pixelScale.x + pixelScale.y) / 2.;
    targetRadius->x *= meanPixelScale;
    targetRadius->y *= meanPixelScale;
}

static void
getTargetPoints(const OfxPointD& targetCenter,
                const OfxPointD& targetRadius,
                OfxPointD *left,
                OfxPointD *bottom,
                OfxPointD *top,
                OfxPointD *right)
{
    left->x = targetCenter.x - targetRadius.x;
    left->y = targetCenter.y;
    right->x = targetCenter.x + targetRadius.x;
    right->y = targetCenter.y;
    top->x = targetCenter.x;
    top->y = targetCenter.y + targetRadius.y;
    bottom->x = targetCenter.x;
    bottom->y = targetCenter.y - targetRadius.y;
}

static void
drawSquare(OverlayDraw& d,
           const OfxRGBColourD& color,
           const OfxPointD& center,
           const OfxPointD& pixelScale,
           bool hovered,
           bool althovered,
           int l)
{
    // we are not axis-aligned
    double meanPixelScale = (pixelScale.x + pixelScale.y) / 2.;

    if (hovered) {
        if (althovered) {
            d.glColor3f(0.f * l, 1.f * l, 0.f * l);
        } else {
            d.glColor3f(1.f * l, 0.f * l, 0.f * l);
        }
    } else {
        d.glColor3f( (float)color.r * l, (float)color.g * l, (float)color.b * l );
    }
    double halfWidth = (POINT_SIZE / 2.) * meanPixelScale;
    double halfHeight = (POINT_SIZE / 2.) * meanPixelScale;
    d.glPushMatrix();
    d.glTranslated(center.x, center.y, 0.);
    d.glBegin(GL_POLYGON);
    d.glVertex2d(-halfWidth, -halfHeight);   // bottom left
    d.glVertex2d(-halfWidth, +halfHeight);   // top left
    d.glVertex2d(+halfWidth, +halfHeight);   // bottom right
    d.glVertex2d(+halfWidth, -halfHeight);   // top right
    d.glEnd();
    d.glPopMatrix();
}

static void
drawEllipse(OverlayDraw& d,
            const OfxRGBColourD& color,
            const OfxPointD& center,
            const OfxPointD& targetRadius,
            bool hovered,
            int l)
{
    if (hovered) {
        d.glColor3f(1.f * l, 0.f * l, 0.f * l);
    } else {
        d.glColor3f( (float)color.r * l, (float)color.g * l, (float)color.b * l );
    }

    d.glPushMatrix();
    //  center the oval at x_center, y_center
    d.glTranslatef( (float)center.x, (float)center.y, 0.f );
    //  draw the oval using line segments
    d.glBegin(GL_LINE_LOOP);
    // we don't need to be pixel-perfect here, it's just an interact!
    // 40 segments is enough.
    for (int i = 0; i < 40; ++i) {
        double theta = i * 2 * ofxsPi() / 40.;
        d.glVertex2d( targetRadius.x * std::cos(theta), targetRadius.y * std::sin(theta) );
    }
    d.glEnd();

    d.glPopMatrix();
}

static void
drawSkewBar(OverlayDraw& d,
            const OfxRGBColourD& color,
            const OfxPointD &center,
            const OfxPointD& pixelScale,
            double targetRadiusY,
            bool hovered,
            double angle,
            int l)
{
    if (hovered) {
        d.glColor3f(1.f * l, 0.f * l, 0.f * l);
    } else {
        d.glColor3f( (float)color.r * l, (float)color.g * l, (float)color.b * l );
    }

    // we are not axis-aligned: use the mean pixel scale
    double meanPixelScale = (pixelScale.x + pixelScale.y) / 2.;
    double barHalfSize = targetRadiusY + 20. * meanPixelScale;

    d.glPushMatrix();
    d.glTranslatef( (float)center.x, (float)center.y, 0.f );
    d.glRotated(angle, 0, 0, 1);

    d.glBegin(GL_LINES);
    d.glVertex2d(0., -barHalfSize);
    d.glVertex2d(0., +barHalfSize);

    if (hovered) {
        double arrowYPosition = targetRadiusY + 10. * meanPixelScale;
        double arrowXHalfSize = 10 * meanPixelScale;
        double arrowHeadOffsetX = 3 * meanPixelScale;
        double arrowHeadOffsetY = 3 * meanPixelScale;

        ///draw the central bar
        d.glVertex2d(-arrowXHalfSize, -arrowYPosition);
        d.glVertex2d(+arrowXHalfSize, -arrowYPosition);

        ///left triangle
        d.glVertex2d(-arrowXHalfSize, -arrowYPosition);
        d.glVertex2d(-arrowXHalfSize + arrowHeadOffsetX, -arrowYPosition + arrowHeadOffsetY);

        d.glVertex2d(-arrowXHalfSize, -arrowYPosition);
        d.glVertex2d(-arrowXHalfSize + arrowHeadOffsetX, -arrowYPosition - arrowHeadOffsetY);

        ///right triangle
        d.glVertex2d(+arrowXHalfSize, -arrowYPosition);
        d.glVertex2d(+arrowXHalfSize - arrowHeadOffsetX, -arrowYPosition + arrowHeadOffsetY);

        d.glVertex2d(+arrowXHalfSize, -arrowYPosition);
        d.glVertex2d(+arrowXHalfSize - arrowHeadOffsetX, -arrowYPosition - arrowHeadOffsetY);
    }
    d.glEnd();
    d.glPopMatrix();
}

static void
drawRotationBar(OverlayDraw& d,
                const OfxRGBColourD& color,
                const OfxPointD& pixelScale,
                double targetRadiusX,
                bool hovered,
                bool inverted,
                int l)
{
    // we are not axis-aligned
    double meanPixelScale = (pixelScale.x + pixelScale.y) / 2.;

    if (hovered) {
        d.glColor3f(1.f * l, 0.f * l, 0.f * l);
    } else {
        d.glColor3d(color.r * l, color.g * l, color.b * l);
    }

    double barExtra = 30. * meanPixelScale;
    d.glBegin(GL_LINES);
    d.glVertex2d(0., 0.);
    d.glVertex2d(0. + targetRadiusX + barExtra, 0.);
    d.glEnd();

    if (hovered) {
        double arrowCenterX = targetRadiusX + barExtra / 2.;

        ///draw an arrow slightly bended. This is an arc of circle of radius 5 in X, and 10 in Y.
        OfxPointD arrowRadius;
        arrowRadius.x = 5. * meanPixelScale;
        arrowRadius.y = 10. * meanPixelScale;

        d.glPushMatrix();
        //  center the oval at x_center, y_center
        d.glTranslatef( (float)arrowCenterX, 0.f, 0 );
        //  draw the oval using line segments
        d.glBegin(GL_LINE_STRIP);
        d.glVertex2d(0, arrowRadius.y);
        d.glVertex2d(arrowRadius.x, 0.);
        d.glVertex2d(0, -arrowRadius.y);
        d.glEnd();


        d.glBegin(GL_LINES);
        ///draw the top head
        d.glVertex2d(0., arrowRadius.y);
        d.glVertex2d(0., arrowRadius.y - 5. * meanPixelScale);

        d.glVertex2d(0., arrowRadius.y);
        d.glVertex2d(4. * meanPixelScale, arrowRadius.y - 3. * meanPixelScale); // 5^2 = 3^2+4^2

        ///draw the bottom head
        d.glVertex2d(0., -arrowRadius.y);
        d.glVertex2d(0., -arrowRadius.y + 5. * meanPixelScale);

        d.glVertex2d(0., -arrowRadius.y);
        d.glVertex2d(4. * meanPixelScale, -arrowRadius.y + 3. * meanPixelScale); // 5^2 = 3^2+4^2

        d.glEnd();

        d.glPopMatrix();
    }
    if (inverted) {
        double arrowXPosition = targetRadiusX + barExtra * 1.5;
        double arrowXHalfSize = 10 * meanPixelScale;
        double arrowHeadOffsetX = 3 * meanPixelScale;
        double arrowHeadOffsetY = 3 * meanPixelScale;

        d.glPushMatrix();
        d.glTranslatef( (float)arrowXPosition, 0, 0 );

        d.glBegin(GL_LINES);
        ///draw the central bar
        d.glVertex2d(-arrowXHalfSize, 0.);
        d.glVertex2d(+arrowXHalfSize, 0.);

        ///left triangle
        d.glVertex2d(-arrowXHalfSize, 0.);
        d.glVertex2d(-arrowXHalfSize + arrowHeadOffsetX, arrowHeadOffsetY);

        d.glVertex2d(-arrowXHalfSize, 0.);
        d.glVertex2d(-arrowXHalfSize + arrowHeadOffsetX, -arrowHeadOffsetY);

        ///right triangle
        d.glVertex2d(+arrowXHalfSize, 0.);
        d.glVertex2d(+arrowXHalfSize - arrowHeadOffsetX, arrowHeadOffsetY);

        d.glVertex2d(+arrowXHalfSize, 0.);
        d.glVertex2d(+arrowXHalfSize - arrowHeadOffsetX, -arrowHeadOffsetY);
        d.glEnd();

        d.glRotated(90., 0., 0., 1.);

        d.glBegin(GL_LINES);
        ///draw the central bar
        d.glVertex2d(-arrowXHalfSize, 0.);
        d.glVertex2d(+arrowXHalfSize, 0.);

        ///left triangle
        d.glVertex2d(-arrowXHalfSize, 0.);
        d.glVertex2d(-arrowXHalfSize + arrowHeadOffsetX, arrowHeadOffsetY);

        d.glVertex2d(-arrowXHalfSize, 0.);
        d.glVertex2d(-arrowXHalfSize + arrowHeadOffsetX, -arrowHeadOffsetY);

        ///right triangle
        d.glVertex2d(+arrowXHalfSize, 0.);
        d.glVertex2d(+arrowXHalfSize - arrowHeadOffsetX, arrowHeadOffsetY);

        d.glVertex2d(+arrowXHalfSize, 0.);
        d.glVertex2d(+arrowXHalfSize - arrowHeadOffsetX, -arrowHeadOffsetY);
        d.glEnd();

        d.glPopMatrix();
    }
} // drawRotationBar

// draw the interact
bool
TransformInteractHelper::draw(const DrawArgs &args)
{
    if ( !isShown(args.time) ) {
        return false;
    }

    // all drawing goes through d: OpenGL, or the DrawSuite for V2 overlays
    OverlayDraw d(args, _drawMode);
    if ( !d.canDraw() ) {
        return false; // nothing may be drawn in this action (see OverlayDraw::canDraw())
    }

    return drawOverlay(d, args);
}

bool
TransformInteractHelper::drawOverlay(OverlayDraw &d,
                                     const DrawArgs &args)
{
    const OfxPointD &pscale = args.pixelScale;
    const double time = args.time;

    bool hiDPI = _hiDPI ? _hiDPI->getValue() : false;
    double screenPixelRatio = hiDPI ? 2 : 1;
#ifdef OFX_EXTENSIONS_NATRON
    screenPixelRatio *= OverlayDraw::hostScreenPixelRatio(args); // 1 if the host does not set it
    //hiDPI |= args.screenPixelRatio > 1;
#endif
    screenPixelRatio = d.overlayScreenPixelRatio(screenPixelRatio); // DrawSuite: 1 if <= 0
    //TextRenderer::Font font = hiDPI ? TextRenderer::FONT_TIMES_ROMAN_24 : TextRenderer::FONT_HELVETICA_12;

    OfxRGBColourD color = { 0.8, 0.8, 0.8 };
    _interact->getSuggestedColour(color);
    GLdouble projection[16];
    d.glGetDoublev( GL_PROJECTION_MATRIX, projection);
    GLint viewport[4];
    d.glGetIntegerv(GL_VIEWPORT, viewport);
    OfxPointD shadow; // how much to translate GL_PROJECTION to get exactly one pixel on screen
    // one pixel in the projection; 0 for a degenerate viewport or projection (inf, then
    // inf - inf = NaN in the shadow translations)
    {
        const double denx = projection[0] * viewport[2];
        const double deny = projection[5] * viewport[3];
        shadow.x = (denx != 0.) ? 2. / denx : 0.;
        shadow.y = (deny != 0.) ? 2. / deny : 0.;
    }

    TransformParams tp;

    if (_mouseState == eReleased) {
        getTransformParams(time, tp);
    } else {
        tp = _tpDrag;
    }

    OfxPointD targetCenter;
    getTargetCenter(tp.center, tp.translate, &targetCenter);

    OfxPointD scale;
    ofxsTransformGetScale(tp.scale, tp.scaleUniform, &scale);

    OfxPointD targetRadius;
    getTargetRadius(scale, pscale, &targetRadius);

    OfxPointD left, right, bottom, top;
    getTargetPoints(targetCenter, targetRadius, &left, &bottom, &top, &right);


    GLdouble skewMatrix[16];
    skewMatrix[0] = ( tp.skewOrder ? 1. : (1. + tp.skewX * tp.skewY) ); skewMatrix[1] = tp.skewY; skewMatrix[2] = 0.; skewMatrix[3] = 0;
    skewMatrix[4] = tp.skewX; skewMatrix[5] = (tp.skewOrder ? (1. + tp.skewX * tp.skewY) : 1.); skewMatrix[6] = 0.; skewMatrix[7] = 0;
    skewMatrix[8] = 0.; skewMatrix[9] = 0.; skewMatrix[10] = 1.; skewMatrix[11] = 0;
    skewMatrix[12] = 0.; skewMatrix[13] = 0.; skewMatrix[14] = 0.; skewMatrix[15] = 1.;

    //glPushAttrib(GL_ALL_ATTRIB_BITS); // caller is responsible for protecting attribs

    d.glDisable(GL_LINE_STIPPLE);
    d.glEnable(GL_LINE_SMOOTH);
    d.glEnable(GL_POINT_SMOOTH);
    d.glEnable(GL_BLEND);
    d.glHint(GL_LINE_SMOOTH_HINT, GL_DONT_CARE);
    d.glLineWidth(static_cast<GLfloat>(1.5 * screenPixelRatio));
    d.glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    // The motion curve of the target center, from the keyframes of the translate parameter (and of the center
    // when it is not a pivot, since a drag then animates the center), read from the host before the first GL call
    PointTrajectory trajectory;
    if (_translate) {
        std::vector<double> keyTimes = pointTrajectoryKeyTimes(*_translate);
        if (_centerMode) {
            const std::vector<double> centerKeyTimes = pointTrajectoryKeyTimes(*_center);
            std::vector<double> merged;
            std::set_union( keyTimes.begin(), keyTimes.end(), centerKeyTimes.begin(), centerKeyTimes.end(),
                            std::back_inserter(merged) );
            keyTimes.swap(merged);
        }
        samplePointTrajectory(keyTimes, [this](double t) {
            OfxPointD center = { 0., 0. };
            OfxPointD translate = { 0., 0. };
            if (_center) {
                _center->getValueAtTime(t, center.x, center.y);
            }
            _translate->getValueAtTime(t, translate.x, translate.y);
            OfxPointD targetCenterAtTime;
            getTargetCenter(center, translate, &targetCenterAtTime);
            return targetCenterAtTime;
        }, &trajectory);
    }

    // Draw everything twice
    // l = 0: shadow
    // l = 1: drawing
    // with the DrawSuite, no shadow (the host's job): only the drawing pass
    for (int l = d.usesDrawSuite() ? 1 : 0; l < 2; ++l) {
        // shadow (uses GL_PROJECTION)
        d.glMatrixMode(GL_PROJECTION);
        int direction = (l == 0) ? 1 : -1;
        // translate (1,-1) pixels
        if ( !d.usesDrawSuite() ) {
            d.glTranslated(direction * shadow.x, -direction * shadow.y, 0);
        }
        d.glMatrixMode(GL_MODELVIEW); // Modelview should be used on Nuke

        // First, draw the motion curve, based on the keyframes for the translate parameter.
        if (_translate) {
            // Draw the motion curve a bit darker
            const double darken = 0.5;
            d.glColor3d(color.r * darken * l, color.g * darken * l, color.b * darken * l);
            if ( !trajectory.keys.empty() ) {
                d.glPointSize(static_cast<GLfloat>(POINT_SIZE * screenPixelRatio));
            }
            drawPointTrajectory(d, trajectory);
        }


        d.glColor3d(color.r * l, color.g * l, color.b * l);

        d.glPushMatrix();
        d.glTranslated(targetCenter.x, targetCenter.y, 0.);

        d.glRotated(tp.rotate, 0, 0., 1.);
        drawRotationBar(d, color, pscale, targetRadius.x, _mouseState == eDraggingRotationBar || _drawState == eRotationBarHovered, tp.inverted, l);
        d.glMultMatrixd(skewMatrix);
        d.glTranslated(-targetCenter.x, -targetCenter.y, 0.);

        drawEllipse(d, color, targetCenter, targetRadius, _mouseState == eDraggingCircle || _drawState == eCircleHovered, l);

        // add 180 to the angle to draw the arrows on the other side. unfortunately, this requires knowing
        // the mouse position in the ellipse frame
        double flip = 0.;
        if ( (_drawState == eSkewXBarHoverered) || (_drawState == eSkewYBarHoverered) ) {
            double rot = ofxsToRadians(tp.rotate);
            Matrix3x3 transformscale;
            transformscale = ofxsMatInverseTransformCanonical(0., 0., scale.x, scale.y, tp.skewX, tp.skewY, (bool)tp.skewOrder, rot, targetCenter.x, targetCenter.y);

            const Point3D previousPos = transformPoint( transformscale, Point3D(_lastMousePos.x, _lastMousePos.y, 1.) );
            if ( ( (_drawState == eSkewXBarHoverered) && (previousPos.y > targetCenter.y) ) ||
                 ( ( _drawState == eSkewYBarHoverered) && ( previousPos.x > targetCenter.x) ) ) {
                flip = 180.;
            }
        }
        drawSkewBar(d, color, targetCenter, pscale, targetRadius.y, _mouseState == eDraggingSkewXBar || _drawState == eSkewXBarHoverered, flip, l);
        drawSkewBar(d, color, targetCenter, pscale, targetRadius.x, _mouseState == eDraggingSkewYBar || _drawState == eSkewYBarHoverered, flip - 90., l);


        drawSquare(d, color, targetCenter, pscale, _mouseState == eDraggingTranslation || _mouseState == eDraggingCenter || _drawState == eCenterPointHovered, ctrlDown(), l);
        drawSquare(d, color, left, pscale, _mouseState == eDraggingLeftPoint || _drawState == eLeftPointHovered, false, l);
        drawSquare(d, color, right, pscale, _mouseState == eDraggingRightPoint || _drawState == eRightPointHovered, false, l);
        drawSquare(d, color, top, pscale, _mouseState == eDraggingTopPoint || _drawState == eTopPointHovered, false, l);
        drawSquare(d, color, bottom, pscale, _mouseState == eDraggingBottomPoint || _drawState == eBottomPointHovered, false, l);

        d.glPopMatrix();
    }
    //glPopAttrib();

    return true;
} // TransformInteractHelper::drawOverlay

static bool
squareContains(const Point3D& pos,
               const OfxRectD& rect,
               double toleranceX = 0.,
               double toleranceY = 0.)
{
    return ( pos.x >= (rect.x1 - toleranceX) && pos.x < (rect.x2 + toleranceX)
             && pos.y >= (rect.y1 - toleranceY) && pos.y < (rect.y2 + toleranceY) );
}

static bool
isOnEllipseBorder(const Point3D& pos,
                  const OfxPointD& targetRadius,
                  const OfxPointD& targetCenter,
                  double epsilon = 0.1)
{
    if ( (targetRadius.x == 0.) || (targetRadius.y == 0.) ) {
        // a zero pixel scale (buggy host) would give 0/0
        return false;
    }
    double v = ( (pos.x - targetCenter.x) * (pos.x - targetCenter.x) / (targetRadius.x * targetRadius.x) +
                 (pos.y - targetCenter.y) * (pos.y - targetCenter.y) / (targetRadius.y * targetRadius.y) );

    if ( ( v <= (1. + epsilon) ) && ( v >= (1. - epsilon) ) ) {
        return true;
    }

    return false;
}

static bool
isOnSkewXBar(const Point3D& pos,
             double targetRadiusY,
             const OfxPointD& center,
             const OfxPointD& pixelScale,
             double tolerance)
{
    // we are not axis-aligned
    double meanPixelScale = (pixelScale.x + pixelScale.y) / 2.;
    double barHalfSize = targetRadiusY + (20. * meanPixelScale);

    if ( ( pos.x >= (center.x - tolerance) ) && ( pos.x <= (center.x + tolerance) ) &&
         ( pos.y >= (center.y - barHalfSize - tolerance) ) && ( pos.y <= (center.y + barHalfSize + tolerance) ) ) {
        return true;
    }

    return false;
}

static bool
isOnSkewYBar(const Point3D& pos,
             double targetRadiusX,
             const OfxPointD& center,
             const OfxPointD& pixelScale,
             double tolerance)
{
    // we are not axis-aligned
    double meanPixelScale = (pixelScale.x + pixelScale.y) / 2.;
    double barHalfSize = targetRadiusX + (20. * meanPixelScale);

    if ( ( pos.y >= (center.y - tolerance) ) && ( pos.y <= (center.y + tolerance) ) &&
         ( pos.x >= (center.x - barHalfSize - tolerance) ) && ( pos.x <= (center.x + barHalfSize + tolerance) ) ) {
        return true;
    }

    return false;
}

static bool
isOnRotationBar(const Point3D& pos,
                double targetRadiusX,
                const OfxPointD& center,
                const OfxPointD& pixelScale,
                double tolerance)
{
    // we are not axis-aligned
    double meanPixelScale = (pixelScale.x + pixelScale.y) / 2.;
    double barExtra = 30. * meanPixelScale;

    if ( ( pos.x >= (center.x - tolerance) ) && ( pos.x <= (center.x + targetRadiusX + barExtra + tolerance) ) &&
         ( pos.y >= (center.y  - tolerance) ) && ( pos.y <= (center.y + tolerance) ) ) {
        return true;
    }

    return false;
}

static OfxRectD
rectFromCenterPoint(const OfxPointD& center,
                    const OfxPointD& pixelScale)
{
    // we are not axis-aligned
    double meanPixelScale = (pixelScale.x + pixelScale.y) / 2.;
    OfxRectD ret;

    ret.x1 = center.x - (POINT_SIZE / 2.) * meanPixelScale;
    ret.x2 = center.x + (POINT_SIZE / 2.) * meanPixelScale;
    ret.y1 = center.y - (POINT_SIZE / 2.) * meanPixelScale;
    ret.y2 = center.y + (POINT_SIZE / 2.) * meanPixelScale;

    return ret;
}

// overridden functions from Interact to do things
// direction, in canonical coordinates, of the local axis (ax, ay) of the
// transform overlay, i.e. after rotation and skew
static OfxPointD
overlayAxisDirection(const TransformParams& tp,
                     const OfxPointD& targetCenter,
                     double ax,
                     double ay)
{
    // same matrix as the hit tests in penMotion/penDown, which map the
    // canonical pen position to the local frame of the handles
    Matrix3x3 toLocal = ofxsMatInverseTransformCanonical(0., 0., 1., 1., tp.skewX, tp.skewY, (bool)tp.skewOrder, ofxsToRadians(tp.rotate), targetCenter.x, targetCenter.y);
    Matrix3x3 fromLocal;
    OfxPointD d = {ax, ay};

    if ( !toLocal.inverse(&fromLocal) ) {
        return d;
    }
    Point3D c(targetCenter.x, targetCenter.y, 1.);
    Point3D p(targetCenter.x + ax, targetCenter.y + ay, 1.);
    c = fromLocal * c;
    p = fromLocal * p;
    if ( (c.z == 0.) || (p.z == 0.) ) {
        return d;
    }
    d.x = p.x / p.z - c.x / c.z;
    d.y = p.y / p.z - c.y / c.z;

    return d;
}

const char*
TransformInteractHelper::cursorName(const TransformParams& tp,
                                    const OfxPointD& targetCenter,
                                    const OfxPointD& penPos,
                                    const OfxPointD& pscale) const
{
    enum { eNone, eMove, eRotate, eRotating, eAxisX, eAxisY, eRadial } kind = eNone;

    switch (_mouseState) {
    case eDraggingTranslation:
    case eDraggingCenter:
        kind = eMove;
        break;
    case eDraggingRotationBar:
        kind = eRotating;
        break;
    case eDraggingLeftPoint:
    case eDraggingRightPoint:
    case eDraggingSkewXBar:
        kind = eAxisX;
        break;
    case eDraggingTopPoint:
    case eDraggingBottomPoint:
    case eDraggingSkewYBar:
        kind = eAxisY;
        break;
    case eDraggingCircle:
        kind = eRadial;
        break;
    case eReleased:
        switch (_drawState) {
        case eCenterPointHovered:
            kind = eMove;
            break;
        case eRotationBarHovered:
            kind = eRotate;
            break;
        case eLeftPointHovered:
        case eRightPointHovered:
        case eSkewXBarHoverered:
            kind = eAxisX;
            break;
        case eTopPointHovered:
        case eBottomPointHovered:
        case eSkewYBarHoverered:
            kind = eAxisY;
            break;
        case eCircleHovered:
            kind = eRadial;
            break;
        case eInActive:
            break;
        }
        break;
    }

    switch (kind) {
    case eNone:
        return NULL;
    case eMove:
        return kOfxsCursorMove;
    case eRotate:
        return kOfxsCursorGrab;
    case eRotating:
        return kOfxsCursorGrabbing;
    case eAxisX: {
        OfxPointD d = overlayAxisDirection(tp, targetCenter, 1., 0.);

        return InteractCursor::resizeCursorForDirection(d.x, d.y, pscale);
    }
    case eAxisY: {
        OfxPointD d = overlayAxisDirection(tp, targetCenter, 0., 1.);

        return InteractCursor::resizeCursorForDirection(d.x, d.y, pscale);
    }
    case eRadial:
        return InteractCursor::resizeCursorForDirection(penPos.x - targetCenter.x, penPos.y - targetCenter.y, pscale);
    }

    return NULL;
}

void
TransformInteractHelper::updateCursor(const TransformParams& tp,
                                      const OfxPointD& penPos,
                                      const OfxPointD& pscale)
{
    OfxPointD targetCenter;

    getTargetCenter(tp.center, tp.translate, &targetCenter);
    const char* name = cursorName(tp, targetCenter, penPos, pscale);
    if (!name) {
        // not over a handle: give the cursor back to the host
        _cursor.release(_interact);

        return;
    }
    _cursor.set(_interact, name);
}

// A center drag with a translate param, where the center is a pivot (Transform, DirBlur; not
// GodRays, whose center is the light), moves the translate
// too, so that the image stays in place: the overlay is drawn on the transformed image. R maps
// a pen motion to the center motion. Not with a zero (or denormal) scale, which collapses the
// transformed image (1/0, then inf*0 = NaN in R); FLT_MIN is the limit used by
// ofxsMatInverseTransformCanonical.
static bool
centerDragCompensation(const TransformParams& tp,
                       bool centerIsPivot,
                       Matrix3x3* R)
{
    OfxPointD scale;

    ofxsTransformGetScale(tp.scale, tp.scaleUniform, &scale);
    if ( !centerIsPivot || (std::fabs(scale.x) < FLT_MIN) || (std::fabs(scale.y) < FLT_MIN) ) {
        return false;
    }
    *R = ofxsMatScale(1. / scale.x, 1. / scale.y) * ofxsMatSkewXY(-tp.skewX, -tp.skewY, !tp.skewOrder) * ofxsMatRotation( ofxsToRadians(tp.rotate) );

    return true;
}

// The translate change that keeps the image in place when the center moves by (dxrot, dyrot):
// translate += Rinv * (dxrot, dyrot) - (dxrot, dyrot)
static void
compensateCenterMove(const Matrix3x3& Rinv,
                     double dxrot,
                     double dyrot,
                     OfxPointD* translate)
{
    const Point3D dRot = transformPoint( Rinv, Point3D(dxrot, dyrot, 1.) );

    translate->x += dRot.x - dxrot;
    translate->y += dRot.y - dyrot;
}

// Whether a drag changed one of the values that setTransformParams sets.
static bool
dragValuesDiffer(const TransformParams& a,
                 const TransformParams& b)
{
    return (a.center.x != b.center.x) || (a.center.y != b.center.y) ||
           (a.translate.x != b.translate.x) || (a.translate.y != b.translate.y) ||
           (a.scale.x != b.scale.x) || (a.scale.y != b.scale.y) ||
           (a.rotate != b.rotate) || (a.skewX != b.skewX) || (a.skewY != b.skewY);
}

TransformParams
TransformInteractHelper::roundedDragParams(const OfxPointD& pscale) const
{
    TransformParams tp = _tpDrag;

    // round to the closest int, 1/10 int, etc: this makes parameter editing easier
    if (_mouseState == eDraggingTranslation) {
        tp.translate = Coords::fround(tp.translate, pscale);
    } else if (_mouseState == eDraggingCenter) {
        tp.center = Coords::fround(tp.center, pscale);
        // the translate compensates the rounded center move, so that the image stays in place
        Matrix3x3 R, Rinv;
        if ( centerDragCompensation(tp, !_centerMode, &R) && R.inverse(&Rinv) ) {
            compensateCenterMove(Rinv, tp.center.x - _tpDrag.center.x, tp.center.y - _tpDrag.center.y, &tp.translate);
        }
    }

    return tp;
}

bool
TransformInteractHelper::penMotion(const PenArgs &args)
{
    if ( !isShown(args.time) ) {
        // the overlay is hidden: give the cursor back if we had set it, and abandon the drag (if any), which must not go
        // on if the overlay is shown again before pen up
        abandonDrag();

        return false;
    }
    const OfxPointD &pscale = args.pixelScale;
    const double time = args.time;
    TransformParams tp;

    if (_mouseState == eReleased) {
        getTransformParams(time, tp);
    }
    else {
        tp = _tpDrag;
    }

    bool redraw = false;
    bool valuesChanged = false; // a drag changed a transform value
    OfxPointD targetCenter;
    getTargetCenter(tp.center, tp.translate, &targetCenter);

    OfxPointD scale;
    ofxsTransformGetScale(tp.scale, tp.scaleUniform, &scale);

    OfxPointD targetRadius;
    getTargetRadius(scale, pscale, &targetRadius);

    OfxPointD left, right, bottom, top;
    getTargetPoints(targetCenter, targetRadius, &left, &bottom, &top, &right);

    OfxRectD centerPoint = rectFromCenterPoint(targetCenter, pscale);
    OfxRectD leftPoint = rectFromCenterPoint(left, pscale);
    OfxRectD rightPoint = rectFromCenterPoint(right, pscale);
    OfxRectD topPoint = rectFromCenterPoint(top, pscale);
    OfxRectD bottomPoint = rectFromCenterPoint(bottom, pscale);


    //double dx = args.penPosition.x - _lastMousePos.x;
    //double dy = args.penPosition.y - _lastMousePos.y;
    double rot = ofxsToRadians(tp.rotate);
    const Point3D penPos(args.penPosition.x, args.penPosition.y, 1.);
    const Point3D prevPenPos(_lastMousePos.x, _lastMousePos.y, 1.);

    Matrix3x3 rotation, transform, transformscale;
    ////for the rotation bar/translation/center dragging we dont use the same transform, we don't want to undo the rotation transform
    if ( (_mouseState != eDraggingTranslation) && (_mouseState != eDraggingCenter) ) {
        ///undo skew + rotation to the current position
        rotation = ofxsMatInverseTransformCanonical(0., 0., 1., 1., 0., 0., false, rot, targetCenter.x, targetCenter.y);
        transform = ofxsMatInverseTransformCanonical(0., 0., 1., 1., tp.skewX, tp.skewY, (bool)tp.skewOrder, rot, targetCenter.x, targetCenter.y);
        transformscale = ofxsMatInverseTransformCanonical(0., 0., scale.x, scale.y, tp.skewX, tp.skewY, (bool)tp.skewOrder, rot, targetCenter.x, targetCenter.y);
    } else {
        rotation = ofxsMatInverseTransformCanonical(0., 0., 1., 1., 0., 0., false, 0., targetCenter.x, targetCenter.y);
        transform = ofxsMatInverseTransformCanonical(0., 0., 1., 1., tp.skewX, tp.skewY, (bool)tp.skewOrder, 0., targetCenter.x, targetCenter.y);
        transformscale = ofxsMatInverseTransformCanonical(0., 0., scale.x, scale.y, tp.skewX, tp.skewY, (bool)tp.skewOrder, 0., targetCenter.x, targetCenter.y);
    }

    const Point3D rotationPos = transformPoint(rotation, penPos);
    const Point3D transformedPos = transformPoint(transform, penPos);
    const Point3D previousPos = transformPoint(transformscale, prevPenPos);
    const Point3D currentPos = transformPoint(transformscale, penPos);

    if (_mouseState == eReleased) {
        // we are not axis-aligned
        // the same tolerances as penDown, so that a highlighted handle is the one a click grabs
        const double toleranceX = kHandleTolerance * pscale.x;
        const double toleranceY = kHandleTolerance * pscale.y;
        DrawStateEnum newState = _drawState;
        if ( squareContains(transformedPos, centerPoint, toleranceX, toleranceY) ) {
            newState = eCenterPointHovered;
        } else if ( squareContains(transformedPos, leftPoint, toleranceX, toleranceY) ) {
            newState = eLeftPointHovered;
        } else if ( squareContains(transformedPos, rightPoint, toleranceX, toleranceY) ) {
            newState = eRightPointHovered;
        } else if ( squareContains(transformedPos, topPoint, toleranceX, toleranceY) ) {
            newState = eTopPointHovered;
        } else if ( squareContains(transformedPos, bottomPoint, toleranceX, toleranceY) ) {
            newState = eBottomPointHovered;
        } else if ( isOnEllipseBorder(transformedPos, targetRadius, targetCenter) ) {
            newState = eCircleHovered;
        } else if ( isOnRotationBar(rotationPos, targetRadius.x, targetCenter, pscale, toleranceY) ) {
            newState = eRotationBarHovered;
        } else if ( isOnSkewXBar(transformedPos, targetRadius.y, targetCenter, pscale, toleranceY) ) {
            newState = eSkewXBarHoverered;
        } else if ( isOnSkewYBar(transformedPos, targetRadius.x, targetCenter, pscale, toleranceX) ) {
            newState = eSkewYBarHoverered;
        } else {
            newState = eInActive;
        }
        redraw = _drawState != newState;
        _drawState = newState;
    } else if (_mouseState == eDraggingCircle) {
        double minX, minY, maxX, maxY;
        _scale->getRange(minX, minY, maxX, maxY);

        // Scale is the scale at penDown times the ratio of the pen's distances to the center, now
        // and at penDown, with the points backtransformed by the transform at penDown (the
        // center, rotation and skew don't change during this drag). Not from the previous
        // motion: a pass through the center (Scale 0) recovers when the pen moves out (#311).
        const Matrix3x3 startTransformScale = ofxsMatInverseTransformCanonical(0., 0., _circleDragScale.x, _circleDragScale.y, tp.skewX, tp.skewY, (bool)tp.skewOrder, rot, targetCenter.x, targetCenter.y);
        const Point3D startPos = transformPoint( startTransformScale, Point3D(_circleDragPenPos.x, _circleDragPenPos.y, 1.) );
        const Point3D pos = transformPoint(startTransformScale, penPos);
        const double startDistSq = (targetCenter.x - startPos.x) * (targetCenter.x - startPos.x) + (targetCenter.y - startPos.y) * (targetCenter.y - startPos.y);
        if (startDistSq != 0.) {
            const double distSq = (targetCenter.x - pos.x) * (targetCenter.x - pos.x) + (targetCenter.y - pos.y) * (targetCenter.y - pos.y);
            const double distRatio = std::sqrt( (std::max)(distSq / startDistSq, 0.) );
            // within the scale param's range, as the other scale handles
            scale.x = (std::max)( minX, (std::min)(_circleDragScale.x * distRatio, maxX) );
            scale.y = (std::max)( minY, (std::min)(_circleDragScale.y * distRatio, maxY) );
            tp.scale = scale;
            valuesChanged = true;
        } else {
            // a start on the center (not after a penDown on the circle, which is off it; the same
            // rule as openfx-arena's OCL overlay): Scale is unchanged, and the drag restarts from
            // this motion and the current scale
            _circleDragPenPos = args.penPosition;
            _circleDragScale = scale;
        }
    } else if ( (_mouseState == eDraggingLeftPoint) || (_mouseState == eDraggingRightPoint) ) {
        // avoid division by zero
        if (targetCenter.x != previousPos.x) {
            double minX, minY, maxX, maxY;
            _scale->getRange(minX, minY, maxX, maxY);
            const double scaleRatio = (targetCenter.x - currentPos.x) / (targetCenter.x - previousPos.x);
            OfxPointD newScale;
            newScale.x = scale.x * scaleRatio;
            newScale.x = (std::max)( minX, (std::min)(newScale.x, maxX) );
            newScale.y = tp.scaleUniform ? newScale.x : scale.y;
            tp.scale = newScale;
            valuesChanged = true;
        }
    } else if ( (_mouseState == eDraggingTopPoint) || (_mouseState == eDraggingBottomPoint) ) {
        // avoid division by zero
        if (targetCenter.y != previousPos.y) {
            double minX, minY, maxX, maxY;
            _scale->getRange(minX, minY, maxX, maxY);
            const double scaleRatio = (targetCenter.y - currentPos.y) / (targetCenter.y - previousPos.y);
            OfxPointD newScale;
            newScale.y = scale.y * scaleRatio;
            newScale.y = (std::max)( minY, (std::min)(newScale.y, maxY) );
            newScale.x = tp.scaleUniform ? newScale.y : scale.x;
            tp.scale = newScale;
            valuesChanged = true;
        }
    } else if (_mouseState == eDraggingTranslation) {
        double dx = args.penPosition.x - _lastMousePos.x;
        double dy = args.penPosition.y - _lastMousePos.y;

        if ( (_orientation == eOrientationNotSet) && shiftDown() ) {
            _orientation = std::abs(dx) > std::abs(dy) ? eOrientationHorizontal : eOrientationVertical;
        }

        dx = _orientation == eOrientationVertical ? 0 : dx;
        dy = _orientation == eOrientationHorizontal ? 0 : dy;
        // unrounded: only the copy written to the params is rounded (roundedDragParams)
        tp.translate.x += dx;
        tp.translate.y += dy;
        valuesChanged = true;
    } else if (_mouseState == eDraggingCenter) {
        Matrix3x3 R;
        const bool compensate = centerDragCompensation(tp, !_centerMode, &R);
        double dx = args.penPosition.x - _lastMousePos.x;
        double dy = args.penPosition.y - _lastMousePos.y;

        if ( (_orientation == eOrientationNotSet) && shiftDown() ) {
            _orientation = std::abs(dx) > std::abs(dy) ? eOrientationHorizontal : eOrientationVertical;
        }

        dx = _orientation == eOrientationVertical ? 0 : dx;
        dy = _orientation == eOrientationHorizontal ? 0 : dy;

        double dxrot, dyrot;
        if (!compensate) {
            dxrot = dx;
            dyrot = dy;
        } else {
            // the center is a pivot and there is a _translate param (Transform/DirBlur, not
            // GodRays): compensate the rotation, because the
            // interact is visualized on the transformed image
            const Point3D dRot = transformPoint( R, Point3D(dx, dy, 1.) );
            dxrot = dRot.x;
            dyrot = dRot.y;
        }
        // unrounded: only the copy written to the params is rounded (roundedDragParams)
        tp.center.x += dxrot;
        tp.center.y += dyrot;
        valuesChanged = true;
        if (compensate) {
            Matrix3x3 Rinv;
            if ( R.inverse(&Rinv) ) {
                compensateCenterMove(Rinv, dxrot, dyrot, &tp.translate);
            }
        }
    } else if (_mouseState == eDraggingRotationBar) {
        // add the change of the pen's angle around the center since the last event, wrapped to
        // [-180, 180] degrees: a tap or a pressure-only event leaves rotate exactly unchanged (#270)
        const double angle = std::atan2(penPos.y - targetCenter.y, penPos.x - targetCenter.x);
        const double dDegrees = std::remainder(ofxsToDegrees(angle - _rotationBarAngle), 360.);
        if (dDegrees != 0.) {
            _rotationBarAngle = angle;
            _rotationBarRotate += dDegrees;
            double angledegrees = _rotationBarRotate;
            double closest90 = 90. * std::floor( (angledegrees + 45.) / 90. );
            if (std::fabs(angledegrees - closest90) < 5.) {
                // snap to closest multiple of 90.
                angledegrees = closest90;
            }
            tp.rotate = angledegrees;
        }
        // handled even if the pen didn't turn, as the translation drag (nothing is written then)
        valuesChanged = true;
    } else if (_mouseState == eDraggingSkewXBar) {
        // avoid division by zero, and by a denormal scale (scale.x / scale.y = inf, then inf*0)
        if ( (std::fabs(scale.y) >= FLT_MIN) && (currentPos.y != targetCenter.y) ) {
            const double addSkew = (scale.x / scale.y) * (currentPos.x - previousPos.x) / (currentPos.y - targetCenter.y);
            tp.skewX = tp.skewX + addSkew;
            valuesChanged = true;
        }
    } else if (_mouseState == eDraggingSkewYBar) {
        // avoid division by zero, and by a denormal scale (scale.y / scale.x = inf, then inf*0)
        if ( (std::fabs(scale.x) >= FLT_MIN) && (currentPos.x != targetCenter.x) ) {
            const double addSkew = (scale.y / scale.x) * (currentPos.y - previousPos.y) / (currentPos.x - targetCenter.x);
            tp.skewY = tp.skewY + addSkew;
            valuesChanged = true;
        }
    } else {
        assert(false);
    }

    if ( (_mouseState != eReleased) && dragValuesDiffer(tp, _tpDrag) ) {
        _dragMoved = true;
    }
    // the drag state takes this motion before the write: if a setValue throws
    // (OFX::Exception::Suite, a host that refuses the write), the next motion adds its own pen
    // motion only, and writes the values, which still differ from _tpWritten (#310)
    _tpDrag = tp;
    _lastMousePos = args.penPosition;

    bool wrote = false;
    // not before the drag moved (a pressure-only event), even if its rounded values differ from
    // off-grid params, as penUp (#295)
    if ( (_mouseState != eReleased) && _interactiveDrag && valuesChanged && _dragMoved ) {
        // not if the rounded values are those of the params (a sub-pixel or pressure-only motion)
        const TransformParams written = roundedDragParams(pscale);
        if ( dragValuesDiffer(written, _tpWritten) ) {
            setTransformParams(written);
            _tpWritten = written;
            // no need to redraw overlay since it is slave to the paramaters
            wrote = true;
        }
    }
    if ( !wrote && (redraw || valuesChanged) ) {
        _interact->requestRedraw();
    }

    // report the cursor for the hovered or dragged handle; the host reads it
    // whether or not the event is trapped, so the return value is unchanged
    updateCursor(tp, args.penPosition, pscale);

    return valuesChanged;
} // TransformInteractHelper::penMotion

bool
TransformInteractHelper::penDown(const PenArgs &args)
{
    if ( !isShown(args.time) ) {
        // the overlay was hidden during a drag whose pen up never came (if any): abandon it
        abandonDrag();

        return false;
    }

    const OfxPointD &pscale = args.pixelScale;
    const double time = args.time;
    TransformParams tp;

    if (_mouseState == eReleased) {
        getTransformParams(time, tp);
        if (_interactive) {
            _interactive->getValueAtTime(args.time, _interactiveDrag);
        }
        _tpWritten = tp;
        _dragMoved = false; // a new drag (otherwise, this continues the drag of _tpDrag)
    } else {
        tp = _tpDrag;
    }

    OfxPointD targetCenter;
    getTargetCenter(tp.center, tp.translate, &targetCenter);

    OfxPointD scale;
    ofxsTransformGetScale(tp.scale, tp.scaleUniform, &scale);

    OfxPointD targetRadius;
    getTargetRadius(scale, pscale, &targetRadius);

    OfxPointD left, right, bottom, top;
    getTargetPoints(targetCenter, targetRadius, &left, &bottom, &top, &right);

    OfxRectD centerPoint = rectFromCenterPoint(targetCenter, pscale);
    OfxRectD leftPoint = rectFromCenterPoint(left, pscale);
    OfxRectD rightPoint = rectFromCenterPoint(right, pscale);
    OfxRectD topPoint = rectFromCenterPoint(top, pscale);
    OfxRectD bottomPoint = rectFromCenterPoint(bottom, pscale);
    const Point3D penPos(args.penPosition.x, args.penPosition.y, 1.);

    double rot = ofxsToRadians(tp.rotate);

    ///now undo skew + rotation to the current position
    Matrix3x3 rotation, transform;
    rotation = ofxsMatInverseTransformCanonical(0., 0., 1., 1., 0., 0., false, rot, targetCenter.x, targetCenter.y);
    transform = ofxsMatInverseTransformCanonical(0., 0., 1., 1., tp.skewX, tp.skewY, (bool)tp.skewOrder, rot, targetCenter.x, targetCenter.y);

    const Point3D rotationPos = transformPoint(rotation, penPos);
    const Point3D transformedPos = transformPoint(transform, penPos);

    _orientation = eOrientationAllDirections;

    double pressToleranceX = kHandleTolerance * pscale.x;
    double pressToleranceY = kHandleTolerance * pscale.y;
    bool didSomething = false;
    MouseStateEnum newState = _mouseState;
    if ( squareContains(transformedPos, centerPoint, pressToleranceX, pressToleranceY) ) {
        newState = ( ctrlDown() ? eDraggingCenter : eDraggingTranslation );
        if ( shiftDown() ) {
            _orientation = eOrientationNotSet;
        }
    } else if ( squareContains(transformedPos, leftPoint, pressToleranceX, pressToleranceY) ) {
        newState = eDraggingLeftPoint;
    } else if ( squareContains(transformedPos, rightPoint, pressToleranceX, pressToleranceY) ) {
        newState = eDraggingRightPoint;
    } else if ( squareContains(transformedPos, topPoint, pressToleranceX, pressToleranceY) ) {
        newState = eDraggingTopPoint;
    } else if ( squareContains(transformedPos, bottomPoint, pressToleranceX, pressToleranceY) ) {
        newState = eDraggingBottomPoint;
    } else if ( isOnEllipseBorder(transformedPos, targetRadius, targetCenter) ) {
        newState = eDraggingCircle;
        if (_mouseState != eDraggingCircle) {
            // a new drag (a penDown during the drag, e.g. from a tablet, keeps its start)
            _circleDragPenPos = args.penPosition;
            _circleDragScale = scale;
        }
    } else if ( isOnRotationBar(rotationPos, targetRadius.x, targetCenter, pscale, pressToleranceY) ) {
        newState = eDraggingRotationBar;
        if (_mouseState != eDraggingRotationBar) {
            // a new drag (a penDown during the drag, e.g. from a tablet, keeps the unsnapped rotate)
            _rotationBarAngle = std::atan2(args.penPosition.y - targetCenter.y, args.penPosition.x - targetCenter.x);
            _rotationBarRotate = tp.rotate;
        }
    } else if ( isOnSkewXBar(transformedPos, targetRadius.y, targetCenter, pscale, pressToleranceY) ) {
        newState = eDraggingSkewXBar;
    } else if ( isOnSkewYBar(transformedPos, targetRadius.x, targetCenter, pscale, pressToleranceX) ) {
        newState = eDraggingSkewYBar;
    } else {
        newState = eReleased;
    }
    didSomething = _mouseState != newState;
    _mouseState = newState;

    _lastMousePos = args.penPosition;

    _tpDrag = tp;

    if (didSomething) {
        _interact->requestRedraw();
        updateCursor(tp, args.penPosition, pscale);
    }

    return didSomething;
} // TransformInteractHelper::penDown

bool
TransformInteractHelper::penUp(const PenArgs &args)
{
    if ( !isShown(args.time) ) {
        // the overlay was hidden during the drag (if any): abandon it, so that the next hover
        // does not drag a handle
        abandonDrag();

        return false;
    }
    bool ret = _mouseState != eReleased;
    // Leave the drag state when this function exits, even if a setValue below throws
    // (OFX::Exception::Suite): otherwise the next hover would keep dragging.
    struct ResetMouseState
    {
        MouseStateEnum& state;
        ~ResetMouseState() { state = eReleased; }
    } resetMouseState = { _mouseState };

    if ( !_interactiveDrag && ret && _dragMoved ) {
        // a click, or a motion that leaves the rounded values those of the params, sets nothing
        // (no keyframe, no undo step)
        const TransformParams written = roundedDragParams(args.pixelScale);
        if ( dragValuesDiffer(written, _tpWritten) ) {
            setTransformParams(written);
        }
    }
    
    if (ret) {
        // Request redraw, because items may be highlighted in previous state.
        _interact->requestRedraw();
    }

    _mouseState = eReleased; // now, for penMotion below
    _lastMousePos = args.penPosition;

    if (ret) {
        // Recompute the hover state (highlighted handle) and the cursor at the
        // pen position, as a PenMotion would: _drawState is only set by hover
        // motions, so it may be stale (penDown not preceded by a hover, or the
        // pen left the handle during the drag), and no motion may follow
        // (tablet lift-off). The return value is ignored: this is not a motion.
        penMotion(args);
    }

    return ret;
}

// keyDown and keyUp redraw on a modifier event (Control only outside center mode, where it is
// always on): the drawn state comes from the Support library's modifiers (getKeyModifiers()),
// which are already updated. Note that on the Mac: cmd/apple/cloverleaf is kOfxKey_Control_L,
// ctrl is kOfxKey_Meta_L, alt/option is kOfxKey_Alt_L.
bool
TransformInteractHelper::isRedrawingModifierKey(const KeyArgs &args) const
{
    return ( !_centerMode && ( (args.keySymbol == kOfxKey_Control_L) || (args.keySymbol == kOfxKey_Control_R) ) ) ||
           (args.keySymbol == kOfxKey_Shift_L) || (args.keySymbol == kOfxKey_Shift_R);
}

bool
TransformInteractHelper::keyDown(const KeyArgs &args)
{
    // Always process, even if interact is not open, since this concerns modifiers
    if ( (args.keySymbol == kOfxKey_Shift_L) || (args.keySymbol == kOfxKey_Shift_R) ) {
        _orientation = eOrientationNotSet;
    }
    if ( isRedrawingModifierKey(args) ) {
        _interact->requestRedraw();
    }

    // modifiers are not "caught"
    return false;
}

bool
TransformInteractHelper::ctrlDown() const
{
    if (_centerMode) {
        return true;
    }

    return (_interact->getKeyModifiers() & OFXS_KEY_MODIFIER_CONTROL) != 0;
}

bool
TransformInteractHelper::shiftDown() const
{
    return (_interact->getKeyModifiers() & OFXS_KEY_MODIFIER_SHIFT) != 0;
}

bool
TransformInteractHelper::keyUp(const KeyArgs &args)
{
    // Always process, even if interact is not open, since this concerns modifiers
    // (the modifiers are already updated in keyUp: the other Shift key may still be down)
    if ( ( (args.keySymbol == kOfxKey_Shift_L) || (args.keySymbol == kOfxKey_Shift_R) ) && !shiftDown() ) {
        _orientation = eOrientationAllDirections;
    }
    if ( isRedrawingModifierKey(args) ) {
        _interact->requestRedraw();
    }

    // modifiers are not "caught"
    return false;
}

/** @brief Called when the interact is loses input focus */
void
TransformInteractHelper::loseFocus(const FocusArgs & /*args*/)
{
    // the host restores its own cursor
    abandonDrag();
}
} // namespace OFX
