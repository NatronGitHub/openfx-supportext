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
 * OFX generic position interact.
 */

#ifndef openfx_supportext_ofxsPositionInteract_h
#define openfx_supportext_ofxsPositionInteract_h

#include <algorithm>
#include <cmath>
#include <cassert>
#include <string>
#include <vector>

#if defined(_WIN32) && !defined(__MINGW32__)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h> // for WINGDIAPI and APIENTRY, used by GL/gl.h
#endif

#ifdef __APPLE__
#ifndef GL_SILENCE_DEPRECATION
#define GL_SILENCE_DEPRECATION // Yes, we are still doing OpenGL 2.1
#endif
#include <OpenGL/gl.h>
#else
#include <GL/gl.h>
#endif

#include <ofxsInteract.h>
#include <ofxsImageEffect.h>
#include "ofxsInteractCursor.h"
#include "ofxsOGLTextRenderer.h"
#include "ofxsOGLHiDPI.h"
#include "ofxsOverlayDraw.h"
#include "ofxsMacros.h"
#include "ofxsCoords.h" // Coords::fround

namespace OFX {

// Samples the curve of p (see samplePointTrajectory in ofxsOverlayDraw.h).
// Reads the param from the host, so it may throw.
inline void
getPointTrajectory(Double2DParam* p, PointTrajectory* t)
{
    samplePointTrajectory(pointTrajectoryKeyTimes(*p), [p](double time) {
        OfxPointD pt;
        p->getValueAtTime(time, pt.x, pt.y);
        return pt;
    }, t);
}

// Reads the trajectory from the host (which may throw) before the first GL call, then draws it.
inline void
drawPointTrajectory(OverlayDraw& d, Double2DParam* p)
{
    PointTrajectory t;

    getPointTrajectory(p, &t);
    drawPointTrajectory(d, t);
}




/// One point handle of a PointsInteract.
struct PointsInteractPoint
{
    explicit PointsInteractPoint(const std::string& paramName)
        : name(paramName)
        , label()
        , colour()
        , hostColour(false)
        , size(5.)
        , updateWhileDragging(false)
        , interactiveName()
    {
        colour.r = colour.g = colour.b = 0.8;
    }

    std::string name; ///< the Double2D param, an eDoubleTypeXYAbsolute position
    std::string label; ///< drawn above the point; none if empty
    OfxRGBColourD colour; ///< its colour (green while the pen hovers or drags it)
    bool hostColour; ///< use the host's suggested overlay colour instead of colour, if the host has one
    double size; ///< GL point size in screen pixels; the pen picks it within size + 1 pixels in x and y
    bool updateWhileDragging; ///< set the param at each pen motion (the host renders during the drag), else at pen-up only
    std::string interactiveName; ///< if not empty, a Boolean param read at pen down instead of updateWhileDragging
};

/// The largest radius of a styled point, in screen pixels (as G'MIC-Qt's keypoints).
inline constexpr double kPointsInteractMaxRadius = 100000.;

/// How PointsInteract draws and picks one point at a given time (PointsInteract::pointStyle()).
/// The default, PointsInteractStyle(), is the drawing of the PointsInteractPoint: a GL point with a
/// one-pixel shadow, green while the pen hovers or drags it, picked within size + 1 screen pixels
/// in x and y. A styled point is drawn and picked as G'MIC-Qt draws and picks its keypoints
/// (GreycLab/gmic-qt, PreviewWidget::paintKeypoints and keypointUnderMouse):
/// - a disk of the radius (or of diameter size, without a radius) in the point's colour, with a
///   black halo over it: transparent inside radius - 1, then fading linearly from opaque at
///   radius - 1 to transparent at radius + 7 (on the DrawSuite, an approximation: see
///   OverlayDraw::drawHalo()); its trajectory in its darkened colour; all at the point's opacity,
///   without shadow and without highlight. The hovered point is drawn as the others, the dragged
///   one is opaque unless keepOpacityWhileDragged. A point of opacity 0 draws nothing (nor its
///   label), but is picked as a visible one;
/// - with a drawInside rectangle (G'MIC-Qt's image), drawn and picked at its position clamped into
///   it, its position being the param's value, or the pen's during its drag: G'MIC-Qt draws and
///   picks a keypoint outside the image at the nearest point of the image
///   (keypointToVisiblePointInWidget), also while it is dragged. Its value is not clamped (the
///   drag sets the pen's position; setPointValue() may clamp it). A point outside drawInside is
///   drawn as G'MIC-Qt's keypoints whose centre is outside the image: instead of the halo, a disk
///   darker by 1/1.5 (QColor::darker(150)), and a black dotted 2-pixel edge at the point's opacity;
/// - neither drawn nor picked if its position is not finite (G'MIC-Qt skips its NaN keypoints);
/// - dragged with its centre under the pen, without keeping the offset of the pick (G'MIC-Qt's
///   mouseMoveEvent sets the keypoint to the pen's position);
/// - a click without a motion (or a pressure-only motion) moves its centre to the click, as
///   G'MIC-Qt's mouseReleaseEvent does: one setPointValue() call, a first change and the drag
///   end, unless the rounded click is the param's value;
/// - its label the radius above its centre;
/// - picked if its distance to the pen, in screen pixels and rounded, is at most radius + 2.
/// The radius is in screen pixels (kOfxInteractPropPixelScale: "The size of a real screen pixel
/// under the interact's canonical projection", the pixelScale given to pointStyle()). Like the
/// pick tolerance and label offset of the unstyled points, and the halo and pick margins, it is a
/// canonical size, not multiplied by the screen pixel ratio (the hiDPI param, and Natron's
/// kOfxInteractPropScreenPixelRatio), which only scales the OpenGL point sizes and line widths,
/// in framebuffer pixels. Natron's pixel scale is per logical pixel, so on Natron the radius is
/// in logical pixels, as G'MIC-Qt's radii and the unstyled point sizes; on a host whose pixel
/// scale is per physical pixel, it is in physical pixels.
struct PointsInteractStyle
{
    bool styled = false; ///< draw and pick the point as a styled one; if false, the other fields are not used
    double opacity = 1.; ///< clamped to [0, 1] (NaN is 0)
    bool keepOpacityWhileDragged = false; ///< the dragged point keeps its opacity, else it is opaque
    double radius = 0.; ///< in screen pixels, at most kPointsInteractMaxRadius; none if not finite or <= 0
    OfxRectD drawInside = { 0., 0., 0., 0. }; ///< canonical; none if empty (not x1 < x2 and y1 < y2)

    bool hasRadius() const { return std::isfinite(radius) && radius > 0.; }

    bool hasDrawInside() const { return (drawInside.x1 < drawInside.x2) && (drawInside.y1 < drawInside.y2); }
};

// PointsInteract::draw() depends on OFXS_OVERLAYDRAW_DS (through OverlayDraw): the interacts
// live in the same inline namespace as OverlayDraw (see "Enabling the DrawSuite backend" in
// ofxsOverlayDraw.h), so translation units with different values don't share their definitions.
#if OFXS_OVERLAYDRAW_DS
inline namespace OverlayDrawWithDrawSuite {
#else
inline namespace OverlayDrawOpenGLOnly {
#endif

/// Point handles configured at run time: each point is a Double2D param, drawn as a GL point
/// with a one-pixel shadow on OpenGL (no shadow with the DrawSuite), and dragged with the pen.
/*
   A point is shown, and can be picked, if its param is not secret, is enabled, the host draws no
   native handle for it (kOfxParamPropUseHostOverlayHandle: at describe time, set it only if the
   descriptor's getHostHasNativeOverlayHandle() is true, or no handle is drawn at all on hosts
   without native handles), and isPointShown() is true. The
   first point in the list is drawn on top, and picked first. pointStyle() may draw and pick a
   shown point as a styled one (see PointsInteractStyle).
   A drag keeps the offset between the point and the pen at penDown (a styled point's centre
   follows the pen itself), and sets the point's value,
   rounded to the pixel, with setPointValue(): at each pen motion if it updates while dragging,
   and at pen up. A click or a pressure-only motion (the pen doesn't move: a styled point moves
   to the click, see PointsInteractStyle), or a motion that
   leaves the rounded value equal to the last one set (or, before any, to the param's value at
   penDown), sets nothing (no keyframe, no undo step). The drag state is reset before setPointValue() is called
   at the end of a drag, so a host error can't leave the point following the pen. loseFocus, or the
   point hidden or disabled during the drag, abandons the drag: the point stays where it was
   last set, and the drag end is delivered if the drag changed its value (see setPointValue).

   Subclass it to give the points at run time, and register its V2 descriptor:

   class MyPointsInteract : public OFX::PointsInteract
   {
   public:
       MyPointsInteract(OfxInteractHandle handle, OFX::ImageEffect* effect)
           : OFX::PointsInteract(handle, effect, myPoints(effect)) {}
   private:
       static std::vector<OFX::PointsInteractPoint> myPoints(OFX::ImageEffect* effect);
       // optional: a run-time condition, and the plug-in's bookkeeping (see below)
       bool isPointShown(int i, double time) const OVERRIDE;
       double pointTime(int i, double time) const OVERRIDE;
       PointsInteractStyle pointStyle(int i, double time, const OfxPointD& pixelScale) const OVERRIDE;
       void setPointValue(int i, double time, const OfxPointD& p, bool firstChange, bool dragEnd) OVERRIDE;
   };
   ...
   OFX::ofxsSetOverlayInteractDescriptorV2(desc, new OFX::PointsOverlayDescriptorV2<MyPointsInteract>);
 */
class PointsInteract
    : public OFX::OverlayInteract
{
public:
    PointsInteract(OfxInteractHandle handle,
                   OFX::ImageEffect* effect,
                   const std::vector<PointsInteractPoint>& points)
        : OFX::OverlayInteract(handle)
        , _points()
        , _hiDPI(NULL)
        , _hovered(-1)
        , _dragged(-1)
        , _dragMoved(false)
        , _dragFollowsPen(false)
        , _dragUpdates(false)
        , _dragChanged(false)
        , _drawMode( OFX::ofxsOverlayDrawModeForNewInteract() )
    {
        _points.reserve( points.size() );
        for (std::vector<PointsInteractPoint>::const_iterator it = points.begin(); it != points.end(); ++it) {
            Handle h(*it);
            h.param = effect->fetchDouble2DParam(it->name);
            assert(h.param);
            addParamToSlaveTo(h.param);
            if ( !it->interactiveName.empty() ) {
                h.interactive = effect->fetchBooleanParam(it->interactiveName);
                assert(h.interactive);
            }
#ifdef OFXS_SUPPORT_HAS_PARAM_USE_HOST_OVERLAY_HANDLE
            // the host draws the handle if the plug-in asked for it at describe time: OFX 1.5.1
            // defines kOfxParamPropUseHostOverlayHandle on instances (read only), and
            // kOfxParamPropHasHostOverlayHandle on descriptors only
            h.hostHandle = h.param->getUseHostNativeOverlayHandle();
#else
            // older openfx Support has no instance getter for kOfxParamPropUseHostOverlayHandle;
            // this reads kOfxParamPropHasHostOverlayHandle, which Natron also sets on instances
            h.hostHandle = h.param->getHostHasNativeOverlayHandle();
#endif
            _points.push_back(h);
        }
        if ( effect->paramExists(kParamHiDPI) ) {
            _hiDPI = effect->fetchBooleanParam(kParamHiDPI);
            assert(_hiDPI);
            addParamToSlaveTo(_hiDPI);
        }
        _dragPosition.x = _dragPosition.y = 0;
        _dragStart.x = _dragStart.y = 0;
        _dragPen0.x = _dragPen0.y = 0;
        _dragLastValue.x = _dragLastValue.y = 0;
    }

protected:
    int pointCount() const { return (int)_points.size(); }

    OFX::Double2DParam* pointParam(int i) const
    {
        assert( (0 <= i) && ( i < pointCount() ) );

        return _points[i].param;
    }

    /// A run-time condition for showing point i, tested after its param's (see above).
    virtual bool isPointShown(int /*i*/,
                              double /*time*/) const
    {
        return true;
    }

    /// The time at which point i's param is read when the viewer is at time, e.g. the frame a
    /// sequence generator's filter reads its points at. The param's value is read there for the
    /// drawing, the pick, the start of a drag and the check that a drag changed the value, and
    /// setPointValue() gets it, so that a point is written at the time it is read.
    /// isPointShown() and pointStyle() get the viewer's time, and the trajectory is the param's
    /// whole curve, on which the point stays. The default is time.
    virtual double pointTime(int /*i*/,
                             double time) const
    {
        return time;
    }

    /// The style of shown point i at time (see PointsInteractStyle), read at each draw before
    /// any drawing, and at each pick; pixelScale is the action's kOfxInteractPropPixelScale (the
    /// canonical size of a screen pixel), e.g. for radii relative to the image. It may read params
    /// (which may throw). The default, PointsInteractStyle(), draws the point as before.
    virtual PointsInteractStyle pointStyle(int /*i*/,
                                           double /*time*/,
                                           const OfxPointD& /*pixelScale*/) const
    {
        return PointsInteractStyle();
    }

    /// Set point i to p (already rounded to the pixel) during a drag, at time, which is
    /// pointTime() of the viewer's time (the time the value was read at). It is called:
    /// - at each pen motion of a point that updates while dragging, with dragEnd false, if the
    ///   point moved and p differs from the last value set in this drag (at first, the param's
    ///   value at penDown);
    /// - once at pen up, with dragEnd true and p the pen-up position (update while dragging)
    ///   or the position of the last pen motion (otherwise), if the point moved and p differs
    ///   from that value, or if an earlier call of this drag returned normally (the drag end is
    ///   then delivered, p maybe the last value set). A click or a pressure-only motion (the pen
    ///   doesn't move), or a drag that leaves the rounded value equal to the param's value,
    ///   calls nothing. A styled point's drag ends at the pen-up position, and its click is a
    ///   drag to it: one call, with firstChange and dragEnd true, if it isn't the param's value;
    /// - once when the drag is abandoned (loseFocus, or the point hidden or disabled during
    ///   the drag), with dragEnd true and p the last value set, only if an earlier call of this
    ///   drag returned normally (so only for points that update while dragging): the point
    ///   doesn't move, but the drag end is delivered. Otherwise the param was not changed and
    ///   nothing is called.
    /// firstChange is true until a call of this drag returns normally (if one throws, the next
    /// one is a first change again); it is always false for an abandoned drag.
    /// The drag state is already reset when dragEnd is true.
    ///
    /// Undo: Natron already makes one undo step of a whole drag, so the default needs no edit
    /// block. To put the plug-in's bookkeeping (other params it sets when firstChange or
    /// dragEnd) in the same undo step, an override opens an edit block for every change,
    /// opened and closed here, and sets the bookkeeping params in it.
    /// Never open an edit block over the whole drag, which spans several actions: the spec would
    /// allow a block from penDown to penUp, but Natron closes a plug-in's open blocks when its
    /// outermost action returns. The block's end must
    /// not throw (destructors are noexcept):
    /// - openfx from 45578b69 on, whose EditBlock destructor doesn't throw:
    ///   OFX::ParamSet::EditBlock block(*effect, "Move point", true,
    ///       OFX::ParamSet::EditBlock::eBeginNow, OFX::ParamSet::EditBlock::eHostErrorsIgnore);
    /// - older openfx, whose EditBlock destructor throws if the host fails paramEditEnd: a
    ///   wrapper that catches the errors of beginEditBlock and endEditBlock, such as
    ///   NoThrowEditBlock in tests/cmake/functional/position.cpp.
    /// The default implementation only sets the value, without an edit block.
    virtual void setPointValue(int i,
                               double /*time*/,
                               const OfxPointD& p,
                               bool /*firstChange*/,
                               bool /*dragEnd*/)
    {
        pointParam(i)->setValue(p.x, p.y);
    }

private:
    // overridden functions from OFX::Interact to do things
    // catches the exceptions of drawPoints(): the Support dispatcher would turn them into an
    // error status, kOfxStatFailed for most, which tells the host to ignore this interact from
    // then on (drawPoints() reads everything from the host before its first GL call)
    virtual bool draw(const OFX::DrawArgs &args) OVERRIDE FINAL;
    bool drawPoints(const OFX::DrawArgs &args);
    // draws a styled point at pos, in the drawing pass (see PointsInteractStyle), dotted if its
    // position is outside drawInside; lineWidth is drawPoints()'s, restored after a dotted edge;
    // makes no host call
    void drawStyledPoint(OverlayDraw& d,
                         const PointsInteractStyle& s,
                         const PointsInteractPoint& p,
                         const OfxRGBColourD& colour,
                         const OfxPointD& pos,
                         bool dotted,
                         const PointTrajectory& trajectory,
                         bool dragged,
                         const OfxPointD& pixelScale,
                         double screenPixelRatio,
                         GLfloat lineWidth,
                         TextRenderer::Font font) const;

    // the radius of a styled point p in screen pixels: its style's, else half its size
    static double styledRadius(const PointsInteractStyle& s,
                               const PointsInteractPoint& p)
    {
        return s.hasRadius() ? (std::min)(s.radius, kPointsInteractMaxRadius) : p.size / 2.;
    }

    // where a styled point at position is drawn and picked, in centre: position clamped into
    // s.drawInside, if it has one; false if position is not finite (neither drawn nor picked,
    // centre is position)
    static bool styledCentre(const PointsInteractStyle& s,
                             const OfxPointD& position,
                             OfxPointD* centre)
    {
        *centre = position;
        if ( !( std::isfinite(position.x) && std::isfinite(position.y) ) ) {
            return false;
        }
        if ( s.hasDrawInside() ) {
            centre->x = (std::max)( s.drawInside.x1, (std::min)(position.x, s.drawInside.x2) );
            centre->y = (std::max)( s.drawInside.y1, (std::min)(position.y, s.drawInside.y2) );
        }

        return true;
    }

    // the opacity a styled point is drawn with: opaque while dragged, unless it keeps its opacity
    static double styledOpacity(const PointsInteractStyle& s,
                                bool dragged)
    {
        if (dragged && !s.keepOpacityWhileDragged) {
            return 1.;
        }

        return (s.opacity > 0.) ? (std::min)(s.opacity, 1.) : 0.;
    }

    virtual bool penMotion(const OFX::PenArgs &args) OVERRIDE FINAL;
    virtual bool penDown(const OFX::PenArgs &args) OVERRIDE FINAL;
    virtual bool penUp(const OFX::PenArgs &args) OVERRIDE FINAL;
    virtual void loseFocus(const FocusArgs &args) OVERRIDE FINAL;

    struct Handle
    {
        explicit Handle(const PointsInteractPoint& p) : config(p), param(NULL), interactive(NULL), hostHandle(false) {}

        PointsInteractPoint config;
        OFX::Double2DParam* param;
        OFX::BooleanParam* interactive;
        bool hostHandle; // the host draws its own handle
    };

    bool isShown(int i,
                 double time) const
    {
        const Handle& h = _points[i];

        return !h.hostHandle && !h.param->getIsSecret() && h.param->getIsEnable() && isPointShown(i, time);
    }

    OfxPointD position(int i,
                       double time) const
    {
        OfxPointD pos;

        if (i == _dragged) {
            pos = _dragPosition;
        } else {
            _points[i].param->getValueAtTime(pointTime(i, time), pos.x, pos.y);
        }

        return pos;
    }

    // leave the drag state, then deliver the drag end if the drag changed the value (see
    // setPointValue): the point stays at the last value set
    void abandonDrag(double time)
    {
        const int i = _dragged;
        const bool changed = _dragChanged;

        _dragged = -1;
        _dragChanged = false;
        requestRedraw();
        if ( (i >= 0) && changed ) {
            setPointValue(i, pointTime(i, time), _dragLastValue, false, true);
        }
    }

    // the first shown point within size + 1 screen pixels of the pen in x and y (a styled point:
    // see PointsInteractStyle), -1 if none
    int pick(const OFX::PenArgs &args) const;

    // p rounded to the pixel (see Coords::fround); pscale is the pen's args.pixelScale
    static OfxPointD fround(const OfxPointD& p,
                            const OfxPointD& pscale)
    {
        OfxPointD r;

        r.x = Coords::fround(p.x, pscale.x);
        r.y = Coords::fround(p.y, pscale.y);

        return r;
    }

    // the dragged point's position for the pen at pen: its value at penDown plus the pen's
    // motion since penDown (exactly that value while the pen is at its penDown position); a
    // styled point's is the pen's position
    OfxPointD dragPositionAt(const OfxPointD& pen) const
    {
        if (_dragFollowsPen) {
            return pen;
        }
        OfxPointD pos;

        pos.x = _dragStart.x + (pen.x - _dragPen0.x);
        pos.y = _dragStart.y + (pen.y - _dragPen0.y);

        return pos;
    }

    std::vector<Handle> _points;
    OFX::BooleanParam* _hiDPI;
    int _hovered; // the point under the pen, -1 if none
    int _dragged; // the point being dragged, -1 if none
    // where it is drawn: the param's value at penDown, then dragPositionAt() of the last motion
    OfxPointD _dragPosition;
    OfxPointD _dragStart; // the param's value at penDown
    OfxPointD _dragPen0; // the pen position at penDown
    bool _dragMoved; // the pen left _dragPen0 during this drag
    bool _dragFollowsPen; // a styled point: its centre is the pen's position (dragPositionAt())
    bool _dragUpdates; // it is set at each pen motion
    bool _dragChanged; // its value was set during this drag
    // the param's value at penDown, then the last value set during this drag, so that a motion
    // that leaves the rounded value unchanged sets nothing
    OfxPointD _dragLastValue;
    OFX::InteractCursor _cursor;
    OFX::OverlayDrawModeEnum _drawMode; // set by the descriptor that created the interact, see ofxsOverlayDraw.h
};

inline bool
PointsInteract::draw(const OFX::DrawArgs &args)
{
    try {
        return drawPoints(args);
    } catch (...) {
        return false;
    }
}

inline bool
PointsInteract::drawPoints(const OFX::DrawArgs &args)
{
    std::vector<int> shown;
    for (int i = 0; i < pointCount(); ++i) {
        if ( isShown(i, args.time) ) {
            shown.push_back(i);
        }
    }
    if ( shown.empty() ) {
        return false;
    }

    // all drawing goes through d: OpenGL, or the DrawSuite for V2 overlays
    OverlayDraw d(args, _drawMode);
    if ( !d.canDraw() ) {
        return false; // nothing may be drawn in this action (see OverlayDraw::canDraw())
    }

    bool hiDPI = _hiDPI ? _hiDPI->getValue() : false;
    double screenPixelRatio = hiDPI ? 2 : 1;
#ifdef OFX_EXTENSIONS_NATRON
    screenPixelRatio *= OverlayDraw::hostScreenPixelRatio(args); // 1 if the host does not set it
    hiDPI |= args.screenPixelRatio > 1;
#endif
    screenPixelRatio = d.overlayScreenPixelRatio(screenPixelRatio); // DrawSuite: 1 if <= 0
    TextRenderer::Font font = hiDPI ? TextRenderer::FONT_TIMES_ROMAN_24 : TextRenderer::FONT_HELVETICA_12;

    // the colour and position of each shown point
    std::vector<OfxRGBColourD> colours( shown.size() );
    std::vector<OfxPointD> positions( shown.size() );
    std::vector<PointTrajectory> trajectories( shown.size() );
    std::vector<PointsInteractStyle> styles( shown.size() );
    std::vector<char> dotted( shown.size(), 0 ); // a styled point outside its drawInside
    std::vector<char> drawn( shown.size(), 1 ); // not a styled point at a non-finite position
    // every host call before the first GL call, so that an exception (caught by draw()) can't
    // leave a glBegin open or the projection shifted for the shadow
    for (size_t k = 0; k < shown.size(); ++k) {
        const PointsInteractPoint& p = _points[shown[k]].config;
        colours[k] = p.colour;
        if (p.hostColour) {
            getSuggestedColour(colours[k]);
        }
        positions[k] = position(shown[k], args.time);
        getPointTrajectory(_points[shown[k]].param, &trajectories[k]);
        styles[k] = pointStyle(shown[k], args.time, args.pixelScale);
        if (styles[k].styled) {
            OfxPointD c;
            drawn[k] = styledCentre(styles[k], positions[k], &c);
            dotted[k] = drawn[k] && ( (c.x != positions[k].x) || (c.y != positions[k].y) );
            positions[k] = c;
        }
    }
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

    //glPushAttrib(GL_ALL_ATTRIB_BITS); // caller is responsible for protecting attribs
    d.glEnable(GL_LINE_SMOOTH);
    d.glEnable(GL_BLEND);
    d.glHint(GL_LINE_SMOOTH_HINT, GL_DONT_CARE);
    const GLfloat lineWidth = static_cast<GLfloat>(1.5 * screenPixelRatio); // of the lines (drawStyledPoint() restores it)
    d.glLineWidth(lineWidth);
    d.glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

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

        // the last point first, so that the first one is on top
        for (size_t k = shown.size(); k-- > 0;) {
            const int i = shown[k];
            const PointsInteractPoint& p = _points[i].config;
            const OfxRGBColourD& color = colours[k];
            const OfxPointD& pos = positions[k];
            if (styles[k].styled) {
                // no shadow: only in the drawing pass
                if ( (l == 1) && drawn[k] ) {
                    drawStyledPoint(d, styles[k], p, color, pos, dotted[k] != 0, trajectories[k], i == _dragged, args.pixelScale, screenPixelRatio, lineWidth, font);
                }
                continue;
            }
            const bool active = (i == _dragged) || (_dragged < 0 && i == _hovered);

            d.glPointSize(static_cast<GLfloat>( (float)p.size * screenPixelRatio));
            d.glEnable(GL_POINT_SMOOTH);
            const double darken = 0.5;
            d.glColor3f(static_cast<GLfloat>(color.r * l * darken), static_cast<GLfloat>(color.g * l * darken), static_cast<GLfloat>(color.b * l * darken));
            drawPointTrajectory(d, trajectories[k]);

            d.glDisable(GL_POINT_SMOOTH);
            if (active) {
                d.glColor3f(0.f * l, 1.f * l, 0.f * l);
            } else {
                d.glColor3f( (float)color.r * l, (float)color.g * l, (float)color.b * l );
            }
            d.glBegin(GL_POINTS);
            d.glVertex2d(pos.x, pos.y);
            d.glEnd();
            if ( !p.label.empty() ) {
                // the label is p.size screen pixels above the point, in canonical units
                // (kOfxInteractPropPixelScale: "The size of a real screen pixel under the interact's
                // canonical projection"; the screen pixel ratio is for framebuffer sizes such as
                // glPointSize, so it is not applied here, as for the handles)
                d.bitmapString( pos.x, pos.y + p.size * args.pixelScale.y, p.label.c_str(), font );
            }
        }
    }

    //glPopAttrib();

    return true;
} // drawPoints

inline void
PointsInteract::drawStyledPoint(OverlayDraw& d,
                                const PointsInteractStyle& s,
                                const PointsInteractPoint& p,
                                const OfxRGBColourD& colour,
                                const OfxPointD& pos,
                                bool dotted,
                                const PointTrajectory& trajectory,
                                bool dragged,
                                const OfxPointD& pixelScale,
                                double screenPixelRatio,
                                GLfloat lineWidth,
                                TextRenderer::Font font) const
{
    const GLfloat alpha = static_cast<GLfloat>( styledOpacity(s, dragged) );

    if ( !(alpha > 0.f) ) {
        return; // invisible (but picked)
    }
    const double r = styledRadius(s, p);
    const GLfloat red = static_cast<GLfloat>(colour.r);
    const GLfloat green = static_cast<GLfloat>(colour.g);
    const GLfloat blue = static_cast<GLfloat>(colour.b);

    // the trajectory, as the default points draw it, at the opacity
    d.glPointSize(static_cast<GLfloat>(p.size * screenPixelRatio));
    d.glEnable(GL_POINT_SMOOTH);
    d.glColor4f(red * 0.5f, green * 0.5f, blue * 0.5f, alpha);
    drawPointTrajectory(d, trajectory);
    d.glDisable(GL_POINT_SMOOTH);

    if (dotted) {
        // a darker disk, and its edge dotted (paintKeypoints, a centre outside the image)
        const GLfloat darker = 1.f / 1.5f;
        d.glColor4f(red * darker, green * darker, blue * darker, alpha);
        d.drawEllipse(pos.x, pos.y, r * pixelScale.x, r * pixelScale.y, true);
        d.glColor4f(0.f, 0.f, 0.f, alpha);
        d.glLineWidth( static_cast<GLfloat>(2. * screenPixelRatio) );
        d.glEnable(GL_LINE_STIPPLE);
        // Qt::DotLine at width 2: 2 pixels on, 4 off (the DrawSuite's kOfxDrawLineStipplePatternDot)
        d.glLineStipple(2, 0x4924);
        d.drawEllipse(pos.x, pos.y, r * pixelScale.x, r * pixelScale.y, false);
        d.glDisable(GL_LINE_STIPPLE);
        d.glLineWidth(lineWidth);
    } else {
        // the disk, then the halo over it (paintKeypoints)
        d.glColor4f(red, green, blue, alpha);
        d.drawEllipse(pos.x, pos.y, r * pixelScale.x, r * pixelScale.y, true);
        d.drawHalo( pos.x, pos.y, (std::max)(0., r - 1.), (std::max)(0., r - 1.) + 8., alpha );
    }
    if ( !p.label.empty() ) {
        d.glColor4f(red, green, blue, alpha);
        d.bitmapString( pos.x, pos.y + r * pixelScale.y, p.label.c_str(), font );
    }
}

inline int
PointsInteract::pick(const OFX::PenArgs &args) const
{
    const OfxPointD& pscale = args.pixelScale;
    // pen position is in canonical coords
    const OfxPointD &penPos = args.penPosition;

    for (int i = 0; i < pointCount(); ++i) {
        if ( !isShown(i, args.time) ) {
            continue;
        }
        OfxPointD pos = position(i, args.time);
        const PointsInteractStyle s = pointStyle(i, args.time, pscale);
        if (s.styled) {
            if ( !styledCentre(s, pos, &pos) ) {
                continue;
            }
            // within radius + 2 screen pixels, the distance rounded (G'MIC-Qt's keypointUnderMouse)
            const double distance = std::hypot( (penPos.x - pos.x) / pscale.x, (penPos.y - pos.y) / pscale.y );
            if (std::round(distance) <= styledRadius(s, _points[i].config) + 2.) {
                return i;
            }
            continue;
        }
        const double tolerance = _points[i].config.size + 1.;
        if ( ( std::fabs(penPos.x - pos.x) <= tolerance * pscale.x) &&
             ( std::fabs(penPos.y - pos.y) <= tolerance * pscale.y) ) {
            return i;
        }
    }

    return -1;
}

// overridden functions from OFX::Interact to do things
inline bool
PointsInteract::penMotion(const OFX::PenArgs &args)
{
    if ( (_dragged >= 0) && !isShown(_dragged, args.time) ) {
        // hidden or disabled while dragged: abandon the drag
        abandonDrag(args.time);
    }
    if (_dragged >= 0) {
        // the motion is detected on the pen itself (a pressure-only motion doesn't move it)
        if ( (args.penPosition.x != _dragPen0.x) || (args.penPosition.y != _dragPen0.y) ) {
            _dragMoved = true;
        }
        _dragPosition = dragPositionAt(args.penPosition);
        if (_dragUpdates && _dragMoved) {
            const OfxPointD value = fround(_dragPosition, args.pixelScale);
            // not if the param already has it (a motion that leaves the rounded value unchanged)
            if ( (value.x != _dragLastValue.x) || (value.y != _dragLastValue.y) ) {
                setPointValue(_dragged, pointTime(_dragged, args.time), value, !_dragChanged, false);
                _dragChanged = true;
                _dragLastValue = value;
            }
        }
        requestRedraw();
        _cursor.set(this, kOfxsCursorMove);

        return true;
    }

    // are we on a point: become 'poised'
    const int hovered = pick(args);
    if (hovered != _hovered) {
        _hovered = hovered;
        requestRedraw();
    }

    // report the cursor; the host reads it whether or not the event is
    // trapped, so the return value is unchanged
    if (_hovered < 0) {
        _cursor.release(this);
    } else {
        _cursor.set(this, kOfxsCursorMove);
    }

    return false;
} // >::penMotion

inline bool
PointsInteract::penDown(const OFX::PenArgs &args)
{
    penMotion(args);
    if ( (_dragged >= 0) || (_hovered < 0) ) {
        return false;
    }
    const Handle& h = _points[_hovered];
    bool updates = h.config.updateWhileDragging;
    if (h.interactive) {
        h.interactive->getValueAtTime(args.time, updates);
    }
    OfxPointD value;
    h.param->getValueAtTime(pointTime(_hovered, args.time), value.x, value.y);
    _dragged = _hovered;
    _dragFollowsPen = pointStyle(_hovered, args.time, args.pixelScale).styled;
    _dragPosition = value;
    _dragStart = value;
    _dragPen0 = args.penPosition;
    _dragMoved = false;
    _dragUpdates = updates;
    _dragChanged = false;
    _dragLastValue = value;

    return true;
}

inline bool
PointsInteract::penUp(const OFX::PenArgs &args)
{
    if (_dragged < 0) {
        return false;
    }
    const int i = _dragged;
    const bool firstChange = !_dragChanged;
    const OfxPointD lastValue = _dragLastValue;
    // with update while dragging, as the last pen motion would: the pen-up position;
    // otherwise the position of the last pen motion, where the point is drawn. A styled point
    // goes to the pen-up position, even after a click (G'MIC-Qt's mouseReleaseEvent)
    const OfxPointD drag = (_dragUpdates || _dragFollowsPen) ? dragPositionAt(args.penPosition) : _dragPosition;
    const bool moved = _dragFollowsPen || _dragMoved ||
                       ( _dragUpdates && ( (args.penPosition.x != _dragPen0.x) || (args.penPosition.y != _dragPen0.y) ) );
    const OfxPointD pos = fround(drag, args.pixelScale);
    // a click without a motion (but on a styled point), or a drag that leaves the rounded value
    // that of the param, sets nothing; once the drag has set a value, its end is delivered
    const bool set = !firstChange || ( moved && ( (pos.x != lastValue.x) || (pos.y != lastValue.y) ) );
    // leave the drag state first, so that a host error doesn't leave the overlay
    // dragging; penMotion below then only refreshes the hover state
    _dragged = -1;
    _dragChanged = false;
    requestRedraw(); // before the host calls, which may throw
    if ( !isShown(i, args.time) ) {
        // hidden or disabled while dragged: an abandoned drag (see setPointValue)
        if (!firstChange) {
            setPointValue(i, pointTime(i, args.time), lastValue, false, true);
        }

        return false;
    }
    if (set) {
        setPointValue(i, pointTime(i, args.time), pos, firstChange, true);
    }
    penMotion(args);

    return true;
}

/** @brief Called when the interact is loses input focus */
inline void
PointsInteract::loseFocus(const OFX::FocusArgs &args)
{
    if (_hovered >= 0) {
        _hovered = -1;
        requestRedraw();
    }
    // the host restores its own cursor
    _cursor.release(this);
    if (_dragged >= 0) {
        abandonDrag(args.time); // interact actions may set param values
    }
}

/// V2 descriptor of a PointsInteract subclass INSTANCE: draws with the DrawSuite when the host
/// provides it, else with OpenGL. Register it with
/// ofxsSetOverlayInteractDescriptorV2(desc, new PointsOverlayDescriptorV2<INSTANCE>)
template <class INSTANCE>
class PointsOverlayDescriptorV2
    : public OFX::DefaultEffectOverlayDescriptorV2<PointsOverlayDescriptorV2<INSTANCE>, INSTANCE>
{
};

/// template for a generic position interact: a PointsInteract with one point.
/*
   The ParamName class must define two static functions (using const char* directly
   as template parameter is not reliable):
   - name() returns the OFX name of the position parameter;
   - interactiveName() returns the name of a boolean "Interactive Update" parameter,
     or NULL if there is none.
   namespace {
   struct MyPositionInteractParam {
     static const char *name() { return kMyName; }
     static const char *interactiveName() { return kParamInteractive; } // or NULL
   };
   }

   // the describe() function should include the declaration of the interact.
   // Prefer V2, which draws with the DrawSuite when the host has one and always keeps an
   // OpenGL (V1) entry:
   OFX::ofxsSetOverlayInteractDescriptorV2(desc, new PositionOverlayDescriptorV2<MyPositionInteractParam>);
   // or, OpenGL only:
   desc.setOverlayInteractDescriptor(new PositionOverlayDescriptor<MyPositionInteractParam>);

   // The position param should be defined in describeInContext() as follows:
   Double2DParamDescriptor* position = desc.defineDouble2DParam(kMyName);
   position->setLabel(kMyLabel, kMyLabel, kMyLabel);
   position->setHint(kMyHint);
   position->setDoubleType(eDoubleTypeXYAbsolute);
   // normalised default (ofxsNormalisedDefaults.h; the effect's constructor then calls
   // OFX::ofxsDenormaliseUntouchedDefault(*this, *position, true) for hosts that ignore it)
   OFX::ofxsSetDefaultCoordinateSystemNormalised(*position);
   position->setDefault(0.5, 0.5);
   if (page) {
       page->addChild(*position);
   }
 */
template<typename ParamName>
class PositionInteract
    : public PointsInteract
{
public:
    PositionInteract(OfxInteractHandle handle,
                     OFX::ImageEffect* effect)
        : PointsInteract( handle, effect, points() )
    {
    }

private:
    // the point: labelled with its param name, in the host's colour
    static std::vector<PointsInteractPoint> points()
    {
        PointsInteractPoint p( ParamName::name() );

        p.label = ParamName::name();
        p.hostColour = true;
        if ( ParamName::interactiveName() ) {
            p.interactiveName = ParamName::interactiveName();
        }

        return std::vector<PointsInteractPoint>(1, p);
    }
};

template <typename ParamName>
class PositionOverlayDescriptor
    : public OFX::DefaultEffectOverlayDescriptor<PositionOverlayDescriptor<ParamName>, PositionInteract<ParamName> >
{
};

/// Draws with the DrawSuite when the host provides it; register with
/// ofxsSetOverlayInteractDescriptorV2(desc, new PositionOverlayDescriptorV2<ParamName>)
template <typename ParamName>
class PositionOverlayDescriptorV2
    : public OFX::DefaultEffectOverlayDescriptorV2<PositionOverlayDescriptorV2<ParamName>, PositionInteract<ParamName> >
{
};
} // inline namespace
} // namespace OFX

#endif /* defined(openfx_supportext_ofxsPositionInteract_h) */
