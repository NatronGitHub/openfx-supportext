// functional_prefilter_rows: Downscale Filtering's Rows (ofxsFilterInterpolate2DRows), on a float Alpha source
// with the real ofxsFilter.h. Rows is defined in doc/filtering.md: a row of the output is a line across the
// source; along the source axis that the line follows most, the filter is centred on the sample and widened
// by the step along the row, up to 64; in each source column (or row) it takes in, the filter of the other axis is
// centred on the line. The filters are read from a table of 64 entries per pixel.
//
// What it checks:
// - the table (ofxsFilterRowsKernel): the kernel of the filter at entry / 64 (Mitchell with B = C = 1 / 3, 8 / 9
//   at 0 and 1 / 18 at one pixel), and the sinc-based filters corrected so that the entries one pixel apart sum to
//   1, on the entry within half a pixel of the sample (-32 < entry <= 32) only;
// - the taps (ofxsFilterRowsTaps): they sum to 1, a tap exactly half an entry away reads the lower entry (a
//   filter widened by 1 / 0.7 at a source position between two pixels), a tap on a tie in exact arithmetic and
//   3e-14 entry off it in double reads the entry of the tie, as the reference host does, and they stay within the
//   reach that Transform3x3Plugin::getPrefilterRoIExpansion adds to the source RoI (ofxsFilterRowsReach), and that
//   the antialiased edge of Black Outside takes
//   (ofxsFilterEdgeReach, half a pixel less), for 8000 derivatives,
//   among them the widths that the table rounds up the most (by 14 to 16, and by 42 to 46, one entry per pixel),
//   widths beyond the cap, and rows at nearly 45 degrees;
// - the definition: ofxsFilterInterpolate2DRows is, within 1e-6, the definition evaluated naively here, for
//   Cubic, Mitchell, Lanczos6 and Sinc4, without and with Clamp and Black Outside, for derivatives that follow
//   the rows or the columns of the source (rotations, scales down to 1/100, beyond the cap of 64, skews), inside the
//   source and across its edges, and at the centre of a 400 x 400 source scaled down by 40 and 64;
// - the wide filters: Rows widens its filters beyond 16 (from 64 / 1.5 the table reads one entry per
//   pixel, so a wider filter is the same; the widths are clamped to 64): the reference's alphas of a 32 x 32 opaque
//   card scaled down by 20 and by 22 (Card3D with a Lens-In Focal of 10 and 11, measured), within 1e-6, where a cap
//   at 16 gives 0.69 and 0.62; a filter widened by 64 or more has its 385 taps (Lanczos6), the largest reach;
// - Impulse and Box, which are not kernel filters: Impulse is the nearest pixel along the row, then on the line,
//   and Box the supersampling ofxsFilterInterpolate2DSuper (as Exact and Feline do), bit for bit;
// - Rows (compat) in perspective: the widths across a row (ofxsFilterRowsCrossOfRow) against the entries per pixel that
//   the reference reads in each source column, for four measured rows of three corner pins, and that its interpolation
//   and the render of Transform3x3 (transform3x3InterpolateRow) use them.
//
// Why: Rows must compute its definition, which is what the reference host's Transform computes (measured: see
// doc/filtering.md), and the host must be asked for every pixel it reads. Its tap arrays are sized per filter for
// the widest filter (ofxsFilterRowsMaxTaps), and the taps are bounded by the arrays' own size, so a render
// cannot write beyond them; a size too short would drop taps, which the 385 taps of the cap check catch.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

#include "MockHost.h"
#include "SxCheck.h"

#include "ofxsFilter.h"
#include "ofxsTransform3x3Processor.h"

namespace {

void
check(bool ok,
      const char* what,
      double v)
{
    if ( !SxCheck::count(ok) ) {
        std::printf("FAIL: %s (%.17g)\n", what, v);
    }
}

const int kW = 64;
const int kH = 64;
const int kN = 64; // the entries of the table per pixel

// a deterministic value in [0, 1)
double
rnd(unsigned int* state)
{
    *state = *state * 1664525u + 1013904223u;

    return (*state >> 8) / 16777216.;
}

// a float Alpha source of the fake host, w x h (kW x kH) with values in [-0.5, 1.5), or of 1 (opaque)
struct Source
{
    int w;
    int h;
    std::vector<float> data;
    SxMock::Props props;
    std::unique_ptr<OFX::Image> image;

    Source(int w_ = kW,
           int h_ = kH,
           bool opaque = false)
        : w(w_)
        , h(h_)
        , data( (size_t)w_ * h_, 1.f )
    {
        unsigned int state = 12345u;
        for (int i = 0; i < w * h && !opaque; ++i) {
            data[i] = (float)(2. * rnd(&state) - 0.5);
        }
        SxMock::setImageProps(props, data.data(), OfxRectI{ 0, 0, w, h }, OfxRectI{ 0, 0, w, h },
                              kOfxImageComponentAlpha, kOfxBitDepthFloat, kOfxImagePreMultiplied, "source");
        image.reset( new OFX::Image( props.handle() ) );
    }
};

bool
isSinc(OFX::FilterEnum filter)
{
    return (filter == OFX::eFilterLanczos4) || (filter == OFX::eFilterLanczos6) || (filter == OFX::eFilterSinc4);
}

// the kernel before the table's corrections, at entry / 64 pixels
double
rawKernel(OFX::FilterEnum filter,
          int entry)
{
    return OFX::ofxsFilterKernel(filter, (double)entry / kN);
}

// the table, by its definition
double
tableKernel(OFX::FilterEnum filter,
            int entry)
{
    if ( isSinc(filter) && (-kN / 2 < entry) && (entry <= kN / 2) ) {
        double others = 0.;
        for (int j = -4; j <= 4; ++j) {
            if (j != 0) {
                others += rawKernel(filter, entry + j * kN);
            }
        }

        return 1. - others;
    }

    return rawKernel(filter, entry);
}

// the widths of Rows are clamped to 64 (from 64 / 1.5 the table reads one entry per pixel: wider is the same)
double
clampWidth(double w)
{
    return (w > 1.) ? (std::min)(w, 64.) : 1.;
}

// the pixels from f - kNaiveReach to f + kNaiveReach that naiveTaps() weighs: beyond the reach of Lanczos6 widened
// by 64, 3 * 64 + 0.5
const int kNaiveReach = 200;
const int kNaiveTaps = 2 * kNaiveReach + 1;

// the taps of one axis, by their definition: the weight of each pixel from f - kNaiveReach to f + kNaiveReach
void
naiveTaps(OFX::FilterEnum filter,
          double f,
          double w,
          int* first,
          std::vector<double>* k)
{
    const int entries = (std::max)( 1, (std::min)( kN, (int)std::floor(kN / w + 0.5) ) );
    *first = (int)std::floor(f) - kNaiveReach;
    k->assign(kNaiveTaps, 0.);
    double sum = 0.;
    // the nearest entry to the distance (i + 0.5 - f) * entries, a tie to the lower entry: i * entries + q, with q
    // rounded once for all the taps, as the reference host does
    const double q = std::ceil(entries * 0.5 - 0.5 - f * entries);
    for (int i = 0; i < kNaiveTaps; ++i) {
        const double entry = (double)(*first + i) * entries + q;
        if (std::abs(entry) <= 4. * kN) {
            (*k)[i] = tableKernel(filter, (int)entry);
            sum += (*k)[i];
        }
    }
    for (int i = 0; i < kNaiveTaps; ++i) {
        (*k)[i] /= sum;
    }
}

// Rows, by its definition
double
naiveRows(OFX::FilterEnum filter,
          bool clamp,
          double fx,
          double fy,
          const double J[4],
          const Source& src,
          bool blackOutside)
{
    const bool rows = !(std::abs(J[0]) < std::abs(J[2]));
    const double along = rows ? J[0] : J[2];
    const double slope = (along != 0.) ? (rows ? J[2] : J[0]) / along : 0.;
    const double wa = clampWidth( std::abs(along) );
    const double wc = clampWidth( std::abs(rows ? J[3] : J[1]) );
    const double fa = rows ? fx : fy;
    const double fc = rows ? fy : fx;
    int a1, c1;
    std::vector<double> ka, kc;
    naiveTaps(filter, fa, wa, &a1, &ka);
    double acc = 0.;
    double vmin = HUGE_VAL, vmax = -HUGE_VAL;
    bool any = false;
    for (int i = 0; i < kNaiveTaps; ++i) {
        if (ka[i] == 0.) {
            continue;
        }
        naiveTaps(filter, fc + slope * (a1 + i + 0.5 - fa), wc, &c1, &kc);
        for (int j = 0; j < kNaiveTaps; ++j) {
            const double w = ka[i] * kc[j];
            if (w == 0.) {
                continue;
            }
            int x = rows ? a1 + i : c1 + j;
            int y = rows ? c1 + j : a1 + i;
            double v = 0.;
            if ( !blackOutside ) {
                x = (std::max)( 0, (std::min)(x, src.w - 1) );
                y = (std::max)( 0, (std::min)(y, src.h - 1) );
            }
            if ( (0 <= x) && (x < src.w) && (0 <= y) && (y < src.h) ) {
                v = src.data[(size_t)y * src.w + x];
                any = true;
                acc += w * v;
                vmin = (std::min)(vmin, v);
                vmax = (std::max)(vmax, v);
            } else {
                vmin = (std::min)(vmin, 0.);
                vmax = (std::max)(vmax, 0.);
            }
        }
    }
    if (!any) {
        return 0.;
    }

    return clamp ? (std::max)( vmin, (std::min)(acc, vmax) ) : acc;
}

template <OFX::FilterEnum filter>
void
testTable(const char* what)
{
    for (int e = -4 * kN; e <= 4 * kN; ++e) {
        check(std::abs( OFX::ofxsFilterRowsKernel<filter>(e) - tableKernel(filter, e) ) <= 1e-15, what, e);
    }
    if ( isSinc(filter) ) {
        for (int e = -kN / 2 + 1; e <= kN / 2; ++e) {
            double sum = 0.;
            for (int j = -4; j <= 4; ++j) {
                sum += OFX::ofxsFilterRowsKernel<filter>(e + j * kN);
            }
            check(std::abs(sum - 1.) <= 1e-14, "the entries one pixel apart of a sinc-based filter sum to 1", e);
        }
        // the entry half a pixel below the sample is not corrected
        check(OFX::ofxsFilterRowsKernel<filter>(-kN / 2) == OFX::ofxsFilterKernel(filter, -0.5), "the entry -32 is the kernel's", 0);
        check(OFX::ofxsFilterRowsKernel<filter>(kN / 2) != OFX::ofxsFilterKernel(filter, 0.5), "the entry 32 is corrected", 0);
    }
}

template <OFX::FilterEnum filter, bool clamp>
void
testDefinition(const Source& src,
               const char* what)
{
    // the derivatives (Jxx, Jxy, Jyx, Jyy): rotations that follow the rows and the columns, scales, 16 (Feline's cap)
    // and beyond it, one entry per pixel (Lanczos6's 385 taps), beyond Rows' cap (64), skews, and a row at 45 degrees
    // (the rows of the source are followed)
    const double c30 = std::cos(OFXS_PI / 6.), s30 = std::sin(OFXS_PI / 6.);
    const double c75 = std::cos(5. * OFXS_PI / 12.), s75 = std::sin(5. * OFXS_PI / 12.);
    const double Js[][4] = {
        {1., 0., 0., 1.}, {c30, -s30, s30, c30}, {c75, s75, -s75, c75}, {2.5, 0., 0., 1. / 0.7},
        {1. / 0.6 * c30, -s30 / 0.45, s30 / 0.6, c30 / 0.45}, {1., 1., 0., 1.}, {1., 0., 0.3, 1.}, {20., 0., 0., 3.},
        {0.5, 0., 0., 0.25}, {-1.3, 0.2, 0.4, -2.1}, {0.7, 0.7, -0.7, 0.7}, {0.1, 3., -2., 0.2},
        {20., 0., 0., 20.}, {30. * c30, -22. * s30, 30. * s30, 22. * c30}, {50., 0., 0., 0.5}, {100., 3., -1., 70.},
        {0.4, 45., -64., 0.2},
    };
    // sample positions: inside, between two pixels (ties), across the edges and outside
    const double ps[][2] = {
        {20.25, 30.75}, {37., 27.}, {31.5, 31.5}, {40.3, 12.6}, {1.2, 30.4}, {62.9, 61.3}, {-2.5, 20.}, {30., 66.}, {-40., -40.},
    };
    double worst = 0.;
    for (const double* J : Js) {
        for (const double* p : ps) {
            for (int black = 0; black < 2; ++black) {
                float pix = -1.f;
                OFX::ofxsFilterInterpolate2DRows<float, 1, filter, clamp>(p[0], p[1], J[0], J[1], J[2], J[3], src.image.get(), black != 0, &pix);
                const double expected = naiveRows(filter, clamp, p[0], p[1], J, src, black != 0);
                const double e = std::abs(pix - expected);
                worst = (std::max)(worst, e);
                check(e <= 1e-6, what, e);
            }
        }
    }
    std::printf("  %s: worst difference %.3g\n", what, worst);
}

// The definition on a source larger than the widest reach (400 x 400), at its centre: wide filters on both axes
// whose taps are all inside the source, for plain scales (every column has the same taps) and a row at nearly 90
// degrees (the columns of the source are followed)
template <OFX::FilterEnum filter, bool clamp>
void
testDefinitionLarge(const Source& src,
                    const char* what)
{
    const double Js[][4] = { {40., 0., 0., 40.}, {64., 0., 0., 64.}, {30., 0., 0., 50.}, {0.02, 64., 40., 0.01} };
    const double ps[][2] = { {200.3, 199.7}, {200., 200.5} };
    double worst = 0.;
    for (const double* J : Js) {
        for (const double* p : ps) {
            for (int black = 0; black < 2; ++black) {
                float pix = -1.f;
                OFX::ofxsFilterInterpolate2DRows<float, 1, filter, clamp>(p[0], p[1], J[0], J[1], J[2], J[3], src.image.get(), black != 0, &pix);
                const double e = std::abs( pix - naiveRows(filter, clamp, p[0], p[1], J, src, black != 0) );
                worst = (std::max)(worst, e);
                check(e <= 1e-6, what, e);
            }
        }
    }
    std::printf("  %s: worst difference %.3g\n", what, worst);
}

// Impulse is the nearest pixel along the row, then the nearest one on the line (ofxsFilterInterpolate2D at that
// pixel), and Box the supersampling ofxsFilterInterpolate2DSuper (as with Exact and Feline), bit for bit
template <OFX::FilterEnum filter>
void
testNotKernel(const Source& src,
              const char* what)
{
    unsigned int state = 777u;
    for (int i = 0; i < 200; ++i) {
        const double fx = 70. * rnd(&state) - 3., fy = 70. * rnd(&state) - 3.;
        float a = -1.f, b = -2.f;
        OFX::ofxsFilterInterpolate2DRows<float, 1, filter, false>(fx, fy, 0.3, 2., -1.7, 0.4, src.image.get(), true, &a);
        if (filter == OFX::eFilterBox) {
            OFX::ofxsFilterInterpolate2DSuper<float, 1, filter, false>(fx, fy, 0.3, 2., -1.7, 0.4, src.image.get(), true, &b);
        } else {
            // Impulse: |Jyx| > |Jxx|, the row follows the columns: the nearest row, then the nearest column on the
            // line, whose slope is Jxx / Jyx
            const int iy = OFX::ofxsNearestPixel(fy);
            const int ix = OFX::ofxsNearestPixel( fx + 0.3 / -1.7 * (iy + 0.5 - fy) );
            OFX::ofxsFilterInterpolate2D<float, 1, filter, false>(ix + 0.5, iy + 0.5, src.image.get(), true, &b);
        }
        check(a == b, what, i);
    }
}

// The taps of Rows stay within the reach of Transform3x3Plugin::getPrefilterRoIExpansion: on each axis, the tap
// centres are within ofxsFilterRowsReach(wx) + ofxsFilterRowsReach(wy) of the sample, wx and wy the norms of the
// rows of J, clamped (the filter along the row within the reach of its own width). The antialiased edge of Black
// Outside (ofxsFilterEdgeReach) takes that reach less half a pixel (from a tap's centre to its edge), beyond which
// an output pixel is black. The derivatives: random ones
// (scales down by up to 70, beyond the cap), one axis scaled down by 14 to 16 or by 42 to 46 (where the table rounds
// the width up the most: 4 entries per pixel, then 1) with the other at 1, and a row at nearly 45 degrees scaled up
// (|Jxx| < 1, the slope near 1) with the other axis scaled down by as much.
template <OFX::FilterEnum filter>
void
testReach(const char* what)
{
    unsigned int state = 4242u;
    double worst = 0.;
    double worstAlong = -HUGE_VAL;
    double worstEdge = 0.;
    for (int n = 0; n < 8000; ++n) {
        double J[4];
        // the widths that the table rounds up the most: 4 entries per pixel, then 1
        const double wide = ( (n / 3) % 2 == 0 ) ? 14. + 2. * rnd(&state) : 42. + 4. * rnd(&state);
        if (n % 3 == 0) {
            const double angle = 2. * OFXS_PI * rnd(&state);
            const double sx = 0.3 + 70. * rnd(&state) * rnd(&state), sy = 0.3 + 70. * rnd(&state) * rnd(&state);
            const double skew = 2. * rnd(&state) - 1.;
            const double c = std::cos(angle), s = std::sin(angle);
            const double Jr[4] = { sx * c, sx * (skew * c - s), sy * s, sy * (skew * s + c) };
            std::copy(Jr, Jr + 4, J);
        } else if (n % 3 == 1) {
            const double w = wide;
            const bool x = (n % 2) != 0;
            const double Jw[4] = { x ? w : 1., 0., 0., x ? 1. : w };
            std::copy(Jw, Jw + 4, J);
        } else {
            const double a = 0.3 + 0.69 * rnd(&state), w = wide;
            const double Jd[4] = { a, w, -a * (1. + 0.01 * rnd(&state)), 0. };
            std::copy(Jd, Jd + 4, J);
        }
        const double fx = 100. + rnd(&state), fy = 100. + rnd(&state);
        const double wx = clampWidth( OFX::ofxsFilterPrefilterWidth(J[0], J[1]) );
        const double wy = clampWidth( OFX::ofxsFilterPrefilterWidth(J[2], J[3]) );
        const double reach = OFX::ofxsFilterRowsReach(filter, wx) + OFX::ofxsFilterRowsReach(filter, wy);
        const OfxPointD w = { wx, wy };
        const OfxPointD edge = OFX::ofxsFilterEdgeReach(filter, OFX::eFilterDownscaleRows, w);
        worstEdge = (std::max)( worstEdge, (std::max)( std::abs(edge.x + 0.5 - reach), std::abs(edge.y + 0.5 - reach) ) );
        const bool rows = !(std::abs(J[0]) < std::abs(J[2]));
        const double along = rows ? J[0] : J[2];
        const double slope = (rows ? J[2] : J[0]) / along;
        const double fa = rows ? fx : fy, fc = rows ? fy : fx;
        OFX::OfxsFilterRowsTaps<filter> ta, tc;
        if ( !OFX::ofxsFilterRowsTaps<filter>(fa, clampWidth( std::abs(along) ), true, 0, 1000, 0, 1000, &ta) ) {
            check(false, "the taps along the row", n);
            continue;
        }
        double sum = 0.;
        for (int i = 0; i < ta.n; ++i) {
            sum += ta.k[i];
            if (ta.k[i] == 0.) {
                continue;
            }
            worst = (std::max)( worst, std::abs(ta.first + i + 0.5 - fa) - reach );
            worstAlong = (std::max)( worstAlong, std::abs(ta.first + i + 0.5 - fa) - OFX::ofxsFilterRowsReach( filter, clampWidth( std::abs(along) ) ) );
            if ( !OFX::ofxsFilterRowsTaps<filter>(fc + slope * (ta.first + i + 0.5 - fa), clampWidth( std::abs(rows ? J[3] : J[1]) ), true, 0, 1000,
                                                  0, 1000, &tc) ) {
                check(false, "the taps of the other axis", n);
                continue;
            }
            for (int j = 0; j < tc.n; ++j) {
                if (tc.k[j] != 0.) {
                    worst = (std::max)( worst, std::abs(tc.first + j + 0.5 - fc) - reach );
                }
            }
        }
        check(std::abs(sum - 1.) <= 1e-12, "the taps sum to 1", sum);
    }
    check(worst <= 0., what, worst);
    check(worstAlong <= 0., "the taps along the row are within the reach of their width", worstAlong);
    // with the bound above (every tap within reach), this ties the edge to the measured taps: a tap whose centre is in
    // the source RoD is half a pixel inside it, so an output pixel whose position is farther than reach - 0.5 outside
    // reads only black (ofxsFilterEdgeCovers); it fails if ofxsFilterEdgeReach and the taps' reach drift apart
    check(worstEdge <= 1e-12, "the edge of Black Outside takes that reach, less half a pixel", worstEdge);
    std::printf("  %s: the farthest tap is %.3g pixel inside the reach\n", what, -worst);
}
// Rows widens its filters beyond 16. Measured on the reference with Card3D, a 32 x 32 opaque card (alpha 1)
// scaled down by 20 and by 22 (a Lens-In Focal of 10 and 11; a negative Focal mirrors the pixels) about its centre,
// Cubic with Black Outside: the alphas of its two centre pixels, sampled at (f, f) with f = 16 -+ scale / 2, are
// 0.5906079 (f = 6) and 0.5713825 (f = 26) at 20, and 0.5326084 (f = 5) and 0.5131541 (f = 27) at 22 (the table's
// ties make them differ; a cap at 16 gives 0.69 and 0.62). Then the taps of a filter widened by 64 or more: Lanczos6 has 385 (the pixels within
// 3 * 64 + 0.5 of the sample), within ofxsFilterRowsMaxTaps.
void
testCap()
{
    const Source card(32, 32, true);
    const struct
    {
        double scale; // the scale down
        double alpha[2]; // the reference's alphas at f = 16 - scale / 2 and 16 + scale / 2
    } cases[] = { { 20., { 0.5906079, 0.5713825 } }, { 22., { 0.5326084, 0.5131541 } } };
    for (const auto& c : cases) {
        for (int i = 0; i < 2; ++i) {
            // the output pixels 15 and 16 sample the source at 16 -+ scale / 2
            const double f = 16. + c.scale * (i + 0.5 - 1.);
            float a = -1.f;
            OFX::ofxsFilterInterpolate2DRows<float, 1, OFX::eFilterCubic, false>(f, f, c.scale, 0., 0., c.scale, card.image.get(), true, &a);
            check(std::abs(a - c.alpha[i]) <= 1e-6, "the centre alphas of a card scaled down by 20 or 22 are the reference's", a);
        }
    }
    for (const double w : { 64., 1000. }) {
        OFX::OfxsFilterRowsTaps<OFX::eFilterLanczos6> t;
        const bool ok = OFX::ofxsFilterRowsTaps<OFX::eFilterLanczos6>(500.3, w, true, 0, 1000, 0, 1000, &t);
        check(ok && (t.n == 385) && (t.n <= OFX::ofxsFilterRowsMaxTaps(OFX::eFilterLanczos6)), "a filter widened by 64 or more has 385 taps", t.n);
        double sum = 0.;
        for (int i = 0; i < t.n; ++i) {
            sum += t.k[i];
        }
        check(std::abs(sum - 1.) <= 1e-12, "the 385 taps sum to 1", sum);
    }
}

} // namespace

// Rows (compat): the widths across a row in perspective (ofxsFilterRowsCrossOfRow), against the reference: the entries
// per pixel of the table that its corner pin reads in each source column (one white source pixel at a time, the filter
// across the row fitted to the output), for four rows of three pins whose source fills the format: two that cross the
// source from its left to its right, one that enters it through its top and one that leaves it through its bottom.
void
testCross()
{
    struct Row
    {
        const char* name;
        double h[9]; // output to source, in pixels
        int y;
        int w, ht; // the source and the format
        int first; // the first source column measured
        std::vector<int> entries;
    };
    const Row rows[] = {
        { "keystone64_y14", { 0.8255638645163346, 0.020639096612908338, -5.035939573549639, -0.23371092638547672, 1.324361916184368, -3.895182106424612, -0.013409992808071619, -0.002308456934537244, 1.0 }, 14, 64, 64, 0,
          { 43, 42, 41, 41, 40, 40, 39, 39, 38, 38, 37, 37, 36, 36, 36, 35, 35, 34, 34, 34, 33, 33, 33, 32, 32, 32, 31, 31, 31, 30, 30, 30, 29, 29, 29, 29, 28, 28, 28, 28, 27, 27, 27, 27, 26, 26, 26, 26, 25, 25, 25, 25, 25, 24, 24, 24, 24, 24, 23, 23, 23, 23, 23, 23 } },
        { "mild64_y13", { 3.9752544606585576, -0.20922391898202997, -37.241857578801216, 0.1793347876988824, 3.586695753977646, -44.83369692472057, 0.008489485704780851, -0.0008316753139574417, 1.0 }, 13, 64, 64, 0,
          { 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21 } },
        { "wide96_y31", { 2.925269760658717, -0.7313174401646794, -7.3131744016467914, 0.11025587361261385, 1.5435822305765943, -9.70251687791002, 0.012660236748738006, -0.01136764226658354, 1.0 }, 31, 96, 48, 30,
          { 28, 28, 28, 28, 29, 29, 29, 29, 29, 29, 30, 30, 30, 30, 30, 30, 31, 31, 31, 31, 31, 31, 32, 32, 32, 32, 32, 33, 33, 33, 33, 33, 34, 34, 34, 34, 35, 35, 35, 35, 35, 36, 36, 36, 36, 37, 37, 37, 37, 38, 38, 38, 38, 39, 39, 39, 40, 40, 40, 41, 41, 41, 41, 42, 42, 42 } },
        { "keystone64_y36", { 0.8255638645163346, 0.020639096612908338, -5.035939573549639, -0.23371092638547672, 1.324361916184368, -3.895182106424612, -0.013409992808071619, -0.002308456934537244, 1.0 }, 36, 64, 64, 0,
          { 38, 37, 37, 36, 36, 36, 35, 35, 34, 34, 33, 33, 33, 32, 32, 32, 31, 31, 30, 30, 30 } },
    };
    for (const Row& r : rows) {
        const OFX::Matrix3x3 H(r.h[0], r.h[1], r.h[2], r.h[3], r.h[4], r.h[5], r.h[6], r.h[7], r.h[8]);
        const OfxRectI box = {0, 0, r.w, r.ht};
        OFX::OfxsFilterRowsCross cross;
        const bool ok = OFX::ofxsFilterRowsCrossOfRow(H, r.y, box, true, box, &cross);
        check(ok && cross.on, r.name, 0);
        if (!ok) {
            continue;
        }
        for (size_t i = 0; i < r.entries.size(); ++i) {
            const int column = r.first + (int)i;
            const int e = OFX::ofxsFilterRowsEntries( OFX::ofxsFilterPrefilterClampWidth(cross.width(column), OFX::kOfxsFilterRowsMaxWidth) );
            check(e == r.entries[i], r.name, column);
        }
        // the source RoI is sized for these widths: none is beyond the bound over the row's part in the image of the
        // source (ofxsFilterRowsWidthsRegion), whatever the tile (here one pixel, at each end of the format)
        for (int tile = 0; tile < 2; ++tile) {
            const OfxRectD pixel = { tile ? r.w - 1. : 0., (double)r.y, tile ? (double)r.w : 1., r.y + 1. };
            const OfxRectD region = OFX::ofxsFilterRowsWidthsRegion(H, pixel, &box);
            const double bound = OFX::ofxsFilterPrefilterWidthsBound(H, region, OFX::kOfxsFilterRowsMaxWidth).y;
            check( (cross.width(INT_MIN / 2) <= bound) && (cross.width(INT_MAX / 2) <= bound) && (cross.wL <= bound) && (cross.wR <= bound),
                   "the widths of the row are within the bound of the source RoI", bound );
        }
        // without the format: the same, as the output fits it
        OFX::OfxsFilterRowsCross plain;
        check(OFX::ofxsFilterRowsCrossOfRow(H, r.y, box, false, box, &plain) && (plain.wL == cross.wL) && (plain.wR == cross.wR) &&
              (plain.first == cross.first) && (plain.count == cross.count), "the widths without the format", r.y);
    }
    // no perspective, an empty source, a row that misses the source: the width of each pixel
    {
        const OfxRectI box = {0, 0, 64, 64};
        const OfxRectI none = {0, 0, 0, 0};
        OFX::OfxsFilterRowsCross cross;
        check(!OFX::ofxsFilterRowsCrossOfRow(OFX::Matrix3x3(2., 0.3, 1., 0.1, 3., 2., 0., 0., 1.), 10, box, true, box, &cross) && !cross.on, "no widths without perspective", 0);
        const Row& r = rows[0];
        const OFX::Matrix3x3 H(r.h[0], r.h[1], r.h[2], r.h[3], r.h[4], r.h[5], r.h[6], r.h[7], r.h[8]);
        check(!OFX::ofxsFilterRowsCrossOfRow(H, 14, none, true, box, &cross) && !cross.on, "no widths of an empty source", 0);
        check(!OFX::ofxsFilterRowsCrossOfRow(H, 200, box, true, box, &cross) && !cross.on, "no widths of a row outside the source", 0);
        // an infinite or empty source RoD (not known): the source RoI is sized for every column of the row, the cap
        const OfxRectD pixel = { 0., 14., 1., 15. };
        const OfxRectD all = OFX::ofxsFilterRowsWidthsRegion(H, pixel, nullptr);
        check( (all.x1 == -HUGE_VAL) && (all.x2 == HUGE_VAL) &&
               (OFX::ofxsFilterPrefilterWidthsBound(H, all, OFX::kOfxsFilterRowsMaxWidth).y == OFX::kOfxsFilterRowsMaxWidth),
               "an unknown source RoD: the widths of every column, the cap", 0 );
    }
}

// Rows (compat)'s ofxsFilterInterpolate2DRows with the widths of a row: in each source column the filter across the row
// has the width of the column, so with the same width at both ends it is the plain one with that Jyy, bit for bit, and
// with two widths it is not
void
testCrossInterpolate(const Source& src)
{
    using Compat = OFX::OfxsFilterRowsCompatTraits;
    const auto interpolate = [&](double jxx, double jxy, double jyx, double jyy, const OFX::OfxsFilterRowsCompatRow* row) {
        float v = -1.f;
        OFX::ofxsFilterInterpolate2DRows<float, 1, OFX::eFilterCubic, false, Compat>(30.3, 28.6, jxx, jxy, jyx, jyy, src.image.get(), true, &v,
                                                                                    OFX::FilterClampEnum::eFilterClampSourceRange, false, row);

        return v;
    };
    OFX::OfxsFilterRowsCompatRow row;
    row.cross.on = true;
    row.cross.wL = row.cross.wR = 2.3;
    row.cross.first = 3;
    row.cross.count = 40;
    const float b = interpolate(1.4, 0.2, 0.3, 2.3, nullptr);
    float a = interpolate(1.4, 0.2, 0.3, 5., &row);
    check(a == b, "the widths of the row replace Jyy", a - b);
    row.cross.wR = 4.;
    const float c = interpolate(1.4, 0.2, 0.3, 5., &row);
    check(c != b, "the width changes along the row", c - b);
    // a row that follows the columns of the source keeps its own widths
    row.cross.wL = row.cross.wR = 2.3;
    a = interpolate(0.3, 2., -1.7, 0.4, &row);
    check(a == interpolate(0.3, 2., -1.7, 0.4, nullptr), "a row along the columns is unchanged", a);
}

// The render of Transform3x3 (transform3x3InterpolateRow) with Rows (compat) gives each row of a perspective its widths:
// a row of a corner pin is, pixel by pixel, ofxsFilterInterpolate2DRows with the widths of ofxsFilterRowsCrossOfRow, bit
// for bit, and not the one without them
void
testCrossRender(const Source& src)
{
    using Compat = OFX::OfxsFilterRowsCompatTraits;
    const OFX::Matrix3x3 H(0.8255638645163346, 0.020639096612908338, -5.035939573549639, -0.23371092638547672, 1.324361916184368, -3.895182106424612,
                           -0.013409992808071619, -0.002308456934537244, 1.0);
    const OfxRectI box = {0, 0, kW, kH};
    const int y = 14, x1 = 6, x2 = 38;
    OFX::Transform3x3Sampling s = { src.image.get(), src.image->getBounds(), false, false, false, false };
    s.rows = true;
    s.rowsCompat = true;
    s.rowsFormat = true;
    s.format = box;
    float row[x2 - x1];
    OFX::transform3x3InterpolateRow<float, 1, OFX::eFilterCubic>(s, H, y, x1, x2, row);
    OFX::OfxsFilterRowsCompatRow compat;
    check(OFX::ofxsFilterRowsCrossOfRow(H, y, box, true, box, &compat.cross), "the widths of the rendered row", 0);
    int differ = 0;
    for (int x = x1; x < x2; ++x) {
        double fx, fy, J[4];
        const OfxRectI anywhere = {INT_MIN, INT_MIN, INT_MAX, INT_MAX};
        check(OFX::ofxsFilterTransformPixel(H, x, y, anywhere, false, &fx, &fy, J), "the rendered row is in front of the camera", x);
        float a = -1.f, b = -1.f;
        OFX::ofxsFilterInterpolate2DRows<float, 1, OFX::eFilterCubic, false, Compat>(fx, fy, J[0], J[1], J[2], J[3], src.image.get(), false, &a,
                                                                                    OFX::FilterClampEnum::eFilterClampSourceRange, false, &compat);
        OFX::ofxsFilterInterpolate2DRows<float, 1, OFX::eFilterCubic, false, Compat>(fx, fy, J[0], J[1], J[2], J[3], src.image.get(), false, &b);
        check(row[x - x1] == a, "the render uses the widths of the row", x);
        differ += (a != b);
    }
    check(differ > (x2 - x1) / 2, "the widths of the row change the render", differ);
}

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;

    // Rows (compat): the widths across a row in perspective
    testCross();

    // the table
    testTable<OFX::eFilterBilinear>("the table of Bilinear");
    testTable<OFX::eFilterCubic>("the table of Cubic");
    testTable<OFX::eFilterKeys>("the table of Keys");
    testTable<OFX::eFilterSimon>("the table of Simon");
    testTable<OFX::eFilterRifman>("the table of Rifman");
    testTable<OFX::eFilterMitchell>("the table of Mitchell");
    testTable<OFX::eFilterParzen>("the table of Parzen");
    testTable<OFX::eFilterNotch>("the table of Notch");
    testTable<OFX::eFilterLanczos4>("the table of Lanczos4");
    testTable<OFX::eFilterLanczos6>("the table of Lanczos6");
    testTable<OFX::eFilterSinc4>("the table of Sinc4");
    check(std::abs(OFX::ofxsFilterRowsKernel<OFX::eFilterMitchell>(0) - 8. / 9.) <= 1e-15, "Mitchell is 8 / 9 at 0", 0);
    check(std::abs(OFX::ofxsFilterRowsKernel<OFX::eFilterMitchell>(kN) - 1. / 18.) <= 1e-15, "Mitchell is 1 / 18 at one pixel", 0);

    // a tie: a filter widened by 1 / 0.7 (45 entries per pixel) at 37, between the pixels 36 and 37, whose
    // centres are 22.5 entries away: the pixel 36 reads the entry -23 and the pixel 37 the entry 22
    {
        OFX::OfxsFilterRowsTaps<OFX::eFilterLanczos4> t;
        const bool ok = OFX::ofxsFilterRowsTaps<OFX::eFilterLanczos4>(37., 1. / 0.7, true, 0, kW, 0, kW, &t);
        check(ok, "the taps of the tie", 0);
        if (ok) {
            const double k36 = t.k[36 - t.first], k37 = t.k[37 - t.first];
            const double e23 = OFX::ofxsFilterRowsKernel<OFX::eFilterLanczos4>(-23), e22 = OFX::ofxsFilterRowsKernel<OFX::eFilterLanczos4>(22);
            check(std::abs(k36 * e22 - k37 * e23) <= 1e-15, "a tie reads the lower entry", k36 / k37);
            check(k36 < k37, "the two taps of a tie differ", k36 / k37);
        }
    }

    // a tap on a tie in exact arithmetic, a few ulps off it in double, reads the entry of the exact tie: the entries
    // come from one rounding for all the taps, not from each tap's distance. 15.2 is 15.1999999999999993 in double, so
    // with 45 entries per pixel (a scale by 0.7) the taps of the pixels 14, 15 and 16 are -31.5, 13.5 and 58.5
    // entries away plus about 3e-14, and read the entries -32, 13 and 58 (Cubic, normalised), as the reference host
    // does, which rounds these distances to single precision, onto the ties
    {
        const double f = 15.2;
        OFX::OfxsFilterRowsTaps<OFX::eFilterCubic> t;
        const bool ok = OFX::ofxsFilterRowsTaps<OFX::eFilterCubic>(f, 1. / 0.7, true, 0, kW, 0, kW, &t);
        check(ok, "the taps near a tie", 0);
        if (ok) {
            const double e[3] = { OFX::ofxsFilterRowsKernel<OFX::eFilterCubic>(-32), OFX::ofxsFilterRowsKernel<OFX::eFilterCubic>(13),
                                  OFX::ofxsFilterRowsKernel<OFX::eFilterCubic>(58) };
            const double sum = e[0] + e[1] + e[2];
            for (int i = 0; i < t.n; ++i) {
                const int p = t.first + i;
                const double expected = (p >= 14 && p <= 16) ? e[p - 14] / sum : 0.;
                check(std::abs(t.k[i] - expected) <= 1e-15, "a tap just off a tie reads the entry of the tie", t.k[i] - expected);
            }
        }
    }

    testReach<OFX::eFilterCubic>("the reach of Cubic");
    testReach<OFX::eFilterMitchell>("the reach of Mitchell");
    testReach<OFX::eFilterLanczos6>("the reach of Lanczos6");

    const Source src;
    testCap();
    testCrossInterpolate(src);
    testCrossRender(src);
    testDefinition<OFX::eFilterCubic, false>(src, "Cubic is its definition");
    testDefinition<OFX::eFilterCubic, true>(src, "Cubic with Clamp is its definition");
    testDefinition<OFX::eFilterMitchell, false>(src, "Mitchell is its definition");
    testDefinition<OFX::eFilterMitchell, true>(src, "Mitchell with Clamp is its definition");
    testDefinition<OFX::eFilterLanczos6, false>(src, "Lanczos6 is its definition");
    testDefinition<OFX::eFilterLanczos6, true>(src, "Lanczos6 with Clamp is its definition");
    testDefinition<OFX::eFilterSinc4, false>(src, "Sinc4 is its definition");
    {
        const Source large(400, 400);
        testDefinitionLarge<OFX::eFilterCubic, false>(large, "Cubic is its definition on a large source");
        testDefinitionLarge<OFX::eFilterLanczos6, true>(large, "Lanczos6 with Clamp is its definition on a large source");
    }
    testNotKernel<OFX::eFilterImpulse>(src, "Impulse is the nearest pixel on the row's line");
    testNotKernel<OFX::eFilterBox>(src, "Box is ofxsFilterInterpolate2DSuper");

    return SxCheck::summary("prefilter rows");
}
