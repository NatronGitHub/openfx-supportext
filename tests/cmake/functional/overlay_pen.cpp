// functional_overlay_pen: the pen logic of SupportExt's overlays, run through the real Support
// interact entry points on a fake host (common/MockHost.h) that records every param write (#274).
//
// What it checks: for PositionInteract (a PointsInteract with one point), TransformInteract,
// RectangleInteract, RampInteract and TrackerRegionInteract, which param writes a pen sequence
// (penDown, penMotion, penUp) makes, with Interactive Update on and off:
// - click: penDown then penUp at the same position writes nothing;
// - pressure_only: pen motions that only change the pressure write nothing;
// - subpixel_on_grid: a sub-pixel motion of a param already on the rounding grid (an integer at
//   a pixel scale of 1, Coords::fround) writes nothing;
// - subpixel_off_grid: the same motion of a param off the grid writes it, rounded;
// - drag: a real drag writes the dragged param once (at penUp without Interactive Update, at the
//   motions with it), moved by the pen's motion: the grab offset (the pen is pressed a pixel or
//   two off the handle) is kept;
// - tablet_repress: a second penDown during the drag (tablets send one) continues it and writes
//   nothing itself;
// - and, for TransformInteract, the rotation bar on a pen that doesn't move (#270) writes
//   nothing, and a real turn writes the change of the pen's angle; pressure-only motions of
//   the translate and center handles on params off the rounding grid write nothing (#295).
//   Only those two drags are rounded (roundedDragParams): scale, rotation and skew write their
//   unrounded drag values, which an unmoved pen leaves equal to the params, so they can't write.
//   A write that the host refuses during a drag (setValue throws) doesn't make the next motion
//   count the refused one again (#310). The circle drag sets Scale from the drag's start, so
//   that a pass through the center, where Scale is 0, recovers when the pen moves out (#311).
//   On a rotated, scaled and skewed transform, the Scale handles are picked where they are
//   drawn, and drag along their own axes (#319). A Control drag of the center, which moves Center by the pen's
//   motion divided by Scale and compensates Translate, keeps Center and Translate finite with a Scale X near DBL_MAX,
//   which Scale's unbounded range allows (#435).
// - host key modifiers: when the host passes the keyboard modifiers in the inArgs (kOfxInteractPropKeyModifiers) and
//   sends no modifier keyDown, the overlays still see Shift and Control, one at a time: TransformInteract's Control
//   drag of the center (host_ctrl, with the same checks as a Control keyDown) and its Shift-constrained translate,
//   RectangleInteract's Shift and Control corner drags, and TrackerRegionInteract's Control offset drag. They fail if
//   an overlay stops taking the modifiers from the Support library (counting the modifier keyDown/keyUp itself), or
//   reads the wrong bit.
// - a drag of TransformInteract, RampInteract, RectangleInteract and GeneratorInteract ends at the first motion or press
//   while the overlay is hidden or disabled, and doesn't go on once it is shown again (testHiddenDrag).
// - Show Interact of TransformInteract (transformInteractOpen): a change of it redraws the overlay and renders nothing.
// - ofxsTransformDescribePage(), described on the fake host: in Natron, a page, whose enabled state shows the overlay
//   (shown if the host lacks the property), whatever Show Interact is, and whose closing stops a drag; in the other
//   hosts, a group folded at first, whose folds set Show Interact, which the user can set too, and which corrects a fold
//   that the host didn't tell of; on a host without kOfxParamPropGroupOpen, shown at first. With its two halves, a
//   plug-in's own param comes before the transform's, and the rest is the same. A subclass that overrides isShown() and
//   abandonDrag() hides the overlay, and ends its own drag state, in every action.
//   ofxsTransformDescribeParams() alone defines no page and no group, and its overlay follows Show Interact only.
// - setDefaultColour() of TransformInteract and RectangleInteract: the handles have the plug-in's colour, light grey
//   without one, and the host's suggested colour wins over both (testDefaultColour).
// - key-action modifiers (OFX 1.4 hosts, no kOfxInteractPropKeyModifiers): Shift and Control from the key actions
//   alone, during a drag too, their redraws, and their reset by loseFocus (testKeyActionModifiers).
// The tracker doesn't round (its params are written unrounded), so it has no sub-pixel cases.
// A Ramp Type value that is not an option disables the overlay, as None (#327; also built with -fsanitize=enum).
// RampInteractHelper also works with a plug-in's own params (RampInteractParams: other names, another None option,
// no Show Interact or Interactive Update param).
// RampInteractHelperOldParams (openfx-misc's Ramp) drives the old param names.
// A change of a param that only concerns the overlay (Show Interact, Interactive Update, HiDPI), as
// ofxsRampDescribeParamsInteract() describes it, doesn't render again.
// And a V1 draw action without a current OpenGL context (the host's error: the spec requires one)
// returns kOfxStatReplyDefault and draws nothing, without any OpenGL call: legacy OpenGL calls
// without a context crash (macOS) (#325).
// So that a case that expects no write can't pass because the pen missed the handle or an action
// failed, every case checks that its first penDown is trapped, and every action must return
// kOfxStatOK or kOfxStatReplyDefault.
//
// Why: Natron sends pen motions for tablet-pressure changes and for sub-pixel mouse moves, and
// a write there adds a keyframe and an undo step (#242, #264, #270, #277); these cases were
// checked only with standalone models before. The overlays are driven as a host does: the
// interact is created by kOfxActionCreateInstance through the V1 descriptor's entry point,
// then gets the pen actions with their inArgs.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "MockInteract.h"
#include "SxCheck.h"

#include "ofxsGenerator.h"
#include "ofxsPositionInteract.h"
#include "ofxsRamp.h"
#include "ofxsRectangleInteract.h"
#include "ofxsTracking.h"
#include "ofxsTransformInteract.h"

namespace {

using SxCheck::check;

struct PositionParamName
{
    static const char* name() { return "position"; }
    static const char* interactiveName() { return "interactive"; }
};

// One overlay under test, with the params it needs. The pen is pressed at handle (one or two
// pixels off the handle's centre), and the drag moves the param dragged from value0. The x
// offset dx moves both (off the rounding grid when it isn't an integer).
struct Subject
{
    const char* id;
    OfxPluginEntryPoint* entry; // the V1 overlay descriptor's main entry
    void (*addParams)(SxMock::Effect& e, bool interactive, double dx);
    OfxPointD handle;
    const char* dragged;
    OfxPointD value0;
    bool rounds; // the drag writes rounded values
    bool hasInteractive; // it has an Interactive Update param
    int interactiveWritesAtUp; // the writes of dragged at penUp with Interactive Update
};

typedef std::vector<double> V;

void
positionParams(SxMock::Effect& e,
               bool interactive,
               double dx)
{
    e.addParam("position", kOfxParamTypeDouble2D, V{100. + dx, 50.});
    e.addParam("interactive", kOfxParamTypeBoolean, V{interactive ? 1. : 0.});
}

void
transformParams(SxMock::Effect& e,
                bool interactive,
                double dx)
{
    e.addParam(kParamTransformTranslate, kOfxParamTypeDouble2D, V{dx, 0.});
    e.addParam(kParamTransformRotate, kOfxParamTypeDouble, V{0.});
    e.addParam(kParamTransformScale, kOfxParamTypeDouble2D, V{1., 1.});
    e.addParam(kParamTransformScaleUniform, kOfxParamTypeBoolean, V{0.});
    e.addParam(kParamTransformSkewX, kOfxParamTypeDouble, V{0.});
    e.addParam(kParamTransformSkewY, kOfxParamTypeDouble, V{0.});
    e.addParam(kParamTransformSkewOrder, kOfxParamTypeChoice, V{0.});
    e.addParam(kParamTransformCenter, kOfxParamTypeDouble2D, V{100., 100.});
    e.addParam(kParamTransformInteractive, kOfxParamTypeBoolean, V{interactive ? 1. : 0.});
    e.addParam(kParamTransformInteractOpen, kOfxParamTypeBoolean, V{1.});
}

void
rectangleParams(SxMock::Effect& e,
                bool interactive,
                double dx)
{
    e.addParam(kParamRectangleInteractBtmLeft, kOfxParamTypeDouble2D, V{dx, 0.});
    e.addParam(kParamRectangleInteractSize, kOfxParamTypeDouble2D, V{100., 60.});
    e.addParam(kParamRectangleInteractInteractive, kOfxParamTypeBoolean, V{interactive ? 1. : 0.});
}

// rectangleParams with the size disabled, which disables the rectangle
void
disabledRectangleParams(SxMock::Effect& e,
                        bool interactive,
                        double dx)
{
    e.addParam(kParamRectangleInteractBtmLeft, kOfxParamTypeDouble2D, V{dx, 0.});
    e.addParam(kParamRectangleInteractSize, kOfxParamTypeDouble2D, V{100., 60.}).props.i[kOfxParamPropEnabled] = { 0 };
    e.addParam(kParamRectangleInteractInteractive, kOfxParamTypeBoolean, V{interactive ? 1. : 0.});
}

void
rampParams(SxMock::Effect& e,
           bool interactive,
           double dx)
{
    e.addParam(kParamRampPoint0, kOfxParamTypeDouble2D, V{100. + dx, 100.});
    e.addParam(kParamRampPoint1, kOfxParamTypeDouble2D, V{300., 300.});
    e.addParam(kParamRampType, kOfxParamTypeChoice, V{(double)OFX::eRampTypeLinear}).props.s[kOfxParamPropChoiceOption] =
        { "Linear", "PLinear", "Ease-in", "Ease-out", "Smooth", "None" }; // as ofxsRampDescribeParams()
    e.addParam(kParamRampInteractive, kOfxParamTypeBoolean, V{interactive ? 1. : 0.});
    e.addParam(kParamRampInteractOpen, kOfxParamTypeBoolean, V{1.});
    e.addClip(kOfxImageEffectOutputClipName);
}

void
generatorParams(SxMock::Effect& e,
                bool interactive,
                double dx)
{
    rectangleParams(e, interactive, dx);
    e.addParam(kParamGeneratorExtent, kOfxParamTypeChoice, V{(double)eGeneratorExtentSize});
}

void
trackerParams(SxMock::Effect& e,
              bool /*interactive*/,
              double dx)
{
    e.addParam(kParamTrackingCenterPoint, kOfxParamTypeDouble2D, V{100. + dx, 100.});
    e.addParam(kParamTrackingOffset, kOfxParamTypeDouble2D, V{0., 0.});
    e.addParam(kParamTrackingPatternBoxBtmLeft, kOfxParamTypeDouble2D, V{-15., -15.});
    e.addParam(kParamTrackingPatternBoxTopRight, kOfxParamTypeDouble2D, V{15., 15.});
    e.addParam(kParamTrackingSearchBoxBtmLeft, kOfxParamTypeDouble2D, V{-30., -30.});
    e.addParam(kParamTrackingSearchBoxTopRight, kOfxParamTypeDouble2D, V{30., 30.});
    e.addParam(kNatronOfxParamStringSublabelName, kOfxParamTypeString);
}

// A host session (SxMock::InteractSession) of an overlay whose params addParams adds, with Interactive Update
// interactive and the x offset dx.
class Session
    : public SxMock::InteractSession
{
public:
    Session(const std::string& id,
            OfxPluginEntryPoint* entry,
            void (*addParams)(SxMock::Effect&, bool, double),
            bool interactive,
            double dx)
        : SxMock::InteractSession(id, entry)
    {
        addParams(effect(), interactive, dx);
        create();
    }

    SxMock::Param& param(const char* name) { return *effect().params.params.at(name); }

    // the redraws the overlay has requested so far
    int redraws() { return host().redraws; }

    // a pen motion during which the host refuses the first param write: the overlay's setValue
    // throws OFX::Exception::Suite, so the action must fail with the host's status
    void motionRefused(double x, double y)
    {
        host().refusedWrites = 1;
        const OfxStatus st = pen(kOfxInteractActionPenMotion, x, y, 1., false);
        check(st == kOfxStatFailed && host().refusedWrites == 0, id(), "the refused write fails the penMotion");
        host().refusedWrites = 0;
    }

    // a draw action, through the V1 entry: this program has no OpenGL context
    OfxStatus draw()
    {
        if ( !created() ) {
            check(false, id(), "draw: no interact");

            return kOfxStatFailed;
        }
        SxMock::Props in = args();

        return call(kOfxInteractActionDraw, in);
    }

    // how a case holds Control during its drag: not at all, with a Control keyDown (tracked by the Support library),
    // or with no key action, the host passing it in the inArgs
    enum ControlMode
    {
        eControlNone,
        eControlKey,
        eControlHost,
    };

    static const char* controlSuffix(ControlMode mode)
    {
        return mode == eControlKey ? "/ctrl" : (mode == eControlHost ? "/host_ctrl" : "");
    }

    void pressControl(ControlMode mode)
    {
        if (mode == eControlKey) {
            key(kOfxInteractActionKeyDown, kOfxKey_Control_L);
        } else if (mode == eControlHost) {
            setKeyModifiers(kOfxKeyModifierControl);
        }
    }

    void releaseControl(ControlMode mode)
    {
        if (mode == eControlKey) {
            key(kOfxInteractActionKeyUp, kOfxKey_Control_L);
        }
    }
};

std::string
caseId(const Subject& s,
       const char* name,
       bool interactive)
{
    return std::string(s.id) + "/" + name + (interactive ? "/interactive" : "");
}

void
testSubject(const Subject& s)
{
    const double hx = s.handle.x;
    const double hy = s.handle.y;

    {
        const std::string id = std::string(s.id) + "/draw_without_opengl_context";
        Session t(id, s.entry, s.addParams, false, 0.);
        check(t.draw() == kOfxStatReplyDefault, id, "the V1 draw returns ReplyDefault (draws nothing)");
    }
    for (int i = 0; i < (s.hasInteractive ? 2 : 1); ++i) {
        const bool interactive = (i == 1);
        {
            const std::string id = caseId(s, "click", interactive);
            Session t(id, s.entry, s.addParams, interactive, 0.);
            check(t.down(hx, hy) == kOfxStatOK, id, "penDown on the handle is trapped");
            t.up(hx, hy);
            check(t.writes() == 0, id, "no param written");
        }
        {
            const std::string id = caseId(s, "pressure_only", interactive);
            Session t(id, s.entry, s.addParams, interactive, 0.);
            check(t.down(hx, hy, 0.1) == kOfxStatOK, id, "the first penDown is on the handle (trapped)");
            t.motion(hx, hy, 0.4);
            t.motion(hx, hy, 0.9);
            t.up(hx, hy, 0.9);
            check(t.writes() == 0, id, "no param written");
        }
        if (s.rounds) {
            {
                const std::string id = caseId(s, "subpixel_on_grid", interactive);
                Session t(id, s.entry, s.addParams, interactive, 0.);
                check(t.down(hx, hy) == kOfxStatOK, id, "the first penDown is on the handle (trapped)");
                t.motion(hx + 0.3, hy);
                t.up(hx + 0.3, hy);
                check(t.writes() == 0, id, "no param written (the rounded value is the param's)");
            }
            {
                // the param is at x + 0.4: the motion of 0.3 takes it to x + 0.7, rounded to x + 1
                const std::string id = caseId(s, "subpixel_off_grid", interactive);
                Session t(id, s.entry, s.addParams, interactive, 0.4);
                check(t.down(hx + 0.4, hy) == kOfxStatOK, id, "the first penDown is on the handle (trapped)");
                t.motion(hx + 0.7, hy);
                const int beforeUp = t.writes(s.dragged);
                t.up(hx + 0.7, hy);
                check(interactive ? (beforeUp >= 1) : (beforeUp == 0), id, "written at the motion with Interactive Update, else at penUp");
                check(t.writes(s.dragged) - beforeUp == (interactive ? s.interactiveWritesAtUp : 1), id, "the writes at penUp");
                check(t.value(s.dragged, 0) == s.value0.x + 1. && t.value(s.dragged, 1) == s.value0.y, id, "written rounded");
            }
        }
        {
            const std::string id = caseId(s, "drag", interactive);
            Session t(id, s.entry, s.addParams, interactive, 0.);
            check(t.down(hx, hy) == kOfxStatOK, id, "the first penDown is on the handle (trapped)");
            t.motion(hx + 4., hy + 2.);
            t.motion(hx + 10., hy + 5.);
            const int beforeUp = t.writes(s.dragged);
            t.up(hx + 10., hy + 5.);
            check(interactive ? (beforeUp >= 1) : (beforeUp == 0), id, "written at the motions with Interactive Update, else at penUp");
            check(t.writes(s.dragged) - beforeUp == (interactive ? s.interactiveWritesAtUp : 1), id, "the writes at penUp");
            check(t.value(s.dragged, 0) == s.value0.x + 10. && t.value(s.dragged, 1) == s.value0.y + 5., id,
                  "moved by the pen's motion (the grab offset is kept)");
        }
        {
            const std::string id = caseId(s, "tablet_repress", interactive);
            Session t(id, s.entry, s.addParams, interactive, 0.);
            check(t.down(hx, hy) == kOfxStatOK, id, "the first penDown is on the handle (trapped)");
            t.motion(hx + 5., hy);
            const int beforeRepress = t.writes();
            t.down(hx + 5., hy);
            check(t.writes() == beforeRepress, id, "the second penDown writes nothing");
            t.motion(hx + 10., hy);
            t.up(hx + 10., hy);
            check(t.value(s.dragged, 0) == s.value0.x + 10. && t.value(s.dragged, 1) == s.value0.y, id,
                  "the drag continues: moved by the whole pen motion");
            if (!interactive) {
                check(t.writes(s.dragged) == 1, id, "written once, at penUp");
            }
        }
    }
}

// An overlay hidden or disabled during a drag, then shown again before the pen up (or the pen up never came): a motion
// or a press in between abandons the drag, which sets nothing more.
void
testHiddenDrag()
{
    struct Case
    {
        const char* id;
        OfxPluginEntryPoint* entry;
        void (*addParams)(SxMock::Effect& e, bool interactive, double dx);
        OfxPointD handle;
        void (*show)(Session& t, bool shown);
    };
    const Case cases[] = {
        { "transform/hidden_drag/show_interact", OFX::TransformOverlayDescriptor().getMainEntry(), transformParams, { 101., 100. },
          [](Session& t, bool shown) { t.param(kParamTransformInteractOpen).value[0] = shown; } },
        { "ramp/hidden_drag/show_interact", OFX::RampOverlayDescriptor().getMainEntry(), rampParams, { 101., 100. },
          [](Session& t, bool shown) { t.param(kParamRampInteractOpen).value[0] = shown; } },
        { "ramp/hidden_drag/type_none", OFX::RampOverlayDescriptor().getMainEntry(), rampParams, { 101., 100. },
          [](Session& t, bool shown) { t.param(kParamRampType).value[0] = shown ? OFX::eRampTypeLinear : OFX::eRampTypeNone; } },
        { "rectangle/hidden_drag/disabled", OFX::RectangleOverlayDescriptor().getMainEntry(), rectangleParams, { 51., 30. },
          [](Session& t, bool shown) { t.param(kParamRectangleInteractSize).props.i[kOfxParamPropEnabled] = { shown }; } },
        { "generator/hidden_drag/extent", OFX::GeneratorOverlayDescriptor().getMainEntry(), generatorParams, { 51., 30. },
          [](Session& t, bool shown) { t.param(kParamGeneratorExtent).value[0] = shown ? eGeneratorExtentSize : eGeneratorExtentDefault; } },
    };
    for (const Case& c : cases) {
        for (int interactive = 0; interactive < 2; ++interactive) {
            for (int press = 0; press < 2; ++press) {
                const std::string id = std::string(c.id) + (press ? "/press" : "/motion") + (interactive ? "/interactive" : "");
                Session t(id, c.entry, c.addParams, interactive != 0, 0.);
                check(t.down(c.handle.x, c.handle.y) == kOfxStatOK, id, "penDown on the handle is trapped");
                t.motion(c.handle.x + 10., c.handle.y);
                const int writes = t.writes();
                check( (writes > 0) == (interactive != 0), id, "the drag sets the params with Interactive Update only" );
                c.show(t, false);
                const OfxStatus st = press ? t.down(1000., 1000.) : t.motion(1000., 1000.);
                check(st == kOfxStatReplyDefault, id, "not trapped while hidden");
                c.show(t, true);
                t.motion(c.handle.x + 20., c.handle.y);
                t.up(c.handle.x + 20., c.handle.y);
                check(t.writes() == writes, id, "the drag doesn't go on once shown again");
            }
        }
    }
}

// TransformInteract's rotation bar (#270): from the center (100, 100), with scale 1 and a pixel
// scale of 1, the bar goes right to 30 + 30 pixels, rotated by Rotate. The pen is on it at 45
// pixels from the center.
void
testRotationBar(OfxPluginEntryPoint* entry)
{
    const double deg = OFXS_PI / 180.;
    struct Params
    {
        static void add(SxMock::Effect& e, bool interactive, double rotate)
        {
            transformParams(e, interactive, 0.);
            e.params.params[kParamTransformRotate]->value[0] = rotate;
        }
    };
    for (int i = 0; i < 2; ++i) {
        const bool interactive = (i == 1);
        {
            // Rotate 3 is within 5 degrees of 0, where a drag snaps: an unmoved pen must leave it
            const std::string id = std::string("transform/rotation_bar_unmoved") + (interactive ? "/interactive" : "");
            Session t(id, entry, Params::add, interactive, 3.);
            const double x = 100. + 45. * std::cos(3. * deg);
            const double y = 100. + 45. * std::sin(3. * deg);
            check(t.down(x, y, 0.2) == kOfxStatOK, id, "penDown on the rotation bar is trapped");
            t.motion(x, y, 0.5);
            t.motion(x, y, 0.9);
            t.up(x, y, 0.9);
            check(t.writes() == 0, id, "no param written");
        }
        {
            // from 3 to 30 degrees: Rotate gets the change of the pen's angle
            const std::string id = std::string("transform/rotation_bar_turn") + (interactive ? "/interactive" : "");
            Session t(id, entry, Params::add, interactive, 3.);
            check(t.down(100. + 45. * std::cos(3. * deg), 100. + 45. * std::sin(3. * deg)) == kOfxStatOK, id, "the first penDown is on the handle (trapped)");
            t.motion(100. + 45. * std::cos(30. * deg), 100. + 45. * std::sin(30. * deg));
            t.up(100. + 45. * std::cos(30. * deg), 100. + 45. * std::sin(30. * deg));
            check(t.writes(kParamTransformRotate) >= 1, id, "Rotate written");
            check(std::fabs(t.value(kParamTransformRotate) - 30.) < 1e-9, id, "Rotate is 30 degrees");
        }
    }
}
// TransformInteract's translate and center drags on params off the rounding grid (#295): a
// pen that doesn't move (pressure-only motions) writes nothing, even though the rounded value
// differs from the param's. The center handle is at center + translate = (100.4, 100); the pen
// is pressed a pixel right of it, and Ctrl makes it a center drag.
void
testTransformPressureOnlyOffGrid(OfxPluginEntryPoint* entry)
{
    struct Params
    {
        static void addTranslate(SxMock::Effect& e, bool interactive, double)
        {
            transformParams(e, interactive, 0.4); // Translate (0.4, 0)
        }

        static void addCenter(SxMock::Effect& e, bool interactive, double)
        {
            transformParams(e, interactive, 0.);
            e.params.params[kParamTransformCenter]->value[0] = 100.4; // Center (100.4, 100)
        }
    };
    for (int i = 0; i < 2; ++i) {
        const bool interactive = (i == 1);
        for (int c = 0; c < 2; ++c) {
            const bool center = (c == 1);
            const std::string id = std::string("transform/pressure_only_off_grid_") + (center ? "center" : "translate") +
                                   (interactive ? "/interactive" : "");
            Session t(id, entry, center ? Params::addCenter : Params::addTranslate, interactive, 0.);
            if (center) {
                t.key(kOfxInteractActionKeyDown, kOfxKey_Control_L);
            }
            check(t.down(101.4, 100., 0.1) == kOfxStatOK, id, "the first penDown is on the handle (trapped)");
            t.motion(101.4, 100., 0.4);
            t.motion(101.4, 100., 0.9);
            t.up(101.4, 100., 0.9);
            if (center) {
                t.key(kOfxInteractActionKeyUp, kOfxKey_Control_L);
            }
            check(t.writes() == 0, id, "no param written");
        }
        {
            // the same center drag with a real motion writes Center (so Ctrl makes a center drag)
            const std::string id = std::string("transform/center_drag_off_grid") + (interactive ? "/interactive" : "");
            Session t(id, entry, Params::addCenter, interactive, 0.);
            t.key(kOfxInteractActionKeyDown, kOfxKey_Control_L);
            check(t.down(101.4, 100.) == kOfxStatOK, id, "the first penDown is on the handle (trapped)");
            t.motion(111.4, 100.);
            t.up(111.4, 100.);
            t.key(kOfxInteractActionKeyUp, kOfxKey_Control_L);
            check(t.writes(kParamTransformCenter) >= 1, id, "Center written");
        }
    }
}

// TransformInteract with the old param names and a rotated, scaled transform: with the center as
// a pivot (Transform, DirBlur), a plain drag of the center point moves Translate, and a Control
// drag moves Center and compensates Translate, so that the image stays in place; with a center
// that is not a pivot (GodRays: the light), the overlay is in center mode, where Control changes
// nothing: a plain or a Control drag moves Center only.
void
oldTransformParams(SxMock::Effect& e,
                   bool interactive,
                   double)
{
    e.addParam(kParamTransformTranslateOld, kOfxParamTypeDouble2D, V{0., 0.});
    e.addParam(kParamTransformRotateOld, kOfxParamTypeDouble, V{30.});
    e.addParam(kParamTransformScaleOld, kOfxParamTypeDouble2D, V{2., 2.});
    e.addParam(kParamTransformScaleUniformOld, kOfxParamTypeBoolean, V{0.});
    e.addParam(kParamTransformSkewXOld, kOfxParamTypeDouble, V{0.});
    e.addParam(kParamTransformSkewYOld, kOfxParamTypeDouble, V{0.});
    e.addParam(kParamTransformSkewOrderOld, kOfxParamTypeChoice, V{0.});
    e.addParam(kParamTransformCenterOld, kOfxParamTypeDouble2D, V{100., 100.});
    e.addParam(kParamTransformInteractiveOld, kOfxParamTypeBoolean, V{interactive ? 1. : 0.});
    e.addParam(kParamTransformInteractOpen, kOfxParamTypeBoolean, V{1.});
}

// oldTransformParams with a Translate of (6, 4): the overlay's point is at Center + Translate (106, 104)
void
oldTransformParamsTranslated(SxMock::Effect& e,
                             bool interactive,
                             double d)
{
    oldTransformParams(e, interactive, d);
    e.params.params[kParamTransformTranslateOld]->value[0] = 6.;
    e.params.params[kParamTransformTranslateOld]->value[1] = 4.;
}

// oldTransformParams with Scale (d, 1)
void
oldTransformParamsScaleX(SxMock::Effect& e,
                         bool interactive,
                         double d)
{
    oldTransformParams(e, interactive, d);
    e.params.params[kParamTransformScaleOld]->value[0] = d;
    e.params.params[kParamTransformScaleOld]->value[1] = 1.;
}

// A Control drag of the center (a pivot) moves Center by the pen's motion divided by Scale (and unrotated, unskewed),
// and compensates Translate with the inverse of that map, about the pen's motion. Matrix3x3::inverse refuses the map
// beyond a Scale of about 4.5e307 (1 / DBL_MIN: its determinant is below DBL_MIN), and Translate is then unchanged;
// below, Center and Translate stay finite too (Scale X DBL_MAX and -DBL_MAX, where Translate stays (0, 0); 1e307,
// 1e300)
void
testTransformCenterHugeScale()
{
    const struct { double sx; const char* name; } cases[] = {
        { DBL_MAX, "DBL_MAX" }, { -DBL_MAX, "-DBL_MAX" }, { 1e307, "1e307" }, { 1e300, "1e300" },
    };
    for (const auto& c : cases) {
        const double sx = c.sx;
        const std::string id = std::string("transform/center_pivot/ctrl/scale_x_") + c.name;
        Session t(id, OFX::TransformOverlayDescriptorOldParamsV2().getMainEntry(), oldTransformParamsScaleX, true, sx);
        t.key(kOfxInteractActionKeyDown, kOfxKey_Control_L);
        check(t.down(101., 100.) == kOfxStatOK, id, "the first penDown is on the center point (trapped)");
        t.motion(111., 100.);
        t.motion(111., 120.);
        t.up(111., 120.);
        t.key(kOfxInteractActionKeyUp, kOfxKey_Control_L);
        bool finite = true;
        for (const char* name : { kParamTransformCenterOld, kParamTransformTranslateOld }) {
            for (int dim = 0; dim < 2; ++dim) {
                finite = finite && std::isfinite( t.value(name, dim) );
            }
        }
        check(finite, id, "Center and Translate stay finite");
        if (std::fabs(sx) == DBL_MAX) {
            check(t.value(kParamTransformTranslateOld, 0) == 0. && t.value(kParamTransformTranslateOld, 1) == 0., id,
                  "the inverse is refused: Translate is unchanged");
        }
    }
}

void
testTransformCenterNotPivot()
{
    const Session::ControlMode modes[] = { Session::eControlNone, Session::eControlKey, Session::eControlHost };
    for (int pivot = 0; pivot < 2; ++pivot) {
        for (const Session::ControlMode mode : modes) {
            const bool ctrl = (mode != Session::eControlNone);
            const std::string id = std::string("transform/center_") + (pivot ? "pivot" : "not_pivot") +
                                   Session::controlSuffix(mode);
            OfxPluginEntryPoint* entry = pivot ? OFX::TransformOverlayDescriptorOldParamsV2().getMainEntry() :
                                         OFX::TransformOverlayDescriptorOldParamsCenterNotPivotV2().getMainEntry();
            Session t(id, entry, oldTransformParams, false, 0.);
            t.pressControl(mode);
            check(t.down(101., 100.) == kOfxStatOK, id, "the first penDown is on the center point (trapped)");
            t.motion(111., 100.);
            t.up(111., 100.);
            t.releaseControl(mode);
            const double cx = t.value(kParamTransformCenterOld, 0), cy = t.value(kParamTransformCenterOld, 1);
            const double tx = t.value(kParamTransformTranslateOld, 0), ty = t.value(kParamTransformTranslateOld, 1);
            if (pivot && !ctrl) {
                check(tx == 10. && ty == 0. && cx == 100. && cy == 100., id, "Translate moved by the pen, Center unchanged");
            } else if (pivot) {
                // the pen moves (10, 0) on the transformed image: Center moves by R (10, 0), with R the
                // inverse of the rotate 30 (counterclockwise), scale 2 transform's linear part, so about
                // (4.33, -2.5), rounded to pixels; Translate compensates the rounded move d exactly, so
                // that the image stays in place: Translate = M d - d, M the linear part
                const double c = std::cos(OFXS_PI / 6.), s = std::sin(OFXS_PI / 6.);
                const double dx = cx - 100., dy = cy - 100.;
                check(std::fabs(dx - 5. * c) < 0.75 && std::fabs(dy + 5. * s) < 0.75 &&
                      std::fabs(tx - (2. * (c * dx - s * dy) - dx)) < 1e-9 &&
                      std::fabs(ty - (2. * (s * dx + c * dy) - dy)) < 1e-9, id,
                      "Center moved by R (10, 0), Translate compensates it: the image stays in place");
            } else {
                check(cx == 110. && cy == 100. && tx == 0. && ty == 0., id, "Center moved by the pen, Translate unchanged");
            }
        }
    }
    // with a Translate, the point is drawn at Center + Translate, and a drag of it moves Center by the pen's
    // motion with Translate unchanged
    for (const Session::ControlMode mode : modes) {
        const std::string id = std::string("transform/center_not_pivot/translated") + Session::controlSuffix(mode);
        Session t(id, OFX::TransformOverlayDescriptorOldParamsCenterNotPivotV2().getMainEntry(),
                  oldTransformParamsTranslated, false, 0.);
        t.pressControl(mode);
        check(t.down(107., 104.) == kOfxStatOK, id, "the first penDown is on the point at Center + Translate (trapped)");
        t.motion(117., 109.);
        t.up(117., 109.);
        t.releaseControl(mode);
        const double cx = t.value(kParamTransformCenterOld, 0), cy = t.value(kParamTransformCenterOld, 1);
        const double tx = t.value(kParamTransformTranslateOld, 0), ty = t.value(kParamTransformTranslateOld, 1);
        // with Translate and the linear part L unchanged, GodRays' light, Center + (I - L)^-1 Translate, moves with Center
        check(cx == 110. && cy == 105. && tx == 6. && ty == 4., id, "Center moved by the pen, Translate unchanged");
    }
}

// The host's keyboard modifiers (kOfxInteractPropKeyModifiers in the inArgs), with no modifier keyDown: the overlays
// take Shift and Control from the Support library's getKeyModifiers(), so they see them; an overlay that only counted
// the keyDown/keyUp would see neither. Each case passes one modifier, so that it also fails if an overlay reads the
// other bit. (TransformInteract's Control: the host_ctrl cases of testTransformCenterNotPivot.)
// - TransformInteract, Shift: a translate drag keeps to the axis of its first motion, where a plain drag of (10, 3)
//   moves Translate by (10, 3).
// - RectangleInteract, from its top right corner (100, 60), dragged by (10, 20): Shift keeps the aspect ratio (the
//   motion projected onto the diagonal) and the bottom left corner; Control centers the drag (the bottom left corner
//   moves the other way) and keeps the motion as it is. A plain drag makes the rectangle (0, 0, 110, 80).
// - TrackerRegionInteract: Control on the track's center drags the offset, and the center stays; a plain drag moves the
//   center.
void
testHostKeyModifiers()
{
    {
        const std::string id = "transform/translate/host_shift";
        Session t(id, OFX::TransformOverlayDescriptor().getMainEntry(), transformParams, false, 0.);
        t.setKeyModifiers(kOfxKeyModifierShift);
        check(t.down(101., 100.) == kOfxStatOK, id, "the first penDown is on the center handle (trapped)");
        t.motion(111., 103.);
        t.up(111., 103.);
        check(t.value(kParamTransformTranslate, 0) == 10. && t.value(kParamTransformTranslate, 1) == 0., id,
              "the host's Shift keeps the drag horizontal: Translate (10, 0)");
    }
    for (int shift = 0; shift < 2; ++shift) {
        const std::string id = std::string("rectangle/top_right/") + (shift ? "host_shift" : "host_ctrl");
        Session t(id, OFX::RectangleOverlayDescriptor().getMainEntry(), rectangleParams, false, 0.);
        t.setKeyModifiers(shift ? kOfxKeyModifierShift : kOfxKeyModifierControl);
        check(t.down(101., 61.) == kOfxStatOK, id, "the first penDown is on the top right corner (trapped)");
        t.motion(111., 81.);
        t.up(111., 81.);
        const double x1 = t.value(kParamRectangleInteractBtmLeft, 0), y1 = t.value(kParamRectangleInteractBtmLeft, 1);
        const double w = t.value(kParamRectangleInteractSize, 0), h = t.value(kParamRectangleInteractSize, 1);
        if (shift) {
            check(x1 == 0. && y1 == 0. && h > 0. && std::fabs(w / h - 100. / 60.) < 0.05, id,
                  "the host's Shift keeps the aspect ratio and the bottom left corner");
        } else {
            check(x1 == -10. && y1 == -20. && w == 120. && h == 100., id,
                  "the host's Control centers the drag: (-10, -20, 120, 100)");
        }
    }
    {
        const std::string id = "tracker/center/host_ctrl";
        Session t(id, OFX::TrackerRegionOverlayDescriptor().getMainEntry(), trackerParams, false, 0.);
        t.setKeyModifiers(kOfxKeyModifierControl);
        check(t.down(101., 100.) == kOfxStatOK, id, "the first penDown is on the track's center (trapped)");
        t.motion(111., 105.);
        t.up(111., 105.);
        check(t.value(kParamTrackingCenterPoint, 0) == 100. && t.value(kParamTrackingCenterPoint, 1) == 100. &&
              t.value(kParamTrackingOffset, 0) == 10. && t.value(kParamTrackingOffset, 1) == 5., id,
              "the host's Control drags the offset: Offset (10, 5), Center unchanged");
    }
}

// The modifiers on an OFX 1.4 host (no kOfxInteractPropKeyModifiers): the Support library tracks them from the key
// actions, and the overlays read them from it (getKeyModifiers()), with no count of their own.
// - TransformInteract: a Shift keyDown constrains a translate drag to one axis and its keyUp frees it, also when they
//   come during the drag; one of two Shift keys released still constrains; loseFocus clears Shift; a keyUp with no
//   keyDown leaves nothing down.
// - Redraws: Control and Shift keyDown and keyUp each request one, in TransformInteract (Control none in center mode,
//   where it is always on) and in RectangleInteract (none while the rectangle is disabled); another key, none.
// - RectangleInteract's Shift and Control corner drags, and TrackerRegionInteract's Control offset drag, from the keys.
void
testKeyActionModifiers()
{
    OfxPluginEntryPoint* tr = OFX::TransformOverlayDescriptor().getMainEntry();
    auto translateDrag = [](Session& t) {
        t.down(101., 100.); t.motion(111., 103.); t.up(111., 103.);
    };
    {
        const std::string id = "k14/transform/shift_then_release";
        Session t(id, tr, transformParams, false, 0.);
        const int r0 = t.redraws();
        t.key(kOfxInteractActionKeyDown, kOfxKey_Shift_L);
        check(t.redraws() == r0 + 1, id, "Shift keyDown redraws");
        translateDrag(t);
        check(t.value(kParamTransformTranslate, 0) == 10. && t.value(kParamTransformTranslate, 1) == 0., id,
              "Shift from the keyDown constrains: (10, 0)");
        const int r1 = t.redraws();
        t.key(kOfxInteractActionKeyUp, kOfxKey_Shift_L);
        check(t.redraws() == r1 + 1, id, "Shift keyUp redraws");
        t.down(111., 100.); t.motion(121., 103.); t.up(121., 103.);
        check(t.value(kParamTransformTranslate, 0) == 20. && t.value(kParamTransformTranslate, 1) == 3., id,
              "after the keyUp the drag is free: (20, 3)");
    }
    {
        const std::string id = "k14/transform/shift_during_drag";
        Session t(id, tr, transformParams, false, 0.);
        t.down(101., 100.);
        t.key(kOfxInteractActionKeyDown, kOfxKey_Shift_L);
        t.motion(111., 103.);
        t.up(111., 103.);
        check(t.value(kParamTransformTranslate, 0) == 10. && t.value(kParamTransformTranslate, 1) == 0., id,
              "a Shift keyDown after the penDown constrains the drag: (10, 0)");
    }
    {
        const std::string id = "k14/transform/shift_released_during_drag";
        Session t(id, tr, transformParams, false, 0.);
        t.down(101., 100.);
        t.key(kOfxInteractActionKeyDown, kOfxKey_Shift_L);
        t.motion(111., 103.);
        t.key(kOfxInteractActionKeyUp, kOfxKey_Shift_L);
        t.motion(121., 107.);
        t.up(121., 107.);
        check(t.value(kParamTransformTranslate, 0) == 20. && t.value(kParamTransformTranslate, 1) == 4., id,
              "a Shift keyUp during the drag frees the rest of it: (10, 0) + (10, 4)");
    }
    for (int center = 0; center < 2; ++center) {
        const std::string id = std::string("k14/transform/redraws/") + (center ? "center_mode" : "translate_mode");
        Session t(id, center ? OFX::TransformOverlayDescriptorOldParamsCenterNotPivotV2().getMainEntry() : tr,
                  center ? oldTransformParams : transformParams, false, 0.);
        const int keys[] = { kOfxKey_Control_L, kOfxKey_Shift_L };
        for (const int k : keys) {
            const int expected = (center && k == kOfxKey_Control_L) ? 0 : 1;
            const char* name = (k == kOfxKey_Control_L) ? "Control" : "Shift";
            int r = t.redraws();
            t.key(kOfxInteractActionKeyDown, k);
            check(t.redraws() == r + expected, id,
                  (std::string(name) + " keyDown: " + (expected ? "one redraw" : "no redraw")).c_str());
            r = t.redraws();
            t.key(kOfxInteractActionKeyUp, k);
            check(t.redraws() == r + expected, id,
                  (std::string(name) + " keyUp: " + (expected ? "one redraw" : "no redraw")).c_str());
        }
    }
    {
        const std::string id = "k14/rectangle/redraws/disabled";
        Session t(id, OFX::RectangleOverlayDescriptor().getMainEntry(), disabledRectangleParams, false, 0.);
        const int keys[] = { kOfxKey_Control_L, kOfxKey_Shift_L };
        const int r = t.redraws();
        for (const int k : keys) {
            t.key(kOfxInteractActionKeyDown, k);
            t.key(kOfxInteractActionKeyUp, k);
        }
        check(t.redraws() == r, id, "no redraw on Control or Shift while the rectangle is disabled");
    }
    {
        const std::string id = "k14/transform/both_shifts";
        Session t(id, tr, transformParams, false, 0.);
        t.key(kOfxInteractActionKeyDown, kOfxKey_Shift_L);
        t.key(kOfxInteractActionKeyDown, kOfxKey_Shift_R);
        t.key(kOfxInteractActionKeyUp, kOfxKey_Shift_L);
        translateDrag(t);
        check(t.value(kParamTransformTranslate, 1) == 0., id, "right Shift still down: constrained");
        t.key(kOfxInteractActionKeyUp, kOfxKey_Shift_R);
        t.down(111., 100.); t.motion(121., 103.); t.up(121., 103.);
        check(t.value(kParamTransformTranslate, 1) == 3., id, "both released: free");
    }
    {
        const std::string id = "k14/transform/lose_focus";
        Session t(id, tr, transformParams, false, 0.);
        t.key(kOfxInteractActionKeyDown, kOfxKey_Shift_L);
        t.loseFocus();
        translateDrag(t);
        check(t.value(kParamTransformTranslate, 1) == 3., id, "loseFocus clears Shift: free (10, 3)");
    }
    {
        const std::string id = "k14/transform/released_unseen";
        Session t(id, tr, transformParams, false, 0.);
        t.key(kOfxInteractActionKeyUp, kOfxKey_Shift_L); // a keyUp with no keyDown seen
        translateDrag(t);
        check(t.value(kParamTransformTranslate, 1) == 3., id, "a lone keyUp leaves nothing down");
    }
    for (int shift = 0; shift < 2; ++shift) {
        const std::string id = std::string("k14/rectangle/top_right/") + (shift ? "key_shift" : "key_ctrl");
        Session t(id, OFX::RectangleOverlayDescriptor().getMainEntry(), rectangleParams, false, 0.);
        const int k = shift ? kOfxKey_Shift_R : kOfxKey_Control_R;
        const int r0 = t.redraws();
        t.key(kOfxInteractActionKeyDown, k);
        check(t.redraws() == r0 + 1, id, "modifier keyDown redraws");
        t.down(101., 61.); t.motion(111., 81.); t.up(111., 81.);
        const double x1 = t.value(kParamRectangleInteractBtmLeft, 0), y1 = t.value(kParamRectangleInteractBtmLeft, 1);
        const double w = t.value(kParamRectangleInteractSize, 0), h = t.value(kParamRectangleInteractSize, 1);
        if (shift) {
            check(x1 == 0. && y1 == 0. && h > 0. && std::fabs(w / h - 100. / 60.) < 0.05, id, "Shift keeps the aspect");
        } else {
            check(x1 == -10. && y1 == -20. && w == 120. && h == 100., id, "Control centers the drag");
        }
        const int r1 = t.redraws();
        t.key(kOfxInteractActionKeyUp, k);
        check(t.redraws() == r1 + 1, id, "modifier keyUp redraws");
        const int r2 = t.redraws();
        t.key(kOfxInteractActionKeyDown, kOfxKey_A);
        check(t.redraws() == r2, id, "a non-modifier key doesn't redraw");
    }
    {
        const std::string id = "k14/tracker/center/key_ctrl";
        Session t(id, OFX::TrackerRegionOverlayDescriptor().getMainEntry(), trackerParams, false, 0.);
        t.key(kOfxInteractActionKeyDown, kOfxKey_Control_L);
        t.down(101., 100.); t.motion(111., 105.); t.up(111., 105.);
        check(t.value(kParamTrackingOffset, 0) == 10. && t.value(kParamTrackingCenterPoint, 0) == 100., id,
              "Control from the keyDown drags the offset");
        t.key(kOfxInteractActionKeyUp, kOfxKey_Control_L);
        t.down(101., 100.); t.motion(111., 105.); t.up(111., 105.);
        check(t.value(kParamTrackingCenterPoint, 0) == 110., id, "after the keyUp a plain drag moves the center");
    }
}

// TransformInteract with Interactive Update, when the host refuses a write during a translate
// drag (#310): the refused motion leaves the params as they were, and the next motion moves them
// by its own pen motion only, not by the refused one again.
void
testTransformRefusedWrite(OfxPluginEntryPoint* entry)
{
    const std::string id = "transform/refused_write/interactive";
    Session t(id, entry, transformParams, true, 0.);
    check(t.down(101., 100.) == kOfxStatOK, id, "the first penDown is on the handle (trapped)");
    t.motion(105., 102.);
    check(t.value(kParamTransformTranslate, 0) == 4. && t.value(kParamTransformTranslate, 1) == 2., id, "moved by the first motion");
    t.motionRefused(111., 105.);
    check(t.value(kParamTransformTranslate, 0) == 4. && t.value(kParamTransformTranslate, 1) == 2., id, "the refused motion changes nothing");
    t.motion(113., 106.);
    t.up(113., 106.);
    check(t.value(kParamTransformTranslate, 0) == 12. && t.value(kParamTransformTranslate, 1) == 6., id,
          "moved by the whole pen motion, the refused motion counted once");
}

// TransformInteract's circle drag (#311): from the center (100, 100), with scale 1 and a pixel
// scale of 1, the circle has a radius of 30 pixels; the pen is pressed on it at 45 degrees (off
// the scale handles). Scale is the scale at penDown times the pen's distance to the center over
// its distance at penDown, so that a pass through the center, where Scale is 0, recovers.
// With Uniform, Scale is the X scale for both (scale Y 3 is ignored, then written as X).
void
testTransformCircleDrag(OfxPluginEntryPoint* entry)
{
    struct Params
    {
        static void add(SxMock::Effect& e, bool interactive, double uniform)
        {
            transformParams(e, interactive, 0.);
            e.params.params[kParamTransformScaleUniform]->value[0] = uniform;
            e.params.params[kParamTransformScale]->value[1] = uniform ? 3. : 1.;
        }
    };
    const double r = 30. / std::sqrt(2.); // the pen's x and y offsets from the center at 30 pixels
    for (int i = 0; i < 4; ++i) {
        const bool interactive = (i & 1);
        const bool uniform = (i & 2);
        const std::string suffix = std::string(uniform ? "/uniform" : "") + (interactive ? "/interactive" : "");
        {
            const std::string id = "transform/circle_drag" + suffix;
            Session t(id, entry, Params::add, interactive, uniform ? 1. : 0.);
            check(t.down(100. + r, 100. + r) == kOfxStatOK, id, "penDown on the circle is trapped");
            t.motion(100. + 1.2 * r, 100. + 1.2 * r);
            t.motion(100. + 1.5 * r, 100. + 1.5 * r);
            t.up(100. + 1.5 * r, 100. + 1.5 * r);
            check(std::fabs(t.value(kParamTransformScale, 0) - 1.5) < 1e-12 && std::fabs(t.value(kParamTransformScale, 1) - 1.5) < 1e-12, id,
                  "Scale is the pen's distance to the center over its distance at penDown");
        }
        {
            const std::string id = "transform/circle_drag_through_center" + suffix;
            Session t(id, entry, Params::add, interactive, uniform ? 1. : 0.);
            check(t.down(100. + r, 100. + r) == kOfxStatOK, id, "penDown on the circle is trapped");
            t.motion(100., 100.);
            t.motion(100. - r, 100. - r);
            t.motion(100. - 2. * r, 100. - 2. * r);
            t.up(100. - 2. * r, 100. - 2. * r);
            check(std::fabs(t.value(kParamTransformScale, 0) - 2.) < 1e-12 && std::fabs(t.value(kParamTransformScale, 1) - 2.) < 1e-12, id,
                  "Scale grows again after the center: twice the distance at penDown gives 2");
        }
    }
}
// TransformInteract on a transform far from the identity, so that the pen's mapping to the frame of the
// handles (transformPoint, #319) matters: Rotate 30, Scale (2, 0.5), Skew X 0.2, about the center (100, 100).
// A handle at the local offset (dx, dy) from the center is drawn at center + R(30) * (dx + 0.2 dy, dy): the
// right Scale handle at (60, 0), the top one at (0, 15). The pen is pressed a pixel beyond each, then dragged
// along the same local axis to 1.5 times its distance from the center, so Scale X (right) or Scale Y (top)
// becomes 1.5 times its value, and the other one doesn't change.
void
testTransformRotatedScaledSkewed(OfxPluginEntryPoint* entry)
{
    struct Params
    {
        static void add(SxMock::Effect& e, bool interactive, double)
        {
            transformParams(e, interactive, 0.);
            e.params.params[kParamTransformRotate]->value[0] = 30.;
            e.params.params[kParamTransformScale]->value[0] = 2.;
            e.params.params[kParamTransformScale]->value[1] = 0.5;
            e.params.params[kParamTransformSkewX]->value[0] = 0.2;
        }
    };
    const double a = std::acos(-1.) / 6.; // 30 degrees
    // the canonical position of the local offset (dx, dy)
    auto onScreen = [a](double dx, double dy) {
        const double x = dx + 0.2 * dy;

        return OfxPointD{ 100. + x * std::cos(a) - dy * std::sin(a), 100. + x * std::sin(a) + dy * std::cos(a) };
    };
    {
        const std::string id = "transform/rotated_scaled_skewed/right_handle";
        Session t(id, entry, Params::add, false, 0.);
        const OfxPointD p0 = onScreen(61., 0.), p1 = onScreen(91.5, 0.);
        check(t.down(p0.x, p0.y) == kOfxStatOK, id, "penDown on the rotated right handle is trapped");
        t.motion(p1.x, p1.y);
        t.up(p1.x, p1.y);
        check(std::fabs(t.value(kParamTransformScale, 0) - 3.) < 1e-9 && t.value(kParamTransformScale, 1) == 0.5, id,
              "Scale X is 1.5 times 2, Scale Y unchanged");
    }
    {
        const std::string id = "transform/rotated_scaled_skewed/top_handle";
        Session t(id, entry, Params::add, false, 0.);
        const OfxPointD p0 = onScreen(0., 16.), p1 = onScreen(0., 24.);
        check(t.down(p0.x, p0.y) == kOfxStatOK, id, "penDown on the rotated and skewed top handle is trapped");
        t.motion(p1.x, p1.y);
        t.up(p1.x, p1.y);
        check(std::fabs(t.value(kParamTransformScale, 1) - 0.75) < 1e-9 && t.value(kParamTransformScale, 0) == 2., id,
              "Scale Y is 1.5 times 0.5, Scale X unchanged");
    }
}

// RampInteract with a Type value that is not one of its options (a corrupt project, a buggy host or a script, #327):
// no overlay, as with None. A press on point 0 is not trapped, and the drag writes nothing. Also built with
// -fsanitize=enum (functional_overlay_pen_sanitize), which stops at the load of a RampTypeEnum outside its values.
int gRampType = 0;

void
testRampUnknownType(OfxPluginEntryPoint* entry)
{
    struct Params
    {
        static void add(SxMock::Effect& e, bool interactive, double dx)
        {
            rampParams(e, interactive, dx);
            e.params.params[kParamRampType]->value[0] = gRampType;
        }
    };
    for (int type : { -1, 8, 1000 }) {
        gRampType = type;
        const std::string id = "ramp/unknown_type_" + std::to_string(type);
        Session t(id, entry, Params::add, false, 0.);
        check(t.down(101., 100.) == kOfxStatReplyDefault, id, "penDown on point 0 is not trapped");
        t.motion(130., 120.);
        t.up(130., 120.);
        check(t.writes() == 0, id, "nothing is written");
    }
}

// RampInteractHelperOldParams (openfx-misc's Ramp): the old names of the point, Type and Interactive Update params, and
// the current Show Interact. A drag of point 0 sets point0, during the drag with Interactive Update, at penUp without;
// with None, a press on point 0 is not trapped.
int gOldRampType = 0;

void
oldParamsRampParams(SxMock::Effect& e,
                    bool interactive,
                    double /*dx*/)
{
    e.addParam(kParamRampPoint0Old, kOfxParamTypeDouble2D, V{100., 100.});
    e.addParam(kParamRampPoint1Old, kOfxParamTypeDouble2D, V{300., 300.});
    e.addParam(kParamRampTypeOld, kOfxParamTypeChoice, V{(double)gOldRampType}).props.s[kOfxParamPropChoiceOption] =
        { "Linear", "PLinear", "Ease-in", "Ease-out", "Smooth", "None" };
    e.addParam(kParamRampInteractiveOld, kOfxParamTypeBoolean, V{interactive ? 1. : 0.});
    e.addParam(kParamRampInteractOpen, kOfxParamTypeBoolean, V{1.});
    e.addClip(kOfxImageEffectOutputClipName);
}

void
testRampOldParams(OfxPluginEntryPoint* entry)
{
    gOldRampType = OFX::eRampTypeLinear;
    for (bool interactive : { false, true }) {
        const std::string id = std::string("ramp_old_params/linear") + (interactive ? "/interactive" : "");
        Session t(id, entry, oldParamsRampParams, interactive, 0.);
        check(t.down(101., 100.) == kOfxStatOK, id, "penDown on point 0 is trapped");
        t.motion(131., 120.);
        check(t.writes() == (interactive ? 1 : 0), id, "the motion sets point0 only with Interactive Update");
        t.up(131., 120.);
        check(t.writes() == 1 && t.writes(kParamRampPoint0Old) == 1 && t.value(kParamRampPoint0Old, 0) == 130. &&
              t.value(kParamRampPoint0Old, 1) == 120., id, "point0 is set once, to the drag end");
    }
    {
        gOldRampType = OFX::eRampTypeNone;
        const std::string id = "ramp_old_params/none";
        Session t(id, entry, oldParamsRampParams, false, 0.);
        check(t.down(101., 100.) == kOfxStatReplyDefault, id, "penDown on point 0 is not trapped");
        t.motion(130., 120.);
        t.up(130., 120.);
        check(t.writes() == 0, id, "nothing is written");
    }
}

// RampInteractHelper with the plug-in's own params (RampInteractParams): other names, None as the first Type option,
// and no Show Interact or Interactive Update param (the overlay is always shown, and the points are set during the drag),
// e.g. the Noise generator (openfx-misc#566).
class OwnParamsRampInteractHelper
    : public OFX::RampInteractHelper
{
public:
    static OFX::RampInteractParams ownParams()
    {
        OFX::RampInteractParams params;
        params.point0 = "p0";
        params.point1 = "p1";
        params.type = "ramp";
        params.typeNone = 0;
        params.interactOpen = NULL;
        params.interactive = NULL;

        return params;
    }

    OwnParamsRampInteractHelper(OFX::ImageEffect* effect,
                                OFX::Interact* interact)
        : RampInteractHelper( effect, interact, ownParams() )
    {
    }
};

typedef OFX::OverlayInteractFromHelper<OwnParamsRampInteractHelper> OwnParamsRampInteract;

class OwnParamsRampOverlayDescriptor
    : public OFX::DefaultEffectOverlayDescriptor<OwnParamsRampOverlayDescriptor, OwnParamsRampInteract>
{
};

int gOwnRampType = 1;

void
ownParamsRampParams(SxMock::Effect& e,
                    bool /*interactive*/,
                    double /*dx*/)
{
    e.addParam("p0", kOfxParamTypeDouble2D, V{100., 100.});
    e.addParam("p1", kOfxParamTypeDouble2D, V{300., 300.});
    e.addParam("ramp", kOfxParamTypeChoice, V{(double)gOwnRampType}).props.s[kOfxParamPropChoiceOption] =
        { "None", "Linear", "Smooth", "Ease-in", "Ease-out" }; // None first, five options
    e.addClip(kOfxImageEffectOutputClipName);
}

// With a ramp (Type 1 to 4), a drag of point 0 sets p0 during the drag; with None (0) or a value that is not an
// option, a press on point 0 is not trapped and nothing is written.
void
testRampOwnParams(OfxPluginEntryPoint* entry)
{
    for (int type : { 1, 4 }) {
        gOwnRampType = type;
        const std::string id = "ramp_own_params/type_" + std::to_string(type);
        Session t(id, entry, ownParamsRampParams, false, 0.);
        check(t.down(101., 100.) == kOfxStatOK, id, "penDown on point 0 is trapped");
        t.motion(131., 120.);
        check(t.writes() == 1 && t.value("p0", 0) == 130. && t.value("p0", 1) == 120., id,
              "the motion sets p0 (no Interactive Update param: the points are set during the drag)");
        t.up(131., 120.);
        check(t.writes() == 1, id, "penUp writes nothing more");
    }
    for (int type : { 0, -1, 5 }) {
        gOwnRampType = type;
        const std::string id = "ramp_own_params/no_ramp_" + std::to_string(type);
        Session t(id, entry, ownParamsRampParams, false, 0.);
        check(t.down(101., 100.) == kOfxStatReplyDefault, id, "penDown on point 0 is not trapped");
        t.motion(130., 120.);
        t.up(130., 120.);
        check(t.writes() == 0, id, "nothing is written");
    }
}

// whether the fake host has kOfxParamPropGroupOpen (introduced in OFX 1.2)
bool gHasGroupOpen = true;

// paramDefine of the fake host (which has none): a param of the effect's param set, enabled and not secret
OfxStatus
paramDefine(OfxParamSetHandle paramSet,
            const char* paramType,
            const char* name,
            OfxPropertySetHandle* propertySet)
{
    std::unique_ptr<SxMock::Param>& p = reinterpret_cast<SxMock::ParamSet*>(paramSet)->params[name];
    p.reset(new SxMock::Param);
    p->name = name;
    p->type = paramType;
    p->props.s[kOfxParamPropType] = { paramType };
    p->props.s[kOfxPropName] = { name };
    p->props.s[kOfxParamPropChoiceOption]; // dimension 0: no option yet
    p->props.i[kOfxParamPropEnabled] = { 1 };
    p->props.i[kOfxParamPropSecret] = { 0 };
    p->props.i[kOfxParamPropEvaluateOnChange] = { 1 };
    *propertySet = p->props.handle();

    return kOfxStatOK;
}

// propSetInt of a host that may lack kOfxParamPropGroupOpen
OfxStatus
propSetInt(OfxPropertySetHandle h,
           const char* name,
           int index,
           int value)
{
    if ( !gHasGroupOpen && (std::string(name) == kOfxParamPropGroupOpen) ) {
        return kOfxStatErrUnknown;
    }

    return SxMock::propSetInt(h, name, index, value);
}

// The draw calls of a V2 draw on the fake host's DrawSuite: counted only (points_draw.cpp checks what is drawn), and the
// colours set
int gDrawCalls = 0;
std::vector<OfxRGBAColourF> gDrawColours;

void
installDrawSuite()
{
    static OfxDrawSuiteV1 ds;
    ds.getColour = [](OfxDrawContextHandle, OfxStandardColour, OfxRGBAColourF* c) -> OfxStatus { *c = OfxRGBAColourF{1.f, 1.f, 1.f, 1.f}; return kOfxStatOK; };
    ds.setColour = [](OfxDrawContextHandle, const OfxRGBAColourF* c) -> OfxStatus { gDrawColours.push_back(*c); return kOfxStatOK; };
    ds.setLineWidth = [](OfxDrawContextHandle, float) -> OfxStatus { return kOfxStatOK; };
    ds.setLineStipple = [](OfxDrawContextHandle, OfxDrawLineStipplePattern) -> OfxStatus { return kOfxStatOK; };
    ds.draw = [](OfxDrawContextHandle, OfxDrawPrimitive, const OfxPointD*, int) -> OfxStatus { ++gDrawCalls; return kOfxStatOK; };
    ds.drawText = [](OfxDrawContextHandle, const char*, const OfxPointD*, int) -> OfxStatus { ++gDrawCalls; return kOfxStatOK; };
    OFX::Private::gDrawSuite = &ds;
}

// The entry point of a V2 overlay, TransformInteract's by default, which draws with the DrawSuite
template <class Descriptor = OFX::TransformOverlayDescriptorV2>
OfxPluginEntryPoint*
transformEntryV2()
{
    static Descriptor desc;
    desc.setRegisteredAsV2(true);
    OFX::Private::setOverlayInteractV2( desc.getMainEntry() );

    return desc.getMainEntry();
}

// A plug-in's overlay that hides the handles for a reason of its own ("autoSize") and keeps a drag state of its own, which
// its pen up sets a param from ("own"), as openfx-arena's Text does: isShown() and abandonDrag() say it once each, and
// draw(), penMotion(), penDown() and loseFocus() don't repeat it.
bool gOwnDrag = false;

class OwnHiddenTransformInteractHelper
    : public OFX::TransformInteractHelper
{
public:
    OwnHiddenTransformInteractHelper(OFX::ImageEffect* effect,
                                     OFX::Interact* interact)
        : OFX::TransformInteractHelper(effect, interact)
        , _autoSize( effect->fetchBooleanParam("autoSize") )
        , _own( effect->fetchBooleanParam("own") )
    {
        interact->addParamToSlaveTo(_autoSize);
    }

    bool penDown(const OFX::PenArgs& args) override
    {
        const bool ret = OFX::TransformInteractHelper::penDown(args);
        gOwnDrag = gOwnDrag || (_mouseState != eReleased);

        return ret;
    }

    bool penUp(const OFX::PenArgs& args) override
    {
        if ( gOwnDrag && isShown(args.time) ) {
            _own->setValue(true);
            gOwnDrag = false;
        }

        return OFX::TransformInteractHelper::penUp(args);
    }

private:
    bool isShown(double time) const override
    {
        return OFX::TransformInteractHelper::isShown(time) && !_autoSize->getValueAtTime(time);
    }

    void abandonDrag() override
    {
        gOwnDrag = false;
        OFX::TransformInteractHelper::abandonDrag();
    }

    OFX::BooleanParam* _autoSize;
    OFX::BooleanParam* _own;
};

class OwnHiddenTransformOverlayDescriptorV2
    : public OFX::DefaultEffectOverlayDescriptorV2<OwnHiddenTransformOverlayDescriptorV2, OFX::OverlayInteractFromHelper<OwnHiddenTransformInteractHelper> >
{
};

// A session on the params that a describe function defines, at their defaults, with the center handle at (100, 100)
class DescribedSession
    : public SxMock::InteractSession
{
public:
    DescribedSession(const std::string& id,
                     OfxPluginEntryPoint* entry,
                     void (*describe)(OFX::ImageEffectDescriptor&))
        : SxMock::InteractSession(id, entry)
    {
        {
            OFX::ImageEffectDescriptor desc( effect().handle() );
            describe(desc);
        }
        for (auto& it : effect().params.params) {
            SxMock::Param& p = *it.second;
            p.value.resize( SxMock::dimension(p.type) ); // 0 without a default
            const auto d = p.props.d.find(kOfxParamPropDefault);
            const auto i = p.props.i.find(kOfxParamPropDefault);
            for (size_t c = 0; c < p.value.size(); ++c) {
                if ( d != p.props.d.end() ) {
                    p.value[c] = d->second.at(c);
                } else if ( i != p.props.i.end() ) {
                    p.value[c] = i->second.at(c);
                }
            }
        }
        setValue(kParamTransformCenter, 100., 100.);
        // the plug-in's effect, for the plug-in side (TransformGroupFolds)
        _plugin.reset( new SxMock::OverlayEffect( effect().handle() ) );
        create();
    }

    bool has(const char* param) { return effect().params.params.count(param) != 0; }

    // a failed check and no property if there is no such param
    SxMock::Props& props(const char* param)
    {
        if ( has(param) ) {
            return effect().params.params[param]->props;
        }
        check(false, id(), (std::string("no param ") + param).c_str());
        _none = SxMock::Props();

        return _none;
    }

    // -1 if the param doesn't have the property
    int prop(const char* param, const char* name)
    {
        const std::vector<int>& v = props(param).i[name];

        return v.empty() ? -1 : v[0];
    }

    void setParam(const char* param, double v) { effect().params.params.at(param)->value = V{v}; }

    void setShowInteract(bool v) { setParam(kParamTransformInteractOpen, v); }

    OFX::ImageEffect& plugin() { return *_plugin; }

    // whether the overlay is shown: drawn, highlighted under the pen and picked, which must agree
    bool shown()
    {
        SxMock::Props in = args();
        int drawContext = 0; // only its address, the handle
        in.p[kOfxInteractPropDrawContext] = { (void*)&drawContext };
        gDrawCalls = 0;
        send(kOfxInteractActionDraw, in);
        const bool drawn = gDrawCalls > 0;
        motion(1000., 1000.);
        const int redraws = host().redraws;
        motion(101., 100.);
        const bool highlighted = host().redraws > redraws;
        const bool picked = down(101., 100.) == kOfxStatOK;
        up(101., 100.);
        check(highlighted == drawn && picked == drawn, id(), "drawn, highlighted and picked, or none of them");

        return drawn;
    }

private:
    std::unique_ptr<SxMock::OverlayEffect> _plugin;
    SxMock::Props _none;
};

void
describeTransformParams(OFX::ImageEffectDescriptor& desc)
{
    OFX::ofxsTransformDescribeParams(desc, nullptr, nullptr, /*isOpen=*/ true, /*oldParams=*/ false, /*hasAmount=*/ false, /*noTranslate=*/ false);
}

void
testTransformShowInteract()
{
    const std::string id = "transform/show_interact";
    DescribedSession t(id, transformEntryV2(), describeTransformParams);
    check(t.prop(kParamTransformInteractOpen, kOfxParamPropEvaluateOnChange) == 0, id, "a change renders nothing");
    const std::vector<std::string>& slaves = t.slaves();
    check(std::find(slaves.begin(), slaves.end(), kParamTransformInteractOpen) != slaves.end(), id, "a change redraws the overlay");
    check(t.prop(kParamTransformInteractOpen, kOfxParamPropSecret) == 1 && t.prop(kParamTransformInteractOpen, kOfxParamPropEnabled) == 0 &&
          t.prop(kParamTransformInteractOpen, kOfxParamPropDefault) == 1, id, "secret, disabled, and the default given");
    check(t.shown(), id, "shown if it is checked");
    t.setShowInteract(false);
    check(!t.shown(), id, "hidden if not");
    check(!t.has(kParamTransformPage) && !t.has(kParamTransformGroup), id, "no page and no group unless the plug-in asks for them");
}

void
describeTransformPage(OFX::ImageEffectDescriptor& desc)
{
    OFX::PageParamDescriptor* page = desc.definePageParam("Controls");
    const OFX::TransformPageDescriptor d = OFX::ofxsTransformDescribePage(desc, page, /*oldParams=*/ false, /*hasAmount=*/ false, /*noTranslate=*/ false);
    const bool isNatron = OFX::getImageEffectHostDescription()->isNatron;
    check(d.page && (d.page == page) == !isNatron && (d.group == nullptr) == isNatron, "transform_page", "the page and the group returned");
}

// whether the page lists the param (kOfxParamPropPageChild)
bool
isOnPage(DescribedSession& t,
         const char* page,
         const char* param)
{
    const std::vector<std::string>& children = t.props(page).s[kOfxParamPropPageChild];

    return std::find(children.begin(), children.end(), param) != children.end();
}

void
testTransformPage()
{
    const std::string id = "transform_page/natron";
    OFX::getImageEffectHostDescription()->isNatron = true;
    DescribedSession t(id, transformEntryV2(), describeTransformPage);
    OFX::getImageEffectHostDescription()->isNatron = false;
    check(t.has(kParamTransformPage) && !t.has(kParamTransformGroup), id, "a page and no group");
    check(isOnPage(t, kParamTransformPage, kParamTransformTranslate) && isOnPage(t, kParamTransformPage, kParamTransformInteractOpen) &&
          t.props("Controls").s[kOfxParamPropPageChild].empty(), id, "the params are on that page, not on the plug-in's");
    check(t.prop(kParamTransformInteractOpen, kOfxParamPropSecret) == 1, id, "Show Interact is secret");
    SxMock::Props& page = t.props(kParamTransformPage);
    for (int checked = 0; checked < 2; ++checked) { // Show Interact, e.g. from an old project
        t.setShowInteract(checked);
        page.i[kOfxParamPropEnabled] = { 1 };
        check(t.shown(), id, "shown while the page is enabled");
        page.i[kOfxParamPropEnabled] = { 0 };
        check(!t.shown(), id, "hidden while it isn't");
        page.i.erase(kOfxParamPropEnabled);
        check(t.shown(), id, "shown if the host doesn't tell");
    }
    // the tab closed during a drag: the drag is abandoned, and sets nothing more
    for (int interactive = 0; interactive < 2; ++interactive) {
        t.setParam(kParamTransformInteractive, interactive);
        page.i[kOfxParamPropEnabled] = { 1 };
        const int before = t.writes();
        t.down(101., 100.);
        t.motion(121., 110.);
        const int writes = t.writes();
        check( (writes > before) == (interactive != 0), id, "the drag sets the params with Interactive Update only" );
        page.i[kOfxParamPropEnabled] = { 0 };
        t.motion(126., 115.);
        t.up(131., 120.);
        page.i[kOfxParamPropEnabled] = { 1 };
        t.motion(141., 130.);
        check(t.writes() == writes, id, "a drag that the tab's closing interrupts sets nothing more");
        // closed, and opened again before pen up: the drag doesn't go on
        t.down(t.value(kParamTransformTranslate) + 101., t.value(kParamTransformTranslate, 1) + 100.);
        t.motion(151., 140.);
        const int before2 = t.writes();
        page.i[kOfxParamPropEnabled] = { 0 };
        t.motion(156., 145.);
        page.i[kOfxParamPropEnabled] = { 1 };
        t.motion(161., 150.);
        t.up(161., 150.);
        check(t.writes() == before2, id, "nor if the tab is opened again during the drag");
    }
}

// A plug-in's own param, before the Transform params in the page or the group
void
describeTransformPageOwnFirst(OFX::ImageEffectDescriptor& desc)
{
    const OFX::TransformPageDescriptor d = OFX::ofxsTransformDefinePage( desc, desc.definePageParam("Controls") );
    OFX::BooleanParamDescriptor* own = desc.defineBooleanParam("own");
    if (d.group) {
        own->setParent(*d.group);
    }
    d.page->addChild(*own);
    OFX::ofxsTransformDescribePageParams(desc, d, /*oldParams=*/ false, /*hasAmount=*/ false, /*noTranslate=*/ false);
}

void
testTransformPageOwnFirst(bool isNatron)
{
    const std::string id = std::string("transform_page/own_first/") + (isNatron ? "natron" : "group");
    const char* const page = isNatron ? kParamTransformPage : "Controls";
    OFX::getImageEffectHostDescription()->isNatron = isNatron;
    std::vector<std::string> expected;
    SxMock::Props showInteract;
    { // (one session at a time)
        DescribedSession whole(id, transformEntryV2(), describeTransformPage);
        expected = whole.props(page).s[kOfxParamPropPageChild];
        showInteract = whole.props(kParamTransformInteractOpen);
    }
    DescribedSession t(id, transformEntryV2(), describeTransformPageOwnFirst);
    OFX::getImageEffectHostDescription()->isNatron = false;
    std::vector<std::string> children = t.props(page).s[kOfxParamPropPageChild];
    const auto own = std::find(children.begin(), children.end(), "own");
    check(own - children.begin() == (isNatron ? 0 : 1) && own != children.end(), id, "first on the page, after the group if there is one");
    if ( own != children.end() ) {
        children.erase(own);
    }
    check(children == expected, id, "then the params of ofxsTransformDescribePage(), in its order");
    check(t.has(kParamTransformGroup) == !isNatron, id, "a group, but in Natron");
    check(t.props(kParamTransformInteractOpen).i == showInteract.i, id, "the same Show Interact");
    t.setShowInteract(true);
    check(t.shown(), id, "the overlay works");
}

void
testTransformOwnHidden()
{
    const std::string id = "transform_page/own_hidden";
    OFX::getImageEffectHostDescription()->isNatron = true;
    DescribedSession t(id, transformEntryV2<OwnHiddenTransformOverlayDescriptorV2>(), [](OFX::ImageEffectDescriptor& desc) {
        describeTransformPage(desc);
        desc.defineBooleanParam("autoSize");
        desc.defineBooleanParam("own");
    });
    OFX::getImageEffectHostDescription()->isNatron = false;
    SxMock::Props& page = t.props(kParamTransformPage);
    for (int enabled = 0; enabled < 2; ++enabled) {
        for (int autoSize = 0; autoSize < 2; ++autoSize) {
            page.i[kOfxParamPropEnabled] = { enabled };
            t.setParam("autoSize", autoSize);
            check(t.shown() == (enabled && !autoSize), id, "shown if the page is open and the plug-in doesn't hide it");
        }
    }
    t.setParam("autoSize", 0);
    t.setParam(kParamTransformInteractive, 0);
    // a whole drag, then one that the plug-in's reason interrupts, and one that the loss of focus does
    for (int end = 0; end < 3; ++end) {
        const int own = t.writes("own");
        const int translate = t.writes(kParamTransformTranslate);
        t.down(t.value(kParamTransformTranslate) + 101., 100.);
        t.motion(t.value(kParamTransformTranslate) + 121., 100.);
        check(gOwnDrag, id, "a drag");
        t.setParam("autoSize", end == 1);
        if (end == 2) {
            t.loseFocus();
        }
        t.up(t.value(kParamTransformTranslate) + 121., 100.);
        t.setParam("autoSize", 0);
        check(!gOwnDrag, id, "the plug-in's drag ends with the helper's");
        check(t.writes("own") - own == (end == 0) && t.writes(kParamTransformTranslate) - translate == (end == 0), id,
              "set by the whole drag only");
    }
    // hidden during a drag whose pen up never comes: a motion or a press there ends it, and it doesn't go on once shown again
    for (int press = 0; press < 2; ++press) {
        const int writes = t.writes();
        const double x = t.value(kParamTransformTranslate) + 101.;
        t.down(x, 100.);
        t.motion(x + 20., 100.);
        check(gOwnDrag, id, "a drag");
        t.setParam("autoSize", 1);
        if (press) {
            t.down(x + 200., 300.);
        } else {
            t.motion(x + 200., 300.);
        }
        check(!gOwnDrag, id, "a pen action while hidden ends the plug-in's drag");
        t.setParam("autoSize", 0);
        t.motion(x + 300., 100.);
        t.up(x + 300., 100.);
        check(t.writes() == writes, id, "the drag doesn't go on once shown again");
    }
}

void
testTransformGroup(bool hasGroupOpen)
{
    const std::string id = hasGroupOpen ? "transform_page/group" : "transform_page/group_without_open";
    gHasGroupOpen = hasGroupOpen;
    DescribedSession t(id, transformEntryV2(), describeTransformPage);
    check(!t.has(kParamTransformPage) && t.has(kParamTransformGroup), id, "a group and no page");
    check(t.props(kParamTransformTranslate).s[kOfxParamPropParent] == std::vector<std::string>{ kParamTransformGroup }, id, "the params are in the group");
    check(isOnPage(t, "Controls", kParamTransformGroup) && isOnPage(t, "Controls", kParamTransformTranslate), id, "on the plug-in's page");
    check(t.prop(kParamTransformInteractOpen, kOfxParamPropSecret) == 0 && t.prop(kParamTransformInteractOpen, kOfxParamPropEnabled) == 1, id,
          "Show Interact is there");
    if (hasGroupOpen) {
        check(t.prop(kParamTransformGroup, kOfxParamPropGroupOpen) == 0, id, "the group is folded at first");
    }
    bool unfolded = !hasGroupOpen;
    check(t.shown() == unfolded, id, "at first, hidden if the group is folded, shown if that isn't known");
    OFX::TransformGroupFolds folds( t.plugin() );
    OFX::InstanceChangedArgs args = { OFX::eChangeUserEdit, 0., { 1., 1. }, false };
    for (int i = 0; i < 3; ++i) {
        check(folds.changedParam(args, kParamTransformGroup), id, "a fold is handled");
        unfolded = !unfolded;
        check(t.shown() == unfolded, id, "shown while the group is unfolded");
    }
    // Show Interact changes, as the host reports it (reason): the next folds still give the state of the group
    const auto setShowInteract = [&](bool v, OFX::InstanceChangeReason reason) {
        t.setShowInteract(v);
        args.reason = reason;
        check(!folds.changedParam(args, kParamTransformInteractOpen), id, "a change of Show Interact is left to the plug-in");
        args.reason = OFX::eChangeUserEdit;
        check(t.shown() == v, id, "Show Interact shows or hides it");
    };
    const auto fold = [&]() {
        folds.changedParam(args, kParamTransformGroup);
        unfolded = !unfolded;
        check(t.shown() == unfolded, id, "the next fold gives the state of the group");
    };
    if (!unfolded) {
        fold();
    }
    setShowInteract(false, OFX::eChangeUserEdit); // the user, in the unfolded group
    fold();
    fold();
    setShowInteract(false, OFX::eChangeUserEdit);
    setShowInteract(true, OFX::eChangeUserEdit);
    fold();
    setShowInteract(false, OFX::eChangeUserEdit); // a reset, in the folded group
    fold();
    fold();
    setShowInteract(true, OFX::eChangePluginEdit); // the plug-in, in the folded group
    fold();
    fold();
    // a fold that the host doesn't tell of (or an undo that it reports as one): the count is wrong, until the user
    // checks Show Interact in the unfolded group
    unfolded = !unfolded;
    t.setShowInteract(false);
    setShowInteract(true, OFX::eChangeUserEdit);
    for (int i = 0; i < 3; ++i) {
        fold();
    }
    args.reason = OFX::eChangePluginEdit;
    check(!folds.changedParam(args, kParamTransformGroup), id, "not a fold by the user");
    args.reason = OFX::eChangeUserEdit;
    check(!folds.changedParam(args, kParamTransformTranslate), id, "another param");
    check(t.shown() == unfolded, id, "which changes nothing");
    // a loaded project, saved with the overlay shown: its group is folded, or as it was saved if the host tells
    for (int open = 0; open < (hasGroupOpen ? 2 : 0); ++open) {
        t.props(kParamTransformGroup).i[kOfxParamPropGroupOpen] = { open };
        t.setShowInteract(true);
        OFX::TransformGroupFolds loaded( t.plugin() );
        loaded.changedParam(args, kParamTransformGroup);
        check(t.shown() == !open, id, "a loaded project: the first fold gives the state of the group");
        loaded.changedParam(args, kParamTransformGroup);
        check(t.shown() == (open != 0), id, "and the second");
    }
    gHasGroupOpen = true;
}

// The params that only concern the overlay have kOfxParamPropEvaluateOnChange 0 (its default is 1).
void
testRampDescribe()
{
    for (bool oldParams : { false, true }) {
        SxMock::Effect mock(NULL);
        OFX::ImageEffectDescriptor desc( mock.handle() );
        OFX::ofxsRampDescribeParamsInteract(desc, NULL, NULL, true, oldParams);
        for (const char* name : { kParamRampInteractOpen, oldParams ? kParamRampInteractiveOld : kParamRampInteractive, kParamHiDPI }) {
            const auto param = mock.params.params.find(name);
            check(param != mock.params.params.end(), name, "the ramp's param is described");
            if ( param != mock.params.params.end() ) {
                check(param->second->props.i[kOfxParamPropEvaluateOnChange] == std::vector<int>{ 0 }, name, "its changes don't render again");
            }
        }
    }
}

// a plug-in's yellow handles
const OfxRGBColourD kYellow = { 1., 1., 0. };

class YellowTransformInteractHelper
    : public OFX::TransformInteractHelper
{
public:
    YellowTransformInteractHelper(OFX::ImageEffect* effect,
                                  OFX::Interact* interact)
        : OFX::TransformInteractHelper(effect, interact)
    {
        setDefaultColour(kYellow);
    }
};

class YellowTransformOverlayDescriptorV2
    : public OFX::DefaultEffectOverlayDescriptorV2<YellowTransformOverlayDescriptorV2, OFX::OverlayInteractFromHelper<YellowTransformInteractHelper> >
{
};

class YellowRectangleInteract
    : public OFX::RectangleInteract
{
public:
    YellowRectangleInteract(OfxInteractHandle handle,
                            OFX::ImageEffect* effect)
        : OFX::RectangleInteract(handle, effect)
    {
        setDefaultColour(kYellow);
    }
};

class YellowRectangleOverlayDescriptorV2
    : public OFX::DefaultEffectOverlayDescriptorV2<YellowRectangleOverlayDescriptorV2, YellowRectangleInteract>
{
};

class ColourSession
    : public SxMock::InteractSession
{
public:
    ColourSession(const std::string& id,
                  OfxPluginEntryPoint* entry,
                  void (*addParams)(SxMock::Effect&, bool, double))
        : SxMock::InteractSession(id, entry)
    {
        addParams(effect(), true, 0.);
        create();
    }

    // whether a V2 draw, without the pen over a handle, sets colour c and no other
    bool drawsIn(const OfxRGBColourD& c)
    {
        SxMock::Props in = args();
        int drawContext = 0; // only its address, the handle
        in.p[kOfxInteractPropDrawContext] = { (void*)&drawContext };
        gDrawColours.clear();
        send(kOfxInteractActionDraw, in);
        bool found = false;
        for (const OfxRGBAColourF& d : gDrawColours) {
            const bool same = (d.r == (float)c.r) && (d.g == (float)c.g) && (d.b == (float)c.b);
            if (!same) {
                return false;
            }
            found = true;
        }

        return found;
    }
};

// The colour of the handles: the plug-in's (setDefaultColour()), or light grey without one, unless the host suggests one
void
testDefaultColour()
{
    const OfxRGBColourD grey = { 0.8, 0.8, 0.8 }, blue = { 0., 0.25, 1. };
    const struct
    {
        const char* id;
        OfxPluginEntryPoint* entry;
        void (*addParams)(SxMock::Effect&, bool, double);
        OfxRGBColourD colour;
    } cases[] = {
        { "colour/transform", transformEntryV2(), transformParams, grey },
        { "colour/transform/yellow", transformEntryV2<YellowTransformOverlayDescriptorV2>(), transformParams, kYellow },
        { "colour/rectangle", transformEntryV2<OFX::RectangleOverlayDescriptorV2>(), rectangleParams, grey },
        { "colour/rectangle/yellow", transformEntryV2<YellowRectangleOverlayDescriptorV2>(), rectangleParams, kYellow },
    };

    for (const auto& c : cases) {
        ColourSession t(c.id, c.entry, c.addParams);
        check(t.drawsIn(c.colour), c.id, "the plug-in's colour, or light grey, where the host suggests none");
        t.setSuggestedColour(blue);
        check(t.drawsIn(blue), c.id, "the host's suggested colour wins");
    }
}
} // namespace

int
main()
{
    SxMock::install();
    static OfxParameterSuiteV1 prs = *OFX::Private::gParamSuite;
    prs.paramDefine = paramDefine;
    OFX::Private::gParamSuite = &prs;
    static OfxPropertySuiteV1 ps = *OFX::Private::gPropSuite;
    ps.propSetInt = propSetInt;
    OFX::Private::gPropSuite = &ps;
    installDrawSuite();
    const Subject subjects[] = {
        // the point at (100, 50), pressed 2 pixels right; at pen up, Interactive Update
        // delivers the drag end (PointsInteract::setPointValue)
        { "position", OFX::PositionOverlayDescriptor<PositionParamName>().getMainEntry(), positionParams,
          { 102., 50. }, "position", { 100., 50. }, true, true, 1 },
        // the center handle at center + translate = (100, 100): a translate drag
        { "transform", OFX::TransformOverlayDescriptor().getMainEntry(), transformParams,
          { 101., 100. }, kParamTransformTranslate, { 0., 0. }, true, true, 0 },
        // the center handle of the rectangle (0, 0, 100, 60): a move of its bottom left corner
        { "rectangle", OFX::RectangleOverlayDescriptor().getMainEntry(), rectangleParams,
          { 51., 30. }, kParamRectangleInteractBtmLeft, { 0., 0. }, true, true, 0 },
        // point 0 at (100, 100)
        { "ramp", OFX::RampOverlayDescriptor().getMainEntry(), rampParams,
          { 101., 100. }, kParamRampPoint0, { 100., 100. }, true, true, 0 },
        // the track's center at (100, 100); no rounding, no Interactive Update
        { "tracker", OFX::TrackerRegionOverlayDescriptor().getMainEntry(), trackerParams,
          { 101., 100. }, kParamTrackingCenterPoint, { 100., 100. }, false, false, 0 },
    };
    for (size_t k = 0; k < sizeof(subjects) / sizeof(subjects[0]); ++k) {
        testSubject(subjects[k]);
    }
    testHiddenDrag();
    testRotationBar( OFX::TransformOverlayDescriptor().getMainEntry() );
    testTransformPressureOnlyOffGrid( OFX::TransformOverlayDescriptor().getMainEntry() );
    testTransformRefusedWrite( OFX::TransformOverlayDescriptor().getMainEntry() );
    testTransformCenterNotPivot();
    testTransformCenterHugeScale();
    testHostKeyModifiers();
    testKeyActionModifiers();
    testTransformCircleDrag( OFX::TransformOverlayDescriptor().getMainEntry() );
    testTransformRotatedScaledSkewed( OFX::TransformOverlayDescriptor().getMainEntry() );
    testRampUnknownType( OFX::RampOverlayDescriptor().getMainEntry() );
    testRampOldParams( OFX::RampOverlayDescriptorOldParams().getMainEntry() );
    testRampOwnParams( OwnParamsRampOverlayDescriptor().getMainEntry() );
    testRampDescribe();
    testTransformShowInteract();
    testTransformPage();
    testTransformPageOwnFirst(true);
    testTransformPageOwnFirst(false);
    testTransformOwnHidden();
    testTransformGroup(true);
    testTransformGroup(false);
    testDefaultColour();

    return SxCheck::summary("overlay pen");
}
