// functional_transform3x3_clamp: Transform3x3's Clamp and Deringing with eFilterClampNegative (the new versions).
// With Downscale Filtering Rows, Clamp renders as the reference host's Transform with its Clamp: the filter across
// the row of the output, set to 0 where negative, then along the row, set to 0 where negative (the source is not
// clipped). With the other options, it is the render without Clamp, set to 0 where negative. With every filter, and
// nothing above 0 is clamped. Deringing is the range clamp per pass: each pass is clamped to the range of the
// values it read.
//
// What it checks, on the reference's scenes in transform3x3_clamp_parity.h (steps with negative values, values
// above 1 and both, Lanczos6, Cubic and Keys, a rotation by 30 degrees, a translation and a scale by 0.5, Clamp off
// and on, Black Outside with a box, and Mix 0.5, where the reference keeps the negative values of the source that it
// mixes with the clipped result), through transform3x3InterpolateRow, the output clipped and mixed as
// Transform3x3Processor does; the steps with negative values are along x,
// and along y, where clipping the source and clipping after the first pass of Rows (along the source columns)
// differ:
// - Rows, Clamp on and off, against the reference, in R, G, B and A at every pixel of each window, within
//   kRowsTolerance; with the box, at the output pixels whose source position is in the box grown by Black Outside's
//   black pixel: the reference sets the others to 0, where Rows filters the edge;
// - Rows, Clamp on: no output value is negative, and B of the steps 2 -> 3 (whose ringing stays above 0) is the
//   render with Clamp off, within 1e-6: a range clamp would clamp it to [2, 3];
// - Supersampling, Exact and Feline, Clamp on: the render with Clamp off, set to 0 where negative, bit for bit; their distance
//   from the reference (they filter in other passes than the reference's) is printed, not checked; the same with
//   Deringing on in both renders;
// - Deringing alone: Supersampling and Feline (and Exact where the scene doesn't scale down) bit for bit as the released
//   versions' Clamp (eFilterClampSourceRange), which is already separable there.
// On scenes of its own, Lanczos6, with Deringing (separable in Exact and Rows), Clamp off and on:
// - Exact scaled down by 2 along x, of steps along y under a pattern that alternates along x (so that the rows'
//   range is wider than their results'), and Rows scaled down by 2 along y, of steps along x under a pattern that
//   alternates along y: the render against a reference computed here from the same taps, which clamps each pass to
//   the range of the values it read (Exact the source rows first, Rows across the output row first), within 1e-6;
//   the result is within the last pass's 1D range, Deringing changes the render, and the 2D range (all the taps)
//   would not clamp some pixels that the 1D range clamps (so that a 2D clamp fails the check against the reference);
// - Exact's axis-aligned two-pass render (OfxsFilterPrefilterSeparable) with Deringing, which then sums the rows
//   first: bit for bit the per-pixel render, scaled down along x, along y and with the axes swapped, at the source's
//   edges, with and without Black Outside, also with a NaN block;
// - a NaN block: with Deringing (Supersampling, Exact, Feline, Rows and per pixel, Clamp off and on), NaN exactly where the
//   render without it is NaN, and no infinity (an empty range doesn't clamp); Feline's lazy render, NaN where the
//   per-pixel one is;
// - the order: on a diagonal edge, scaled by 1/1.7 and 1/1.3, the largest difference between clamping the rows first
//   and the columns first (Exact), and across the row first and along it first (Rows), is printed, not checked.
// - ofxsFilterClampFromMajor and ofxsFilterClampsRange (static_assert).
//
// Why: the Clamp of the plug-ins' new versions exists to render as the reference does, and Deringing to limit the
// ringing one pass at a time; transform3x3_paths checks that every path computes the per-pixel definition, not that
// the definition is the reference's or separable.
//
// Prints one line per failed check and the largest differences, and exits with 0 if all passed.
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

#include "MockHost.h"

#include "ofxsFilter.h"
#include "ofxsMaskMix.h"
#include "ofxsTransform3x3Processor.h"

#include "transform3x3_clamp_parity.h"

namespace {

constexpr double kRowsTolerance = 1e-6;

static_assert(OFX::ofxsFilterClampFromMajor(1, 2) == OFX::FilterClampEnum::eFilterClampSourceRange, "released major");
static_assert(OFX::ofxsFilterClampFromMajor(2, 2) == OFX::FilterClampEnum::eFilterClampNegative, "new major");
static_assert(OFX::ofxsFilterClampFromMajor(3, 2) == OFX::FilterClampEnum::eFilterClampNegative, "later major");
static_assert(!OFX::ofxsFilterClipsNegative(false, OFX::FilterClampEnum::eFilterClampNegative), "Clamp off");
static_assert(!OFX::ofxsFilterClipsNegative(true, OFX::FilterClampEnum::eFilterClampSourceRange), "old mode");
static_assert(OFX::ofxsFilterClampsRange(true, false, OFX::FilterClampEnum::eFilterClampSourceRange), "released Clamp");
static_assert(!OFX::ofxsFilterClampsRange(false, true, OFX::FilterClampEnum::eFilterClampSourceRange), "no Deringing");
static_assert(!OFX::ofxsFilterClampsRange(true, false, OFX::FilterClampEnum::eFilterClampNegative), "new Clamp clips");
static_assert(OFX::ofxsFilterClampsRange(false, true, OFX::FilterClampEnum::eFilterClampNegative), "Deringing");

// The source of a scene, float RGBA, [270, 330)^2 (the steps, whose edges extend them), or the box [250, 350)^2
struct Source
{
    int x1, y1, x2, y2;
    std::vector<float> data;
    SxMock::Props props;
    std::unique_ptr<OFX::Image> image;

    explicit Source(ClampSource src)
        : Source( (src == eClampSourceBox) ? 250 : 270, (src == eClampSourceBox) ? 350 : 330, [src](int x, int y, float* p) {
                const bool right = (x >= 300);
                switch (src) {
                case eClampSourceNeg:
                case eClampSourceNegY: {
                    const bool high = (src == eClampSourceNeg) ? right : (y >= 300);
                    p[0] = high ? 0.f : -1.f;
                    p[1] = high ? 1.5f : -0.5f;
                    p[2] = right ? 3.f : 2.f;
                    p[3] = p[1];
                    break;
                }
                case eClampSourcePos:
                    p[0] = right ? 1.f : 0.f;
                    p[1] = -0.3f;
                    p[2] = (y >= 300) ? 1.f : 0.f;
                    p[3] = p[0];
                    break;
                case eClampSourceBox:
                    p[0] = 0.5f;
                    p[1] = -0.3f;
                    p[2] = right ? 3.f : 2.f;
                    p[3] = 1.f;
                    break;
                }
            })
    {
    }

    // the square [lo, hi)^2, its pixels given by value(x, y, p)
    template <class Fn>
    Source(int lo,
           int hi,
           Fn value)
        : x1(lo), y1(lo), x2(hi), y2(hi)
    {
        const int w = x2 - x1;
        data.resize( static_cast<size_t>(w) * (y2 - y1) * 4 );
        for (int y = y1; y < y2; ++y) {
            for (int x = x1; x < x2; ++x) {
                value( x, y, &data[( static_cast<size_t>(y - y1) * w + (x - x1) ) * 4] );
            }
        }
        props.p[kOfxImagePropData] = { (void*)&data[0] };
        props.i[kOfxImagePropRowBytes] = { static_cast<int>(w * 4 * sizeof(float)) };
        props.d[kOfxImagePropPixelAspectRatio] = { 1. };
        props.s[kOfxImageEffectPropComponents] = { kOfxImageComponentRGBA };
        props.s[kOfxImageEffectPropPixelDepth] = { kOfxBitDepthFloat };
        props.s[kOfxImageEffectPropPreMultiplication] = { kOfxImagePreMultiplied };
        props.i[kOfxImagePropRegionOfDefinition] = { x1, y1, x2, y2 };
        props.i[kOfxImagePropBounds] = { x1, y1, x2, y2 };
        props.s[kOfxImagePropField] = { kOfxImageFieldNone };
        props.s[kOfxImagePropUniqueIdentifier] = { "source" };
        props.d[kOfxImageEffectPropRenderScale] = { 1., 1. };
        image.reset( new OFX::Image( props.handle() ) );
    }
};

// The inverse of the scene's transform about its centre, in pixels, output to source
OFX::Matrix3x3
inverseTransform(const ClampParityScene& sc)
{
    const double cx = sc.centre[0], cy = sc.centre[1];
    switch (sc.transform) {
    case eClampRotate30: {
        const double c = std::cos(OFXS_PI / 6.), s = std::sin(OFXS_PI / 6.);

        return OFX::Matrix3x3(c, s, cx - cx * c - cy * s, -s, c, cy + cx * s - cy * c, 0., 0., 1.);
    }
    case eClampTranslate:

        return OFX::Matrix3x3(1., 0., -0.3, 0., 1., -0.3, 0., 0., 1.);
    case eClampScale:

        return OFX::Matrix3x3(2., 0., -cx, 0., 2., -cy, 0., 0., 1.);
    }

    return OFX::Matrix3x3();
}

// The Downscale Filtering options
enum Downscale
{
    eSupersampling, eExact, eFeline, eRows,
};
const char* const kDownscaleNames[] = { "Supersampling", "Exact", "Feline", "Rows" };

// The render of the window [x1, x2) x [y1, y2) of the inverse transform H with Downscale Filtering d, Clamp clamp and
// Deringing deringing in the mode clampMode: the interpolation, clipped at 0 with eFilterClampNegative's Clamp (as
// Transform3x3Processor clips its output rows)
std::vector<float>
renderWindow(const Source& src,
             const OFX::Matrix3x3& H,
             const int window[4],
             OFX::FilterEnum filter,
             bool blackOutside,
             Downscale d,
             bool clamp,
             bool deringing = false,
             OFX::FilterClampEnum clampMode = OFX::FilterClampEnum::eFilterClampNegative)
{
    OFX::Transform3x3Sampling s = { src.image.get(), src.image->getBounds(), blackOutside, (d == eExact) || (d == eFeline),
                                    OFX::ofxsFilterClampsRange(clamp, deringing, clampMode), d == eFeline };
    s.rows = (d == eRows);
    s.clampMode = clampMode;
    s.clipNegative = OFX::ofxsFilterClipsNegative(clamp, clampMode);
    void (*interpolateRow)(const OFX::Transform3x3Sampling&, const OFX::Matrix3x3&, int, int, int, float*) = NULL;
    const bool known = OFX::ofxsFilterDispatch<OFX::eFilterSetSinc>(filter, false, [&](auto f, auto /*c*/) {
        interpolateRow = &OFX::transform3x3InterpolateRow<float, 4, decltype(f)::value>;
    });
    const int x1 = window[0], y1 = window[1], x2 = window[2], y2 = window[3];
    std::vector<float> out( static_cast<size_t>(x2 - x1) * (y2 - y1) * 4, NAN );
    if (known && interpolateRow) {
        for (int y = y1; y < y2; ++y) {
            interpolateRow(s, H, y, x1, x2, &out[static_cast<size_t>(y - y1) * (x2 - x1) * 4]);
        }
    }
    if (s.clipNegative) {
        OFX::ofxsFilterClipNegative( out.data(), static_cast<int>( out.size() ) );
    }

    return out;
}

// The render of the scene's window (renderWindow), then mixed with the source pixel under it by the scene's Mix
// (ofxsMixValue, as ofxsMaskMix)
std::vector<float>
render(const ClampParityScene& sc,
       const Source& src,
       Downscale d,
       bool clamp,
       bool deringing = false,
       OFX::FilterClampEnum clampMode = OFX::FilterClampEnum::eFilterClampNegative)
{
    std::vector<float> out = renderWindow(src, inverseTransform(sc), sc.window, sc.filter, sc.source == eClampSourceBox, d, clamp, deringing,
                                          clampMode);
    const int x1 = sc.window[0], y1 = sc.window[1], x2 = sc.window[2], y2 = sc.window[3];
    if (sc.mix != 1.) {
        for (int y = y1; y < y2; ++y) {
            for (int x = x1; x < x2; ++x) {
                const float* p = static_cast<const float*>( src.image->getPixelAddress(x, y) );
                float* o = &out[( static_cast<size_t>(y - y1) * (x2 - x1) + (x - x1) ) * 4];
                for (int c = 0; c < 4; ++c) {
                    o[c] = OFX::ofxsMixValue( o[c], p ? p[c] : 0.f, static_cast<float>(sc.mix) );
                }
            }
        }
    }

    return out;
}

// The largest difference of out from the scene's reference values (NaN counts as infinite); with the box, at the
// output pixels whose source position is in the box grown by one pixel, [249, 351)^2
double
fromReference(const ClampParityScene& sc,
              const std::vector<float>& out)
{
    const OFX::Matrix3x3 H = inverseTransform(sc);
    const int w = sc.window[2] - sc.window[0];
    double d = 0.;
    for (size_t i = 0; i < out.size(); ++i) {
        if (sc.source == eClampSourceBox) {
            const double x = sc.window[0] + static_cast<double>( (i / 4) % w ) + 0.5, y = sc.window[1] + static_cast<double>( (i / 4) / w ) + 0.5;
            const double sx = H(0, 0) * x + H(0, 1) * y + H(0, 2), sy = H(1, 0) * x + H(1, 1) * y + H(1, 2);
            if ( !( (249. <= sx) && (sx < 351.) && (249. <= sy) && (sy < 351.) ) ) {
                continue;
            }
        }
        const double e = std::abs( static_cast<double>(out[i]) - sc.values[i / 4][i % 4] );
        d = (e <= d) ? d : (std::isnan(e) ? INFINITY : e);
    }

    return d;
}

// A pass's range clamp: v to [lo, hi], and [lo, hi] grown by v (the range of the next pass)
struct Range
{
    double lo = HUGE_VAL;
    double hi = -HUGE_VAL;

    void add(double v)
    {
        lo = (std::min)(lo, v);
        hi = (std::max)(hi, v);
    }

    double clamp(double v) const { return (std::max)( lo, (std::min)(v, hi) ); }
};

// The value at the output pixel (x, y), component c, of a separable two-pass filter over src: the first pass sums
// p(i, j) over the taps i (weights k1[i], pixels first(i, j)) for each tap j of the second pass, clamped to the range
// of what it read and then, with clip, set to 0 where negative; the second pass sums those results (weights k2[j]),
// clamped to their range. With skipZero (Rows), the taps of weight 0 are not read (Exact reads them). *bound is that
// last range, *wide the range of every pixel read (the 2D range), *raw the sum without any clamp or clip. No tap is
// black: the scenes keep every tap inside the bounds.
template <class Taps, class Pixel>
double
twoPass(const Taps& t1,
        const Taps& t2,
        Pixel pixel,
        int c,
        bool skipZero,
        bool clip,
        Range* bound,
        Range* wide,
        double* raw)
{
    double acc = 0.;
    *raw = 0.;
    for (int j = 0; j < t2.n; ++j) {
        if ( skipZero && (t2.k[j] == 0.) ) {
            continue;
        }
        double r = 0., rraw = 0.;
        Range first;
        for (int i = 0; i < t1.n; ++i) {
            if ( skipZero && (t1.k[i] == 0.) ) {
                continue;
            }
            const double v = pixel(i, j)[c];
            r += t1.k[i] * v;
            first.add(v);
            wide->add(v);
        }
        if (first.lo > first.hi) {
            continue; // nothing read
        }
        rraw = r;
        r = first.clamp(r);
        if (clip) {
            r = OFX::ofxsFilterClipNegative(r);
        }
        acc += t2.k[j] * r;
        *raw += t2.k[j] * rraw;
        bound->add(r);
    }

    return bound->clamp(acc);
}

// Deringing's reference for Exact at the output pixel (x, y) of the inverse transform H (scaled down, every tap
// inside the bounds): the rows first (rowsFirst), as the render does, or the columns first
template <OFX::FilterEnum filter>
double
exactReference(const Source& src,
               const OFX::Matrix3x3& H,
               int x,
               int y,
               int c,
               bool rowsFirst,
               Range* bound,
               Range* wide,
               double* raw)
{
    const OFX::Image* img = src.image.get();
    const OfxRectI& b = img->getBounds();
    const OfxRectI& rod = img->getRegionOfDefinition();
    double fx, fy, J[4];
    OFX::OfxsFilterPrefilterTaps tx, ty;
    if ( !OFX::ofxsFilterTransformPixel(H, x, y, b, false, &fx, &fy, J) ||
         !OFX::ofxsFilterPrefilterTaps(filter, fx, OFX::ofxsFilterPrefilterClampWidth( OFX::ofxsFilterPrefilterWidth(J[0], J[1]) ), false, b.x1, b.x2,
                                       rod.x1, rod.x2, &tx) ||
         !OFX::ofxsFilterPrefilterTaps(filter, fy, OFX::ofxsFilterPrefilterClampWidth( OFX::ofxsFilterPrefilterWidth(J[2], J[3]) ), false, b.y1, b.y2,
                                       rod.y1, rod.y2, &ty) ) {
        return NAN;
    }
    auto at = [&](int i, int j) { return static_cast<const float*>( img->getPixelAddress(b.x1 + i, b.y1 + j) ); };
    if (rowsFirst) {
        return twoPass(tx, ty, [&](int i, int j) { return at(tx.index[i], ty.index[j]); }, c, false, false, bound, wide, raw);
    }

    return twoPass(ty, tx, [&](int j, int i) { return at(tx.index[i], ty.index[j]); }, c, false, false, bound, wide, raw);
}

// Deringing's reference for Rows at the output pixel (x, y) of the axis-aligned inverse transform H (no slope, every
// tap inside the bounds), with Clamp clip: across the output row first (acrossFirst), as the render does, or along
// it first (then clip is not applied)
template <OFX::FilterEnum filter>
double
rowsReference(const Source& src,
              const OFX::Matrix3x3& H,
              int x,
              int y,
              int c,
              bool acrossFirst,
              bool clip,
              Range* bound,
              Range* wide,
              double* raw)
{
    const OFX::Image* img = src.image.get();
    const OfxRectI& b = img->getBounds();
    const OfxRectI& rod = img->getRegionOfDefinition();
    static constexpr OfxRectI anywhere = { INT_MIN, INT_MIN, INT_MAX, INT_MAX };
    double fx, fy, J[4];
    if ( !OFX::ofxsFilterTransformPixel(H, x, y, anywhere, false, &fx, &fy, J) || (J[1] != 0.) || (J[2] != 0.) ) {
        return NAN;
    }
    const bool rows = !(std::abs(J[0]) < std::abs(J[2]));
    OFX::OfxsFilterRowsTaps<filter> ta, tc; // along the row and across it
    if ( !OFX::ofxsFilterRowsTaps<filter>(rows ? fx : fy, OFX::ofxsFilterPrefilterClampWidth(std::abs(rows ? J[0] : J[2]), OFX::kOfxsFilterRowsMaxWidth), false,
                                          rows ? b.x1 : b.y1, rows ? b.x2 : b.y2, rows ? rod.x1 : rod.y1, rows ? rod.x2 : rod.y2, &ta) ||
         !OFX::ofxsFilterRowsTaps<filter>(rows ? fy : fx, OFX::ofxsFilterPrefilterClampWidth(std::abs(rows ? J[3] : J[1]), OFX::kOfxsFilterRowsMaxWidth), false,
                                          rows ? b.y1 : b.x1, rows ? b.y2 : b.x2, rows ? rod.y1 : rod.x1, rows ? rod.y2 : rod.x2, &tc) ) {
        return NAN;
    }
    auto at = [&](int a, int k) {
        return static_cast<const float*>( img->getPixelAddress(b.x1 + (rows ? a : k), b.y1 + (rows ? k : a)) );
    };
    if (acrossFirst) {
        return twoPass(tc, ta, [&](int j, int i) { return at(ta.index[i], tc.index[j]); }, c, true, clip, bound, wide, raw);
    }

    return twoPass(ta, tc, [&](int i, int j) { return at(ta.index[i], tc.index[j]); }, c, true, false, bound, wide, raw);
}

// The rows of a render (OfxsFilterPrefilterSeparable), into a window of float RGBA
class Capture
    : public OFX::OfxsFilterPrefilterOutput
{
public:
    Capture(const int window[4],
            std::vector<float>* out)
        : _window(window)
        , _out(out)
    {
        out->assign( static_cast<size_t>(window[2] - window[0]) * (window[3] - window[1]) * 4, NAN );
    }

    void row(int y,
             int x1,
             int x2,
             const float* pixels) override
    {
        std::copy( pixels, pixels + static_cast<size_t>(x2 - x1) * 4,
                   &(*_out)[( static_cast<size_t>(y - _window[1]) * (_window[2] - _window[0]) + (x1 - _window[0]) ) * 4] );
    }

    bool abort() override { return false; }

private:
    const int* _window;
    std::vector<float>* _out;
};

// A scene of Deringing's own: a step from -0.4 to 0.8 at 300 along one axis (stepAlongX), under a pattern of
// +-0.3 that alternates along the other one, in R; G is the step alone, B the pattern alone, A a diagonal edge (1
// where x + y is at least 600, else 0), on [200, 400)^2; with nanBlock, NaN in [295, 305) x [290, 300)
Source
deringingSource(bool stepAlongX,
                bool nanBlock = false)
{
    return Source(200, 400, [stepAlongX, nanBlock](int x, int y, float* p) {
        const int a = stepAlongX ? x : y;
        const int o = stepAlongX ? y : x;
        const float step = (a >= 300) ? 0.8f : -0.4f;
        const float alt = (o & 1) ? 0.3f : -0.3f;
        p[0] = step + alt;
        p[1] = step;
        p[2] = alt;
        p[3] = (x + y >= 600) ? 1.f : 0.f;
        if ( nanBlock && (295 <= x) && (x < 305) && (290 <= y) && (y < 300) ) {
            for (int c = 0; c < 4; ++c) {
                p[c] = NAN;
            }
        }
    });
}

} // namespace

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;

    int checks = 0;
    int failures = 0;
    double worstRows[2] = { 0., 0. }; // Clamp off, on
    double worstOther[3] = { 0., 0., 0. }; // Supersampling, Exact, Feline with Clamp on, from the reference
    for (const ClampParityScene& sc : kClampParityScenes) {
        const Source src(sc.source);
        // Rows: the reference
        const std::vector<float> out = render(sc, src, eRows, sc.clamp);
        const double d = fromReference(sc, out);
        worstRows[sc.clamp] = (std::max)(worstRows[sc.clamp], d);
        ++checks;
        if ( !(d <= kRowsTolerance) ) {
            ++failures;
            std::printf("FAIL %s, Rows: %.3g from the reference\n", sc.id, d);
        }
        if ( !sc.clamp || (sc.mix != 1.) ) {
            continue;
        }
        // no negative value, and the values above 0 are not clamped
        float lowest = 0.f;
        for (float v : out) {
            lowest = (std::min)(lowest, v);
        }
        ++checks;
        if ( !(lowest >= 0.f) ) {
            ++failures;
            std::printf("FAIL %s, Rows: %g in the output\n", sc.id, lowest);
        }
        if ( (sc.source == eClampSourceNeg) || (sc.source == eClampSourceNegY) ) {
            const std::vector<float> off = render(sc, src, eRows, false);
            double dB = 0.;
            for (size_t i = 2; i < out.size(); i += 4) {
                dB = (std::max)( dB, static_cast<double>( std::abs(out[i] - off[i]) ) );
            }
            ++checks;
            if ( !(dB <= 1e-6) ) {
                ++failures;
                std::printf("FAIL %s, Rows: B (2 -> 3) %.3g from the render without Clamp\n", sc.id, dB);
            }
        }
        // the other options: the render without Clamp, set to 0 where negative
        for (Downscale m : { eSupersampling, eExact, eFeline }) {
            const std::vector<float> on = render(sc, src, m, true);
            std::vector<float> clipped = render(sc, src, m, false);
            OFX::ofxsFilterClipNegative( clipped.data(), static_cast<int>( clipped.size() ) );
            ++checks;
            if ( std::memcmp( on.data(), clipped.data(), on.size() * sizeof(float) ) != 0 ) {
                ++failures;
                std::printf("FAIL %s, %s: not the render without Clamp set to 0 where negative\n", sc.id, kDownscaleNames[m]);
            }
            worstOther[m] = (std::max)( worstOther[m], fromReference(sc, on) );
            // with Deringing too, and Deringing alone as the released Clamp where it is already separable (Supersampling, Feline,
            // and Exact where the scene doesn't scale down)
            const std::vector<float> both = render(sc, src, m, true, true);
            std::vector<float> dering = render(sc, src, m, false, true);
            const std::vector<float> released = render(sc, src, m, true, false, OFX::FilterClampEnum::eFilterClampSourceRange);
            const bool same = std::memcmp( dering.data(), released.data(), dering.size() * sizeof(float) ) == 0;
            OFX::ofxsFilterClipNegative( dering.data(), static_cast<int>( dering.size() ) );
            ++checks;
            if ( std::memcmp( both.data(), dering.data(), both.size() * sizeof(float) ) != 0 ) {
                ++failures;
                std::printf("FAIL %s, %s: Clamp and Deringing are not Deringing set to 0 where negative\n", sc.id, kDownscaleNames[m]);
            }
            if ( (m != eExact) || (sc.transform != eClampScale) ) {
                ++checks;
                if (!same) {
                    ++failures;
                    std::printf("FAIL %s, %s: Deringing is not the released Clamp\n", sc.id, kDownscaleNames[m]);
                }
            }
        }
    }

    // Deringing on its own scenes, Lanczos6: Exact scaled down by 2 along x (the step along y), Rows scaled down by 2
    // along y (the step along x); Clamp off and on
    {
        const int window[4] = { 285, 285, 315, 315 };
        double worst = 0.;
        for (const bool rowsScene : { false, true }) {
            const Source src = deringingSource(rowsScene);
            const OFX::Matrix3x3 H = rowsScene ? OFX::Matrix3x3(1., 0., 0.3, 0., 2., -300., 0., 0., 1.)
                                               : OFX::Matrix3x3(2., 0., -300., 0., 1., 0.3, 0., 0., 1.);
            const Downscale d = rowsScene ? eRows : eExact;
            for (const bool clamp : { false, true }) {
                const std::vector<float> off = renderWindow(src, H, window, OFX::eFilterLanczos6, false, d, clamp);
                const std::vector<float> out = renderWindow(src, H, window, OFX::eFilterLanczos6, false, d, clamp, true);
                double changed = 0.; // the largest change by Deringing (from the render with Clamp only)
                int wider = 0; // the values that the 2D range wouldn't clamp as the 1D range does
                int outside = 0; // the values outside the last pass's range
                double farthest = 0.; // the largest difference from the reference
                for (int y = window[1]; y < window[3]; ++y) {
                    for (int x = window[0]; x < window[2]; ++x) {
                        for (int c = 0; c < 4; ++c) {
                            Range bound, wide;
                            double raw;
                            const double ref = rowsScene ? rowsReference<OFX::eFilterLanczos6>(src, H, x, y, c, true, clamp, &bound, &wide, &raw)
                                                         : exactReference<OFX::eFilterLanczos6>(src, H, x, y, c, true, &bound, &wide, &raw);
                            const size_t i = ( static_cast<size_t>(y - window[1]) * (window[2] - window[0]) + (x - window[0]) ) * 4 + c;
                            const double expected = clamp ? OFX::ofxsFilterClipNegative(ref) : ref;
                            const double e = std::abs(out[i] - expected);
                            farthest = (e <= farthest) ? farthest : (std::isnan(e) ? INFINITY : e);
                            // (with Clamp, the output is clipped after the last pass)
                            const double lo = clamp ? OFX::ofxsFilterClipNegative(bound.lo) : bound.lo;
                            const double hi = clamp ? OFX::ofxsFilterClipNegative(bound.hi) : bound.hi;
                            outside += !( (out[i] >= lo - 1e-6) && (out[i] <= hi + 1e-6) );
                            changed = (std::max)( changed, static_cast<double>( std::abs(out[i] - off[i]) ) );
                            const double w = wide.clamp(raw);
                            wider += !clamp && (std::abs(w - ref) > 1e-4);
                        }
                    }
                }
                worst = (std::max)(worst, farthest);
                const char* name = rowsScene ? "Rows" : "Exact";
                checks += 3;
                if ( !(farthest <= 1e-6) ) {
                    ++failures;
                    std::printf("FAIL Deringing, %s, Clamp %d: %.3g from the per-pass reference\n", name, (int)clamp, farthest);
                }
                if (outside) {
                    ++failures;
                    std::printf("FAIL Deringing, %s, Clamp %d: %d values outside the last pass's range\n", name, (int)clamp, outside);
                }
                if ( !(changed > 1e-3) ) {
                    ++failures;
                    std::printf("FAIL Deringing, %s, Clamp %d: the scene doesn't ring (%.3g)\n", name, (int)clamp, changed);
                }
                if (!clamp) {
                    ++checks;
                    if (wider == 0) {
                        ++failures;
                        std::printf("FAIL Deringing, %s: the 2D range clamps every value as the 1D one\n", name);
                    }
                }
            }
        }
        std::printf("transform3x3 clamp: Deringing, Lanczos6, Exact and Rows: at most %.3g from the per-pass reference\n", worst);
    }

    // Exact's axis-aligned two-pass render (OfxsFilterPrefilterSeparable) with Deringing, against the per-pixel render,
    // bit for bit (NaN as one value): scaled down by 2 along x, along y, and with the axes swapped, at the edges of the
    // source and inside, with and without Black Outside, on both scenes and the one with a NaN block; and NaN stays
    // NaN (Exact, Rows): where the render without Deringing is NaN, and nowhere else, with no infinity
    {
        const Source sources[3] = { deringingSource(false), deringingSource(true), deringingSource(false, true) };
        const OFX::Matrix3x3 Hs[3] = { OFX::Matrix3x3(2., 0., -299., 0., 1., 0.3, 0., 0., 1.),
                                       OFX::Matrix3x3(1., 0., 0.3, 0., 2., -299., 0., 0., 1.),
                                       OFX::Matrix3x3(0., 2., -299.5, 1., 0., 0.3, 0., 0., 1.) };
        const int window[4] = { 240, 240, 320, 320 };
        const OfxRectI w = { window[0], window[1], window[2], window[3] };
        int differ = 0, renders = 0;
        for (int k = 0; k < 3; ++k) {
            for (const OFX::Matrix3x3& H : Hs) {
                for (const bool blackOutside : { false, true }) {
                    const std::vector<float> perPixel = renderWindow(sources[k], H, window, OFX::eFilterLanczos6, blackOutside, eExact, false, true);
                    std::vector<float> twoPass;
                    Capture capture(window, &twoPass);
                    OFX::OfxsFilterPrefilterSeparable<float, 4> sep(H, sources[k].image.get(), blackOutside, OFX::eFilterLanczos6, true, w,
                                                                    OFX::eFilterDownscaleExact, true, OFX::FilterClampEnum::eFilterClampNegative);
                    sep.render(capture);
                    ++renders;
                    for (size_t i = 0; i < perPixel.size(); ++i) {
                        if ( !( (perPixel[i] == twoPass[i]) || ( std::isnan(perPixel[i]) && std::isnan(twoPass[i]) ) ) ) {
                            ++differ;
                            break;
                        }
                    }
                }
            }
        }
        ++checks;
        if (differ) {
            ++failures;
            std::printf("FAIL Deringing, Exact: the axis-aligned two-pass render differs from the per-pixel one in %d of %d renders\n",
                        differ, renders);
        }
        // NaN stays NaN on every path: Supersampling, Exact, Feline (aligned and rotated probes) and Rows scaled
        // down, and per pixel (a rotation that scales nothing down)
        const double c = std::cos(0.5), sn = std::sin(0.5);
        const OFX::Matrix3x3 rotated(2. * c, -2. * sn, 300. - 2. * (280. * c - 280. * sn), 2. * sn, 2. * c, 300. - 2. * (280. * sn + 280. * c), 0., 0., 1.);
        const OFX::Matrix3x3 perPixel(c, -sn, 300. - (280. * c - 280. * sn), sn, c, 295. - (280. * sn + 280. * c), 0., 0., 1.);
        struct NaNCase { Downscale d; const OFX::Matrix3x3* H; };
        const NaNCase nanCases[] = { { eSupersampling, &Hs[0] }, { eExact, &Hs[0] }, { eFeline, &Hs[0] }, { eFeline, &rotated }, { eRows, &Hs[1] },
                                     { eSupersampling, &perPixel } };
        long nans = 0, mismatched = 0, infinite = 0;
        for (const NaNCase& nc : nanCases) {
            for (const bool clamp : { false, true }) {
                const std::vector<float> on = renderWindow(sources[2], *nc.H, window, OFX::eFilterLanczos6, false, nc.d, clamp, true);
                const std::vector<float> off = renderWindow(sources[2], *nc.H, window, OFX::eFilterLanczos6, false, nc.d, clamp, false);
                long caseNaNs = 0, caseMismatched = 0;
                for (size_t i = 0; i < on.size(); ++i) {
                    caseNaNs += std::isnan(off[i]);
                    caseMismatched += ( std::isnan(on[i]) != std::isnan(off[i]) );
                    infinite += std::isinf(on[i]);
                }
                ++checks;
                if ( (caseNaNs == 0) || caseMismatched ) {
                    ++failures;
                    std::printf("FAIL Deringing, NaN block, %s, Clamp %d: %ld values NaN without Deringing, %ld NaN with it in one only\n",
                                kDownscaleNames[nc.d], (int)clamp, caseNaNs, caseMismatched);
                }
                nans += caseNaNs;
                mismatched += caseMismatched;
            }
        }
        // Feline's lazy render (OfxsFilterFelineLazy, the rotated scale-down) with Deringing: NaN where the per-pixel
        // render is NaN
        {
            const std::vector<float> perPixelFeline = renderWindow(sources[2], rotated, window, OFX::eFilterLanczos6, false, eFeline, false, true);
            std::vector<float> lazy;
            Capture capture(window, &lazy);
            OFX::OfxsFilterFelineLazy<float, 4> fl(rotated, sources[2].image.get(), false, OFX::eFilterLanczos6, true, w, true,
                                                   OFX::FilterClampEnum::eFilterClampNegative);
            const bool rendered = fl.render(capture);
            long lazyMismatched = rendered ? 0 : 1;
            for (size_t i = 0; i < lazy.size(); ++i) {
                lazyMismatched += ( std::isnan(lazy[i]) != std::isnan(perPixelFeline[i]) );
            }
            ++checks;
            if (lazyMismatched) {
                ++failures;
                std::printf("FAIL Deringing, NaN block, Feline's lazy render: %s %ld values NaN in one only\n",
                            rendered ? "" : "not rendered;", lazyMismatched);
            }
        }
        ++checks;
        if (infinite) {
            ++failures;
            std::printf("FAIL Deringing, NaN block: %ld infinite values\n", infinite);
        }
        std::printf("transform3x3 clamp: Deringing, Exact's two-pass render: %d renders; NaN block (Supersampling, Exact, Feline, Rows, per pixel): "
                    "%ld NaN values kept, %ld differ\n", renders, nans, mismatched);
    }

    // The order of Deringing's passes, on a diagonal edge (A), scaled by 1/1.7 and 1/1.3: measured, not checked
    {
        const Source src = deringingSource(true);
        const OFX::Matrix3x3 H(1.7, 0., -209.8, 0., 1.3, -89.65, 0., 0., 1.);
        double diff[2] = { 0., 0. }; // Exact, Rows
        for (int y = 285; y < 315; ++y) {
            for (int x = 285; x < 315; ++x) {
                for (int k = 0; k < 2; ++k) {
                    double v[2];
                    for (int order = 0; order < 2; ++order) {
                        Range bound, wide;
                        double raw;
                        v[order] = k ? rowsReference<OFX::eFilterLanczos6>(src, H, x, y, 3, order == 0, false, &bound, &wide, &raw)
                                     : exactReference<OFX::eFilterLanczos6>(src, H, x, y, 3, order == 0, &bound, &wide, &raw);
                    }
                    diff[k] = (std::max)( diff[k], std::abs(v[0] - v[1]) );
                }
            }
        }
        std::printf("transform3x3 clamp: Deringing's order on a diagonal edge (Lanczos6, scales 1/1.7 and 1/1.3), not checked: "
                    "Exact rows first - columns first %.3g, Rows across first - along first %.3g\n", diff[0], diff[1]);
    }

    std::printf("transform3x3 clamp: %zu scenes; largest difference from the reference: Rows %.3g (Clamp off), "
                "%.3g (on); with Clamp on, not checked: Supersampling %.3g, Exact %.3g, Feline %.3g\n",
                sizeof(kClampParityScenes) / sizeof(kClampParityScenes[0]), worstRows[0], worstRows[1], worstOther[eSupersampling],
                worstOther[eExact], worstOther[eFeline]);
    std::printf("transform3x3 clamp: %d checks, %d failed\n", checks, failures);

    return failures ? 1 : 0;
}
