// functional_points_draw: what PointsInteract (ofxsPositionInteract.h) draws, recorded call by call,
// on the fake host of common/MockHost.h.
//
// What it checks: the OpenGL calls of a V1 draw and the DrawSuite calls of a V2 draw of two points
// (one with a trajectory), hovered and dragged, are exactly the recorded ones (the golden logs below,
// recorded before PointsInteract had styles), so that a change of the drawing code can't change what
// the existing plug-ins draw. The trajectory is a straight line (point1 moves at a constant rate):
// the logs check its calls and vertices, not the shape of a curve.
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
#include <cstdarg>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "MockHost.h"

#include "ofxsPositionInteract.h"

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
        p.push_back( OFX::PointsInteractPoint("point1") );
        p.back().size = 7.;

        return p;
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
} // namespace

int
main()
{
    SxMock::install();
    installDrawSuite();

#ifndef _WIN32
    testDefault(TestPointsDescriptorV1().getMainEntry(), false, kGLHovered, kGLDragged);
#endif
    {
        // registered as V2: the instances draw with the DrawSuite, and the dispatcher calls draw()
        // as a V2 draw
        TestPointsDescriptorV2 desc;
        desc.setRegisteredAsV2(true);
        OFX::Private::setOverlayInteractV2( desc.getMainEntry() );
        testDefault(desc.getMainEntry(), true, kDSHovered, kDSDragged);
    }

    std::printf("points draw: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
