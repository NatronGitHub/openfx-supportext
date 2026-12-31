// filtering_table: speed and correctness of five Downscale Filtering options (Exact, Rows, Feline, Supersampling,
// None; not Rows (compat), which is Rows with the reference host's defects), the measurements of doc/filtering.md's
// "Choosing an option" (filtering_table.sh runs it), through the real render of a Transform3x3Plugin subclass with a
// fixed inverse transform, on the fake host of tests/cmake/common/MockHost.h (as functional_transform3x3_paths drives
// it), one thread.
//
//   filtering_table speed [rounds]
//       ms per render of a 512 x 512 window about the centre of a 2048^2 float RGBA source, a sum of four sinusoids
//       (and of the largest centred window inside the source, where the 512 one leaves it), with Cubic, Lanczos4 and
//       Impulse (the filter of draft renders), the options interleaved within each round (9 rounds by default)
//   filtering_table quality [figdir]
//       the measures of the sinusoidal sector star through each option (see "the sinusoidal sector star" below);
//       with figdir, the outputs of the Cubic renders as PGM
// With FILTERING_TABLE_CASE set, both run only the cases whose name contains it.
//
// The measures, per transform, filter (Cubic, Lanczos4) and option, on the output pixels whose source point is
// between the star's flat disc and its radius (kChart):
//   - the MTF: per cell of local output frequency |g| (5 % bins) and angle, a least-squares fit
//     o = c0 + a cos(n theta) + b sin(n theta); modulation sqrt(a^2 + b^2) / (beta / 2), beta the source pixels' own
//     box loss there; the median over the sectors; reported at |g| = 0.125, 0.25 and 0.4, and its 0.5 crossing;
//   - aliasing: RMS(o - 1/2) / (1/2) where |g|_inf >= 0.55 (beyond the output's Nyquist frequency, the ideal output is
//     flat), and the far aliasing, the same where |g|_inf >= 1;
//   - spurious: the RMS residual of the fits (ringing, moire within the pass band), relative to 1/2;
//   - SNR against the ideal band-limited output (the star, times beta, where |g|_inf < 1/2, else 1/2), over the
//     pixels with |g|_inf <= 0.25 or >= 0.55.
//
// Output: CSV lines on stdout.
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "MockHost.h"

#include "ofxsFilter.h"
#include "ofxsTransform3x3.h"

#include "ofxsSectorStar.h" // the exact sector star

namespace {

typedef std::vector<double> V;
const double kPi = 3.14159265358979323846;
const int N = 2048; // the source's size

class TestTransform
    : public OFX::Transform3x3Plugin
{
public:
    explicit TestTransform(OfxImageEffectHandle handle)
        : OFX::Transform3x3Plugin(handle, false, eTransform3x3ParamsTypeMotionBlur, OFX::GPUApiSet())
    {
    }

    bool isIdentity(double /*time*/) OVERRIDE { return false; }

    OFX::Matrix3x3 inverse;

private:
    bool getInverseTransformCanonical(double,
                                      int,
                                      double,
                                      bool invert,
                                      OFX::Matrix3x3* invtransform) const OVERRIDE
    {
        if (invert) {
            return false;
        }
        *invtransform = inverse;

        return true;
    }
};

struct Instance
{
    SxMock::Effect mock;
    std::unique_ptr<TestTransform> plugin;

    Instance()
        : mock(NULL)
    {
        mock.addClip(kOfxImageEffectOutputClipName);
        mock.addClip(kOfxImageEffectSimpleSourceClipName);
        mock.addParam(kParamFilterDownscale, kOfxParamTypeChoice, V{(double)OFX::eFilterDownscaleSupersampling});
        mock.addParam(kParamTransform3x3Invert, kOfxParamTypeBoolean, V{0.});
        mock.addParam(kParamTransform3x3MotionBlur, kOfxParamTypeDouble, V{0.});
        mock.addParam(kParamTransform3x3DirectionalBlur, kOfxParamTypeBoolean, V{0.});
        mock.addParam(kParamShutter, kOfxParamTypeDouble, V{0.});
        mock.addParam(kParamShutterOffset, kOfxParamTypeChoice, V{0.});
        mock.addParam(kParamShutterCustomOffset, kOfxParamTypeDouble, V{0.});
        mock.addParam(kParamFilterType, kOfxParamTypeChoice, V{(double)OFX::eFilterCubic});
        mock.addParam(kParamFilterClamp, kOfxParamTypeBoolean, V{0.});
        mock.addParam(kParamFilterBlackOutside, kOfxParamTypeBoolean, V{1.});
        plugin.reset( new TestTransform( mock.handle() ) );
        for (const char* c : { kOfxImageEffectOutputClipName, kOfxImageEffectSimpleSourceClipName }) {
            mock.clips[c]->s[kOfxImageEffectPropComponents] = { kOfxImageComponentRGBA };
            mock.clips[c]->s[kOfxImageEffectPropPixelDepth] = { kOfxBitDepthFloat };
        }
    }

    void set(const char* name,
             double v) { mock.params.params[name]->value[0] = v; }
};

std::map<const void*, SxMock::Props*> gImages;

OfxStatus
clipGetImage(OfxImageClipHandle clip,
             OfxTime,
             const OfxRectD*,
             OfxPropertySetHandle* imageHandle)
{
    std::map<const void*, SxMock::Props*>::const_iterator it = gImages.find(clip);
    if ( it == gImages.end() ) {
        return kOfxStatFailed;
    }
    *imageHandle = it->second->handle();

    return kOfxStatOK;
}

int
neverAbort(OfxImageEffectHandle) { return 0; }

OfxStatus
clipGetRegionOfDefinition(OfxImageClipHandle,
                          OfxTime,
                          OfxRectD* bounds)
{
    *bounds = { 0., 0., (double)N, (double)N };

    return kOfxStatOK;
}

struct Image
{
    std::vector<float> data;
    SxMock::Props props;
    OfxRectI b;

    explicit Image(const OfxRectI& r)
        : data( (size_t)(r.x2 - r.x1) * (r.y2 - r.y1) * 4, 0.f )
        , b(r)
    {
        SxMock::setImageProps(props, data.data(), b, b, kOfxImageComponentRGBA, kOfxBitDepthFloat, kOfxImagePreMultiplied, "image");
    }

    float r(int x,
            int y) const { return data[( (size_t)(y - b.y1) * (b.x2 - b.x1) + (x - b.x1) ) * 4]; }
};

// ---- transforms: p(q) = cs + (M q)_xy / (M q)_z, q in output pixel units about the window's centre (0, 0) ----

struct Case
{
    const char* id;
    double m[9]; // M, row-major
};

const double kC30 = 0.86602540378443865, kS30 = 0.5;

std::vector<Case>
allCases()
{
    auto uni = [](const char* id, double s) { return Case{ id, { s, 0., 0., 0., s, 0., 0., 0., 1. } }; };

    return {
        uni("scale 1/1.5", 1.5), uni("scale 1/2", 2.), uni("scale 1/2.5", 2.5), uni("scale 1/4", 4.), uni("scale 1/8", 8.),
        uni("scale 1/16", 16.), uni("scale 1/32", 32.),
        { "rotated 30 at 1", { kC30, -kS30, 0., kS30, kC30, 0., 0., 0., 1. } },
        { "rotated 30 at 1/2", { 2. * kC30, -2. * kS30, 0., 2. * kS30, 2. * kC30, 0., 0., 0., 1. } },
        { "rotated 30 at 1/8", { 8. * kC30, -8. * kS30, 0., 8. * kS30, 8. * kC30, 0., 0., 0., 1. } },
        { "anisotropic 1/4 x 1", { 4., 0., 0., 0., 1., 0., 0., 0., 1. } },
        { "perspective about 1/3", { 3., 0., 0., 0., 3., 0., 0.15 / 256., 0., 1. } },
        uni("upscale x2", 0.5),
    };
}

// the cases, or with FILTERING_TABLE_CASE set, those whose id contains it (to measure a few cases quickly)
std::vector<Case>
cases()
{
    const char* only = std::getenv("FILTERING_TABLE_CASE");
    std::vector<Case> r;
    for (const Case& k : allCases()) {
        if ( !only || std::strstr(k.id, only) ) {
            r.push_back(k);
        }
    }

    return r;
}

// the inverse transform of the render, in pixel coordinates, the window's centre at (0, 0)
OFX::Matrix3x3
inverseOf(const Case& k)
{
    const double* m = k.m;
    const double c = N / 2.;
    // T(c) M: rows 0 and 1 get c times row 2 added

    return OFX::Matrix3x3(m[0] + c * m[6], m[1] + c * m[7], m[2] + c * m[8], m[3] + c * m[6], m[4] + c * m[7], m[5] + c * m[8], m[6], m[7], m[8]);
}

// p(q), and its Jacobian J (dp/dq)
void
mapPoint(const Case& k,
         double qx,
         double qy,
         double* px,
         double* py,
         double J[4] = NULL)
{
    const double* m = k.m;
    const double u = m[0] * qx + m[1] * qy + m[2], v = m[3] * qx + m[4] * qy + m[5], w = m[6] * qx + m[7] * qy + m[8];
    *px = N / 2. + u / w;
    *py = N / 2. + v / w;
    if (J) {
        J[0] = (m[0] * w - u * m[6]) / (w * w);
        J[1] = (m[1] * w - u * m[7]) / (w * w);
        J[2] = (m[3] * w - v * m[6]) / (w * w);
        J[3] = (m[4] * w - v * m[7]) / (w * w);
    }
}

double
sMax(const double J[4])
{
    const double a = J[0] * J[0] + J[2] * J[2], b = J[0] * J[1] + J[2] * J[3], c = J[1] * J[1] + J[3] * J[3];

    return std::sqrt( 0.5 * (a + c) + std::sqrt( 0.25 * (a - c) * (a - c) + b * b ) );
}

// the quality window: the largest centred square (multiple of 8, <= 512) inside the source with a margin
OfxRectI
insideWindow(const Case& k)
{
    for (int W = 512; W >= 8; W -= 8) {
        bool ok = true;
        for (int i = 0; i <= 8 && ok; ++i) {
            for (int j = 0; j <= 8 && ok; ++j) {
                const double qx = -W / 2. + W * i / 8., qy = -W / 2. + W * j / 8.;
                double px, py, J[4];
                mapPoint(k, qx, qy, &px, &py, J);
                const double margin = 4. * (std::max)(1., sMax(J)) + 8.;
                ok = (px - margin >= 0.) && (py - margin >= 0.) && (px + margin <= N) && (py + margin <= N);
            }
        }
        if (ok) {
            return { -W / 2, -W / 2, W / 2, W / 2 };
        }
    }

    return { 0, 0, 0, 0 };
}

const OFX::FilterDownscaleEnum kModes[] = { OFX::eFilterDownscaleExact, OFX::eFilterDownscaleRows, OFX::eFilterDownscaleFeline,
                                            OFX::eFilterDownscaleSupersampling, OFX::eFilterDownscaleNone };
const char* const kModeNames[] = { "Exact", "Rows", "Feline", "Supersampling", "None" };
// the filters of the quality run (the first kQualityFilters) and of the speed run (all: Impulse is the filter of draft
// renders, which take Supersampling with it)
const OFX::FilterEnum kFilters[] = { OFX::eFilterCubic, OFX::eFilterLanczos4, OFX::eFilterImpulse };
const char* const kFilterNames[] = { "Cubic", "Lanczos4", "Impulse" };
const int kQualityFilters = 2, kSpeedFilters = 3;

void
render(Instance& in,
       const Case& k,
       OFX::FilterEnum filter,
       OFX::FilterDownscaleEnum mode,
       Image& src,
       Image& dst)
{
    gImages.clear();
    gImages[in.mock.clips[kOfxImageEffectOutputClipName].get()] = &dst.props;
    gImages[in.mock.clips[kOfxImageEffectSimpleSourceClipName].get()] = &src.props;
    in.plugin->inverse = inverseOf(k);
    in.set(kParamFilterType, filter);
    in.set(kParamFilterDownscale, mode);
    OFX::RenderArguments args = OFX::RenderArguments();
    args.time = 0.;
    args.renderScale.x = args.renderScale.y = 1.;
    args.renderWindow = dst.b;
    args.fieldToRender = OFX::eFieldNone;
    args.renderQualityDraft = false;
    static_cast<OFX::ImageEffect&>(*in.plugin).render(args);
}
// ---- patterns ----

struct Wave
{
    double fx, fy, phase, a;
};

// the speed test's source: a sum of sinusoids
void
fill(Image& src,
     const std::vector<Wave>& w)
{
    for (int y = 0; y < N; ++y) {
        for (int x = 0; x < N; ++x) {
            double v = 0.5;
            for (const Wave& s : w) {
                v += s.a * std::cos(2. * kPi * ( s.fx * (x + 0.5) + s.fy * (y + 0.5) ) + s.phase);
            }
            float* p = &src.data[( (size_t)y * N + x ) * 4];
            p[0] = p[1] = p[2] = (float)v;
            p[3] = 1.f;
        }
    }
}

// ---- the sinusoidal sector star ----
//
// I(r, theta) = 1/2 + 1/2 cos(n theta) about the source's centre. Its local frequency, along the rings, is
// n / (2 pi r) cycles per source pixel. Each source pixel is the mean of I over its square (starPixel), and the
// disc r < r0, where the frequency would pass 0.45 cycles per pixel, is the mean 1/2: the source does not alias.
// n is chosen so that the output's Nyquist radius (0.5 cycles per output pixel) is at 200 source pixels along the
// most scaled-down direction (or r0 = 200 for an upscale), well inside the chart (radius kChart = 1000). The
// measures start at rT = r0 + max(3, r0 / 10), away from the disc's edge.
const double kChart = 1000.;

struct Star
{
    int n;
    double r0, rT;
};

Star
starOf(const Case& k)
{
    double px, py, J[4];
    mapPoint(k, 0., 0., &px, &py, J);
    const double s = sMax(J);
    Star st;
    st.n = (int)std::lround( (s >= 1.25) ? kPi * 200. / s : 0.9 * kPi * 200. );
    st.r0 = st.n / (2. * kPi * 0.45);
    st.rT = st.r0 + (std::max)(3., st.r0 / 10.);

    return st;
}

// The source pixel (x, y): the exact mean of the star over its square (ofxsSectorStar.h's meanOverParallelogram),
// the disc r < r0 at the mean 1/2. With -DFILTERING_TABLE_BRUTE_FORCE, 16 x 16 samples in double instead. The
// only place that integrates the star.
double
starPixel(const Star& st,
          int x,
          int y)
{
#ifdef FILTERING_TABLE_BRUTE_FORCE
    const int S = 16;
    double sum = 0.;
    for (int j = 0; j < S; ++j) {
        for (int i = 0; i < S; ++i) {
            const double dx = x + (i + 0.5) / S - N / 2., dy = y + (j + 0.5) / S - N / 2.;
            sum += ( std::hypot(dx, dy) < st.r0 ) ? 0.5 : 0.5 + 0.5 * std::cos( st.n * std::atan2(dy, dx) );
        }
    }

    return sum / (S * S);
#else
    OFX::SectorStar::Params p;
    p.cycles = st.n;
    p.rMin = st.r0;
    p.inner = 0.5;
    p.cx = p.cy = N / 2.;
    p.phase = 0.; // cos(n theta), as the brute-force path
    const double e1[2] = { 1., 0. }, e2[2] = { 0., 1. };

    return OFX::SectorStar::meanOverParallelogram(p, x + 0.5, y + 0.5, e1, e2);
#endif
}

void
fillStar(Image& src,
         const Star& st)
{
    for (int y = 0; y < N; ++y) {
        for (int x = 0; x < N; ++x) {
            const float v = (float)starPixel(st, x, y);
            float* p = &src.data[( (size_t)y * N + x ) * 4];
            p[0] = p[1] = p[2] = v;
            p[3] = 1.f;
        }
    }
}

double
sinc(double u) { return (u == 0.) ? 1. : std::sin(kPi * u) / (kPi * u); }

// the chart's coordinates of an output pixel's centre: r, theta, and the local output frequency of the star (the
// gradient of n theta through the inverse transform, over 2 pi), its Euclidean and max norms
struct Local
{
    double r, t, g, gInf;
    double box; // the source pixels' own modulation of the star there: the box mean's sinc(fx) sinc(fy)
};

Local
localOf(const Case& k,
        const Star& st,
        int x,
        int y)
{
    double px, py, J[4];
    mapPoint(k, x + 0.5, y + 0.5, &px, &py, J);
    const double dx = px - N / 2., dy = py - N / 2.;
    Local l;
    l.r = std::hypot(dx, dy);
    l.t = std::atan2(dy, dx);
    // grad_p(n theta) = n / r (-sin, cos); grad_q = J^T grad_p
    const double ax = -std::sin(l.t) * st.n / l.r / (2. * kPi), ay = std::cos(l.t) * st.n / l.r / (2. * kPi);
    const double gx = J[0] * ax + J[2] * ay, gy = J[1] * ax + J[3] * ay;
    l.g = std::hypot(gx, gy);
    l.gInf = (std::max)( std::abs(gx), std::abs(gy) );
    l.box = sinc(ax) * sinc(ay);

    return l;
}

// the quality window: the largest centred square (multiple of 8, <= 2048) inside the source with a margin, and
// not much larger than the chart
OfxRectI
qualityWindow(const Case& k)
{
    double px, py, J[4];
    mapPoint(k, 0., 0., &px, &py, J);
    const double det = std::abs(J[0] * J[3] - J[1] * J[2]), sMin = det / sMax(J);
    const int cap = (std::min)( 2048, ( (int)std::ceil(2. * kChart / sMin / 8.) + 2 ) * 8 );
    for (int W = cap; W >= 8; W -= 8) {
        bool ok = true;
        for (int i = 0; i <= 8 && ok; ++i) {
            for (int j = 0; j <= 8 && ok; ++j) {
                const double qx = -W / 2. + W * i / 8., qy = -W / 2. + W * j / 8.;
                double qpx, qpy, JJ[4];
                mapPoint(k, qx, qy, &qpx, &qpy, JJ);
                const double margin = 4. * (std::max)( 1., sMax(JJ) ) + 8.;
                ok = (qpx - margin >= 0.) && (qpy - margin >= 0.) && (qpx + margin <= N) && (qpy + margin <= N);
            }
        }
        if (ok) {
            return { -W / 2, -W / 2, W / 2, W / 2 };
        }
    }

    return { 0, 0, 0, 0 };
}

double
now() { return std::chrono::duration<double>( std::chrono::steady_clock::now().time_since_epoch() ).count(); }

double
load1()
{
    double l[3];

    return (getloadavg(l, 3) > 0) ? l[0] : -1.;
}

const double kAliasG = 0.55; // the aliasing region: |g|_inf >= kAliasG, beyond the output's Nyquist (0.5)
// the MTF's frequency bins (cycles per output pixel): centred at kBinBase kBinRatio^b, a relative width of 5 %
const double kBinBase = 0.02, kBinRatio = 1.05;

double
binFreq(int b) { return kBinBase * std::pow(kBinRatio, b); }

// The measures of one output of the star (see the header)
struct Measures
{
    double mtf125 = NAN, mtf25 = NAN, mtf40 = NAN, mtf50 = NAN, gMin = NAN, aliasing = NAN, aliasFar = NAN, spurious = NAN, snr = NAN;
    long aliasPx = 0, aliasFarPx = 0;
    std::vector<double> curve; // the MTF per bin (NAN: no data)
};

Measures
measure(const Case& k,
        const Star& st,
        const Image& out)
{
    const int nb = (int)std::ceil( std::log(0.75 / kBinBase) / std::log(kBinRatio) ) + 2;
    const int ns = (std::max)( 2, (std::min)(32, st.n / 8) ); // sectors: n / ns >= 8 cycles each, if n >= 16
    struct Cell
    {
        double A[9] = { 0. }, b[3] = { 0. }, oo = 0., box = 0.;
        long n = 0;
    };
    std::vector<Cell> cells( (size_t)nb * ns );
    double alias = 0., aliasFar = 0., sig = 0., err = 0.;
    long nAlias = 0, nAliasFar = 0, nSnr = 0;
    for (int y = out.b.y1; y < out.b.y2; ++y) {
        for (int x = out.b.x1; x < out.b.x2; ++x) {
            const Local l = localOf(k, st, x, y);
            if ( (l.r > kChart) || (l.r < st.rT) ) {
                continue;
            }
            const double o = out.r(x, y);
            const double c = std::cos(st.n * l.t), s = std::sin(st.n * l.t);
            if (l.gInf >= kAliasG) {
                alias += (o - 0.5) * (o - 0.5);
                ++nAlias;
            }
            if (l.gInf >= 1.) {
                aliasFar += (o - 0.5) * (o - 0.5);
                ++nAliasFar;
            }
            if ( (l.gInf <= 0.25) || (l.gInf >= kAliasG) ) {
                const double ideal = (l.gInf < 0.5) ? 0.5 + 0.5 * l.box * c : 0.5;
                sig += (ideal - 0.5) * (ideal - 0.5);
                err += (o - ideal) * (o - ideal);
                ++nSnr;
            }
            if (l.gInf < 0.5) {
                const int bi = (int)std::lround( std::log(l.g / kBinBase) / std::log(kBinRatio) );
                if ( (bi < 0) || (bi >= nb) ) {
                    continue;
                }
                int si = (int)std::floor( (l.t + kPi) / (2. * kPi) * ns );
                si = (std::min)(si, ns - 1);
                Cell& e = cells[(size_t)bi * ns + si];
                const double u[3] = { 1., c, s };
                for (int i = 0; i < 3; ++i) {
                    e.b[i] += u[i] * o;
                    for (int j = 0; j < 3; ++j) {
                        e.A[i * 3 + j] += u[i] * u[j];
                    }
                }
                e.oo += o * o;
                e.box += l.box;
                ++e.n;
            }
        }
    }
    Measures m;
    m.aliasPx = nAlias;
    if (nAlias > 0) {
        m.aliasing = std::sqrt(alias / nAlias) / 0.5;
    }
    m.aliasFarPx = nAliasFar;
    if (nAliasFar > 0) {
        m.aliasFar = std::sqrt(aliasFar / nAliasFar) / 0.5;
    }
    if ( (nSnr > 0) && (err > 0.) ) {
        m.snr = 10. * std::log10(sig / err);
    }
    m.curve.assign(nb, NAN);
    double res = 0.;
    long nRes = 0;
    for (int bi = 0; bi < nb; ++bi) {
        std::vector<double> mods;
        for (int si = 0; si < ns; ++si) {
            const Cell& e = cells[(size_t)bi * ns + si];
            if (e.n < 12) {
                continue;
            }
            // solve the 3 x 3 normal equations (Cramer)
            const double* A = e.A;
            const double det = A[0] * (A[4] * A[8] - A[5] * A[7]) - A[1] * (A[3] * A[8] - A[5] * A[6]) + A[2] * (A[3] * A[7] - A[4] * A[6]);
            if ( std::abs(det) < 1e-9 * e.n * e.n * e.n ) {
                continue;
            }
            double sol[3];
            for (int c = 0; c < 3; ++c) {
                double M[9];
                std::memcpy( M, A, sizeof(M) );
                for (int r = 0; r < 3; ++r) {
                    M[r * 3 + c] = e.b[r];
                }
                sol[c] = ( M[0] * (M[4] * M[8] - M[5] * M[7]) - M[1] * (M[3] * M[8] - M[5] * M[6]) + M[2] * (M[3] * M[7] - M[4] * M[6]) ) / det;
            }
            mods.push_back( std::hypot(sol[1], sol[2]) / (0.5 * e.box / e.n) ); // relative to the source's own modulation
            // the residual of the least squares: sum o^2 - sol . b
            res += (std::max)(0., e.oo - (sol[0] * e.b[0] + sol[1] * e.b[1] + sol[2] * e.b[2]));
            nRes += e.n;
        }
        if ( !mods.empty() ) {
            std::sort( mods.begin(), mods.end() );
            m.curve[bi] = mods[mods.size() / 2];
        }
    }
    if (nRes > 0) {
        m.spurious = std::sqrt(res / nRes) / 0.5;
    }
    // the MTF at g: interpolated between the two bins about it (linearly in log g)
    auto at = [&](double g) {
                  const double u = std::log(g / kBinBase) / std::log(kBinRatio);
                  const int b0 = (int)std::floor(u);
                  if ( (b0 < 0) || (b0 + 1 >= nb) ) {
                      return (double)NAN;
                  }
                  return m.curve[b0] + (u - b0) * (m.curve[b0 + 1] - m.curve[b0]);
              };
    m.mtf125 = at(0.125);
    m.mtf25 = at(0.25);
    m.mtf40 = at(0.4);
    const int b5 = (int)std::floor( std::log(0.5 / kBinBase) / std::log(kBinRatio) );
    int prev = -1;
    for (int bi = 0; bi <= b5; ++bi) {
        if ( std::isnan(m.curve[bi]) ) {
            continue;
        }
        if ( std::isnan(m.gMin) ) {
            m.gMin = binFreq(bi);
        }
        if (m.curve[bi] < 0.5) {
            if (prev < 0) {
                m.mtf50 = -binFreq(bi); // below 0.5 from the lowest frequency measured: -gMin
            } else {
                const double a = m.curve[prev], b = m.curve[bi];
                m.mtf50 = binFreq(prev) * std::pow( binFreq(bi) / binFreq(prev), (a - 0.5) / (a - b) );
            }
            break;
        }
        prev = bi;
    }
    if ( std::isnan(m.mtf50) && (prev >= 0) ) {
        m.mtf50 = 9.; // above 0.5 up to the Nyquist frequency
    }

    return m;
}

void
writePGM(const std::string& path,
         const Image& out,
         int crop)
{
    const int W = out.b.x2 - out.b.x1, c = (std::min)(crop, W), x1 = -c / 2, y1 = -c / 2;
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        std::fprintf(stderr, "filtering_table: cannot write %s\n", path.c_str());
        std::exit(1);
    }
    std::fprintf(f, "P5\n%d %d\n255\n", c, c);
    for (int y = y1 + c - 1; y >= y1; --y) { // top row first (OFX rows go up)
        for (int x = x1; x < x1 + c; ++x) {
            const double v = (std::min)( 1., (std::max)(0., (double)out.r(x, y)) );
            std::fputc( (int)std::lround(v * 255.), f );
        }
    }
    std::fclose(f);
}

// quality [figdir]: the measures per case, filter and mode; with figdir, also the star outputs (PGM) of a few cases
void
quality(Instance& in,
        const char* figdir)
{
    std::printf("quality;case;filter;mode;window;n;r0;mtf_0.125;mtf_0.25;mtf_0.4;mtf50;g_min;aliasing;alias_px;alias_far;alias_far_px;spurious;snr_db\n");
    std::printf("curve;case;filter;mode;g;mtf\n");
    Image src( { 0, 0, N, N } );
    for (const Case& k : cases()) {
        const Star st = starOf(k);
        fillStar(src, st);
        const OfxRectI win = qualityWindow(k);
        const int W = win.x2 - win.x1;
        for (int fi = 0; fi < kQualityFilters; ++fi) {
            for (int mi = 0; mi < 5; ++mi) {
                Image out(win);
                render(in, k, kFilters[fi], kModes[mi], src, out);
                const Measures m = measure(k, st, out);
                std::printf("quality;%s;%s;%s;%d;%d;%.1f;%.4f;%.4f;%.4f;%.4f;%.3f;%.4f;%ld;%.4f;%ld;%.4f;%.2f\n", k.id, kFilterNames[fi], kModeNames[mi], W,
                            st.n, st.r0, m.mtf125, m.mtf25, m.mtf40, m.mtf50, m.gMin, m.aliasing, m.aliasPx, m.aliasFar, m.aliasFarPx, m.spurious, m.snr);
                for (size_t bi = 0; bi < m.curve.size(); ++bi) {
                    if ( !std::isnan(m.curve[bi]) && (binFreq( (int)bi ) <= 0.5 + 1e-9) ) {
                        std::printf("curve;%s;%s;%s;%.4f;%.4f\n", k.id, kFilterNames[fi], kModeNames[mi], binFreq( (int)bi ), m.curve[bi]);
                    }
                }
                if ( figdir && (fi == 0) ) {
                    std::string name = std::string(k.id) + "-" + kModeNames[mi];
                    for (char& ch : name) {
                        if ( !std::isalnum( (unsigned char)ch ) && (ch != '-') ) {
                            ch = '_';
                        }
                    }
                    writePGM(std::string(figdir) + "/" + name + ".pgm", out, 256);
                }
                std::fflush(stdout);
            }
        }
        std::fprintf(stderr, "%s done\n", k.id);
    }
}

void
speed(Instance& in,
      int rounds)
{
    Image src( { 0, 0, N, N } );
    // a generic picture: a few sinusoids across the band
    fill(src, { { 0.013, 0.007, 0.3, 0.2 }, { 0.11, -0.05, 1.1, 0.1 }, { 0.31, 0.23, 2.0, 0.05 }, { -0.42, 0.37, 0.7, 0.03 } });
    struct Job
    {
        const Case* k;
        OfxRectI win;
        const char* wname;
        int fi;
        std::vector<double> t[5];
    };
    const std::vector<Case> cs = cases();
    std::vector<Job> jobs;
    for (const Case& k : cs) {
        const OfxRectI full = { -256, -256, 256, 256 }, inside = insideWindow(k);
        for (int fi = 0; fi < kSpeedFilters; ++fi) {
            jobs.push_back( { &k, full, "512", fi, {} } );
            if (inside.x2 - inside.x1 < 512) {
                jobs.push_back( { &k, inside, "inside", fi, {} } );
            }
        }
    }
    for (int r = 0; r < rounds; ++r) {
        for (Job& j : jobs) {
            Image dst(j.win);
            for (int mi = 0; mi < 5; ++mi) {
                const int m = (mi + r) % 5; // the modes' order rotates every round
                const double t0 = now();
                render(in, *j.k, kFilters[j.fi], kModes[m], src, dst);
                j.t[m].push_back( (now() - t0) * 1e3 );
            }
        }
        std::fprintf(stderr, "round %d done, load %.2f\n", r + 1, load1());
    }
    std::printf("speed;case;filter;window;W;mode;median_ms;min_ms;max_ms;ns_per_px;rounds;load1\n");
    for (Job& j : jobs) {
        const int W = j.win.x2 - j.win.x1;
        for (int m = 0; m < 5; ++m) {
            std::vector<double> s = j.t[m];
            std::sort( s.begin(), s.end() );
            std::printf("speed;%s;%s;%s;%d;%s;%.3f;%.3f;%.3f;%.1f;%d;%.2f\n", j.k->id, kFilterNames[j.fi], j.wname, W, kModeNames[m],
                        s[s.size() / 2], s.front(), s.back(), s[s.size() / 2] * 1e6 / ( (double)W * W ), rounds, load1());
        }
    }
}
} // namespace

int
main(int argc,
     char** argv)
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    static OfxImageEffectSuiteV1 es = *OFX::Private::gEffectSuite;
    es.clipGetImage = clipGetImage;
    es.abort = neverAbort;
    es.clipGetRegionOfDefinition = clipGetRegionOfDefinition;
    OFX::Private::gEffectSuite = &es;
    Instance in;
    if ( (argc >= 2) && (std::strcmp(argv[1], "speed") == 0) ) {
        speed(in, argc >= 3 ? std::atoi(argv[2]) : 9);

        return 0;
    }
    if ( (argc >= 2) && (std::strcmp(argv[1], "quality") == 0) ) {
        quality(in, argc >= 3 ? argv[2] : NULL);

        return 0;
    }
    std::fprintf(stderr, "usage: filtering_table speed [rounds] | quality [figdir]\n");

    return 2;
}
