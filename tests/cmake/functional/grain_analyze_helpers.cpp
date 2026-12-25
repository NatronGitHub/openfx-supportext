// functional_grain_analyze_helpers: the plug-in side of Analyze Sample in ofxsGrainAnalyze.h, which SeGrain
// (openfx-io) and GrainOFX (openfx-misc) share: describeFit(), describeCoarseFit() and channelList(), the messages for
// the user; setAnalyzedValue(); and setSampleDefaults(), run on the fake host of common/MockHost.h.
//
// What it checks:
// - channelList(): no channel, one, two ("red and blue") and three ("red, green and blue");
// - describeFit(): the whole message of a fit without caveats (the pixels, the frames, the levels and the misfit; with
//   a mix param, and without one: no Correlation), one frame and one level (singular), and each caveat line (a size
//   below the limit, an intensity set to 0 by its bound on a sloping sample and on a single level below 0, a single
//   level, within its tolerance, a bounded amplitude, no signal, no grain, which hides the others of its channel, a fixed mix, without the
//   clean input, named by DescribeOptions, at a render scale other than 1, a host without temporal clip access), each
//   on its own line, and none for the black and the mix that the caller fixed; frame numbers in full, and no frame;
//   describeCoarseFit()'s warning;
// - setAnalyzedValue(): a param without keys gets its constant value (paramSetValue), an animated one a key at the
//   time (paramSetValueAtTime), for 1, 2 and 3 components, a Choice included;
// - setSampleDefaults(): the rectangle at the centre of the region of definition, a square of side 256, or of the
//   region's smaller side under 256, its corner rounded down (odd sides, a negative corner); the frame range: the
//   clip's frames, rounded inwards, all of them where kMaxSamplePixelFrames allows it with the rectangle (at any
//   current frame, within the clip or outside it), else as many as it allows, from the current one (clamped into
//   them) or ending at the clip's last frame, with the rectangle's pixels counted as sampleWindow() counts them (a
//   1000-frame clip at its first, a middle, a late and its last frame, clips of exactly the budget, of one frame
//   more and of one frame, a small image, pixel aspect ratios
//   of 2 and 1.5, the user's rectangle, a fractional corner, a rectangle larger than the image, one smaller than
//   kMinSampleSide), and analyzeSample()'s window check accepts the capped frames and refuses one more; the writes
//   in one edit block; nothing changes for params off their defaults (each component) or with keys, an empty, infinite
//   or huge region, a range without a whole frame or huge, a disconnected Sample, or a change that is not the user's.
// - checkFiniteFit(): a NaN or an infinity in any size, intensity, black or the mix fails with kNonFiniteFit, the
//   residual and the blur are not checked; kNonFiniteFit's message names no clean input (each plug-in labels its own).
// Why: the two generators had their own copies, with different messages and defaults.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "MockHost.h"
#include "SxCheck.h"

#include "ofxsGrainAnalyze.h"

namespace {
namespace GF = OFX::GrainFit;
using SxCheck::check;
typedef std::vector<double> V;

// checks that got is want, and prints both if not
void
checkText(const std::string& got,
          const std::string& want,
          const char* what)
{
    if ( !SxCheck::count(got == want) ) {
        std::printf("FAIL: %s\n  got:  \"%s\"\n  want: \"%s\"\n", what, got.c_str(), want.c_str());
    }
}

// whether text has line as one of its lines
bool
hasLine(const std::string& text,
        const std::string& line)
{
    return ("\n" + text + "\n").find("\n" + line + "\n") != std::string::npos;
}

void
checkLine(const std::string& text,
          const std::string& line,
          const char* what)
{
    if ( !SxCheck::count( hasLine(text, line) ) ) {
        std::printf("FAIL: %s\n  in:   \"%s\"\n  want: \"%s\"\n", what, text.c_str(), line.c_str());
    }
}

// the number of lines of text
int
lines(const std::string& text)
{
    int n = 1;
    for (char c : text) {
        n += (c == '\n');
    }

    return n;
}

GF::LevelStats
level(double r,
      double g,
      double b)
{
    GF::LevelStats l;
    l.level = { { r, g, b } };

    return l;
}

// A result of 3 frames and 2 levels, with a source, at render scale 1.
GF::SampleResult
result()
{
    GF::SampleResult r;
    r.ok = true;
    r.pixelCount = 123456;
    r.frames = { 1., 2., 3. };
    r.stats.levels = { level(0.2, 0.2, 0.2), level(0.5, 0.5, 0.5) };
    r.hasSource = true;

    return r;
}

GF::Fit
fit()
{
    GF::Fit f;
    f.residual = 0.0123;
    f.mix = 0.25;

    return f;
}

const std::string kHead = "Analyze Sample measured 123456 pixels in 3 frames (frames 1 to 3), at 2 brightness levels, ";
const std::string kMisfit = ". The RMS misfit of the grain's autocorrelations is 0.0123.";

void
checkDescribe()
{
    const std::array<bool, 3> none{}, red{ { true, false, false } }, redBlue{ { true, false, true } },
                              all{ { true, true, true } };
    checkText(GF::channelList(none), "", "channelList: none");
    checkText(GF::channelList(red), "red", "channelList: one");
    checkText(GF::channelList(redBlue), "red and blue", "channelList: two");
    checkText(GF::channelList(all), "red, green and blue", "channelList: three");

    checkText(GF::describeFit( fit(), result() ), kHead + "and set the sizes, the intensities, Black and Correlation" + kMisfit,
              "describeFit: no caveat, with a mix");
    GF::DescribeOptions noMix;
    noMix.mix.clear();
    {
        GF::Fit f = fit();
        f.mixFixed = true; // (always, without a mix in the model)
        checkText(GF::describeFit(f, result(), noMix), kHead + "and set the sizes, the intensities and Black" + kMisfit,
                  "describeFit: no caveat, without a mix: no Correlation");
    }
    {
        GF::SampleResult r = result();
        r.pixelCount = 4096;
        r.frames = { 5. };
        r.stats.levels.resize(1);
        GF::Fit f = fit();
        f.residual = 1.5e-7;
        checkText(GF::describeFit(f, r, noMix), "Analyze Sample measured 4096 pixels in 1 frame (frame 5), at 1 brightness "
                  "level, and set the sizes, the intensities and Black. The RMS misfit of the grain's autocorrelations is "
                  "1.5e-07.", "describeFit: one frame, one level");
        r.frames = { 1000000. };
        check(GF::describeFit(f, r, noMix).find("in 1 frame (frame 1000000)") != std::string::npos,
              "describeFit: a frame number in full");
        r.frames = { 999999., 1000000. };
        check(GF::describeFit(f, r, noMix).find("in 2 frames (frames 999999 to 1000000)") != std::string::npos,
              "describeFit: frame numbers in full");
        r.frames.clear();
        check(GF::describeFit(f, r, noMix).find("pixels in no frame, at") != std::string::npos, "describeFit: no frame");
    }

    // each caveat, on its own line after the first
    {
        GF::Fit f = fit();
        f.belowLimit = redBlue;
        const std::string m = GF::describeFit( f, result() );
        checkLine(m, "The red and blue grain is finer than the sample can resolve: its size is set to the finest that "
                  "the sample can tell, and it may be smaller.", "describeFit: below the limit");
        check(lines(m) == 2, "describeFit: one caveat, one line more");
    }
    {
        GF::Fit f = fit();
        f.intensityAtZero = red;
        checkLine(GF::describeFit( f, result() ), "The red grain doesn't get stronger with the brightness in the sample: "
                  "its Intensity is set to 0, and Black to its mean amplitude.", "describeFit: intensity at 0, sloping");
        GF::SampleResult r = result();
        r.stats.levels = { level(-0.1, 0.2, 0.2), level(-0.1, 0.5, 0.5) }; // a single red level, below 0
        const std::string m = GF::describeFit(f, r);
        checkLine(m, "The sample has a single brightness level, below 0, in red: its Intensity is set to 0, and Black to "
                  "the grain's amplitude. A sample with darker and brighter areas fits both.",
                  "describeFit: intensity at 0, a single level below 0");
        check(lines(m) == 2, "describeFit: a single level below 0 is not also a sloping sample");
        // levels within the single-level tolerance (1e-6 of max(1, |level|)) are one level; beyond it, a slope
        r.stats.levels = { level(-0.1, 0.2, 0.2), level(-0.1 + 5e-7, 0.5, 0.5) };
        checkLine(GF::describeFit(f, r), "The sample has a single brightness level, below 0, in red: its Intensity is set "
                  "to 0, and Black to the grain's amplitude. A sample with darker and brighter areas fits both.",
                  "describeFit: levels 5e-7 apart are a single level");
        r.stats.levels = { level(-0.1, 0.2, 0.2), level(-0.1 + 2e-6, 0.5, 0.5) };
        checkLine(GF::describeFit(f, r), "The red grain doesn't get stronger with the brightness in the sample: its "
                  "Intensity is set to 0, and Black to its mean amplitude.", "describeFit: levels 2e-6 apart slope");
    }
    {
        // a bounded amplitude (nonNegativeAmplitude): its sentence alone, also where the bound set the intensity to 0
        GF::Fit f = fit();
        f.amplitudeBounded = redBlue;
        f.intensityAtZero = red;
        const std::string m = GF::describeFit( f, result() );
        checkLine(m, "The red and blue grain's amplitude (Intensity times the level, plus Black) would be negative at the "
                  "darkest or the brightest level of the sample: Intensity and Black are set to the closest fit that keeps "
                  "it at 0 or above there.", "describeFit: a bounded amplitude");
        check(lines(m) == 2, "describeFit: a bounded amplitude is not also an intensity at 0");
        // the caller's fixed black: the bound sets Intensity alone, and the message doesn't say Black is set
        GF::SampleResult r = result();
        r.fitOptions.fixedBlack = 0.;
        f.blackFixed = all;
        f.amplitudeBounded = red;
        const std::string fixed = GF::describeFit(f, r);
        checkLine(fixed, "The red grain's amplitude (Intensity times the level, plus Black) would be negative at the "
                  "darkest or the brightest level of the sample: Intensity is set to the closest fit that keeps it at 0 or "
                  "above there.", "describeFit: a bounded amplitude at a fixed black");
        check(lines(fixed) == 2, "describeFit: a bounded amplitude at a fixed black, its sentence alone");
    }
    {
        GF::Fit f = fit();
        f.blackFixed = { { false, true, false } };
        checkLine(GF::describeFit( f, result() ), "The sample has a single brightness level in green, which can't tell "
                  "Intensity from Black: Black is set to 0 there. A sample with darker and brighter areas fits both.",
                  "describeFit: a single level");
        GF::SampleResult r = result();
        r.fitOptions.fixedBlack = 0.; // the caller's black: not the sample's single level
        f.blackFixed = all;
        check(lines( GF::describeFit(f, r) ) == 1, "describeFit: the caller's fixed black says nothing");
    }
    {
        GF::Fit f = fit();
        f.noSignal = { { false, false, true } };
        checkLine(GF::describeFit( f, result() ), "The sample is black (no signal) in blue, which can't tell Intensity "
                  "from Black: Intensity is set to 0 there, and Black to the grain's amplitude.", "describeFit: no signal");
    }
    {
        // no grain: its line alone, whatever the other flags of the channel
        GF::Fit f = fit();
        f.noGrain = red;
        f.belowLimit = red;
        f.intensityAtZero = red;
        f.blackFixed = red;
        f.noSignal = red;
        const std::string m = GF::describeFit( f, result() );
        checkLine(m, "The sample has no grain in red: Intensity and Black are set to 0 there, and Size is kept.",
                  "describeFit: no grain");
        check(lines(m) == 2, "describeFit: no grain hides the other caveats of its channel");
    }
    {
        GF::Fit f = fit();
        f.mixFixed = true;
        checkLine(GF::describeFit( f, result() ), "The sample can't tell Correlation: it is set to 0.25.",
                  "describeFit: a fixed mix");
        check(lines( GF::describeFit(f, result(), noMix) ) == 1, "describeFit: a fixed mix without a mix param says nothing");
        GF::SampleResult r = result();
        r.fitOptions.fixedMix = 0.25;
        check(lines( GF::describeFit(f, r) ) == 1, "describeFit: the caller's fixed mix says nothing");
    }
    {
        GF::SampleResult r = result();
        r.hasSource = false;
        const std::string why = ", the levels are estimated by a local mean, which takes away part of the grain: the "
                                "sizes and intensities are approximate (the sizes come out smaller), and edges in the "
                                "rectangle are taken for grain.";
        checkLine(GF::describeFit(fit(), r), "Without Sample Clean" + why, "describeFit: without a source");
        GF::DescribeOptions o;
        o.cleanInput = "SampleClean";
        checkLine(GF::describeFit(fit(), r, o), "Without SampleClean" + why, "describeFit: the clean input's label");
    }
    {
        GF::SampleResult r = result();
        r.renderScale = { 0.5, 0.25 };
        checkLine(GF::describeFit(fit(), r), "The sample was measured at render scale 0.5 x 0.25 (proxy or a reduced "
                  "resolution), which filters the grain: analyze at full resolution for the best fit.",
                  "describeFit: render scale");
        r.renderScale = { 1., 0.5 };
        check(lines( GF::describeFit(fit(), r) ) == 2, "describeFit: a render scale of 1 along x only");
    }
    {
        GF::SampleResult r = result();
        r.onlyCurrentFrame = true;
        checkLine(GF::describeFit(fit(), r), "The host can only give the current frame: only that frame was measured.",
                  "describeFit: only the current frame");
    }
    {
        // all of them, in their order
        GF::Fit f = fit();
        f.belowLimit = { { false, true, false } };
        f.intensityAtZero = { { false, false, true } };
        f.blackFixed = { { false, true, false } };
        f.noSignal = { { false, true, false } };
        f.noGrain = red;
        f.mixFixed = true;
        GF::SampleResult r = result();
        r.hasSource = false;
        r.renderScale = { 0.5, 0.5 };
        r.onlyCurrentFrame = true;
        const std::string m = GF::describeFit(f, r);
        check(lines(m) == 10, "describeFit: every caveat");
        const char* const starts[] = { "\nThe green grain is finer", "\nThe blue grain doesn't", "\nThe sample has a single brightness level in green",
                                       "\nThe sample is black", "\nThe sample has no grain", "\nThe sample can't tell", "\nWithout",
                                       "\nThe sample was measured", "\nThe host can only" };
        std::size_t at = 0;
        bool ordered = true;
        for (const char* s : starts) {
            const std::size_t p = m.find(s);
            ordered = ordered && (p != std::string::npos) && (p >= at);
            at = (p == std::string::npos) ? at : p;
        }
        check(ordered, "describeFit: the caveats in their order");
    }

    {
        GF::Fit f = fit();
        f.aboveLimit = redBlue;
        checkText(GF::describeCoarseFit(f), "Analyze Sample: the red and blue grain comes out coarser than any real grain, "
                  "so nothing was set. The sample has image detail, or Sample Clean doesn't match it: draw the rectangle "
                  "over a flat, grainy area of the plate, or connect its degrained version to Sample Clean.",
                  "describeCoarseFit");
        GF::DescribeOptions o;
        o.cleanInput = "SampleClean";
        check(GF::describeCoarseFit(f, o).find("or SampleClean doesn't match it") != std::string::npos &&
              GF::describeCoarseFit(f, o).find("version to SampleClean.") != std::string::npos,
              "describeCoarseFit: the clean input's label");
    }
}

// checkFiniteFit(): a finite fit passes; a NaN or an infinity in any value that a generator sets fails with
// kNonFiniteFit
void
checkFinite()
{
    bool passes = true;
    try {
        GF::checkFiniteFit( fit() );
    } catch (const GF::SampleError&) {
        passes = false;
    }
    check(passes, "checkFiniteFit: a finite fit passes");
    // the message for the user names no clean input: each plug-in labels its own, and checkFiniteFit() has no label
    const std::string message = GF::kNonFiniteFit;
    check(message.find("clean input") == std::string::npos && message.find("Sample Clean") == std::string::npos &&
          message.find("SampleClean") == std::string::npos,
          "kNonFiniteFit: the message names no clean input");
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    const char* const names[] = { "sizeX", "sizeY", "intensity", "black" };
    for (double bad : { nan, inf, -inf }) {
        for (int field = 0; field < 5; ++field) {
            for (int c = 0; c < ( (field == 4) ? 1 : 3 ); ++c) {
                GF::Fit f = fit();
                f.residual = nan; // (not set by a generator: not checked)
                f.blurSigma = nan;
                (field == 0 ? f.sizeX[c] : field == 1 ? f.sizeY[c] : field == 2 ? f.intensity[c] : field == 3 ? f.black[c] : f.mix) = bad;
                std::string error;
                try {
                    GF::checkFiniteFit(f);
                } catch (const GF::SampleError& e) {
                    error = e.what();
                }
                check(error == GF::kNonFiniteFit, std::string("checkFiniteFit: ") + ( (field == 4) ? "mix" : names[field] ) +
                      "[" + std::to_string(c) + "] = " + std::to_string(bad) + " fails");
            }
        }
    }
}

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

// The region of definition of the Sample clip.
OfxRectD gRoD = { 0., 0., 0., 0. };

OfxStatus
clipGetRegionOfDefinition(OfxImageClipHandle,
                          OfxTime,
                          OfxRectD* bounds)
{
    *bounds = gRoD;

    return kOfxStatOK;
}

// An effect with a Sample clip and the params of Analyze Sample at their defaults.
struct Fixture
{
    SxMock::Effect mock;
    std::unique_ptr<TestEffect> effect;
    OFX::Clip* sample;
    OFX::Double2DParam* btmLeft;
    OFX::Double2DParam* size;
    OFX::Int2DParam* frameRange;
    SxMock::Host& host;

    explicit Fixture(SxMock::Host& h)
        : mock(&h)
        , host(h)
    {
        mock.addClip(kOfxImageEffectOutputClipName);
        mock.addClip("Sample").d[kOfxImageEffectPropFrameRange] = { 1., 100. };
        mock.addParam("btmLeft", kOfxParamTypeDouble2D, V{ 0., 0. });
        mock.addParam("size", kOfxParamTypeDouble2D, V{ GF::kDefaultSampleSide, GF::kDefaultSampleSide });
        mock.addParam("frameRange", kOfxParamTypeInteger2D, V{ 1., 1. });
        mock.addParam("intensity", kOfxParamTypeDouble, V{ 0. });
        mock.addParam("black", kOfxParamTypeRGB, V{ 0., 0., 0. });
        mock.addParam("presets", kOfxParamTypeChoice, V{ 0. });
        effect.reset( new TestEffect( mock.handle() ) );
        sample = effect->fetchClip("Sample");
        btmLeft = effect->fetchDouble2DParam("btmLeft");
        size = effect->fetchDouble2DParam("size");
        frameRange = effect->fetchInt2DParam("frameRange");
        host.writes.clear();
        host.editBlocksBegun = host.editBlocksEnded = 0;
    }

    SxMock::Param& param(const char* name) { return *mock.params.params[name]; }
    SxMock::Props& sampleProps() { return *mock.clips["Sample"]; }

    // setSampleDefaults() on a user edit at time
    void connect(OFX::InstanceChangeReason reason = OFX::eChangeUserEdit,
                 double time = 3.)
    {
        OFX::InstanceChangedArgs args;
        args.reason = reason;
        args.time = time;
        args.renderScale = { 1., 1. };
        args.isThumbnailRender = false;
        GF::setSampleDefaults(*effect, args, *sample, *btmLeft, *size, *frameRange);
    }

    V value(const char* name) { return param(name).value; }
};

void
checkSetAnalyzedValue(SxMock::Host& host)
{
    Fixture fx(host);
    OFX::DoubleParam* intensity = fx.effect->fetchDoubleParam("intensity");
    OFX::RGBParam* black = fx.effect->fetchRGBParam("black");
    OFX::ChoiceParam* presets = fx.effect->fetchChoiceParam("presets");

    GF::setAnalyzedValue(*intensity, 7., 0.5);
    GF::setAnalyzedValue(*fx.size, 7., 3., 4.);
    GF::setAnalyzedValue(*black, 7., 0.1, 0.2, 0.3);
    GF::setAnalyzedValue(*presets, 7., 2);
    bool constant = (host.writes.size() == 4);
    for (const SxMock::Write& w : host.writes) {
        constant = constant && !w.atTime;
    }
    check(constant, "setAnalyzedValue: a param without keys gets its value (paramSetValue)");
    check(fx.value("intensity") == V{ 0.5 } && fx.value("size") == V({ 3., 4. }) && fx.value("black") == V({ 0.1, 0.2, 0.3 }) &&
          fx.value("presets") == V{ 2. }, "setAnalyzedValue: the values, 1 to 3 components");

    host.writes.clear();
    for (const char* n : { "intensity", "size", "black", "presets" }) {
        fx.param(n).keys = { 1. };
    }
    GF::setAnalyzedValue(*intensity, 7., 0.25);
    GF::setAnalyzedValue(*fx.size, 7., 5., 6.);
    GF::setAnalyzedValue(*black, 7., 0.4, 0.5, 0.6);
    GF::setAnalyzedValue(*presets, 7., 3);
    bool keyed = (host.writes.size() == 4);
    for (const SxMock::Write& w : host.writes) {
        keyed = keyed && w.atTime && (w.time == 7.);
    }
    check(keyed, "setAnalyzedValue: an animated param gets a key at the time (paramSetValueAtTime)");
    check(fx.value("intensity") == V{ 0.25 } && fx.value("size") == V({ 5., 6. }) && fx.value("black") == V({ 0.4, 0.5, 0.6 }) &&
          fx.value("presets") == V{ 3. }, "setAnalyzedValue: the animated values, 1 to 3 components");
}

// checks the rectangle that setSampleDefaults() gives for the region of definition rod
void
checkRect(SxMock::Host& host,
          const OfxRectD& rod,
          double x,
          double y,
          double side,
          const char* what)
{
    Fixture fx(host);
    gRoD = rod;
    fx.connect();
    if ( !SxCheck::count( fx.value("btmLeft") == V({ x, y }) && fx.value("size") == V({ side, side }) ) ) {
        std::printf("FAIL: setSampleDefaults: %s: got (%g, %g) size (%g, %g), want (%g, %g) size %g\n", what,
                    fx.value("btmLeft")[0], fx.value("btmLeft")[1], fx.value("size")[0], fx.value("size")[1], x, y, side);
    }
}

void
checkSampleDefaults(SxMock::Host& host)
{
    // over 256: a square of 256 at the centre; odd sides round the corner down, as a negative corner
    checkRect(host, { 0., 0., 1920., 1080. }, 832., 412., 256., "HD");
    checkRect(host, { 0., 0., 1001., 777. }, 372., 260., 256., "odd sides over 256");
    checkRect(host, { -1001., -777., 0., 0. }, -629., -517., 256., "a negative corner");
    checkRect(host, { 0., 0., 256., 256. }, 0., 0., 256., "256 x 256");
    // under 256 along one side or both: a square of the smaller side
    checkRect(host, { 0., 0., 101., 300. }, 0., 99., 101., "an odd width under 256");
    checkRect(host, { 10., 20., 1010., 121. }, 459., 20., 101., "an odd height under 256, offset");
    checkRect(host, { 0., 0., 64., 32. }, 16., 0., 32., "both under 256");

    {
        Fixture fx(host);
        gRoD = { 0., 0., 1920., 1080. };
        fx.sampleProps().d[kOfxImageEffectPropFrameRange] = { 0.5, 10.5 };
        fx.connect();
        check(fx.value("frameRange") == V({ 1., 10. }), "setSampleDefaults: the whole clip's frame range, rounded inwards");
        check(host.editBlocksBegun == 1 && host.editBlocksEnded == 1, "setSampleDefaults: one edit block");
        bool inBlock = (host.writes.size() == 3);
        for (const SxMock::Write& w : host.writes) {
            inBlock = inBlock && w.inEditBlock;
        }
        check(inBlock, "setSampleDefaults: the frame range, the corner and the size, once each, in the edit block");
    }
    // the whole clip if analyzeSample() accepts it with the rectangle (kMaxSamplePixelFrames), else as many frames as
    // it accepts, from the current frame or ending at the clip's last one
    struct Range
    {
        V clip;
        double time;
        OfxRectD rod;
        double par;
        V size; // the Sample Size param before (empty: its default)
        V want;
        const char* what;
        V btmLeft = V(); // the Sample Bottom Left param before (empty: its default)
    };
    const OfxRectD hd = { 0., 0., 1920., 1080. };
    const Range ranges[] = {
        { V{ 1., 1000. }, 3., hd, 1., V(), V{ 3., 258. }, "1000 frames: 256 frames of 256 x 256 pixels" },
        { V{ 1., 1000. }, 1., hd, 1., V(), V{ 1., 256. }, "1000 frames, at the first one: 256 frames from it" },
        { V{ 1., 1000. }, 900., hd, 1., V(), V{ 745., 1000. }, "1000 frames, near the end: 256 frames to the last one" },
        { V{ 1., 1000. }, 1000., hd, 1., V(), V{ 745., 1000. }, "1000 frames, at the last one: 256 frames to it" },
        { V{ 10., 1000. }, 3., hd, 1., V(), V{ 10., 265. }, "a current frame before the range: from its first frame" },
        { V{ 1., 1000. }, 2000., hd, 1., V(), V{ 745., 1000. }, "a current frame after the range: 256 frames to its last one" },
        { V{ 1., 100. }, 50., hd, 1., V(), V{ 1., 100. }, "100 frames, at a middle one: the whole clip" },
        { V{ 1., 100. }, -5., hd, 1., V(), V{ 1., 100. }, "100 frames, a current frame before them: the whole clip" },
        { V{ 1., 100. }, 500., hd, 1., V(), V{ 1., 100. }, "100 frames, a current frame after them: the whole clip" },
        { V{ 1., 256. }, 1., hd, 1., V(), V{ 1., 256. }, "256 frames, the budget, at the first one: the whole clip" },
        { V{ 1., 256. }, 256., hd, 1., V(), V{ 1., 256. }, "256 frames, the budget, at the last one: the whole clip" },
        { V{ 1., 256. }, 1000., hd, 1., V(), V{ 1., 256. }, "256 frames, the budget, a current frame after them: the whole clip" },
        { V{ 1., 257. }, 257., hd, 1., V(), V{ 2., 257. }, "257 frames, one over the budget, at the last one: 256 frames to it" },
        { V{ 5., 5. }, -3., hd, 1., V(), V{ 5., 5. }, "1 frame, a current frame before it: that frame" },
        { V{ 5., 5. }, 5., hd, 1., V(), V{ 5., 5. }, "1 frame, at it: that frame" },
        { V{ 5., 5. }, 100., hd, 1., V(), V{ 5., 5. }, "1 frame, a current frame after it: that frame" },
        { V{ 1., 1000. }, 3.7, hd, 1., V(), V{ 3., 258. }, "a current time between frames: from the frame before" },
        { V{ 1., 1000. }, 3., OfxRectD{ 0., 0., 64., 32. }, 1., V(), V{ 1., 1000. }, "a small image: 16384 frames of 32 x 32, the whole clip" },
        { V{ 1., 1000. }, 3., hd, 2., V(), V{ 3., 514. }, "pixel aspect ratio 2: 128 x 256 pixels, 512 frames" },
        { V{ 1., 1000. }, 3., hd, 1., V{ 1024., 1024. }, V{ 3., 18. }, "the user's 1024 x 1024 rectangle: 16 frames" },
        { V{ 1., 1000. }, 3., OfxRectD{ 0., 0., 8192., 8192. }, 1., V{ 8192., 8192. }, V{ 3., 3. }, "a rectangle over the budget: one frame" },
        { V{ 1., 1000. }, 3., hd, 1., V{ 8192., 8192. }, V{ 3., 10. }, "a rectangle larger than the image: the image's 1920 x 1080 pixels, 8 frames" },
        { V{ 1., 1000. }, 3., OfxRectD{ 0., 0., 512., 512. }, 1., V{ 1024., 1024. }, V{ 3., 66. }, "within the image's 512 x 512 pixels: 64 frames" },
        { V{ 1., 1000. }, 3., hd, 1., V{ 0., 0. }, V{ 1., 1000. }, "an empty rectangle: kMinSampleSide x kMinSampleSide pixels, the whole clip" },
        { V{ 1., 100000. }, 3., hd, 1., V{ 4., 4. }, V{ 3., 65538. }, "a 4 x 4 rectangle: kMinSampleSide x kMinSampleSide pixels, 65536 frames" },
        { V{ 1., 1000. }, 3., hd, 1., V{ 256., 256. }, V{ 3., 256. }, "a corner at (100.5, 80.5): 257 x 257 pixels, 254 frames", V{ 100.5, 80.5 } },
        { V{ 1., 1000. }, 3., hd, 1.5, V(), V{ 3., 383. }, "pixel aspect ratio 1.5: 172 x 256 pixels, 381 frames" },
        { V{ 1., 1000. }, 3., OfxRectD{ 0., 0., 4096., 4096. }, 2., V{ 8192., 8192. }, V{ 3., 4. },
          "pixel aspect ratio 2, a rectangle larger than the image: the image's 2048 x 4096 pixels, 2 frames" },
    };
    for (const Range& r : ranges) {
        Fixture fx(host);
        gRoD = r.rod;
        fx.sampleProps().d[kOfxImageEffectPropFrameRange] = r.clip;
        fx.sampleProps().d[kOfxImagePropPixelAspectRatio] = { r.par };
        if ( !r.size.empty() ) {
            fx.param("size").value = r.size;
        }
        if ( !r.btmLeft.empty() ) {
            fx.param("btmLeft").value = r.btmLeft;
        }
        fx.connect(OFX::eChangeUserEdit, r.time);
        if ( !SxCheck::count(fx.value("frameRange") == r.want) ) {
            std::printf("FAIL: setSampleDefaults: %s: got (%g, %g), want (%g, %g)\n", r.what, fx.value("frameRange")[0],
                        fx.value("frameRange")[1], r.want[0], r.want[1]);
        }
        const int frames = int(r.want[1] - r.want[0] + 1.);
        if ( (frames < r.clip[1] - r.clip[0] + 1.) && (frames > 1) && (frames < 65536) ) {
            // a cap: analyzeSample() accepts the default rectangle over those frames, and refuses one frame more
            // (sampleWindow(), on an image whose bounds are the region of definition's pixels)
            const V b = fx.value("btmLeft");
            const V z = fx.value("size");
            GF::SampleRequest request;
            request.rect = { b[0], b[1], b[0] + z[0], b[1] + z[1] };
            OfxRectI bounds;
            OFX::Coords::toPixelEnclosing(r.rod, OfxPointD{ 1., 1. }, r.par, &bounds);
            SxMock::Props props;
            float pixel = 0.f;
            SxMock::setImageProps(props, &pixel, bounds, bounds, kOfxImageComponentRGBA, kOfxBitDepthFloat,
                                  kOfxImageOpaque, "cap", r.par);
            const OFX::Image img( props.handle() );
            bool accepted = true, refused = false;
            try {
                GF::Detail::sampleWindow(img, request, r.par, std::size_t(frames));
            } catch (const GF::SampleError&) {
                accepted = false;
            }
            try {
                GF::Detail::sampleWindow(img, request, r.par, std::size_t(frames) + 1);
            } catch (const GF::SampleError& e) {
                refused = std::string( e.what() ).find("the sample is too large") == 0;
            }
            check(accepted && refused, std::string("setSampleDefaults: ") + r.what +
                  ": analyzeSample() accepts the frames, and refuses one more");
        }
    }
    {
        // nothing: off the defaults
        Fixture fx(host);
        gRoD = { 0., 0., 1920., 1080. };
        fx.param("btmLeft").value = { 1., 0. };
        fx.param("frameRange").value = { 1., 2. };
        fx.connect();
        check(host.writes.empty(), "setSampleDefaults: params off their defaults are kept");
    }
    for (const V& corner : { V{ 1., 0. }, V{ 0., 1. } }) {
        Fixture fx(host);
        gRoD = { 0., 0., 1920., 1080. };
        fx.param("btmLeft").value = corner;
        fx.connect();
        check(fx.value("btmLeft") == corner && fx.value("size") == V({ 256., 256. }),
              "setSampleDefaults: a corner off its default, along x or y, keeps the rectangle");
    }
    for (const V& size : { V{ 256., 100. }, V{ 100., 256. } }) {
        Fixture fx(host);
        gRoD = { 0., 0., 1920., 1080. };
        fx.param("size").value = size;
        fx.connect();
        check(fx.value("btmLeft") == V({ 0., 0. }) && fx.value("size") == size,
              "setSampleDefaults: a size off its default, along x or y, keeps the rectangle");
    }
    for (const char* keyed : { "btmLeft", "size", "frameRange" }) {
        Fixture fx(host);
        gRoD = { 0., 0., 1920., 1080. };
        fx.param(keyed).keys = { 1. };
        fx.connect();
        const bool rectKept = fx.value("btmLeft") == V({ 0., 0. }) && fx.value("size") == V({ 256., 256. });
        const bool rangeKept = fx.value("frameRange") == V({ 1., 1. });
        check( (std::string(keyed) == "frameRange") ? (rangeKept && !rectKept) : (rectKept && !rangeKept),
               std::string("setSampleDefaults: a key on ") + keyed + " keeps it (and its rectangle), and only it");
    }
    {
        Fixture fx(host);
        const double inf = std::numeric_limits<double>::infinity();
        for (const OfxRectD& rod : { OfxRectD{ 0., 0., 0., 0. }, OfxRectD{ 0., 0., 100., 0. }, OfxRectD{ -inf, -inf, inf, inf } }) {
            gRoD = rod;
            fx.connect();
        }
        check(fx.value("btmLeft") == V({ 0., 0. }) && fx.value("size") == V({ 256., 256. }),
              "setSampleDefaults: an empty or infinite region of definition keeps the rectangle");
    }
    for (const V& range : { V{ 5., 4. }, V{ 1.2, 1.8 }, V{ -1e10, 1e10 }, V{ 1., 1e300 } }) {
        Fixture fx(host);
        gRoD = { 0., 0., 1920., 1080. };
        fx.sampleProps().d[kOfxImageEffectPropFrameRange] = range;
        fx.connect();
        check(fx.value("frameRange") == V({ 1., 1. }), "setSampleDefaults: a frame range without a whole frame, or huge, keeps the range");
    }
    {
        Fixture fx(host);
        gRoD = { 0., 0., 1920., 1080. };
        fx.connect(OFX::eChangePluginEdit);
        fx.connect(OFX::eChangeTime);
        fx.sampleProps().i[kOfxImageClipPropConnected] = { 0 };
        fx.connect();
        check(host.writes.empty() && host.editBlocksBegun == 0,
              "setSampleDefaults: nothing on a change that is not the user's, or with the Sample disconnected");
    }
}

} // namespace

int
main()
{
    checkDescribe();
    checkFinite();

    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    static OfxImageEffectSuiteV1 es = *OFX::Private::gEffectSuite;
    es.clipGetRegionOfDefinition = clipGetRegionOfDefinition;
    OFX::Private::gEffectSuite = &es;

    checkSetAnalyzedValue(host);
    checkSampleDefaults(host);
    SxMock::currentHost() = NULL;

    return SxCheck::summary("grain analyze helpers");
}
