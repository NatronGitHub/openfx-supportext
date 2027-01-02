// Other repositories' tests may include this header by path: a rename or an API change needs those updated at the
// next SupportExt bump.
// A minimal fake OFX host for the test programs that run SupportExt code (sx_test_program() in
// SxTest.cmake): property sets, params that record their writes, image effects with
// clips, interacts, and the transforms a host attaches to images. It installs its suites in the Support library's globals
// (OFX::Private::gPropSuite and the others, ofxsSupportPrivate.h), as openfx's own
// Support/tests/SupportLibraryTest.cpp does, so that the real Support wrappers (OFX::ImageEffect,
// OFX::Double2DParam, OFX::Image, the interact entry points) run on it. Only what these tests use
// is implemented; a missing property is kOfxStatErrUnknown, as a host that doesn't have it.
#ifndef SX_TEST_MOCKHOST_H
#define SX_TEST_MOCKHOST_H

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "ofxCore.h"
#include "ofxImageEffect.h"
#include "ofxInteract.h"
#include "ofxMultiThread.h"
#include "ofxParam.h"
#include "ofxProperty.h"
#include "ofxsSupportPrivate.h"
#include "nuke/fnOfxExtensions.h" // kFnOfxPropMatrix2D

// the Support library's host description (ofxsImageEffect.cpp), which a load action fills: the
// fake host is described by the defaults (no host name, no extension), as openfx's
// Support/tests/functional/DrawContextOpenGLTest.cpp does
namespace OFX {
extern bool gHostDescriptionHasInit;
}

namespace SxMock {

/// A property set: one map per property type, as the OFX property suite has.
struct Props
{
    std::map<std::string, std::vector<int> > i;
    std::map<std::string, std::vector<double> > d;
    std::map<std::string, std::vector<std::string> > s;
    std::map<std::string, std::vector<void*> > p;

    OfxPropertySetHandle handle() { return reinterpret_cast<OfxPropertySetHandle>(this); }
};

inline Props*
props(OfxPropertySetHandle h)
{
    return reinterpret_cast<Props*>(h);
}

template <class M, class T>
OfxStatus
getProp(const M& m, const char* name, int index, T* v)
{
    typename M::const_iterator it = m.find(name);
    if ( (it == m.end()) || (index < 0) || ( index >= (int)it->second.size() ) ) {
        return kOfxStatErrUnknown;
    }
    *v = it->second[index];

    return kOfxStatOK;
}

template <class M, class T>
OfxStatus
setProp(M& m, const char* name, int index, const T& v)
{
    if (index < 0) {
        return kOfxStatErrBadIndex;
    }
    std::vector<T>& vec = m[name];
    if ( index >= (int)vec.size() ) {
        vec.resize(index + 1);
    }
    vec[index] = v;

    return kOfxStatOK;
}

inline OfxStatus propSetPointer(OfxPropertySetHandle h, const char* n, int i, void* v) { return setProp(props(h)->p, n, i, v); }
inline OfxStatus propSetString(OfxPropertySetHandle h, const char* n, int i, const char* v) { return setProp(props(h)->s, n, i, std::string(v ? v : "")); }
inline OfxStatus propSetDouble(OfxPropertySetHandle h, const char* n, int i, double v) { return setProp(props(h)->d, n, i, v); }
// the int properties that the host refuses, as one that doesn't know them (none by default)
inline std::set<std::string>&
refusedIntProperties()
{
    static std::set<std::string> names;

    return names;
}

inline OfxStatus
propSetInt(OfxPropertySetHandle h, const char* n, int i, int v)
{
    return refusedIntProperties().count(n) ? kOfxStatErrUnknown : setProp(props(h)->i, n, i, v);
}

// The N setters set every value: the property then has c values (a variable-dimension property, such as a
// Choice param's options, can shrink, to 0 with ChoiceParam::resetOptions())
inline OfxStatus
propSetPointerN(OfxPropertySetHandle h, const char* n, int c, void* const* v)
{
    props(h)->p[n].resize( (std::max)(c, 0) );
    for (int k = 0; k < c; ++k) {
        propSetPointer(h, n, k, v[k]);
    }

    return kOfxStatOK;
}

inline OfxStatus
propSetStringN(OfxPropertySetHandle h, const char* n, int c, const char* const* v)
{
    props(h)->s[n].resize( (std::max)(c, 0) );
    for (int k = 0; k < c; ++k) {
        propSetString(h, n, k, v[k]);
    }

    return kOfxStatOK;
}

inline OfxStatus
propSetDoubleN(OfxPropertySetHandle h, const char* n, int c, const double* v)
{
    props(h)->d[n].resize( (std::max)(c, 0) );
    for (int k = 0; k < c; ++k) {
        propSetDouble(h, n, k, v[k]);
    }

    return kOfxStatOK;
}

inline OfxStatus
propSetIntN(OfxPropertySetHandle h, const char* n, int c, const int* v)
{
    props(h)->i[n].resize( (std::max)(c, 0) );
    for (int k = 0; k < c; ++k) {
        propSetInt(h, n, k, v[k]);
    }

    return kOfxStatOK;
}

inline OfxStatus propGetPointer(OfxPropertySetHandle h, const char* n, int i, void** v) { return getProp(props(h)->p, n, i, v); }
inline OfxStatus
propGetString(OfxPropertySetHandle h, const char* n, int i, const char** v)
{
    const std::map<std::string, std::vector<std::string> >& m = props(h)->s;
    std::map<std::string, std::vector<std::string> >::const_iterator it = m.find(n);
    if ( (it == m.end()) || (i < 0) || ( i >= (int)it->second.size() ) ) {
        return kOfxStatErrUnknown;
    }
    *v = it->second[i].c_str();

    return kOfxStatOK;
}

inline OfxStatus propGetDouble(OfxPropertySetHandle h, const char* n, int i, double* v) { return getProp(props(h)->d, n, i, v); }
inline OfxStatus propGetInt(OfxPropertySetHandle h, const char* n, int i, int* v) { return getProp(props(h)->i, n, i, v); }
inline OfxStatus
propGetPointerN(OfxPropertySetHandle h, const char* n, int c, void** v)
{
    for (int k = 0; k < c; ++k) {
        const OfxStatus st = propGetPointer(h, n, k, v + k);
        if (st != kOfxStatOK) {
            return st;
        }
    }

    return kOfxStatOK;
}

inline OfxStatus
propGetStringN(OfxPropertySetHandle h, const char* n, int c, const char** v)
{
    for (int k = 0; k < c; ++k) {
        const OfxStatus st = propGetString(h, n, k, v + k);
        if (st != kOfxStatOK) {
            return st;
        }
    }

    return kOfxStatOK;
}

inline OfxStatus
propGetDoubleN(OfxPropertySetHandle h, const char* n, int c, double* v)
{
    for (int k = 0; k < c; ++k) {
        const OfxStatus st = propGetDouble(h, n, k, v + k);
        if (st != kOfxStatOK) {
            return st;
        }
    }

    return kOfxStatOK;
}

inline OfxStatus
propGetIntN(OfxPropertySetHandle h, const char* n, int c, int* v)
{
    for (int k = 0; k < c; ++k) {
        const OfxStatus st = propGetInt(h, n, k, v + k);
        if (st != kOfxStatOK) {
            return st;
        }
    }

    return kOfxStatOK;
}

inline OfxStatus
propReset(OfxPropertySetHandle h, const char* n)
{
    Props* q = props(h);
    q->i.erase(n);
    q->d.erase(n);
    q->s.erase(n);
    q->p.erase(n);

    return kOfxStatOK;
}

inline OfxStatus
propGetDimension(OfxPropertySetHandle h, const char* n, int* count)
{
    const Props* q = props(h);
    if ( q->i.count(n) ) {
        *count = (int)q->i.find(n)->second.size();
    } else if ( q->d.count(n) ) {
        *count = (int)q->d.find(n)->second.size();
    } else if ( q->s.count(n) ) {
        *count = (int)q->s.find(n)->second.size();
    } else if ( q->p.count(n) ) {
        *count = (int)q->p.find(n)->second.size();
    } else {
        *count = 0;

        return kOfxStatErrUnknown;
    }

    return kOfxStatOK;
}

/// One write of a param value (paramSetValue or paramSetValueAtTime).
struct Write
{
    std::string param;
    std::vector<double> value; // the components (a Boolean or a Choice as 0, 1...)
    bool atTime = false; // written by paramSetValueAtTime (at time), else by paramSetValue
    double time = 0.;
    bool inEditBlock = false; // written between a paramEditBegin and its paramEditEnd
};

/// A param instance: its type (kOfxParamTypeDouble2D...), its value and its properties. Its value at time t is
/// value + rate * t, per dimension (rate empty: constant), so a param animates linearly: paramGetValue reads time 0,
/// paramGetValueAtTime reads time t, and paramSetValue and paramSetValueAtTime both write value, whatever the time.
/// keys are only the times that paramGetNumKeys and paramGetKeyTime report. Every write is appended to the host's log.
struct Param
{
    std::string name;
    std::string type;
    std::vector<double> value;
    std::string str; // a String param's value
    std::vector<double> keys; // its key times, in increasing order
    std::vector<double> rate; // per unit of time, added to the value at times other than 0 (empty: constant; the integer
                              // types, Boolean and Choice too, truncate the sum)
    Props props;
};

struct Host;

/// A param set: the params of an effect instance, by name.
struct ParamSet
{
    Host* host;
    Props props;
    std::map<std::string, std::unique_ptr<Param> > params;
};

/// The host: the log of the param writes and of the edit blocks, the redraw requests.
struct Host
{
    std::vector<Write> writes;
    // the number of next param writes that the host refuses (kOfxStatFailed, which the Support
    // wrappers throw as OFX::Exception::Suite): they change nothing and are not logged
    int refusedWrites = 0;
    int editBlocksBegun = 0;
    int editBlocksEnded = 0;
    int redraws = 0;
};

inline Host*&
currentHost()
{
    static Host* host = NULL;

    return host;
}

inline int
dimension(const std::string& type)
{
    if (type == kOfxParamTypeDouble2D || type == kOfxParamTypeInteger2D) {
        return 2;
    }
    if (type == kOfxParamTypeDouble3D || type == kOfxParamTypeInteger3D || type == kOfxParamTypeRGB) {
        return 3;
    }
    if (type == kOfxParamTypeRGBA) {
        return 4;
    }
    if (type == kOfxParamTypeDouble || type == kOfxParamTypeInteger || type == kOfxParamTypeBoolean ||
        type == kOfxParamTypeChoice) {
        return 1;
    }

    return 0; // String (str), PushButton, Group, Page
}

inline bool
isIntType(const std::string& type)
{
    return type == kOfxParamTypeInteger || type == kOfxParamTypeBoolean || type == kOfxParamTypeChoice ||
           type == kOfxParamTypeInteger2D || type == kOfxParamTypeInteger3D;
}

inline Param*
param(OfxParamHandle h)
{
    return reinterpret_cast<Param*>(h);
}

// the value of p at time into the pointers of ap (paramGetValue's variadic arguments)
inline OfxStatus
getValueV(Param* p, double time, va_list ap)
{
    if (p->type == kOfxParamTypeString) {
        *va_arg(ap, const char**) = p->str.c_str();

        return kOfxStatOK;
    }
    const int n = dimension(p->type);
    if (n == 0) {
        return kOfxStatErrBadHandle;
    }
    for (int k = 0; k < n; ++k) {
        const double v = p->value[k] + ( (k < (int)p->rate.size()) ? p->rate[k] * time : 0. );
        if ( isIntType(p->type) ) {
            *va_arg(ap, int*) = (int)v;
        } else {
            *va_arg(ap, double*) = v;
        }
    }

    return kOfxStatOK;
}

// set p from the values of ap (paramSetValue's variadic arguments), and log the write (with its time if atTime:
// paramSetValueAtTime's)
inline OfxStatus
setValueV(Param* p, va_list ap, bool atTime = false, double time = 0.)
{
    if ( currentHost() && (currentHost()->refusedWrites > 0) ) {
        --currentHost()->refusedWrites;

        return kOfxStatFailed;
    }
    Write w;
    w.param = p->name;
    w.atTime = atTime;
    w.time = time;
    w.inEditBlock = currentHost() && (currentHost()->editBlocksBegun > currentHost()->editBlocksEnded);
    if (p->type == kOfxParamTypeString) {
        p->str = va_arg(ap, const char*);
    } else {
        const int n = dimension(p->type);
        if (n == 0) {
            return kOfxStatErrBadHandle;
        }
        for (int k = 0; k < n; ++k) {
            p->value[k] = isIntType(p->type) ? (double)va_arg(ap, int) : va_arg(ap, double);
        }
        w.value = p->value;
    }
    if ( currentHost() ) {
        currentHost()->writes.push_back(w);
    }

    return kOfxStatOK;
}

inline OfxStatus
paramGetHandle(OfxParamSetHandle paramSet, const char* name, OfxParamHandle* h, OfxPropertySetHandle* propHandle)
{
    ParamSet* ps = reinterpret_cast<ParamSet*>(paramSet);
    std::map<std::string, std::unique_ptr<Param> >::iterator it = ps->params.find(name);
    if ( it == ps->params.end() ) {
        return kOfxStatErrUnknown;
    }
    *h = reinterpret_cast<OfxParamHandle>( it->second.get() );
    if (propHandle) {
        *propHandle = it->second->props.handle();
    }

    return kOfxStatOK;
}

inline OfxStatus
paramSetGetPropertySet(OfxParamSetHandle paramSet, OfxPropertySetHandle* propHandle)
{
    *propHandle = reinterpret_cast<ParamSet*>(paramSet)->props.handle();

    return kOfxStatOK;
}

inline OfxStatus
paramGetPropertySet(OfxParamHandle h, OfxPropertySetHandle* propHandle)
{
    *propHandle = param(h)->props.handle();

    return kOfxStatOK;
}

inline OfxStatus
paramGetValue(OfxParamHandle h, ...)
{
    va_list ap;
    va_start(ap, h);
    const OfxStatus st = getValueV(param(h), 0., ap);
    va_end(ap);

    return st;
}

inline OfxStatus
paramGetValueAtTime(OfxParamHandle h, OfxTime time, ...)
{
    va_list ap;
    va_start(ap, time);
    const OfxStatus st = getValueV(param(h), time, ap);
    va_end(ap);

    return st;
}

inline OfxStatus
paramSetValue(OfxParamHandle h, ...)
{
    va_list ap;
    va_start(ap, h);
    const OfxStatus st = setValueV(param(h), ap);
    va_end(ap);

    return st;
}

inline OfxStatus
paramSetValueAtTime(OfxParamHandle h, OfxTime time, ...)
{
    va_list ap;
    va_start(ap, time);
    const OfxStatus st = setValueV(param(h), ap, true, time);
    va_end(ap);

    return st;
}

inline OfxStatus
paramGetNumKeys(OfxParamHandle h, unsigned int* n)
{
    *n = (unsigned int)param(h)->keys.size(); // none: no animation

    return kOfxStatOK;
}

inline OfxStatus
paramGetKeyTime(OfxParamHandle h, unsigned int nthKey, OfxTime* time)
{
    if ( nthKey >= param(h)->keys.size() ) {
        return kOfxStatErrBadIndex;
    }
    *time = param(h)->keys[nthKey];

    return kOfxStatOK;
}

inline OfxStatus
paramEditBegin(OfxParamSetHandle, const char*)
{
    if ( currentHost() ) {
        ++currentHost()->editBlocksBegun;
    }

    return kOfxStatOK;
}

inline OfxStatus
paramEditEnd(OfxParamSetHandle)
{
    if ( currentHost() ) {
        ++currentHost()->editBlocksEnded;
    }

    return kOfxStatOK;
}

/// An image effect instance: its properties, its params and its clips (only their properties).
struct Effect
{
    Props props;
    ParamSet params;
    std::map<std::string, std::unique_ptr<Props> > clips;

    explicit Effect(Host* host)
    {
        params.host = host;
        props.s[kOfxImageEffectPropContext] = { kOfxImageEffectContextFilter };
    }

    OfxImageEffectHandle handle() { return reinterpret_cast<OfxImageEffectHandle>(this); }

    /// Add a param of the given type, with its value (numeric components), enabled and not secret.
    Param& addParam(const std::string& name, const char* type, const std::vector<double>& value = std::vector<double>())
    {
        std::unique_ptr<Param>& p = params.params[name];
        p.reset(new Param);
        p->name = name;
        p->type = type;
        p->value = value;
        p->value.resize( dimension(type) );
        p->props.s[kOfxParamPropType] = { type };
        p->props.s[kOfxPropName] = { name };
        p->props.i[kOfxParamPropEnabled] = { 1 };
        p->props.i[kOfxParamPropSecret] = { 0 };
        if (std::string(type) == kOfxParamTypeChoice) {
            // known, but empty: a host reports the described options on the instance, this mock none unless a test
            // sets them (Transform3x3Plugin reads their number)
            p->props.s[kOfxParamPropChoiceOption];
        }
        if (dimension(type) > 0) {
            // no range limit
            p->props.d[kOfxParamPropMin] = std::vector<double>( dimension(type), -1e300 );
            p->props.d[kOfxParamPropMax] = std::vector<double>( dimension(type), 1e300 );
        }

        return *p;
    }

    Props& addClip(const std::string& name)
    {
        std::unique_ptr<Props>& c = clips[name];
        c.reset(new Props);
        c->s[kOfxPropName] = { name };
        c->s[kOfxImageEffectPropComponents] = { kOfxImageComponentRGBA };
        c->s[kOfxImageEffectPropPixelDepth] = { kOfxBitDepthFloat };
        c->d[kOfxImagePropPixelAspectRatio] = { 1. };
        c->i[kOfxImageClipPropConnected] = { 1 };

        return *c;
    }
};

inline Effect*
effect(OfxImageEffectHandle h)
{
    return reinterpret_cast<Effect*>(h);
}

inline OfxStatus
getPropertySet(OfxImageEffectHandle h, OfxPropertySetHandle* propHandle)
{
    *propHandle = effect(h)->props.handle();

    return kOfxStatOK;
}

inline OfxStatus
getParamSet(OfxImageEffectHandle h, OfxParamSetHandle* paramSet)
{
    *paramSet = reinterpret_cast<OfxParamSetHandle>(&effect(h)->params);

    return kOfxStatOK;
}

inline OfxStatus
clipGetHandle(OfxImageEffectHandle h, const char* name, OfxImageClipHandle* clip, OfxPropertySetHandle* propHandle)
{
    std::map<std::string, std::unique_ptr<Props> >::iterator it = effect(h)->clips.find(name);
    if ( it == effect(h)->clips.end() ) {
        return kOfxStatErrUnknown;
    }
    *clip = reinterpret_cast<OfxImageClipHandle>( it->second.get() );
    if (propHandle) {
        *propHandle = it->second->handle();
    }

    return kOfxStatOK;
}

inline OfxStatus
clipGetPropertySet(OfxImageClipHandle clip, OfxPropertySetHandle* propHandle)
{
    *propHandle = reinterpret_cast<Props*>(clip)->handle();

    return kOfxStatOK;
}

inline OfxStatus clipReleaseImage(OfxPropertySetHandle) { return kOfxStatOK; }

/// An interact instance: its properties, with the effect it belongs to.
struct Interact
{
    Props props;

    explicit Interact(Effect& e)
    {
        props.p[kOfxPropEffectInstance] = { (void*)e.handle() };
        props.d[kOfxInteractPropPixelScale] = { 1., 1. };
        props.s[kOfxInteractPropSlaveToParam]; // none yet (dimension 0)
    }

    OfxInteractHandle handle() { return reinterpret_cast<OfxInteractHandle>(this); }
};

inline OfxStatus
interactGetPropertySet(OfxInteractHandle h, OfxPropertySetHandle* propHandle)
{
    *propHandle = reinterpret_cast<Interact*>(h)->props.handle();

    return kOfxStatOK;
}

inline OfxStatus interactSwapBuffers(OfxInteractHandle) { return kOfxStatOK; }

inline OfxStatus
interactRedraw(OfxInteractHandle)
{
    if ( currentHost() ) {
        ++currentHost()->redraws;
    }

    return kOfxStatOK;
}

/// The host's suite fetch (OFX::Private::gHost, which OFX::fetchSuite uses): the suites that install() sets, in
/// their version 1, and no other. A test that needs another suite sets its own gHost after install().
inline const void*
fetchSuite(OfxPropertySetHandle /*host*/,
           const char* name,
           int version)
{
    if (version != 1) {
        return NULL;
    }
    if (std::strcmp(name, kOfxPropertySuite) == 0) {
        return OFX::Private::gPropSuite;
    }
    if (std::strcmp(name, kOfxParameterSuite) == 0) {
        return OFX::Private::gParamSuite;
    }
    if (std::strcmp(name, kOfxImageEffectSuite) == 0) {
        return OFX::Private::gEffectSuite;
    }
    if (std::strcmp(name, kOfxInteractSuite) == 0) {
        return OFX::Private::gInteractSuite;
    }

    return NULL;
}

/// Install the suites in the Support library's globals (once per program).
inline void
install()
{
    static OfxPropertySuiteV1 ps;
    std::memset( &ps, 0, sizeof(ps) );
    ps.propSetPointer = propSetPointer;
    ps.propSetString = propSetString;
    ps.propSetDouble = propSetDouble;
    ps.propSetInt = propSetInt;
    ps.propSetPointerN = propSetPointerN;
    ps.propSetStringN = propSetStringN;
    ps.propSetDoubleN = propSetDoubleN;
    ps.propSetIntN = propSetIntN;
    ps.propGetPointer = propGetPointer;
    ps.propGetString = propGetString;
    ps.propGetDouble = propGetDouble;
    ps.propGetInt = propGetInt;
    ps.propGetPointerN = propGetPointerN;
    ps.propGetStringN = propGetStringN;
    ps.propGetDoubleN = propGetDoubleN;
    ps.propGetIntN = propGetIntN;
    ps.propReset = propReset;
    ps.propGetDimension = propGetDimension;

    static OfxParameterSuiteV1 prs;
    std::memset( &prs, 0, sizeof(prs) );
    prs.paramGetHandle = paramGetHandle;
    prs.paramSetGetPropertySet = paramSetGetPropertySet;
    prs.paramGetPropertySet = paramGetPropertySet;
    prs.paramGetValue = paramGetValue;
    prs.paramGetValueAtTime = paramGetValueAtTime;
    prs.paramSetValue = paramSetValue;
    prs.paramSetValueAtTime = paramSetValueAtTime;
    prs.paramGetNumKeys = paramGetNumKeys;
    prs.paramGetKeyTime = paramGetKeyTime;
    prs.paramEditBegin = paramEditBegin;
    prs.paramEditEnd = paramEditEnd;

    static OfxImageEffectSuiteV1 es;
    std::memset( &es, 0, sizeof(es) );
    es.getPropertySet = getPropertySet;
    es.getParamSet = getParamSet;
    es.clipGetHandle = clipGetHandle;
    es.clipGetPropertySet = clipGetPropertySet;
    es.clipReleaseImage = clipReleaseImage;

    static OfxInteractSuiteV1 is;
    std::memset( &is, 0, sizeof(is) );
    is.interactSwapBuffers = interactSwapBuffers;
    is.interactRedraw = interactRedraw;
    is.interactGetPropertySet = interactGetPropertySet;

    OFX::Private::gPropSuite = &ps;
    OFX::Private::gParamSuite = &prs;
    OFX::Private::gEffectSuite = &es;
    OFX::Private::gInteractSuite = &is;
    static OfxHost host = { NULL, fetchSuite };
    OFX::Private::gHost = &host;
    OFX::gHostDescriptionHasInit = true;
}

/// The properties of an image whose pixels are data, rows packed over bounds (kOfxImagePropRowBytes is the
/// width of bounds times the size of a pixel of components and depth), with the RoD rod, the premultiplication
/// premult, the unique identifier id and the pixel aspect ratio par, at render scale 1 and unfielded: an
/// OFX::Image made from them reads its pixels from data.
inline void
setImageProps(Props& image,
              void* data,
              const OfxRectI& bounds,
              const OfxRectI& rod,
              const char* components,
              const char* depth,
              const char* premult,
              const char* id,
              double par = 1.)
{
    const int nComponents = !std::strcmp(components, kOfxImageComponentAlpha) ? 1
                            : !std::strcmp(components, kOfxImageComponentRGB) ? 3 : 4;
    const int bytes = !std::strcmp(depth, kOfxBitDepthByte) ? 1
                      : ( !std::strcmp(depth, kOfxBitDepthShort) || !std::strcmp(depth, kOfxBitDepthHalf) ) ? 2 : 4;

    image.p[kOfxImagePropData] = { data };
    image.i[kOfxImagePropRowBytes] = { (bounds.x2 - bounds.x1) * nComponents * bytes };
    image.d[kOfxImagePropPixelAspectRatio] = { par };
    image.s[kOfxImageEffectPropComponents] = { components };
    image.s[kOfxImageEffectPropPixelDepth] = { depth };
    image.s[kOfxImageEffectPropPreMultiplication] = { premult };
    image.i[kOfxImagePropRegionOfDefinition] = { rod.x1, rod.y1, rod.x2, rod.y2 };
    image.i[kOfxImagePropBounds] = { bounds.x1, bounds.y1, bounds.x2, bounds.y2 };
    image.s[kOfxImagePropField] = { kOfxImageFieldNone };
    image.s[kOfxImagePropUniqueIdentifier] = { id };
    image.d[kOfxImageEffectPropRenderScale] = { 1., 1. };
}

/// A transform attached to an image, as a host that folds transforms attaches it (kFnOfxPropMatrix2D: pixel
/// coordinates, from the source to the output, row-major), with the folded edge handling edges
/// (kNatronOfxImageEffectPropTransformEdges, ofxNatron.h: 0 none, 1 Black Outside, 2 Extend Edges; -1: no property, as
/// a host without the extension; ignored in a build without the Natron extensions). The image's props are read when the
/// plug-in fetches it.
inline void
setImageTransform(Props& image,
                  const double m[9],
                  int edges = -1)
{
    image.d[kFnOfxPropMatrix2D] = std::vector<double>(m, m + 9);
#ifdef OFXS_SUPPORT_HAS_TRANSFORM_EDGES
    image.i.erase(kNatronOfxImageEffectPropTransformEdges);
    if (edges >= 0) {
        image.i[kNatronOfxImageEffectPropTransformEdges] = { edges };
    }
#else
    (void)edges; // a build without the Natron extensions
#endif
}

#ifdef OFXS_SUPPORT_HAS_TRANSFORM_EDGES
/// Whether the fake host advertises kNatronOfxImageEffectHostPropSupportsTransformEdges (it reads the edge handling
/// that getTransform reports, and attaches the folded value to the images): the Support library's host description,
/// which a load action would fill. Off by default, as on a host without the extension.
inline void
setSupportsTransformEdges(bool on)
{
    OFX::getImageEffectHostDescription()->supportsTransformEdges = on;
}
#endif

/// An opt-in host thread suite: after setThreads(n) (n > 0), the Support library's multiThread() runs
/// its function on n std::threads, as a host would, and getNumCPUs() is n; setThreads(0) removes it (the
/// default: the Support library then calls the function once, in the calling thread). The mutexes are
/// recursive, as the OFX mutexes are.
namespace Threads {
inline unsigned&
count()
{
    static unsigned n = 0;

    return n;
}

// set by setThreadsRefused(): multiThread() then runs nothing and returns kOfxStatFailed, as a host that can't start
// its threads ("the threading function failed to launch")
inline bool&
refused()
{
    static bool r = false;

    return r;
}

inline thread_local unsigned tIndex = 0;
inline thread_local int tSpawned = 0;

inline OfxStatus
multiThread(OfxThreadFunctionV1 func,
            unsigned int nThreads,
            void* arg)
{
    if ( refused() ) {
        return kOfxStatFailed;
    }
    std::vector<std::thread> threads;
    for (unsigned i = 1; i < nThreads; ++i) {
        threads.emplace_back([=] {
            tIndex = i;
            tSpawned = 1;
            func(i, nThreads, arg);
        });
    }
    func(0, nThreads, arg);
    for (std::thread& t : threads) {
        t.join();
    }

    return kOfxStatOK;
}

inline OfxStatus numCPUs(unsigned int* n) { *n = count(); return kOfxStatOK; }
inline OfxStatus index(unsigned int* i) { *i = tIndex; return kOfxStatOK; }
inline int isSpawned() { return tSpawned; }
inline OfxStatus mutexCreate(OfxMutexHandle* m, int) { *m = (OfxMutexHandle)new std::recursive_mutex; return kOfxStatOK; }
inline OfxStatus mutexDestroy(const OfxMutexHandle m) { delete (std::recursive_mutex*)m; return kOfxStatOK; }
inline OfxStatus mutexLock(const OfxMutexHandle m) { ( (std::recursive_mutex*)m )->lock(); return kOfxStatOK; }
inline OfxStatus mutexUnLock(const OfxMutexHandle m) { ( (std::recursive_mutex*)m )->unlock(); return kOfxStatOK; }
inline OfxStatus mutexTryLock(const OfxMutexHandle m) { return ( (std::recursive_mutex*)m )->try_lock() ? kOfxStatOK : kOfxStatFailed; }
} // namespace Threads

inline void
setThreads(unsigned n)
{
    static OfxMultiThreadSuiteV1 ts = { Threads::multiThread, Threads::numCPUs, Threads::index, Threads::isSpawned, Threads::mutexCreate,
                                        Threads::mutexDestroy, Threads::mutexLock, Threads::mutexUnLock, Threads::mutexTryLock };
    Threads::count() = n;
    OFX::Private::gThreadSuite = (n > 0) ? &ts : NULL;
}

/// With refused, the suite of setThreads() fails every multiThread() call (kOfxStatFailed) without running anything.
inline void
setThreadsRefused(bool refused)
{
    Threads::refused() = refused;
}
} // namespace SxMock

#endif // SX_TEST_MOCKHOST_H
