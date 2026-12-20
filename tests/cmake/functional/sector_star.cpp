// functional_sector_star: the exact box-filtered sector star of ofxsSectorStar.h.
//
// What it checks:
// - the means over footprints against a brute-force quadrature that shares no code with the header's
//   edge formulas: in polar coordinates about the (image of the) centre, the ray-casting intervals of
//   each ray inside the footprint, the radial integral over them in closed form (the chart is piecewise
//   constant along a ray), and adaptive Gauss-Kronrod 7-15 over the angle, with breakpoints at the
//   vertices, the circles' crossings and the binary star's sector edges. The footprints: squares from
//   r = 1e-3 to 1500 (full and half-area apertures, fast path and polygon path), affine
//   parallelograms, parallelograms that contain the centre or touch it (a vertex, an edge's midpoint),
//   that straddle r_min or r_max, a pixel that contains the whole centre disc, the binary star (centre,
//   r_min, r_max, affine) and image-space boxes of perspective views (the centre's pixel, the image of
//   a circle, anywhere), for N = 7 to 144, and squares for N = 4000 to 100000 out to r = N/2 or across a
//   circle of radius 875, whose edges take the closed form's asymptotic series or Gauss-Legendre at a
//   large phase, 6 random footprints per family (or the argument's count), within 2e-11, or 8e-12 with
//   many cycles (the largest difference per family is printed; see kTolerance); then, deterministic,
//   squares around the centre or with an edge 1e-6 from it for N = 4000 to 100000, within 5e-14, the
//   worst footprints of the tensor fast path (N = 1, 7 and 144, a square, the same at 45 degrees and a
//   thin tangential parallelogram, just inside and just outside kTensorSpan), and unit boxes within
//   1.5 pixels of a perspective view's vanishing line, within 5e-10 there (see kHorizonTolerance);
// - exact properties: a footprint inside the centre disc is `inner`, one outside r_max is `outer`, a
//   binary footprint in the middle of a sector is mean +- amplitude, a square that contains the whole
//   star averages the levels by area (the cosine integrates to 0), the mean over a square is the mean of
//   its four quarters, a rotation of the footprint by psi about the centre is a phase of N psi, an affine
//   homography gives meanOverParallelogram, and the perspective box is the mean of its four
//   sub-boxes (the weight of the homography path; the uniform mean over the preimage differs);
// - meanOverRow gives meanOverParallelogram's values bit for bit; meanOverBoxHomography is NaN for the
//   binary star under perspective and when its denominator is not positive at the centre or a corner
//   (behind or across the vanishing line), and a zero-area box is the value at the preimage of its
//   centre; value() and localFrequency() give their definitions.
// Why: the star is the ground truth of filter benchmarks and the pixels of a generator, so its values
// must be exact up to rounding.
//
// With --dump <directory>, it writes the cases of the C++/Python agreement test
// (tools/test_sectorstar.py, ctest's functional_sector_star_twin) and its results on them, to
// <directory>/cases.txt, and checks nothing else.
//
// Usage: functional_sector_star [random footprints per family] | --dump <directory>. Prints one line per
// failed check, and exits with 0 if all passed. Needs no OFX header.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <optional>
#include <queue>
#include <string>
#include <vector>

#include "SxCheck.h"

#include "ofxsSectorStar.h"

namespace {
namespace SS = OFX::SectorStar;
using Pt = std::array<double, 2>;

constexpr double kPi = OFXS_PI;
constexpr double kInf = std::numeric_limits<double>::infinity();
// the agreement with the brute force (the largest measured difference is 3.0e-12, over 100
// cases per family)
constexpr double kTolerance = 2e-11;
// near the vanishing line of a perspective view, where the chart-space preimage's radius reaches 1e6
// to 1e9 and the rounding grows like that radius times the machine epsilon (measured: up to 8e-11
// against an image-space tensor rule, up to 1.5e-10 against the brute force, whose own rounding grows
// there too)
constexpr double kHorizonTolerance = 5e-10;
// the agreement of the C++ and Python twins elsewhere (measured: 1.3e-12 with Apple clang on arm64 and
// GCC 13 on x86-64)
constexpr double kTwinTolerance = 5e-12;
// the agreement with the brute force of the squares with many cycles, out to r = N/2 or across a circle:
// just above the largest measured difference (6.6e-12 with GCC 13 on x86-64, 4.2e-12 for x86-64-v3,
// 5.7e-12 with Apple clang on arm64, 5.8e-12 with -ffp-contract=fast, over 100 cases; against a
// long-double quadrature, the header is within 5.2e-12 and the brute force within 2.2e-12), so that a
// regression of the series or of the node or arc angles shows (it was 5e-11 on the circle)
constexpr double kManyCyclesTolerance = 8e-12;
// the squares at the centre with many cycles: just above the largest measured difference (1.6e-14 with
// GCC 13, 6.5e-15 with Apple clang)
constexpr double kCentreManyTolerance = 5e-14;

using SxCheck::check;

void
checkClose(double got,
           double expected,
           double tolerance,
           const std::string& what)
{
    if ( !SxCheck::count(std::abs(got - expected) <= tolerance) ) {
        std::printf("FAIL: %s: got %.17g, expected %.17g (difference %.2e)\n", what.c_str(), got, expected, got - expected);
    }
}

// splitmix64: the same pseudo-random cases on every platform (std::uniform_real_distribution is not)
struct Random
{
    std::uint64_t state;

    double uniform(double lo,
                   double hi)
    {
        std::uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30) ) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27) ) * 0x94d049bb133111ebULL;
        z ^= z >> 31;

        return lo + (hi - lo) * static_cast<double>(z >> 11) * 0x1.0p-53;
    }
};

// a 2x2 matrix with singular values in [0.2, 5], as columns (e1, e2)
void
randomAffine(Random& rng,
             double e1[2],
             double e2[2])
{
    const double a1 = rng.uniform(0., kPi);
    const double a2 = rng.uniform(0., kPi);
    const double s1 = std::exp( rng.uniform( std::log(0.2), std::log(5.) ) );
    const double s2 = std::exp( rng.uniform( std::log(0.2), std::log(5.) ) ) * (rng.uniform(0., 1.) < 0.5 ? -1. : 1.);
    // R(a1) diag(s1, s2) R(a2)
    const double c1 = std::cos(a1), n1 = std::sin(a1), c2 = std::cos(a2), n2 = std::sin(a2);
    const double m00 = c1 * s1 * c2 - n1 * s2 * n2, m01 = -c1 * s1 * n2 - n1 * s2 * c2;
    const double m10 = n1 * s1 * c2 + c1 * s2 * n2, m11 = -n1 * s1 * n2 + c1 * s2 * c2;
    e1[0] = m00; e1[1] = m10;
    e2[0] = m01; e2[1] = m11;
}

std::vector<Pt>
parallelogram(double x,
              double y,
              const double e1[2],
              const double e2[2])
{
    const double h1x = 0.5 * e1[0], h1y = 0.5 * e1[1], h2x = 0.5 * e2[0], h2y = 0.5 * e2[1];

    return { { x - h1x - h2x, y - h1y - h2y }, { x + h1x - h2x, y + h1y - h2y },
             { x + h1x + h2x, y + h1y + h2y }, { x - h1x + h2x, y - h1y + h2y } };
}

// ---------------------------------------------------------------------------------------------
// The brute-force reference
// ---------------------------------------------------------------------------------------------

struct Mat3
{
    double m[3][3];

    Pt apply(double x,
             double y) const
    {
        const double w = m[2][0] * x + m[2][1] * y + m[2][2];

        return { (m[0][0] * x + m[0][1] * y + m[0][2]) / w, (m[1][0] * x + m[1][1] * y + m[1][2]) / w };
    }

    Mat3 inverse() const
    {
        const double a = m[0][0], b = m[0][1], c = m[0][2], d = m[1][0], e = m[1][1], f = m[1][2],
                     g = m[2][0], h = m[2][1], i = m[2][2];

        return { { { e * i - f * h, c * h - b * i, b * f - c * e },
                   { f * g - d * i, a * i - c * g, c * d - a * f },
                   { d * h - e * g, b * g - a * h, a * e - b * d } } };
    }
};

const Mat3 kIdentity = { { { 1., 0., 0. }, { 0., 1., 0. }, { 0., 0., 1. } } };

bool
pointInPolygon(const std::vector<Pt>& poly,
               double x,
               double y)
{
    bool inside = false;
    for (std::size_t k = 0; k < poly.size(); ++k) {
        const Pt& a = poly[k];
        const Pt& b = poly[(k + 1) % poly.size()];
        if ( (a[1] > y) != (b[1] > y) ) {
            const double xi = a[0] + (y - a[1]) * (b[0] - a[0]) / (b[1] - a[1]);
            if (xi > x) {
                inside = !inside;
            }
        }
    }

    return inside;
}

// the intervals of the ray from the origin along e inside the polygon: its crossings with the edges,
// each sub-interval classified by its midpoint
std::vector<std::array<double, 2> >
rayIntervals(const std::vector<Pt>& poly,
             const Pt& e)
{
    std::vector<double> ts = { 0. };
    for (std::size_t k = 0; k < poly.size(); ++k) {
        const Pt& a = poly[k];
        const Pt& b = poly[(k + 1) % poly.size()];
        const Pt d = { b[0] - a[0], b[1] - a[1] };
        const double den = e[0] * d[1] - e[1] * d[0];
        if (den == 0.) {
            continue;
        }
        const double t = (a[0] * d[1] - a[1] * d[0]) / den;
        const double u = (a[0] * e[1] - a[1] * e[0]) / den;
        if ( (u >= -1e-12) && (u <= 1. + 1e-12) && (t > 0.) ) {
            ts.push_back(t);
        }
    }
    std::sort( ts.begin(), ts.end() );
    std::vector<std::array<double, 2> > out;
    for (std::size_t k = 0; k + 1 < ts.size(); ++k) {
        if (ts[k + 1] <= ts[k]) {
            continue;
        }
        const double tm = 0.5 * (ts[k] + ts[k + 1]);
        if ( pointInPolygon(poly, tm * e[0], tm * e[1]) ) {
            if ( !out.empty() && (out.back()[1] == ts[k]) ) {
                out.back()[1] = ts[k + 1];
            } else {
                out.push_back( { ts[k], ts[k + 1] } );
            }
        }
    }

    return out;
}

// Gauss-Kronrod 7-15 on [a, b]: the value and the error estimate
template <class F>
std::array<double, 2>
gk15(const F& f,
     double a,
     double b)
{
    static const double xgk[8] = { 0.991455371120812639206854697526329, 0.949107912342758524526189684047851,
                                   0.864864423359769072789712788640926, 0.741531185599394439863864773280788,
                                   0.586087235467691130294144845693013, 0.405845151377397166906606412076961,
                                   0.207784955007898467600689403773245, 0. };
    static const double wgk[8] = { 0.022935322010529224963732008058970, 0.063092092629978553290700663189204,
                                   0.104790010322250183839876322541518, 0.140653259715525918745189590510238,
                                   0.169004726639267902826583426598550, 0.190350578064785409913256402421014,
                                   0.204432940075298892414161999234649, 0.209482141084727828012999174891714 };
    static const double wg[4] = { 0.129484966168869693270611432679082, 0.279705391489276667901467771423780,
                                  0.381830050505118944950369775488975, 0.417959183673469387755102040816327 };
    const double c = 0.5 * (a + b), h = 0.5 * (b - a);
    const double fc = f(c);
    double resk = fc * wgk[7], resg = fc * wg[3];
    for (int j = 0; j < 7; ++j) {
        const double x = h * xgk[j];
        const double s = f(c - x) + f(c + x);
        resk += wgk[j] * s;
        if (j % 2 == 1) {
            resg += wg[j / 2] * s;
        }
    }

    return { resk * h, std::abs( (resk - resg) * h ) };
}

// global adaptive Gauss-Kronrod: bisects the interval of the largest error estimate until the total
// estimate is below tol
template <class F>
double
adaptive(const F& f,
         double a,
         double b,
         double tol)
{
    struct Interval
    {
        double error, lo, hi, value;

        bool operator<(const Interval& o) const { return error < o.error; }
    };
    std::priority_queue<Interval> heap;
    const std::array<double, 2> r = gk15(f, a, b);
    heap.push( { r[1], a, b, r[0] } );
    double totalError = r[1];
    while (totalError > tol && heap.size() < 4000) {
        const Interval top = heap.top();
        heap.pop();
        const double m = 0.5 * (top.lo + top.hi);
        const std::array<double, 2> r1 = gk15(f, top.lo, m);
        const std::array<double, 2> r2 = gk15(f, m, top.hi);
        totalError += r1[1] + r2[1] - top.error;
        heap.push( { r1[1], top.lo, m, r1[0] } );
        heap.push( { r2[1], m, top.hi, r2[0] } );
    }
    double total = 0.;
    while ( !heap.empty() ) {
        total += heap.top().value;
        heap.pop();
    }

    return total;
}

// The mean of the chart seen through the homography H (chart to image; the identity for a
// chart-space footprint) over the image-space polygon `image`, in polar coordinates about the image
// c' of the star's centre: H maps the rays from the centre to rays from c', along which the chart's
// angle is constant and the chart piecewise constant.
double
bruteMean(const SS::Params& p,
          const Mat3& H,
          const std::vector<Pt>& image)
{
    const Mat3 Hinv = H.inverse();
    const Pt c = H.apply(p.cx, p.cy);
    std::vector<Pt> poly;
    for (const Pt& q : image) {
        poly.push_back( { q[0] - c[0], q[1] - c[1] } );
    }
    // the area, with the vertices relative to the first one (no cancellation far from c')
    double area = 0.;
    for (std::size_t k = 1; k + 1 < poly.size(); ++k) {
        const Pt a = { poly[k][0] - poly[0][0], poly[k][1] - poly[0][1] };
        const Pt b = { poly[k + 1][0] - poly[0][0], poly[k + 1][1] - poly[0][1] };
        area += 0.5 * (a[0] * b[1] - a[1] * b[0]);
    }
    area = std::abs(area);
    // the angular range: all around if the polygon contains or touches c', else unwrapped about the
    // first vertex
    bool around = pointInPolygon(poly, 0., 0.);
    for (std::size_t k = 0; k < poly.size() && !around; ++k) {
        const Pt& a = poly[k];
        const Pt& b = poly[(k + 1) % poly.size()];
        const Pt d = { b[0] - a[0], b[1] - a[1] };
        const double L2 = d[0] * d[0] + d[1] * d[1];
        const double t = std::max( 0., std::min(1., -(a[0] * d[0] + a[1] * d[1]) / L2) );
        around = std::hypot(a[0] + t * d[0], a[1] + t * d[1]) < 1e-9 * std::sqrt(L2);
    }
    // the angles are measured from the direction of the polygon's vertex mean (all around: from the x
    // axis), so that a small polygon far from c' spans a small range about 0, with no rounding of the
    // angles to the absolute precision of pi; polyR is the polygon in that frame
    double gx = 0., gy = 0.;
    for (const Pt& q : poly) {
        gx += q[0];
        gy += q[1];
    }
    const double rot = around ? 0. : std::atan2(gy, gx);
    const double cr = std::cos(rot), sr = std::sin(rot);
    const auto toFrame = [&](const Pt& q) { return Pt{ cr * q[0] + sr * q[1], -sr * q[0] + cr * q[1] }; };
    std::vector<Pt> polyR;
    std::vector<double> breaks;
    for (const Pt& q : poly) {
        polyR.push_back( toFrame(q) );
        breaks.push_back( std::atan2(polyR.back()[1], polyR.back()[0]) );
    }
    const double lo = around ? -kPi : *std::min_element( breaks.begin(), breaks.end() );
    const double hi = around ? kPi : *std::max_element( breaks.begin(), breaks.end() );
    // the circles' crossings: those of the chart-space preimage's edges, mapped to the image
    for (double r : { p.rMin, p.rMax }) {
        if ( !(r > 0.) || std::isinf(r) ) {
            continue;
        }
        for (std::size_t k = 0; k < image.size(); ++k) {
            const Pt a0 = Hinv.apply(image[k][0], image[k][1]);
            const Pt b0 = Hinv.apply(image[(k + 1) % image.size()][0], image[(k + 1) % image.size()][1]);
            const Pt a = { a0[0] - p.cx, a0[1] - p.cy };
            const Pt d = { b0[0] - a0[0], b0[1] - a0[1] };
            const double A = d[0] * d[0] + d[1] * d[1], B = a[0] * d[0] + a[1] * d[1];
            const double C = a[0] * a[0] + a[1] * a[1] - r * r;
            const double disc = B * B - A * C;
            if (disc < 0.) {
                continue;
            }
            for (double t : { (-B - std::sqrt(disc) ) / A, (-B + std::sqrt(disc) ) / A }) {
                if ( (t >= 0.) && (t <= 1.) ) {
                    const Pt q = H.apply(p.cx + a[0] + t * d[0], p.cy + a[1] + t * d[1]);
                    const Pt qr = toFrame( { q[0] - c[0], q[1] - c[1] } );
                    breaks.push_back( std::atan2(qr[1], qr[0]) );
                }
            }
        }
    }
    // the binary star's sector edges, where cos(N theta + phase) = sin(N theta + phase + pi/2) changes
    // sign (chart-space footprints only: theta = phi + rot)
    if (p.binary) {
        const double phase = p.phase + 0.5 * kPi;
        const double k0 = std::floor( (p.cycles * (lo + rot) + phase) / kPi );
        const double k1 = std::ceil( (p.cycles * (hi + rot) + phase) / kPi );
        for (double k = k0; k <= k1; k += 1.) {
            breaks.push_back( (k * kPi - phase) / p.cycles - rot );
        }
    }
    // many cycles: a break every quarter period of the angle (pi/4 of phase), so that each adaptive piece
    // sees a small phase change (its 4000 intervals could not follow a pixel around the centre at
    // N = 100000)
    if (!p.binary && p.cycles >= 1000) {
        const double quarter = 0.25 * kPi / p.cycles;
        for (double k = std::ceil(lo / quarter); k * quarter < hi; k += 1.) {
            breaks.push_back(k * quarter);
        }
    }
    breaks.push_back(lo);
    breaks.push_back(hi);
    std::sort( breaks.begin(), breaks.end() );
    // the image radius of the chart radius rho along the chart direction ec
    const auto imageRadius = [&](double rho, const Pt& ec) {
        if ( std::isinf(rho) ) {
            return kInf;
        }
        const Pt q = H.apply(p.cx + rho * ec[0], p.cy + rho * ec[1]);

        return std::hypot(q[0] - c[0], q[1] - c[1]);
    };
    const auto ray = [&](double phi) {
        const Pt e = { std::cos(phi), std::sin(phi) }; // in the frame
        const Pt y = Hinv.apply(c[0] + cr * e[0] - sr * e[1], c[1] + sr * e[0] + cr * e[1]);
        const double thetaChart = std::atan2(y[1] - p.cy, y[0] - p.cx);
        const Pt ec = { std::cos(thetaChart), std::sin(thetaChart) };
        double s = std::cos(p.cycles * thetaChart + p.phase);
        if (p.binary) {
            s = s > 0. ? 1. : -1.;
        }
        const double rMin = p.rMin > 0. ? imageRadius(p.rMin, ec) : 0.;
        const double rMax = imageRadius(p.rMax, ec);
        const double zones[3][3] = { { 0., rMin, p.inner }, { rMin, rMax, p.mean + p.amplitude * s },
                                     { rMax, kInf, p.outer } };
        double total = 0.;
        for (const std::array<double, 2>& iv : rayIntervals(polyR, e)) {
            for (const auto& z : zones) {
                const double a = std::max(z[0], iv[0]), b = std::min(z[1], iv[1]);
                if (b > a) {
                    total += z[2] * 0.5 * (b - a) * (b + a);
                }
            }
        }

        return total;
    };
    double total = 0.;
    for (std::size_t k = 0; k + 1 < breaks.size(); ++k) {
        const double a = std::max(lo, breaks[k]), b = std::min(hi, breaks[k + 1]);
        if (b > a) {
            total += adaptive(ray, a, b, 1e-15 * area);
        }
    }

    return total / area;
} // bruteMean

// ---------------------------------------------------------------------------------------------
// The cases
// ---------------------------------------------------------------------------------------------

// a footprint and its expected value
struct Case
{
    std::string family;
    SS::Params p;
    enum Kind { kParallelogram, kHomography } kind;
    double x, y, e1[2], e2[2]; // parallelogram
    Mat3 H; // homography
    double x0, y0, x1, y1; // its image box
    double tolerance = kTolerance; // against the brute force
};

SS::Params
randomStar(Random& rng,
           int cycles = 0)
{
    static const int kCycles[5] = { 144, 72, 36, 16, 7 };
    SS::Params p;
    p.cycles = cycles ? cycles : kCycles[std::min( 4, static_cast<int>( rng.uniform(0., 5.) ) )];
    p.phase = rng.uniform(-kPi, kPi);
    p.amplitude = rng.uniform(0.1, 0.5);

    return p;
}

Case
parallelogramCase(const std::string& family,
                  const SS::Params& p,
                  double r,
                  double theta,
                  const double e1[2],
                  const double e2[2])
{
    Case c;
    c.family = family;
    c.p = p;
    c.kind = Case::kParallelogram;
    c.x = p.cx + r * std::cos(theta);
    c.y = p.cy + r * std::sin(theta);
    c.e1[0] = e1[0]; c.e1[1] = e1[1];
    c.e2[0] = e2[0]; c.e2[1] = e2[1];

    return c;
}

std::vector<Case>
makeCases(int perFamily)
{
    Random rng = { 12233 };
    std::vector<Case> cases;
    const double unit1[2] = { 1., 0. }, unit2[2] = { 0., 1. };
    double e1[2], e2[2];
    for (int k = 0; k < perFamily; ++k) {
        // squares, r log-uniform in [1e-3, 1500], full pixels or half their area, off-centre stars
        SS::Params p = randomStar(rng);
        p.cx = rng.uniform(-3., 3.);
        p.cy = rng.uniform(-3., 3.);
        const double h = k % 2 ? 1. : std::sqrt(0.5);
        const double s1[2] = { h, 0. }, s2[2] = { 0., h };
        cases.push_back( parallelogramCase("square", p, std::exp( rng.uniform( std::log(1e-3), std::log(1500.) ) ),
                                           rng.uniform(-kPi, kPi), s1, s2) );
    }
    for (int k = 0; k < perFamily; ++k) {
        randomAffine(rng, e1, e2);
        cases.push_back( parallelogramCase("affine", randomStar(rng), std::exp( rng.uniform( std::log(1e-2), std::log(300.) ) ),
                                           rng.uniform(-kPi, kPi), e1, e2) );
    }
    for (int k = 0; k < perFamily; ++k) {
        // containing the centre: the origin at (u, v) in the parallelogram's coordinates
        randomAffine(rng, e1, e2);
        Case c = parallelogramCase("centre", randomStar(rng), 0., 0., e1, e2);
        const double u = rng.uniform(-0.45, 0.45), v = rng.uniform(-0.45, 0.45);
        c.x = -(u * e1[0] + v * e2[0]);
        c.y = -(u * e1[1] + v * e2[1]);
        cases.push_back(c);
    }
    for (int k = 0; k < perFamily; ++k) {
        // touching the centre: vertex 0 at it, or edge 0's midpoint
        randomAffine(rng, e1, e2);
        Case c = parallelogramCase("touching", randomStar(rng), 0., 0., e1, e2);
        c.x = k % 2 ? 0.5 * (e1[0] + e2[0]) : 0.5 * e2[0];
        c.y = k % 2 ? 0.5 * (e1[1] + e2[1]) : 0.5 * e2[1];
        cases.push_back(c);
    }
    for (int k = 0; k < perFamily; ++k) {
        // straddling r_min = 20, the inner value the mean or 0.2
        SS::Params p = randomStar(rng);
        p.rMin = 20.;
        p.inner = k % 2 ? 0.5 : 0.2;
        if (k % 3 == 0) {
            randomAffine(rng, e1, e2);
        } else {
            e1[0] = 1.; e1[1] = 0.; e2[0] = 0.; e2[1] = 1.;
        }
        cases.push_back( parallelogramCase("r_min", p, 20. + rng.uniform(-0.7, 0.7), rng.uniform(-kPi, kPi), e1, e2) );
    }
    for (int k = 0; k < perFamily; ++k) {
        // a pixel containing the centre and the whole centre disc
        SS::Params p = randomStar(rng);
        p.rMin = rng.uniform(0.05, 0.4);
        p.inner = 0.1;
        cases.push_back( parallelogramCase("r_min disc", p, rng.uniform(0., 0.1), rng.uniform(-kPi, kPi), unit1, unit2) );
    }
    for (int k = 0; k < perFamily; ++k) {
        // straddling r_max = 875 (an ISO-like chart of 1750 pixels), an 18 % grey surround
        SS::Params p = randomStar(rng, 144);
        p.rMax = 875.;
        p.outer = 0.18;
        cases.push_back( parallelogramCase("r_max", p, 875. + rng.uniform(-0.7, 0.7), rng.uniform(-kPi, kPi), unit1, unit2) );
    }
    for (int k = 0; k < perFamily; ++k) {
        // the binary star: near the centre, across r_min = 3 or r_max = 60, or anywhere
        SS::Params p = randomStar(rng);
        p.binary = true;
        p.rMin = k % 2 ? 3. : 0.;
        p.inner = 0.3;
        p.rMax = k % 3 ? 60. : kInf;
        if (k % 2) {
            randomAffine(rng, e1, e2);
        } else {
            e1[0] = 1.; e1[1] = 0.; e2[0] = 0.; e2[1] = 1.;
        }
        const double radii[4] = { rng.uniform(0., 0.5), 3. + rng.uniform(-0.6, 0.6), 60. + rng.uniform(-0.6, 0.6),
                                  rng.uniform(5., 50.) };
        cases.push_back( parallelogramCase("binary", p, radii[k % 4], rng.uniform(-kPi, kPi), e1, e2) );
    }
    for (int k = 0; k < perFamily; ++k) {
        // perspective views (a strong CornerPin): the centre's pixel, a pixel on the image of r_min or
        // r_max, or anywhere within 250 pixels
        SS::Params p = randomStar(rng);
        p.rMin = k % 2 ? 10. : 0.;
        p.inner = 0.25;
        p.rMax = k % 3 == 0 ? 200. : kInf;
        p.outer = 0.18;
        const double a = rng.uniform(-kPi, kPi), s = rng.uniform(0.5, 2.);
        Case c;
        c.family = "homography";
        c.p = p;
        c.kind = Case::kHomography;
        c.H = { { { s * std::cos(a), -s * std::sin(a), rng.uniform(400., 600.) },
                  { s * std::sin(a), s * std::cos(a), rng.uniform(300., 500.) },
                  { rng.uniform(-1e-3, 1e-3), rng.uniform(-1e-3, 1e-3), 1. } } };
        const Pt ci = c.H.apply(p.cx, p.cy);
        Pt q = { ci[0] + rng.uniform(-250., 250.), ci[1] + rng.uniform(-250., 250.) };
        if (k % 4 == 0) {
            q = ci;
        } else if (k % 4 == 1) {
            const double rr = p.rMin > 0. ? p.rMin : ( std::isinf(p.rMax) ? 50. : p.rMax );
            const double th = rng.uniform(-kPi, kPi);
            q = c.H.apply(p.cx + rr * std::cos(th), p.cy + rr * std::sin(th) );
        }
        // a box whose preimage is behind the vanishing line breaks the precondition (NaN): draw another
        const Mat3 inv = c.H.inverse();
        const auto inFront = [&](const Pt& corner) {
            return c.H.m[2][0] * corner[0] + c.H.m[2][1] * corner[1] + c.H.m[2][2] > 0.;
        };
        for (;;) {
            c.x0 = std::floor(q[0]);
            c.y0 = std::floor(q[1]);
            c.x1 = c.x0 + 1.;
            c.y1 = c.y0 + 1.;
            if ( inFront( inv.apply(c.x0, c.y0) ) && inFront( inv.apply(c.x1, c.y0) ) &&
                 inFront( inv.apply(c.x1, c.y1) ) && inFront( inv.apply(c.x0, c.y1) ) ) {
                break;
            }
            q = { ci[0] + rng.uniform(-250., 250.), ci[1] + rng.uniform(-250., 250.) };
        }
        cases.push_back(c);
    }
    // many cycles (N = 4000, 20000 or 100000), squares at r from N/1000 to N/2, whose edges have phase
    // spans from 2 to 1000, where most take the closed form's asymptotic series and the others
    // Gauss-Legendre (#460); their own generator, so that the other families keep their cases
    Random many = { 460 };
    for (int k = 0; k < perFamily; ++k) {
        static const int kMany[3] = { 4000, 20000, 100000 };
        SS::Params p = randomStar(many, kMany[k % 3]);
        const double h = k % 2 ? 1. : std::sqrt(0.5);
        const double s1[2] = { h, 0. }, s2[2] = { 0., h };
        const double r = std::exp( many.uniform( std::log(p.cycles / 1000.), std::log(p.cycles / 2.) ) );
        cases.push_back( parallelogramCase("many cycles", p, r, many.uniform(-kPi, kPi), s1, s2) );
        cases.back().tolerance = kManyCyclesTolerance;
    }
    // many cycles at the centre, deterministic: a unit square around it, and one whose bottom edge passes
    // 1e-6 from it (an edge left to the recurrence, next to series edges)
    for (int cycles : { 4000, 20000, 100000 }) {
        SS::Params p = randomStar(many, cycles);
        Case around = parallelogramCase("centre many", p, 0., 0., unit1, unit2);
        around.x = p.cx + many.uniform(-0.45, 0.45);
        around.y = p.cy + many.uniform(-0.45, 0.45);
        around.tolerance = kCentreManyTolerance;
        cases.push_back(around);
        Case grazing = parallelogramCase("centre many", p, 0., 0., unit1, unit2);
        grazing.x = p.cx + 0.3;
        grazing.y = p.cy + 0.5 + 1e-6;
        grazing.tolerance = kCentreManyTolerance;
        cases.push_back(grazing);
    }
    // many cycles across a circle of radius 875 (r_max, an 18 % grey surround, or r_min), a third of them
    // next to theta = +-pi, where an angle's ulp is largest: the arcs' end terms, about r^2 / N, must cancel
    // those of the edges that end on them
    for (int k = 0; k < perFamily; ++k) {
        static const int kMany[3] = { 4000, 20000, 100000 };
        SS::Params p = randomStar( many, kMany[(k / 2) % 3] );
        if (k % 2) {
            p.rMin = 875.;
            p.inner = 0.25;
        } else {
            p.rMax = 875.;
            p.outer = 0.18;
        }
        const double theta = k % 3 ? many.uniform(-kPi, kPi) : (kPi - many.uniform(0., 0.01) ) * (k % 2 ? -1. : 1.);
        cases.push_back( parallelogramCase("rim many", p, 875. + many.uniform(-0.7, 0.7), theta, unit1, unit2) );
        cases.back().tolerance = kManyCyclesTolerance;
    }
    // the worst footprints of the tensor rule, deterministic: just inside and just outside its largest
    // phase span (kTensorSpan), for N = 1 (the span counted with kTensorMinCycles), 7 (the footprint
    // nearest the centre, where the angle curves most) and 144, a unit square, the same at 45 degrees,
    // and a thin parallelogram (2 x 0.05) along the tangent, the direction in which the phase changes
    for (int cycles : { 1, 7, 144 }) {
        for (int shape = 0; shape < 3; ++shape) {
            for (double side : { 1. - 1e-9, 1. + 1e-9 }) {
                SS::Params p;
                p.cycles = cycles;
                p.phase = 0.3 * shape;
                p.amplitude = 0.5;
                const double theta = 0.4 + shape;
                const double t[2] = { -std::sin(theta), std::cos(theta) }, n[2] = { std::cos(theta), std::sin(theta) };
                const double c45 = std::sqrt(0.5);
                if (shape == 0) {
                    e1[0] = 1.; e1[1] = 0.; e2[0] = 0.; e2[1] = 1.;
                } else if (shape == 1) {
                    e1[0] = c45; e1[1] = c45; e2[0] = -c45; e2[1] = c45;
                } else {
                    e1[0] = 2. * t[0]; e1[1] = 2. * t[1]; e2[0] = 0.05 * n[0]; e2[1] = 0.05 * n[1];
                }
                const double rad = 0.5 * std::hypot( std::abs(e1[0]) + std::abs(e2[0]), std::abs(e1[1]) + std::abs(e2[1]) );
                const double dist =
                    rad / std::sin( side * SS::detail::kTensorSpan / ( 2. * std::max(cycles, SS::detail::kTensorMinCycles) ) );
                cases.push_back( parallelogramCase("tensor", p, dist, theta, e1, e2) );
            }
        }
    }
    // near the vanishing line x = 1000 of a perspective view (unit boxes within 1.5 pixels of it)
    for (double x0 : { 998.5, 998.8, 998.999 }) {
        Case c;
        c.family = "horizon";
        c.p.phase = rng.uniform(-kPi, kPi);
        c.kind = Case::kHomography;
        c.H = { { { 1., 0., 0. }, { 0., 1., 0. }, { 1e-3, 0., 1. } } };
        c.x0 = x0;
        c.y0 = 100.;
        c.x1 = x0 + 1.;
        c.y1 = 101.;
        c.tolerance = kHorizonTolerance;
        cases.push_back(c);
    }

    return cases;
} // makeCases

double
meanOf(const Case& c)
{
    if (c.kind == Case::kParallelogram) {
        return SS::meanOverParallelogram(c.p, c.x, c.y, c.e1, c.e2);
    }

    return SS::meanOverBoxHomography(c.p, c.H.m, c.x0, c.y0, c.x1, c.y1);
}

double
bruteOf(const Case& c)
{
    if (c.kind == Case::kParallelogram) {
        return bruteMean( c.p, kIdentity, parallelogram(c.x, c.y, c.e1, c.e2) );
    }

    return bruteMean( c.p, c.H, { { c.x0, c.y0 }, { c.x1, c.y0 }, { c.x1, c.y1 }, { c.x0, c.y1 } } );
}

// ---------------------------------------------------------------------------------------------
// The checks
// ---------------------------------------------------------------------------------------------

void
checkBruteForce(int perFamily)
{
    const std::vector<Case> cases = makeCases(perFamily);
    std::string family;
    double worst = 0.;
    for (std::size_t k = 0; k <= cases.size(); ++k) {
        if ( (k == cases.size()) || (cases[k].family != family) ) {
            if ( !family.empty() ) {
                std::printf("%-12s max |exact - brute force| = %.2e\n", family.c_str(), worst);
            }
            if ( k == cases.size() ) {
                break;
            }
            family = cases[k].family;
            worst = 0.;
        }
        const double got = meanOf(cases[k]);
        const double expected = bruteOf(cases[k]);
        worst = std::max( worst, std::abs(got - expected) );
        checkClose(got, expected, cases[k].tolerance, family + " case " + std::to_string(k) );
    }
}

// The asymptotic series of the closed form (secSquaredSeries) against a quadrature of
// J_n = integral exp(i n u) sec^2(u) du, GK15 on pieces of a phase change of pi/4 from u0: the phase at a
// node is n u0 + k pi/4 + beta, beta in [0, pi/4], so that exp(i n u) is exp(i n u0) exp(i k pi/4)
// exp(i beta), each accurate, whatever the span (a phase rounded to double precision would be off by
// epsilon times itself, 1e-12 radians at 1e4); the series only runs where the distance to the
// singularities at u = +-pi/2 is at least 56 / n, 70 pieces' widths. On a grid (N = 40 to 100000, phase
// spans n (u1 - u0) from 8.5 to 1e4) and on 400 random edges (N log-uniform from 40 to 100000, spans
// from 8 to 2000, the largest |s| up to N/50, so that some are just past the ratio), the series is taken
// exactly when n >= 56 max(1, |s|), and is then within 4 epsilon (1 + max s^2), the size of its first
// terms (measured: 1.9 with GCC 13, 1.6 with Apple clang).
void
checkSeries()
{
    constexpr double eps = std::numeric_limits<double>::epsilon();
    constexpr double kPiece = 0.25 * kPi;
    double worst = 0.;
    int taken = 0;
    const auto one = [&](int n, double s0, double s1, const std::string& what) {
        const double u0 = std::atan(s0), u1 = std::atan(s1);
        const double phase = n * (u1 - u0);
        if ( !(phase > SS::detail::kClosedFormSpan) ) {
            return;
        }
        const std::optional<SS::detail::Complex> got = SS::detail::secSquaredSeries(s0, s1, n, n * u0, n * u1);
        const double sMax = std::max( std::abs(s0), std::abs(s1) );
        check( got.has_value() == ( n >= SS::detail::kSeriesMinRatio * std::max(1., sMax) ),
               "series taken iff n >= 56 max(1, |s|), " + what );
        if (!got) {
            return;
        }
        ++taken;
        SS::detail::Complex ref = 0.;
        const int pieces = static_cast<int>( std::ceil(phase / kPiece) );
        for (int k = 0; k < pieces; ++k) {
            const double width = std::min(kPiece, phase - k * kPiece);
            const auto sec2 = [&](double beta) {
                const double c = std::cos(u0 + (k * kPiece + beta) / n);

                return 1. / (c * c);
            };
            const double re = gk15([&](double beta) { return std::cos(beta) * sec2(beta); }, 0., width)[0];
            const double im = gk15([&](double beta) { return std::sin(beta) * sec2(beta); }, 0., width)[0];
            ref += std::polar(1., (k % 8) * kPiece) * SS::detail::Complex(re, im);
        }
        ref *= std::polar(1., n * u0) / static_cast<double>(n);
        const double err = std::abs(*got - ref) / ( eps * (1. + sMax * sMax) );
        worst = std::max(worst, err);
        checkClose(err, 0., 4., "series against the quadrature, " + what);
    };
    for (int n : { 40, 41, 144, 145, 1000, 4000, 20000, 100000 }) {
        for (double sc : { 0., 0.3, -1., 2.5, -10., 100. }) {
            for (double span : { 8.5, 20., 300., 1e4 }) {
                const double uc = std::atan(sc);
                const double half = 0.5 * span / n;
                if (half >= 0.5 * kPi) {
                    continue;
                }
                one( n, std::tan( std::max(-0.5 * kPi + 1e-3, uc - half) ), std::tan( std::min(0.5 * kPi - 1e-3, uc + half) ),
                     "n = " + std::to_string(n) + ", s = " + std::to_string(sc) + ", span " + std::to_string(span) );
            }
        }
    }
    Random rng = { 56 };
    for (int k = 0; k < 400; ++k) {
        const int n = static_cast<int>( std::exp( rng.uniform( std::log(40.), std::log(1e5) ) ) );
        const double sEnd = std::max( 1., n / 50. ) * rng.uniform(0.2, 1.) * (rng.uniform(0., 1.) < 0.5 ? -1. : 1.);
        const double du = std::exp( rng.uniform( std::log(8. / n), std::log( std::min(2000. / n, 3.) ) ) );
        const double uEnd = std::atan(sEnd);
        const double uOther = sEnd > 0. ? std::max(-0.5 * kPi + 1e-3, uEnd - du) : std::min(0.5 * kPi - 1e-3, uEnd + du);
        const double sOther = std::tan(uOther);
        one( n, std::min(sEnd, sOther), std::max(sEnd, sOther), "random edge " + std::to_string(k) + ", n = " + std::to_string(n) );
    }
    std::printf("%-12s max |series - quadrature| = %.2f epsilon (1 + s^2), %d edges\n", "series", worst, taken);
} // checkSeries

void
checkExact()
{
    SS::Params p;
    p.cycles = 36;
    p.phase = 0.4;
    p.mean = 0.5;
    p.amplitude = 0.4;
    p.rMin = 5.;
    p.inner = 0.1;
    p.rMax = 50.;
    p.outer = 0.9;
    p.cx = 1.25;
    p.cy = -0.5;
    const double u1[2] = { 1., 0. }, u2[2] = { 0., 1. };
    checkClose(SS::meanOverParallelogram(p, p.cx + 2., p.cy - 1., u1, u2), p.inner, 1e-15, "inside the centre disc");
    checkClose(SS::meanOverParallelogram(p, p.cx + 60., p.cy, u1, u2), p.outer, 1e-15, "outside r_max");
    // a square containing the whole star: the sine integrates to 0 over the annulus
    {
        const double side = 120.;
        const double b1[2] = { side, 0. }, b2[2] = { 0., side };
        const double rMax2 = p.rMax * p.rMax, rMin2 = p.rMin * p.rMin;
        const double expected = ( p.outer * (side * side - kPi * rMax2) + p.inner * kPi * rMin2 +
                                  p.mean * kPi * (rMax2 - rMin2) ) / (side * side);
        checkClose(SS::meanOverParallelogram(p, p.cx + 3., p.cy - 2., b1, b2), expected, 1e-13, "the whole star");
    }
    // the binary star, a footprint in the middle of a light sector (N theta + phase = 0) and of a dark one (pi)
    {
        SS::Params b = p;
        b.binary = true;
        const double theta = -b.phase / b.cycles;
        const double small1[2] = { 0.05, 0. }, small2[2] = { 0., 0.05 };
        checkClose(SS::meanOverParallelogram(b, b.cx + 30. * std::cos(theta), b.cy + 30. * std::sin(theta), small1, small2),
                   b.mean + b.amplitude, 1e-13, "binary, a light sector");
        const double dark = (kPi - b.phase) / b.cycles;
        checkClose(SS::meanOverParallelogram(b, b.cx + 30. * std::cos(dark), b.cy + 30. * std::sin(dark), small1, small2),
                   b.mean - b.amplitude, 1e-13, "binary, a dark sector");
    }
    // the mean over a square is the mean of its quarters, and a rotation of the footprint by psi is a
    // phase of N psi, at the centre, across r_min and r_max, and far (the fast path)
    const double centres[5][2] = { { 0.2, -0.3 }, { 5.1, 0.2 }, { 0., 49.7 }, { 30., 20. }, { -0.5, -0.5 } };
    for (int b = 0; b < 2; ++b) {
        SS::Params q = p;
        q.binary = b == 1;
        for (const auto& c : centres) {
            const double x = q.cx + c[0], y = q.cy + c[1];
            const double h1[2] = { 0.5, 0. }, h2[2] = { 0., 0.5 };
            const double quarters = 0.25 * ( SS::meanOverParallelogram(q, x - 0.25, y - 0.25, h1, h2) +
                                             SS::meanOverParallelogram(q, x + 0.25, y - 0.25, h1, h2) +
                                             SS::meanOverParallelogram(q, x - 0.25, y + 0.25, h1, h2) +
                                             SS::meanOverParallelogram(q, x + 0.25, y + 0.25, h1, h2) );
            checkClose(SS::meanOverParallelogram(q, x, y, u1, u2), quarters, 1e-12,
                       std::string(q.binary ? "binary " : "") + "quarters at " + std::to_string(c[0]) + "," + std::to_string(c[1]) );
            const double psi = 0.3;
            const double cs = std::cos(psi), sn = std::sin(psi);
            const double r1[2] = { cs, sn }, r2[2] = { -sn, cs };
            SS::Params shifted = q;
            shifted.phase = q.phase + q.cycles * psi;
            checkClose(SS::meanOverParallelogram(q, q.cx + cs * c[0] - sn * c[1], q.cy + sn * c[0] + cs * c[1], r1, r2),
                       SS::meanOverParallelogram(shifted, x, y, u1, u2), 1e-12,
                       std::string(q.binary ? "binary " : "") + "rotation at " + std::to_string(c[0]) + "," + std::to_string(c[1]) );
        }
    }
    // an affine homography is the parallelogram of its inverse's columns
    {
        const double H[3][3] = { { 1.5, 0.4, 100. }, { -0.3, 0.8, 50. }, { 0., 0., 1. } };
        const Mat3 Hm = { { { 1.5, 0.4, 100. }, { -0.3, 0.8, 50. }, { 0., 0., 1. } } };
        const Mat3 inv = Hm.inverse();
        const double det = inv.m[2][2];
        const double c1[2] = { inv.m[0][0] / det, inv.m[1][0] / det }, c2[2] = { inv.m[0][1] / det, inv.m[1][1] / det };
        for (int b = 0; b < 2; ++b) {
            SS::Params q = p;
            q.binary = b == 1;
            for (const auto& px : { Pt{ 101., 50. }, Pt{ 104., 47. }, Pt{ 160., 30. } }) {
                const Pt centre = inv.apply(px[0] + 0.5, px[1] + 0.5);
                checkClose(SS::meanOverBoxHomography(q, H, px[0], px[1], px[0] + 1., px[1] + 1.),
                           SS::meanOverParallelogram(q, centre[0], centre[1], c1, c2), 1e-13,
                           std::string(q.binary ? "binary " : "") + "affine homography at " + std::to_string(px[0]) );
            }
        }
    }
    // a perspective box is the mean of its four sub-boxes (the image-space weight), which the uniform
    // mean over the chart-space preimage is not
    {
        const double H[3][3] = { { 1., 0.2, 300. }, { -0.1, 0.9, 200. }, { 1e-3, -8e-4, 1. } };
        const Mat3 Hm = { { { 1., 0.2, 300. }, { -0.1, 0.9, 200. }, { 1e-3, -8e-4, 1. } } };
        const Mat3 inv = Hm.inverse();
        for (const auto& px : { Pt{ 300., 199. }, Pt{ 305., 201. }, Pt{ 330., 230. } }) {
            const double x0 = px[0], y0 = px[1], xm = x0 + 2., ym = y0 + 2., x1 = x0 + 4., y1 = y0 + 4.;
            const double whole = SS::meanOverBoxHomography(p, H, x0, y0, x1, y1);
            const double sub = 0.25 * ( SS::meanOverBoxHomography(p, H, x0, y0, xm, ym) + SS::meanOverBoxHomography(p, H, xm, y0, x1, ym) +
                                        SS::meanOverBoxHomography(p, H, x0, ym, xm, y1) + SS::meanOverBoxHomography(p, H, xm, ym, x1, y1) );
            checkClose(whole, sub, 1e-12, "perspective sub-boxes at " + std::to_string(x0) );
            const Pt q[4] = { inv.apply(x0, y0), inv.apply(x1, y0), inv.apply(x1, y1), inv.apply(x0, y1) };
            const double pts[4][2] = { { q[0][0], q[0][1] }, { q[1][0], q[1][1] }, { q[2][0], q[2][1] }, { q[3][0], q[3][1] } };
            if (x0 == 330.) { // (where the chart varies across the box)
                const double uniform = SS::meanOverPolygon(p, pts, 4);
                check(std::abs(uniform - whole) > 1e-6, "the uniform preimage mean differs from the box mean");
            }
        }
        SS::Params b = p;
        b.binary = true;
        check(std::isnan( SS::meanOverBoxHomography(b, H, 300., 200., 301., 201.) ), "binary under perspective is NaN");
        // a box of zero area is the value at the preimage of its centre, affine or not
        const Pt q = inv.apply(310., 205.5);
        checkClose(SS::meanOverBoxHomography(p, H, 310., 205., 310., 206.), SS::value(p, q[0], q[1]), 1e-13, "zero-area perspective box");
        const double Ha[3][3] = { { 2., 0., 10. }, { 0., 2., 20. }, { 0., 0., 1. } };
        checkClose(SS::meanOverBoxHomography(p, Ha, 40., 20., 41., 20.), SS::value(p, 15.25, 0.), 1e-15, "zero-area affine box");
        // the precondition: the denominator positive at the centre and at the preimage corners, else NaN
        const double Hc[3][3] = { { 1., 0., 0. }, { 0., 1., 0. }, { 1e-3, 0., -1e-3 * p.cx - 1e-9 } }; // 0 at the centre
        check(std::isnan( SS::meanOverBoxHomography(p, Hc, 5., 5., 6., 6.) ), "the denominator <= 0 at the centre is NaN");
        const double Hh[3][3] = { { 1., 0., 0. }, { 0., 1., 0. }, { 1e-3, 0., 1. } }; // vanishing line x = 1000
        check(std::isnan( SS::meanOverBoxHomography(p, Hh, 999., 0., 1000., 1.) ), "a box with corners on the vanishing line is NaN");
        check(std::isnan( SS::meanOverBoxHomography(p, Hh, 999.5, 0., 1000.5, 1.) ), "a box across the vanishing line is NaN");
        check(std::isnan( SS::meanOverBoxHomography(p, Hh, 1001., 0., 1002., 1.) ), "a box beyond the vanishing line is NaN");
    }
    // meanOverRow is meanOverParallelogram per pixel, bit for bit
    {
        const double A[2][3] = { { 0.7, 0.2, -40. }, { -0.1, 0.9, -30. } };
        const double aperture = 0.8;
        double row[100];
        SS::meanOverRow(p, A, 33, 0, 100, aperture, row);
        const double e1[2] = { A[0][0] * aperture, A[1][0] * aperture }, e2[2] = { A[0][1] * aperture, A[1][1] * aperture };
        int same = 0;
        for (int x = 0; x < 100; ++x) {
            const double xc = x + 0.5, yc = 33.5;
            same += row[x] == SS::meanOverParallelogram(p, A[0][0] * xc + A[0][1] * yc + A[0][2], A[1][0] * xc + A[1][1] * yc + A[1][2], e1, e2);
        }
        check(same == 100, "meanOverRow is meanOverParallelogram");
    }
    // value() and localFrequency()
    {
        const double x = p.cx + 20. * std::cos(0.7), y = p.cy + 20. * std::sin(0.7);
        checkClose(SS::value(p, x, y), p.mean + p.amplitude * std::cos(p.cycles * 0.7 + p.phase), 1e-14, "value");
        checkClose(SS::value(p, p.cx + 1., p.cy), p.inner, 0., "value inside r_min");
        checkClose(SS::value(p, p.cx + 51., p.cy), p.outer, 0., "value outside r_max");
        const SS::Frequency f = SS::localFrequency(p, x, y);
        checkClose(f.f, p.cycles / (2. * kPi * 20.), 1e-15, "localFrequency");
        checkClose(f.fx, -f.f * std::sin(0.7), 1e-15, "localFrequency x");
        checkClose(f.fy, f.f * std::cos(0.7), 1e-15, "localFrequency y");
        check(std::isinf(SS::localFrequency(p, p.cx, p.cy).f), "localFrequency at the centre");
    }
} // checkExact

// --dump: the cases of tools/test_sectorstar.py, one per line, with the C++ result last:
//   <kind> <tolerance> cycles phase mean amplitude rMin rMax inner outer binary cx cy <footprint> <result>
// with <tolerance> the agreement expected of the twins: kTwinTolerance, or kHorizonTolerance near the
// vanishing line, where the rounding of both is about the radius of the preimage times epsilon.
// kind G: x y e1x e1y e2x e2y (meanOverParallelogram); P: n x0 y0 ... (meanOverPolygon);
// H: H (9 values, row-major) x0 y0 x1 y1 (meanOverBoxHomography);
// R: A (6 values) y x0 x1 aperture, then x1 - x0 results (meanOverRow).
void
writeParams(std::FILE* out,
            char kind,
            const SS::Params& p,
            double tolerance = kTwinTolerance)
{
    std::fprintf(out, "%c %.3g %d %.17g %.17g %.17g %.17g %.17g %.17g %.17g %d %.17g %.17g", kind, tolerance, p.cycles, p.phase, p.mean,
                 p.amplitude, p.rMin, p.rMax, p.inner, p.outer, p.binary ? 1 : 0, p.cx, p.cy);
}

int
dump(const std::string& directory)
{
    const std::string path = directory + "/cases.txt";
    std::FILE* out = std::fopen(path.c_str(), "w");
    if (!out) {
        std::printf("cannot write %s\n", path.c_str());

        return 1;
    }
    for (const Case& c : makeCases(40)) {
        if (c.kind == Case::kParallelogram) {
            writeParams(out, 'G', c.p);
            std::fprintf(out, " %.17g %.17g %.17g %.17g %.17g %.17g", c.x, c.y, c.e1[0], c.e1[1], c.e2[0], c.e2[1]);
            std::fprintf( out, " %.17g\n", meanOf(c) );
            // the same footprint as a polygon (the path without the fast path)
            writeParams(out, 'P', c.p);
            const std::vector<Pt> poly = parallelogram(c.x, c.y, c.e1, c.e2);
            double pts[4][2];
            std::fprintf(out, " 4");
            for (int k = 0; k < 4; ++k) {
                pts[k][0] = poly[k][0];
                pts[k][1] = poly[k][1];
                std::fprintf(out, " %.17g %.17g", pts[k][0], pts[k][1]);
            }
            std::fprintf( out, " %.17g\n", SS::meanOverPolygon(c.p, pts, 4) );
        } else {
            writeParams(out, 'H', c.p, c.family == "horizon" ? kHorizonTolerance : kTwinTolerance);
            for (const auto& row : c.H.m) {
                std::fprintf(out, " %.17g %.17g %.17g", row[0], row[1], row[2]);
            }
            std::fprintf(out, " %.17g %.17g %.17g %.17g", c.x0, c.y0, c.x1, c.y1);
            std::fprintf( out, " %.17g\n", meanOf(c) );
        }
    }
    // a row of an ISO-like chart, rotated and sheared, through the centre and both circles
    SS::Params p;
    p.phase = 0.3;
    p.amplitude = 0.45;
    p.rMin = 44.;
    p.rMax = 875.;
    p.outer = 0.18;
    const double A[2][3] = { { 0.9, 0.3, -900. }, { -0.2, 1.1, -12. } };
    const int x0 = 0, x1 = 2000, y = 7;
    std::vector<double> row(x1 - x0);
    SS::meanOverRow(p, A, y, x0, x1, 0.9, row.data() );
    writeParams(out, 'R', p);
    for (const auto& r : A) {
        std::fprintf(out, " %.17g %.17g %.17g", r[0], r[1], r[2]);
    }
    std::fprintf(out, " %d %d %d %.17g", y, x0, x1, 0.9);
    for (double v : row) {
        std::fprintf(out, " %.17g", v);
    }
    std::fprintf(out, "\n");

    return std::fclose(out) == 0 ? 0 : 1;
} // dump
} // namespace

int
main(int argc,
     char** argv)
{
    if ( (argc == 3) && (std::string(argv[1]) == "--dump") ) {
        return dump(argv[2]);
    }
    // the random footprints per family (the measured figures of doc/sector-star.md use 100)
    checkBruteForce(argc == 2 ? std::atoi(argv[1]) : 6);
    checkSeries();
    checkExact();
    return SxCheck::summary("sector star");
}
