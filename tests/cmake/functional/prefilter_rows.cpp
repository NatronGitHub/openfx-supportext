// functional_prefilter_rows: Downscale Filtering's Rows (ofxsFilterInterpolate2DRows), on a float Alpha source
// with the real ofxsFilter.h. Rows is defined in doc/filtering.md: a row of the output is a line across the
// source; along the source axis that the line follows most, the filter is centred on the sample and widened
// by the step along the row, up to 64; in each source column (or row) it takes in, the filter of the other axis is
// centred on the line. The filters are read from a table of 64 entries per pixel.
//
// What it checks:
// - the table (ofxsFilterRowsKernel): the kernel of the filter at entry / 64, but Mitchell with B = C = 0.33
//   (0.89 at 0, 0.055 at one pixel), and the sinc-based filters corrected so that the entries one pixel apart
//   sum to 1, on the entry within half a pixel of the sample (-32 < entry <= 32) only;
// - the taps (ofxsFilterRowsTaps): they sum to 1, a tap exactly half an entry away reads the lower entry (a
//   filter widened by 1 / 0.7 at a source position between two pixels), a tap just off a tie (3e-14 entry, in
//   double) reads its nearest entry, and they stay within the reach that Transform3x3Plugin::getPrefilterRoIExpansion
//   adds to the source RoI (ofxsFilterRowsReach), for 8000 derivatives,
//   among them the widths that the table rounds up the most (by 14 to 16, and by 42 to 46, one entry per pixel),
//   widths beyond the cap, and rows at nearly 45 degrees;
// - the definition: ofxsFilterInterpolate2DRows is, within 1e-6, the definition evaluated naively here, for
//   Cubic, Mitchell, Lanczos6 and Sinc4, without and with Clamp and Black Outside, for derivatives that follow
//   the rows or the columns of the source (rotations, scales down to 1/100, beyond the cap of 64, skews), inside the
//   source and across its edges, and at the centre of a 400 x 400 source scaled down by 40 and 64;
// - the wide filters: Rows widens its filters beyond Exact's cap of 16 (from 64 / 1.5 the table reads one entry per
//   pixel, so a wider filter is the same; the widths are clamped to 64): the reference's alphas of a 32 x 32 opaque
//   card scaled down by 20 and by 22 (Card3D with a Lens-In Focal of 10 and 11, measured), within 1e-6, where a cap
//   at 16 gives 0.69 and 0.62; a filter widened by 64 or more has its 385 taps (Lanczos6), the largest reach;
// - Impulse and Box, which are not kernel filters: Impulse is the nearest pixel along the row, then on the line,
//   and Box the supersampling ofxsFilterInterpolate2DSuper (as Exact and Feline do), bit for bit;
// - the output pixels that Rows renders with Black Outside (ofxsFilterRowsOutputBox), against the first and last
//   ones the reference renders for scales by 0.3, 0.5 and 0.8 and fractional translations, and those of the box
//   that it renders (ofxsFilterRowsOutputMeets): all of them for a scale, those that overlap the image for a
//   rotation, and in perspective, also mirrored, the pixels that a separate intersection test of the pixel and the
//   image gives.
//
// Why: Rows must compute its definition, which is what the reference host's Transform computes (measured: see
// doc/filtering.md), and the host must be asked for every pixel it reads. Its tap arrays are sized per filter for
// the widest filter (ofxsFilterRowsMaxTaps), and the taps are bounded by the arrays' own size, so a render
// cannot write beyond them; a size too short would drop taps, which the 385 taps of the cap check catch.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

#include "MockHost.h"

#include "ofxsFilter.h"

namespace {

int gChecks = 0;
int gFailures = 0;

void
check(bool ok,
      const char* what,
      double v)
{
    ++gChecks;
    if (!ok) {
        ++gFailures;
        std::printf("FAIL: %s (%.17g)\n", what, v);
    }
}

// The closed pixel (x, y) and the closed convex quad q intersect, computed apart from ofxsFilterRowsOutputMeets: a corner
// of one is in the other, or an edge of the pixel crosses an edge of the quad (both closed)
double
cross(double ax,
      double ay,
      double bx,
      double by,
      double cx,
      double cy)
{
    return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
}

bool
inQuad(const OFX::OfxsFilterRowsOutputQuad& q,
       double px,
       double py)
{
    bool neg = false, pos = false;
    for (int i = 0; i < 4; ++i) {
        const int j = (i + 1) & 3;
        const double c = cross(q.x[i], q.y[i], q.x[j], q.y[j], px, py);
        neg = neg || (c < 0.);
        pos = pos || (c > 0.);
    }

    return !(neg && pos);
}

bool
segmentsMeet(double ax,
             double ay,
             double bx,
             double by,
             double cx,
             double cy,
             double dx,
             double dy)
{
    const double d1 = cross(cx, cy, dx, dy, ax, ay), d2 = cross(cx, cy, dx, dy, bx, by);
    const double d3 = cross(ax, ay, bx, by, cx, cy), d4 = cross(ax, ay, bx, by, dx, dy);
    if ( ( (d1 > 0. && d2 < 0.) || (d1 < 0. && d2 > 0.) ) && ( (d3 > 0. && d4 < 0.) || (d3 < 0. && d4 > 0.) ) ) {
        return true;
    }
    // an end on the other segment
    const auto on = [](double ux, double uy, double vx, double vy, double wx, double wy, double c) {
        return c == 0. && (std::min)(ux, vx) <= wx && wx <= (std::max)(ux, vx) && (std::min)(uy, vy) <= wy && wy <= (std::max)(uy, vy);
    };

    return on(cx, cy, dx, dy, ax, ay, d1) || on(cx, cy, dx, dy, bx, by, d2) || on(ax, ay, bx, by, cx, cy, d3) ||
           on(ax, ay, bx, by, dx, dy, d4);
}

bool
pixelMeetsQuad(const OFX::OfxsFilterRowsOutputQuad& q,
               int x,
               int y)
{
    const double px[4] = { (double)x, x + 1., x + 1., (double)x };
    const double py[4] = { (double)y, (double)y, y + 1., y + 1. };
    for (int c = 0; c < 4; ++c) {
        if ( inQuad(q, px[c], py[c]) ) {
            return true;
        }
        if ( (q.x[c] >= x) && (q.x[c] <= x + 1.) && (q.y[c] >= y) && (q.y[c] <= y + 1.) ) {
            return true;
        }
    }
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            if ( segmentsMeet(px[i], py[i], px[(i + 1) & 3], py[(i + 1) & 3], q.x[j], q.y[j], q.x[(j + 1) & 3], q.y[(j + 1) & 3]) ) {
                return true;
            }
        }
    }

    return false;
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
        props.p[kOfxImagePropData] = { (void*)&data[0] };
        props.i[kOfxImagePropRowBytes] = { (int)(w * sizeof(float)) };
        props.d[kOfxImagePropPixelAspectRatio] = { 1. };
        props.s[kOfxImageEffectPropComponents] = { kOfxImageComponentAlpha };
        props.s[kOfxImageEffectPropPixelDepth] = { kOfxBitDepthFloat };
        props.s[kOfxImageEffectPropPreMultiplication] = { kOfxImagePreMultiplied };
        props.i[kOfxImagePropRegionOfDefinition] = { 0, 0, w, h };
        props.i[kOfxImagePropBounds] = { 0, 0, w, h };
        props.s[kOfxImagePropField] = { kOfxImageFieldNone };
        props.s[kOfxImagePropUniqueIdentifier] = { "source" };
        props.d[kOfxImageEffectPropRenderScale] = { 1., 1. };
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
    if (filter == OFX::eFilterMitchell) {
        return OFX::ofxsFilterBCKernel(OFX::kOfxsFilterRowsMitchellBC, OFX::kOfxsFilterRowsMitchellBC, (double)entry / kN);
    }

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
    for (int i = 0; i < kNaiveTaps; ++i) {
        // the nearest entry, a tie to the lower entry
        const double entry = std::ceil( (*first + i + 0.5 - f) * entries - 0.5 );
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
    // the derivatives (Jxx, Jxy, Jyx, Jyy): rotations that follow the rows and the columns, scales, Exact's cap (16)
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
// rows of J, clamped (the filter along the row within the reach of its own width). The derivatives: random ones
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
    std::printf("  %s: the farthest tap is %.3g pixel inside the reach\n", what, -worst);
}
// Rows widens its filters beyond Exact's cap of 16. Measured on the reference with Card3D, a 32 x 32 opaque card (alpha 1)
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

int
main()
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;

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
    check(std::abs(OFX::ofxsFilterRowsKernel<OFX::eFilterMitchell>(0) - 0.89) <= 1e-15, "Mitchell is 0.89 at 0", 0);
    check(std::abs(OFX::ofxsFilterRowsKernel<OFX::eFilterMitchell>(kN) - 0.055) <= 1e-15, "Mitchell is 0.055 at one pixel", 0);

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

    // a tap just off a tie reads its nearest entry: the distances are computed in double, not rounded to a tie
    // first. 15.2 is 15.1999999999999993 in double, so with 45 entries per pixel (a scale by 0.7) the taps of the
    // pixels 14, 15 and 16 are -31.5, 13.5 and 58.5 entries away plus about 3e-14, and read the entries -31, 14
    // and 59 (Cubic, normalised). The reference host rounds these distances to single precision, onto the ties,
    // and reads -32, 13 and 58 (doc/filtering.md, "What still differs")
    {
        const double f = 15.2;
        OFX::OfxsFilterRowsTaps<OFX::eFilterCubic> t;
        const bool ok = OFX::ofxsFilterRowsTaps<OFX::eFilterCubic>(f, 1. / 0.7, true, 0, kW, 0, kW, &t);
        check(ok, "the taps near a tie", 0);
        if (ok) {
            const double e[3] = { OFX::ofxsFilterRowsKernel<OFX::eFilterCubic>(-31), OFX::ofxsFilterRowsKernel<OFX::eFilterCubic>(14),
                                  OFX::ofxsFilterRowsKernel<OFX::eFilterCubic>(59) };
            const double sum = e[0] + e[1] + e[2];
            for (int i = 0; i < t.n; ++i) {
                const int p = t.first + i;
                const double expected = (p >= 14 && p <= 16) ? e[p - 14] / sum : 0.;
                check(std::abs(t.k[i] - expected) <= 1e-15, "a tap just off a tie reads its nearest entry", t.k[i] - expected);
            }
        }
    }

    // the output pixels that Rows renders with Black Outside (ofxsFilterRowsOutputBox), as measured on the reference
    // with a 32 x 32 source scaled by s and translated by t on both axes (Mitchell): the first and last columns
    // (and rows) it renders, the others black (none where the grown source's image ends on a pixel edge, where
    // the reference's rounding decides)
    {
        const struct
        {
            double s, t;
            int first, last;
        } boxes[] = {
            { 0.5, 0., -1, 16 }, { 0.3, 0., -1, 9 }, { 0.3, 0.15, -1, 10 }, { 0.3, 0.35, 0, 10 }, { 0.5, 0.4, -1, 16 },
            { 0.5, 0.6, 0, 17 }, { 0.8, 0.5, -1, 26 }, { 0.8, 0.65, -1, 27 }, { 0.8, 0.85, 0, 27 },
        };
        const OfxRectI rod = { 0, 0, 32, 32 };
        for (const auto& b : boxes) {
            // the inverse transform, output to source pixels
            const OFX::Matrix3x3 H(1. / b.s, 0., -b.t / b.s, 0., 1. / b.s, -b.t / b.s, 0., 0., 1.);
            OfxRectI box;
            const bool ok = OFX::ofxsFilterRowsOutputBox(H, rod, &box);
            check(ok && (box.x1 == b.first) && (box.x2 == b.last + 1) && (box.y1 == b.first) && (box.y2 == b.last + 1),
                  "Rows renders the output pixels that overlap the source grown by one pixel", b.s + b.t);
        }
        // in the box, the pixels that overlap the image (ofxsFilterRowsOutputMeets): every pixel where the image is a
        // rectangle, also the last one, which only touches it (a scale by 0.5 and a translation by 0.5: the grown
        // source's image is [0, 17]); rotated by 30 degrees and scaled by 0.1 about the centre (the reference's render
        // of a 32 x 32 card: 18 pixels, and 2 that it leaves black, see doc/filtering.md), not the 16 others, which
        // are near the corners of the box
        {
            const OFX::Matrix3x3 H(2., 0., -1., 0., 2., -1., 0., 0., 1.);
            OfxRectI box = {0, 0, 0, 0};
            OFX::OfxsFilterRowsOutputQuad quad = {};
            bool all = OFX::ofxsFilterRowsOutputBox(H, rod, &box) && OFX::ofxsFilterRowsOutputQuadOf(H, rod, &quad) &&
                       (box.x1 == 0) && (box.x2 == 18);
            for (int y = box.y1; all && y < box.y2; ++y) {
                for (int x = box.x1; x < box.x2; ++x) {
                    all = all && OFX::ofxsFilterRowsOutputMeets(quad, x, y);
                }
            }
            check(all, "where the image is a rectangle, Rows renders its whole box, the pixels that touch it included", 0);
            const double c = std::cos(OFXS_PI / 6) / 0.1, sn = std::sin(OFXS_PI / 6) / 0.1;
            const OFX::Matrix3x3 R(c, sn, 16. - 16. * (c + sn), -sn, c, 16. - 16. * (c - sn), 0., 0., 1.);
            int n = 0;
            const bool ok = OFX::ofxsFilterRowsOutputBox(R, rod, &box) && OFX::ofxsFilterRowsOutputQuadOf(R, rod, &quad);
            for (int y = box.y1; ok && y < box.y2; ++y) {
                for (int x = box.x1; x < box.x2; ++x) {
                    n += OFX::ofxsFilterRowsOutputMeets(quad, x, y) ? 1 : 0;
                }
            }
            check(ok && (box.x2 - box.x1 == 6) && (box.y2 - box.y1 == 6) && (n == 20) &&
                  !OFX::ofxsFilterRowsOutputMeets(quad, box.x1, box.y1) && !OFX::ofxsFilterRowsOutputMeets(quad, box.x2 - 1, box.y2 - 1),
                  "rotated, Rows renders the pixels of its box that overlap the image", n);
        }
        // in perspective (a quadrilateral that is not a parallelogram) and mirrored (its corners the other way
        // around), ofxsFilterRowsOutputMeets is the closed intersection of the pixel and the quad, computed apart
        // (pixelMeetsQuad), at every pixel of the box
        for (int mirror = 0; mirror < 2; ++mirror) {
            // the forward transform about (24, 24): a scale by 0.5, a rotation by 10 degrees, then a perspective
            const double c = std::cos(OFXS_PI / 18), sn = std::sin(OFXS_PI / 18);
            const OFX::Matrix3x3 T(1., 0., 24., 0., 1., 24., 0., 0., 1.), Ti(1., 0., -24., 0., 1., -24., 0., 0., 1.);
            const OFX::Matrix3x3 P(1., 0., 0., 0., 1., 0., 0.04, 0., 1.);
            const OFX::Matrix3x3 RS(0.5 * c, -0.5 * sn, 0., 0.5 * sn, 0.5 * c, 0., 0., 0., 1.);
            const OFX::Matrix3x3 M(mirror ? -1. : 1., 0., mirror ? 32. : 0., 0., 1., 0., 0., 0., 1.);
            const OFX::Matrix3x3 F = T * P * RS * Ti * M;
            OFX::Matrix3x3 Hp;
            OfxRectI box = {0, 0, 0, 0};
            OFX::OfxsFilterRowsOutputQuad quad = {};
            bool ok = F.inverse(&Hp) && OFX::ofxsFilterRowsOutputBox(Hp, rod, &box) && OFX::ofxsFilterRowsOutputQuadOf(Hp, rod, &quad);
            int n = 0, differ = 0;
            for (int y = box.y1; ok && y < box.y2; ++y) {
                for (int x = box.x1; x < box.x2; ++x) {
                    const bool meets = OFX::ofxsFilterRowsOutputMeets(quad, x, y);
                    n += meets ? 1 : 0;
                    differ += (meets != pixelMeetsQuad(quad, x, y)) ? 1 : 0;
                }
            }
            check(ok && (differ == 0) && (n < (box.x2 - box.x1) * (box.y2 - box.y1)),
                  mirror ? "mirrored perspective: Rows renders the pixels that overlap the image" :
                  "perspective: Rows renders the pixels that overlap the image", differ);
        }
        // behind the camera: every pixel is rendered
        OfxRectI box;
        check(!OFX::ofxsFilterRowsOutputBox(OFX::Matrix3x3(1., 0., 0., 0., 1., 0., 0.1, 0., 1.), rod, &box),
              "no box when a corner of the source is behind the camera", 0);
    }

    testReach<OFX::eFilterCubic>("the reach of Cubic");
    testReach<OFX::eFilterMitchell>("the reach of Mitchell");
    testReach<OFX::eFilterLanczos6>("the reach of Lanczos6");

    const Source src;
    testCap();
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

    std::printf("prefilter rows: %d checks, %d failed\n", gChecks, gFailures);

    return gFailures ? 1 : 0;
}
