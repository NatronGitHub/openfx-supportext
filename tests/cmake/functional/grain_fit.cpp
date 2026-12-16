// functional_grain_fit: grain parameter fitting (ofxsGrainFit.h, the GRAINFIT component).
//
// The reference generator is SeGrain's model on ofxsNoise.h's noise: per channel k, the 2-octave fBm (lacunarity 2,
// gain 0.5) at R (x / sx_k, y / sy_k, z_k), with R the rotation by 45 degrees times the irregularity about Y and then
// X, z_k = frame + (1 + k) seed + irregularity / 2, mixed towards the Rec. 709 luminance, and added as
// v + n_c (v m_c + b_c). Its samples are strips of side x side pixels, one per source level (0.1, 0.25, 0.5, 1).
//
// What it checks:
// - accuracy: on 2 seeds, the irregularities 0.3, 0.6 and 1.3 (on strips of 512 pixels, the slowest: 1 seed, and 0.3
//   and 1.3), the mixes 0 and 0.4, the fine sizes (3.34, 2.94, 2.55) and (1.5, 2, 2.5), the coarse sizes (8, 12, 20)
//   and an anisotropic set ((2, 6, 12) along x, (4, 3, 6) along y), and strips of 512, 128 and 64 pixels, fit()
//   recovers the sizes, the mix, the intensities and the blacks within kAccuracy (set just above the largest errors
//   measured, per strip side and for the fine and the coarse sets), none below the limit; the largest errors per set
//   and the times are printed;
// - the limit: sizes 0.5, 0.8 and 1 pixel are below it, reported as the limit (where the field's lag-1
//   autocorrelation reaches its first zero, 1.0 to 1.25 pixels here), and their softness is gaussianSoftness() of the
//   measured lag-1 correlation, which is not positive here, so NaN; a size of 1.5 pixels is above it;
// - gaussianSoftness() inverts the lag-1 correlation of a Gaussian blur of white noise, exp(-1 / (4 s^2)), within
//   1e-12, is NaN at 0, 1 and outside, and on white noise blurred by a sampled Gaussian kernel (s = 1 and 2 pixels),
//   measured by measure(), gives s within 3 %;
// - one level: the black is fixed (at 0, or at FitOptions::fixedBlack) and the intensity fitted; a fixed mix and a
//   model without a mix are not fitted; a sample rendered at render scale 0.5 gives the sizes at scale 1;
// - without a source, the box mean of localMeanRadius gives the level and the sizes;
// - the pixels at MeasureOptions::minimum are left out; identical frames correlate at 1, and successive frames of
//   the aperiodic lattice hardly at all;
// - compare(): two seeds pass, a 10 % size change and a 10 % intensity change fail, and a different level count
//   fails;
// - a level without grain (a black strip) leaves the fit of the others unchanged;
// - pixels that aren't finite are left out, with a source and with a local mean, and a negative row stride gives
//   the same statistics;
// - the errors of measure(), planeStatsOfGrid() and fit() on wrong inputs.
// With --dump <directory>, it also writes the samples of the C++/numpy agreement test (parity/test_grainfit.py)
// and its own results on them, and checks nothing else.
//
// Prints one line per failed check (at most 30), and exits with 0 if all passed.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <iterator> // std::size
#include <limits>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "ofxsGrainFit.h"
#include "ofxsNoise.h"

namespace {
namespace GF = OFX::GrainFit;

int gChecks = 0;
int gFailures = 0;

void
check(bool ok,
      const std::string& what,
      double got = 0.,
      double expected = 0.)
{
    ++gChecks;
    if (!ok) {
        ++gFailures;
        if (gFailures <= 30) {
            std::printf("FAILED: %s (got %.9g, expected %.9g)\n", what.c_str(), got, expected);
        }
    }
}

constexpr double kPi = 3.14159265358979323846;

// The reference generator's parameters.
struct Params
{
    std::array<double, 3> sizeX{}, sizeY{}, intensity{ { 0.5, 0.55, 1. } }, black{ { 0.02, 0.01, 0. } };
    double mix = 0., irregularity = 0.6, seed = 134., frame = 0.;
    double minimum = -std::numeric_limits<double>::infinity();
    double renderScale = 1.;
};

const std::array<double, 4> kLevels = { 0.1, 0.25, 0.5, 1. };
const std::array<double, 3> kRec709 = { 0.2126, 0.7152, 0.0722 };

// The reference noise of channel k at the plane point (X, Y), in noise units.
double
field(const Params& p,
      int k,
      double X,
      double Y)
{
    const double a = p.irregularity * 45. * kPi / 180.;
    const double ca = std::cos(a), sa = std::sin(a);
    const double z = p.frame + (1 + k) * p.seed + p.irregularity / 2.;
    // Rx(-a) Ry(-a) (X, Y, z), as SeGrain's version 2
    const double x0 = X * ca - z * sa; // Ry(-a) (X, Y, z) = (x0, Y, z0)
    const double z0 = X * sa + z * ca;
    const double q[3] = { x0, Y * ca + z0 * sa, -Y * sa + z0 * ca };
    double n;
    OFX::Noise::fbm<3, 1>(q, &n, 2, 2., 0.5);

    return n;
}

GF::Model
model(const Params& p,
      bool hasMix = true)
{
    GF::Model m;
    for (int k = 0; k < 3; ++k) {
        m.planes[k] = GF::planeStats([&](double X, double Y) { return field(p, k, X, Y); });
    }
    m.hasMix = hasMix;

    return m;
}

// A sample of the reference generator: RGBA, one strip of side x side pixels per level (or the given levels), and
// its source.
struct Sample
{
    int width = 0, height = 0;
    std::vector<float> image, source;
};

// The samples of p at each of the mixes, from one evaluation of the noise fields.
std::vector<Sample>
renderMixes(const Params& p,
            int side,
            const std::vector<double>& mixes,
            const std::vector<double>& levels = std::vector<double>( kLevels.begin(), kLevels.end() ))
{
    std::vector<Sample> samples( mixes.size() );
    for (Sample& s : samples) {
        s.width = side;
        s.height = side * int( levels.size() );
        s.image.resize(std::size_t(s.width) * std::size_t(s.height) * 4);
        s.source.resize(s.image.size());
    }
    const double r = p.renderScale;
    for (int y = 0; y < side * int( levels.size() ); ++y) {
        const double v = levels[std::size_t(y / side)];
        for (int x = 0; x < side; ++x) {
            double f[3];
            for (int k = 0; k < 3; ++k) {
                f[k] = field(p, k, x / (r * p.sizeX[k]), y / (r * p.sizeY[k]));
            }
            const double l = kRec709[0] * f[0] + kRec709[1] * f[1] + kRec709[2] * f[2];
            const std::size_t i = (std::size_t(y) * std::size_t(side) + std::size_t(x)) * 4;
            for (std::size_t j = 0; j < mixes.size(); ++j) {
                float* out = &samples[j].image[i];
                float* src = &samples[j].source[i];
                for (int c = 0; c < 3; ++c) {
                    const double n = f[c] * (1. - mixes[j]) + l * mixes[j];
                    out[c] = float( std::max(p.minimum, v + n * (v * p.intensity[c] + p.black[c])) );
                    src[c] = float(v);
                }
                out[3] = src[3] = 1.f;
            }
        }
    }

    return samples;
}

Sample
render(const Params& p,
       int side,
       const std::vector<double>& levels = std::vector<double>( kLevels.begin(), kLevels.end() ))
{
    return renderMixes(p, side, { p.mix }, levels).front();
}

GF::SampleStats
measure(const Sample& s,
        const GF::MeasureOptions& options = GF::MeasureOptions(),
        bool withSource = true)
{
    const float* frames[1] = { s.image.data() };

    return GF::measure(frames, 1, withSource ? s.source.data() : nullptr, s.width, s.height, std::ptrdiff_t(s.width) * 4, 4, options);
}

double
seconds(std::chrono::steady_clock::time_point since)
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - since).count();
}

// The accuracy of fit() per strip side and grain size: the largest relative size error, mix error, relative intensity
// error and black error allowed (just above the largest measured on the cases of checkAccuracy, which it prints).
struct Bounds
{
    double size, mix, intensity, black;
};
struct Accuracy
{
    int side;
    Bounds fine, coarse; // the sets of sizes up to 3.34 pixels, and those up to 12 or 20
};
const Accuracy kAccuracy[] = {
    { 512, { 0.03, 0.003, 0.018, 0.002 }, { 0.036, 0.016, 0.04, 0.01 } },
    { 128, { 0.03, 0.006, 0.03, 0.007 }, { 0.125, 0.04, 0.11, 0.034 } },
    { 64, { 0.075, 0.021, 0.058, 0.011 }, { 0.26, 0.11, 0.22, 0.058 } },
};

void
checkAccuracy()
{
    const double irregularities[] = { 0.3, 0.6, 1.3 };
    const double seeds[] = { 134., 271. };
    struct Set
    {
        std::array<double, 3> x, y;
        bool coarse;
    };
    const Set sets[] = {
        { { { 3.34, 2.94, 2.55 } }, { { 3.34, 2.94, 2.55 } }, false },
        { { { 8., 12., 20. } }, { { 8., 12., 20. } }, true },
        { { { 1.5, 2., 2.5 } }, { { 1.5, 2., 2.5 } }, false },
        { { { 2., 6., 12. } }, { { 4., 3., 6. } }, true },
    };
    // the models, once per irregularity and seed
    std::vector<GF::Model> models;
    for (double seed : seeds) {
        for (double irr : irregularities) {
            Params p;
            p.irregularity = irr;
            p.seed = seed;
            models.push_back( model(p) );
        }
    }
    for (const Accuracy& acc : kAccuracy) {
        double worstSet[4][4] = {}; // per size set: size, mix, intensity, black
        double measureTime = 0., fitTime = 0.;
        int cases = 0;
        for (std::size_t si = 0; si < std::size(seeds); ++si) {
            const double seed = seeds[si];
            for (std::size_t ii = 0; ii < std::size(irregularities); ++ii) {
                const double irr = irregularities[ii];
                if ( acc.side == 512 && (si > 0 || irr == 0.6) ) {
                    continue; // on the slowest strips, one seed and the ends of the range of irregularities
                }
                const GF::Model& m = models[si * std::size(irregularities) + ii];
                Params p;
                p.irregularity = irr;
                p.seed = seed;
                const std::vector<double> mixes = { 0., 0.4 };
                for (std::size_t i = 0; i < std::size(sets); ++i) {
                    const Set& set = sets[i];
                    const Bounds& bound = set.coarse ? acc.coarse : acc.fine;
                    p.sizeX = set.x;
                    p.sizeY = set.y;
                    const std::vector<Sample> samples = renderMixes(p, acc.side, mixes);
                    for (std::size_t j = 0; j < mixes.size(); ++j) {
                        const double mix = mixes[j];
                        const Sample& s = samples[j];
                        GF::MeasureOptions options;
                        options.maxLag = std::min(64, acc.side / 4); // at most 3 times the largest size (a quarter of the side by default)
                        auto t = std::chrono::steady_clock::now();
                        const GF::SampleStats stats = measure(s, options);
                        measureTime += seconds(t);
                        t = std::chrono::steady_clock::now();
                        const GF::Fit f = GF::fit(stats, m);
                        fitTime += seconds(t);
                        ++cases;
                        char where[320];
                        std::snprintf(where, sizeof(where), "side %d, seed %g, irregularity %g, mix %g, sizes x (%g, %g, %g) y (%g, %g, %g)",
                                      acc.side, seed, irr, mix, set.x[0], set.x[1], set.x[2], set.y[0], set.y[1], set.y[2]);
                        check(f.residual < 0.05, std::string(where) + ": residual", f.residual, 0.05);
                        double* worst = worstSet[i];
                        for (int k = 0; k < 3; ++k) {
                            const double ex = std::fabs(f.sizeX[k] / set.x[k] - 1.), ey = std::fabs(f.sizeY[k] / set.y[k] - 1.);
                            const double ei = std::fabs(f.intensity[k] / p.intensity[k] - 1.), eb = std::fabs(f.black[k] - p.black[k]);
                            worst[0] = std::max( { worst[0], ex, ey } );
                            worst[2] = std::max(worst[2], ei);
                            worst[3] = std::max(worst[3], eb);
                            check(ex <= bound.size, std::string(where) + ": size x of channel " + std::to_string(k), f.sizeX[k], set.x[k]);
                            check(ey <= bound.size, std::string(where) + ": size y of channel " + std::to_string(k), f.sizeY[k], set.y[k]);
                            check(ei <= bound.intensity, std::string(where) + ": intensity of channel " + std::to_string(k), f.intensity[k], p.intensity[k]);
                            check(eb <= bound.black, std::string(where) + ": black of channel " + std::to_string(k), f.black[k], p.black[k]);
                            check(!f.belowLimit[k], std::string(where) + ": not below the limit, channel " + std::to_string(k));
                        }
                        worst[1] = std::max(worst[1], std::fabs(f.mix - mix));
                        check(std::fabs(f.mix - mix) <= bound.mix, std::string(where) + ": mix", f.mix, mix);
                        check(!f.mixFixed && !f.blackFixed, std::string(where) + ": mix and black fitted");
                    }
                }
            }
        }
        std::printf("side %d (%d levels of %d x %d pixels), %d cases: mean times: measure %.0f ms, fit %.1f ms; largest errors:\n", acc.side,
                    int( kLevels.size() ), acc.side, acc.side, cases, 1e3 * measureTime / cases, 1e3 * fitTime / cases);
        for (std::size_t i = 0; i < std::size(sets); ++i) {
            std::printf("  %s sizes x (%g, %g, %g) y (%g, %g, %g): size %.4f, mix %.4f, intensity %.4f, black %.4f\n", sets[i].coarse ? "coarse" : "fine",
                        sets[i].x[0], sets[i].x[1], sets[i].x[2], sets[i].y[0], sets[i].y[1], sets[i].y[2], worstSet[i][0], worstSet[i][1],
                        worstSet[i][2], worstSet[i][3]);
        }
    }
}

std::int64_t
pixelCount(const GF::SampleStats& stats)
{
    std::int64_t n = 0;
    for (const GF::LevelStats& l : stats.levels) {
        n += l.pixelCount;
    }

    return n;
}

// The lag-1 autocorrelation of channel c, along x and y, pooled as fit() does (every level has grain here).
double
pooledLag1(const GF::SampleStats& stats,
           int c)
{
    double x = 0., y = 0., weight = 0.;
    for (const GF::LevelStats& s : stats.levels) {
        x += double(s.pixelCount) * (s.acovX[c][0] / (s.sigma[c] * s.sigma[c]));
        y += double(s.pixelCount) * (s.acovY[c][0] / (s.sigma[c] * s.sigma[c]));
        weight += double(s.pixelCount);
    }

    return 0.5 * (x / weight + y / weight);
}

void
checkLimit()
{
    Params p;
    const GF::Model m = model(p);
    for (double size : { 0.5, 0.8, 1. }) {
        p.sizeX = p.sizeY = { { size, size, size } };
        const GF::SampleStats stats = measure( render(p, 256) );
        const GF::Fit f = GF::fit(stats, m);
        for (int k = 0; k < 3; ++k) {
            const std::string where = "size " + std::to_string(size) + ", channel " + std::to_string(k);
            check(f.belowLimit[k], where + ": below the limit");
            // the limit: where the one-pixel lag reaches the first zero of the field's autocorrelation
            check(f.sizeX[k] > 1.0 && f.sizeX[k] < 1.3 && f.sizeY[k] > 1.0 && f.sizeY[k] < 1.3, where + ": the size is the limit",
                  f.sizeX[k], 1.15);
            const double lag1 = pooledLag1(stats, k);
            const double softness = GF::gaussianSoftness(lag1);
            check( (std::isnan(softness) && std::isnan(f.softness[k])) || f.softness[k] == softness, where + ": softness",
                   f.softness[k], softness );
            check(lag1 < 0.01, where + ": lag-1 correlation not positive (within the noise)", lag1, 0.);
        }
    }
    p.sizeX = p.sizeY = { { 1.5, 1.5, 1.5 } };
    const GF::Fit f = GF::fit(measure( render(p, 256) ), m);
    for (int k = 0; k < 3; ++k) {
        check(!f.belowLimit[k] && std::isnan(f.softness[k]), "size 1.5: above the limit, channel " + std::to_string(k), f.sizeX[k], 1.5);
    }
}

void
checkSoftness()
{
    for (double s : { 0.25, 0.5, 1., 2., 5. }) {
        const double lag1 = std::exp( -1. / (4. * s * s) );
        check(std::fabs(GF::gaussianSoftness(lag1) - s) <= 1e-12 * s, "gaussianSoftness of the Gaussian's lag-1 correlation", GF::gaussianSoftness(lag1), s);
    }
    for (double lag1 : { 0., 1., -0.2, 1.5, std::numeric_limits<double>::quiet_NaN() }) {
        check(std::isnan( GF::gaussianSoftness(lag1) ), "gaussianSoftness is NaN outside (0, 1)", GF::gaussianSoftness(lag1));
    }
    // white noise blurred by a sampled Gaussian kernel, measured
    std::mt19937 rng(42);
    std::normal_distribution<double> normal;
    const int n = 256, pad = 16;
    for (double s : { 1., 2. }) {
        std::vector<double> kernel;
        double sum = 0.;
        for (int i = -pad; i <= pad; ++i) {
            kernel.push_back( std::exp( -i * i / (2. * s * s) ) );
            sum += kernel.back();
        }
        for (double& v : kernel) {
            v /= sum;
        }
        const int m = n + 2 * pad;
        std::vector<double> white(std::size_t(m) * std::size_t(m) * 3), rows(white.size(), 0.);
        for (double& v : white) {
            v = normal(rng);
        }
        for (int y = 0; y < m; ++y) {
            for (int x = pad; x < m - pad; ++x) {
                for (int c = 0; c < 3; ++c) {
                    double v = 0.;
                    for (int i = -pad; i <= pad; ++i) {
                        v += kernel[std::size_t(i + pad)] * white[(std::size_t(y) * std::size_t(m) + std::size_t(x + i)) * 3 + std::size_t(c)];
                    }
                    rows[(std::size_t(y) * std::size_t(m) + std::size_t(x)) * 3 + std::size_t(c)] = v;
                }
            }
        }
        std::vector<float> image(std::size_t(n) * std::size_t(n) * 3), source(image.size(), 0.5f);
        for (int y = 0; y < n; ++y) {
            for (int x = 0; x < n; ++x) {
                for (int c = 0; c < 3; ++c) {
                    double v = 0.;
                    for (int i = -pad; i <= pad; ++i) {
                        v += kernel[std::size_t(i + pad)] * rows[(std::size_t(y + pad + i) * std::size_t(m) + std::size_t(x + pad)) * 3 + std::size_t(c)];
                    }
                    image[(std::size_t(y) * std::size_t(n) + std::size_t(x)) * 3 + std::size_t(c)] = float(0.5 + 0.1 * v);
                }
            }
        }
        const float* frames[1] = { image.data() };
        const GF::SampleStats stats = GF::measure(frames, 1, source.data(), n, n, n * 3, 3, GF::MeasureOptions());
        for (int c = 0; c < 3; ++c) {
            const double got = GF::gaussianSoftness( pooledLag1(stats, c) );
            check(std::fabs(got / s - 1.) <= 0.03, "the softness of white noise blurred by a Gaussian of " + std::to_string(s) + " pixels", got, s);
        }
    }
}

void
checkOptions()
{
    Params p;
    p.sizeX = p.sizeY = { { 3.34, 2.94, 2.55 } };
    p.black = { { 0., 0., 0. } };
    const GF::Model m = model(p);
    // one level: the black is fixed
    {
        const GF::SampleStats stats = measure( render(p, 256, { 0.5 }) );
        check(stats.levels.size() == 1, "one level", double( stats.levels.size() ), 1.);
        GF::Fit f = GF::fit(stats, m);
        check(f.blackFixed && f.black[0] == 0. && f.black[2] == 0., "one level: black fixed at 0");
        for (int k = 0; k < 3; ++k) {
            check(std::fabs(f.intensity[k] / p.intensity[k] - 1.) < 0.1, "one level: intensity", f.intensity[k], p.intensity[k]);
        }
        GF::FitOptions options;
        options.fixedBlack = 0.01;
        f = GF::fit(stats, m, options);
        check(f.blackFixed && f.black[1] == 0.01, "one level: black fixed at fixedBlack", f.black[1], 0.01);
        // a fixed mix, and a model without a mix
        options = GF::FitOptions();
        options.fixedMix = 0.25;
        f = GF::fit(stats, m, options);
        check(f.mixFixed && f.mix == 0.25, "fixedMix", f.mix, 0.25);
        GF::Model noMix = m;
        noMix.hasMix = false;
        f = GF::fit(stats, noMix, options);
        check(f.mixFixed && f.mix == 0., "a model without a mix", f.mix, 0.);
        check(f.skew[0] == stats.levels[0].skew[0], "the skew is the measured one", f.skew[0], stats.levels[0].skew[0]);
    }
    // render scale 0.5: the sizes at scale 1
    {
        Params half = p;
        half.renderScale = 0.5;
        GF::FitOptions options;
        options.renderScale = { 0.5, 0.5 };
        const GF::Fit f = GF::fit(measure( render(half, 256) ), m, options);
        for (int k = 0; k < 3; ++k) {
            check(std::fabs(f.sizeX[k] / p.sizeX[k] - 1.) < 0.1 && std::fabs(f.sizeY[k] / p.sizeY[k] - 1.) < 0.1, "render scale 0.5: size at scale 1",
                  f.sizeX[k], p.sizeX[k]);
        }
    }
    // without a source: the box mean, on one flat level (the box mean across the edge of two levels would add their
    // step to the grain), in one bin
    {
        GF::MeasureOptions options;
        options.localMeanRadius = 16;
        options.levelBins = 1;
        const GF::SampleStats stats = measure(render(p, 256, { 0.5 }), options, false);
        check(stats.levels.size() == 1 && std::fabs(stats.levels[0].level[0] - 0.5) < 0.002, "local mean: the level",
              stats.levels.empty() ? 0. : stats.levels[0].level[0], 0.5);
        const GF::Fit f = GF::fit(stats, m);
        for (int k = 0; k < 3; ++k) {
            check(std::fabs(f.sizeX[k] / p.sizeX[k] - 1.) < 0.1 && std::fabs(f.sizeY[k] / p.sizeY[k] - 1.) < 0.1, "local mean: size", f.sizeX[k], p.sizeX[k]);
            check(std::fabs(f.intensity[k] / p.intensity[k] - 1.) < 0.15, "local mean: intensity", f.intensity[k], p.intensity[k]);
        }
    }
    // the minimum clamp: the clamped pixels are left out
    {
        Params clamped = p;
        clamped.minimum = 0.08;
        const Sample s = render(clamped, 128);
        GF::MeasureOptions options;
        options.minimum = { 0.08, 0.08, 0.08 };
        const GF::SampleStats stats = measure(s, options);
        std::int64_t measured = 0, expected = 0;
        for (const GF::LevelStats& l : stats.levels) {
            measured += l.pixelCount;
        }
        for (std::size_t i = 0; i < s.image.size(); i += 4) {
            expected += (s.image[i] > 0.08f && s.image[i + 1] > 0.08f && s.image[i + 2] > 0.08f) ? 1 : 0;
        }
        check(measured == expected && expected < 4 * 128 * 128, "minimum: the clamped pixels are left out", double(measured), double(expected));
    }
    // frames: identical frames correlate at 1, successive frames of the aperiodic lattice hardly at all
    {
        const Sample a = render(p, 128);
        Params next = p;
        next.frame = 1.;
        const Sample b = render(next, 128);
        GF::MeasureOptions options;
        options.frameLags = { 1, 2, 5 };
        const float* same[2] = { a.image.data(), a.image.data() };
        GF::SampleStats stats = GF::measure(same, 2, a.source.data(), a.width, a.height, std::ptrdiff_t(a.width) * 4, 4, options);
        check(std::fabs(stats.levels[0].frameCorr[1][0] - 1.) < 1e-12, "identical frames correlate at 1", stats.levels[0].frameCorr[1][0], 1.);
        check(std::isnan(stats.levels[0].frameCorr[1][1]) && std::isnan(stats.levels[0].frameCorr[1][2]), "frame lags past the frames are NaN");
        const float* successive[2] = { a.image.data(), b.image.data() };
        stats = GF::measure(successive, 2, a.source.data(), a.width, a.height, std::ptrdiff_t(a.width) * 4, 4, options);
        for (const GF::LevelStats& l : stats.levels) {
            for (int c = 0; c < 3; ++c) {
                check(std::fabs(l.frameCorr[c][0]) < 0.1, "successive frames hardly correlate", l.frameCorr[c][0], 0.);
            }
        }
        check(stats.levels[0].pixelCount == 2 * 128 * 128, "the pixels of every frame are counted", double(stats.levels[0].pixelCount), 2. * 128 * 128);
    }
}

// A level without grain (a black strip, with a black of 0) weighs nothing in the mix and the autocorrelations, and
// counts as an amplitude of 0 in the line fit.
void
checkNoGrainLevel()
{
    Params p;
    p.sizeX = p.sizeY = { { 3.34, 2.94, 2.55 } };
    p.black = { { 0., 0., 0. } };
    p.mix = 0.4;
    const GF::Model m = model(p);
    const GF::SampleStats stats = measure( render(p, 128, { 0., 0.25, 0.5, 1. }) );
    check(stats.levels.size() == 4 && stats.levels[0].sigma[0] == 0. && stats.levels[0].sigma[2] == 0., "no grain: the black strip has none",
          stats.levels.empty() ? -1. : stats.levels[0].sigma[0], 0.);
    const GF::Fit f = GF::fit(stats, m);
    check(std::fabs(f.mix - p.mix) <= 0.05, "no grain: the mix", f.mix, p.mix);
    for (int k = 0; k < 3; ++k) {
        check(!f.belowLimit[k] && std::fabs(f.sizeX[k] / p.sizeX[k] - 1.) <= 0.1 && std::fabs(f.sizeY[k] / p.sizeY[k] - 1.) <= 0.1,
              "no grain: the size of channel " + std::to_string(k), f.sizeX[k], p.sizeX[k]);
        check(std::fabs(f.intensity[k] / p.intensity[k] - 1.) <= 0.1 && std::fabs(f.black[k]) <= 0.02, "no grain: the intensity and black of channel "
              + std::to_string(k), f.intensity[k], p.intensity[k]);
        check(std::isfinite(f.skew[k]) && std::isfinite(f.residual) && f.residual < 0.05, "no grain: finite skew and residual", f.residual);
    }
}

// Pixels that aren't finite are left out, and the box mean is that of the finite values; an image stored bottom-up
// (a negative row stride) gives the same statistics.
void
checkNonFinite()
{
    Params p;
    p.sizeX = p.sizeY = { { 3.34, 2.94, 2.55 } };
    Sample s = render(p, 64, { 0.5 });
    s.image[(std::size_t(20) * std::size_t(s.width) + 30) * 4] = std::numeric_limits<float>::quiet_NaN();
    s.image[(std::size_t(40) * std::size_t(s.width) + 10) * 4 + 1] = std::numeric_limits<float>::infinity();
    const std::int64_t all = std::int64_t(s.width) * s.height;
    auto finite = [](const GF::SampleStats& stats) {
        bool ok = !stats.levels.empty();
        for (const GF::LevelStats& l : stats.levels) {
            for (int c = 0; c < 3; ++c) {
                ok = ok && std::isfinite(l.sigma[c]) && std::isfinite(l.skew[c]) && std::isfinite(l.level[c]) && std::isfinite(l.acovX[c][0]);
            }
        }

        return ok;
    };
    GF::SampleStats stats = measure(s);
    check(finite(stats) && pixelCount(stats) == all - 2, "non-finite pixels: left out, with a source", double( pixelCount(stats) ), double(all - 2));
    GF::MeasureOptions options;
    options.localMeanRadius = 4;
    options.levelBins = 1;
    stats = measure(s, options, false);
    check(finite(stats) && pixelCount(stats) == all - 2, "non-finite pixels: left out, with a local mean", double( pixelCount(stats) ),
          double(all - 2));
    // bottom-up
    const GF::SampleStats topDown = measure(s, options, false);
    std::vector<float> flipped( s.image.size() );
    const std::size_t row = std::size_t(s.width) * 4;
    for (int y = 0; y < s.height; ++y) {
        std::copy_n(&s.image[std::size_t(y) * row], row, &flipped[std::size_t(s.height - 1 - y) * row]);
    }
    const float* frames[1] = { &flipped[std::size_t(s.height - 1) * row] };
    const GF::SampleStats bottomUp = GF::measure(frames, 1, nullptr, s.width, s.height, -std::ptrdiff_t(row), 4, options);
    check(bottomUp.levels.size() == 1 && bottomUp.levels[0].sigma == topDown.levels[0].sigma && bottomUp.levels[0].acovY[1] == topDown.levels[0].acovY[1],
          "a negative row stride gives the same statistics");
}

void
checkCompare()
{
    Params p;
    p.sizeX = p.sizeY = { { 3.34, 2.94, 2.55 } };
    const GF::SampleStats expected = measure( render(p, 256) );
    for (double seed : { 271., 389., 512. }) {
        Params other = p;
        other.seed = seed;
        const GF::Comparison c = GF::compare( expected, measure( render(other, 256) ) );
        check(c.pass, "compare: another seed passes (" + std::to_string(seed) + ")" + (c.failures.empty() ? std::string() : ": " + c.failures.front()));
    }
    Params larger = p;
    for (double& s : larger.sizeX) {
        s *= 1.1;
    }
    larger.sizeY = larger.sizeX;
    larger.seed = 271.;
    check(!GF::compare( expected, measure( render(larger, 256) ) ).pass, "compare: a 10 % size change fails");
    Params stronger = p;
    for (double& i : stronger.intensity) {
        i *= 1.1;
    }
    stronger.seed = 271.;
    check(!GF::compare( expected, measure( render(stronger, 256) ) ).pass, "compare: a 10 % intensity change fails");
    const GF::Comparison c = GF::compare( expected, measure( render(p, 256, { 0.5 }) ) );
    check(!c.pass && c.failures.size() == 1, "compare: another level count fails");
}

void
checkErrors()
{
    const std::vector<float> image(4 * 4 * 4, 0.5f);
    const float* frames[1] = { image.data() };
    auto throws = [](auto f) {
        try {
            f();
        } catch (const std::invalid_argument&) {
            return true;
        }

        return false;
    };
    check(throws([&] { GF::measure(frames, 1, nullptr, 4, 4, 16, 4, GF::MeasureOptions()); }), "measure without a source or a local mean throws");
    check(throws([&] { GF::measure(frames, 1, image.data(), 4, 4, 16, 2, GF::MeasureOptions()); }), "measure with 2 components throws");
    check(throws([&] { GF::measure(frames, 0, image.data(), 4, 4, 16, 4, GF::MeasureOptions()); }), "measure without a frame throws");
    check(throws([&] { GF::measure(frames, 1, image.data(), 4, 4, -15, 4, GF::MeasureOptions()); }), "measure with short rows throws");
    check(throws([&] { GF::fit(GF::SampleStats(), GF::Model()); }), "fit without a level throws");
    check(throws([] { GF::planeStatsOfGrid(std::vector<double>(16, 0.25), 4, 0.25); }), "planeStatsOfGrid of a constant noise throws");
    // a valid sample and model, then invalid fit options
    Params p;
    p.sizeX = p.sizeY = { { 3., 3., 3. } };
    const GF::SampleStats stats = measure( render(p, 64, { 0.5 }) );
    GF::Model m;
    for (int k = 0; k < 3; ++k) {
        m.planes[k] = GF::planeStats([&](double X, double Y) { return field(p, k, X, Y); }, 256);
    }
    check(!throws([&] { GF::fit(stats, m); }), "fit of a valid sample doesn't throw");
    for (double scale : { 0., -1., std::numeric_limits<double>::quiet_NaN() }) {
        GF::FitOptions options;
        options.renderScale = { 1., scale };
        check(throws([&] { GF::fit(stats, m, options); }), "fit with a render scale of " + std::to_string(scale) + " throws");
    }
    for (double mix : { 1., -1.5 }) {
        GF::FitOptions options;
        options.fixedMix = mix;
        check(throws([&] { GF::fit(stats, m, options); }), "fit with a fixed mix of " + std::to_string(mix) + " throws");
    }
}

// --dump: the samples of parity/test_grainfit.py, and the C++ results on them.
void
writeArray(std::FILE* out,
           const char* name,
           const std::vector<double>& v,
           bool comma = true)
{
    std::fprintf(out, "\"%s\": [", name);
    for (std::size_t i = 0; i < v.size(); ++i) {
        if ( std::isnan(v[i]) ) {
            std::fprintf(out, "%sNaN", i ? ", " : ""); // (Python's json reads NaN)
        } else {
            std::fprintf(out, "%s%.17g", i ? ", " : "", v[i]);
        }
    }
    std::fprintf(out, "]%s\n", comma ? "," : "");
}

void
writeStats(std::FILE* out,
           const char* name,
           const GF::SampleStats& stats)
{
    std::fprintf(out, "\"%s\": [\n", name);
    for (std::size_t l = 0; l < stats.levels.size(); ++l) {
        const GF::LevelStats& s = stats.levels[l];
        std::fprintf(out, "{\"pixel_count\": %lld,\n", static_cast<long long>(s.pixelCount));
        writeArray( out, "level", std::vector<double>( s.level.begin(), s.level.end() ) );
        writeArray( out, "sigma", std::vector<double>( s.sigma.begin(), s.sigma.end() ) );
        writeArray( out, "skew", std::vector<double>( s.skew.begin(), s.skew.end() ) );
        std::vector<double> corr, ax, ay, fc;
        for (int c = 0; c < 3; ++c) {
            corr.insert( corr.end(), s.corr[c].begin(), s.corr[c].end() );
            ax.insert( ax.end(), s.acovX[c].begin(), s.acovX[c].end() );
            ay.insert( ay.end(), s.acovY[c].begin(), s.acovY[c].end() );
            fc.insert( fc.end(), s.frameCorr[c].begin(), s.frameCorr[c].end() );
        }
        writeArray(out, "corr", corr);
        writeArray(out, "acov_x", ax);
        writeArray(out, "acov_y", ay);
        writeArray(out, "frame_corr", fc, false);
        std::fprintf(out, "}%s\n", (l + 1 < stats.levels.size()) ? "," : "");
    }
    std::fprintf(out, "],\n");
}

bool
dump(const std::string& directory)
{
    struct Case
    {
        const char* name;
        Params p;
        int side;
        bool withSource;
        int frames;
        std::vector<double> levels = std::vector<double>( kLevels.begin(), kLevels.end() );
        bool nanPixel = false;
    };
    std::vector<Case> cases;
    Params p;
    p.sizeX = p.sizeY = { { 3.34, 2.94, 2.55 } };
    cases.push_back( { "presets", p, 128, true, 1 } );
    p.mix = 0.4;
    p.irregularity = 1.3;
    p.sizeX = { { 2., 6., 12. } };
    p.sizeY = { { 4., 3., 6. } };
    cases.push_back( { "anisotropic_mix", p, 128, true, 1 } );
    p = Params();
    p.sizeX = p.sizeY = { { 0.5, 0.8, 1. } };
    cases.push_back( { "below_limit", p, 128, true, 1 } );
    p = Params();
    p.sizeX = p.sizeY = { { 2.5, 2.5, 2.5 } };
    cases.push_back( { "local_mean_frames", p, 64, false, 2 } );
    // a black strip without grain, and a NaN pixel
    p = Params();
    p.sizeX = p.sizeY = { { 3.34, 2.94, 2.55 } };
    p.black = { { 0., 0., 0. } };
    p.mix = 0.4;
    cases.push_back( { "no_grain_nan", p, 64, true, 1, { 0., 0.25, 0.5, 1. }, true } );
    std::FILE* index = std::fopen( (directory + "/cases.txt").c_str(), "w" );
    if (!index) {
        std::printf("cannot write in %s\n", directory.c_str());

        return false;
    }
    GF::SampleStats first;
    for (const Case& c : cases) {
        std::vector<Sample> samples;
        for (int f = 0; f < c.frames; ++f) {
            Params q = c.p;
            q.frame = f;
            samples.push_back( render(q, c.side, c.levels) );
        }
        if (c.nanPixel) {
            samples.front().image[(std::size_t(100) * std::size_t(c.side) + 20) * 4 + 1] = std::numeric_limits<float>::quiet_NaN();
        }
        const Sample& s = samples.front();
        GF::MeasureOptions options;
        if (!c.withSource) {
            options.localMeanRadius = 8;
            options.frameLags = { 1 };
        }
        std::vector<const float*> frames;
        for (const Sample& f : samples) {
            frames.push_back( f.image.data() );
        }
        const GF::SampleStats stats = GF::measure(frames.data(), c.frames, c.withSource ? s.source.data() : nullptr, s.width, s.height,
                                                  std::ptrdiff_t(s.width) * 4, 4, options);
        const GF::Model m = model(c.p);
        const GF::Fit f = GF::fit(stats, m);
        if ( first.levels.empty() ) {
            first = stats;
        }
        const GF::Comparison cmp = GF::compare(first, stats);
        // the frames, then the source: float32 RGBA, row by row
        const std::string base = directory + "/" + c.name;
        std::FILE* raw = std::fopen( (base + ".f32").c_str(), "wb" );
        for (const Sample& g : samples) {
            std::fwrite(g.image.data(), sizeof(float), g.image.size(), raw);
        }
        std::fwrite(s.source.data(), sizeof(float), s.source.size(), raw);
        std::fclose(raw);
        std::FILE* out = std::fopen( (base + ".json").c_str(), "w" );
        std::fprintf(out, "{\"width\": %d, \"height\": %d, \"frames\": %d, \"with_source\": %s, \"local_mean_radius\": %d,\n",
                     s.width, s.height, c.frames, c.withSource ? "true" : "false", options.localMeanRadius);
        std::fprintf(out, "\"frame_lags\": [%s], \"irregularity\": %.17g, \"seed\": %.17g,\n", c.withSource ? "" : "1", c.p.irregularity, c.p.seed);
        for (int k = 0; k < 3; ++k) {
            const std::string pre = "plane" + std::to_string(k) + "_";
            std::fprintf(out, "\"%svariance\": %.17g,\n", pre.c_str(), m.planes[k].variance);
            writeArray(out, (pre + "rho_x").c_str(), m.planes[k].rhoX);
            writeArray(out, (pre + "rho_y").c_str(), m.planes[k].rhoY);
        }
        writeStats(out, "levels", stats);
        writeArray( out, "size_x", std::vector<double>( f.sizeX.begin(), f.sizeX.end() ) );
        writeArray( out, "size_y", std::vector<double>( f.sizeY.begin(), f.sizeY.end() ) );
        writeArray( out, "below_limit", { double(f.belowLimit[0]), double(f.belowLimit[1]), double(f.belowLimit[2]) } );
        writeArray( out, "softness", std::vector<double>( f.softness.begin(), f.softness.end() ) );
        writeArray( out, "intensity", std::vector<double>( f.intensity.begin(), f.intensity.end() ) );
        writeArray( out, "black", std::vector<double>( f.black.begin(), f.black.end() ) );
        writeArray( out, "skew", std::vector<double>( f.skew.begin(), f.skew.end() ) );
        std::fprintf(out, "\"mix\": %.17g, \"mix_fixed\": %s, \"black_fixed\": %s, \"residual\": %.17g,\n", f.mix,
                     f.mixFixed ? "true" : "false", f.blackFixed ? "true" : "false", f.residual);
        std::fprintf(out, "\"compare_first\": {\"pass\": %s, \"failures\": %zu}}\n", cmp.pass ? "true" : "false", cmp.failures.size());
        std::fclose(out);
        std::fprintf(index, "%s\n", c.name);
    }
    std::fclose(index);

    return true;
}
} // namespace

int
main(int argc,
     char** argv)
{
    if (argc == 3 && std::strcmp(argv[1], "--dump") == 0) {
        return dump(argv[2]) ? 0 : 1;
    }
    const auto start = std::chrono::steady_clock::now();
    checkSoftness();
    checkErrors();
    checkLimit();
    checkOptions();
    checkNoGrainLevel();
    checkNonFinite();
    checkCompare();
    checkAccuracy();
    std::printf("%d checks, %d failed, %.1f s\n", gChecks, gFailures, seconds(start));

    return gFailures ? 1 : 0;
}
