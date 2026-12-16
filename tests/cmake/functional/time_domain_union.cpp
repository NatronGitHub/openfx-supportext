// functional_time_domain_union: ofxsTimeDomainUnionOfConnectedClips() (ofxsTime.h), on the clips of an effect
// of the fake host of common/MockHost.h.
//
// What it checks:
// - one connected clip gives its frame range; two give the smallest range that contains both, unrounded
//   (fractional ends kept), also when one contains the other or they don't overlap;
// - an unconnected clip is skipped, even when its frame range (the project's, as Natron reports it) is wider than
//   the connected ones', and so is a null pointer;
// - a connected clip whose range is NaN (at either end) or empty (min > max) is skipped;
// - as in the spec's default, an infinite end (kOfxFlagInfiniteMin or below, kOfxFlagInfiniteMax or above,
//   +-infinity) makes the union infinite on that side, whatever the clips' order (a generator beside a clip of
//   frames 10-50 gives the generator's infinite range); ofxsFrameIsInfiniteMin() and ofxsFrameIsInfiniteMax() tell
//   the flags, and the values beyond them, from the finite frames next to them;
// - without a counted clip (none connected, only NaN or empty ranges, or an empty list) it returns false and
//   leaves the range unchanged;
// - the iterator form takes a std::vector<OFX::Clip*>, as the plug-ins with a variable number of inputs keep them.
// Why: a host that follows the spec gives an infinite time domain to an effect whose image inputs are all optional
// (kOfxImageEffectActionGetTimeDomain's default counts the non-optional input clips only), so such effects trap the
// action with this union; Natron reports the project's frame range for an unconnected clip, which must not count.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

#include "MockHost.h"
#include "SxCheck.h"

#include "ofxsTime.h"

namespace {

// an effect that renders nothing, to fetch the fake host's clips
class TestEffect
    : public OFX::ImageEffect
{
public:
    explicit TestEffect(OfxImageEffectHandle handle)
        : OFX::ImageEffect(handle)
    {
    }

private:
    void render(const OFX::RenderArguments& /*args*/) override {}
};

// add the clip name to the effect, connected or not, with the frame range min..max
void
addClip(SxMock::Effect& mock,
        const char* name,
        bool connected,
        double min,
        double max)
{
    SxMock::Props& clip = mock.addClip(name);
    clip.i[kOfxImageClipPropConnected] = { connected ? 1 : 0 };
    clip.d[kOfxImageEffectPropFrameRange] = { min, max };
}

// the union of the clips named in names ("" for a null pointer); range is -7..-7 before the call
bool
unionOf(TestEffect& effect,
        const std::vector<std::string>& names,
        OfxRangeD& range)
{
    std::vector<OFX::Clip*> clips;
    for (const std::string& n : names) {
        clips.push_back( n.empty() ? NULL : effect.fetchClip(n) );
    }
    range.min = range.max = -7.;

    return OFX::ofxsTimeDomainUnionOfConnectedClips(clips.begin(), clips.end(), range);
}

bool
is(const OfxRangeD& r,
   double min,
   double max)
{
    return (r.min == min) && (r.max == max);
}

} // namespace

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    SxMock::Effect mock(NULL);
    mock.props.s[kOfxImageEffectPropContext] = { kOfxImageEffectContextGeneral };
    addClip(mock, kOfxImageEffectOutputClipName, true, 0., 0.);
    addClip(mock, "A", true, 10., 50.);
    addClip(mock, "B", true, 1.5, 20.25);
    addClip(mock, "C", true, 100., 120.);
    addClip(mock, "Off", false, -1000., 1000.); // Natron: the project's frame range
    addClip(mock, "NaN", true, nan, 5.);
    addClip(mock, "NaNMax", true, 5., nan);
    addClip(mock, "Empty", true, 9., 3.);
    const double inf = std::numeric_limits<double>::infinity();
    addClip(mock, "Gen", true, kOfxFlagInfiniteMin, kOfxFlagInfiniteMax); // a generator (Natron's infinite range)
    addClip(mock, "Inf", true, -inf, inf);
    addClip(mock, "HalfInf", true, 30., kOfxFlagInfiniteMax);
    addClip(mock, "InfHalf", true, kOfxFlagInfiniteMin, 40.);
    TestEffect effect( mock.handle() );
    OfxRangeD r;

    SxCheck::check(unionOf(effect, { "A" }, r) && is(r, 10., 50.), "one connected clip: its frame range");
    SxCheck::check(unionOf(effect, { "A", "B" }, r) && is(r, 1.5, 50.), "overlapping clips: their union, unrounded");
    SxCheck::check(unionOf(effect, { "A", "C" }, r) && is(r, 10., 120.),
                   "disjoint clips: the range that contains both");
    SxCheck::check(unionOf(effect, { "Off", "A" }, r) && is(r, 10., 50.), "an unconnected clip is skipped");
    SxCheck::check(unionOf(effect, { "", "B" }, r) && is(r, 1.5, 20.25), "a null clip is skipped");
    SxCheck::check(unionOf(effect, { "NaN", "NaNMax", "Empty", "C" }, r) && is(r, 100., 120.),
                   "NaN and empty ranges are skipped");
    SxCheck::check(unionOf(effect, { "Gen", "A" }, r) && is(r, kOfxFlagInfiniteMin, kOfxFlagInfiniteMax),
                   "a generator and a finite clip: infinite");
    SxCheck::check(unionOf(effect, { "A", "Gen" }, r) && is(r, kOfxFlagInfiniteMin, kOfxFlagInfiniteMax),
                   "the same, in the other order");
    SxCheck::check(unionOf(effect, { "A", "Inf" }, r) && is(r, -inf, inf), "a finite clip and +-inf: +-inf");
    SxCheck::check(unionOf(effect, { "HalfInf", "B" }, r) && is(r, 1.5, kOfxFlagInfiniteMax),
                   "infinite at the end: the finite start, the infinite end");
    SxCheck::check(unionOf(effect, { "C", "InfHalf" }, r) && is(r, kOfxFlagInfiniteMin, 120.),
                   "infinite at the start: the infinite start, the finite end");
    SxCheck::check(unionOf(effect, { "InfHalf", "HalfInf" }, r) &&
                   is(r, kOfxFlagInfiniteMin, kOfxFlagInfiniteMax),
                   "infinite on opposite sides: infinite");
    SxCheck::check(unionOf(effect, { "Gen", "Inf" }, r) && is(r, -inf, inf), "every end infinite: the widest");
    SxCheck::check(unionOf(effect, { "Gen" }, r) && is(r, kOfxFlagInfiniteMin, kOfxFlagInfiniteMax),
                   "a generator alone: its infinite range, unchanged");
    SxCheck::check(OFX::ofxsFrameIsInfiniteMin(kOfxFlagInfiniteMin) && OFX::ofxsFrameIsInfiniteMin(-inf) &&
                   OFX::ofxsFrameIsInfiniteMin(kOfxFlagInfiniteMin - 10.) &&
                   !OFX::ofxsFrameIsInfiniteMin(kOfxFlagInfiniteMin + 1.) && !OFX::ofxsFrameIsInfiniteMin(0.) &&
                   OFX::ofxsFrameIsInfiniteMax(kOfxFlagInfiniteMax) && OFX::ofxsFrameIsInfiniteMax(inf) &&
                   OFX::ofxsFrameIsInfiniteMax(kOfxFlagInfiniteMax + 10.) &&
                   !OFX::ofxsFrameIsInfiniteMax(kOfxFlagInfiniteMax - 1.) && !OFX::ofxsFrameIsInfiniteMax(0.),
                   "the infinite flags and the values beyond them");
    SxCheck::check(!unionOf(effect, { "Off", "", "NaN" }, r) && is(r, -7., -7.),
                   "no counted clip: false, range unchanged");
    SxCheck::check(!unionOf(effect, { "Empty" }, r) && is(r, -7., -7.),
                   "an empty range alone: false, range unchanged");
    SxCheck::check(!unionOf(effect, {}, r) && is(r, -7., -7.), "no clip: false, range unchanged");
    // the initializer_list form, with const and non-const clips, as in the header's example
    const OFX::Clip* a = effect.fetchClip("A");
    const OFX::Clip* off = effect.fetchClip("Off");
    r.min = r.max = -7.;
    SxCheck::check(OFX::ofxsTimeDomainUnionOfConnectedClips({ off, a }, r) && is(r, 10., 50.),
                   "initializer_list: the connected clip's range");
    OFX::Clip* b = effect.fetchClip("B");
    r.min = r.max = -7.;
    SxCheck::check(OFX::ofxsTimeDomainUnionOfConnectedClips({ a, b }, r) && is(r, 1.5, 50.),
                   "initializer_list: a non-const clip");
    r.min = r.max = -7.;
    SxCheck::check(!OFX::ofxsTimeDomainUnionOfConnectedClips({ off }, r) && is(r, -7., -7.),
                   "initializer_list, none connected: false, range unchanged");

    return SxCheck::summary("time domain union");
}
