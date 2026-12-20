/* -*- mode: c++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4; -*- */
/* ***** BEGIN LICENSE BLOCK *****
 * This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
 * (C) 2026 The Natron Developers
 *
 * openfx-supportext is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * openfx-supportext is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with openfx-supportext.  If not, see <http://www.gnu.org/licenses/gpl-2.0.html>
 * ***** END LICENSE BLOCK ***** */

/*
 * The sector star, exactly box-filtered (header only, no OFX dependency, double precision).
 *
 * A sector star is a disc divided into `cycles` periods of a pattern that depends only on the angle:
 * the sinusoidal star of ISO 12233:2014, also known as a Siemens star, or its binary (bar) variant.
 * In chart coordinates, with (r, theta) the polar coordinates about the centre (cx, cy):
 *     r <  rMin          inner
 *     rMin <= r <= rMax  mean + amplitude * cos(cycles * theta + phase)          (sinusoidal)
 *                        mean + amplitude * sign(cos(cycles * theta + phase))    (binary)
 *     r >  rMax          outer
 * so that phase 0 puts a maximum (a light sector's middle) at theta = 0.
 *
 * The means over footprints (a box filter) are exact up to rounding: within 3e-12 of a brute-force
 * quadrature, on values in [0, 1], over 900 random footprints up to a radius of 1500 and 144 cycles
 * and 18 worst cases of the fast path, within 2e-13 over 100 squares across a circle of radius 875
 * with 4000 to 100000 cycles, and within 6.6e-12 over 106 squares with 4000 to 100000 cycles, out to a
 * radius of N/2, where a long-double quadrature puts the header within 5.2e-12 and the brute force
 * within 2.2e-12 (measured). An ulp in a vertex's angle costs about N epsilon in phase over triangles
 * of the radius times the edge, so the largest errors are at 100000 cycles. The rounding also grows
 * like the distance of the footprint's chart-space preimage to the centre times the machine epsilon,
 * which is unbounded near the vanishing line of a perspective view (up to 8e-11 measured within 1.5
 * pixels of it, a chart-space radius of 1e6 to 1e9). They are the ground truth of filter benchmarks
 * and the pixels of a test pattern. The method, in doc/sector-star.md: for g a
 * function of the angle alone and any simple polygon P,
 *     integral_P g dA = 1/2 sum_edges cross(q0, q1) integral_0^1 g(theta(q0 + t (q1 - q0))) dt
 * (Green's theorem with the 1-form g/2 (x dy - y dx), which vanishes at the centre, so the centre
 * needs no special case). Each edge is clipped by the circles rMin and rMax, its parts outside a
 * circle replaced by the circle's arc. An edge integral of exp(i N theta) is Gauss-Legendre relative
 * to a reference phase when the edge subtends a phase span N dtheta of at most 8, and a closed form
 * otherwise, near the centre: an asymptotic series of a few terms, its remainder bounded by its last
 * term, when N is at least 56 times the edge's largest |tan u|, u the angle between the ray to a point
 * of the edge and the edge's normal (N >= 56 suffices when both ends are within 45 degrees of the
 * normal), and a two-term recurrence of N/2 + 1 steps for the other edges, whose line passes within
 * 56/N times their ends' distance of the centre, and for N below 56. So the cost of an affine view's
 * pixel does not grow with N, apart from those few edges; the binary star and perspective views still
 * cost in proportion to the footprint's phase span. The binary star cuts the polygon into triangles
 * and sectors. Under a homography, the image-space box is the chart-space
 * quadrilateral with the weight det(H) / (h33 D^2) on the 1-form, D the homogeneous denominator.
 *
 * The Python twin tools/sectorstar.py has the same functions and formulas: a change to one is
 * made in the other.
 *
 *   double value(const Params& p, double x, double y)
 *       the chart at a point.
 *   Frequency localFrequency(const Params& p, double x, double y)
 *       the local frequency cycles / (2 pi r), in cycles per unit, and its vector, along e_theta.
 *   double meanOverPolygon(const Params& p, const double (*pts)[2], int n)
 *       the mean over any simple polygon of n >= 3 vertices, in either orientation.
 *   double meanOverParallelogram(const Params& p, double x, double y, const double e1[2],
 *                                const double e2[2])
 *       the mean over the parallelogram (x, y) +- e1/2 +- e2/2: an affine view's pixel.
 *   double meanOverBoxHomography(const Params& p, const double H[3][3], double x0, double y0,
 *                                double x1, double y1)
 *       the mean over the image-space box [x0, x1] x [y0, y1] of the chart seen through the
 *       homography H (chart to image): a perspective view's pixel (sinusoidal star only).
 *   void meanOverRow(const Params& p, const double A[2][3], int y, int x0, int x1, double aperture,
 *                    double* out)
 *       a row of pixels of an affine view.
 */

#ifndef openfx_supportext_ofxsSectorStar_h
#define openfx_supportext_ofxsSectorStar_h

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <limits>
#include <optional>
#include <vector>

#include "ofxsMacros.h" // OFXS_PI (macros only, no OFX dependency)

namespace OFX {
namespace SectorStar {

// The chart.
struct Params
{
    int cycles = 144;     // N >= 1, the number of periods around the circle (ISO 12233:2014: 144)
    double phase = 0.;    // radians: 0 puts a maximum at theta = 0
    double mean = 0.5;
    double amplitude = 0.5; // mean * modulation, the modulation being (max - min) / (max + min)
    double rMin = 0.;     // the radius of the centre disc (0: none)
    double rMax = std::numeric_limits<double>::infinity(); // the outer radius
    double inner = 0.5;   // the value inside rMin
    double outer = 0.5;   // the value outside rMax
    bool binary = false;  // a square wave instead of the sinusoid
    double cx = 0.;       // the centre
    double cy = 0.;
};

// A local frequency, in cycles per unit: its magnitude f, and its vector (fx, fy).
struct Frequency
{
    double f;
    double fx;
    double fy;
};

namespace detail {
using Complex = std::complex<double>;
using Point = std::array<double, 2>;

inline constexpr double kPi = OFXS_PI;
inline constexpr double kTwoPi = 2. * kPi;
// edges whose phase span N |dtheta| is above this use the closed form, the others Gauss-Legendre
inline constexpr double kClosedFormSpan = 8.;

inline double
cross(const Point& a,
      const Point& b)
{
    return a[0] * b[1] - a[1] * b[0];
}

// cross(a, b) computed as cross(a, b - a): the products are |a| |b - a|, not |a| |b|, so the
// rounding stays relative to the result for a short edge far from the origin
inline double
crossEdge(const Point& a,
          const Point& b)
{
    return a[0] * (b[1] - a[1]) - a[1] * (b[0] - a[0]);
}

inline double
dot(const Point& a,
    const Point& b)
{
    return a[0] * b[0] + a[1] * b[1];
}

// cross(a, b) = a0 b1 - a1 b0 by Kahan's algorithm: w = a1 b0 rounded, e = w - a1 b0 exactly (a fused
// multiply-add), then fma(a0, b1, -w) + e. Its relative error is at most 2u, u = 2^-53 (Jeannerod,
// Louvet and Muller, "Further analysis of Kahan's algorithm for the accurate computation of 2x2
// determinants", Math. Comp. 82 (2013), https://doi.org/10.1090/S0025-5718-2013-02679-8), so a vertex's
// angle relative to a direction a, atan2(cross, dot), is within about an ulp of that angle rather than
// of epsilon (N epsilon in phase). Every product is either inside an fma or rounded and used only by
// fmas, so contraction (-ffp-contract=fast) has nothing to fuse that would count an error twice.
inline double
crossAccurate(const Point& a,
              const Point& b)
{
    const double w = a[1] * b[0];
    const double e = std::fma(-a[1], b[0], w);
    const double f = std::fma(a[0], b[1], -w);

    return f + e;
}

// the angle of q relative to the unit direction ref, within about an ulp of it
inline double
angleFrom(const Point& ref,
          const Point& q)
{
    return std::atan2( crossAccurate(ref, q), dot(ref, q) );
}

// the signed angle from a to b, in (-pi, pi]
inline double
signedAngle(const Point& a,
            const Point& b)
{
    return std::atan2( crossEdge(a, b), dot(a, b) );
}

// 2 sin(m du / 2) / m, and du for m = 0
inline double
sinHalfOver(int m,
            double du)
{
    return m == 0 ? du : 2. * std::sin(0.5 * m * du) / m;
}

// exp(i x) - 1, accurate for a small x
inline Complex
expIMinusOne(double x)
{
    return Complex(0., 2. * std::sin(0.5 * x) ) * std::polar(1., 0.5 * x);
}

// Gauss-Legendre nodes and weights on [-1, 1]
struct GaussLegendre
{
    int n;
    const double* x;
    const double* w;
};
inline constexpr double kGL8x[8] = { -0.960289856497536232, -0.796666477413626740, -0.525532409916328986,
                                     -0.183434642495649805, 0.183434642495649805, 0.525532409916328986,
                                     0.796666477413626740, 0.960289856497536232 };
inline constexpr double kGL8w[8] = { 0.101228536290376259, 0.222381034453374471, 0.313706645877887287,
                                     0.362683783378361983, 0.362683783378361983, 0.313706645877887287,
                                     0.222381034453374471, 0.101228536290376259 };
inline constexpr GaussLegendre kGL8 = { 8, kGL8x, kGL8w };
// the largest phase span of a parallelogram that takes the tensor rule (meanOverParallelogram),
// computed with at least kTensorMinCycles cycles: for fewer, the footprint would be nearer the centre,
// where the angle is less linear across it
inline constexpr double kTensorSpan = 2.5;
inline constexpr int kTensorMinCycles = 7;

// The homogeneous denominator of a homography, normalised by its value at the star's centre:
// D(y) = a y0 + b y1 + 1, with y relative to the centre; a = b = 0 for an affine view.
struct Denominator
{
    double a = 0.;
    double b = 0.;

    bool affine() const { return a == 0. && b == 0.; }

    double at(const Point& y) const { return a * y[0] + b * y[1] + 1.; }
};

// The sums over a region: its weighted area, and the weighted integral of exp(i N theta') - 1,
// theta' the angle relative to a reference angle.
struct Sums
{
    double area = 0.;
    Complex wave = 0.;
};

// asinh(s1) - asinh(s0) = log((s1 + h1) / (s0 + h0)), h = hypot(1, s), without cancellation when s0
// and s1 are close and large (log1p of the ratio minus 1, computed from s1 - s0)
inline double
asinhDiff(double s0,
          double s1)
{
    if ( (s0 < 0.) && (s1 < 0.) ) {
        return -asinhDiff(-s0, -s1);
    }
    if ( (s0 >= 0.) && (s1 >= 0.) ) {
        const double h0 = std::hypot(1., s0);
        const double h1 = std::hypot(1., s1);
        const double ratio = (s1 + h1) / (s0 + h0);
        if ( (ratio < 0.5) || (ratio > 2.) ) { // far from 1, the log of the ratio has no cancellation
            return std::log(ratio);
        }
        const double ds = s1 - s0;

        return std::log1p( ( ds + (s1 + s0) * ds / (h0 + h1) ) / (s0 + h0) );
    }

    return std::asinh(s1) - std::asinh(s0);
}

// The asymptotic series of J_n (secSquaredSeries) has at most kSeriesTerms terms, and is taken when
// n >= kSeriesMinRatio max(1, |s0|, |s1|), where it always converges within them (measured on 72000
// random edges with n from 56 to 100000: at most 29 terms, at the corner n = 56, |s| = 1, where the
// singularity is pi/4 away; at a ratio of 52, a few short edges need more than 40)
inline constexpr int kSeriesTerms = 40;
inline constexpr double kSeriesMinRatio = 56.;

// J_n = integral_{u0}^{u1} exp(i n u) sec^2(u) du (s = tan u, s0 < s1) by integration by parts, for a
// large n, as exp(i c) J_n: phi0 and phi1 are n u0 + c and n u1 + c. sec^2 is analytic on
// (-pi/2, pi/2); with P_k(s) = d^k sec^2(u) / du^k, a polynomial in s (P_0 = 1 + s^2,
// P_{k+1} = (1 + s^2) P_k'), and A_k = P_k / n^(k+1),
//     J_n = sum_{k=0}^{K-1} [ -i^(k+1) A_k(s) exp(i n u) ]_{u0}^{u1} + R_K,
//     R_K = (-1)^K / (i n)^K integral_{u0}^{u1} exp(i n u) P_K du.
// P_k has the parity of k and nonnegative coefficients, so |P_K(s)| = P_K(|s|) grows with |s|, and
// since P_K = dP_{K-1}/du, integral |P_K| du <= P_{K-1}(|s0|) + P_{K-1}(|s1|): the remainder is at most
// |A_{K-1}(s0)| + |A_{K-1}(s1)|, the sizes of the last terms, which fall like (k |s| / n)^k. The sum
// stops at the first term whose size is at most epsilon/2 J_0, J_0 = s1 - s0 >= |J_n| (epsilon the
// machine epsilon): its truncation error is below the rounding of the triangle's area. Its rounding is
// that of the first terms, (1 + s^2) / n at each end, and of the phases. Nothing when n is below the
// ratio, or (never measured above it) when the terms do not get that small.
inline std::optional<Complex>
secSquaredSeries(double s0,
                 double s1,
                 int n,
                 double phi0,
                 double phi1)
{
    if ( n < kSeriesMinRatio * (std::max)( 1., (std::max)( std::abs(s0), std::abs(s1) ) ) ) {
        return std::nullopt;
    }
    const double tol = 0.5 * std::numeric_limits<double>::epsilon() * (s1 - s0);
    // c[j]: the coefficient of s^j in A_k, of degree k + 2 and the parity of k (c[k + 4] is read)
    std::array<double, kSeriesTerms + 5> c{};
    c[0] = 1. / n;
    c[2] = 1. / n;
    const double t0 = s0 * s0;
    const double t1 = s1 * s1;
    Complex sum0 = 0.; // sum_k i^k A_k(s0)
    Complex sum1 = 0.;
    Complex ik = 1.;   // i^k
    for (int k = 0; k < kSeriesTerms; ++k) {
        const int parity = k % 2;
        double a0 = 0.;
        double a1 = 0.;
        for (int j = k + 2; j >= 0; j -= 2) { // Horner in s^2, on the coefficients of the parity of k
            a0 = a0 * t0 + c[j];
            a1 = a1 * t1 + c[j];
        }
        if (parity) {
            a0 *= s0;
            a1 *= s1;
        }
        sum0 += ik * a0;
        sum1 += ik * a1;
        if (std::abs(a0) + std::abs(a1) <= tol) {
            return Complex(0., -1.) * ( sum1 * std::polar(1., phi1) - sum0 * std::polar(1., phi0) );
        }
        // A_{k+1}: its coefficient of s^m, of the other parity, is ((m + 1) c[m + 1] + (m - 1) c[m - 1]) / n;
        // it goes where c is 0, then the parity of k is cleared
        for (int m = 1 - parity; m <= k + 3; m += 2) {
            c[m] = ( (m + 1) * c[m + 1] + (m >= 1 ? (m - 1) * c[m - 1] : 0.) ) / n;
        }
        for (int j = parity; j <= k + 2; j += 2) {
            c[j] = 0.;
        }
        ik *= Complex(0., 1.);
    }

    return std::nullopt;
} // secSquaredSeries

// J_n = integral_{u0}^{u1} exp(i n u) sec^2(u) du (s = tan u, s0 < s1), n >= 1, by a recurrence: with
// E_m and K_m the integrals of exp(i m u) and exp(i m u) sec(u), the identity
// exp(i m u) = 2 cos(u) exp(i (m-1) u) - exp(i (m-2) u) gives K_m = 2 E_{m-1} - K_{m-2} and
// J_m = 2 K_{m-1} - J_{m-2}, from J_0, J_1, K_0 and K_1: n/2 + 1 steps. Its phases (m + 1) ubar are large
// angles and its steps accumulate their rounding, so a pixel's error grows about like n^2 r epsilon at
// the radius r (measured on whole frames: 2.9e-12 at n = 144, 6.4e-7 at 4000, 8.5e-6 at 20000 and
// 1.2e-4 at 100000, at r from 15 to 240). It is used only where the series is not: n below 56, or
// edges that nearly point at the centre.
inline Complex
secSquaredRecurrence(double s0,
                     double s1,
                     int n)
{
    const double du = std::atan2(s1 - s0, 1. + s0 * s1);
    const double ubar = std::atan(s0) + 0.5 * du;
    const double h0 = std::hypot(1., s0);
    const double h1 = std::hypot(1., s1);
    const double q = (s1 - s0) * (s1 + s0) / (1. + s0 * s0); // h1^2 / h0^2 - 1
    const Complex K0 = asinhDiff(s0, s1);
    const Complex K1( du, std::abs(q) < 0.5 ? 0.5 * std::log1p(q) : std::log(h1 / h0) );
    const Complex J0 = s1 - s0;
    const Complex J1 = K0 + Complex(0., (s1 - s0) * (s1 + s0) / (h0 + h1) );
    if (n == 1) {
        return J1;
    }
    // J_n needs the K of the parity of n - 1
    const bool nOdd = (n % 2) == 1;
    Complex K = nOdd ? K0 : K1;
    int m = nOdd ? 0 : 1;
    Complex J = nOdd ? J1 : J0;
    int j = nOdd ? 1 : 0;
    while (j < n) {
        while (m < j + 1) {
            K = 2. * sinHalfOver(m + 1, du) * std::polar(1., (m + 1) * ubar) - K;
            m += 2;
        }
        J = 2. * K - J;
        j += 2;
    }

    return J;
} // secSquaredRecurrence

// The closed form of the integral of exp(i n theta') dA over the signed triangle (O, q0, q1), n >= 1,
// theta' = theta - thetaRef, ref = (cos thetaRef, sin thetaRef). With the edge's line at the distance d
// from O, its normal at the angle alpha, u = theta - alpha and s = tan(u) (the position along the line
// over d), the integral is d^2/2 exp(i n (alpha - thetaRef)) J_n, with J_n the integral of
// exp(i n u) sec^2(u) du. When n is large against |s0| and |s1|, J_n is its asymptotic series
// (secSquaredSeries), a few terms, whose phases at the ends are n theta', each end's angle from ref
// within about an ulp (angleFrom: no large angle, and the same angles as edgeSums'); otherwise the
// recurrence (secSquaredRecurrence).
inline Complex
triangleExp(const Point& q0in,
            const Point& q1in,
            int n,
            double thetaRef,
            const Point& ref)
{
    const double c = crossEdge(q0in, q1in);
    if (c == 0.) {
        return 0.;
    }
    const double L = std::hypot(q1in[0] - q0in[0], q1in[1] - q0in[1]);
    Point q0 = q0in;
    Point q1 = q1in;
    Point t = { (q1in[0] - q0in[0]) / L, (q1in[1] - q0in[1]) / L };
    double d = c / L;
    double sign = 1.;
    if (d < 0.) { // work with a positive distance: reverse the edge
        q0 = q1in;
        q1 = q0in;
        t = { -t[0], -t[1] };
        d = -d;
        sign = -1.;
    }
    const double s0 = dot(q0, t) / d;
    const double s1 = s0 + L / d;
    const std::optional<Complex> series = secSquaredSeries( s0, s1, n, n * angleFrom(ref, q0), n * angleFrom(ref, q1) );
    if (series) {
        return sign * 0.5 * d * d * *series;
    }
    const double alpha = std::atan2(-t[0], t[1]); // the normal (t_y, -t_x)

    const Complex Jn = secSquaredRecurrence(s0, s1, n);

    return std::polar(1., -n * thetaRef) * (sign * 0.5 * d * d * std::polar(1., n * alpha) * Jn);
} // triangleExp

// One edge, with the weight 1 / D(t)^2, D(t) = D0 + t (D1 - D0): its area 1/2 cross / (D0 D1)
// (exact), and its wave 1/2 cross integral_0^1 (exp(i n theta'(t)) - 1) / D^2 dt by Gauss-Legendre,
// theta' relative to the unit direction `ref`. The pieces: the edge is split at its closest point to
// the centre and at s = +-2^k (s the position along the line over its distance: each piece is then no
// longer than its distance to the integrand's singularities at s = +-i), then into pieces that
// subtend at most min(1/n, pi/8) radians, a phase change of at most 1, with 8 points each.
inline Sums
edgeSums(const Point& q0,
         const Point& q1,
         int n,
         double D0,
         double D1,
         const Point& ref)
{
    Sums sums;
    const double c = crossEdge(q0, q1);
    if (c == 0.) {
        return sums;
    }
    sums.area = 0.5 * c / (D0 * D1);
    if (n == 0) {
        return sums;
    }
    const Point dq = { q1[0] - q0[0], q1[1] - q0[1] };
    const double L = std::hypot(dq[0], dq[1]);
    const double d = std::abs(c) / L;
    const double tStar = -dot(q0, dq) / (L * L); // the t of the closest point
    const double s0 = -tStar * L / d;
    const double s1 = (1. - tStar) * L / d;
    // the breakpoints, in t (the end points stay exactly 0 and 1)
    std::array<double, 132> ts;
    int nt = 0;
    ts[nt++] = 0.;
    if ( (s0 < 0.) && (0. < s1) ) {
        ts[nt++] = tStar;
    }
    const double sMax = (std::max)( std::abs(s0), std::abs(s1) );
    for (double v = 1.; v <= sMax && nt < 128; v *= 2.) {
        if ( (s0 < v) && (v < s1) ) {
            ts[nt++] = tStar + v * d / L;
        }
        if ( (s0 < -v) && (-v < s1) ) {
            ts[nt++] = tStar - v * d / L;
        }
    }
    ts[nt++] = 1.;
    for (int i = 0; i < nt; ++i) {
        ts[i] = (std::min)( 1., (std::max)(0., ts[i]) );
    }
    std::sort(ts.begin(), ts.begin() + nt);
    const double maxAngle = (std::min)(1. / n, kPi / 8);
    const double orientation = c > 0. ? 1. : -1.;
    Complex total = 0.;
    // a node's angle from ref is q0's plus the angle from q0 to the node, atan2(t c, q0.q0 + t q0.dq),
    // with no rounded node position (whose angle would be off by epsilon, N epsilon in phase)
    const double theta0 = angleFrom(ref, q0);
    const double qq = dot(q0, q0);
    const double qd = dot(q0, dq);
    for (int i = 0; i + 1 < nt; ++i) {
        const double ta = ts[i];
        const double tb = ts[i + 1];
        if (tb <= ta) {
            continue;
        }
        const Point pa = { q0[0] + ta * dq[0], q0[1] + ta * dq[1] };
        const Point pb = { q0[0] + tb * dq[0], q0[1] + tb * dq[1] };
        const double span = std::abs( signedAngle(pa, pb) );
        const int m = (std::max)( 1, static_cast<int>( std::ceil(span / maxAngle) ) );
        const double thetaA = std::atan2(pa[1], pa[0]);
        double u0 = ta;
        for (int j = 1; j <= m; ++j) {
            // split uniformly in angle: the t where the ray at that angle meets the edge
            double u1 = tb;
            if (j < m) {
                const double theta = thetaA + orientation * span * j / m;
                const Point e = { std::cos(theta), std::sin(theta) };
                u1 = (std::min)( tb, (std::max)( ta, cross(q0, e) / cross(e, dq) ) );
            }
            const double halfWidth = 0.5 * (u1 - u0);
            const double mid = 0.5 * (u0 + u1);
            Complex acc = 0.;
            for (int k = 0; k < kGL8.n; ++k) {
                const double tt = mid + halfWidth * kGL8.x[k];
                const double D = D0 + tt * (D1 - D0);
                const double thetaRel = theta0 + std::atan2(tt * c, qq + tt * qd);
                acc += kGL8.w[k] * expIMinusOne(n * thetaRel) / (D * D);
            }
            total += acc * halfWidth;
            u0 = u1;
        }
    }
    sums.wave = 0.5 * c * total;

    return sums;
} // edgeSums

// One arc of the circle of radius r, from the angle t0 relative to thetaRef over dtheta (signed):
// r^2/2 integral of (1, exp(i n theta') - 1) / D^2 dtheta, theta' = theta - thetaRef; closed forms in
// the affine case. t0 is the arc's start vertex's angleFrom(ref, .), the same angle as the edge that
// ends there: the large end terms of the two, about r^2 / n each, then cancel (an angle taken as
// atan2 minus thetaRef would be off by about an ulp of pi, epsilon r^2 in the mean).
inline Sums
arcSums(double r,
        double t0,
        double dtheta,
        int n,
        const Denominator& den,
        double thetaRef)
{
    Sums sums;
    if ( den.affine() ) {
        sums.area = 0.5 * r * r * dtheta;
        if (n != 0) {
            sums.wave = 0.5 * r * r * ( sinHalfOver(n, dtheta) * std::polar(1., n * (t0 + 0.5 * dtheta) ) - dtheta );
        }

        return sums;
    }
    const double maxAngle = (std::min)(1. / (std::max)(n, 1), kPi / 8);
    const int m = (std::max)( 1, static_cast<int>( std::ceil(std::abs(dtheta) / maxAngle) ) );
    const double h = dtheta / m;
    for (int j = 0; j < m; ++j) {
        const double mid = t0 + (j + 0.5) * h;
        for (int k = 0; k < kGL8.n; ++k) {
            const double thetaRel = mid + 0.5 * h * kGL8.x[k];
            const double theta = thetaRef + thetaRel; // for the position only
            const double D = den.at( { r * std::cos(theta), r * std::sin(theta) } );
            sums.area += kGL8.w[k] / (D * D);
            if (n != 0) {
                sums.wave += kGL8.w[k] * expIMinusOne(n * thetaRel) / (D * D);
            }
        }
    }
    const double f = 0.5 * r * r * 0.5 * h;
    sums.area *= f;
    sums.wave *= f;

    return sums;
} // arcSums

// Splits the segment q0 -> q1 by the circle of radius r about the origin: calls inside(a, b) for its
// parts inside the disc and outside(a, b) for those outside, in order along the segment.
template <class Inside, class Outside>
void
clipSegment(const Point& q0,
            const Point& q1,
            double r,
            Inside inside,
            Outside outside)
{
    if ( std::isinf(r) ) {
        inside(q0, q1);

        return;
    }
    if (r <= 0.) {
        outside(q0, q1);

        return;
    }
    const Point dq = { q1[0] - q0[0], q1[1] - q0[1] };
    const double a = dot(dq, dq);
    if (a == 0.) {
        return;
    }
    const double b = dot(q0, dq);
    const double cc = dot(q0, q0) - r * r;
    const double disc = b * b - a * cc;
    if (disc <= 0.) {
        outside(q0, q1);

        return;
    }
    // the stable roots of a t^2 + 2 b t + cc = 0
    const double sq = std::sqrt(disc);
    double ta;
    double tb;
    if (b >= 0.) {
        const double k = -(b + sq);
        ta = k / a;
        tb = k != 0. ? cc / k : 0.;
    } else {
        const double k = -b + sq;
        ta = cc / k;
        tb = k / a;
    }
    if (ta > tb) {
        std::swap(ta, tb);
    }
    if ( (tb <= 0.) || (ta >= 1.) ) {
        outside(q0, q1);

        return;
    }
    const Point pa = ta > 0. ? Point{ q0[0] + ta * dq[0], q0[1] + ta * dq[1] } : q0;
    const Point pb = tb < 1. ? Point{ q0[0] + tb * dq[0], q0[1] + tb * dq[1] } : q1;
    if (ta > 0.) {
        outside(q0, pa);
    }
    inside(pa, pb);
    if (tb < 1.) {
        outside(pb, q1);
    }
} // clipSegment

// The sums over the polygon (relative to the star's centre) clipped to the disc of radius r, with the
// weight 1 / D^2, relative to thetaRef: the weighted integral of exp(i n theta) over the region is
// exp(i n thetaRef) (area + wave). `clipped` tells whether the circle cut the polygon.
struct RegionSums
{
    Sums sums;
    bool clipped = false;
};

inline RegionSums
regionSums(const Point* poly,
           int np,
           double r,
           int n,
           double thetaRef,
           const Denominator& den)
{
    RegionSums region;
    if (r <= 0.) {
        return region;
    }
    const Point ref = { std::cos(thetaRef), std::sin(thetaRef) };
    const auto add = [&region](const Sums& s) {
        region.sums.area += s.area;
        region.sums.wave += s.wave;
    };
    for (int k = 0; k < np; ++k) {
        clipSegment(poly[k], poly[(k + 1) % np], r,
                    [&](const Point& a, const Point& b) {
                        const double c = crossEdge(a, b);
                        if ( den.affine() && (n * std::abs( std::atan2( c, dot(a, b) ) ) > kClosedFormSpan) ) {
                            // a wide phase span, near the centre: the closed form
                            Sums s;
                            s.area = 0.5 * c;
                            s.wave = triangleExp(a, b, n, thetaRef, ref) - s.area;
                            add(s);
                        } else {
                            add( edgeSums( a, b, n, den.at(a), den.at(b), ref ) );
                        }
                    },
                    [&](const Point& a, const Point& b) {
                        region.clipped = true;
                        add( arcSums( r, angleFrom(ref, a), signedAngle(a, b), n, den, thetaRef ) );
                    });
    }

    return region;
}

// The binary star: the integral of sign(cos(N theta + phase)) = sign(sin(N theta + phase + pi/2)) over the polygon (relative to the
// star's centre) clipped to the disc of radius r, exactly: each piece of an edge (or arc) is cut at
// the sector edges, and each sub-piece is a signed triangle (or sector).
inline double
binarySectors(const Params& p,
              const Point* poly,
              int np,
              double r)
{
    if (r <= 0.) {
        return 0.;
    }
    const int N = p.cycles;
    const double phase = p.phase + 0.5 * kPi; // cos(x) = sin(x + pi/2)
    double total = 0.;
    const auto piece = [&](const Point& a, const Point& b, bool inside) {
        const double thetaA = std::atan2(a[1], a[0]);
        const double dtheta = signedAngle(a, b);
        if (dtheta == 0.) {
            return;
        }
        const double lo = (std::min)(thetaA, thetaA + dtheta);
        const double hi = (std::max)(thetaA, thetaA + dtheta);
        // the sector edges N theta + phase = k pi inside (lo, hi)
        const long long k0 = static_cast<long long>( std::floor( (N * lo + phase) / kPi ) ) + 1;
        const long long k1 = static_cast<long long>( std::ceil( (N * hi + phase) / kPi ) ) - 1;
        const long long cuts = (std::max)(0LL, k1 - k0 + 1);
        const Point dq = { b[0] - a[0], b[1] - a[1] };
        Point prev = a;
        double t0 = thetaA;
        for (long long j = 0; j <= cuts; ++j) {
            double t1 = thetaA + dtheta;
            Point next = b;
            if (j < cuts) {
                const long long k = dtheta > 0. ? k0 + j : k1 - j;
                t1 = (k * kPi - phase) / N;
                const Point e = { std::cos(t1), std::sin(t1) };
                const double t = cross(a, e) / cross(e, dq);
                next = { a[0] + t * dq[0], a[1] + t * dq[1] };
            }
            const double sgn = std::sin(N * 0.5 * (t0 + t1) + phase) > 0. ? 1. : -1.;
            total += sgn * ( inside ? 0.5 * crossEdge(prev, next) : 0.5 * r * r * (t1 - t0) );
            prev = next;
            t0 = t1;
        }
    };
    for (int k = 0; k < np; ++k) {
        clipSegment(poly[k], poly[(k + 1) % np], r,
                    [&](const Point& a, const Point& b) { piece(a, b, true); },
                    [&](const Point& a, const Point& b) { piece(a, b, false); });
    }

    return total;
}

// the signed area, with the vertices relative to their mean (no cancellation far from the origin)
inline double
centredArea(const Point* poly,
            int np)
{
    double gx = 0.;
    double gy = 0.;
    for (int k = 0; k < np; ++k) {
        gx += poly[k][0];
        gy += poly[k][1];
    }
    gx /= np;
    gy /= np;
    double a = 0.;
    for (int k = 0; k < np; ++k) {
        const Point& p = poly[k];
        const Point& q = poly[(k + 1) % np];
        a += (p[0] - gx) * (q[1] - gy) - (p[1] - gy) * (q[0] - gx);
    }

    return 0.5 * a;
}

// The mean over a polygon given relative to the star's centre, with the weight 1 / D^2 of `den`
// times kappa, whose integral over the whole polygon is weightedArea (signed): the polygon's
// signed area in the affine case (kappa = 1), the image box's area under a homography.
inline double
meanOverCentredPolygon(const Params& p,
                       const Point* poly,
                       int np,
                       const Denominator& den,
                       double kappa,
                       double weightedArea)
{
    double gx = 0.;
    double gy = 0.;
    for (int k = 0; k < np; ++k) {
        gx += poly[k][0];
        gy += poly[k][1];
    }
    const double thetaRef = (gx != 0. || gy != 0.) ? std::atan2(gy, gx) : 0.;
    const int n = p.binary ? 0 : p.cycles;
    const RegionSums outerDisc = regionSums(poly, np, p.rMax, n, thetaRef, den);
    const RegionSums innerDisc = regionSums(poly, np, p.rMin, n, thetaRef, den);
    const double sgn = weightedArea > 0. ? 1. : -1.;
    const double area = std::abs(weightedArea);
    // the weighted areas inside rMax and inside rMin; the whole footprint's is exact
    const double aMax = sgn * (outerDisc.clipped ? kappa * outerDisc.sums.area : weightedArea);
    const double aMin = sgn * kappa * innerDisc.sums.area;
    double wave;
    if (p.binary) {
        wave = sgn * ( binarySectors(p, poly, np, p.rMax) - binarySectors(p, poly, np, p.rMin) );
    } else {
        const Complex g = std::polar(1., p.cycles * thetaRef) *
                          ( sgn * (aMax - aMin) + kappa * (outerDisc.sums.wave - innerDisc.sums.wave) );
        wave = sgn * ( std::polar(1., p.phase) * g ).real();
    }

    return ( p.outer * (area - aMax) + p.inner * aMin + p.mean * (aMax - aMin) + p.amplitude * wave ) / area;
}
} // namespace detail

// The chart at the point (x, y).
inline double
value(const Params& p,
      double x,
      double y)
{
    const double dx = x - p.cx;
    const double dy = y - p.cy;
    const double r = std::hypot(dx, dy);
    if (r < p.rMin) {
        return p.inner;
    }
    if (r > p.rMax) {
        return p.outer;
    }
    if (r == 0.) {
        return p.mean;
    }
    double s = std::cos(p.cycles * std::atan2(dy, dx) + p.phase);
    if (p.binary) {
        s = s > 0. ? 1. : (s < 0. ? -1. : 0.);
    }

    return p.mean + p.amplitude * s;
}

// The local frequency at (x, y), cycles / (2 pi r) cycles per unit, along e_theta = (-sin theta,
// cos theta); infinite at the centre. Through an affine map A from chart to image, the image-space
// frequency vector is A^-T (fx, fy). The radius where the frequency is f is cycles / (2 pi f).
inline Frequency
localFrequency(const Params& p,
               double x,
               double y)
{
    const double dx = x - p.cx;
    const double dy = y - p.cy;
    const double r2 = dx * dx + dy * dy;
    if (r2 == 0.) {
        constexpr double inf = std::numeric_limits<double>::infinity();

        return { inf, inf, inf };
    }
    const double k = p.cycles / (detail::kTwoPi * r2);

    return { p.cycles / ( detail::kTwoPi * std::sqrt(r2) ), -dy * k, dx * k };
}

// The exact mean over the simple polygon pts[0 .. n - 1] (chart coordinates, either orientation,
// n >= 3); the value at its first vertex if its area is 0.
inline double
meanOverPolygon(const Params& p,
                const double (*pts)[2],
                int n)
{
    std::vector<detail::Point> poly( static_cast<std::size_t>(n) );
    for (int k = 0; k < n; ++k) {
        poly[k] = { pts[k][0] - p.cx, pts[k][1] - p.cy };
    }
    const double area = detail::centredArea(poly.data(), n);
    if (area == 0.) {
        return value(p, pts[0][0], pts[0][1]);
    }

    return detail::meanOverCentredPolygon(p, poly.data(), n, detail::Denominator(), 1., area);
}

// The exact mean over the parallelogram (x, y) +- e1/2 +- e2/2 (chart coordinates). A footprint of
// the sinusoidal star inside the annulus, whose phase span (the cycles times the angle subtended by
// its circumscribed disc, counted with at least kTensorMinCycles cycles) is at most kTensorSpan, takes
// an 8 x 8 tensor Gauss-Legendre rule (within 4e-14 of a 64 x 64 rule over the worst footprints
// measured at the threshold: thin tangential ones, N = 7, the bound for N = 1 to 6 too); the others
// the polygon path.
inline double
meanOverParallelogram(const Params& p,
                      double x,
                      double y,
                      const double e1[2],
                      const double e2[2])
{
    const double rad = 0.5 * std::hypot( std::abs(e1[0]) + std::abs(e2[0]), std::abs(e1[1]) + std::abs(e2[1]) );
    const double dist = std::hypot(x - p.cx, y - p.cy);
    if ( !p.binary && (dist > rad) && (dist - rad > p.rMin) && (dist + rad < p.rMax) &&
         ((std::max)(p.cycles, detail::kTensorMinCycles) * 2. * std::asin(rad / dist) <= detail::kTensorSpan) ) {
        const detail::GaussLegendre& g = detail::kGL8;
        double acc = 0.;
        for (int i = 0; i < g.n; ++i) {
            for (int j = 0; j < g.n; ++j) {
                const double px = x + 0.5 * g.x[i] * e1[0] + 0.5 * g.x[j] * e2[0];
                const double py = y + 0.5 * g.x[i] * e1[1] + 0.5 * g.x[j] * e2[1];
                acc += g.w[i] * g.w[j] * std::cos(p.cycles * std::atan2(py - p.cy, px - p.cx) + p.phase);
            }
        }

        return p.mean + p.amplitude * acc * 0.25;
    }
    const double ux = x - p.cx;
    const double uy = y - p.cy;
    const double h1x = 0.5 * e1[0];
    const double h1y = 0.5 * e1[1];
    const double h2x = 0.5 * e2[0];
    const double h2y = 0.5 * e2[1];
    const detail::Point poly[4] = { { ux - h1x - h2x, uy - h1y - h2y }, { ux + h1x - h2x, uy + h1y - h2y },
                                    { ux + h1x + h2x, uy + h1y + h2y }, { ux - h1x + h2x, uy - h1y + h2y } };
    const double area = detail::centredArea(poly, 4);
    if (area == 0.) {
        return value(p, x, y);
    }

    return detail::meanOverCentredPolygon(p, poly, 4, detail::Denominator(), 1., area);
}

// The exact mean over the image-space box [x0, x1] x [y0, y1] of the chart seen through the
// homography H (chart to image, row-major). This is the box filter of a perspective view's pixel:
// not the uniform mean over the box's chart-space preimage, which meanOverPolygon gives. The
// precondition: the denominator h31 x + h32 y + h33 is positive at the star's centre and at the
// box's preimage corners (so over the footprint); NaN otherwise. NaN for the binary star under
// perspective (supported for an affine H only). A box of zero area gives the value at the preimage of
// its centre.
inline double
meanOverBoxHomography(const Params& p,
                      const double H[3][3],
                      double x0,
                      double y0,
                      double x1,
                      double y1)
{
    constexpr double nan = std::numeric_limits<double>::quiet_NaN();
    // H T(c): chart coordinates relative to the star's centre
    const double a = H[0][0];
    const double b = H[0][1];
    const double c = H[0][0] * p.cx + H[0][1] * p.cy + H[0][2];
    const double d = H[1][0];
    const double e = H[1][1];
    const double f = H[1][0] * p.cx + H[1][1] * p.cy + H[1][2];
    const double g = H[2][0];
    const double h = H[2][1];
    const double i = H[2][0] * p.cx + H[2][1] * p.cy + H[2][2]; // the denominator at the centre
    const bool affine = (g == 0.) && (h == 0.);
    if ( ( p.binary && !affine ) || !(i > 0.) ) {
        return nan;
    }
    // the adjugate: adj (X, Y, 1) = det (y, 1) / D(y) for the preimage y of (X, Y)
    const double adj[3][3] = { { e * i - f * h, -(b * i - c * h), b * f - c * e },
                               { -(d * i - f * g), a * i - c * g, -(a * f - c * d) },
                               { d * h - e * g, -(a * h - b * g), a * e - b * d } };
    const double det = a * adj[0][0] + b * adj[1][0] + c * adj[2][0];
    // the preimage of (X, Y) in q; false, before any division, unless D(y) = det / w is positive
    const auto preimage = [&adj, det](double X, double Y, detail::Point* q) {
        const double w = adj[2][0] * X + adj[2][1] * Y + adj[2][2];
        if ( !(w * det > 0.) ) {
            return false;
        }
        *q = detail::Point{ (adj[0][0] * X + adj[0][1] * Y + adj[0][2]) / w,
                            (adj[1][0] * X + adj[1][1] * Y + adj[1][2]) / w };

        return true;
    };
    const double X[4] = { x0, x1, x1, x0 };
    const double Y[4] = { y0, y0, y1, y1 };
    detail::Point poly[4];
    for (int k = 0; k < 4; ++k) {
        if ( !preimage(X[k], Y[k], &poly[k]) ) {
            return nan;
        }
    }
    const double area = (x1 - x0) * (y1 - y0);
    if (area == 0.) {
        detail::Point centre{};
        preimage(0.5 * (x0 + x1), 0.5 * (y0 + y1), &centre); // D is linear: positive at the corners, so here

        return value(p, p.cx + centre[0], p.cy + centre[1]);
    }
    if (affine) { // the uniform mean over the parallelogram
        return detail::meanOverCentredPolygon( p, poly, 4, detail::Denominator(), 1., detail::centredArea(poly, 4) );
    }
    // the weight det / (h33 D^2), with D normalised by h33 = i: det / (i^3 D'^2)
    detail::Denominator den;
    den.a = g / i;
    den.b = h / i;

    return detail::meanOverCentredPolygon( p, poly, 4, den, det / (i * i * i), area );
}

// The row y of an affine view: the pixels centred at (x + 0.5, y + 0.5), x0 <= x < x1, of an output
// whose pixel-to-chart map is A (chart = A (x, y, 1)), each the mean over its footprint scaled by
// `aperture` about its centre (1: the full pixel; the fill factor is aperture^2), written to
// out[0 .. x1 - x0 - 1].
inline void
meanOverRow(const Params& p,
            const double A[2][3],
            int y,
            int x0,
            int x1,
            double aperture,
            double* out)
{
    const double e1[2] = { A[0][0] * aperture, A[1][0] * aperture };
    const double e2[2] = { A[0][1] * aperture, A[1][1] * aperture };
    const double yc = y + 0.5;
    for (int x = x0; x < x1; ++x) {
        const double xc = x + 0.5;
        out[x - x0] = meanOverParallelogram(p, A[0][0] * xc + A[0][1] * yc + A[0][2],
                                            A[1][0] * xc + A[1][1] * yc + A[1][2], e1, e2);
    }
}
} // namespace SectorStar
} // namespace OFX

#endif // openfx_supportext_ofxsSectorStar_h
