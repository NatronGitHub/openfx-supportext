// functional_grain_analyze: GrainFit::analyzeSample() (ofxsGrainAnalyze.h), the OFX side of the grain fit, on the
// fake host of MockHost.h with a clipGetImage that gives synthetic grain.
//
// The grain is GrainOFX's model on ofxsNoise.h's noise, as in grain_fit.cpp: per channel k, the 2-octave fBm at
// Rx(-a) Ry(-a) (x par / (renderScale par size_k), y / (renderScale size_k), z_k), a = 45 degrees times the
// irregularity 0.6, z_k = frame + (1 + k) seed + irregularity / 2, no mix, added as v + n_k (v m_k + b_k) to the
// source level v of 4 strips (0.15, 0.3, 0.45 and 0.6, which keep the 8-bit sample within (0, 1)), each 256 x 256
// pixels at render scale 1, inside a margin of other grain that the sample rectangle leaves out. The canonical width
// of the grain is par size_k, so that a sample of pixel aspect ratio par has the same pixels at every par: the cases
// of par 2 check the bookkeeping of the pixel aspect ratio (the window of the canonical rectangle, and the sizes read
// back in canonical units), against Grain.cpp's convention, x par / (renderScale.x size_x). The model is built at frame
// 0 and the samples are frames 1 and 2: the statistics of the noise's planes don't depend on z.
//
// What it checks:
// - the fit: with a source, on float, 16-bit and 8-bit RGBA samples and an 8-bit RGB one, at render scales 1 and 0.5
//   and pixel aspect ratios 1 and 2, the sizes (at render scale 1, in canonical units along x: par size_k), the
//   intensities and the blacks are the generator's within kAccuracy (just above the largest errors measured on macOS,
//   printed for every case); the window is the rectangle's pixels at the render scale, and the pixel count is its area;
//   SampleResult::fitOptions has the caller's options with the render scale set, and a refit with them is the same fit;
// - a rectangle partly outside the image is measured on the image's part;
// - the pixels left out: on 8-bit and 16-bit, those with a channel at 0 or at the largest value (clipped); on every
//   depth, those of RGBA whose alpha is below 1; a float pixel at 0 or 1 is kept, and so is a float alpha of
//   1 - 2^-24 (an alpha of 1 filtered in float);
// - without a source, the local mean of kDefaultLocalMeanRadius gives the sizes, the intensities and the blacks within
//   kAccuracyLocalMean;
// - the frames: on a host with temporal clip access, the request's range within the clip's frame range is measured,
//   with the clean source of each frame (a moving plate, its strips in another order on frame 2, fits within
//   kAccuracy); the frames before the first image are skipped; a frame missing in the middle keeps the frame lags (lag
//   1 has no pair, lag 2 has); a later frame with smaller bounds adds only its pixels (its errors printed); on a host without temporal
//   access, only the current frame is fetched (onlyCurrentFrame); each frame is fetched once, and the progress
//   callback is called after each frame, the frames before the first image included, and stops the analysis when it
//   returns false (cancelled, no error, no frame measured);
//   a std::bad_alloc during the analysis is the error kOutOfMemory; the result records the render scale and whether a
//   source was given (SampleResult::renderScale, hasSource), on success and on failure;
// - the errors, by their messages: an empty rectangle, an invalid render scale, a frame range outside the clip's or
//   of more than kMaxSampleFrames (fetching nothing), no image, no clean image, a half-float or an Alpha sample, an
//   Alpha source, a rectangle outside the image or only touching its edge, a rectangle too small or of more than
//   kMaxSamplePixels (sampleWindow(), on an image of 4096 x 4097), frames or a source with another pixel aspect ratio,
//   a sample where no level has enough pixels, and a sample without grain (fit()'s SampleError, the same message as a
//   direct fit's); each says what to do, and names no clean input (each plug-in labels its own, and the shared code
//   says "the clean plate"); the errors
//   of an empty rectangle, an invalid render scale, the frame ranges and a rectangle outside the image (its region of
//   definition at every frame that has one) come from checkSampleRequest() too, which fetches no image, and
//   analyzeSample() gives them before fetching one, while the others pass checkSampleRequest(); a frame without an
//   image, whose region of definition the host fails to give or gives empty (Natron), is skipped by both; Options
//   that measure() refuses are the caller's bug: their std::invalid_argument propagates;
// - the threads: with the fake host's multithread suite on 3 and 8 threads, and with one whose multiThread fails, the
//   statistics are the same, to the bit, as without it (the measurement's tasks each write their own pair table),
//   with a source and with a local mean; each task runs once without the suite, on one CPU, on 4 threads, when
//   multiThread fails, and when called from a spawned thread (inline); a task's exception is rethrown in the calling
//   thread, the first in task order, after every task has run.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <new> // std::bad_alloc
#include <stdexcept>
#include <string>
#include <vector>

#include "MockHost.h"
#include "SxCheck.h"
#include "SxGrainField.h"

#include "ofxsGrainAnalyze.h"

namespace {
namespace GF = OFX::GrainFit;
using SxCheck::check;

constexpr double kIrregularity = 0.6;
constexpr double kSeed = 134.;
constexpr int kSide = 256; // the side of a strip, in pixels at render scale 1
constexpr int kMargin = 16; // the margin around the sample, in pixels at render scale 1
constexpr int kStrips = 4;
const std::array<double, kStrips> kLevels = { 0.15, 0.3, 0.45, 0.6 };
const std::array<double, 3> kSize = { 4., 5., 6. };
const std::array<double, 3> kIntensity = { 0.3, 0.35, 0.4 };
const std::array<double, 3> kBlack = { 0.02, 0.01, 0. };
// fit()'s SampleError for a sample without grain
const std::string kNoGrain = "the sample has no grain (it is the same as the clean plate, or flat): draw the rectangle "
                             "over a grainy area of the plate and, if a clean plate is connected, check that it is the "
                             "degrained version of the sample";

// A message for the user names no clean input: each plug-in labels its own (SeGrain's and Grain's "Sample Clean"),
// and the shared code has no label to give.
bool
namesNoCleanInput(const std::string& message)
{
    for (const char* name : { "clean input", "Sample Clean", "SampleClean" }) {
        if (message.find(name) != std::string::npos) {
            return false;
        }
    }

    return true;
}

// GrainOFX's noise of channel k at the plane point (X, Y) of frame, in noise units.
double
field(int k,
      double frame,
      double X,
      double Y)
{
    return SxGrainField::grainField(k, frame, kIrregularity, kSeed, X, Y);
}

// The model of frame 0.
const GF::Model&
model()
{
    static const GF::Model m = [] {
        GF::Model r;
        for (int k = 0; k < 3; ++k) {
            r.planes[k] = GF::planeStats([k](double X, double Y) { return field(k, 0., X, Y); });
        }
        r.hasMix = false; // GrainOFX

        return r;
    }();

    return m;
}

// An image of the fake host: its pixels, its properties, and its region of definition (its bounds, in canonical
// coordinates).
struct HostImage
{
    std::vector<unsigned char> data;
    SxMock::Props props;
    OfxRectD rod = { 0., 0., 0., 0. };
};

// What the fake host's clipGetImage gives: per clip and time, an image (none: kOfxStatFailed), and the times asked.
std::map<const void*, std::map<double, std::shared_ptr<HostImage> > > gImages;
std::map<const void*, std::vector<double> > gFetched;

OfxStatus
clipGetImage(OfxImageClipHandle clip,
             OfxTime time,
             const OfxRectD*,
             OfxPropertySetHandle* imageHandle)
{
    gFetched[clip].push_back(time);
    const auto c = gImages.find(clip);
    if ( c == gImages.end() ) {
        return kOfxStatFailed;
    }
    const auto i = c->second.find(time);
    if ( i == c->second.end() ) {
        return kOfxStatFailed;
    }
    *imageHandle = i->second->props.handle();

    return kOfxStatOK;
}

// Where the clip has no image: true gives an empty region of definition (Natron's, for a disconnected clip or a
// missing upstream region), false kOfxStatFailed (the region could not be determined).
bool gEmptyRegionWithoutImage = false;

// The clip's region of definition at time: that of its image there (none: see gEmptyRegionWithoutImage).
OfxStatus
clipGetRegionOfDefinition(OfxImageClipHandle clip,
                          OfxTime time,
                          OfxRectD* bounds)
{
    const auto c = gImages.find(clip);
    if ( c == gImages.end() || c->second.find(time) == c->second.end() ) {
        if (gEmptyRegionWithoutImage) {
            *bounds = OfxRectD{ 0., 0., 0., 0. };

            return kOfxStatOK;
        }

        return kOfxStatFailed;
    }
    *bounds = c->second.find(time)->second->rod;

    return kOfxStatOK;
}

struct Look
{
    const char* depth = kOfxBitDepthFloat;
    const char* components = kOfxImageComponentRGBA;
    double renderScale = 1.;
    double par = 1.;
    bool reversed = false; // the strips in the reverse order (a moving plate)
    bool margin = true; // the margin of other grain around the strips
    int cropRight = 0; // pixels left out of the image's right side, at the render scale
    // the first 16 pixels of row 0 with red at the largest value, of row 1 with red at 0, and of row 2 with alpha 0.5
    bool extremes = false;
    double alpha = 1.; // the alpha of RGBA, where extremes doesn't set it
};

int
bytesOf(const char* depth)
{
    return !std::strcmp(depth, kOfxBitDepthByte) ? 1 : ( !std::strcmp(depth, kOfxBitDepthShort) || !std::strcmp(depth, kOfxBitDepthHalf) ) ? 2 : 4;
}

void
store(unsigned char* p,
      const char* depth,
      double v)
{
    if ( !std::strcmp(depth, kOfxBitDepthByte) ) {
        *p = (unsigned char)std::lround(std::min(1., std::max(0., v)) * 255.);
    } else if ( !std::strcmp(depth, kOfxBitDepthShort) || !std::strcmp(depth, kOfxBitDepthHalf) ) {
        const unsigned short s = (unsigned short)std::lround(std::min(1., std::max(0., v)) * 65535.);
        std::memcpy( p, &s, sizeof(s) );
    } else {
        const float f = float(v);
        std::memcpy( p, &f, sizeof(f) );
    }
}

// The grainy sample of frame (grain = true) or its clean source: the strips over [0, kSide rs) x [0, 4 kSide rs),
// and around them, with look.margin, a margin of a brighter level with ten times the grain.
std::shared_ptr<HostImage>
makeImage(const Look& look,
          double frame,
          bool grain)
{
    std::shared_ptr<HostImage> img = std::make_shared<HostImage>();
    const double rs = look.renderScale;
    const int side = int(kSide * rs);
    const int w = side;
    const int h = side * kStrips;
    const int m = look.margin ? int(kMargin * rs) : 0;
    const OfxRectI bounds = { -m, -m, w + m - look.cropRight, h + m };
    const int nComps = !std::strcmp(look.components, kOfxImageComponentAlpha) ? 1 : !std::strcmp(look.components, kOfxImageComponentRGB) ? 3 : 4;
    const int bytes = bytesOf(look.depth);
    const int bw = bounds.x2 - bounds.x1;
    img->data.resize( std::size_t(bw) * std::size_t(bounds.y2 - bounds.y1) * std::size_t(nComps * bytes) );
    for (int y = bounds.y1; y < bounds.y2; ++y) {
        for (int x = bounds.x1; x < bounds.x2; ++x) {
            const bool inside = (x >= 0 && x < w && y >= 0 && y < h);
            const int strip = inside ? (look.reversed ? kStrips - 1 - y / side : y / side) : 0;
            const double level = inside ? kLevels[std::size_t(strip)] : 0.8;
            unsigned char* p = &img->data[( std::size_t(y - bounds.y1) * std::size_t(bw) + std::size_t(x - bounds.x1) ) * std::size_t(nComps * bytes)];
            const bool extreme = grain && look.extremes && (x >= 0) && (x < 16) && (y >= 0) && (y < 3);
            for (int c = 0; c < nComps; ++c) {
                double v = (extreme && y == 2) ? 0.5 : look.alpha;
                if (c < 3 || nComps == 1) {
                    const int k = (nComps == 1) ? 0 : c;
                    v = level;
                    if (grain) {
                        const double n = field(k, frame, x / (rs * kSize[k]), y / (rs * kSize[k])); // x par / (rs par size)
                        v += n * (level * kIntensity[k] + kBlack[k]) * (inside ? 1. : 10.);
                    }
                    if (extreme && c == 0 && y < 2) {
                        v = (y == 0) ? 1. : 0.;
                    }
                }
                store(p + c * bytes, look.depth, v);
            }
        }
    }
    SxMock::setImageProps(img->props, img->data.data(), bounds, bounds, look.components, look.depth, kOfxImageUnPreMultiplied,
                          grain ? "sample" : "source", look.par);
    img->props.d[kOfxImageEffectPropRenderScale] = { rs, rs };
    img->rod = { bounds.x1 * look.par / rs, bounds.y1 / rs, bounds.x2 * look.par / rs, bounds.y2 / rs };

    return img;
}

// The sample rectangle, in canonical coordinates.
OfxRectD
sampleRect(double par)
{
    return OfxRectD{ 0., 0., kSide * par, double(kSide * kStrips) };
}

class TestEffect
    : public OFX::ImageEffect
{
public:
    explicit TestEffect(OfxImageEffectHandle handle)
        : OFX::ImageEffect(handle)
        , sample( fetchClip("Sample") )
        , source( fetchClip(kOfxImageEffectSimpleSourceClipName) )
    {
    }

    OFX::Clip* sample;
    OFX::Clip* source;

private:
    void render(const OFX::RenderArguments& /*args*/) override {}
};

// An effect with the clips Sample and Source (its clean version), of the frame range [1, lastFrame].
struct Fixture
{
    SxMock::Effect mock;
    std::unique_ptr<TestEffect> effect;
    const void* sampleHandle;
    const void* sourceHandle;

    explicit Fixture(double lastFrame = 2.)
        : mock(NULL)
    {
        mock.addClip(kOfxImageEffectOutputClipName);
        mock.addClip(kOfxImageEffectSimpleSourceClipName).d[kOfxImageEffectPropFrameRange] = { 1., lastFrame };
        mock.addClip("Sample").d[kOfxImageEffectPropFrameRange] = { 1., lastFrame };
        sampleHandle = mock.clips["Sample"].get();
        sourceHandle = mock.clips[kOfxImageEffectSimpleSourceClipName].get();
        effect.reset( new TestEffect( mock.handle() ) );
        gImages.clear();
        gFetched.clear();
    }

    // the sample and its source of look at frame
    void add(const Look& look,
             double frame,
             bool withSource = true)
    {
        gImages[sampleHandle][frame] = makeImage(look, frame, true);
        if (withSource) {
            gImages[sourceHandle][frame] = makeImage(look, frame, false);
        }
    }

    GF::SampleResult analyze(const GF::SampleRequest& request,
                             bool withSource = true,
                             const GF::MeasureOptions& options = GF::MeasureOptions(),
                             const GF::FitOptions& fitOptions = GF::FitOptions())
    {
        return GF::analyzeSample(*effect->sample, withSource ? effect->source : nullptr, request, model(), options, fitOptions);
    }
};

GF::SampleRequest
request(double first,
        double last,
        double par = 1.,
        double rs = 1.)
{
    GF::SampleRequest r;
    r.rect = sampleRect(par);
    r.time = first;
    r.renderScale = { rs, rs };
    r.firstFrame = int(first);
    r.lastFrame = int(last);

    return r;
}

// The largest errors allowed (just above the largest measured on macOS, Apple clang, printed; the noise is synthetic and
// deterministic, so other platforms differ by rounding only): the relative error of the sizes and the intensities, and
// the error of the blacks.
struct Bounds
{
    double size, intensity, black;
};
const Bounds kAccuracy = { 0.016, 0.0096, 0.001 }; // with a source, at render scales 1 and 0.5
const Bounds kAccuracyLocalMean = { 0.105, 0.04, 0.0052 }; // without a source

struct Errors
{
    double size = 0., intensity = 0., black = 0.;
};

// The errors of a fit of a sample of pixel aspect ratio par (whose canonical widths are par kSize), printed.
Errors
errorsOf(const std::string& id,
         const GF::Fit& f,
         double par = 1.)
{
    Errors e;
    for (int k = 0; k < 3; ++k) {
        e.size = std::max( { e.size, std::abs(f.sizeX[k] / (par * kSize[k]) - 1.), std::abs(f.sizeY[k] / kSize[k] - 1.) } );
        e.intensity = std::max( e.intensity, std::abs(f.intensity[k] / kIntensity[k] - 1.) );
        e.black = std::max( e.black, std::abs(f.black[k] - kBlack[k]) );
    }
    std::printf("%s: size error %.4f, intensity error %.4f, black error %.4f\n", id.c_str(), e.size, e.intensity, e.black);

    return e;
}

void
checkAccuracy(const std::string& id,
              const GF::SampleResult& r,
              double par = 1.)
{
    check(r.ok, id, r.error.c_str());
    if (!r.ok) {
        return;
    }
    const Errors e = errorsOf(id, r.fit, par);
    check(e.size <= kAccuracy.size, id, "the sizes");
    check(e.intensity <= kAccuracy.intensity, id, "the intensities");
    check(e.black <= kAccuracy.black, id, "the blacks");
}

void
checkFit()
{
    struct Case
    {
        const char* depth;
        const char* components;
        double rs, par;
    };
    const Case cases[] = {
        { kOfxBitDepthFloat, kOfxImageComponentRGBA, 1., 1. },
        { kOfxBitDepthFloat, kOfxImageComponentRGBA, 1., 2. },
        { kOfxBitDepthFloat, kOfxImageComponentRGBA, 0.5, 1. },
        { kOfxBitDepthFloat, kOfxImageComponentRGBA, 0.5, 2. },
        { kOfxBitDepthShort, kOfxImageComponentRGBA, 1., 1. },
        { kOfxBitDepthShort, kOfxImageComponentRGBA, 0.5, 1. },
        { kOfxBitDepthByte, kOfxImageComponentRGBA, 1., 1. },
        { kOfxBitDepthByte, kOfxImageComponentRGBA, 0.5, 1. },
        { kOfxBitDepthByte, kOfxImageComponentRGB, 1., 1. },
    };
    for (const Case& c : cases) {
        Fixture fx;
        Look look;
        look.depth = c.depth;
        look.components = c.components;
        look.renderScale = c.rs;
        look.par = c.par;
        fx.add(look, 1.);
        const GF::SampleResult r = fx.analyze( request(1., 1., c.par, c.rs) );
        char id[128];
        std::snprintf(id, sizeof(id), "%s %s, render scale %g, par %g", c.depth, c.components, c.rs, c.par);
        checkAccuracy(id, r, c.par);
        const int w = int(kSide * c.rs);
        const int h = w * kStrips;
        check(r.window.x1 == 0 && r.window.y1 == 0 && r.window.x2 == w && r.window.y2 == h, id, "the window is the rectangle's pixels");
        check(r.pixelCount == std::int64_t(w) * h, id, "every pixel of the window is measured");
        check(r.stats.levels.size() == kLevels.size(), id, "one level per strip");
        check(r.pixelAspectRatio == c.par, id, "the pixel aspect ratio");
        check(r.renderScale.x == c.rs && r.renderScale.y == c.rs && r.hasSource, id, "the render scale and the source, recorded");
        // the fit's options, kept for a refit: the render scale over the pixel aspect ratio along x
        check(r.fitOptions.renderScale == std::array<double, 2>{ { c.rs / c.par, c.rs } }, id, "the fit's options: the render scale");
        const GF::Fit refit = GF::fit(r.stats, model(), r.fitOptions);
        check(refit.sizeX == r.fit.sizeX && refit.sizeY == r.fit.sizeY && refit.intensity == r.fit.intensity && refit.black == r.fit.black,
              id, "a refit with the result's options is the same fit");
    }
    {
        // the caller's fit options are kept, with the render scale set
        Fixture fx;
        fx.add(Look(), 1.);
        GF::FitOptions options;
        options.identifyBlur = false;
        options.nonNegativeIntensity = true;
        options.fixedMix = 0.;
        options.renderScale = { { 3., 3. } }; // (replaced)
        const GF::SampleResult r = fx.analyze(request(1., 1.), true, GF::MeasureOptions(), options);
        check(r.ok && !r.fitOptions.identifyBlur && r.fitOptions.nonNegativeIntensity && r.fitOptions.fixedMix == 0. &&
              r.fitOptions.renderScale == std::array<double, 2>{ { 1., 1. } }, "fit options", "kept, with the render scale set");
    }
    {
        // a rectangle past the right edge of an image without a margin: its part on the image
        Fixture fx;
        Look look;
        look.margin = false;
        fx.add(look, 1.);
        GF::SampleRequest req = request(1., 1.);
        req.rect.x2 += 1000.;
        const GF::SampleResult r = fx.analyze(req);
        checkAccuracy("partly outside", r);
        check(r.window.x2 == kSide && r.pixelCount == std::int64_t(kSide) * kSide * kStrips, "partly outside", "the window is the image's part");
    }
}

void
checkLeftOut()
{
    // 16 pixels with red at the largest value, 16 at 0, and 16 with alpha 0.5
    const struct
    {
        const char* depth;
        int leftOut;
    } cases[] = { { kOfxBitDepthByte, 48 }, { kOfxBitDepthShort, 48 }, { kOfxBitDepthFloat, 16 } };
    for (const auto& c : cases) {
        Fixture fx;
        Look look;
        look.depth = c.depth;
        look.extremes = true;
        fx.add(look, 1.);
        const GF::SampleResult r = fx.analyze( request(1., 1.) );
        const std::string id = std::string("left out, ") + c.depth;
        check(r.ok, id, r.error.c_str());
        check(r.pixelCount == std::int64_t(kSide) * kSide * kStrips - c.leftOut, id, "the clipped and transparent pixels are left out");
    }
    {
        // a float alpha of 1 - 2^-24, which an alpha of 1 filtered in float often is, is opaque
        Fixture fx;
        Look look;
        look.alpha = 1. - std::ldexp(1., -24);
        fx.add(look, 1.);
        const GF::SampleResult r = fx.analyze( request(1., 1.) );
        check(r.ok, "alpha 1 - 2^-24", r.error.c_str());
        check(r.pixelCount == std::int64_t(kSide) * kSide * kStrips, "alpha 1 - 2^-24", "every pixel is measured");
    }
}

void
checkLocalMean()
{
    Fixture fx;
    fx.add(Look(), 1., false);
    const GF::SampleResult r = fx.analyze(request(1., 1.), false);
    check(r.ok, "local mean", r.error.c_str());
    if (r.ok) {
        const Errors e = errorsOf("local mean", r.fit);
        check(e.size <= kAccuracyLocalMean.size, "local mean", "the sizes");
        check(e.intensity <= kAccuracyLocalMean.intensity, "local mean", "the intensities");
        check(e.black <= kAccuracyLocalMean.black, "local mean", "the blacks");
    }
    check(gFetched[fx.sourceHandle].empty(), "local mean", "no source fetched");
    check(!r.hasSource, "local mean", "no source, recorded");
}

// Every statistic of a and b, compared exactly.
bool
sameStats(const GF::SampleStats& a,
          const GF::SampleStats& b)
{
    if ( a.levels.size() != b.levels.size() ) {
        return false;
    }
    for (std::size_t i = 0; i < a.levels.size(); ++i) {
        const GF::LevelStats& x = a.levels[i];
        const GF::LevelStats& y = b.levels[i];
        bool same = x.pixelCount == y.pixelCount && x.level == y.level && x.sigma == y.sigma && x.skew == y.skew &&
                    x.corr == y.corr;
        for (std::size_t c = 0; c < 3; ++c) {
            same = same && x.acovX[c] == y.acovX[c] && x.acovY[c] == y.acovY[c];
            for (std::size_t k = 0; k < x.frameCorr[c].size(); ++k) {
                same = same && ( x.frameCorr[c][k] == y.frameCorr[c][k] ||
                                 (std::isnan(x.frameCorr[c][k]) && std::isnan(y.frameCorr[c][k])) );
            }
        }
        if (!same) {
            return false;
        }
    }

    return true;
}

// The measurement's tasks on the host's threads: the same statistics, to the bit, on 3 and 8 threads, and with a
// host whose multiThread fails, as without the multithread suite, with a source and with a local mean, over 2 frames
// with a frame lag; each task runs once without the suite, on one CPU, on 4 threads, when multiThread fails and from
// spawned threads; a task's exception is rethrown in the calling thread once every other task has run.
void
checkThreads()
{
    for (bool withSource : { true, false }) {
        Fixture fx;
        fx.add(Look(), 1., withSource);
        Look moved;
        moved.reversed = true;
        fx.add(moved, 2., withSource);
        GF::MeasureOptions options;
        options.frameLags = { 1 };
        const char* what = withSource ? "threads, source" : "threads, local mean";
        SxMock::setThreads(0);
        const GF::SampleResult one = fx.analyze(request(1., 2.), withSource, options);
        check(one.ok, what, one.error.c_str());
        for (unsigned threads : { 3u, 8u }) {
            SxMock::setThreads(threads);
            const GF::SampleResult r = fx.analyze(request(1., 2.), withSource, options);
            check(r.ok && sameStats(one.stats, r.stats), what,
                  ("the same statistics on " + std::to_string(threads) + " threads").c_str());
        }
        if (withSource) {
            // a host whose multiThread fails: the calling thread runs the tasks
            SxMock::setThreads(4);
            SxMock::setThreadsRefused(true);
            const GF::SampleResult r = fx.analyze(request(1., 2.), withSource, options);
            SxMock::setThreadsRefused(false);
            check(r.ok && sameStats(one.stats, r.stats), what, "the same statistics when multiThread fails");
        }
        SxMock::setThreads(0);
    }
    // each task once: without the suite, on one CPU, on 4 threads, when multiThread fails, and from the threads of
    // another runTasksOnHostThreads (spawned threads run their tasks inline)
    const auto onceEach = [](const char* how, unsigned threads, bool refused, bool nested) {
        SxMock::setThreads(threads);
        SxMock::setThreadsRefused(refused);
        std::vector<std::atomic<int> > ran(nested ? 4 * 8 : 32);
        if (nested) {
            GF::Detail::runTasksOnHostThreads(4, [&ran](int outer) {
                GF::Detail::runTasksOnHostThreads( 8, [&ran, outer](int k) { ++ran[std::size_t(outer * 8 + k)]; } );
            });
        } else {
            GF::Detail::runTasksOnHostThreads( 32, [&ran](int k) { ++ran[std::size_t(k)]; } );
        }
        SxMock::setThreadsRefused(false);
        SxMock::setThreads(0);
        bool once = true;
        for (const std::atomic<int>& n : ran) {
            once = once && n == 1;
        }
        check(once, "tasks", (std::string(how) + ": every task runs once").c_str());
    };
    onceEach("no multithread suite", 0, false, false);
    onceEach("one CPU", 1, false, false);
    onceEach("4 threads", 4, false, false);
    onceEach("multiThread fails", 4, true, false);
    onceEach("nested in spawned threads", 4, false, true);
    for (unsigned threads : { 0u, 4u }) {
        SxMock::setThreads(threads);
        std::vector<int> ran(16, 0);
        bool rethrown = false;
        try {
            GF::Detail::runTasksOnHostThreads(16, [&ran](int k) {
                ++ran[std::size_t(k)];
                if (k == 5 || k == 9) {
                    throw std::runtime_error( "task " + std::to_string(k) );
                }
            });
        } catch (const std::runtime_error& e) {
            rethrown = std::string( e.what() ) == "task 5";
        }
        const std::string what = "task exceptions, " + std::to_string(threads) + " threads";
        check(rethrown, what.c_str(), "the first task's exception is rethrown");
        check(std::count(ran.begin(), ran.end(), 1) == 16, what.c_str(), "every task ran once");
    }
    SxMock::setThreads(0);
}

void
checkFrames()
{
    OFX::ImageEffectHostDescription* hd = OFX::getImageEffectHostDescription();
    hd->temporalClipAccess = true;
    {
        // the request 0..3 (either order) within the clip's 1..2, the sources of both frames fetched, and the progress
        Fixture fx;
        fx.add(Look(), 1.);
        fx.add(Look(), 2.);
        GF::SampleRequest req = request(3., 0.);
        std::vector<double> progress;
        req.progress = [&progress](double f) { progress.push_back(f); return true; };
        const GF::SampleResult r = fx.analyze(req);
        checkAccuracy("two frames", r);
        check( (r.frames == std::vector<double>{ 1., 2. }), "two frames", "the frames of the clip's range are measured" );
        check( (gFetched[fx.sampleHandle] == std::vector<double>{ 1., 2. }), "two frames", "only the clip's range is fetched" );
        check( (gFetched[fx.sourceHandle] == std::vector<double>{ 1., 2. }), "two frames", "the source of each frame is fetched" );
        check( (progress == std::vector<double>{ 0.5, 1. }), "two frames", "the progress after each frame" );
        check(!r.onlyCurrentFrame, "two frames", "temporal access");
        check(r.pixelCount == 2 * std::int64_t(kSide) * kSide * kStrips, "two frames", "the pixels of both frames");
    }
    {
        // a moving plate: frame 2 has the strips in the reverse order, and its own clean source
        Fixture fx;
        fx.add(Look(), 1.);
        Look moved;
        moved.reversed = true;
        fx.add(moved, 2.);
        checkAccuracy( "moving plate", fx.analyze( request(1., 2.) ) );
    }
    {
        // the frames before the first image are skipped
        Fixture fx;
        fx.add(Look(), 2.);
        const GF::SampleResult r = fx.analyze( request(1., 2.) );
        check(r.ok, "first frame missing", r.error.c_str());
        check( (r.frames == std::vector<double>{ 2. }), "first frame missing", "the frame without an image is skipped" );
    }
    {
        // a gap in the middle keeps the lags in time: lag 1 has no pair, lag 2 has
        Fixture fx(3.);
        fx.add(Look(), 1.);
        fx.add(Look(), 3.);
        GF::MeasureOptions options;
        options.frameLags = { 1, 2 };
        const GF::SampleResult r = fx.analyze(request(1., 3.), true, options);
        check(r.ok, "gap", r.error.c_str());
        check( (r.frames == std::vector<double>{ 1., 3. }), "gap", "the frames with an image" );
        bool lag1 = true, lag2 = true;
        for (const GF::LevelStats& l : r.stats.levels) {
            for (int c = 0; c < 3; ++c) {
                lag1 = lag1 && std::isnan(l.frameCorr[c][0]);
                lag2 = lag2 && std::isfinite(l.frameCorr[c][1]) && std::abs(l.frameCorr[c][1]) < 0.1;
            }
        }
        check(lag1, "gap", "lag 1 has no pair across the gap");
        check(lag2, "gap", "lag 2 pairs frames 1 and 3 (which hardly correlate)");
        check(r.pixelCount == 2 * std::int64_t(kSide) * kSide * kStrips, "gap", "the pixels of the two frames");
    }
    {
        // a later frame with smaller bounds adds only its pixels
        Fixture fx;
        fx.add(Look(), 1.);
        Look cropped;
        cropped.margin = false;
        cropped.cropRight = 64;
        fx.add(cropped, 2.);
        const GF::SampleResult r = fx.analyze( request(1., 2.) );
        // (its errors are printed, not bounded: the left-out columns make it another sample, whose sampling error
        // differs from the bounds' cases)
        check(r.ok, "smaller second frame", r.error.c_str());
        if (r.ok) {
            errorsOf("smaller second frame", r.fit);
        }
        check(r.pixelCount == std::int64_t(2 * kSide - 64) * kSide * kStrips, "smaller second frame", "only the pixels of its bounds");
    }
    {
        // a progress callback that returns false stops after the first frame
        Fixture fx;
        fx.add(Look(), 1.);
        fx.add(Look(), 2.);
        GF::SampleRequest req = request(1., 2.);
        req.progress = [](double) { return false; };
        const GF::SampleResult r = fx.analyze(req);
        check(!r.ok && r.cancelled && r.error.empty(), "cancel", "cancelled, not an error");
        check( (gFetched[fx.sampleHandle] == std::vector<double>{ 1. }), "cancel", "stops after the first frame" );
    }
    {
        // a cancel after a measured frame stops the analysis too, and reports no frame
        Fixture fx(3.);
        fx.add(Look(), 1.);
        fx.add(Look(), 2.);
        fx.add(Look(), 3.);
        GF::SampleRequest req = request(1., 3.);
        req.progress = [](double f) { return f < 0.5; };
        const GF::SampleResult r = fx.analyze(req);
        check(!r.ok && r.cancelled && r.error.empty() && r.frames.empty(), "cancel after a measured frame",
              "cancelled, not an error, no frame reported");
        check( (gFetched[fx.sampleHandle] == std::vector<double>{ 1., 2. }), "cancel after a measured frame",
               "stops after the second frame" );
    }
    {
        // running out of memory is an error for the user, with the request's render scale still recorded
        Fixture fx;
        fx.add(Look(), 1.);
        fx.add(Look(), 2.);
        GF::SampleRequest req = request(1., 2.);
        req.renderScale = { 1., 1. };
        req.progress = [](double) -> bool { throw std::bad_alloc(); };
        const GF::SampleResult r = fx.analyze(req);
        check(!r.ok && !r.cancelled && r.error == GF::kOutOfMemory, "bad_alloc", "kOutOfMemory");
        check(r.renderScale.x == 1. && r.hasSource, "bad_alloc", "the render scale and the source, recorded");
    }
    {
        // the frames before the first image report their progress too, and can be cancelled
        Fixture fx;
        fx.add(Look(), 2.);
        GF::SampleRequest req = request(1., 2.);
        std::vector<double> progress;
        req.progress = [&progress](double f) { progress.push_back(f); return false; };
        const GF::SampleResult r = fx.analyze(req);
        check(!r.ok && r.cancelled && r.error.empty(), "cancel before the first image", "cancelled, not an error");
        check( (progress == std::vector<double>{ 0.5 }), "cancel before the first image", "the progress of the frame without an image" );
        check( (gFetched[fx.sampleHandle] == std::vector<double>{ 1. }), "cancel before the first image", "stops after that frame" );
    }
    {
        // no temporal access: the current frame only
        hd->temporalClipAccess = false;
        Fixture fx;
        fx.add(Look(), 2.);
        GF::SampleRequest req = request(1., 2.);
        req.time = 2.;
        const GF::SampleResult r = fx.analyze(req);
        check(r.ok, "no temporal access", r.error.c_str());
        check(r.onlyCurrentFrame, "no temporal access", "onlyCurrentFrame");
        check( (gFetched[fx.sampleHandle] == std::vector<double>{ 2. }), "no temporal access", "only the current frame is fetched" );
        hd->temporalClipAccess = true;
    }
}

void
checkErrors()
{
    struct Case
    {
        const char* id;
        std::vector<Look> samples; // frames 1, 2...
        bool sources; // a source at each frame
        OfxRectD rect;
        double first, last, lastClipFrame;
        OfxPointD renderScale;
        const char* message;
    };
    Look half;
    half.depth = kOfxBitDepthHalf;
    Look alpha;
    alpha.components = kOfxImageComponentAlpha;
    Look wide;
    wide.par = 2.;
    const OfxRectD rect = sampleRect(1.);
    const double edge = kSide + kMargin; // the image's right edge
    const OfxPointD one = { 1., 1. };
    const Case cases[] = {
        { "empty rectangle", { Look() }, true, OfxRectD{ 10., 10., 10., 20. }, 1, 1, 2, one,
          "the sample rectangle is empty: draw it over a flat area of the Sample input" },
        { "render scale", { Look() }, true, rect, 1, 1, 2, OfxPointD{ 0., 1. },
          "the render scale is not finite and positive: analyze at full resolution" },
        { "frame range", { Look() }, true, rect, 5, 6, 2, one,
          "no frame of the frame range is in the Sample input's frame range: choose frames within the Sample input's "
          "range" },
        { "frame range too long", { Look() }, true, rect, 1, 65537, 65537, one, "the frame range is too long: analyze fewer frames" },
        { "no image", {}, true, rect, 1, 1, 2, one, "the Sample input gave no image in the frame range: choose frames within its range" },
        { "no clean image", { Look() }, false, rect, 1, 1, 2, one,
          "the clean plate gave no image at frame 1: connect a clean plate that covers the frame range, or disconnect it" },
        { "half float", { half }, true, rect, 1, 1, 2, one, "the Sample input is not 8-bit, 16-bit or float: convert it to float" },
        { "alpha", { alpha }, true, rect, 1, 1, 2, one, "the Sample input is neither RGB nor RGBA: convert it to RGBA" },
        { "outside", { Look() }, true, OfxRectD{ 5000., 5000., 5100., 5100. }, 1, 1, 2, one,
          "the sample rectangle is outside the Sample input's image: move it over the image" },
        { "touching the edge", { Look() }, true, OfxRectD{ edge, 0., edge + 100., 100. }, 1, 1, 2, one,
          "the sample rectangle is outside the Sample input's image: move it over the image" },
        { "too small", { Look() }, true, OfxRectD{ 0., 0., 10., 100. }, 1, 1, 2, one,
          "the sample rectangle is too small (10 x 100 pixels at the current render scale, and at least 16 x 16 are needed): "
          "draw a larger rectangle" },
        { "frames of another par", { Look(), wide }, true, rect, 1, 2, 2, one,
          "the frames of the Sample input have different pixel aspect ratios: analyze frames of one pixel aspect ratio" },
        { "no level", { Look() }, true, OfxRectD{ 0., 0., 16., 16. }, 1, 1, 2, one,
          "no part of the sample could be measured (each brightness level needs at least 64 pixels that are opaque, not "
          "clipped and above Minimum): draw the rectangle over a larger flat area" },
    };
    for (const Case& c : cases) {
        Fixture fx(c.lastClipFrame);
        for (std::size_t f = 0; f < c.samples.size(); ++f) {
            fx.add(c.samples[f], double(f + 1), c.sources);
        }
        GF::SampleRequest req = request(c.first, c.last);
        req.rect = c.rect;
        req.renderScale = c.renderScale;
        GF::MeasureOptions options;
        options.minimum = { 1., 1., 1. }; // (only the "no level" case reaches the measure)
        // checkSampleRequest(), which analyzeSample() calls first, fetches no image and gives the same messages
        std::string early;
        try {
            GF::checkSampleRequest(*fx.effect->sample, req);
        } catch (const GF::SampleError& e) {
            early = e.what();
        }
        const std::string id = c.id;
        const bool checked = (id == "empty rectangle" || id == "render scale" || id == "frame range" || id == "frame range too long" ||
                              id == "outside" || id == "touching the edge");
        check(early == (checked ? c.message : ""), c.id, ("checkSampleRequest's message: \"" + early + "\"").c_str());
        check(gFetched[fx.sampleHandle].empty(), c.id, "checkSampleRequest fetches no image");
        const GF::SampleResult r = fx.analyze(req, true, std::string(c.id) == "no level" ? options : GF::MeasureOptions());
        check(!r.ok && r.error == c.message, c.id, ("the message: \"" + r.error + "\"").c_str());
        check(namesNoCleanInput(r.error), c.id, "the message names no clean input");
        if (checked) {
            check(gFetched[fx.sampleHandle].empty(), c.id, "analyzeSample fails before fetching");
        }
        if (std::string(c.id) == "frame range too long") {
            check(gFetched[fx.sampleHandle].empty(), c.id, "nothing is fetched");
        }
    }
    {
        // a window of more than kMaxSamplePixels pixels is refused (an image of 4096 x 4097: its bounds only, no pixels)
        for (int rows : { 4096, 4097 }) {
            SxMock::Props props;
            float pixel = 0.f;
            const OfxRectI bounds = { 0, 0, 4096, rows };
            SxMock::setImageProps(props, &pixel, bounds, bounds, kOfxImageComponentRGBA, kOfxBitDepthFloat, kOfxImageOpaque,
                                  "large", 1.);
            const OFX::Image img( props.handle() );
            GF::SampleRequest req;
            req.rect = { 0., 0., 4096., double(rows) };
            std::string error;
            try {
                GF::Detail::sampleWindow(img, req, 1.);
            } catch (const GF::SampleError& e) {
                error = e.what();
            }
            check(error == ( (rows == 4096) ? std::string() : std::string("the sample rectangle is too large (4096 x 4097 pixels at "
                                                                            "the current render scale, and at most 16777216 are "
                                                                            "allowed): draw a smaller rectangle") ),
                  "too large", ("the window of 4096 x " + std::to_string(rows) + ": \"" + error + "\"").c_str());
        }
    }
    // the region of definition of a frame without an image, kOfxStatFailed or empty (Natron's): checkSampleRequest()
    // checks the next frames, and refuses the rectangle only if it is outside the region of every frame that has one
    for (bool empty : { false, true }) {
        gEmptyRegionWithoutImage = empty;
        const std::string host = empty ? "an empty region without an image" : "kOfxStatFailed without an image";
        auto checked = [](Fixture& fx, const GF::SampleRequest& req) {
            try {
                GF::checkSampleRequest(*fx.effect->sample, req);
            } catch (const GF::SampleError& e) {
                return std::string( e.what() );
            }

            return std::string();
        };
        {
            // no image at the first frame: the range is analyzed from the second
            Fixture fx;
            fx.add(Look(), 2.);
            const GF::SampleRequest req = request(1., 2.);
            check(checked(fx, req).empty(), "first frame without an image", (host + ": checkSampleRequest accepts it").c_str());
            const GF::SampleResult r = fx.analyze(req);
            check(r.ok, "first frame without an image", (host + ": " + r.error).c_str());
        }
        {
            // no image at all: analyzeSample()'s message
            Fixture fx;
            const GF::SampleRequest req = request(1., 1.);
            check(checked(fx, req).empty(), "no image", (host + ": checkSampleRequest accepts it").c_str());
            const GF::SampleResult r = fx.analyze(req);
            check(!r.ok && r.error == "the Sample input gave no image in the frame range: choose frames within its range",
                  "no image", (host + ": the message: \"" + r.error + "\"").c_str());
        }
        {
            // outside the image of the second frame, the first without one: refused before any fetch with an empty
            // region, while kOfxStatFailed leaves it to the images
            Fixture fx;
            fx.add(Look(), 2.);
            GF::SampleRequest req = request(1., 2.);
            req.rect = OfxRectD{ 5000., 5000., 5100., 5100. };
            check(checked(fx, req) == (empty ? GF::kOutsideImage : ""), "outside, first frame without an image",
                  (host + ": checkSampleRequest's message").c_str());
            const GF::SampleResult r = fx.analyze(req);
            check(!r.ok && r.error == GF::kOutsideImage, "outside, first frame without an image", (host + ": the message").c_str());
            check(gFetched[fx.sampleHandle].empty() == empty, "outside, first frame without an image",
                  (host + ": fetched only without a region").c_str());
        }
    }
    gEmptyRegionWithoutImage = false;
    {
        // a source of another pixel aspect ratio
        Fixture fx;
        fx.add(Look(), 1., false);
        Look w;
        w.par = 2.;
        gImages[fx.sourceHandle][1.] = makeImage(w, 1., false);
        const GF::SampleResult r = fx.analyze( request(1., 1.) );
        check(!r.ok && r.error == "the clean plate and the Sample input have different pixel aspect ratios: give them the same one",
              "source of another par", ("the message: \"" + r.error + "\"").c_str());
        check(namesNoCleanInput(r.error), "source of another par", "the message names no clean input");
    }
    {
        // an Alpha source
        Fixture fx;
        fx.add(Look(), 1., false);
        Look a;
        a.components = kOfxImageComponentAlpha;
        gImages[fx.sourceHandle][1.] = makeImage(a, 1., false);
        const GF::SampleResult r = fx.analyze( request(1., 1.) );
        check(!r.ok && r.error == "the clean plate is neither RGB nor RGBA: convert it to RGBA", "Alpha source",
              ("the message: \"" + r.error + "\"").c_str());
    }
    {
        // a sample without grain (the clean plate as the sample): fit()'s SampleError, whose message a direct fit gives too
        Fixture fx;
        fx.add(Look(), 1., true);
        gImages[fx.sampleHandle][1.] = makeImage(Look(), 1., false);
        const GF::SampleResult r = fx.analyze( request(1., 1.) );
        std::string direct;
        try {
            GF::fit( r.stats, model() );
        } catch (const GF::SampleError& e) {
            direct = e.what();
        }
        check(!r.ok && r.error == kNoGrain && direct == r.error,
              "no grain", ("the message: \"" + r.error + "\", a direct fit's: \"" + direct + "\"").c_str());
        check(namesNoCleanInput(r.error), "no grain", "the message names no clean input");
    }
    {
        // options that measure() refuses are the caller's bug: its std::invalid_argument propagates, not a SampleError
        Fixture fx;
        fx.add(Look(), 1., true);
        GF::MeasureOptions options;
        options.levelBins = 0;
        bool propagated = false;
        try {
            fx.analyze(request(1., 1.), true, options);
        } catch (const GF::SampleError&) {
        } catch (const std::invalid_argument&) {
            propagated = true;
        }
        check(propagated, "measure() refuses the options", "its std::invalid_argument propagates");
    }
}
} // namespace

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    static OfxImageEffectSuiteV1 es = *OFX::Private::gEffectSuite;
    es.clipGetImage = clipGetImage;
    es.clipGetRegionOfDefinition = clipGetRegionOfDefinition;
    OFX::Private::gEffectSuite = &es;
    OFX::getImageEffectHostDescription()->temporalClipAccess = true;

    checkFit();
    checkLeftOut();
    checkLocalMean();
    checkFrames();
    checkThreads();
    checkErrors();

    return SxCheck::summary("grain analyze");
}
