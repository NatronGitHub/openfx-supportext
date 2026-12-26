// functional_prefilter_feline: Downscale Filtering's Feline (ofxsFilterInterpolate2DFeline, #292), on float
// RGBA sources with the real ofxsFilter.h. Feline is defined in doc/filtering.md: where the transform scales
// the image down, the chosen filter interpolates the source filtered by Gaussians that approximate, by
// Feline's probes, the elliptical Gaussian of the prefilter c^2 max(J J^T - I, 0); elsewhere, the chosen
// filter.
//
// What it checks, on a natural-like image (smooth waves and hard-edged discs) and a zone plate:
// - its definition: Feline is, within 1e-6, its definition evaluated naively here, for Cubic, Keys and
//   Lanczos6, without and with Clamp, on footprints that are not aligned with the source axes (a skew scaled
//   down by 4, rotated anisotropic scale-downs from 4:1 to 16:1 and 16:2, a perspective) and aligned ones (an
//   anisotropic scale, a rotation with a uniform scale): the footprint from J J^T, the probes' count,
//   positions and weights, the discrete Gaussian (the sampled Gaussian of variance v, its width by
//   bisection), and the chosen filter's interpolation of the Gaussian-filtered source, every weight computed
//   directly;
// - not scaled down: Feline is the chosen filter's per-pixel prefilter, bit for bit (a rotation at scale 0.9);
// - continuity: a change of 1e-6 changes the output by at most 1e-4 across scale 1 (for every filter, with
//   and without Clamp), where the probe count crosses a half integer and an integer, where a pair of probes
//   starts, and at the cap; and the aligned and unaligned computations agree where they
//   meet (a rotation by 1e-9 degrees, taken as unaligned, against the aligned scale, within 1e-4);
// - its quality, for the unaligned footprints: the RMS against the brute-force EWA of the same model (the
//   elliptical Gaussian of radii sqrt(max(s^2 - 1, 0)) in the singular frame, on a 16 x 16 sub-pixel lattice
//   per pixel, convolved with the chosen filter's interpolation) is at most that of the best of the per-pixel
//   prefilters it replaces (Exact with Cubic, Keys, Lanczos6) times 1.15. Both RMS, their ratio and the worst ratio are
//   printed;
// - how often the probe cap widens the probes beyond the footprint's total minor radius, and by how much (printed);
// - the probes' Gaussian where the minor axis is not scaled down: the identity, without the rounding of T2^2 - rho^2,
//   so that a row of NaN next to a 1/4 x 1 downscale's probes is not read;
// - the lazy render of the affine transforms (OfxsFilterFelineLazy): within 1e-6 of the per-pixel Feline and of
//   its definition, about the source's centre, edge and corner, with and without Clamp and Black Outside (with
//   its antialiased edge, as Transform3x3Processor renders it), and the same bytes however the window is split;
//
// Why: Feline must compute its definition, be the chosen filter where nothing is scaled down, not jump, and be
// closer to EWA than the filters it replaces where the footprint is not aligned. The two-pass render of the
// axis-aligned footprints is checked bit for bit against this per-pixel Feline by functional_prefilter_roi.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <memory>
#include <vector>

#include "MockHost.h"
#include "SxCheck.h"

#include "ofxsFilter.h"

namespace {

double gWorstRatio = 0.; // of the quality checks

const double kPi = 3.14159265358979323846;
const double kC = 0.39055; // the standard deviation of the Gaussian of radius 1 (doc/filtering.md)

// A float RGBA source of size N x N: red a natural-like image (smooth waves and hard-edged discs), green
// a zone plate (the frequency r / (2 N) about the centre), blue and alpha the same as red
struct Source
{
    static constexpr int N = 1024;
    std::vector<float> data;
    SxMock::Props props;
    std::unique_ptr<OFX::Image> img;

    Source()
        : data( (size_t)N * N * 4 )
    {
        for (int y = 0; y < N; ++y) {
            for (int x = 0; x < N; ++x) {
                double v = 0.5 + 0.2 * std::sin(0.071 * x + 0.033 * y) + 0.1 * std::sin(0.31 * x - 0.17 * y + 1.) +
                           0.05 * std::sin(0.9 * x + 0.6 * y);
                // discs on a 97-pixel lattice
                const int cx = (x / 97) * 97 + 48;
                const int cy = (y / 97) * 97 + 48;
                const int r = 15 + (int)( ( (unsigned)(cx * 73856093u) ^ (unsigned)(cy * 19349663u) ) % 30 );
                if ( (x - cx) * (x - cx) + (y - cy) * (y - cy) < r * r ) {
                    v = ( (cx + cy) % 2 ) ? 0.95 : 0.05;
                }
                const double dx = x + 0.5 - N / 2., dy = y + 0.5 - N / 2.;
                const double z = 0.5 + 0.5 * std::cos(kPi * (dx * dx + dy * dy) / (2. * N));
                float* p = &data[( (size_t)y * N + x ) * 4];
                p[0] = (float)v;
                p[1] = (float)z;
                p[2] = (float)v;
                p[3] = (float)v;
            }
        }
        SxMock::setImageProps(props, data.data(), OfxRectI{ 0, 0, N, N }, OfxRectI{ 0, 0, N, N },
                              kOfxImageComponentRGBA, kOfxBitDepthFloat, kOfxImagePreMultiplied, "source");
        img.reset( new OFX::Image( props.handle() ) );
    }

    float at(int x,
             int y,
             int c) const
    {
        // the edge pixels (written out: the unoptimised build calls std::min and std::max, and this is the
        // test's inner loop)
        x = (x < 0) ? 0 : (x >= N) ? N - 1 : x;
        y = (y < 0) ? 0 : (y >= N) ? N - 1 : y;

        return data[( (size_t)y * N + x ) * 4 + c];
    }
};

const int kW = 32; // the output window
const size_t kPixels = (size_t)kW * kW;

// per pixel, Feline (feline) or the filter's prefilter
void
render(const Source& src,
       const OFX::Matrix3x3& H,
       OFX::FilterEnum filter,
       bool clamp,
       bool feline,
       std::vector<float>* out)
{
    out->assign(kPixels * 4, 0.f);
    const bool c = clamp && OFX::ofxsFilterUsesClamp(filter);
    OFX::OfxsFilterFelineGaussCache cache; // as the processor keeps it
    for (int y = 0; y < kW; ++y) {
        for (int x = 0; x < kW; ++x) {
            double fx, fy, J[4];
            float* p = &(*out)[( (size_t)y * kW + x ) * 4];
            if ( OFX::ofxsFilterTransformPixel(H, x, y, src.img->getBounds(), false, &fx, &fy, J) ) {
                if (feline) {
                    OFX::ofxsFilterInterpolate2DFelineOf<float, 4>(filter, c, fx, fy, J[0], J[1], J[2], J[3], src.img.get(), false, p, &cache);
                } else {
                    OFX::ofxsFilterInterpolate2DPrefilterOf<float, 4>(filter, c, fx, fy, J[0], J[1], J[2], J[3], src.img.get(), false, p);
                }
            }
        }
    }
}

// the chosen filter's interpolation weights at p along one axis (normalised), from i1
int
interp(OFX::FilterEnum filter,
       double p,
       double w[6])
{
    const int R = OFX::ofxsFilterRadius(filter);
    const int i1 = (int)std::floor(p - 0.5) - R + 1;
    double s = 0.;
    for (int k = 0; k < 2 * R; ++k) {
        w[k] = OFX::ofxsFilterKernel(filter, i1 + k + 0.5 - p);
        s += w[k];
    }
    for (int k = 0; k < 2 * R; ++k) {
        w[k] /= s;
    }

    return i1;
}

// the footprint of J: singular values and major axis (by atan2, independently of the library's eigenvector);
// true if it is aligned (the library's test), then the row norms, the major axis an axis
bool
footprint(const double J[4],
          double* s1,
          double* s2,
          double* ux,
          double* uy)
{
    const double a = J[0] * J[0] + J[1] * J[1], b = J[0] * J[2] + J[1] * J[3], c = J[2] * J[2] + J[3] * J[3];
    if ( std::abs(b) <= 1e-12 * (a + c) ) {
        const double wx = std::sqrt(a), wy = std::sqrt(c);
        *s1 = (std::max)(wx, wy);
        *s2 = (std::min)(wx, wy);
        *ux = (wx > wy) ? 1. : 0.;
        *uy = (wx > wy) ? 0. : 1.;

        return true;
    }
    const double dd = std::sqrt( 0.25 * (a - c) * (a - c) + b * b );
    *s1 = std::sqrt(0.5 * (a + c) + dd);
    *s2 = std::sqrt( (std::max)(0.5 * (a + c) - dd, 0.) );
    const double th = 0.5 * std::atan2(2. * b, a - c);
    *ux = std::cos(th);
    *uy = std::sin(th);

    return false;
}

double
radius(double s)
{
    const double w = (std::min)(s, 16.);

    return w > 1. ? std::sqrt(w * w - 1.) : 0.;
}

// the variance of the Gaussian of variance s2 sampled at the integers |n| <= N, normalised, each weight by its exp
double
sampledVariance(int N,
                double s2)
{
    double a = 0., b = 0.;
    for (int n = -N; n <= N; ++n) {
        const double e = std::exp(-n * n / (2. * s2));
        a += e;
        b += n * n * e;
    }

    return b / a;
}

// the discrete Gaussian of variance v: the Gaussian sampled at |n| <= N = ceil(4 sqrt(v)), normalised, its width
// found by bisection so that its variance is v (kept per variance)
const std::vector<double>&
gaussian(double v)
{
    static std::map<double, std::vector<double> > known;
    const auto it = known.find(v);
    if ( it != known.end() ) {
        return it->second;
    }
    const int N = (v > 0.) ? (int)std::ceil( 4. * std::sqrt(v) ) : 0;
    std::vector<double> g(2 * N + 1, 1.);
    if (v > 0.) {
        double lo = 1e-3 * v, hi = 4. * v + 1.;
        for (int i = 0; i < 200; ++i) {
            const double mid = 0.5 * (lo + hi);
            (sampledVariance(N, mid) < v ? lo : hi) = mid;
        }
        const double s2 = 0.5 * (lo + hi);
        double gs = 0.;
        for (int n = -N; n <= N; ++n) {
            g[n + N] = std::exp(-n * n / (2. * s2));
            gs += g[n + N];
        }
        for (auto& x : g) {
            x /= gs;
        }
    }

    return known[v] = g;
}

// Feline by its definition, naively, at (fx, fy) with the derivatives J, in components 0 and 1 (scaled down).
// The source pixels outside the bounds are those of the edge, or black with Black Outside.
void
naiveFeline(const Source& src,
            OFX::FilterEnum filter,
            bool clamp,
            double fx,
            double fy,
            const double J[4],
            double out[2],
            bool blackOutside = false)
{
    double s1, s2, ux, uy;
    footprint(J, &s1, &s2, &ux, &uy);
    const double R1 = radius(s1), R2 = radius(s2);
    // the probes, on the footprint's total radii (reconstruction rho included)
    const double rho = OFX::ofxsFilterFelineRecon(filter);
    const double T1 = std::sqrt(R1 * R1 + rho * rho);
    const double D = (std::max)( std::sqrt(R2 * R2 + rho * rho), 2. * T1 / 17. );
    const double count = (std::max)(2. * T1 / D - 1., 1.);
    const int m = (int)std::floor( (count - 1.) / 2. );
    const double frac = (count - (2 * m + 1)) / 2.;
    // the Gaussian: of radius R2, or the cap's widening beyond the reconstruction
    const std::vector<double> g = gaussian( kC * kC * (std::max)(D * D - rho * rho, R2 * R2) );
    const int N = (int)g.size() / 2;
    auto S = [&](int i, int j, int c) {
                 if ( blackOutside && ( (i < 0) || (i >= Source::N) || (j < 0) || (j >= Source::N) ) ) {
                     return 0.;
                 }

                 return (double)src.at(i, j, c);
             };
    // F(i, j): the Gaussian-filtered source at the pixel (i, j)
    auto F = [&](int i, int j, int c) {
                 double s = 0.;
                 for (int l = -N; l <= N; ++l) {
                     for (int k = -N; k <= N; ++k) {
                         s += g[k + N] * g[l + N] * S(i + k, j + l, c);
                     }
                 }

                 return s;
             };
    const int R = OFX::ofxsFilterRadius(filter);
    double wsum = 0.;
    out[0] = out[1] = 0.;
    for (int k = -(m + 1); k <= m + 1; ++k) {
        const double t = k * D;
        double w = std::exp(-2. * (t / T1) * (t / T1));
        if ( (k == -(m + 1)) || (k == m + 1) ) {
            w *= frac;
        }
        if (w == 0.) {
            continue;
        }
        const double px = fx + t * ux, py = fy + t * uy;
        double wx[6], wy[6];
        const int x1 = interp(filter, px, wx), y1 = interp(filter, py, wy);
        for (int c = 0; c < 2; ++c) {
            double row[6];
            for (int j = 0; j < 2 * R; ++j) {
                double I = 0.;
                for (int i = 0; i < 2 * R; ++i) {
                    I += wx[i] * F(x1 + i, y1 + j, c);
                }
                if (clamp) {
                    const double f0 = F(x1 + R - 1, y1 + j, c), f1 = F(x1 + R, y1 + j, c);
                    I = (std::max)( (std::min)(f0, f1), (std::min)( I, (std::max)(f0, f1) ) );
                }
                row[j] = I;
            }
            double I = 0.;
            for (int j = 0; j < 2 * R; ++j) {
                I += wy[j] * row[j];
            }
            if (clamp) {
                I = (std::max)( (std::min)(row[R - 1], row[R]), (std::min)( I, (std::max)(row[R - 1], row[R]) ) );
            }
            out[c] += w * I;
        }
        wsum += w;
    }
    out[0] /= wsum;
    out[1] /= wsum;
}

// EWA of the same model, by brute force: the elliptical Gaussian exp(-2 q^2) - exp(-2), q < 1, of radii
// (R1, R2) in the singular frame (a radius below 1/16 of a pixel: a line), on a 16 x 16 lattice per source
// pixel, each point the chosen filter's interpolation
void
renderEWA(const Source& src,
          const OFX::Matrix3x3& H,
          OFX::FilterEnum filter,
          std::vector<float>* out)
{
    out->assign(kPixels * 4, 0.f);
    const int R = OFX::ofxsFilterRadius(filter);
    const int L = 16;
    for (int y = 0; y < kW; ++y) {
        for (int x = 0; x < kW; ++x) {
            double fx, fy, J[4];
            if ( !OFX::ofxsFilterTransformPixel(H, x, y, src.img->getBounds(), false, &fx, &fy, J) ) {
                continue;
            }
            double s1, s2, ux, uy;
            footprint(J, &s1, &s2, &ux, &uy);
            const double R1 = radius(s1), R2 = radius(s2);
            double acc[2] = { 0., 0. };
            double sum = 0.;
            const int n1 = (std::max)( 1, (int)std::ceil(R1 * L) ), n2 = (R2 * L >= 1.) ? (int)std::ceil(R2 * L) : 0;
            for (int bb = -n2; bb <= n2; ++bb) {
                for (int aa = -n1; aa <= n1; ++aa) {
                    const double u = (R1 > 0.) ? (double)aa / L : 0., v = (double)bb / L;
                    const double q2 = ( (R1 > 0.) ? (u / R1) * (u / R1) : 0. ) + ( (n2 > 0) ? (v / R2) * (v / R2) : 0. );
                    if ( (q2 >= 1.) || ( (R1 == 0.) && (aa != 0) ) ) {
                        continue;
                    }
                    const double w = std::exp(-2. * q2) - std::exp(-2.);
                    const double px = fx + u * ux - v * uy, py = fy + u * uy + v * ux;
                    double wx[6], wy[6];
                    const int x1 = interp(filter, px, wx), y1 = interp(filter, py, wy);
                    for (int c = 0; c < 2; ++c) {
                        double I = 0.;
                        for (int j = 0; j < 2 * R; ++j) {
                            for (int i = 0; i < 2 * R; ++i) {
                                I += wx[i] * wy[j] * src.at(x1 + i, y1 + j, c);
                            }
                        }
                        acc[c] += w * I;
                    }
                    sum += w;
                }
            }
            float* p = &(*out)[( (size_t)y * kW + x ) * 4];
            p[0] = (float)(acc[0] / sum);
            p[1] = (float)(acc[1] / sum);
        }
    }
}

double
rms(const std::vector<float>& a,
    const std::vector<float>& b,
    int c)
{
    double s = 0.;
    for (size_t i = 0; i < kPixels; ++i) {
        const double d = (double)a[i * 4 + c] - b[i * 4 + c];
        s += d * d;
    }

    return std::sqrt(s / kPixels);
}

double
maxDiff(const std::vector<float>& a,
        const std::vector<float>& b)
{
    double m = 0.;
    for (size_t i = 0; i < a.size(); ++i) {
        m = (std::max)( m, std::abs( (double)a[i] - b[i] ) );
    }

    return m;
}

// H = (J, translated so that the window's centre maps to the source's centre)
OFX::Matrix3x3
affine(double a,
       double b,
       double c,
       double d)
{
    const double co = kW / 2., cs = Source::N / 2.;

    return OFX::Matrix3x3(a, b, cs - a * co - b * co, c, d, cs - c * co - d * co, 0., 0., 1.);
}

// J = R(degrees) diag(s1, s2): a footprint of radii s1, s2, rotated in the source
OFX::Matrix3x3
rotated(double degrees,
        double s1,
        double s2)
{
    const double t = degrees * kPi / 180.;

    return affine( s1 * std::cos(t), -s2 * std::sin(t), s1 * std::sin(t), s2 * std::cos(t) );
}

// the perspective: X = cs + 2 (x - co) / z, Y = cs + 2 (y - co) / z, z = 1 + q (y - co): singular values up to 16
OFX::Matrix3x3
perspective()
{
    const double cs = Source::N / 2., co = kW / 2., q = 0.9 / co;

    return OFX::Matrix3x3(2., cs * q, cs * (1. - q * co) - 2. * co, 0., 2. + cs * q, cs * (1. - q * co) - 2. * co, 0., q, 1. - q * co);
}

void
testDefinitionAndQuality(const Source& src)
{
    struct
    {
        const char* id;
        OFX::Matrix3x3 H;
        bool aligned;
    } const cases[] = {
        { "skew 1 at 1/4", affine(4., 4., 0., 4.), false },
        { "rotated 4:1", rotated(45., 4., 1.), false },
        { "rotated 8:1", rotated(45., 8., 1.), false },
        { "rotated 16:1", rotated(45., 16., 1.), false },
        { "rotated 16:2", rotated(20., 16., 2.), false },
        { "perspective", perspective(), false },
        { "scale 1/8, 1/2", affine(8., 0., 0., 2.), true },
        { "rotated 1/4", rotated(30., 4., 4.), true },
    };
    const char* const images[] = { "natural", "zone plate" };
    const OFX::FilterEnum filters[] = { OFX::eFilterCubic, OFX::eFilterKeys, OFX::eFilterLanczos6 };
    for (const auto& k : cases) {
        // its definition, on every 3rd pixel of the window (the naive Gaussian is slow)
        double worst = 0.;
        std::vector<float> f;
        for (OFX::FilterEnum filter : filters) {
            for (int clamp = 0; clamp < 2; ++clamp) {
                if ( clamp && !OFX::ofxsFilterUsesClamp(filter) ) {
                    continue;
                }
                render(src, k.H, filter, clamp, true, &f);
                for (size_t i = 0; i < kPixels; i += 3) {
                    const int x = (int)(i % kW), y = (int)(i / kW);
                    double fx, fy, J[4];
                    if ( !OFX::ofxsFilterTransformPixel(k.H, x, y, src.img->getBounds(), false, &fx, &fy, J) ) {
                        continue;
                    }
                    double ref[2];
                    naiveFeline(src, filter, clamp, fx, fy, J, ref);
                    for (int ch = 0; ch < 2; ++ch) {
                        worst = (std::max)( worst, std::abs(f[i * 4 + ch] - ref[ch]) );
                    }
                }
            }
        }
        if ( SxCheck::fails(!(worst <= 1e-6)) ) {
            std::printf("FAIL definition %s: Feline differs from its naive evaluation by %.3g\n", k.id, worst);
        }
        if (k.aligned) {
            // an aligned footprint: its quality is not checked (doc/filtering.md: the Gaussian on the grid), so
            // neither EWA nor Exact is rendered
            std::printf("%-14s from its definition %.2g; quality not checked (aligned)\n", k.id, worst);
            continue;
        }
        // its quality against EWA of the same model, with Keys and Cubic, against the best of Exact (the Exact
        // renders depend on neither the chosen filter nor the channel: rendered once per case)
        std::array<std::vector<float>, std::size(filters)> exact;
        for (size_t j = 0; j < std::size(filters); ++j) {
            render(src, k.H, filters[j], false, false, &exact[j]);
        }
        for (OFX::FilterEnum chosen : { OFX::eFilterKeys, OFX::eFilterCubic }) {
            std::vector<float> ref, fe;
            renderEWA(src, k.H, chosen, &ref);
            render(src, k.H, chosen, false, true, &fe);
            for (int ch = 0; ch < 2; ++ch) {
                const double e = rms(fe, ref, ch);
                double best = HUGE_VAL;
                for (const std::vector<float>& x : exact) {
                    best = (std::min)( best, rms(x, ref, ch) );
                }
                std::printf("%-14s filter %d %-10s: from its definition %.2g; RMS against EWA: Feline %.5f, Exact (best) %.5f, ratio %.2f\n",
                            k.id, (int)chosen, images[ch], worst, e, best, e / best);
                gWorstRatio = (std::max)(gWorstRatio, e / best);
                if ( SxCheck::fails( !(e <= 1.15 * best) ) ) {
                    std::printf("FAIL quality %s, filter %d, %s: Feline's RMS against EWA %.5f is above 1.15 times the best Exact's %.5f\n",
                                k.id, (int)chosen, images[ch], e, best);
                }
            }
        }
    }
}

// How often the cap widens the probes beyond what the footprint's total minor radius covers, and by how much
// (printed): over the windows of the quality cases and a sweep of rotated footprints, the pixels where
// 2 T1 / 17 > T2, and the largest added standard deviation c (sqrt(max(D^2 - rho^2, R2^2)) - R2)
void
testWidening(const Source& src)
{
    const OFX::FilterEnum filters[] = { OFX::eFilterCubic, OFX::eFilterKeys, OFX::eFilterLanczos6 };
    for (OFX::FilterEnum filter : filters) {
        const double rho = OFX::ofxsFilterFelineRecon(filter);
        long n = 0, widened = 0;
        double worst = 0.;
        for (double s2 : { 1., 1.5, 2., 4. }) {
            for (double an : { 1., 2., 4., 8., 12., 16. }) {
                const OFX::Matrix3x3 H = rotated(25., (std::min)(s2 * an, 16.), s2);
                for (int y = 0; y < kW; y += 4) {
                    for (int x = 0; x < kW; x += 4) {
                        double fx, fy, J[4];
                        if ( !OFX::ofxsFilterTransformPixel(H, x, y, src.img->getBounds(), false, &fx, &fy, J) ) {
                            continue;
                        }
                        double s1, ss2, ux, uy;
                        footprint(J, &s1, &ss2, &ux, &uy);
                        const double R1 = radius(s1), R2 = radius(ss2);
                        if (R1 == 0.) {
                            continue;
                        }
                        const double T1 = std::sqrt(R1 * R1 + rho * rho), T2 = std::sqrt(R2 * R2 + rho * rho);
                        ++n;
                        if (2. * T1 / 17. > T2) {
                            ++widened;
                            const double D = 2. * T1 / 17.;
                            worst = (std::max)( worst, kC * ( std::sqrt( (std::max)(D * D - rho * rho, R2 * R2) ) - R2 ) );
                        }
                    }
                }
            }
        }
        std::printf("widening: filter %d: %ld of %ld footprints (anisotropy 1 to 16, minor 1 to 4) widened by the cap, "
                    "at most %.3f added to the minor standard deviation\n", (int)filter, widened, n, worst);
    }
}

// The output of OfxsFilterFelineLazy, into a kW x kW window
class WindowOut
    : public OFX::OfxsFilterPrefilterOutput
{
public:
    explicit WindowOut(std::vector<float>* o) : _o(o) {}

    void row(int y, int x1, int x2, const float* p) override
    {
        std::memcpy( &(*_o)[( (size_t)y * kW + x1 ) * 4], p, (size_t)(x2 - x1) * 4 * sizeof(float) );
    }

    bool abort() override { return false; }

private:
    std::vector<float>* _o;
};

// The lazy render of an affine transform (OfxsFilterFelineLazy, forced even where lazy() prefers per pixel),
// against the per-pixel Feline and its naive definition, within 1e-6: for the footprints of
// testDefinitionAndQuality and an aligned footprint of a rotated output (J = diag(8, 2) R(30)), with and
// without Clamp and Black Outside, the window about the source's centre, about the middle of its left edge and
// about its corner (0, 0), so that the tiles' regions and the probes' taps cross the bounds. Prints lazy()'s
// choice per case, and checks it for 4:1 (lazy) and a uniform 1/4 (per pixel) with Cubic, as measured.
void
testAffine(const Source& src)
{
    const double t = 30. * kPi / 180.;
    struct
    {
        const char* id;
        double J[4];
        int lazyCubic; // lazy() with Cubic, as doc/filtering.md's speed table measured it (-1: not checked)
    } const cases[] = {
        { "skew 1 at 1/4", { 4., 4., 0., 4. }, -1 },
        { "rotated 4:1", { 4. * std::cos(kPi / 4), -std::sin(kPi / 4), 4. * std::sin(kPi / 4), std::cos(kPi / 4) }, 1 },
        { "rotated 16:2", { 16. * std::cos(kPi / 9), -2. * std::sin(kPi / 9), 16. * std::sin(kPi / 9), 2. * std::cos(kPi / 9) }, -1 },
        { "rotated 1/4", { 4. * std::cos(t), -4. * std::sin(t), 4. * std::sin(t), 4. * std::cos(t) }, 0 },
        { "8:2 aligned, rotated output", { 8. * std::cos(t), -8. * std::sin(t), 2. * std::sin(t), 2. * std::cos(t) }, -1 },
    };
    const double centres[][2] = { { Source::N / 2., Source::N / 2. }, { 0., Source::N / 2. }, { 0., 0. } };
    const OFX::FilterEnum filters[] = { OFX::eFilterCubic, OFX::eFilterKeys, OFX::eFilterLanczos6 };
    const OfxRectI window = { 0, 0, kW, kW };
    const OfxRectI& bounds = src.img->getBounds();
    static constexpr OfxRectI kAnywhere = { INT_MIN, INT_MIN, INT_MAX, INT_MAX };
    for (const auto& k : cases) {
        double worstPixel = 0., worstNaive = 0.;
        bool lazy = false; // with Cubic
        for (const auto& cs : centres) {
            const double co = kW / 2.;
            const OFX::Matrix3x3 H(k.J[0], k.J[1], cs[0] - (k.J[0] + k.J[1]) * co, k.J[2], k.J[3], cs[1] - (k.J[2] + k.J[3]) * co, 0., 0., 1.);
            for (OFX::FilterEnum filter : filters) {
                for (int clamp = 0; clamp < 2; ++clamp) {
                    if ( clamp && !OFX::ofxsFilterUsesClamp(filter) ) {
                        continue;
                    }
                    for (int bo = 0; bo < 2; ++bo) {
                        std::vector<float> a(kPixels * 4, 0.f), b(kPixels * 4, 0.f);
                        OFX::OfxsFilterFelineGaussCache cache;
                        OFX::OfxsFilterFelineLazy<float, 4> r(H, src.img.get(), bo, filter, clamp, window, true);
                        if (filter == OFX::eFilterCubic) {
                            lazy = r.lazy();
                        }
                        WindowOut out(&a);
                        if ( !r.render(out) ) {
                            SxCheck::fails(true); // (a failure that no check counts: counted as one)
                            std::printf("FAIL affine %s: not rendered\n", k.id);
                        }
                        // with Black Outside, the edge (as transform3x3InterpolateRow, ofxsFilterEdgeCovers)
                        const OfxRectI& rod = src.img->getRegionOfDefinition();
                        OFX::OfxsFilterEdge rule;
                        const bool cut = bo && OFX::ofxsFilterEdgeBox(H, rod, filter, OFX::eFilterDownscaleFeline, true, &rule);
                        for (int y = 0; y < kW; ++y) {
                            for (int x = 0; x < kW; ++x) {
                                double fx, fy, J[4];
                                float* p = &b[( (size_t)y * kW + x ) * 4];
                                bool ok = OFX::ofxsFilterTransformPixel(H, x, y, cut ? kAnywhere : bounds, !cut && bo, &fx, &fy, J);
                                if ( ok && cut && !OFX::ofxsFilterEdgeCovers(rule, x, y, fx, fy, J) ) {
                                    ok = !OFX::ofxsFilterScalesDown(J) && OFX::ofxsFilterTransformPixel(H, x, y, bounds, bo, &fx, &fy, J);
                                }
                                if (!ok) {
                                    continue;
                                }
                                OFX::ofxsFilterInterpolate2DFelineOf<float, 4>(filter, clamp, fx, fy, J[0], J[1], J[2], J[3], src.img.get(), bo, p, &cache);
                                // the naive definition where the derivatives are not zeroed (else per pixel)
                                if ( ( (x + 2 * y) % 5 == 0 ) && (J[0] == k.J[0]) && (J[1] == k.J[1]) && (J[2] == k.J[2]) && (J[3] == k.J[3]) ) {
                                    double ref[2];
                                    naiveFeline(src, filter, clamp, fx, fy, J, ref, bo);
                                    const size_t i = (size_t)y * kW + x;
                                    for (int ch = 0; ch < 2; ++ch) {
                                        worstNaive = (std::max)( worstNaive, std::abs(a[i * 4 + ch] - ref[ch]) );
                                    }
                                }
                            }
                        }
                        worstPixel = (std::max)( worstPixel, maxDiff(a, b) );
                    }
                }
            }
        }
        std::printf("affine %-28s: lazy() %d with Cubic; from per pixel %.2g, from the definition %.2g\n", k.id, (int)lazy, worstPixel, worstNaive);
        if (k.lazyCubic >= 0) {
            // the cost rule's choice, where the speed table settles it (4:1: lazy 96 ns against 203 per pixel;
            // uniform 1/4: per pixel 184 against 206 lazy): a change to the rule must be a visible decision
            if ( SxCheck::fails((int)lazy != k.lazyCubic) ) {
                std::printf("FAIL affine %s: lazy() is %d with Cubic, not %d as measured\n", k.id, (int)lazy, k.lazyCubic);
            }
        }
        if ( SxCheck::fails(!(worstPixel <= 1e-6) || !(worstNaive <= 1e-6)) ) {
            std::printf("FAIL affine %s: the lazy render differs from per pixel by %.3g, from the definition by %.3g\n",
                        k.id, worstPixel, worstNaive);
        }
    }
}

// The lazy render (OfxsFilterFelineLazy) gives the same bytes however the host splits the image: a window
// rendered whole, as two halves (split at a column and at a row that are not multiples of the 16-pixel
// tiles) and as four quarters, with Clamp and Black Outside, about the source's centre and its corner (0, 0).
// Each value of the filtered source is computed with the same operations in whichever tile reads it.
void
testLazySplit(const Source& src)
{
    const double t = 30. * kPi / 180.;
    const double Js[][4] = {
        { 4., 4., 0., 4. }, // skew 1 at 1/4
        { 8. * std::cos(t), -2. * std::sin(t), 8. * std::sin(t), 2. * std::cos(t) }, // rotated 8:2
        { 2. * std::cos(t), -2. * std::sin(t), 2. * std::sin(t), 2. * std::cos(t) }, // rotated, uniform 1/2
    };
    const double centres[][2] = { { Source::N / 2., Source::N / 2. }, { 0., 0. } };
    const OfxRectI whole = { 0, 0, kW, kW };
    int renders = 0, differ = 0;
    for (const auto& J : Js) {
        for (const auto& cs : centres) {
            const double co = kW / 2.;
            const OFX::Matrix3x3 H(J[0], J[1], cs[0] - (J[0] + J[1]) * co, J[2], J[3], cs[1] - (J[2] + J[3]) * co, 0., 0., 1.);
            for (OFX::FilterEnum filter : { OFX::eFilterCubic, OFX::eFilterKeys }) {
                for (int k = 0; k < 2; ++k) {
                    const bool clamp = k, bo = k;
                    std::vector<float> a(kPixels * 4, 0.f);
                    {
                        OFX::OfxsFilterFelineLazy<float, 4> r(H, src.img.get(), bo, filter, clamp, whole, true);
                        WindowOut out(&a);
                        r.render(out);
                    }
                    const OfxRectI splits[][4] = {
                        { { 0, 0, 13, kW }, { 13, 0, kW, kW } },
                        { { 0, 0, kW, 7 }, { 0, 7, kW, kW } },
                        { { 0, 0, 21, 11 }, { 21, 0, kW, 11 }, { 0, 11, 21, kW }, { 21, 11, kW, kW } },
                    };
                    for (const auto& s : splits) {
                        std::vector<float> b(kPixels * 4, -1.f);
                        for (const OfxRectI& w : s) {
                            if (w.x2 > w.x1) {
                                OFX::OfxsFilterFelineLazy<float, 4> r(H, src.img.get(), bo, filter, clamp, w, true);
                                WindowOut out(&b);
                                r.render(out);
                            }
                        }
                        ++renders;
                        differ += (std::memcmp( &a[0], &b[0], a.size() * sizeof(float) ) != 0);
                    }
                }
            }
        }
    }
    std::printf("lazy split: %d split renders, %d differ from the whole window\n", renders, differ);
    if ( SxCheck::fails(differ != 0) ) {
        std::printf("FAIL lazy split: %d split renders differ from the whole window\n", differ);
    }
}

void
testContinuity(const Source& src)
{
    std::vector<float> a, b;
    // not scaled down: the chosen filter, bit for bit; and across scale 1
    for (int fi = OFX::eFilterBilinear; fi <= OFX::eFilterSinc4; ++fi) {
        const OFX::FilterEnum filter = (OFX::FilterEnum)fi;
        for (int clamp = 0; clamp < 2; ++clamp) {
            render(src, rotated(30., 0.9, 0.9), filter, clamp, true, &a);
            render(src, rotated(30., 0.9, 0.9), filter, clamp, false, &b);
            if ( SxCheck::fails(std::memcmp( &a[0], &b[0], a.size() * sizeof(float) ) != 0) ) {
                std::printf("FAIL scale 0.9: filter %d, Clamp %d: Feline is not the filter's prefilter\n", fi, clamp);
            }
            for (double s2 : { 1., 0.5 }) {
                render(src, rotated(20., 1. + 1e-6, s2 * (1. + 1e-6)), filter, clamp, true, &a);
                render(src, rotated(20., 1. - 1e-6, s2 * (1. - 1e-6)), filter, clamp, true, &b);
                const double d = maxDiff(a, b);
                if ( SxCheck::fails(!(d <= 1e-4)) ) {
                    std::printf("FAIL continuity: filter %d, Clamp %d: a jump of %.3g across scale 1 (minor %g)\n", fi, clamp, d, s2);
                }
            }
        }
    }
    // the probe count 2 T1 / T2 - 1 (Cubic, s2 = sqrt(2): R2 = 1, T2 = sqrt(1 + rho^2)) at 3.5 (a half integer), 4
    // (an integer), 5 (a pair of probes starts) and 16 (the cap); and s2 = 1 (R2 = 0, T2 = rho)
    struct
    {
        double count, s2;
    } const counts[] = { { 3.5, std::sqrt(2.) }, { 4., std::sqrt(2.) }, { 5., std::sqrt(2.) }, { 16., std::sqrt(2.) }, { 4., 1. } };
    for (const auto& k : counts) {
        const double rho = OFX::ofxsFilterFelineRecon(OFX::eFilterCubic);
        const double T2 = std::sqrt(radius(k.s2) * radius(k.s2) + rho * rho);
        const double T1 = (k.count + 1.) * T2 / 2.;
        const double s1 = std::sqrt(T1 * T1 - rho * rho + 1.);
        render(src, rotated(30., s1 - 1e-6, k.s2), OFX::eFilterCubic, false, true, &a);
        render(src, rotated(30., s1 + 1e-6, k.s2), OFX::eFilterCubic, false, true, &b);
        const double d = maxDiff(a, b);
        std::printf("continuity: count %g (s2 %g) -+ 1e-6: %.2g\n", k.count, k.s2, d);
        if ( SxCheck::fails(!(d <= 1e-4)) ) {
            std::printf("FAIL continuity: count %g: a jump of %.3g\n", k.count, d);
        }
    }
    // the aligned and the unaligned computations where they meet
    for (double s1 : { 3., 8., 16. }) {
        for (double s2 : { 1., 1.5, 4. }) {
            render(src, rotated(1e-9, s1, s2), OFX::eFilterCubic, false, true, &a);
            render(src, rotated(0., s1, s2), OFX::eFilterCubic, false, true, &b);
            const double d = maxDiff(a, b);
            std::printf("continuity: %g:%g, 1e-9 degrees against the aligned scale: %.2g\n", s1, s2, d);
            if ( SxCheck::fails(!(d <= 1e-4)) ) {
                std::printf("FAIL continuity: %g:%g: the unaligned computation differs from the aligned one by %.3g\n", s1, s2, d);
            }
        }
    }
}
// The probes' Gaussian of a footprint whose minor axis is not scaled down (R2 = 0) is the identity where the probes'
// spacing is T2 = rho (variance exactly 0, not the rounding of T2^2 - rho^2), and its variance is c^2 R2^2 exactly
// elsewhere below the cap; so that a probe doesn't read the pixels next to it, whose infinities and NaNs would reach
// the output (an anisotropic downscale's edge, or Black Outside's, with nothing scaled down across it)
void
testMinorVariance()
{
    int zeros = 0, exact = 0, n = 0;
    for (int fi = OFX::eFilterBilinear; fi <= OFX::eFilterSinc4; ++fi) {
        const double rho = OFX::ofxsFilterFelineRecon( (OFX::FilterEnum)fi );
        for (int k = 1; k <= 400; ++k) {
            const double R1 = 0.04 * k;
            const double R2s[2] = { 0., R1 * 0.37 };
            for (double R2 : R2s) {
                OFX::OfxsFilterFelineLine line;
                OFX::ofxsFilterFelineLine(R1, R2, rho, &line);
                const double T1 = std::sqrt(R1 * R1 + rho * rho);
                if ( 2. * T1 / (OFX::kOfxsFilterFelineMaxProbes + 1) > std::sqrt(R2 * R2 + rho * rho) ) {
                    continue; // the cap widens the spacing
                }
                ++n;
                zeros += (R2 == 0.) && (line.variance == 0.);
                exact += (R2 > 0.) && ( line.variance == kC * kC * (R2 * R2) );
            }
        }
    }
    std::printf("the probes' variance below the cap: %d footprints, %d of them with R2 = 0 and the identity, %d exactly c^2 R2^2\n", n,
                zeros, exact);
    if ( SxCheck::fails(zeros + exact != n) ) {
        std::printf("FAIL the probes' variance below the cap: %d of %d footprints are not c^2 R2^2\n", n - zeros - exact, n);
    }
    // a 1/4 x 1 downscale whose interpolation reads rows 7 and 8, next to a row of NaN: the output is finite
    std::vector<float> data( (size_t)16 * 16 * 4, 0.5f );
    for (int x = 0; x < 16; ++x) {
        for (int c = 0; c < 4; ++c) {
            data[( (size_t)9 * 16 + x ) * 4 + c] = std::nanf("");
        }
    }
    SxMock::Props props;
    SxMock::setImageProps(props, data.data(), OfxRectI{ 0, 0, 16, 16 }, OfxRectI{ 0, 0, 16, 16 }, kOfxImageComponentRGBA, kOfxBitDepthFloat,
                          kOfxImagePreMultiplied, "nan row");
    const OFX::Image img( props.handle() );
    float v[4];
    OFX::ofxsFilterInterpolate2DFelineOf<float, 4>(OFX::eFilterCubic, false, 8., 8.3, 4., 0., 0., 1., &img, false, v);
    if ( SxCheck::fails( !std::isfinite(v[0]) ) ) {
        std::printf("FAIL a 1/4 x 1 downscale next to a row of NaN reads it: %g\n", v[0]);
    }
}
} // namespace

int
main()
{
    SxMock::install();
    const Source src;
    testDefinitionAndQuality(src);
    std::printf("quality: the worst ratio to the best Exact is %.3f\n", gWorstRatio);
    testWidening(src);
    testAffine(src);
    testLazySplit(src);
    testContinuity(src);
    testMinorVariance();
    return SxCheck::summary("prefilter feline");
}
