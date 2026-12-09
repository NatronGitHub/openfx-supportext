// functional_points_draw: what PointsInteract (ofxsPositionInteract.h) draws, recorded call by call,
// on the fake host of common/MockHost.h.
//
// What it checks: the OpenGL calls of a V1 draw and the DrawSuite calls of a V2 draw of two points
// (one with a trajectory), hovered and dragged, are exactly the recorded ones (the golden logs below,
// recorded before PointsInteract had styles), so that a change of the drawing code can't change what
// the existing plug-ins draw. The trajectory is a straight line (point1 moves at a constant rate):
// the logs check its calls and vertices, not the shape of a curve.
// And the styled points of pointStyle(): a disk and a halo, at the opacity, without shadow and
// highlight, opaque when dragged unless it keeps its opacity, its trajectory, an opacity 0 that
// draws nothing and is picked, the radius in screen pixels (an anisotropic pixel scale too), the
// label above it, the pick within radius + 2 pixels (rounded), loseFocus during a drag, the drag
// with the centre under the pen (no offset), the click that moves the point, the drag with a NaN
// pixel scale (unrounded).
// drawInside: a styled point drawn and picked at its position clamped into it, dotted outside it,
// also while dragged; a styled point at a NaN position is neither drawn nor picked.
// Unstyled points: the other fields of the style change nothing.
// pointTime(): the time the points are read at, for the drawing, the pick and the drag.
// TransformInteract's motion path (V2 only): the key times of Translate, and of Center too when the
// center is not a pivot.
// Why: the overlays had no test of their drawing, only of their pen logic (overlay_pen.cpp).
//
// The OpenGL recorder: this program defines the gl* functions that OverlayDraw calls, so that the
// overlay's calls come here instead of the OpenGL library, and a current-context function
// (CGLGetCurrentContext, glXGetCurrentContext) that the Support library finds (dlsym, the program
// exports its symbols) before the OpenGL library's, so that the V1 draw believes a context is current.
// A gl* function that OverlayDraw starts calling must be added to the recorder: otherwise it goes to
// the OpenGL library without a context (a no-op on Linux, a crash on macOS), and is not logged. The
// Support library still loads the OpenGL library at run time (it needs all its functions before it
// checks the context), so the program needs a libGL at run time on Linux, as the other OpenGL
// programs. Not on Windows (opengl32's functions are dllimport, and the Support library loads them
// from opengl32.dll): only the DrawSuite part runs there.
//
// Prints one line per failed check (with the recorded log, for the golden ones), and exits with 0
// if all passed.
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "MockHost.h"

#include "ofxsPositionInteract.h"
#include "ofxsTransformInteract.h"

namespace {

int gChecks = 0;
int gFailures = 0;

void
check(bool ok,
      const std::string& id,
      const char* what)
{
    ++gChecks;
    if (!ok) {
        ++gFailures;
        std::printf("FAIL %s: %s\n", id.c_str(), what);
    }
}

// the log of the recorded calls, one per line
std::string gLog;

void
logLine(const char* format,
        ...)
{
    char buf[4096]; // a primitive of 65 vertex pairs with their colours takes about 3000
    va_list ap;

    va_start(ap, format);
    std::vsnprintf(buf, sizeof(buf), format, ap);
    va_end(ap);
    gLog += buf;
    gLog += '\n';
}

// the vertices of a primitive, as " (x,y)", and the colours set between them, as " [r g b a]",
// with "*n" for n equal consecutive ones
struct Vertices
{
    std::vector<std::string> v;

    void vertex(double x, double y)
    {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "(%g,%g)", x, y);
        v.push_back(buf);
    }

    std::string str() const
    {
        std::string s;
        for (size_t i = 0; i < v.size();) {
            size_t n = 1;
            while ( i + n < v.size() && v[i + n] == v[i] ) {
                ++n;
            }
            s += ' ' + v[i];
            if (n > 1) {
                s += '*' + std::to_string(n);
            }
            i += n;
        }

        return s;
    }
};
} // namespace

#ifndef _WIN32
// The OpenGL recorder (see above). The viewport is 100 pixels wide and high, and the projection
// maps 100 canonical units to it, so that one pixel is one canonical unit (a pixel scale of 1).
namespace {
const char*
glName(GLenum e)
{
    switch (e) {
    case GL_LINE_SMOOTH: return "GL_LINE_SMOOTH";
    case GL_POINT_SMOOTH: return "GL_POINT_SMOOTH";
    case GL_BLEND: return "GL_BLEND";
    case GL_LINE_STIPPLE: return "GL_LINE_STIPPLE";
    case GL_LINE_SMOOTH_HINT: return "GL_LINE_SMOOTH_HINT";
    case GL_DONT_CARE: return "GL_DONT_CARE";
    case GL_SRC_ALPHA: return "GL_SRC_ALPHA";
    case GL_ONE_MINUS_SRC_ALPHA: return "GL_ONE_MINUS_SRC_ALPHA";
    case GL_PROJECTION: return "GL_PROJECTION";
    case GL_MODELVIEW: return "GL_MODELVIEW";
    case GL_PROJECTION_MATRIX: return "GL_PROJECTION_MATRIX";
    case GL_VIEWPORT: return "GL_VIEWPORT";
    case GL_POINTS: return "GL_POINTS";
    case GL_LINE_STRIP: return "GL_LINE_STRIP";
    case GL_LINE_LOOP: return "GL_LINE_LOOP";
    case GL_POLYGON: return "GL_POLYGON";
    case GL_TRIANGLE_STRIP: return "GL_TRIANGLE_STRIP";
    default: return "?";
    }
}

Vertices gGLVertices;
GLenum gGLMode = 0;
bool gGLInBegin = false;

// a colour: logged, or between glBegin and glEnd, recorded with the vertices
void
glColour(const char* name,
         GLfloat r,
         GLfloat g,
         GLfloat b,
         GLfloat a,
         bool hasAlpha)
{
    char buf[96];
    if (hasAlpha) {
        std::snprintf(buf, sizeof(buf), "%g %g %g %g", r, g, b, a);
    } else {
        std::snprintf(buf, sizeof(buf), "%g %g %g", r, g, b);
    }
    if (gGLInBegin) {
        gGLVertices.v.push_back(std::string("[") + buf + "]");
    } else {
        logLine("%s %s", name, buf);
    }
}
} // namespace

extern "C" {
void glEnable(GLenum cap) { logLine( "glEnable %s", glName(cap) ); }
void glDisable(GLenum cap) { logLine( "glDisable %s", glName(cap) ); }
void glHint(GLenum target, GLenum mode) { logLine( "glHint %s %s", glName(target), glName(mode) ); }
void glBlendFunc(GLenum s, GLenum d) { logLine( "glBlendFunc %s %s", glName(s), glName(d) ); }
void glLineWidth(GLfloat w) { logLine("glLineWidth %g", w); }
void glPointSize(GLfloat s) { logLine("glPointSize %g", s); }
void glLineStipple(GLint factor, GLushort pattern) { logLine("glLineStipple %d 0x%04x", factor, pattern); }
void glColor3f(GLfloat r, GLfloat g, GLfloat b) { glColour("glColor3f", r, g, b, 1.f, false); }
void glColor4f(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { glColour("glColor4f", r, g, b, a, true); }
void glMatrixMode(GLenum mode) { logLine( "glMatrixMode %s", glName(mode) ); }
void glTranslated(GLdouble x, GLdouble y, GLdouble z) { logLine("glTranslated %g %g %g", x, y, z); }
void
glGetDoublev(GLenum pname, GLdouble* params)
{
    logLine( "glGetDoublev %s", glName(pname) );
    for (int i = 0; i < 16; ++i) {
        params[i] = (i % 5 == 0) ? 1. : 0.;
    }
    params[0] = params[5] = 2. / 100.;
}

void
glGetIntegerv(GLenum pname, GLint* params)
{
    logLine( "glGetIntegerv %s", glName(pname) );
    params[0] = params[1] = 0;
    params[2] = params[3] = 100;
}

void
glBegin(GLenum mode)
{
    gGLMode = mode;
    gGLVertices.v.clear();
    gGLInBegin = true;
}

void glVertex2d(GLdouble x, GLdouble y) { gGLVertices.vertex(x, y); }
void
glEnd()
{
    gGLInBegin = false;
    logLine( "%s%s", glName(gGLMode), gGLVertices.str().c_str() );
}

// a current OpenGL context, for the Support library's check
#ifdef __APPLE__
void* CGLGetCurrentContext(void) { static int context; return &context; }
#else
void* glXGetCurrentContext(void) { static int context; return &context; }
#endif
} // extern "C"
#endif // ifndef _WIN32

namespace {

// The fake DrawSuite (OfxDrawSuiteV1) of the V2 draws: it logs every call.
OfxStatus
dsGetColour(OfxDrawContextHandle, OfxStandardColour, OfxRGBAColourF* c)
{
    c->r = c->g = c->b = c->a = 1.f;

    return kOfxStatOK;
}

OfxStatus
dsSetColour(OfxDrawContextHandle, const OfxRGBAColourF* c)
{
    logLine("setColour %g %g %g %g", c->r, c->g, c->b, c->a);

    return kOfxStatOK;
}

OfxStatus
dsSetLineWidth(OfxDrawContextHandle, float w)
{
    logLine("setLineWidth %g", w);

    return kOfxStatOK;
}

OfxStatus
dsSetLineStipple(OfxDrawContextHandle, OfxDrawLineStipplePattern p)
{
    logLine("setLineStipple %d", (int)p);

    return kOfxStatOK;
}

OfxStatus
dsDraw(OfxDrawContextHandle, OfxDrawPrimitive primitive, const OfxPointD* points, int count)
{
    static const char* const names[] = { "Lines", "LineStrip", "LineLoop", "Rectangle", "Polygon", "Ellipse" };
    Vertices v;

    for (int i = 0; i < count; ++i) {
        v.vertex(points[i].x, points[i].y);
    }
    logLine( "draw %s%s", (primitive >= 0 && primitive <= 5) ? names[primitive] : "?", v.str().c_str() );

    return kOfxStatOK;
}

OfxStatus
dsDrawText(OfxDrawContextHandle, const char* text, const OfxPointD* pos, int)
{
    logLine("drawText %s (%g,%g)", text, pos->x, pos->y);

    return kOfxStatOK;
}

int gDrawContext; // the address is the fake draw context handle

void
installDrawSuite()
{
    static OfxDrawSuiteV1 ds;
    ds.getColour = dsGetColour;
    ds.setColour = dsSetColour;
    ds.setLineWidth = dsSetLineWidth;
    ds.setLineStipple = dsSetLineStipple;
    ds.draw = dsDraw;
    ds.drawText = dsDrawText;
    OFX::Private::gDrawSuite = &ds;
}

// the effect the overlay belongs to (it never renders)
class TestEffect
    : public OFX::ImageEffect
{
public:
    explicit TestEffect(OfxImageEffectHandle handle) : OFX::ImageEffect(handle) {}

private:
    void render(const OFX::RenderArguments&) OVERRIDE {}
};

// the label of point0 in the next sessions (none if empty: the OpenGL labels are drawn by the
// TextRenderer, whose OpenGL calls are not recorded)
std::string gLabel0;

// added to the viewer's time by TestPoints::pointTime() for point1
double gPoint1TimeOffset = 0.;

// point0 and point1 update while dragging in the next sessions
bool gUpdates0 = false;
bool gUpdates1 = false;

// the calls of TestPoints::setPointValue()
struct SetCall
{
    int i;
    OfxPointD p;
    bool firstChange;
    bool dragEnd;
    double time;
};
std::vector<SetCall> gSetCalls;

// the times that TestPoints::isPointShown() and pointStyle() get for point1
std::vector<double> gShownTimes;
bool gHide1 = false; // isPointShown() is false for point1
std::vector<double> gStyleTimes;

// the styles that TestPoints::pointStyle() returns for point0 and point1 (by default, the golden
// logs), and if > 0, their radius in canonical units of x (radius * pixelScale.x, as G'MIC's
// "N%" radii depend on the pixel scale)
OFX::PointsInteractStyle gStyles[2];
double gCanonicalRadius[2] = { 0., 0. };

// Two points: point0 at (100, 50), red, size 5; point1 at (200, 80), the default colour and size 7,
// with two keys (its trajectory).
class TestPoints
    : public OFX::PointsInteract
{
public:
    TestPoints(OfxInteractHandle handle, OFX::ImageEffect* effect)
        : OFX::PointsInteract( handle, effect, points() )
    {
    }

private:
    static std::vector<OFX::PointsInteractPoint> points()
    {
        std::vector<OFX::PointsInteractPoint> p;
        p.push_back( OFX::PointsInteractPoint("point0") );
        p.back().colour.r = 1.;
        p.back().colour.g = p.back().colour.b = 0.;
        p.back().label = gLabel0;
        p.back().updateWhileDragging = gUpdates0;
        p.push_back( OFX::PointsInteractPoint("point1") );
        p.back().size = 7.;
        p.back().updateWhileDragging = gUpdates1;

        return p;
    }

    bool isPointShown(int i, double time) const OVERRIDE
    {
        if (i == 1) {
            gShownTimes.push_back(time);

            return !gHide1;
        }

        return true;
    }

    OFX::PointsInteractStyle pointStyle(int i, double time, const OfxPointD& pixelScale) const OVERRIDE
    {
        if (i == 1) {
            gStyleTimes.push_back(time);
        }
        OFX::PointsInteractStyle s = gStyles[i];

        if (gCanonicalRadius[i] > 0.) {
            s.radius = gCanonicalRadius[i] / pixelScale.x;
        }

        return s;
    }

    double pointTime(int i, double time) const OVERRIDE
    {
        return (i == 1) ? time + gPoint1TimeOffset : time;
    }

    void setPointValue(int i, double time, const OfxPointD& p, bool firstChange, bool dragEnd) OVERRIDE
    {
        gSetCalls.push_back( SetCall{i, p, firstChange, dragEnd, time} );
        if (i == 1) {
            // as a host setting a key at time on the animated point1, which moves by (10, 5) per
            // unit of time (see Session): its value at time is then p
            pointParam(i)->setValue(p.x - 10. * time, p.y - 5. * time);

            return;
        }
        OFX::PointsInteract::setPointValue(i, time, p, firstChange, dragEnd);
    }
};

// the V1 descriptor (OpenGL draws)
class TestPointsDescriptorV1
    : public OFX::DefaultEffectOverlayDescriptor<TestPointsDescriptorV1, TestPoints>
{
};

// the V2 descriptor, registered as V2 in main() (DrawSuite draws)
typedef OFX::PointsOverlayDescriptorV2<TestPoints> TestPointsDescriptorV2;

typedef std::vector<double> V;

// A host session: the effect, its interact created through the entry point, and the pen, focus and
// draw actions, at time 0, with a pixel scale of 1 unless set.
class Session
{
public:
    Session(const std::string& id,
            OfxPluginEntryPoint* entry,
            bool drawSuite)
        : _id(id)
        , _mock(&_host)
        , _interact(_mock)
        , _entry(entry)
        , _drawSuite(drawSuite)
    {
        SxMock::currentHost() = &_host;
        gSetCalls.clear();
        gShownTimes.clear();
        gStyleTimes.clear();
        _mock.addParam("point0", kOfxParamTypeDouble2D, V{100., 50.});
        // keys at 0 and 1, and it moves by (10, 5) from one to the other
        SxMock::Param& point1 = _mock.addParam("point1", kOfxParamTypeDouble2D, V{200., 80.});
        point1.keys = V{0., 1.};
        point1.rate = V{10., 5.};
        _effect.reset( new TestEffect( _mock.handle() ) );
        _created = ( _entry(kOfxActionCreateInstance, _interact.handle(), NULL, NULL) == kOfxStatOK );
        check(_created, _id, "the interact is created");
    }

    ~Session()
    {
        if (_created) {
            _entry(kOfxActionDestroyInstance, _interact.handle(), NULL, NULL);
        }
        _effect.reset();
        SxMock::currentHost() = NULL;
    }

    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // the kOfxInteractPropPixelScale of the next actions
    void setPixelScale(double x, double y) { _pixelScale = OfxPointD{x, y}; }

    OfxStatus down(double x, double y) { return pen(kOfxInteractActionPenDown, x, y); }
    OfxStatus motion(double x, double y) { return pen(kOfxInteractActionPenMotion, x, y); }
    OfxStatus up(double x, double y) { return pen(kOfxInteractActionPenUp, x, y); }

    void loseFocus()
    {
        if (!_created) {
            return;
        }
        SxMock::Props in = args();
        const OfxStatus st = _entry(kOfxInteractActionLoseFocus, _interact.handle(), in.handle(), NULL);
        check(st == kOfxStatOK || st == kOfxStatReplyDefault, _id, "loseFocus returns OK or ReplyDefault");
    }

    // the log of one draw action, which must be trapped
    std::string draw()
    {
        if (!_created) {
            return std::string();
        }
        SxMock::Props in = args();
        if (_drawSuite) {
            in.p[kOfxInteractPropDrawContext] = { (void*)&gDrawContext };
        }
        gLog.clear();
        const OfxStatus st = _entry(kOfxInteractActionDraw, _interact.handle(), in.handle(), NULL);
        check(st == kOfxStatOK, _id, "the draw action is trapped (it drew)");

        return gLog;
    }

    // set the value of param, as the user would
    void setValue(const std::string& param, double x, double y) { _mock.params.params.find(param)->second->value = V{x, y}; }

    // the value of param (component c)
    double value(const std::string& param, int c) const { return _mock.params.params.find(param)->second->value[c]; }

    int writes() const { return (int)_host.writes.size(); }

    // the number of writes of param
    int writes(const std::string& param) const
    {
        int n = 0;
        for (size_t k = 0; k < _host.writes.size(); ++k) {
            n += (_host.writes[k].param == param);
        }

        return n;
    }

private:
    SxMock::Props args() const
    {
        SxMock::Props in;
        in.d[kOfxPropTime] = { 0. };
        in.d[kOfxImageEffectPropRenderScale] = { 1., 1. };
        in.d[kOfxInteractPropPixelScale] = { _pixelScale.x, _pixelScale.y };
        in.d[kOfxInteractPropBackgroundColour] = { 0., 0., 0. };

        return in;
    }

    OfxStatus pen(const char* action,
                  double x,
                  double y)
    {
        if (!_created) {
            return kOfxStatFailed;
        }
        SxMock::Props in = args();
        in.d[kOfxInteractPropPenPosition] = { x, y };
        in.i[kOfxInteractPropPenViewportPosition] = { (int)x, (int)y };
        in.d[kOfxInteractPropPenPressure] = { 1. };

        const OfxStatus st = _entry(action, _interact.handle(), in.handle(), NULL);
        check(st == kOfxStatOK || st == kOfxStatReplyDefault, _id, (std::string(action) + " returns OK or ReplyDefault").c_str());

        return st;
    }

    std::string _id;
    SxMock::Host _host;
    SxMock::Effect _mock;
    SxMock::Interact _interact;
    std::unique_ptr<TestEffect> _effect;
    OfxPluginEntryPoint* _entry;
    bool _drawSuite;
    bool _created = false;
    OfxPointD _pixelScale = OfxPointD{1., 1.};
};

void
checkLog(const std::string& id,
         const std::string& log,
         const char* expected)
{
    const bool ok = (log == expected);

    check(ok, id, "the recorded calls are the expected ones");
    if (!ok) {
        std::printf("--- recorded:\n%s--- expected:\n%s---\n", log.c_str(), expected);
    }
}

// The golden logs: point0 hovered (green), then point1 dragged by 5 pixels (green, at the drag
// position). OpenGL: the shadow pass (black, the projection shifted by one pixel), then the drawing
// pass; the trajectory of point1 (its keys as smooth points, its curve) in its darkened colour.
#ifndef _WIN32
const char* const kGLHovered = R"(glGetDoublev GL_PROJECTION_MATRIX
glGetIntegerv GL_VIEWPORT
glEnable GL_LINE_SMOOTH
glEnable GL_BLEND
glHint GL_LINE_SMOOTH_HINT GL_DONT_CARE
glLineWidth 1.5
glBlendFunc GL_SRC_ALPHA GL_ONE_MINUS_SRC_ALPHA
glMatrixMode GL_PROJECTION
glTranslated 1 -1 0
glMatrixMode GL_MODELVIEW
glPointSize 7
glEnable GL_POINT_SMOOTH
glColor3f 0 0 0
GL_POINTS (200,80) (210,85)
GL_LINE_STRIP (200,80) (201.25,80.625) (202.5,81.25) (203.75,81.875) (205,82.5) (206.25,83.125) (207.5,83.75) (208.75,84.375) (210,85)
glDisable GL_POINT_SMOOTH
glColor3f 0 0 0
GL_POINTS (200,80)
glPointSize 5
glEnable GL_POINT_SMOOTH
glColor3f 0 0 0
glDisable GL_POINT_SMOOTH
glColor3f 0 0 0
GL_POINTS (100,50)
glMatrixMode GL_PROJECTION
glTranslated -1 1 0
glMatrixMode GL_MODELVIEW
glPointSize 7
glEnable GL_POINT_SMOOTH
glColor3f 0.4 0.4 0.4
GL_POINTS (200,80) (210,85)
GL_LINE_STRIP (200,80) (201.25,80.625) (202.5,81.25) (203.75,81.875) (205,82.5) (206.25,83.125) (207.5,83.75) (208.75,84.375) (210,85)
glDisable GL_POINT_SMOOTH
glColor3f 0.8 0.8 0.8
GL_POINTS (200,80)
glPointSize 5
glEnable GL_POINT_SMOOTH
glColor3f 0.5 0 0
glDisable GL_POINT_SMOOTH
glColor3f 0 1 0
GL_POINTS (100,50)
)";

const char* const kGLDragged = R"(glGetDoublev GL_PROJECTION_MATRIX
glGetIntegerv GL_VIEWPORT
glEnable GL_LINE_SMOOTH
glEnable GL_BLEND
glHint GL_LINE_SMOOTH_HINT GL_DONT_CARE
glLineWidth 1.5
glBlendFunc GL_SRC_ALPHA GL_ONE_MINUS_SRC_ALPHA
glMatrixMode GL_PROJECTION
glTranslated 1 -1 0
glMatrixMode GL_MODELVIEW
glPointSize 7
glEnable GL_POINT_SMOOTH
glColor3f 0 0 0
GL_POINTS (200,80) (210,85)
GL_LINE_STRIP (200,80) (201.25,80.625) (202.5,81.25) (203.75,81.875) (205,82.5) (206.25,83.125) (207.5,83.75) (208.75,84.375) (210,85)
glDisable GL_POINT_SMOOTH
glColor3f 0 0 0
GL_POINTS (205,80)
glPointSize 5
glEnable GL_POINT_SMOOTH
glColor3f 0 0 0
glDisable GL_POINT_SMOOTH
glColor3f 0 0 0
GL_POINTS (100,50)
glMatrixMode GL_PROJECTION
glTranslated -1 1 0
glMatrixMode GL_MODELVIEW
glPointSize 7
glEnable GL_POINT_SMOOTH
glColor3f 0.4 0.4 0.4
GL_POINTS (200,80) (210,85)
GL_LINE_STRIP (200,80) (201.25,80.625) (202.5,81.25) (203.75,81.875) (205,82.5) (206.25,83.125) (207.5,83.75) (208.75,84.375) (210,85)
glDisable GL_POINT_SMOOTH
glColor3f 0 1 0
GL_POINTS (205,80)
glPointSize 5
glEnable GL_POINT_SMOOTH
glColor3f 0.5 0 0
glDisable GL_POINT_SMOOTH
glColor3f 1 0 0
GL_POINTS (100,50)
)";
#endif

const char* const kDSHovered = R"(setColour 0.4 0.4 0.4 1
setLineWidth 1.5
setLineStipple 0
draw Polygon (203.5,80) (203.031,81.75) (201.75,83.0311) (200,83.5) (198.25,83.0311) (196.969,81.75) (196.5,80) (196.969,78.25) (198.25,76.9689) (200,76.5) (201.75,76.9689) (203.031,78.25)
draw Polygon (213.5,85) (213.031,86.75) (211.75,88.0311) (210,88.5) (208.25,88.0311) (206.969,86.75) (206.5,85) (206.969,83.25) (208.25,81.9689) (210,81.5) (211.75,81.9689) (213.031,83.25)
draw LineStrip (200,80) (201.25,80.625) (202.5,81.25) (203.75,81.875) (205,82.5) (206.25,83.125) (207.5,83.75) (208.75,84.375) (210,85)
setColour 0.8 0.8 0.8 1
draw Rectangle (196.5,76.5) (203.5,83.5)
setColour 0 1 0 1
draw Rectangle (97.5,47.5) (102.5,52.5)
)";

const char* const kDSDragged = R"(setColour 0.4 0.4 0.4 1
setLineWidth 1.5
setLineStipple 0
draw Polygon (203.5,80) (203.031,81.75) (201.75,83.0311) (200,83.5) (198.25,83.0311) (196.969,81.75) (196.5,80) (196.969,78.25) (198.25,76.9689) (200,76.5) (201.75,76.9689) (203.031,78.25)
draw Polygon (213.5,85) (213.031,86.75) (211.75,88.0311) (210,88.5) (208.25,88.0311) (206.969,86.75) (206.5,85) (206.969,83.25) (208.25,81.9689) (210,81.5) (211.75,81.9689) (213.031,83.25)
draw LineStrip (200,80) (201.25,80.625) (202.5,81.25) (203.75,81.875) (205,82.5) (206.25,83.125) (207.5,83.75) (208.75,84.375) (210,85)
setColour 0 1 0 1
draw Rectangle (201.5,76.5) (208.5,83.5)
setColour 1 0 0 1
draw Rectangle (97.5,47.5) (102.5,52.5)
)";

void
testDefault(OfxPluginEntryPoint* entry,
            bool drawSuite,
            const char* hovered,
            const char* dragged)
{
    const std::string id = drawSuite ? "drawsuite/default" : "opengl/default";
    Session t(id, entry, drawSuite);

    t.motion(101., 50.);
    checkLog(id + "/hovered", t.draw(), hovered);
    check(t.down(201., 80.) == kOfxStatOK, id, "penDown on point1 is trapped");
    t.motion(206., 80.);
    checkLog(id + "/dragged", t.draw(), dragged);
    t.up(206., 80.);
    check(t.writes() == 1, id, "the drag writes point1 once");
}

// does the log have text (several lines with '\n')?
bool
has(const std::string& log,
    const char* text)
{
    return log.find(text) != std::string::npos;
}

// the number of times text is in the log
int
count(const std::string& log,
      const char* text)
{
    int n = 0;
    for (size_t i = log.find(text); i != std::string::npos; i = log.find(text, i + 1)) {
        ++n;
    }

    return n;
}

// the first line of the log that starts with prefix, empty if none
std::string
lineStarting(const std::string& log,
             const char* prefix)
{
    const size_t start = ("\n" + log).find(std::string("\n") + prefix);
    if (start == std::string::npos) {
        return std::string();
    }

    return log.substr( start, log.find('\n', start) - start );
}

// the number of vertices "(x,y)" of a logged primitive
int
vertexCount(const std::string& line)
{
    return (int)std::count(line.begin(), line.end(), '(');
}

// A Session with the styles of point0 and point1 (TestPoints::pointStyle()), reset at the end.
struct Styled
    : public Session
{
    Styled(const std::string& id,
           OfxPluginEntryPoint* entry,
           bool drawSuite,
           const OFX::PointsInteractStyle& s0,
           const OFX::PointsInteractStyle& s1 = OFX::PointsInteractStyle())
        : Session(id, entry, drawSuite)
    {
        gStyles[0] = s0;
        gStyles[1] = s1;
    }

    ~Styled()
    {
        gStyles[0] = gStyles[1] = OFX::PointsInteractStyle();
        gCanonicalRadius[0] = gCanonicalRadius[1] = 0.;
    }
};

OFX::PointsInteractStyle
styled(double opacity,
       double radius,
       bool keep = false)
{
    OFX::PointsInteractStyle s;

    s.styled = true;
    s.opacity = opacity;
    s.radius = radius;
    s.keepOpacityWhileDragged = keep;

    return s;
}

const char* const kNoGreen[2] = { "glColor3f 0 1 0", "setColour 0 1 0" };

// A styled point: a disk (a polygon of 64 vertices) and a halo over it (OpenGL: a triangle strip of
// 65 vertex pairs, from the opacity at radius - 1 to 0 at radius + 7; DrawSuite: 4 circles 2 pixels
// wide at radius - 1 + 1, 3, 5, 7, at 7/8, 5/8, 3/8 and 1/8 of the opacity), without shadow and
// without highlight, its trajectory at the opacity; dragged, it is opaque unless it keeps its
// opacity; an opacity above 1 is 1; opacity 0 draws nothing, and the point is picked and dragged.
// point0 is at (100, 50), red, size 5.
void
testStyledDraw(OfxPluginEntryPoint* entry,
               bool ds)
{
    const std::string prefix = ds ? "drawsuite/" : "opengl/";
    {
        const std::string id = prefix + "styled/disk_halo";
        Styled t(id, entry, ds, styled(0.5, 9.));
        const std::string log = t.draw();
        const std::string disk = lineStarting(log, ds ? "draw Polygon (109,50)" : "GL_POLYGON (109,50)");
        check(vertexCount(disk) == 64, id, "a disk of 64 vertices");
        check(has(log, ds ? "setColour 1 0 0 0.5\ndraw Polygon (109,50)" : "glColor4f 1 0 0 0.5\nGL_POLYGON (109,50)"), id, "in its colour, at its opacity");
        check(count(log, ds ? "draw Polygon (109,50)" : "GL_POLYGON (109,50)") == 1, id, "once: no shadow");
        if (ds) {
            check(has(log, (disk + "\nsetColour 0 0 0 0.4375\nsetLineWidth 2\ndraw Ellipse (91,41) (109,59)\n"
                            "setColour 0 0 0 0.3125\ndraw Ellipse (89,39) (111,61)\n"
                            "setColour 0 0 0 0.1875\ndraw Ellipse (87,37) (113,63)\n"
                            "setColour 0 0 0 0.0625\ndraw Ellipse (85,35) (115,65)\n").c_str()), id, "then the halo, 4 circles");
        } else {
            const std::string halo = lineStarting(log, "GL_TRIANGLE_STRIP [0 0 0 0.5] (108,50) [0 0 0 0] (116,50) [0 0 0 0.5]");
            check(vertexCount(halo) == 130, id, "then the halo, a strip of 65 vertex pairs");
            check(has( log, (disk + "\n" + halo + "\n").c_str() ), id, "right after the disk");
        }
        check(!has(log, kNoGreen[ds]), id, "no highlight");
    }
    {
        const std::string id = prefix + "styled/hovered";
        Styled t(id, entry, ds, styled(0.5, 0.));
        t.motion(101., 50.);
        const std::string log = t.draw();
        check(has(log, ds ? "setColour 1 0 0 0.5\ndraw Polygon (102.5,50)" : "glColor4f 1 0 0 0.5\nGL_POLYGON (102.5,50)"), id,
              "the hovered point keeps its colour and opacity (a disk of diameter size)");
        check(!has(log, kNoGreen[ds]), id, "no green highlight");
    }
    {
        // keepOpacityWhileDragged alone: still a styled point (no highlight)
        const std::string id = prefix + "styled/keep_only";
        Styled t(id, entry, ds, styled(1., 0., true));
        t.motion(101., 50.);
        check(!has(t.draw(), kNoGreen[ds]), id, "no green highlight");
    }
    for (int keep = 0; keep < 2; ++keep) {
        const std::string id = prefix + (keep ? "styled/dragged_keeps_opacity" : "styled/dragged_opaque");
        Styled t(id, entry, ds, styled(0.5, 9., keep != 0));
        check(t.down(101., 50.) == kOfxStatOK, id, "penDown on point0 is trapped");
        t.motion(106., 50.);
        const std::string log = t.draw();
        check(has(log, keep ? (ds ? "setColour 1 0 0 0.5\ndraw Polygon (115,50)" : "glColor4f 1 0 0 0.5\nGL_POLYGON (115,50)") :
                  (ds ? "setColour 1 0 0 1\ndraw Polygon (115,50)" : "glColor4f 1 0 0 1\nGL_POLYGON (115,50)")),
              id, keep ? "the dragged point keeps its opacity" : "the dragged point is opaque");
        check(!has(log, kNoGreen[ds]), id, "no green highlight");
    }
    {
        const std::string id = prefix + "styled/opacity_above_1";
        Styled t(id, entry, ds, styled(1.5, 9.));
        check(has(t.draw(), ds ? "setColour 1 0 0 1\ndraw Polygon (109,50)" : "glColor4f 1 0 0 1\nGL_POLYGON (109,50)"), id, "opacity 1");
    }
    for (int keep = 0; keep < 2; ++keep) {
        // as G'MIC's alpha 0 and "-0"
        const std::string id = prefix + (keep ? "styled/zero_keeps_opacity" : "styled/zero");
        Styled t(id, entry, ds, styled(0., 9., keep != 0));
        t.motion(101., 50.);
        check(!has(t.draw(), "(10"), id, "the hovered point of opacity 0 draws nothing");
        check(t.down(101., 50.) == kOfxStatOK, id, "penDown on it is trapped");
        t.motion(106., 50.);
        check(has(t.draw(), "(115,50)") != (keep != 0), id, keep ? "dragged, it draws nothing" : "dragged, it is drawn (opaque)");
        t.up(106., 50.);
        check(t.writes("point0") == 1, id, "the drag writes it once");
    }
    {
        // point1's keys (smooth points) and curve, in its darkened colour, at its opacity, once (no shadow)
        const std::string id = prefix + "styled/trajectory";
        Styled t(id, entry, ds, OFX::PointsInteractStyle(), styled(0.25, 0.));
        const std::string log = t.draw();
        check(has(log, ds ? "setColour 0.4 0.4 0.4 0.25\nsetLineWidth 1.5\nsetLineStipple 0\ndraw Polygon (203.5,80)" :
                  "glColor4f 0.4 0.4 0.4 0.25\nGL_POINTS (200,80) (210,85)\nGL_LINE_STRIP (200,80)"), id, "the trajectory has the opacity");
        check(count(log, ds ? "draw LineStrip" : "GL_LINE_STRIP") == 1, id, "no shadow");
    }
    {
        // the drag is abandoned: the point is back at its value, at its opacity, and doesn't follow the pen
        const std::string id = prefix + "styled/lose_focus";
        Styled t(id, entry, ds, styled(0.5, 9.));
        check(t.down(101., 50.) == kOfxStatOK, id, "penDown on point0 is trapped");
        t.motion(106., 50.);
        t.loseFocus();
        const char* back = ds ? "setColour 1 0 0 0.5\ndraw Polygon (109,50)" : "glColor4f 1 0 0 0.5\nGL_POLYGON (109,50)";
        check(has(t.draw(), back), id, "drawn at its value and opacity");
        t.motion(120., 50.);
        check(has(t.draw(), back) && t.writes() == 0, id, "it doesn't follow the pen, nothing is written");
    }
}

// The radius: none if not finite or <= 0 (a disk of diameter size), in screen pixels with an
// anisotropic pixel scale (a circle on the screen), from a pointStyle() that depends on the pixel
// scale (gCanonicalRadius); the label the radius above the centre (DrawSuite only: the OpenGL labels
// are not recorded).
void
testStyledRadius(OfxPluginEntryPoint* entry,
                 bool ds)
{
    const std::string prefix = ds ? "drawsuite/" : "opengl/";
    const double noRadius[] = { -3., 0., std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity() };
    for (double r : noRadius) {
        const std::string id = prefix + "radius/none_" + std::to_string(r);
        Styled t(id, entry, ds, styled(1., r));
        check(has(t.draw(), ds ? "draw Polygon (102.5,50)" : "GL_POLYGON (102.5,50)"), id, "a disk of diameter size");
    }
    {
        Styled t(prefix + "radius/none_inf_pick", entry, ds, styled(1., std::numeric_limits<double>::infinity()));
        check(t.down(150., 50.) == kOfxStatReplyDefault, prefix + "radius/none_inf_pick", "not picked far away");
    }
    {
        const std::string id = prefix + "radius/large";
        Styled t(id, entry, ds, styled(1., 1e9));
        check(has(t.draw(), ds ? "draw Polygon (100100,50)" : "GL_POLYGON (100100,50)"), id, "at most 100000 pixels");
    }
    {
        const std::string id = prefix + "radius/anisotropic";
        Styled t(id, entry, ds, styled(1., 0.));
        gCanonicalRadius[0] = 18.; // 9 pixels at a pixel scale of 2
        t.setPixelScale(2., 0.5);
        const std::string log = t.draw();
        const std::string disk = lineStarting(log, ds ? "draw Polygon (118,50)" : "GL_POLYGON (118,50)");
        check(vertexCount(disk) == 64 && has(disk, "(100,54.5)"), id, "the disk is a circle of 9 screen pixels");
        check(has(log, ds ? "draw Ellipse (82,45.5) (118,54.5)" : "GL_TRIANGLE_STRIP [0 0 0 1] (116,50) [0 0 0 0] (132,50)"),
              id, "and its halo too");
    }
    if (ds) {
        for (int r = 0; r < 2; ++r) {
            const std::string id = prefix + (r ? "label/radius" : "label/default");
            gLabel0 = "p0";
            Styled t(id, entry, ds, r ? styled(1., 9.) : OFX::PointsInteractStyle());
            gLabel0.clear();
            check(has(t.draw(), r ? "drawText p0 (100,59)" : "drawText p0 (100,55)"), id, r ? "the radius above" : "the size above");
        }
    }
}

// The pick of a styled point: its distance to the pen, in screen pixels and rounded, at most radius
// + 2 (a circle, not the square of the default points), whatever its opacity; with an anisotropic
// pixel scale too; and the first point on top of another is picked.
void
testStyledPick(OfxPluginEntryPoint* entry,
               bool ds)
{
    const std::string prefix = ds ? "drawsuite/" : "opengl/";
    struct Pick
    {
        double dx, dy, r, o, psx, psy;
        bool picked;
        const char* name;
    };
    const Pick picks[] = {
        { 10.9, 0., 9., 1., 1., 1., true, "radius_plus_2" },
        { 11.4, 0., 9., 1., 1., 1., true, "rounded" }, // 11.4 rounds to 11
        { 11.6, 0., 9., 1., 1., 1., false, "beyond" },
        { -7.9, 7.9, 9., 1., 1., 1., true, "diagonal_inside" }, // 11.17 pixels away
        { 8.3, -8.3, 9., 1., 1., 1., false, "diagonal_outside" }, // 11.74 pixels away, in the square of side 2 * 11
        { 10.9, 0., 9., 0., 1., 1., true, "opacity_zero" },
        { 4., 0., 1., 1., 1., 1., false, "small_radius" }, // within size + 1 (the default square)
        { 4., 0., 0., 1., 1., 1., true, "no_radius" }, // half the size, 2.5 + 2
        { 30., 0., 30., 1., 1., 1., true, "large_radius" },
        { 22.8, 0., 0., 1., 2., 0.5, true, "anisotropic_x" }, // 11.4 pixels, gCanonicalRadius 18
        { 0., 5.8, 0., 1., 2., 0.5, false, "anisotropic_y" }, // 11.6 pixels
        { 23.2, 0., 0., 1., 2., 0.5, false, "anisotropic_beyond" },
    };
    for (const Pick& k : picks) {
        const std::string id = prefix + "pick/" + k.name;
        Styled t(id, entry, ds, styled(k.o, k.r));
        if (k.psx != 1.) {
            gCanonicalRadius[0] = 18.;
        }
        t.setPixelScale(k.psx, k.psy);
        check( (t.down(100. + k.dx, 50. + k.dy) == kOfxStatOK) == k.picked, id, k.picked ? "picked" : "not picked" );
    }
    {
        // point0's disk covers point1: a press on point1 drags point0
        const std::string id = prefix + "pick/first_on_top";
        Styled t(id, entry, ds, styled(1., 150.), styled(1., 9.));
        check(t.down(201., 80.) == kOfxStatOK, id, "penDown is trapped");
        t.motion(206., 80.);
        t.up(206., 80.);
        check(t.writes("point0") == 1 && t.writes("point1") == 0, id, "point0 is dragged");
    }
}

// The drag of a styled point puts its centre under the pen, without the offset of the pick
// (G'MIC-Qt's mouseMoveEvent: kp.setPosition(pointInWidgetToKeypointPosition(e->pos()))): drawn
// there at each motion, and set there at pen up; picked 3 pixels left of and 2 below its centre.
void
testStyledDrag(OfxPluginEntryPoint* entry,
               bool ds)
{
    const std::string id = std::string(ds ? "drawsuite/" : "opengl/") + "styled/drag_no_offset";
    Styled t(id, entry, ds, styled(1., 9.));
    check(t.down(97., 48.) == kOfxStatOK, id, "penDown on point0 is trapped");
    check(has(t.draw(), ds ? "draw Polygon (109,50)" : "GL_POLYGON (109,50)"), id, "at its value until the pen moves");
    t.motion(110., 70.);
    check(has(t.draw(), ds ? "draw Polygon (119,70)" : "GL_POLYGON (119,70)"), id, "its centre under the pen");
    t.motion(120., 75.);
    check(has(t.draw(), ds ? "draw Polygon (129,75)" : "GL_POLYGON (129,75)"), id, "at each motion");
    t.up(120., 75.);
    check(t.writes("point0") == 1 && t.value("point0", 0) == 120. && t.value("point0", 1) == 75., id, "set to the pen at pen up");
    {
        // a NaN pixel scale (buggy host) leaves the value unrounded (Coords::fround), not NaN
        const std::string idNaN = std::string(ds ? "drawsuite/" : "opengl/") + "styled/drag_nan_pixel_scale";
        Styled u(idNaN, entry, ds, styled(1., 9.));
        check(u.down(97., 48.) == kOfxStatOK, idNaN, "penDown on point0 is trapped");
        const double nan = std::numeric_limits<double>::quiet_NaN();
        u.setPixelScale(nan, nan);
        u.motion(110.25, 70.75);
        u.up(120.25, 75.75);
        check(u.writes("point0") == 1 && u.value("point0", 0) == 120.25 && u.value("point0", 1) == 75.75, idNaN,
              "set to the unrounded pen at pen up");
    }
}

// A click without a motion on a styled point (or a pressure-only motion) moves its centre to the
// click (G'MIC-Qt's mouseReleaseEvent: kp.setPosition(pointInWidgetToKeypointPosition(e->pos()))):
// one setPointValue() call, a first change and the drag end, whether the point updates while
// dragging or not; nothing if the rounded click is its value. A drag that updates while dragging:
// a first change at the motion, then the drag end at pen up.
void
testStyledClick(OfxPluginEntryPoint* entry,
                bool ds)
{
    const std::string prefix = ds ? "drawsuite/" : "opengl/";
    for (int updates = 0; updates < 2; ++updates) {
        for (int pressure = 0; pressure < 2; ++pressure) {
            const std::string id = prefix + "styled/click" + (updates ? "_updates" : "") + (pressure ? "_pressure" : "");
            gUpdates0 = (updates != 0);
            Styled t(id, entry, ds, styled(1., 9.));
            gUpdates0 = false;
            check(t.down(103.2, 52.) == kOfxStatOK, id, "penDown on point0 is trapped");
            if (pressure) {
                t.motion(103.2, 52.);
            }
            check(gSetCalls.empty(), id, "nothing set before pen up");
            t.up(103.2, 52.);
            check(gSetCalls.size() == 1 && gSetCalls[0].i == 0 && gSetCalls[0].p.x == 103. && gSetCalls[0].p.y == 52. &&
                  gSetCalls[0].firstChange && gSetCalls[0].dragEnd, id, "one call at pen up: the rounded click, a first change and the drag end");
            check(t.value("point0", 0) == 103. && t.value("point0", 1) == 52., id, "the point is at the click");
            check(has(t.draw(), ds ? "draw Polygon (112,52)" : "GL_POLYGON (112,52)"), id, "and drawn there");
        }
    }
    {
        const std::string id = prefix + "styled/click_at_value";
        Styled t(id, entry, ds, styled(1., 9.));
        check(t.down(100.2, 49.9) == kOfxStatOK, id, "penDown on point0 is trapped");
        t.up(100.2, 49.9);
        check(gSetCalls.empty() && t.writes() == 0, id, "a click at its rounded value sets nothing");
    }
    {
        const std::string id = prefix + "styled/drag_updates";
        gUpdates0 = true;
        Styled t(id, entry, ds, styled(1., 9.));
        gUpdates0 = false;
        check(t.down(97., 48.) == kOfxStatOK, id, "penDown on point0 is trapped");
        t.motion(110., 70.);
        check(gSetCalls.size() == 1 && gSetCalls[0].p.x == 110. && gSetCalls[0].p.y == 70. && gSetCalls[0].firstChange && !gSetCalls[0].dragEnd,
              id, "the motion: the pen, a first change");
        t.up(111., 70.);
        check(gSetCalls.size() == 2 && gSetCalls[1].p.x == 111. && gSetCalls[1].p.y == 70. && !gSetCalls[1].firstChange && gSetCalls[1].dragEnd,
              id, "pen up: the pen, the drag end");
    }
}

// A styled point with a drawInside rectangle (G'MIC-Qt's image): outside it (point0 at (100, 50),
// left of x = 120), drawn at its position clamped into it, as G'MIC-Qt's
// keypointToVisiblePointInWidget, and drawn as G'MIC-Qt's keypoints whose centre is outside the
// image: a disk darker by 1/1.5, and a black dotted 2-pixel edge at the point's opacity (OpenGL: a
// stippled line loop of 64 vertices, then the stipple disabled and the line width restored;
// DrawSuite: its ellipse primitive with the dot pattern), without the halo.
void
testStyledOutside(OfxPluginEntryPoint* entry,
                  bool ds)
{
    const std::string id = std::string(ds ? "drawsuite/" : "opengl/") + "draw_inside/outside";
    OFX::PointsInteractStyle s = styled(0.5, 9.);
    s.drawInside = OfxRectD{120., 0., 300., 200.};
    Styled t(id, entry, ds, s);
    const std::string log = t.draw();
    const std::string disk = lineStarting(log, ds ? "draw Polygon (129,50)" : "GL_POLYGON (129,50)");
    check(has(log, ( std::string(ds ? "setColour 0.666667 0 0 0.5\n" : "glColor4f 0.666667 0 0 0.5\n") + disk ).c_str()),
          id, "a darker disk at the nearest point of drawInside, at the opacity");
    check(!has(log, "(109,50)"), id, "not at its value");
    if (ds) {
        check(has(log, (disk + "\nsetColour 0 0 0 0.5\nsetLineWidth 2\nsetLineStipple 1\ndraw Ellipse (111,41) (129,59)\n").c_str()),
              id, "then its edge, a black dotted ellipse 2 pixels wide");
        check(!has(log, "setColour 0 0 0 0.4375"), id, "no halo");
    } else {
        const std::string loop = lineStarting(log, "GL_LINE_LOOP (129,50)");
        check(has( log, (disk + "\nglColor4f 0 0 0 0.5\nglLineWidth 2\nglEnable GL_LINE_STIPPLE\nglLineStipple 2 0x4924\n" +
                         loop + "\nglDisable GL_LINE_STIPPLE\nglLineWidth 1.5\n").c_str() ),
              id, "then its edge, a black stippled line loop 2 pixels wide, then the stipple and the width restored");
        check(vertexCount(loop) == 64, id, "of 64 vertices");
        check(!has(log, "GL_TRIANGLE_STRIP"), id, "no halo");
    }
}

// A styled point whose position is not finite is neither drawn nor picked, with or without
// drawInside (G'MIC-Qt's paintKeypoints and keypointUnderMouse skip the NaN keypoints).
void
testStyledNaN(OfxPluginEntryPoint* entry,
              bool ds)
{
    const std::string prefix = ds ? "drawsuite/" : "opengl/";
    for (int inside = 0; inside < 2; ++inside) {
        const std::string id = prefix + "styled/nan" + (inside ? "_draw_inside" : "");
        OFX::PointsInteractStyle s = styled(1., 9.);
        if (inside) {
            s.drawInside = OfxRectD{0., 0., 300., 200.};
        }
        Styled t(id, entry, ds, s);
        t.setValue("point0", std::numeric_limits<double>::quiet_NaN(), 50.);
        const std::string log = t.draw();
        check(!has(log, "nan") && !has(log, "(9,50)") && !has(log, ds ? "setColour 1 0 0" : "glColor4f 1 0 0"), id, "not drawn");
        check(t.down(0., 50.) == kOfxStatReplyDefault && t.down(9., 50.) == kOfxStatReplyDefault, id, "not picked");
    }
}

// drawInside: inside it or on its edge, a styled point is drawn at its value, with the halo; an
// empty, NaN or inverted rectangle is none; outside it, the point is picked at the nearest point of the
// rectangle, not at its value; dragged out of it, the point is drawn pinned at its edge, dotted,
// while its value follows the pen (G'MIC-Qt's mouseMoveEvent sets the keypoint to the pen, and
// paintKeypoints draws it at keypointToVisiblePointInWidget), and back inside, under the pen
// again, with the halo.
void
testStyledDrawInside(OfxPluginEntryPoint* entry,
                     bool ds)
{
    const std::string prefix = ds ? "drawsuite/" : "opengl/";
    const char* const halo = ds ? "setColour 0 0 0 0.4375" : "GL_TRIANGLE_STRIP";
    const char* const edge = ds ? "setLineStipple 1" : "glEnable GL_LINE_STIPPLE";
    const double nan = std::numeric_limits<double>::quiet_NaN();
    struct Rect
    {
        OfxRectD r;
        const char* name;
    };
    const Rect inside[] = {
        { OfxRectD{0., 0., 300., 200.}, "inside" },
        { OfxRectD{100., 50., 300., 200.}, "on_edge" },
        { OfxRectD{120., 0., 120., 200.}, "empty" },
        { OfxRectD{120., 0., 300., nan}, "nan" },
        { OfxRectD{300., 0., 120., 200.}, "inverted" },
    };
    for (const Rect& k : inside) {
        const std::string id = prefix + "draw_inside/" + k.name;
        OFX::PointsInteractStyle s = styled(0.5, 9.);
        s.drawInside = k.r;
        Styled t(id, entry, ds, s);
        const std::string log = t.draw();
        check(has(log, ds ? "setColour 1 0 0 0.5\ndraw Polygon (109,50)" : "glColor4f 1 0 0 0.5\nGL_POLYGON (109,50)"), id, "at its value, in its colour");
        check(has(log, halo) && !has(log, edge), id, "with the halo, not dotted");
    }
    OFX::PointsInteractStyle s = styled(1., 9.);
    s.drawInside = OfxRectD{120., 0., 300., 200.};
    const char* const haloOpaque = ds ? "setColour 0 0 0 0.875" : "GL_TRIANGLE_STRIP"; // the halo at opacity 1
    {
        const std::string id = prefix + "draw_inside/pick";
        Styled t(id, entry, ds, s);
        check(t.down(101., 50.) == kOfxStatReplyDefault, id, "not picked at its value");
        check(t.down(121., 50.) == kOfxStatOK, id, "picked at the nearest point of drawInside");
    }
    for (int updates = 0; updates < 2; ++updates) {
        const std::string id = prefix + "draw_inside/drag" + (updates ? "_updates" : "");
        gUpdates0 = (updates != 0);
        Styled t(id, entry, ds, s);
        gUpdates0 = false;
        check(t.down(121., 50.) == kOfxStatOK, id, "penDown on point0 is trapped");
        t.motion(350., 60.);
        std::string log = t.draw();
        check(has(log, ds ? "draw Polygon (309,60)" : "GL_POLYGON (309,60)") && has(log, edge) && !has(log, haloOpaque), id,
              "dragged outside: pinned at the edge of drawInside, dotted");
        check(updates ? (t.value("point0", 0) == 350. && t.value("point0", 1) == 60.) : (t.writes() == 0), id,
              updates ? "its value is the pen" : "nothing set before pen up");
        t.motion(250., -40.);
        log = t.draw();
        check(has(log, ds ? "draw Polygon (259,0)" : "GL_POLYGON (259,0)") && has(log, edge), id, "pinned in y too");
        t.motion(250., 60.);
        log = t.draw();
        check(has(log, ds ? "draw Polygon (259,60)" : "GL_POLYGON (259,60)") && has(log, haloOpaque) && !has(log, edge), id,
              "back inside: under the pen, with the halo");
        t.motion(400., 70.);
        t.up(400., 70.);
        check(t.value("point0", 0) == 400. && t.value("point0", 1) == 70., id, "set to the pen outside drawInside, unclamped");
        log = t.draw();
        check(has(log, ds ? "draw Polygon (309,70)" : "GL_POLYGON (309,70)") && has(log, edge), id, "then drawn pinned at its edge, dotted");
    }
}
// An unstyled point keeps its drawing and pen, whatever the other fields of its style: drawn as with
// the default style (the golden logs), its drag keeps the offset of the pick, a click sets nothing
// (whether it updates while dragging or not), and drawInside is ignored.
void
testUnstyled(OfxPluginEntryPoint* entry,
             bool ds)
{
    const std::string prefix = ds ? "drawsuite/" : "opengl/";
    OFX::PointsInteractStyle s;
    s.opacity = 0.5;
    s.radius = 9.;
    s.keepOpacityWhileDragged = true;
    s.drawInside = OfxRectD{120., 0., 300., 200.};
    {
        const std::string id = prefix + "unstyled/draw";
        std::string log0;
        {
            Session d(id, entry, ds);
            log0 = d.draw();
        }
        Styled t(id, entry, ds, s);
        checkLog(id, t.draw(), log0.c_str());
        check(t.down(121., 50.) == kOfxStatReplyDefault, id, "not picked in drawInside");
    }
    {
        const std::string id = prefix + "unstyled/drag";
        Styled t(id, entry, ds, s);
        check(t.down(101., 50.) == kOfxStatOK, id, "penDown on point0 is trapped");
        t.motion(106., 52.);
        check(has(t.draw(), ds ? "draw Rectangle (102.5,49.5) (107.5,54.5)" : "GL_POINTS (105,52)"), id, "drawn with the offset of the pick");
        t.up(106., 52.);
        check(gSetCalls.size() == 1 && gSetCalls[0].p.x == 105. && gSetCalls[0].p.y == 52. && gSetCalls[0].firstChange && gSetCalls[0].dragEnd,
              id, "set once, with the offset of the pick");
    }
    for (int updates = 0; updates < 2; ++updates) {
        const std::string id = prefix + "unstyled/click" + (updates ? "_updates" : "");
        gUpdates0 = (updates != 0);
        Styled t(id, entry, ds, s);
        gUpdates0 = false;
        check(t.down(103., 52.) == kOfxStatOK, id, "penDown on point0 is trapped");
        t.motion(103., 52.);
        t.up(103., 52.);
        check(gSetCalls.empty() && t.writes() == 0, id, "a click sets nothing");
    }
}
// pointTime(): point1 (animated, at (200 + 10 t, 80 + 5 t) at time t) read at 0.4 when the viewer is
// at 0: drawn and picked at (204, 82), not at (200, 80), and dragged from there; a drag that ends
// at its rounded value there sets nothing. setPointValue() gets pointTime, and the point set there
// (TestPoints sets point1 as a key at that time) stays where the pen left it; isPointShown() and
// pointStyle() get the viewer's time.
void
testPointTime(OfxPluginEntryPoint* entry,
              bool ds)
{
    const std::string prefix = ds ? "drawsuite/" : "opengl/";
    gPoint1TimeOffset = 0.4;
    {
        const std::string id = prefix + "point_time/draw";
        Session t(id, entry, ds);
        const std::string log = t.draw();
        check(has(log, ds ? "draw Rectangle (200.5,78.5) (207.5,85.5)" : "GL_POINTS (204,82)\n"), id, "drawn at its value at pointTime");
        check(!has(log, ds ? "draw Rectangle (196.5,76.5)" : "GL_POINTS (200,80)\n"), id, "not at its value at the viewer's time");
        check(!gShownTimes.empty() && std::all_of(gShownTimes.begin(), gShownTimes.end(), [](double x) { return x == 0.; }), id,
              "isPointShown() gets the viewer's time");
        check(!gStyleTimes.empty() && std::all_of(gStyleTimes.begin(), gStyleTimes.end(), [](double x) { return x == 0.; }), id,
              "pointStyle() gets the viewer's time");
    }
    for (int updates = 0; updates < 2; ++updates) {
        // with update while dragging: set at the motion, then the drag end at pen up
        const std::string id = prefix + "point_time/drag" + (updates ? "_updates" : "");
        gUpdates1 = (updates != 0);
        Session t(id, entry, ds);
        gUpdates1 = false;
        check(t.down(211., 86.) == kOfxStatOK, id, "picked at its value at pointTime");
        t.motion(212., 86.);
        t.up(212., 86.);
        check(gSetCalls.size() == (updates ? 2u : 1u) && gSetCalls[0].i == 1 && gSetCalls[0].p.x == 205. && gSetCalls[0].p.y == 82., id,
              "dragged from its value at pointTime");
        check(!gSetCalls.empty() && std::all_of(gSetCalls.begin(), gSetCalls.end(), [](const SetCall& c) { return c.time == 0.4; }), id,
              "set at pointTime");
        check(!gShownTimes.empty() && std::all_of(gShownTimes.begin(), gShownTimes.end(), [](double x) { return x == 0.; }), id,
              "isPointShown() gets the viewer's time");
        check(!gStyleTimes.empty() && std::all_of(gStyleTimes.begin(), gStyleTimes.end(), [](double x) { return x == 0.; }), id,
              "pointStyle() gets the viewer's time");
        check(has(t.draw(), ds ? "draw Rectangle (201.5,78.5) (208.5,85.5)" : "GL_POINTS (205,82)\n"), id,
              "then drawn where it was set (written at pointTime, it doesn't snap back)");
    }
    {
        const std::string id = prefix + "point_time/unchanged";
        Session t(id, entry, ds);
        check(t.down(211., 86.) == kOfxStatOK, id, "picked at its value at pointTime");
        t.motion(211.2, 86.);
        t.up(211.2, 86.);
        check(gSetCalls.empty() && t.writes() == 0, id, "a drag back to its rounded value at pointTime sets nothing");
    }
    for (int hide = 0; hide < 2; ++hide) {
        // an abandoned drag delivers its end at pointTime: loseFocus, or point1 hidden before pen up
        const std::string id = prefix + (hide ? "point_time/hidden_end" : "point_time/lose_focus");
        gUpdates1 = true;
        Session t(id, entry, ds);
        gUpdates1 = false;
        check(t.down(211., 86.) == kOfxStatOK, id, "picked at its value at pointTime");
        t.motion(215., 86.);
        if (hide) {
            gHide1 = true;
            t.up(215., 86.);
            gHide1 = false;
        } else {
            t.loseFocus();
        }
        check(gSetCalls.size() == 2 && gSetCalls.back().dragEnd && gSetCalls.back().time == 0.4, id,
              "the drag end, at pointTime");
    }
    gPoint1TimeOffset = 0.;
}

// The log of a V2 draw of a TransformInteract (entry, registered as V2) with the old param names,
// at time 0, where Center is keyed at 0 and 10 and moves by (1, 0) per unit of time, and Translate
// is keyed at 5 and 10 and moves by (0, 1): the drawn point, Center + Translate, is at
// (106 + t, 104 + t).
std::string
transformDraw(const char* id,
              OfxPluginEntryPoint* entry)
{
    SxMock::Host host;
    SxMock::currentHost() = &host;
    SxMock::Effect mock(&host);
    SxMock::Interact interact(mock);
    SxMock::Param& translate = mock.addParam(kParamTransformTranslateOld, kOfxParamTypeDouble2D, V{6., 4.});
    translate.keys = V{5., 10.};
    translate.rate = V{0., 1.};
    mock.addParam(kParamTransformRotateOld, kOfxParamTypeDouble, V{0.});
    mock.addParam(kParamTransformScaleOld, kOfxParamTypeDouble2D, V{1., 1.});
    mock.addParam(kParamTransformScaleUniformOld, kOfxParamTypeBoolean, V{0.});
    mock.addParam(kParamTransformSkewXOld, kOfxParamTypeDouble, V{0.});
    mock.addParam(kParamTransformSkewYOld, kOfxParamTypeDouble, V{0.});
    mock.addParam(kParamTransformSkewOrderOld, kOfxParamTypeChoice, V{0.});
    SxMock::Param& center = mock.addParam(kParamTransformCenterOld, kOfxParamTypeDouble2D, V{100., 100.});
    center.keys = V{0., 10.};
    center.rate = V{1., 0.};
    mock.addParam(kParamTransformInteractiveOld, kOfxParamTypeBoolean, V{0.});
    mock.addParam(kParamTransformInteractOpen, kOfxParamTypeBoolean, V{1.});
    gLog.clear();
    {
        TestEffect effect( mock.handle() );
        const bool created = ( entry(kOfxActionCreateInstance, interact.handle(), NULL, NULL) == kOfxStatOK );
        check(created, id, "the interact is created");
        if (created) {
            SxMock::Props in;
            in.d[kOfxPropTime] = { 0. };
            in.d[kOfxImageEffectPropRenderScale] = { 1., 1. };
            in.d[kOfxInteractPropPixelScale] = { 1., 1. };
            in.d[kOfxInteractPropBackgroundColour] = { 0., 0., 0. };
            in.p[kOfxInteractPropDrawContext] = { (void*)&gDrawContext };
            check(entry(kOfxInteractActionDraw, interact.handle(), in.handle(), NULL) == kOfxStatOK, id, "the draw action is trapped (it drew)");
            entry(kOfxActionDestroyInstance, interact.handle(), NULL, NULL);
        }
    }
    SxMock::currentHost() = NULL;

    return gLog;
}

// TransformInteract's motion path: the curve of its point (its first LineStrip, after the keys
// drawn as Polygons), 8 steps between two key times. With a center that is not a pivot (GodRays,
// where a drag animates Center), the key times are Translate's and Center's, each once: 0, 5 and 10.
// With a pivot (Transform, where a drag animates Translate), Translate's only: 5 and 10.
void
testTransformPath()
{
    struct Case
    {
        const char* id;
        OFX::EffectOverlayDescriptorV2* desc;
        int keys;
        const char* first;
    };
    OFX::TransformOverlayDescriptorOldParamsCenterNotPivotV2 centerNotPivot;
    OFX::TransformOverlayDescriptorOldParamsV2 pivot;
    const Case cases[] = {
        { "transform/path/center_not_pivot", &centerNotPivot, 3, " (106,104) " },
        { "transform/path/pivot", &pivot, 2, " (111,109) " },
    };
    for (const Case& c : cases) {
        c.desc->setRegisteredAsV2(true);
        OFX::Private::setOverlayInteractV2( c.desc->getMainEntry() );
        const std::string log = transformDraw( c.id, c.desc->getMainEntry() );
        const std::string path = lineStarting(log, "draw LineStrip");
        const std::string keys = log.substr( 0, log.find("draw LineStrip") );
        const int failures = gFailures;
        check(count(keys, "draw Polygon") == c.keys, c.id, "a key point per key time");
        check(vertexCount(path) == 1 + 8 * (c.keys - 1), c.id, "8 steps between two key times");
        check(path.find(c.first) == std::strlen("draw LineStrip") && has(path + '\n', " (116,114)\n"), c.id,
              "the path goes from the first key time to 10, at Center + Translate");
        if (gFailures != failures) {
            std::printf("%s", log.c_str());
        }
    }
}
} // namespace

int
main()
{
    SxMock::install();
    installDrawSuite();

#ifndef _WIN32
    testDefault(TestPointsDescriptorV1().getMainEntry(), false, kGLHovered, kGLDragged);
    testStyledDraw(TestPointsDescriptorV1().getMainEntry(), false);
    testStyledRadius(TestPointsDescriptorV1().getMainEntry(), false);
    testStyledPick(TestPointsDescriptorV1().getMainEntry(), false);
    testStyledDrag(TestPointsDescriptorV1().getMainEntry(), false);
    testStyledClick(TestPointsDescriptorV1().getMainEntry(), false);
    testStyledOutside(TestPointsDescriptorV1().getMainEntry(), false);
    testStyledDrawInside(TestPointsDescriptorV1().getMainEntry(), false);
    testStyledNaN(TestPointsDescriptorV1().getMainEntry(), false);
    testUnstyled(TestPointsDescriptorV1().getMainEntry(), false);
    testPointTime(TestPointsDescriptorV1().getMainEntry(), false);
#endif
    {
        // registered as V2: the instances draw with the DrawSuite, and the dispatcher calls draw()
        // as a V2 draw
        TestPointsDescriptorV2 desc;
        desc.setRegisteredAsV2(true);
        OFX::Private::setOverlayInteractV2( desc.getMainEntry() );
        testDefault(desc.getMainEntry(), true, kDSHovered, kDSDragged);
        testStyledDraw(desc.getMainEntry(), true);
        testStyledRadius(desc.getMainEntry(), true);
        testStyledPick(desc.getMainEntry(), true);
        testStyledDrag(desc.getMainEntry(), true);
        testStyledClick(desc.getMainEntry(), true);
        testStyledOutside(desc.getMainEntry(), true);
        testStyledDrawInside(desc.getMainEntry(), true);
        testStyledNaN(desc.getMainEntry(), true);
        testUnstyled(desc.getMainEntry(), true);
        testPointTime(desc.getMainEntry(), true);
    }
    testTransformPath();

    std::printf("points draw: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
