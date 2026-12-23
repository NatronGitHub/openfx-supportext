// The host side of an overlay for the test programs that drive one (overlay_pen.cpp, points_draw.cpp): an effect of
// the fake host (MockHost.h), its interact created through the overlay's entry point, and the actions a host sends
// it, with their checks (SxCheck.h).
#ifndef SX_TEST_MOCKINTERACT_H
#define SX_TEST_MOCKINTERACT_H

#include <memory>
#include <string>

#include "MockHost.h"
#include "SxCheck.h"

#include "ofxsImageEffect.h"

// The host's keyboard modifiers in the inArgs of the interact actions, by the names that the Support library reads:
// openfx's kOfxInteractPropKeyModifiers and kOfxKeyModifier* (ofxInteract.h), or, in an older openfx, ofxNatron.h's
// kNatronOfx names, which it reads only with OFX_EXTENSIONS_NATRON. These follow openfx, not SupportExt's
// OFXS_HAVE_KEY_MODIFIERS, so that a test sees the overlays lose the host's modifiers.
#if defined(kOfxInteractPropKeyModifiers)
#define SX_MOCK_PROP_KEY_MODIFIERS kOfxInteractPropKeyModifiers
#define SX_MOCK_KEY_MODIFIER_SHIFT kOfxKeyModifierShift
#define SX_MOCK_KEY_MODIFIER_CONTROL kOfxKeyModifierControl
#elif defined(OFX_EXTENSIONS_NATRON) && defined(kNatronOfxInteractPropKeyModifiers)
#define SX_MOCK_PROP_KEY_MODIFIERS kNatronOfxInteractPropKeyModifiers
#define SX_MOCK_KEY_MODIFIER_SHIFT kNatronOfxKeyModifierShift
#define SX_MOCK_KEY_MODIFIER_CONTROL kNatronOfxKeyModifierControl
#endif

namespace SxMock {

/// The effect an overlay belongs to (it never renders).
class OverlayEffect
    : public OFX::ImageEffect
{
public:
    explicit OverlayEffect(OfxImageEffectHandle handle) : OFX::ImageEffect(handle) {}

private:
    void render(const OFX::RenderArguments&) override {}
};

/// A host session of the case id: the effect, its interact created through the overlay's entry point, and the
/// pen, key and focus actions, at time 0, with a pixel scale of 1 unless set. Each action returns its status:
/// kOfxStatOK if the overlay trapped it, kOfxStatReplyDefault if not; any other status (an exception in the
/// overlay, or a call the fake host lacks, which the Support entry point turns into an error status) fails a
/// check, so that a case that expects no write can't pass because the action failed.
class InteractSession
{
public:
    InteractSession(const std::string& id,
                    OfxPluginEntryPoint* entry)
        : _id(id)
        , _mock(&_host)
        , _interact(_mock)
        , _entry(entry)
    {
        currentHost() = &_host;
    }

    virtual ~InteractSession()
    {
        if (_created) {
            _entry(kOfxActionDestroyInstance, _interact.handle(), nullptr, nullptr);
        }
        _effect.reset();
        currentHost() = nullptr;
    }

    InteractSession(const InteractSession&) = delete;
    InteractSession& operator=(const InteractSession&) = delete;

    // the kOfxInteractPropPixelScale of the next actions
    void setPixelScale(double x, double y) { _pixelScale = OfxPointD{x, y}; }

#ifdef SX_MOCK_PROP_KEY_MODIFIERS
    // the host's keyboard modifiers (SX_MOCK_KEY_MODIFIER_* bits), passed in the inArgs of the next actions, as a
    // host that supports the property does; by default, the host doesn't pass them
    void setKeyModifiers(int modifiers) { _keyModifiers = modifiers; }
#endif

    OfxStatus down(double x, double y, double pressure = 1.) { return pen(kOfxInteractActionPenDown, x, y, pressure); }
    OfxStatus motion(double x, double y, double pressure = 1.) { return pen(kOfxInteractActionPenMotion, x, y, pressure); }
    OfxStatus up(double x, double y, double pressure = 1.) { return pen(kOfxInteractActionPenUp, x, y, pressure); }

    // a key press or release (kOfxInteractActionKeyDown or kOfxInteractActionKeyUp), e.g. of
    // kOfxKey_Control_L: Support and the overlays track the modifiers from these
    OfxStatus key(const char* action, int keySymbol)
    {
        Props in;
        in.d[kOfxPropTime] = { 0. };
        in.d[kOfxImageEffectPropRenderScale] = { 1., 1. };
        in.i[kOfxPropKeySym] = { keySymbol };
        in.s[kOfxPropKeyString] = { "" };
        addKeyModifiers(in);

        return send(action, in);
    }

    OfxStatus loseFocus()
    {
        Props in = args();

        return send(kOfxInteractActionLoseFocus, in);
    }

    // set the value of param, as the user would (a failed check if there is no such param)
    void setValue(const std::string& param, double x, double y)
    {
        Param* p = find(param);
        if (p) {
            p->value = std::vector<double>{x, y};
        }
    }

    // the param's current value (component c; 0 and a failed check if there is no such param or component)
    double value(const std::string& param, int c = 0) const
    {
        const Param* p = find(param);
        if (!p) {
            return 0.;
        }
        if ( (c < 0) || ( c >= (int)p->value.size() ) ) {
            SxCheck::check(false, _id, ("no component " + std::to_string(c) + " in param " + param).c_str());

            return 0.;
        }

        return p->value[c];
    }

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

protected:
    // the effect made from the params added to effect(), then its interact, created through the entry point
    void create()
    {
        _effect.reset( new OverlayEffect( _mock.handle() ) );
        _created = ( _entry(kOfxActionCreateInstance, _interact.handle(), nullptr, nullptr) == kOfxStatOK );
        SxCheck::check(_created, _id, "the interact is created");
    }

    Effect& effect() { return _mock; }

    Host& host() { return _host; }

    const std::string& id() const { return _id; }

    bool created() const { return _created; }

    // the inArgs of the pen, focus and draw actions, without the pen
    Props args() const
    {
        Props in;
        in.d[kOfxPropTime] = { 0. };
        in.d[kOfxImageEffectPropRenderScale] = { 1., 1. };
        in.d[kOfxInteractPropPixelScale] = { _pixelScale.x, _pixelScale.y };
        in.d[kOfxInteractPropBackgroundColour] = { 0., 0., 0. };
        addKeyModifiers(in);

        return in;
    }

    // the action's status, unchecked
    OfxStatus call(const char* action, Props& in) { return _entry(action, _interact.handle(), in.handle(), nullptr); }

    // the action's status, which must be kOfxStatOK or kOfxStatReplyDefault, unless unchecked
    OfxStatus send(const char* action,
                   Props& in,
                   bool checked = true)
    {
        if (!_created) {
            SxCheck::check(false, _id, (std::string(action) + ": no interact").c_str());

            return kOfxStatFailed; // (the interact props may point to a deleted interact)
        }
        const OfxStatus st = call(action, in);
        if (checked) {
            SxCheck::check(st == kOfxStatOK || st == kOfxStatReplyDefault, _id, (std::string(action) + " returns OK or ReplyDefault").c_str());
        }

        return st;
    }

    OfxStatus pen(const char* action,
                  double x,
                  double y,
                  double pressure,
                  bool checked = true)
    {
        Props in = args();
        in.d[kOfxInteractPropPenPosition] = { x, y };
        in.i[kOfxInteractPropPenViewportPosition] = { (int)x, (int)y };
        in.d[kOfxInteractPropPenPressure] = { pressure };

        return send(action, in, checked);
    }

private:
    // the host's keyboard modifiers, if set
    void addKeyModifiers(Props& in) const
    {
#ifdef SX_MOCK_PROP_KEY_MODIFIERS
        if (_keyModifiers >= 0) {
            in.i[SX_MOCK_PROP_KEY_MODIFIERS] = { _keyModifiers };
        }
#else
        (void)in;
#endif
    }

    // the param named param, null and a failed check if there is none
    Param* find(const std::string& param) const
    {
        const auto it = _mock.params.params.find(param);
        if ( it == _mock.params.params.end() ) {
            SxCheck::check(false, _id, ("no param " + param).c_str());

            return nullptr;
        }

        return it->second.get();
    }

    std::string _id;
    Host _host;
    Effect _mock;
    Interact _interact;
    std::unique_ptr<OverlayEffect> _effect;
    OfxPluginEntryPoint* _entry;
    bool _created = false;
    OfxPointD _pixelScale = OfxPointD{1., 1.};
    int _keyModifiers = -1; // -1: not passed
};
} // namespace SxMock

#endif // SX_TEST_MOCKINTERACT_H
