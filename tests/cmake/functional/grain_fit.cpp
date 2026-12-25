// functional_grain_fit: grain parameter fitting (ofxsGrainFit.h, the GRAINFIT component).
//
// The reference generator is SeGrain's model on ofxsNoise.h's noise: per channel k, the 2-octave fBm (lacunarity 2,
// gain 0.5) at R (x / sx_k, y / sy_k, z_k), with R the rotation by 45 degrees times the irregularity about Y and then
// X, z_k = frame + (1 + k) seed + irregularity / 2, mixed towards the Rec. 709 luminance, and added as
// v + n_c (v m_c + b_c), its fields optionally blurred. Its samples are strips of side x side pixels, one per source
// level (0.1, 0.25, 0.5, 1).
//
// What it checks:
// - accuracy: on 2 seeds, the irregularities 0.3, 0.6 and 1.3 (on strips of 512 pixels, the slowest: 1 seed, and 0.3
//   and 1.3), the mixes 0 and 0.4, the fine sizes (3.34, 2.94, 2.55) and (1.5, 2, 2.5), the coarse sizes (8, 12, 20)
//   and an anisotropic set ((2, 6, 12) along x, (4, 3, 6) along y), and strips of 512, 128 and 64 pixels, fit()
//   recovers the sizes, the mix, the intensities and the blacks within kAccuracy (set just above the largest errors
//   measured, per strip side and for the fine and the coarse sets), none past a limit; the largest errors per set
//   and the times are printed;
// - no blur: on unblurred grain, the blur is neither identified nor ambiguous (Fit::blurIdentified, blurAmbiguous),
//   on every set, mix and strip side; the largest evidence is printed;
// - the limit: sizes 0.5, 0.8 and 1 pixel are below it, reported as the limit (where the field's lag-1
//   autocorrelation reaches its first zero, 1.0 to 1.25 pixels here), without a blur, and their measured lag-1
//   correlation is not positive; a size of 1.5 pixels is above it;
// - the blur: on grain blurred by a sampled Gaussian kernel (Params::blur), on strips of 512, 128 and 64 pixels, the
//   irregularities 0.3 and 1.3 and 1 or 2 seeds, the mixes 0 and 0.4, blurs of 0.5 to 2 pixels of grain of 0.5 to 8
//   pixels are identified within kBlurAccuracy, with the sizes (unchecked for 0.5 pixel, below the limit), the
//   intensities and the blacks of the generator before the blur; a blur of 0.5 pixel of grain of 8 on 128 pixels, and
//   of 1 pixel on 64, is not (the sizes are those of the unblurred fit); the largest errors and the smallest evidence
//   of an identified blur are printed; with FitOptions::identifyBlur false, a blur is neither identified nor
//   ambiguous, its evidence is the same, the sizes are no finer where it was identified, and the fit is the same
//   where it wasn't;
// - the round trip under a blur: the generator at the fitted parameters and blur, on another seed, matches the
//   blurred sample (compare(): at most 2 of its 792 statistics out of tolerance; the generator's own parameters on
//   that seed give 0), at the irregularities 0.3 and 0.6, for blurs within the lookup and past its top, where the
//   blur is not identified;
// - one level: the black of every channel is fixed (at 0, or at FitOptions::fixedBlack) and the intensity fitted; a
//   fixed mix and a model without a mix are not fitted; a sample rendered at render scale 0.5 gives the sizes at scale 1;
// - without a source, the box mean of localMeanRadius gives the level and the sizes;
// - the pixels at MeasureOptions::minimum are left out; identical frames correlate at 1, and successive frames of
//   the aperiodic lattice hardly at all;
// - snapped edges: measure()'s bins, whose edges are snapped to its cells of the level value, against the exact edges
//   of SxGrainMeasureRef::measure(), on the 4 strips and on 16 random levels over 1 and 3 drifting frames, with a
//   source and with a local mean, and on two clean ramps of 128 x 128 with a source (0.15 to 0.6 and 0.3 to 0.45), at
//   the irregularity 0.3 with the mix 0.4 and 1.3 with 0: the same flags and bin counts, and the fit's sizes,
//   intensities, blacks and mix within kSnap (the same bins; bins moved; bins moved on the strips' edges, which the
//   box mean contaminates; whole ramp columns moved across a snapped edge), set just above the largest changes
//   measured, which are printed;
// - compare(): two seeds pass, a 10 % size change and a 10 % intensity change fail, and a different level count
//   fails;
// - a level without grain (a black strip) leaves the fit of the others unchanged;
// - a channel without grain at any level (green) beside two with grain, under a mix of 0.3, on strips of 256 pixels:
//   with FitOptions::noGrainSize, the mix within 0.01 and the other sizes within 1.5 % (before the fix, which took
//   that channel's correlations as measured zeros: the mix 0.04, the blue sizes 3.5 % low), and green's size the one
//   given; without it, the mix within 0.01 and the sizes within 4 %; a noGrainSize of a channel with grain changes
//   nothing; under a blur of 1 pixel, with noGrainSize, the blur within 0.05 and the sizes within 9 %;
// - Fit::noGrain: a green whose grain is float rounding has none (kMinGrainSigma), with the fit of a green without any
//   grain, exactly; a single negative level with nonNegativeIntensity (intensity 0, the grain in the black) has grain;
// - a plate whose green and blue are 0 (no signal there): their intensities are 0 and their blacks their mean
//   amplitudes, red is fitted on its own (without grain in green and blue, the mix is 0 and not fitted), and the fit
//   is finite; a green flat at 0.5 beside red and blue that spread
//   (only green's black fixed); a clean plate that doesn't match the sample (sizes at the coarse end, aboveLimit);
// - FitOptions::nonNegativeIntensity: a negative intensity is 0 and its black the mean amplitude, the other channels
//   and the single-level fit at L > 0 unchanged; at a single level L < 0 (a float plate), intensity 0 and the black
//   the amplitude, no longer fixed; with a fixed black, the black is kept and only the negative intensities are 0;
// - FitOptions::nonNegativeAmplitude: on green grain whose amplitude falls (rises) convexly with the level, the free
//   line is negative at the highest (lowest) level, and the bound gives green the line that is 0 there and above 0 at
//   the other edge, with the slope's sign, the other channels, the sizes, the mix and the residual unchanged; a fixed
//   black of 0 bounds the intensity alone, at 0; a falling line above 0 and one level are unchanged; with
//   nonNegativeIntensity, an invalid argument. boundAmplitude() on 400 deterministic random point sets (signed
//   amplitudes, some fixed blacks): within the bound, unchanged; else feasible, with the least squares of a brute-force
//   grid search (at most its best), each KKT point met (lowest, highest, both bounds, a fixed black's clamp, no
//   feasible intensity); and two analytic optima;
// - pixels that aren't finite are left out, with a source and with a local mean, and a negative row stride gives
//   the same statistics;
// - planeStatsOfGrid(): its 2-D autocorrelation is the direct one within 1e-12, and rhoX and rhoY are its rows;
// - the errors of measure(), planeStatsOfGrid() and fit() on wrong inputs, and fit()'s SampleError on a sample without
//   grain, also on float rounding at the level 100.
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
#include <map>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "SxCheck.h"
#include "SxGrainMeasureRef.h"

#include "ofxsGrainFit.h"

#include "SxGrainField.h"

namespace {
namespace GF = OFX::GrainFit;

void
check(bool ok,
      const std::string& what,
      double got = 0.,
      double expected = 0.)
{
    if ( !SxCheck::count(ok) ) {
        if (SxCheck::gFailures <= 30) {
            std::printf("FAILED: %s (got %.9g, expected %.9g)\n", what.c_str(), got, expected);
        }
    }
}

// The reference generator's parameters.
struct Params
{
    std::array<double, 3> sizeX{};
    std::array<double, 3> sizeY{};
    std::array<double, 3> intensity{ { 0.5, 0.55, 1. } };
    std::array<double, 3> black{ { 0.02, 0.01, 0. } };
    double mix = 0.;
    double irregularity = 0.6;
    double seed = 134.;
    double frame = 0.;
    double minimum = -std::numeric_limits<double>::infinity();
    double renderScale = 1.;
    std::array<bool, 3> absent{}; // no field in that channel (SeGrain's Size 0): 0 before the mix
    double blur = 0.; // the standard deviation of a Gaussian blur of the fields, in pixels (sampled, radius ceil(4 blur))
};

const std::array<double, 4> kLevels = { 0.1, 0.25, 0.5, 1. };
const std::array<double, 3> kRec709 = { 0.2126, 0.7152, 0.0722 };
// fit()'s SampleError for a sample without grain
const std::string kNoGrain = "the sample has no grain (it is the same as the clean plate, or flat): draw the rectangle "
                             "over a grainy area of the plate and, if a clean plate is connected, check that it is the "
                             "degrained version of the sample";

// The reference noise of channel k at the plane point (X, Y), in noise units.
double
field(const Params& p,
      int k,
      double X,
      double Y)
{
    return SxGrainField::grainField(k, p.frame, p.irregularity, p.seed, X, Y);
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

// model(p), made once per irregularity and seed (2048 x 2048 samples per plane).
const GF::Model&
cachedModel(const Params& p)
{
    static std::map<std::pair<double, double>, GF::Model> cache;
    const std::pair<double, double> key(p.irregularity, p.seed);
    auto found = cache.find(key);
    if ( found == cache.end() ) {
        found = cache.emplace( key, model(p) ).first;
    }

    return found->second;
}

// A sample of the reference generator: RGBA, one strip of side x side pixels per level (or the given levels), and
// its source.
struct Sample
{
    int width = 0;
    int height = 0;
    std::vector<float> image;
    std::vector<float> source;
};

// The samples of p at each of the (mix, blur) variants, from one evaluation of the noise fields.
struct Variant
{
    double mix, blur;
};

std::vector<Sample>
renderVariants(const Params& p,
               int side,
               const std::vector<Variant>& variants,
               const std::vector<double>& levels)
{
    std::vector<Sample> samples( variants.size() );
    for (Sample& s : samples) {
        s.width = side;
        s.height = side * int( levels.size() );
        s.image.resize(std::size_t(s.width) * std::size_t(s.height) * 4);
        s.source.resize(s.image.size());
    }
    const double r = p.renderScale;
    int pad = 0;
    for (const Variant& v : variants) {
        pad = std::max(pad, (v.blur > 0.) ? int( std::ceil(4. * v.blur) ) : 0);
    }
    const std::size_t w = std::size_t(side + 2 * pad);
    const std::size_t n = std::size_t(side);
    std::array<std::vector<double>, 3> grids;
    std::array<std::vector<double>, 3> fields;
    std::vector<double> rows(w * n);
    for (std::size_t strip = 0; strip < levels.size(); ++strip) {
        // the fields of one strip with a margin of pad pixels, blurred along x and then y for each variant
        const int y0 = side * int(strip);
        for (int k = 0; k < 3; ++k) {
            grids[k].resize(w * w);
            for (std::size_t y = 0; y < w; ++y) {
                for (std::size_t x = 0; x < w; ++x) {
                    grids[k][y * w + x] = field(p, k, (double(x) - pad) / (r * p.sizeX[k]), (y0 + double(y) - pad) / (r * p.sizeY[k]));
                }
            }
        }
        for (std::size_t j = 0; j < variants.size(); ++j) {
            const double blur = variants[j].blur;
            const double mix = variants[j].mix;
            const int radius = (blur > 0.) ? int( std::ceil(4. * blur) ) : 0;
            std::vector<double> kernel( std::size_t(2 * radius + 1) );
            double sum = 0.;
            for (int i = -radius; i <= radius; ++i) {
                kernel[std::size_t(i + radius)] = (radius > 0) ? std::exp( -i * i / (2. * blur * blur) ) : 1.;
                sum += kernel[std::size_t(i + radius)];
            }
            const std::size_t off = std::size_t(pad - radius);
            for (int k = 0; k < 3; ++k) {
                for (std::size_t y = 0; y < w; ++y) {
                    for (std::size_t x = 0; x < n; ++x) {
                        double v = 0.;
                        for (std::size_t i = 0; i < kernel.size(); ++i) {
                            v += kernel[i] * grids[k][y * w + x + off + i];
                        }
                        rows[y * n + x] = v / sum;
                    }
                }
                fields[k].assign(n * n, 0.);
                for (std::size_t y = 0; y < n; ++y) {
                    for (std::size_t x = 0; x < n; ++x) {
                        double v = 0.;
                        for (std::size_t i = 0; i < kernel.size(); ++i) {
                            v += kernel[i] * rows[(y + off + i) * n + x];
                        }
                        fields[k][y * n + x] = v / sum;
                    }
                }
            }
            const double level = levels[strip];
            for (std::size_t y = 0; y < n; ++y) {
                for (std::size_t x = 0; x < n; ++x) {
                    double f[3];
                    for (int k = 0; k < 3; ++k) {
                        f[k] = p.absent[k] ? 0. : fields[k][y * n + x];
                    }
                    const double l = kRec709[0] * f[0] + kRec709[1] * f[1] + kRec709[2] * f[2];
                    const std::size_t i = ( (std::size_t(y0) + y) * n + x ) * 4;
                    float* out = &samples[j].image[i];
                    float* src = &samples[j].source[i];
                    for (int c = 0; c < 3; ++c) {
                        const double noise = f[c] * (1. - mix) + l * mix;
                        out[c] = float( std::max(p.minimum, level + noise * (level * p.intensity[c] + p.black[c])) );
                        src[c] = float(level);
                    }
                    out[3] = src[3] = 1.f;
                }
            }
        }
    }

    return samples;
}

// A sample of p on a clean plate that is a horizontal ramp from lo to hi over side x side pixels (each column its own
// level, as a graded plate's), from the same noise fields as render()'s.
Sample
renderRamp(const Params& p,
           int side,
           double lo,
           double hi)
{
    Params unit = p;
    unit.intensity = { { 0., 0., 0. } };
    unit.black = { { 1., 1., 1. } };
    unit.minimum = -std::numeric_limits<double>::infinity(); // the noise unclamped: p.minimum clamps the ramp below
    Sample s = renderVariants(unit, side, { { p.mix, p.blur } }, { 0. }).front(); // the noise alone
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            const double level = lo + (hi - lo) * x / (side - 1.);
            const std::size_t i = ( std::size_t(y) * std::size_t(side) + std::size_t(x) ) * 4;
            for (int c = 0; c < 3; ++c) {
                const double noise = s.image[i + std::size_t(c)];
                s.image[i + std::size_t(c)] =
                    float( std::max(p.minimum, level + noise * (level * p.intensity[c] + p.black[c])) );
                s.source[i + std::size_t(c)] = float(level);
            }
        }
    }

    return s;
}

// The samples of p at each of the mixes.
std::vector<Sample>
renderMixes(const Params& p,
            int side,
            const std::vector<double>& mixes,
            const std::vector<double>& levels = std::vector<double>( kLevels.begin(), kLevels.end() ))
{
    std::vector<Variant> variants;
    for (double mix : mixes) {
        variants.push_back( { mix, p.blur } );
    }

    return renderVariants(p, side, variants, levels);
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
    const float* sources[1] = { s.source.data() };

    return GF::measure(frames, 1, withSource ? sources : nullptr, s.width, s.height, std::ptrdiff_t(s.width) * 4, 4, options);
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
    { 512, { 0.012, 0.001, 0.007, 0.0016 }, { 0.022, 0.015, 0.036, 0.009 } },
    { 128, { 0.025, 0.006, 0.024, 0.007 }, { 0.11, 0.036, 0.11, 0.032 } },
    { 64, { 0.045, 0.02, 0.055, 0.01 }, { 0.24, 0.1, 0.21, 0.055 } },
};

// The largest change of the fit from binning on snapped edges (measure(), one read) rather than on the exact edges
// (SxGrainMeasureRef::measure(), all the frames at once), set just above the largest measured (G50: printed).
struct SnapBounds
{
    double size, intensity, black, mix;
};
// [0] the same bins (a source: strips of a few levels); [1] bins moved by up to half a cell, on levels that spread
// over flat areas (a local mean on 16 random levels); [2] the same on the 4 strips with a local mean, whose bins
// between the strips hold the pixels near their edges, where the box mean adds the step between them to the grain:
// a sample that the bins' edges change, as any small change of its range would; [3] a clean ramp with a source, each
// 128-pixel column its own level: where a snapped edge falls on the other side of a column's level than the exact
// edge, the whole column (1/16 of its bin) moves to the next bin, as on a graded plate's gradient
// (measured on Apple clang and GCC 13, default and -march=x86-64-v3: [0] 1.1e-13; [1] 0.0020, 0.0011, 0.0014,
// 0.00039; [2] 0.076, 0.017, 0.0017, 0.00021; [3] 0.0042, 0.0048, 0.0049, 0.00058)
constexpr SnapBounds kSnap[] = { { 1e-12, 1e-12, 1e-12, 1e-12 }, { 0.0025, 0.0013, 0.0016, 0.0005 },
                                 { 0.085, 0.02, 0.002, 0.0003 }, { 0.005, 0.0055, 0.0055, 0.0007 } };
constexpr const char* kSnapCases[] = { "same bins", "bins moved", "bins moved, strip edges", "bins moved, clean ramp" };
constexpr int kSnapKinds = 4;

// The kind of a snapped-edges case, its index into kSnap and kSnapCases: the same bins, or else the kind that its
// description what names.
int
snapKind(bool sameBins,
         const std::string& what)
{
    if (sameBins) {
        return 0;
    }
    if (what.find("ramp") != std::string::npos) {
        return 3;
    }
    if (what.find("4 strips") != std::string::npos) {
        return 2;
    }

    return 1;
}

// The fits of a sample's statistics measured both ways: the same flags, and the largest changes of the sizes and
// intensities (relative), the blacks (relative to the channel's amplitude at its mean level) and the mix.
void
checkSnappedEdges()
{
    struct Worst
    {
        double size = 0., intensity = 0., black = 0., mix = 0., stats = 0.;
        int movedPixels = 0;
        std::string where;
    };
    Worst worst[kSnapKinds];
    int flagChanges = 0;
    const auto compareFits = [&](const std::vector<Sample>& frames,
                                 const std::vector<Sample>& sources,
                                 bool withSource,
                                 const Params& p,
                                 const std::string& what) {
        std::vector<const float*> f, src;
        for (std::size_t i = 0; i < frames.size(); ++i) {
            f.push_back( frames[i].image.data() );
            src.push_back( sources[i].source.data() );
        }
        const Sample& s = frames.front();
        GF::MeasureOptions options;
        options.maxLag = 32;
        options.frameLags = { 1 };
        if (!withSource) {
            options.localMeanRadius = 8;
        }
        const std::ptrdiff_t row = std::ptrdiff_t(s.width) * 4;
        const int n = int( frames.size() );
        const GF::SampleStats exact = SxGrainMeasureRef::measure(f.data(), n, withSource ? src.data() : nullptr, s.width,
                                                                 s.height, row, 4, options);
        const GF::SampleStats snapped = GF::measure(f.data(), n, withSource ? src.data() : nullptr, s.width, s.height,
                                                    row, 4, options);
        SxGrainMeasureRef::Difference d;
        const bool sameBins = SxGrainMeasureRef::compareStats(exact, snapped, d);
        Worst& w = worst[ snapKind(sameBins, what) ];
        if (sameBins) {
            w.stats = std::max(w.stats, d.largest);
        }
        int changed = 0;
        for (std::size_t b = 0; b < std::min( exact.levels.size(), snapped.levels.size() ); ++b) {
            changed += int( std::llabs(exact.levels[b].pixelCount - snapped.levels[b].pixelCount) );
        }
        w.movedPixels = std::max(w.movedPixels, changed);
        const GF::Model& m = cachedModel(p);
        const GF::Fit a = GF::fit(exact, m);
        const GF::Fit b = GF::fit(snapped, m);
        const bool flags = exact.levels.size() == snapped.levels.size() && a.belowLimit == b.belowLimit &&
                           a.aboveLimit == b.aboveLimit && a.blurIdentified == b.blurIdentified &&
                           a.blurAmbiguous == b.blurAmbiguous && a.noGrain == b.noGrain;
        if (!flags) {
            ++flagChanges;
            std::printf("snapped edges: %s: the flags or the bin count change\n", what.c_str());
        }
        double level = 0.;
        for (const GF::LevelStats& l : exact.levels) {
            level += l.level[0] / double( exact.levels.size() );
        }
        const auto note = [&](double& worst, double v) {
            if (v > worst) {
                worst = v;
                if (&worst == &w.size) {
                    w.where = what;
                }
            }
        };
        for (int k = 0; k < 3; ++k) {
            note( w.size, std::fabs(b.sizeX[k] / a.sizeX[k] - 1.) );
            note( w.size, std::fabs(b.sizeY[k] / a.sizeY[k] - 1.) );
            note( w.intensity, std::fabs(b.intensity[k] / a.intensity[k] - 1.) );
            note( w.black, std::fabs(b.black[k] - a.black[k]) / std::fabs(a.intensity[k] * level + a.black[k]) );
        }
        note( w.mix, std::fabs(b.mix - a.mix) );
    };
    // (the two ends of the irregularities, each with one mix: the bounds are the same quantities on every pair)
    const std::pair<double, double> settings[] = { { 0.3, 0.4 }, { 1.3, 0. } };
    for (const auto& [irr, mix] : settings) {
        Params p;
        p.irregularity = irr;
        p.sizeX = p.sizeY = { { 3.34, 2.94, 2.55 } };
        {
            p.mix = mix;
            char what[120];
            // the 4 strips, with a source (the same bins) and with a local mean (levels that spread)
            const Sample strips = render(p, 128);
            for (bool withSource : { true, false }) {
                std::snprintf(what, sizeof(what), "irregularity %g, mix %g, 4 strips, %s", irr, mix,
                              withSource ? "source" : "local mean");
                compareFits({ strips }, { strips }, withSource, p, what);
            }
            // a clean plate that is a ramp, each column its own level, so that whole columns cross the snapped edges
            for (const auto& [lo, hi] : { std::pair<double, double>(0.15, 0.6), std::pair<double, double>(0.3, 0.45) }) {
                const Sample ramp = renderRamp(p, 128, lo, hi);
                std::snprintf(what, sizeof(what), "irregularity %g, mix %g, ramp %g to %g, source", irr, mix, lo, hi);
                compareFits({ ramp }, { ramp }, true, p, what);
            }
            // 16 random levels, strips of 64, and 3 frames whose levels drift by 2 % a frame
            std::mt19937 rng( std::uint32_t(irr * 10. + mix * 100.) );
            std::uniform_real_distribution<double> u(0.05, 1.);
            std::vector<double> levels(16);
            for (double& v : levels) {
                v = u(rng);
            }
            std::sort( levels.begin(), levels.end() );
            std::vector<Sample> frames;
            for (int f = 0; f < 3; ++f) {
                Params pf = p;
                pf.frame = f;
                std::vector<double> drifted = levels;
                for (double& v : drifted) {
                    v *= 1. + 0.02 * f;
                }
                frames.push_back( render(pf, 64, drifted) );
            }
            for (bool withSource : { true, false }) {
                std::snprintf(what, sizeof(what), "irregularity %g, mix %g, 16 random levels, 3 frames, %s", irr, mix,
                              withSource ? "source" : "local mean");
                compareFits(frames, frames, withSource, p, what);
                compareFits({ frames[0] }, { frames[0] }, withSource, p, std::string(what) + ", frame 0 alone");
            }
        }
    }
    check(flagChanges == 0, "snapped edges: the same flags and bin counts");
    for (int i = 0; i < kSnapKinds; ++i) {
        const Worst& w = worst[i];
        const SnapBounds& bound = kSnap[i];
        std::printf("snapped edges, %s: largest change of the sizes %.3g, intensities %.3g, blacks %.3g, mix %.3g "
                    "(%s); statistics %.3g; pixels moved between bins %d\n",
                    kSnapCases[i], w.size, w.intensity, w.black, w.mix, w.where.c_str(), w.stats,
                    w.movedPixels);
        const std::string c = std::string(", ") + kSnapCases[i];
        check(w.size <= bound.size, "snapped edges: the sizes" + c, w.size, bound.size);
        check(w.intensity <= bound.intensity, "snapped edges: the intensities" + c, w.intensity, bound.intensity);
        check(w.black <= bound.black, "snapped edges: the blacks" + c, w.black, bound.black);
        check(w.mix <= bound.mix, "snapped edges: the mix" + c, w.mix, bound.mix);
    }
}

void
checkAccuracy()
{
    const double irregularities[] = { 0.3, 0.6, 1.3 };
    const double seeds[] = { 134., 271. };
    struct Set
    {
        std::array<double, 3> x;
        std::array<double, 3> y;
        bool coarse;
    };
    const Set sets[] = {
        { { { 3.34, 2.94, 2.55 } }, { { 3.34, 2.94, 2.55 } }, false },
        { { { 8., 12., 20. } }, { { 8., 12., 20. } }, true },
        { { { 1.5, 2., 2.5 } }, { { 1.5, 2., 2.5 } }, false },
        { { { 2., 6., 12. } }, { { 4., 3., 6. } }, true },
    };
    double strongest = 0.; // the largest evidence of a blur on unblurred grain
    for (const Accuracy& acc : kAccuracy) {
        double worstSet[4][5] = {}; // per size set: size, mix, intensity, black, blur evidence
        double measureTime = 0.;
        double fitTime = 0.;
        int cases = 0;
        for (std::size_t si = 0; si < std::size(seeds); ++si) {
            const double seed = seeds[si];
            for (std::size_t ii = 0; ii < std::size(irregularities); ++ii) {
                const double irr = irregularities[ii];
                if ( acc.side == 512 && (si > 0 || irr == 0.6) ) {
                    continue; // on the slowest strips, one seed and the ends of the range of irregularities
                }
                Params p;
                p.irregularity = irr;
                p.seed = seed;
                const GF::Model& m = cachedModel(p);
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
                            const double ex = std::fabs(f.sizeX[k] / set.x[k] - 1.);
                            const double ey = std::fabs(f.sizeY[k] / set.y[k] - 1.);
                            const double ei = std::fabs(f.intensity[k] / p.intensity[k] - 1.);
                            const double eb = std::fabs(f.black[k] - p.black[k]);
                            worst[0] = std::max( { worst[0], ex, ey } );
                            worst[2] = std::max(worst[2], ei);
                            worst[3] = std::max(worst[3], eb);
                            check(ex <= bound.size, std::string(where) + ": size x of channel " + std::to_string(k), f.sizeX[k], set.x[k]);
                            check(ey <= bound.size, std::string(where) + ": size y of channel " + std::to_string(k), f.sizeY[k], set.y[k]);
                            check(ei <= bound.intensity, std::string(where) + ": intensity of channel " + std::to_string(k), f.intensity[k], p.intensity[k]);
                            check(eb <= bound.black, std::string(where) + ": black of channel " + std::to_string(k), f.black[k], p.black[k]);
                            check(!f.belowLimit[k] && !f.aboveLimit[k], std::string(where) + ": within the limits, channel " +
                                  std::to_string(k));
                        }
                        // no blur read into unblurred grain, nor an ambiguous one
                        worst[4] = std::max(worst[4], f.blurEvidence);
                        strongest = std::max(strongest, f.blurEvidence);
                        check(!f.blurIdentified && !f.blurAmbiguous && f.blurSigma == 0., std::string(where) + ": no blur", f.blurEvidence, 0.);
                        worst[1] = std::max(worst[1], std::fabs(f.mix - mix));
                        check(std::fabs(f.mix - mix) <= bound.mix, std::string(where) + ": mix", f.mix, mix);
                        check(!f.mixFixed && f.blackFixed == std::array<bool, 3>{} && f.noSignal == std::array<bool, 3>{},
                              std::string(where) + ": mix and black fitted");
                    }
                }
            }
        }
        std::printf("side %d (%d levels of %d x %d pixels), %d cases: mean times: measure %.0f ms, fit %.1f ms; largest errors:\n", acc.side,
                    int( kLevels.size() ), acc.side, acc.side, cases, 1e3 * measureTime / cases, 1e3 * fitTime / cases);
        for (std::size_t i = 0; i < std::size(sets); ++i) {
            std::printf("  %s sizes x (%g, %g, %g) y (%g, %g, %g): size %.4f, mix %.4f, intensity %.4f, black %.4f; largest blur evidence %.1f\n",
                        sets[i].coarse ? "coarse" : "fine", sets[i].x[0], sets[i].x[1], sets[i].x[2], sets[i].y[0], sets[i].y[1], sets[i].y[2],
                        worstSet[i][0], worstSet[i][1], worstSet[i][2], worstSet[i][3], worstSet[i][4]);
        }
    }
    std::printf("no blur: largest evidence on unblurred grain %.1f (kBlurAmbiguous %g)\n", strongest, GF::kBlurAmbiguous);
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
    double x = 0.;
    double y = 0.;
    double weight = 0.;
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
    const GF::Model& m = cachedModel(p);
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
            check(!f.blurIdentified, where + ": no blur", f.blurSigma, 0.);
            const double lag1 = pooledLag1(stats, k);
            check(lag1 < 0.01, where + ": lag-1 correlation not positive (within the noise)", lag1, 0.);
        }
    }
    p.sizeX = p.sizeY = { { 1.5, 1.5, 1.5 } };
    const GF::Fit f = GF::fit(measure( render(p, 256) ), m);
    for (int k = 0; k < 3; ++k) {
        check(!f.belowLimit[k] && !f.blurIdentified, "size 1.5: above the limit, channel " + std::to_string(k), f.sizeX[k], 1.5);
    }
}

// The blur fit on grain blurred by a sampled Gaussian kernel: per strip side, size, blur and mix, whether the blur
// is identified, and the largest errors allowed (just above the largest measured on the cases of checkBlur, which
// it prints): of the blur, the relative size (0: the size is below the limit; negative: not checked, a blur this
// wide makes it unidentifiable), the relative intensity and the black (of an identified blur).
struct BlurCell
{
    double size, blur, mix;
    bool identified;
    double sizeError, blurError, intensityError, blackError;
};
struct BlurAccuracy
{
    int side;
    std::vector<BlurCell> cells;
};
const BlurAccuracy kBlurAccuracy[] = {
    { 512, { { 0.5, 1., 0., true, -1., 0.02, 0.025, 0.0012 }, { 0.5, 1.5, 0., true, -1., 0.031, 0.095, 0.002 },
             { 1.5, 0.5, 0., true, 0.088, 0.028, 0.085, 0.0018 }, { 1.5, 1., 0., true, 0.365, 0.038, 0.25, 0.0033 },
             { 1.5, 1.5, 0., true, 0.31, 0.03, 0.21, 0.006 }, { 1.5, 2., 0., true, 0.35, 0.03, 0.22, 0.0062 },
             { 3., 0.5, 0., true, 0.017, 0.018, 0.03, 0.0028 }, { 3., 1., 0., true, 0.052, 0.013, 0.032, 0.0022 },
             { 3., 1.5, 0., true, 0.16, 0.031, 0.128, 0.0016 }, { 3., 2., 0., true, 0.66, 0.042, 1.55, 0.025 },
             { 8., 0.5, 0., true, 0.02, 0.056, 0.025, 0.0027 }, { 8., 1., 0., true, 0.019, 0.08, 0.044, 0.0024 },
             { 8., 2., 0., true, 0.045, 0.088, 0.063, 0.0036 }, { 1.5, 1., 0.4, true, 0.365, 0.04, 0.255, 0.0031 },
             { 3., 1., 0.4, true, 0.074, 0.033, 0.06, 0.0014 } } },
    { 128, { { 0.5, 1., 0., true, -1., 0.03, 0.123, 0.0093 }, { 0.5, 1.5, 0., true, -1., 0.058, 0.3, 0.013 },
             { 1.5, 0.5, 0., true, 0.113, 0.039, 0.118, 0.0037 }, { 1.5, 1., 0., true, 0.43, 0.041, 0.265, 0.0052 },
             { 1.5, 1.5, 0., true, 0.93, 0.051, 0.232, 0.005 }, { 1.5, 2., 0., true, 1.95, 0.07, 0.65, 0.0073 },
             { 3., 0.5, 0., true, 0.036, 0.02, 0.047, 0.0034 }, { 3., 1., 0., true, 0.096, 0.042, 0.085, 0.0047 },
             { 3., 1.5, 0., true, 0.19, 0.053, 0.142, 0.0054 }, { 3., 2., 0., true, 0.68, 0.05, 1.22, 0.044 },
             { 8., 0.5, 0., false, 0.046, 0., 0.08, 0.0075 }, { 8., 1., 0., true, 0.088, 0.15, 0.072, 0.0088 },
             { 8., 2., 0., true, 0.146, 0.33, 0.18, 0.0118 }, { 1.5, 1., 0.4, true, 0.56, 0.041, 0.29, 0.0061 },
             { 3., 1., 0.4, true, 0.105, 0.068, 0.099, 0.0064 } } },
    { 64, { { 0.5, 1., 0., true, -1., 0.023, 0.46, 0.0092 }, { 1.5, 0.5, 0., true, 0.103, 0.037, 0.134, 0.0063 },
            { 1.5, 1., 0., true, 0.55, 0.047, 0.316, 0.0114 }, { 3., 1., 0., true, 0.127, 0.089, 0.128, 0.02 },
            { 8., 1., 0., false, 0.242, 0., 0.262, 0.0365 } } },
};

void
checkBlur()
{
    double weakest = 1e30; // the smallest evidence of an identified blur
    for (const BlurAccuracy& acc : kBlurAccuracy) {
        double fitTime = 0.;
        int cases = 0;
        const std::size_t cells = acc.cells.size();
        // per cell: blur, size, intensity and black errors, the blurs read, the evidence
        std::vector<std::array<double, 4>> worst(cells, { { 0., 0., 0., 0. } });
        std::vector<double> lowest(cells, 1e30);
        std::vector<double> highest(cells, 0.);
        std::vector<double> least(cells, 1e30);
        std::vector<double> most(cells, 0.);
        std::vector<double> coarsest(cells, 0.);
        for (double irr : { 0.3, 1.3 }) {
            for (double seed : { 134., 271. }) {
                if (acc.side == 512 && seed != 134.) {
                    continue; // on the slowest strips, one seed
                }
                Params p;
                p.irregularity = irr;
                p.seed = seed;
                // the cells of each size from one evaluation of the noise fields
                for (std::size_t first = 0; first < cells; ) {
                    const double size = acc.cells[first].size;
                    std::size_t end = first;
                    std::vector<Variant> variants;
                    while (end < cells && acc.cells[end].size == size) {
                        variants.push_back( { acc.cells[end].mix, acc.cells[end].blur } );
                        ++end;
                    }
                    p.sizeX = p.sizeY = { { size, size, size } };
                    const std::vector<Sample> samples = renderVariants( p, acc.side, variants, std::vector<double>( kLevels.begin(), kLevels.end() ) );
                    for (std::size_t i = first; i < end; ++i) {
                        const BlurCell& cell = acc.cells[i];
                        GF::MeasureOptions options;
                        options.maxLag = std::min(GF::kBlurLags, acc.side / 4); // the lags of the blur fit
                        const GF::SampleStats stats = measure(samples[i - first], options);
                        const auto t = std::chrono::steady_clock::now();
                        const GF::Fit f = GF::fit( stats, cachedModel(p) );
                        fitTime += seconds(t);
                        ++cases;
                        GF::FitOptions noBlur;
                        noBlur.identifyBlur = false;
                        char where[200];
                        std::snprintf(where, sizeof(where), "blur %g, mix %g, side %d, seed %g, irregularity %g, size %g", cell.blur, cell.mix, acc.side, seed, irr,
                                      size);
                        check(f.blurIdentified == cell.identified, std::string(where) + ": blur identified", f.blurEvidence, GF::kBlurEvidence);
                        least[i] = std::min(least[i], f.blurEvidence);
                        most[i] = std::max(most[i], f.blurEvidence);
                        if (cell.identified) {
                            weakest = std::min(weakest, f.blurEvidence);
                            const double eb = std::fabs(f.blurSigma - cell.blur);
                            worst[i][0] = std::max(worst[i][0], eb);
                            lowest[i] = std::min(lowest[i], f.blurSigma);
                            highest[i] = std::max(highest[i], f.blurSigma);
                            check(eb <= cell.blurError, std::string(where) + ": blur", f.blurSigma, cell.blur);
                            // FitOptions::identifyBlur false: the unblurred fit, the same evidence, sizes no finer
                            const GF::Fit u = GF::fit( stats, cachedModel(p), noBlur );
                            check(!u.blurIdentified && !u.blurAmbiguous && u.blurSigma == 0., std::string(where) + ": identifyBlur false", u.blurSigma, 0.);
                            check(u.blurEvidence == f.blurEvidence, std::string(where) + ": identifyBlur false, evidence", u.blurEvidence, f.blurEvidence);
                            for (int k = 0; k < 3; ++k) {
                                check(u.sizeX[k] >= f.sizeX[k] && u.sizeY[k] >= f.sizeY[k],
                                      std::string(where) + ": identifyBlur false, size no finer, channel " + std::to_string(k), u.sizeX[k], f.sizeX[k]);
                            }
                        } else {
                            check(f.blurSigma == 0., std::string(where) + ": no blur reported", f.blurSigma, 0.);
                            // FitOptions::identifyBlur false: the same fit, never ambiguous
                            const GF::Fit u = GF::fit( stats, cachedModel(p), noBlur );
                            bool same = !u.blurIdentified && !u.blurAmbiguous && u.blurSigma == 0. && u.blurEvidence == f.blurEvidence && u.mix == f.mix;
                            for (int k = 0; k < 3; ++k) {
                                same = same && u.sizeX[k] == f.sizeX[k] && u.sizeY[k] == f.sizeY[k] && u.intensity[k] == f.intensity[k] &&
                                       u.black[k] == f.black[k];
                            }
                            check(same, std::string(where) + ": identifyBlur false, the same unblurred fit", u.blurEvidence, f.blurEvidence);
                        }
                        for (int k = 0; k < 3; ++k) {
                            const std::string channel = std::string(where) + ", channel " + std::to_string(k);
                            coarsest[i] = std::max( { coarsest[i], f.sizeX[k], f.sizeY[k] } );
                            if (cell.sizeError > 0.) {
                                const double es = std::max( std::fabs(f.sizeX[k] / size - 1.), std::fabs(f.sizeY[k] / size - 1.) );
                                worst[i][1] = std::max(worst[i][1], es);
                                check(es <= cell.sizeError, channel + ": size", f.sizeX[k], size);
                            } else if (cell.sizeError == 0.) {
                                check(f.belowLimit[k], channel + ": below the limit");
                            }
                            // the intensity and the black of the generator, before the blur
                            const double ei = std::fabs(f.intensity[k] / p.intensity[k] - 1.);
                            const double eb = std::fabs(f.black[k] - p.black[k]);
                            worst[i][2] = std::max(worst[i][2], ei);
                            worst[i][3] = std::max(worst[i][3], eb);
                            check(ei <= cell.intensityError, channel + ": intensity", f.intensity[k], p.intensity[k]);
                            check(eb <= cell.blackError, channel + ": black", f.black[k], p.black[k]);
                        }
                    }
                    first = end;
                }
            }
        }
        std::printf("blur, side %d, %d cases, mean fit time %.1f ms: largest errors of the blur, relative size, relative intensity, black "
                    "(blurs read; evidence)\n", acc.side, cases, 1e3 * fitTime / cases);
        for (std::size_t i = 0; i < cells; ++i) {
            const BlurCell& cell = acc.cells[i];
            std::printf("  size %g, blur %g, mix %g: ", cell.size, cell.blur, cell.mix);
            if (cell.identified) {
                std::printf("%.3f, %.3f, %.3f, %.4f (%.2f to %.2f; %.1f to %.1f)", worst[i][0], worst[i][1], worst[i][2], worst[i][3], lowest[i], highest[i],
                            least[i], most[i]);
                if (cell.sizeError < 0.) {
                    std::printf(", size not checked, at most %.2f", coarsest[i]);
                }
                std::printf("\n");
            } else {
                std::printf("not identified, %.3f, %.3f, %.4f (evidence %.1f to %.1f)\n", worst[i][1], worst[i][2], worst[i][3], least[i], most[i]);
            }
        }
    }
    std::printf("blur: smallest evidence of an identified blur %.1f (kBlurEvidence %g)\n", weakest, GF::kBlurEvidence);
}

// planeStatsOfGrid's 2-D autocorrelation (through the FFT) is the mean product of the sample pairs at each lag over
// the variance, and rhoX and rhoY are its rows.
void
checkPlaneStats()
{
    const int n = 48;
    const double step = 0.25;
    Params p;
    std::vector<double> grid(std::size_t(n) * std::size_t(n));
    for (int j = 0; j < n; ++j) {
        for (int i = 0; i < n; ++i) {
            grid[std::size_t(j) * std::size_t(n) + std::size_t(i)] = field(p, 0, i * step, j * step);
        }
    }
    const GF::PlaneStats st = GF::planeStatsOfGrid(grid, n, step);
    double mean = 0.;
    for (double v : grid) {
        mean += v;
    }
    mean /= double( grid.size() );
    double worst = 0.;
    const int half = st.half;
    const int side = 2 * half + 1;
    check(half == 16 && st.rho.size() == std::size_t(side) * std::size_t(side), "planeStatsOfGrid: the lags up to kPlaneMaxLag", st.half, 16);
    for (int jy = -half; jy <= half; ++jy) {
        for (int jx = -half; jx <= half; ++jx) {
            double sum = 0.;
            int pairs = 0;
            for (int y = std::max(0, -jy); y < std::min(n, n - jy); ++y) {
                for (int x = std::max(0, -jx); x < std::min(n, n - jx); ++x) {
                    sum += (grid[std::size_t(y) * std::size_t(n) + std::size_t(x)] - mean) * (grid[std::size_t(y + jy) * std::size_t(n) + std::size_t(x + jx)] - mean);
                    ++pairs;
                }
            }
            const double expected = sum / pairs / st.variance;
            worst = std::max(worst, std::fabs(st.rho[std::size_t(jy + half) * std::size_t(side) + std::size_t(jx + half)] - expected));
        }
    }
    check(worst <= 1e-12, "planeStatsOfGrid: the 2-D autocorrelation is the direct one", worst, 0.);
    bool rows = st.rhoX.size() == std::size_t(half + 1) && st.rhoY.size() == std::size_t(half + 1);
    for (int j = 0; rows && j <= half; ++j) {
        rows = st.rhoX[std::size_t(j)] == st.rho[std::size_t(half) * std::size_t(side) + std::size_t(half + j)]
               && st.rhoY[std::size_t(j)] == st.rho[std::size_t(half + j) * std::size_t(side) + std::size_t(half)];
    }
    check(rows, "planeStatsOfGrid: rhoX and rhoY are the rows of the 2-D autocorrelation");
}

void
checkOptions()
{
    Params p;
    p.sizeX = p.sizeY = { { 3.34, 2.94, 2.55 } };
    p.black = { { 0., 0., 0. } };
    const GF::Model& m = cachedModel(p);
    // one level: the black is fixed
    {
        const GF::SampleStats stats = measure( render(p, 256, { 0.5 }) );
        check(stats.levels.size() == 1, "one level", double( stats.levels.size() ), 1.);
        GF::Fit f = GF::fit(stats, m);
        check(f.blackFixed == std::array<bool, 3>{ { true, true, true } } && f.black[0] == 0. && f.black[2] == 0.,
              "one level: black fixed at 0");
        for (int k = 0; k < 3; ++k) {
            check(std::fabs(f.intensity[k] / p.intensity[k] - 1.) < 0.1, "one level: intensity", f.intensity[k], p.intensity[k]);
        }
        GF::FitOptions options;
        options.fixedBlack = 0.01;
        f = GF::fit(stats, m, options);
        check(f.blackFixed == std::array<bool, 3>{ { true, true, true } } && f.black[1] == 0.01, "one level: black fixed at fixedBlack",
              f.black[1], 0.01);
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
        std::int64_t measured = 0;
        std::int64_t expected = 0;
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
        const float* sources[2] = { a.source.data(), a.source.data() };
        GF::SampleStats stats = GF::measure(same, 2, sources, a.width, a.height, std::ptrdiff_t(a.width) * 4, 4, options);
        check(std::fabs(stats.levels[0].frameCorr[1][0] - 1.) < 1e-12, "identical frames correlate at 1", stats.levels[0].frameCorr[1][0], 1.);
        check(std::isnan(stats.levels[0].frameCorr[1][1]) && std::isnan(stats.levels[0].frameCorr[1][2]), "frame lags past the frames are NaN");
        const float* successive[2] = { a.image.data(), b.image.data() };
        stats = GF::measure(successive, 2, sources, a.width, a.height, std::ptrdiff_t(a.width) * 4, 4, options);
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
    const GF::Model& m = cachedModel(p);
    const GF::SampleStats stats = measure( render(p, 128, { 0., 0.25, 0.5, 1. }) );
    check(stats.levels.size() == 4 && stats.levels[0].sigma[0] == 0. && stats.levels[0].sigma[2] == 0., "no grain: the black strip has none",
          stats.levels.empty() ? -1. : stats.levels[0].sigma[0], 0.);
    const GF::Fit f = GF::fit(stats, m);
    check(f.noGrain == std::array<bool, 3>{}, "no grain: every channel has grain at some level");
    check(std::fabs(f.mix - p.mix) <= 0.05, "no grain: the mix", f.mix, p.mix);
    for (int k = 0; k < 3; ++k) {
        check(!f.belowLimit[k] && std::fabs(f.sizeX[k] / p.sizeX[k] - 1.) <= 0.1 && std::fabs(f.sizeY[k] / p.sizeY[k] - 1.) <= 0.1,
              "no grain: the size of channel " + std::to_string(k), f.sizeX[k], p.sizeX[k]);
        check(std::fabs(f.intensity[k] / p.intensity[k] - 1.) <= 0.1 && std::fabs(f.black[k]) <= 0.02, "no grain: the intensity and black of channel "
              + std::to_string(k), f.intensity[k], p.intensity[k]);
        check(std::isfinite(f.skew[k]) && std::isfinite(f.residual) && f.residual < 0.05, "no grain: finite skew and residual", f.residual);
    }
}

// A channel without grain at any level (green: intensity and black 0) beside red and blue with grain, under a mix: its
// field still enters red and blue through the mix, so their un-mixing assumes its autocorrelation, that of
// FitOptions::noGrainSize, else the mean of red's and blue's; the pairs with green are left out of the mix fit.
Params
grainlessGreen()
{
    Params p;
    p.sizeX = { { 3.2, 2.4, 4. } };
    p.sizeY = { { 2.6, 2.4, 3.4 } };
    p.intensity[1] = 0.;
    p.black[1] = 0.;
    p.mix = 0.3;

    return p;
}

GF::FitOptions
greenSizeGiven(const Params& p)
{
    GF::FitOptions options;
    options.noGrainSize[1] = p.absent[1] ? std::array<double, 2>{} : std::array<double, 2>{ { p.sizeX[1], p.sizeY[1] } };

    return options;
}

// The blurred cases of checkGrainlessChannel(), on strips of 128 pixels, and their largest errors allowed, just above
// those measured: of the blur (measured 0.051 at most), of the mix, of red's and blue's sizes and intensities
// (relative), and of green's reported size (relative): the given one, or else the mean of red's and blue's, 44 % above
// green's 2.4 at the reported sizes.
constexpr double kGrainlessBlurSigma = 0.06;
struct BlurCase
{
    bool equalSizes, given;
    double mix, size, intensity, green;
};
const BlurCase kGrainlessBlur[] = {
    // measured: 0.022, 0.082, 0.050, 0
    { true, true, 0.025, 0.09, 0.06, 1e-12 },
    // measured: 0.018, 0.081, 0.064, 0.026
    { true, false, 0.02, 0.09, 0.07, 0.03 },
    // measured: 0.010, 0.133, 0.129, 0
    { false, true, 0.015, 0.14, 0.14, 1e-12 },
    // measured: 0.015, 0.125, 0.043, 0.437
    { false, false, 0.02, 0.13, 0.05, 0.45 },
};
// The residual with noGrainSize against that of the sample with green's grain, at most this far apart (relative;
// measured 0.12).
constexpr double kResidualRatio = 0.2;

void
checkGrainlessChannel()
{
    const Params p = grainlessGreen();
    const GF::Model& m = cachedModel(p);
    const GF::SampleStats stats = measure( render(p, 256) );
    check(stats.levels.size() == 4 && stats.levels[2].sigma[1] == 0., "grainless green: green has no grain",
          stats.levels.empty() ? -1. : stats.levels[0].sigma[1], 0.);
    const GF::Fit given = GF::fit( stats, m, greenSizeGiven(p) );
    const GF::Fit assumed = GF::fit(stats, m);
    std::printf("grainless green, mix 0.3: with noGrainSize: mix %.4f, sizes x (%.4f, %.4f) y (%.4f, %.4f); without: mix %.4f, "
                "sizes x (%.4f, %.4f) y (%.4f, %.4f)\n", given.mix, given.sizeX[0], given.sizeX[2], given.sizeY[0], given.sizeY[2],
                assumed.mix, assumed.sizeX[0], assumed.sizeX[2], assumed.sizeY[0], assumed.sizeY[2]);
    struct Run
    {
        const char* name;
        const GF::Fit& f;
        double size; // the relative size error allowed
    };
    for (const Run& run : { Run{ "with noGrainSize", given, 0.015 }, Run{ "without noGrainSize", assumed, 0.04 } }) {
        const std::string where = std::string("grainless green, ") + run.name;
        const GF::Fit& f = run.f;
        check(!f.mixFixed && std::fabs(f.mix - p.mix) <= 0.01, where + ": the mix", f.mix, p.mix);
        for (int k : { 0, 2 }) {
            check(std::fabs(f.sizeX[k] / p.sizeX[k] - 1.) <= run.size, where + ": size x of channel " + std::to_string(k), f.sizeX[k], p.sizeX[k]);
            check(std::fabs(f.sizeY[k] / p.sizeY[k] - 1.) <= run.size, where + ": size y of channel " + std::to_string(k), f.sizeY[k], p.sizeY[k]);
        }
        check(f.belowLimit == std::array<bool, 3>{} && f.aboveLimit == std::array<bool, 3>{} && f.residual < 0.05,
              where + ": within the limits, a low residual", f.residual, 0.05);
        check(f.intensity[1] == 0. && f.black[1] == 0., where + ": green's intensity and black 0", f.intensity[1], 0.);
    }
    check(given.noGrain == std::array<bool, 3>{ { false, true, false } } && assumed.noGrain == given.noGrain, "grainless green: noGrain");
    // a fixed black is not green's grain: its intensity stays 0
    GF::FitOptions black;
    black.fixedBlack = 0.06;
    const GF::Fit fixedBlack = GF::fit(stats, m, black);
    check(fixedBlack.intensity[1] == 0. && fixedBlack.black[1] == 0.06 && !fixedBlack.intensityAtZero[1], "grainless green: "
          "with a fixed black, green's intensity 0", fixedBlack.intensity[1], 0.);
    check(std::fabs(given.sizeX[1] - 2.4) <= 1e-12 && std::fabs(given.sizeY[1] - 2.4) <= 1e-12, "grainless green: green's size is the "
          "given one", given.sizeX[1], 2.4);
    // a noGrainSize for a channel with grain is ignored
    GF::FitOptions red;
    red.noGrainSize[0] = { { 9., 9. } };
    const GF::Fit ignored = GF::fit(stats, m, red);
    check(ignored.sizeX == assumed.sizeX && ignored.sizeY == assumed.sizeY && ignored.mix == assumed.mix, "grainless green: a noGrainSize "
          "of a channel with grain changes nothing", ignored.sizeX[0], assumed.sizeX[0]);
    // the residual is that of red and blue only: about that of the same sample with green's grain
    Params withGreen = p;
    withGreen.intensity[1] = 0.55;
    withGreen.black[1] = 0.01;
    const GF::Fit reference = GF::fit(measure( render(withGreen, 256) ), m);
    std::printf("grainless green: residual %.5f with noGrainSize, %.5f with green's grain\n", given.residual, reference.residual);
    check(std::fabs(given.residual / reference.residual - 1.) <= kResidualRatio, "grainless green: the residual of red and blue",
          given.residual, reference.residual);
    // a channel without grain is neither below nor above the limit: a given size past the lookup's end, and an assumed
    // field (the mean of red's and blue's) below the limit
    GF::FitOptions coarse;
    coarse.noGrainSize[1] = { { 200., 200. } };
    const GF::Fit beyond = GF::fit(stats, m, coarse);
    check(beyond.sizeX[1] == 200. && beyond.aboveLimit == std::array<bool, 3>{}, "grainless green: a given size past the lookup's end "
          "is not above the limit", beyond.sizeX[1], 200.);
    Params fine = p;
    fine.sizeX = fine.sizeY = { { 0.8, 2.4, 0.8 } };
    const GF::Fit under = GF::fit(measure( render(fine, 128) ), m);
    check(under.belowLimit == std::array<bool, 3>{ { true, false, true } }, "grainless green beside fine grain: only red and blue "
          "below the limit");
    // no green field at all (SeGrain's Size 0): noGrainSize 0 on either axis, or -0, is a field of variance 0
    Params none = p;
    none.absent[1] = true;
    const GF::SampleStats noField = measure( render(none, 256) );
    const GF::Fit zero = GF::fit( noField, m, greenSizeGiven(none) );
    std::printf("no green field: noGrainSize 0: mix %.4f, sizes x (%.4f, %.4f) y (%.4f, %.4f)\n", zero.mix, zero.sizeX[0], zero.sizeX[2],
                zero.sizeY[0], zero.sizeY[2]);
    check(std::fabs(zero.mix - p.mix) <= 0.01, "no green field, noGrainSize 0: the mix", zero.mix, p.mix);
    for (int k : { 0, 2 }) {
        check(std::fabs(zero.sizeX[k] / p.sizeX[k] - 1.) <= 0.015 && std::fabs(zero.sizeY[k] / p.sizeY[k] - 1.) <= 0.015,
              "no green field, noGrainSize 0: the size of channel " + std::to_string(k), zero.sizeX[k], p.sizeX[k]);
    }
    {
        // without a mix, the absent field's channel has a variance of 0: nothing divides by it
        GF::FitOptions noMix = greenSizeGiven(none);
        noMix.fixedMix = 0.;
        const GF::Fit unmixed = GF::fit(noField, m, noMix);
        check(std::isfinite(unmixed.residual) && unmixed.intensity[1] == 0. && unmixed.black[1] == 0., "no green field, no mix: "
              "a finite fit, green's intensity and black 0", unmixed.residual, 0.);
    }
    for (const std::array<double, 2>& size : { std::array<double, 2>{ { 0., 2.4 } }, std::array<double, 2>{ { -0., -0. } } }) {
        GF::FitOptions options;
        options.noGrainSize[1] = size;
        const GF::Fit same = GF::fit(noField, m, options);
        check(same.mix == zero.mix && same.sizeX[0] == zero.sizeX[0] && same.sizeY[2] == zero.sizeY[2] && !std::signbit(same.sizeX[1]),
              "no green field: a noGrainSize of 0 along one axis, or -0, is the same", same.mix, zero.mix);
    }
    // no green field under a blur of 1 pixel: its 0 along one axis is no field too (no autocorrelation of a 0 length)
    {
        Params blurredNone = none;
        blurredNone.blur = 1.;
        const GF::SampleStats s = measure( render(blurredNone, 128) );
        const GF::Fit both = GF::fit( s, m, greenSizeGiven(blurredNone) );
        GF::FitOptions oneAxis;
        oneAxis.noGrainSize[1] = { { 0., 2.4 } };
        const GF::Fit one = GF::fit(s, m, oneAxis);
        std::printf("no green field, blurred: blur %.4f, mix %.4f, residual %.5f\n", both.blurSigma, both.mix, both.residual);
        check(both.blurIdentified && std::isfinite(both.residual) && std::isfinite(both.sizeY[0]) && std::isfinite(both.mix),
              "no green field, blurred: noGrainSize 0, a finite fit", both.residual, 0.);
        bool same = one.mix == both.mix && one.residual == both.residual && one.intensity == both.intensity;
        for (int k : { 0, 2 }) { // (green's reported size is its |noGrainSize|)
            same = same && one.sizeX[k] == both.sizeX[k] && one.sizeY[k] == both.sizeY[k];
        }
        check(same, "no green field, blurred: a noGrainSize of 0 along one axis is the same", one.sizeY[0], both.sizeY[0]);
    }
    // under a blur of 1 pixel, with noGrainSize and without (the mean of the measured fields' lengths, blurred), on
    // fields of one size (3) and of the reported sizes
    for (const BlurCase& c : kGrainlessBlur) {
        Params b = p;
        if (c.equalSizes) {
            b.sizeX = b.sizeY = { { 3., 3., 3. } };
        }
        b.blur = 1.;
        const GF::Fit f = GF::fit( measure( render(b, 128) ), m, c.given ? greenSizeGiven(b) : GF::FitOptions() );
        const std::string where = std::string("grainless green, blurred, ") + (c.equalSizes ? "sizes 3, " : "reported sizes, ") +
                                  (c.given ? "with noGrainSize" : "without noGrainSize");
        double size = 0.;
        double intensity = 0.;
        for (int k : { 0, 2 }) {
            size = std::max( { size, std::fabs(f.sizeX[k] / b.sizeX[k] - 1.), std::fabs(f.sizeY[k] / b.sizeY[k] - 1.) } );
            intensity = std::max( intensity, std::fabs(f.intensity[k] / b.intensity[k] - 1.) );
        }
        const double green = std::max( std::fabs(f.sizeX[1] / b.sizeX[1] - 1.), std::fabs(f.sizeY[1] / b.sizeY[1] - 1.) );
        std::printf("%s: blur %.4f, mix %.4f, largest size error %.4f, intensity error %.4f, green's size %.4f x %.4f\n", where.c_str(),
                    f.blurSigma, f.mix, size, intensity, f.sizeX[1], f.sizeY[1]);
        check(f.blurIdentified && std::fabs(f.blurSigma - 1.) <= kGrainlessBlurSigma, where + ": the blur", f.blurSigma, 1.);
        check(std::fabs(f.mix - p.mix) <= c.mix, where + ": the mix", f.mix, p.mix);
        check(size <= c.size, where + ": the sizes of red and blue", size, c.size);
        check(intensity <= c.intensity, where + ": the intensities of red and blue", intensity, c.intensity);
        check(green <= c.green, where + ": green's size", f.sizeX[1], b.sizeX[1]);
    }
}

// Fit::noGrain, under the threshold of kMinGrainSigma: a green whose grain is float rounding (a black of 2e-7, which
// the float32 sample rounds to a sigma of at most 6e-8) has none, and its fit is that of a green without any grain,
// exactly; a single negative level (a float plate) with nonNegativeIntensity has grain, with intensity 0 and a black.
void
checkNoGrainFlag()
{
    Params p = grainlessGreen();
    const GF::Model& m = cachedModel(p);
    const GF::Fit exact = GF::fit(measure( render(p, 64) ), m);
    p.black[1] = 2e-7;
    const GF::SampleStats stats = measure( render(p, 64) );
    double largest = 0.;
    for (const GF::LevelStats& l : stats.levels) {
        largest = std::max(largest, l.sigma[1]);
    }
    std::printf("rounding: green's largest sigma %.3g\n", largest);
    check(largest > 0. && largest < GF::kMinGrainSigma, "rounding: green's sigma is float rounding", largest, GF::kMinGrainSigma);
    const GF::Fit f = GF::fit(stats, m);
    check(f.noGrain == std::array<bool, 3>{ { false, true, false } } && f.intensity[1] == 0. && f.black[1] == 0., "rounding: no grain in "
          "green, its intensity and black 0", f.black[1], 0.);
    check(f.sizeX == exact.sizeX && f.sizeY == exact.sizeY && f.mix == exact.mix && f.residual == exact.residual &&
          f.intensity == exact.intensity && f.black == exact.black, "rounding: the fit of a green without grain", f.mix, exact.mix);
    Params q;
    q.sizeX = q.sizeY = { { 3.34, 2.94, 2.55 } };
    GF::FitOptions options;
    options.nonNegativeIntensity = true;
    const GF::Fit negative = GF::fit(measure( render(q, 64, { -0.3 }) ), m, options);
    check(negative.noGrain == std::array<bool, 3>{} && negative.intensityAtZero == std::array<bool, 3>{ { true, true, true } } &&
          negative.intensity == std::array<double, 3>{} && negative.black[0] > 0. && negative.black[1] > 0. && negative.black[2] > 0.,
          "a single negative level: grain, with intensity 0 and a black", negative.black[0], 0.);
}

// A plate whose green and blue are 0 (a red plate): those channels have no signal, so their levels can't tell an
// intensity. The fit gives them an intensity of 0 and their mean amplitude as the black (noSignal), with finite sizes
// and skews, whether they have no grain at all (black 0) or the sample has grain over a clean source of 0 (as a red
// clean plate under a grey sample), at one level and at several; red is fitted on its own: its black fixed at 0 with
// one level, fitted with several. A green flat at 0.5 beside red and blue that spread: green's black alone is fixed
// at 0, its intensity is its amplitude over 0.5, and red and blue are fitted as usual. A clean plate that doesn't
// match the sample (a constant red 0.3, under a sample of grey strips): the strips are taken for grain, and red's and
// green's sizes come out at the lookup's coarse end, which aboveLimit says.
void
zeroGreenBlue(Sample& s,
              bool keepGrain)
{
    for (std::size_t i = 0; i < s.image.size(); i += 4) {
        for (std::size_t c = 1; c < 3; ++c) {
            s.image[i + c] = keepGrain ? s.image[i + c] - s.source[i + c] : 0.f;
            s.source[i + c] = 0.f;
        }
    }
}

// green: the grain alone, over a constant clean source of 0.5
void
flatGreen(Sample& s)
{
    for (std::size_t i = 0; i < s.image.size(); i += 4) {
        s.image[i + 1] = s.image[i + 1] - s.source[i + 1] + 0.5f;
        s.source[i + 1] = 0.5f;
    }
}

// a clean source that doesn't match the sample: red 0.3, green and blue 0
void
wrongSource(Sample& s)
{
    for (std::size_t i = 0; i < s.source.size(); i += 4) {
        s.source[i] = 0.3f;
        s.source[i + 1] = s.source[i + 2] = 0.f;
    }
}

void
checkNoSignal()
{
    Params p;
    p.sizeX = p.sizeY = { { 3.34, 2.94, 2.55 } };
    p.black = { { 0., 0.01, 0.01 } };
    const GF::Model& m = cachedModel(p);
    for (bool keepGrain : { false, true }) {
        for (const std::vector<double>& levels : { std::vector<double>{ 0.3 }, std::vector<double>( kLevels.begin(), kLevels.end() ) }) {
            const std::string where = std::string("no signal in green and blue (") + (keepGrain ? "grain" : "no grain") + ", " +
                                      std::to_string( levels.size() ) + " levels)";
            Sample s = render(p, 128, levels);
            zeroGreenBlue(s, keepGrain);
            const GF::Fit f = GF::fit(measure(s), m);
            const bool one = (levels.size() == 1);
            check(f.blackFixed == std::array<bool, 3>{ { one, false, false } } &&
                  f.noSignal == std::array<bool, 3>{ { false, true, true } },
                  where + ": red's black fixed with one level, no signal in green and blue");
            for (int k = 0; k < 3; ++k) {
                check(std::isfinite(f.sizeX[k]) && std::isfinite(f.sizeY[k]) && std::isfinite(f.skew[k]) && std::isfinite(f.black[k]),
                      where + ": finite size, skew and black, channel " + std::to_string(k), f.sizeX[k], p.sizeX[k]);
            }
            check(std::fabs(f.intensity[0] / p.intensity[0] - 1.) < 0.1 && std::fabs(f.black[0] - p.black[0]) <= 0.02, where + ": red",
                  f.intensity[0], p.intensity[0]);
            double meanLevel = 0.;
            for (double l : levels) {
                meanLevel += l / double( levels.size() ); // (as many pixels per level)
            }
            for (int k = 1; k < 3; ++k) {
                // the grain's own amplitude, l intensity + black, averaged over the levels
                const double amplitude = keepGrain ? meanLevel * p.intensity[k] + p.black[k] : 0.;
                check(f.intensity[k] == 0. && std::fabs(f.black[k] - amplitude) <= 0.1 * amplitude,
                      where + ": intensity 0 and black the mean amplitude, channel " + std::to_string(k), f.black[k], amplitude);
            }
            check(std::isfinite(f.residual) && std::isfinite(f.mix), where + ": finite residual and mix", f.residual);
            check(keepGrain || (f.mixFixed && f.mix == 0.), where + ": grain in red only: the mix is 0, not fitted", f.mix, 0.);
            check(f.noGrain == std::array<bool, 3>{ { false, !keepGrain, !keepGrain } }, where + ": no grain in green and blue unless kept");
        }
    }
    {
        Sample s = render(p, 128);
        flatGreen(s);
        const GF::Fit f = GF::fit(measure(s), m);
        check(f.blackFixed == std::array<bool, 3>{ { false, true, false } } && f.noSignal == std::array<bool, 3>{},
              "green flat at 0.5: only green's black fixed, no channel without signal");
        const double amplitude = 0.5 * p.intensity[1] + p.black[1];
        check(f.black[1] == 0. && std::fabs(f.intensity[1] - amplitude / 0.5) <= 0.1 * amplitude / 0.5,
              "green flat at 0.5: black 0, intensity the amplitude over 0.5", f.intensity[1], amplitude / 0.5);
        for (int k : { 0, 2 }) {
            check(std::fabs(f.intensity[k] / p.intensity[k] - 1.) < 0.1 && std::fabs(f.black[k] - p.black[k]) <= 0.02,
                  "green flat at 0.5: channel " + std::to_string(k) + " fitted", f.intensity[k], p.intensity[k]);
        }
        check(f.aboveLimit == std::array<bool, 3>{}, "green flat at 0.5: within the limits");
    }
    {
        Sample s = render(p, 128);
        wrongSource(s);
        const GF::Fit f = GF::fit(measure(s), m);
        // (blue's size, un-mixed with the mix that the strips give, about 0.76, comes out coarse but below that end)
        check(f.aboveLimit[0] && f.aboveLimit[1] && f.blackFixed[0] && !f.noSignal[0] && f.noSignal[1] && f.noSignal[2],
              "a clean plate that doesn't match: red's and green's sizes at the coarse end, red at one level, no signal in "
              "green and blue", f.sizeX[2], 100.);
    }
}

// FitOptions::nonNegativeIntensity: on grain whose amplitude falls with the level in green (a negative intensity),
// stays the same in red and rises in blue, the bound sets green's intensity to 0 and its black to the mean amplitude,
// the unbounded line's value at the pixel-weighted mean level, and leaves the other channels' fit as it is; off by
// default; on one level L > 0 (the black fixed at 0) it changes nothing; on one level L < 0 (a float plate, with an
// amplitude of 0.23 at -0.5, intensity -0.46 unbounded), intensity 0 and the black the amplitude, no longer fixed
// (before, the black stayed fixed at 0 and the grain was lost); with FitOptions::fixedBlack above the amplitude, it
// sets the negative intensities to 0 and keeps the black.
// The black of a single level at -0.5 with nonNegativeIntensity against the rendered amplitude, at most this far
// apart (relative; just above the largest measured, 0.011).
constexpr double kSingleNegativeBlack = 0.015;

void
checkNonNegativeIntensity()
{
    Params p;
    p.sizeX = p.sizeY = { { 3.34, 2.94, 2.55 } };
    p.intensity = { { 0., -0.02, 0.5 } };
    p.black = { { 0.05, 0.06, 0.01 } };
    const GF::Model& m = cachedModel(p);
    const GF::SampleStats stats = measure( render(p, 128) );
    const GF::Fit free = GF::fit(stats, m);
    check(free.intensity[1] < 0. && free.intensityAtZero == std::array<bool, 3>{}, "nonNegativeIntensity off: a negative intensity",
          free.intensity[1], p.intensity[1]);
    GF::FitOptions options;
    options.nonNegativeIntensity = true;
    const GF::Fit bound = GF::fit(stats, m, options);
    double levels = 0.;
    double pixels = 0.;
    for (const GF::LevelStats& l : stats.levels) {
        levels += double(l.pixelCount) * l.level[1];
        pixels += double(l.pixelCount);
    }
    const double meanAmplitude = free.black[1] + free.intensity[1] * levels / pixels;
    check(bound.intensity[1] == 0. && bound.intensityAtZero[1], "nonNegativeIntensity: green's intensity is 0", bound.intensity[1], 0.);
    check(std::fabs(bound.black[1] - meanAmplitude) <= 1e-12, "nonNegativeIntensity: green's black is the mean amplitude", bound.black[1],
          meanAmplitude);
    for (int k : { 0, 2 }) {
        const bool atZero = free.intensity[k] < 0.; // (red's slope is about 0, either sign)
        check(bound.intensityAtZero[k] == atZero && ( atZero || (bound.intensity[k] == free.intensity[k] && bound.black[k] == free.black[k]) ),
              "nonNegativeIntensity: channel " + std::to_string(k) + " as without it, unless negative", bound.intensity[k], free.intensity[k]);
    }
    check(bound.sizeX == free.sizeX && bound.sizeY == free.sizeY && bound.mix == free.mix && bound.residual == free.residual,
          "nonNegativeIntensity: the sizes, the mix and the residual are the same");
    const GF::SampleStats one = measure( render(p, 128, { 0.5 }) );
    const GF::Fit oneFree = GF::fit(one, m);
    const GF::Fit oneBound = GF::fit(one, m, options);
    check(oneBound.blackFixed == std::array<bool, 3>{ { true, true, true } } && oneBound.intensity == oneFree.intensity &&
          oneBound.black == oneFree.black && oneBound.intensityAtZero == std::array<bool, 3>{}, "nonNegativeIntensity, one level: unchanged");
    // one level at -0.5 with an amplitude of 0.23: the bound tells the intensity from the black, which keeps the grain
    Params floatPlate = p;
    floatPlate.intensity = { { 0., 0., 0. } };
    floatPlate.black = { { 0.23, 0.23, 0.23 } };
    const GF::SampleStats negative = measure( render(floatPlate, 128, { -0.5 }) );
    const GF::Fit negativeFree = GF::fit(negative, m);
    const GF::Fit negativeBound = GF::fit(negative, m, options);
    GF::FitOptions negativeFixed = options;
    negativeFixed.fixedBlack = 0.06;
    const GF::Fit negativeKept = GF::fit(negative, m, negativeFixed);
    std::printf("nonNegativeIntensity, one level at -0.5: blacks %.4f %.4f %.4f (unbounded intensities %.4f %.4f %.4f)\n",
                negativeBound.black[0], negativeBound.black[1], negativeBound.black[2], negativeFree.intensity[0],
                negativeFree.intensity[1], negativeFree.intensity[2]);
    for (int k = 0; k < 3; ++k) {
        const std::string where = "nonNegativeIntensity, one level at -0.5, channel " + std::to_string(k);
        check(negativeFree.intensity[k] < 0. && negativeFree.blackFixed[k] && negativeFree.black[k] == 0., where + ": unbounded, a "
              "negative intensity and the black fixed at 0", negativeFree.intensity[k], 0.);
        check(negativeBound.intensity[k] == 0. && negativeBound.intensityAtZero[k] && !negativeBound.blackFixed[k] &&
              std::fabs(negativeBound.black[k] / 0.23 - 1.) <= kSingleNegativeBlack, where + ": intensity 0, the black the "
              "amplitude", negativeBound.black[k], 0.23);
        check(negativeKept.intensity[k] == 0. && negativeKept.intensityAtZero[k] && negativeKept.blackFixed[k] &&
              negativeKept.black[k] == 0.06, where + ": a fixed black kept", negativeKept.black[k], 0.06);
    }
    // a fixed black of 0.06, above red's and blue's amplitude at the low levels: the bound keeps it
    GF::FitOptions fixedOptions;
    fixedOptions.fixedBlack = 0.06;
    const GF::Fit fixedFree = GF::fit(stats, m, fixedOptions);
    fixedOptions.nonNegativeIntensity = true;
    const GF::Fit fixedBound = GF::fit(stats, m, fixedOptions);
    check(fixedFree.intensity[1] < 0., "fixedBlack: a negative intensity", fixedFree.intensity[1], 0.);
    for (int k = 0; k < 3; ++k) {
        const bool atZero = fixedFree.intensity[k] < 0.;
        check(fixedBound.black[k] == 0.06 && fixedBound.intensityAtZero[k] == atZero &&
              fixedBound.intensity[k] == (atZero ? 0. : fixedFree.intensity[k]),
              "fixedBlack and nonNegativeIntensity: the black kept, the intensity of channel " + std::to_string(k) + " bounded",
              fixedBound.intensity[k], std::max(0., fixedFree.intensity[k]));
    }
}

// FitOptions::nonNegativeAmplitude.
// green's grain scaled by factor[strip] on each strip of side rows: grain whose amplitude isn't a line of the level
void
scaleGreenGrain(Sample& s,
                int side,
                const std::array<double, 4>& factor)
{
    for (int y = 0; y < s.height; ++y) {
        const double f = factor[std::size_t(y / side)];
        for (int x = 0; x < s.width; ++x) {
            const std::size_t i = (std::size_t(y) * std::size_t(s.width) + std::size_t(x)) * 4 + 1;
            s.image[i] = float(s.source[i] + (double(s.image[i]) - s.source[i]) * f);
        }
    }
}

// The factors of scaleGreenGrain() whose free line is negative at the highest level (a convex fall: 0.2, 0.05, 0.01,
// 0.005 of an amplitude of 0.05 at the levels 0.1 to 1), and at the lowest (a convex rise).
const std::array<double, 4> kFallingGreen = { { 4., 1., 0.2, 0.1 } };
const std::array<double, 4> kRisingGreen = { { 0.01, 0.04, 0.2, 4. } };

// A channel's points (level, amplitude, weight), and its free weighted least-squares line.
struct Points
{
    GF::LinePoints p;
    double squares(double I, double B) const
    {
        double sum = 0.;
        for (std::size_t i = 0; i < p.level.size(); ++i) {
            const double e = p.amplitude[i] - B - I * p.level[i];
            sum += p.weight[i] * e * e;
        }

        return sum;
    }

    void freeLine(double& I, double& B) const
    {
        double w = 0., l = 0., a = 0.;
        for (std::size_t i = 0; i < p.level.size(); ++i) {
            w += p.weight[i];
            l += p.weight[i] * p.level[i];
            a += p.weight[i] * p.amplitude[i];
        }
        l /= w;
        a /= w;
        double num = 0., den = 0.;
        for (std::size_t i = 0; i < p.level.size(); ++i) {
            num += p.weight[i] * (p.level[i] - l) * (p.amplitude[i] - a);
            den += p.weight[i] * (p.level[i] - l) * (p.level[i] - l);
        }
        I = num / den;
        B = a - I * l;
    }

    // whether black + L I >= -tolerance at every level of weight above 0 (a point of weight 0 bounds nothing)
    bool feasible(double I, double B, double tolerance = 0.) const
    {
        for (std::size_t i = 0; i < p.level.size(); ++i) {
            if (p.weight[i] > 0. && B + I * p.level[i] < -tolerance) {
                return false;
            }
        }

        return true;
    }
};

// The deterministic points of the brute-force check: 3 to 6 levels in [-1, 2], amplitudes in [-1, 1] (signed, so that
// both bounds can be active together), weights in [0.1, 3]; half of the sets also have a point of weight 0 outside
// that range (at -2.5 or 3.5), which must not move the bounds.
Points
randomPoints(std::uint32_t& state)
{
    const auto next = [&state]() {
        state = state * 1664525u + 1013904223u;

        return double(state >> 8) / double(1u << 24);
    };
    Points pts;
    const int n = 3 + int(next() * 4.);
    for (int i = 0; i < n; ++i) {
        pts.p.level.push_back(-1. + 3. * next());
        pts.p.amplitude.push_back(-1. + 2. * next());
        pts.p.weight.push_back(0.1 + 2.9 * next());
    }
    if (next() < 0.5) {
        const double level = (next() < 0.5) ? -2.5 : 3.5;
        pts.p.level.push_back(level);
        pts.p.amplitude.push_back(-1. + 2. * next());
        pts.p.weight.push_back(0.);
    }

    return pts;
}

// The least weighted squares over a grid of feasible lines (or intensities alone, at a fixed black): coarse, then
// refined around the best, to 1e-3.
double
bruteForce(const Points& pts,
           bool blackFixed,
           double fixedBlack,
           double* bestI,
           double* bestB)
{
    double best = std::numeric_limits<double>::infinity();
    double ci = 0., cb = blackFixed ? fixedBlack : 0.;
    for (const double step : { 0.2, 0.01, 0.001 }) {
        const double i0 = (step == 0.2) ? 0. : ci;
        const double b0 = (step == 0.2) ? 0. : cb;
        const int half = (step == 0.2) ? 100 : 100;
        double ni = ci, nb = cb;
        for (int j = -half; j <= half; ++j) {
            const double I = i0 + j * step;
            for (int k = blackFixed ? 0 : -half; k <= (blackFixed ? 0 : half); ++k) {
                const double B = blackFixed ? fixedBlack : b0 + k * step;
                if ( !pts.feasible(I, B) ) {
                    continue;
                }
                const double e = pts.squares(I, B);
                if (e < best) {
                    best = e;
                    ni = I;
                    nb = B;
                }
            }
        }
        ci = ni;
        cb = nb;
    }
    *bestI = ci;
    *bestB = cb;

    return best;
}

// boundAmplitude(): the free line where it is within the bound (unchanged, false); else a feasible line whose weighted
// squares are at most those of every feasible line of a brute-force grid (and near its best), with each KKT point the optimum
// on some of the cases (the bound at the lowest level, at the highest, both; and a fixed black's clamp).
void
checkBoundAmplitude()
{
    std::uint32_t state = 12345u;
    int unchanged = 0, low = 0, high = 0, both = 0, clamped = 0, refused = 0;
    for (int t = 0; t < 400; ++t) {
        const Points pts = randomPoints(state);
        const bool blackFixed = (t % 4 == 3);
        double I, B;
        if (blackFixed) {
            B = -0.5 + double(t % 7) / 6.; // (some below 0, some cases with no feasible intensity)
            double num = 0., den = 0.;
            for (std::size_t i = 0; i < pts.p.level.size(); ++i) {
                num += pts.p.weight[i] * pts.p.level[i] * (pts.p.amplitude[i] - B);
                den += pts.p.weight[i] * pts.p.level[i] * pts.p.level[i];
            }
            I = num / den;
        } else {
            pts.freeLine(I, B);
        }
        const double freeI = I, freeB = B;
        const bool bounded = GF::boundAmplitude(pts.p, blackFixed, I, B);
        const std::string id = "boundAmplitude case " + std::to_string(t);
        if ( pts.feasible(freeI, freeB) ) {
            check(!bounded && I == freeI && B == freeB, id + ": a free line within the bound is kept");
            ++unchanged;
            continue;
        }
        double bi, bb;
        const double brute = bruteForce(pts, blackFixed, freeB, &bi, &bb);
        if ( blackFixed && !std::isfinite(brute) ) {
            check(!bounded && I == freeI && B == freeB, id + ": no feasible intensity at the fixed black: unchanged");
            ++refused;
            continue;
        }
        const double e = pts.squares(I, B);
        check(bounded && pts.feasible(I, B, 1e-12), id + ": bounded, and within the bound", I, B);
        // (the grid's best is at most 1e-3 from the bound, so its squares are a little above the optimum's)
        check(e <= brute + 1e-12 && brute - e <= 1e-2 * (1. + brute), id + ": the least squares of the brute force", e, brute);
        if (blackFixed) {
            check(B == freeB, id + ": the fixed black kept", B, freeB);
            ++clamped;
            continue;
        }
        double lo = pts.p.level[0], hi = lo; // (the first point has a weight above 0)
        for (std::size_t i = 0; i < pts.p.level.size(); ++i) {
            if (pts.p.weight[i] <= 0.) {
                continue;
            }
            const double L = pts.p.level[i];
            lo = std::min(lo, L);
            hi = std::max(hi, L);
        }
        const bool atLo = std::fabs(B + I * lo) <= 1e-12, atHi = std::fabs(B + I * hi) <= 1e-12;
        both += (atLo && atHi);
        low += (atLo && !atHi);
        high += (atHi && !atLo);
        check(atLo || atHi, id + ": a bound active");
    }
    std::printf("boundAmplitude: %d unchanged, %d low, %d high, %d both, %d clamped, %d refused\n", unchanged, low, high, both,
                clamped, refused);
    check(unchanged > 0 && low > 0 && high > 0 && both > 0 && clamped > 0 && refused > 0, "boundAmplitude: every case met");
    // two analytic optima: two points below 0 give Intensity = Black = 0, both bounds active (the line through each
    // edge alone is infeasible at the other)
    {
        Points pts;
        pts.p = { { 0.1, 1. }, { -1., -2. }, { 1., 1. } };
        double I, B;
        pts.freeLine(I, B);
        check(GF::boundAmplitude(pts.p, false, I, B) && I == 0. && B == 0., "boundAmplitude: amplitudes below 0 give 0", I, B);
    }
    {
        // a single bound: the least squares through (lo, 0), sum w (L - lo) a / sum w (L - lo)^2
        Points pts;
        pts.p = { { 0., 1., 2. }, { 0., 0., 3. }, { 1., 1., 1. } };
        double I, B;
        pts.freeLine(I, B); // I = 1.5, B = -0.5: negative at 0
        check(GF::boundAmplitude(pts.p, false, I, B) && std::fabs(I - 6. / 5.) <= 1e-15 && B == 0.,
              "boundAmplitude: the bound at the lowest level, analytic", I, 6. / 5.);
    }
    {
        // a fixed black below 0 and a level exactly 0, where no intensity keeps the amplitude at 0 or above: the line is
        // left as it is, not bounded (random levels are never exactly 0)
        Points pts;
        pts.p = { { 0., 0.5, 1. }, { 0., 0.2, 0.4 }, { 1., 1., 1. } };
        double I = 0.5, B = -0.1;
        check(!GF::boundAmplitude(pts.p, true, I, B) && I == 0.5 && B == -0.1,
              "boundAmplitude: a fixed black below 0 at level 0 is refused", I, B);
    }
    {
        // no grain (Fit::noGrain: every amplitude of weight above 0 is 0) at a fixed black below 0: no intensity, no
        // bound; a point of weight 0 with an amplitude doesn't count as grain
        Points pts;
        pts.p = { { 0.2, 0.5, 0.8 }, { 0., 0., 1. }, { 100., 100., 0. } };
        double I = 0., B = -0.1;
        check(!GF::boundAmplitude(pts.p, true, I, B) && I == 0. && B == -0.1,
              "boundAmplitude: no grain at a fixed black below 0 is not bounded", I, B);
    }
}

void
checkNonNegativeAmplitude()
{
    Params p;
    p.sizeX = p.sizeY = { { 3.34, 2.94, 2.55 } };
    p.intensity = { { 0.5, 0., 1. } };
    p.black = { { 0.02, 0.05, 0. } };
    const GF::Model& m = cachedModel(p);
    GF::FitOptions options;
    options.nonNegativeAmplitude = true;
    for (int falling = 0; falling < 2; ++falling) {
        Sample s = render(p, 128);
        scaleGreenGrain(s, 128, falling ? kFallingGreen : kRisingGreen);
        const GF::SampleStats stats = measure(s);
        const GF::Fit free = GF::fit(stats, m);
        const GF::Fit bound = GF::fit(stats, m, options);
        const std::string id = falling ? "nonNegativeAmplitude, falling green" : "nonNegativeAmplitude, rising green";
        double lo = std::numeric_limits<double>::infinity(), hi = -lo; // (the measured levels' range)
        for (const GF::LevelStats& l : stats.levels) {
            lo = std::min(lo, l.level[1]);
            hi = std::max(hi, l.level[1]);
        }
        const double edge = falling ? hi : lo;
        const double other = falling ? lo : hi;
        check(free.amplitudeBounded == std::array<bool, 3>{} && free.black[1] + free.intensity[1] * edge < 0.,
              id + ": off, the free line is negative at the edge", free.black[1] + free.intensity[1] * edge, 0.);
        check(bound.amplitudeBounded == std::array<bool, 3>{ { false, true, false } }, id + ": green bounded");
        // (0 within the rounding of the product: black is -edge times intensity)
        check(std::fabs(bound.black[1] + bound.intensity[1] * edge) <= 1e-15 * std::fabs(bound.black[1]) &&
              bound.black[1] + bound.intensity[1] * other > 0.,
              id + ": the amplitude 0 at the edge, above 0 at the other", bound.black[1] + bound.intensity[1] * other, 0.);
        check(falling ? (bound.intensity[1] < 0.) : (bound.intensity[1] > 0.), id + ": the slope's sign kept", bound.intensity[1], 0.);
        check(bound.intensityAtZero == std::array<bool, 3>{}, id + ": no intensity at 0");
        for (int k : { 0, 2 }) {
            check(bound.intensity[k] == free.intensity[k] && bound.black[k] == free.black[k],
                  id + ": channel " + std::to_string(k) + " as without it");
        }
        check(bound.sizeX == free.sizeX && bound.sizeY == free.sizeY && bound.mix == free.mix && bound.residual == free.residual,
              id + ": the sizes, the mix and the residual are the same");
        // a fixed black of 0: the intensity is bounded alone, to 0 (L I >= 0 at 0.1 and 1)
        GF::FitOptions fixed = options;
        fixed.fixedBlack = 0.;
        const GF::Fit f = GF::fit(stats, m, fixed);
        GF::FitOptions fixedFree;
        fixedFree.fixedBlack = 0.;
        const GF::Fit fFree = GF::fit(stats, m, fixedFree);
        const bool negative = fFree.intensity[1] < 0.;
        check(f.black[1] == 0. && f.amplitudeBounded[1] == negative && f.intensityAtZero[1] == negative &&
              f.intensity[1] == (negative ? 0. : fFree.intensity[1]), id + ": a fixed black of 0 bounds the intensity at 0",
              f.intensity[1], fFree.intensity[1]);
    }
    // a free line with a negative intensity and a black above 0, within the bound over the levels: unchanged
    {
        Params q = p;
        q.intensity = { { 0., -0.02, 0.5 } };
        q.black = { { 0.05, 0.06, 0.01 } };
        const GF::SampleStats stats = measure( render(q, 128) );
        const GF::Fit free = GF::fit(stats, m);
        const GF::Fit bound = GF::fit(stats, m, options);
        check(free.intensity[1] < 0. && bound.intensity == free.intensity && bound.black == free.black &&
              bound.amplitudeBounded == std::array<bool, 3>{}, "nonNegativeAmplitude: a falling line above 0 kept", bound.intensity[1],
              free.intensity[1]);
        // one level (the black fixed at 0): unchanged
        const GF::SampleStats one = measure( render(q, 128, { 0.5 }) );
        const GF::Fit oneFree = GF::fit(one, m);
        const GF::Fit oneBound = GF::fit(one, m, options);
        check(oneBound.intensity == oneFree.intensity && oneBound.black == oneFree.black &&
              oneBound.amplitudeBounded == std::array<bool, 3>{}, "nonNegativeAmplitude, one level: unchanged");
    }
    {
        GF::FitOptions both = options;
        both.nonNegativeIntensity = true;
        bool refused = false;
        try {
            GF::fit(measure( render(p, 64) ), m, both);
        } catch (const GF::SampleError&) {
        } catch (const std::invalid_argument&) {
            refused = true;
        }
        check(refused, "nonNegativeAmplitude with nonNegativeIntensity: an invalid argument");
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

// The round trip under a blur: the generator at the fitted parameters, blurred by the fitted blur (none unless
// identified), on another seed, against the blurred sample: compare() finds at most 2 of its 792 statistics out of
// tolerance, within the lookup's blurs and past its top, where the blur is not identified. It prints the counts,
// and the baseline: the failures of the generator's own parameters on that seed (at compare()'s 4 standard errors,
// about 0.05 of the 792 are expected out of tolerance by chance). Up to 2 is a small real departure: the size and
// intensity errors under a blur comparable to the size.
void
checkBlurRoundTrip()
{
    struct Case
    {
        double size;
        double blur;
        double irregularity;
    };
    const Case cases[] = { { 1.5, 1., 0.3 }, { 3., 1.5, 0.3 }, { 8., 0.5, 0.3 }, { 1.5, 2., 0.3 }, { 3., 2., 0.3 },
                           { 1.5, 2.5, 0.3 }, { 1.5, 2.5, 0.6 }, { 3., 3., 0.3 }, { 1.5, 3.5, 0.3 }, { 1.5, 3.5, 0.6 } };
    std::printf("blur round trip, side 128 (irregularity: compare() failures of the fit's render out of the statistics, of the"
                " generator's own render, fitted blur, sizes read, residual):");
    for (const Case& c : cases) {
        Params p;
        p.irregularity = c.irregularity;
        p.sizeX = p.sizeY = { { c.size, c.size, c.size } };
        p.blur = c.blur;
        GF::MeasureOptions options;
        options.maxLag = GF::kBlurLags;
        const GF::SampleStats expected = measure(render(p, 128), options);
        const GF::Fit f = GF::fit( expected, cachedModel(p) );
        Params q = p;
        q.sizeX = f.sizeX;
        q.sizeY = f.sizeY;
        q.intensity = f.intensity;
        q.black = f.black;
        q.mix = f.mix;
        q.blur = f.blurSigma;
        q.seed = 271.;
        const GF::Comparison r = GF::compare(expected, measure(render(q, 128), options));
        Params same = p; // the baseline: the generator's own parameters, on that seed
        same.seed = q.seed;
        const GF::Comparison baseline = GF::compare(expected, measure(render(same, 128), options));
        const auto sizes = std::minmax( { f.sizeX[0], f.sizeX[1], f.sizeX[2], f.sizeY[0], f.sizeY[1], f.sizeY[2] } );
        std::printf(" size %g, blur %g, %g: %zu of %zu, %zu, %.2f%s, %.2f to %.2f, %.4f", c.size, c.blur, c.irregularity, r.failures.size(),
                    r.statistics, baseline.failures.size(), f.blurSigma, f.blurIdentified ? "" : f.blurAmbiguous ? " (ambiguous)" : " (none)",
                    sizes.first, sizes.second, f.residual);
        for (const std::string& failure : r.failures) {
            std::printf(" [%s]", failure.c_str()); // which statistic fails, for the doc's round-trip table
        }
        std::printf(";");
        char where[96];
        std::snprintf(where, sizeof(where), "blur round trip, size %g, blur %g, irregularity %g", c.size, c.blur, c.irregularity);
        check(r.failures.size() <= 2, std::string(where) + (r.failures.empty() ? std::string() : ": " + r.failures.front()), double( r.failures.size() ), 2.);
        if (c.blur > GF::kBlurSigmaMax) {
            check(!f.blurIdentified, std::string(where) + ": a blur past the lookup's top is not identified");
        }
    }
    std::printf("\n");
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
    check(throws([&] { GF::measure(frames, 1, frames, 4, 4, 16, 2, GF::MeasureOptions()); }), "measure with 2 components throws");
    check(throws([&] { GF::measure(frames, 0, frames, 4, 4, 16, 4, GF::MeasureOptions()); }), "measure without a frame throws");
    check(throws([&] { GF::measure(frames, 1, frames, 4, 4, -15, 4, GF::MeasureOptions()); }), "measure with short rows throws");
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
    for (double size : { -1., std::numeric_limits<double>::quiet_NaN() }) {
        GF::FitOptions options;
        options.noGrainSize[1] = { { 1., size } };
        check(throws([&] { GF::fit(stats, m, options); }), "fit with a noGrainSize of " + std::to_string(size) + " throws");
    }
    // a sample without grain (its clean source as the sample): a SampleError, for the user
    const Sample s = render(p, 64, { 0.5 });
    const float* clean[1] = { s.source.data() };
    const GF::SampleStats none = GF::measure(clean, 1, clean, s.width, s.height, std::ptrdiff_t(s.width) * 4, 4);
    std::string message;
    try {
        GF::fit(none, m);
    } catch (const GF::SampleError& e) {
        message = e.what();
    }
    check(message == kNoGrain, "fit of a sample without grain: "
          "SampleError, \"" + message + "\"");
    // a float plate at the level 100 that differs from its clean plate by float rounding (1 ulp up or down, a sigma
    // of about 8e-6, 8e-8 of the level): no grain either, as the threshold scales with the level
    std::vector<float> plate(std::size_t(64) * 64 * 4, 100.f);
    std::vector<float> rounded = plate;
    for (std::size_t i = 0; i < rounded.size(); ++i) {
        if (i % 4 != 3) {
            const std::uint32_t h = (std::uint32_t(i) * 2654435761u) >> 29; // 0 to 7
            rounded[i] = (h < 3) ? std::nextafter(100.f, 0.f) : (h < 6) ? std::nextafter(100.f, 200.f) : 100.f;
        } else {
            plate[i] = rounded[i] = 1.f;
        }
    }
    const float* plateFrames[1] = { rounded.data() };
    const float* plateSources[1] = { plate.data() };
    const GF::SampleStats bright = GF::measure(plateFrames, 1, plateSources, 64, 64, 64 * 4, 4);
    message.clear();
    try {
        GF::fit(bright, m);
    } catch (const GF::SampleError& e) {
        message = e.what();
    }
    check(message == kNoGrain, "fit of float rounding at the level 100: SampleError, \"" + message + "\"");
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
        std::vector<double> corr;
        std::vector<double> ax;
        std::vector<double> ay;
        std::vector<double> fc;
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
        bool moving = false; // the second frame has the strips in the reverse order, and its own source
        bool noSignal = false; // green and blue: the grain alone, over a source of 0 (zeroGreenBlue())
        bool flatGreen = false; // green: the grain alone, over a source of 0.5 (flatGreen())
        bool wrongSource = false; // a constant clean source, red 0.3 (wrongSource())
        const std::array<double, 4>* greenFactors = nullptr; // green's grain scaled per strip (scaleGreenGrain())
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
    // a moving plate: two frames with the strips in another order, each with its own clean source
    p = Params();
    p.sizeX = p.sizeY = { { 3.34, 2.94, 2.55 } };
    {
        Case moving = { "moving_source", p, 64, true, 2 };
        moving.moving = true;
        cases.push_back(moving);
    }
    // blurred grain
    p = Params();
    p.sizeX = p.sizeY = { { 3., 3., 3. } };
    p.blur = 1.;
    p.mix = 0.4;
    cases.push_back( { "blurred", p, 128, true, 1 } );
    // a blur past the lookup's top: ambiguous
    p = Params();
    p.sizeX = p.sizeY = { { 1.5, 1.5, 1.5 } };
    p.blur = 3.5;
    p.irregularity = 0.3;
    cases.push_back( { "blur_past_top", p, 128, true, 1 } );
    // a plate whose green and blue are 0
    p = Params();
    p.sizeX = p.sizeY = { { 3.34, 2.94, 2.55 } };
    {
        Case noSignal = { "no_signal", p, 64, true, 1 };
        noSignal.noSignal = true;
        cases.push_back(noSignal);
    }
    // a green flat at 0.5, and a clean plate that doesn't match the sample
    {
        Case flat = { "flat_green", p, 64, true, 1 };
        flat.flatGreen = true;
        cases.push_back(flat);
        Case wrong = { "wrong_source", p, 64, true, 1 };
        wrong.wrongSource = true;
        cases.push_back(wrong);
    }
    // grain whose amplitude falls with the level in green: a negative intensity, which FitOptions::nonNegativeIntensity
    // bounds (every case also records the fit with it)
    p = Params();
    p.sizeX = p.sizeY = { { 3.34, 2.94, 2.55 } };
    p.intensity = { { 0., -0.02, 0.5 } };
    p.black = { { 0.05, 0.06, 0.01 } };
    cases.push_back( { "negative_intensity", p, 64, true, 1 } );
    // a channel without grain at any level (green) under a mix, blurred, and without a green field at all (every case
    // also records the fit with FitOptions::noGrainSize in green, its rendered size or 0 without a field, ignored where
    // green has grain)
    p = grainlessGreen();
    cases.push_back( { "grainless_green", p, 128, true, 1 } );
    p.blur = 1.;
    cases.push_back( { "grainless_green_blurred_reported", p, 128, true, 1 } );
    p.sizeX = p.sizeY = { { 3., 3., 3. } };
    cases.push_back( { "grainless_green_blurred", p, 128, true, 1 } );
    p = grainlessGreen();
    p.absent[1] = true;
    cases.push_back( { "absent_green", p, 128, true, 1 } );
    // green's grain only float rounding (no grain), and a single negative level (with grain)
    p = grainlessGreen();
    p.black[1] = 2e-7;
    cases.push_back( { "rounding_green", p, 64, true, 1 } );
    p = Params();
    p.sizeX = p.sizeY = { { 3.34, 2.94, 2.55 } };
    cases.push_back( { "negative_level", p, 64, true, 1, { -0.3 } } );
    // green's amplitude falling (rising) convexly with the level: nonNegativeAmplitude's bound at the highest
    // (lowest) level (every case also records the fit with it)
    p = Params();
    p.sizeX = p.sizeY = { { 3.34, 2.94, 2.55 } };
    p.intensity = { { 0.5, 0., 1. } };
    p.black = { { 0.02, 0.05, 0. } };
    {
        Case falling = { "amplitude_bound_high", p, 64, true, 1 };
        falling.greenFactors = &kFallingGreen;
        cases.push_back(falling);
        Case rising = { "amplitude_bound_low", p, 64, true, 1 };
        rising.greenFactors = &kRisingGreen;
        cases.push_back(rising);
    }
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
            std::vector<double> levels = c.levels;
            if (c.moving && f == 1) {
                std::reverse( levels.begin(), levels.end() );
            }
            samples.push_back( render(q, c.side, levels) );
            if (c.noSignal) {
                zeroGreenBlue(samples.back(), true);
            }
            if (c.flatGreen) {
                flatGreen(samples.back());
            }
            if (c.wrongSource) {
                wrongSource(samples.back());
            }
            if (c.greenFactors) {
                scaleGreenGrain(samples.back(), c.side, *c.greenFactors);
            }
        }
        if (c.nanPixel) {
            samples.front().image[(std::size_t(100) * std::size_t(c.side) + 20) * 4 + 1] = std::numeric_limits<float>::quiet_NaN();
        }
        const Sample& s = samples.front();
        GF::MeasureOptions options;
        if (!c.withSource) {
            options.localMeanRadius = 8;
        }
        if (c.frames > 1) {
            options.frameLags = { 1 };
        }
        std::vector<const float*> frames;
        std::vector<const float*> sources;
        for (const Sample& f : samples) {
            frames.push_back( f.image.data() );
            sources.push_back( f.source.data() );
        }
        const GF::SampleStats stats = GF::measure(frames.data(), c.frames, c.withSource ? sources.data() : nullptr, s.width, s.height,
                                                  std::ptrdiff_t(s.width) * 4, 4, options);
        const GF::Model& m = cachedModel(c.p);
        const GF::Fit f = GF::fit(stats, m);
        GF::FitOptions nonNegative;
        nonNegative.nonNegativeIntensity = true;
        const GF::Fit n = GF::fit(stats, m, nonNegative);
        nonNegative.fixedBlack = 0.06;
        const GF::Fit nf = GF::fit(stats, m, nonNegative);
        GF::FitOptions amplitudeBound;
        amplitudeBound.nonNegativeAmplitude = true;
        const GF::Fit na = GF::fit(stats, m, amplitudeBound);
        const GF::Fit g = GF::fit( stats, m, greenSizeGiven(c.p) );
        if ( first.levels.empty() ) {
            first = stats;
        }
        const GF::Comparison cmp = GF::compare(first, stats);
        // the frames, then their sources: float32 RGBA, row by row
        const std::string base = directory + "/" + c.name;
        std::FILE* raw = std::fopen( (base + ".f32").c_str(), "wb" );
        for (const Sample& g : samples) {
            std::fwrite(g.image.data(), sizeof(float), g.image.size(), raw);
        }
        for (const Sample& g : samples) {
            std::fwrite(g.source.data(), sizeof(float), g.source.size(), raw);
        }
        std::fclose(raw);
        std::FILE* out = std::fopen( (base + ".json").c_str(), "w" );
        std::fprintf(out, "{\"width\": %d, \"height\": %d, \"frames\": %d, \"with_source\": %s, \"local_mean_radius\": %d,\n",
                     s.width, s.height, c.frames, c.withSource ? "true" : "false", options.localMeanRadius);
        std::fprintf(out, "\"frame_lags\": [%s], \"irregularity\": %.17g, \"seed\": %.17g,\n", (c.frames > 1) ? "1" : "", c.p.irregularity, c.p.seed);
        for (int k = 0; k < 3; ++k) {
            const std::string pre = "plane" + std::to_string(k) + "_";
            std::fprintf(out, "\"%svariance\": %.17g,\n", pre.c_str(), m.planes[k].variance);
            writeArray(out, (pre + "rho_x").c_str(), m.planes[k].rhoX);
            writeArray(out, (pre + "rho_y").c_str(), m.planes[k].rhoY);
            writeArray(out, (pre + "rho").c_str(), m.planes[k].rho);
        }
        writeStats(out, "levels", stats);
        writeArray( out, "size_x", std::vector<double>( f.sizeX.begin(), f.sizeX.end() ) );
        writeArray( out, "size_y", std::vector<double>( f.sizeY.begin(), f.sizeY.end() ) );
        writeArray( out, "below_limit", { double(f.belowLimit[0]), double(f.belowLimit[1]), double(f.belowLimit[2]) } );
        writeArray( out, "above_limit", { double(f.aboveLimit[0]), double(f.aboveLimit[1]), double(f.aboveLimit[2]) } );
        writeArray( out, "blur", { f.blurSigma, double(f.blurIdentified), double(f.blurAmbiguous), f.blurEvidence } );
        writeArray( out, "intensity", std::vector<double>( f.intensity.begin(), f.intensity.end() ) );
        writeArray( out, "black", std::vector<double>( f.black.begin(), f.black.end() ) );
        writeArray( out, "skew", std::vector<double>( f.skew.begin(), f.skew.end() ) );
        for (const auto& bound : { std::make_pair("non_negative", n), std::make_pair("fixed_black_non_negative", nf),
                                   std::make_pair("non_negative_amplitude", na) }) {
            const std::string key = bound.first;
            const GF::Fit& b = bound.second;
            writeArray( out, (key + "_intensity").c_str(), std::vector<double>( b.intensity.begin(), b.intensity.end() ) );
            writeArray( out, (key + "_black").c_str(), std::vector<double>( b.black.begin(), b.black.end() ) );
            writeArray( out, (key + "_at_zero").c_str(),
                        { double(b.intensityAtZero[0]), double(b.intensityAtZero[1]), double(b.intensityAtZero[2]) } );
            writeArray( out, (key + "_bounded").c_str(),
                        { double(b.amplitudeBounded[0]), double(b.amplitudeBounded[1]), double(b.amplitudeBounded[2]) } );
        }
        const GF::FitOptions given = greenSizeGiven(c.p);
        writeArray( out, "given_size", { (*given.noGrainSize[1])[0], (*given.noGrainSize[1])[1] } );
        writeArray( out, "given_size_x", std::vector<double>( g.sizeX.begin(), g.sizeX.end() ) );
        writeArray( out, "given_size_y", std::vector<double>( g.sizeY.begin(), g.sizeY.end() ) );
        writeArray( out, "given_fit", { g.mix, g.residual, g.blurSigma, double(g.blurIdentified) } );
        writeArray( out, "black_fixed", { double(f.blackFixed[0]), double(f.blackFixed[1]), double(f.blackFixed[2]) } );
        writeArray( out, "no_signal", { double(f.noSignal[0]), double(f.noSignal[1]), double(f.noSignal[2]) } );
        writeArray( out, "no_grain", { double(f.noGrain[0]), double(f.noGrain[1]), double(f.noGrain[2]) } );
        std::fprintf(out, "\"mix\": %.17g, \"mix_fixed\": %s, \"residual\": %.17g,\n", f.mix, f.mixFixed ? "true" : "false", f.residual);
        std::fprintf(out, "\"compare_first\": {\"pass\": %s, \"failures\": %zu, \"statistics\": %zu}}\n", cmp.pass ? "true" : "false",
                     cmp.failures.size(), cmp.statistics);
        std::fclose(out);
        std::fprintf(index, "%s\n", c.name);
    }
    std::fclose(index);
    // boundAmplitude() on the point sets of checkBoundAmplitude(): their points, their line before and after, and
    // whether a bound is active
    std::FILE* lines = std::fopen( (directory + "/bounded_lines.json").c_str(), "w" );
    if (!lines) {
        return false;
    }
    std::fprintf(lines, "[\n");
    std::uint32_t state = 12345u;
    for (int t = 0; t < 40; ++t) {
        const Points pts = randomPoints(state);
        const bool blackFixed = (t % 4 == 3);
        double I, B;
        if (blackFixed) {
            B = -0.5 + double(t % 7) / 6.;
            double num = 0., den = 0.;
            for (std::size_t i = 0; i < pts.p.level.size(); ++i) {
                num += pts.p.weight[i] * pts.p.level[i] * (pts.p.amplitude[i] - B);
                den += pts.p.weight[i] * pts.p.level[i] * pts.p.level[i];
            }
            I = num / den;
        } else {
            pts.freeLine(I, B);
        }
        const double freeI = I, freeB = B;
        const bool bounded = GF::boundAmplitude(pts.p, blackFixed, I, B);
        std::fprintf(lines, "{");
        writeArray(lines, "level", pts.p.level);
        writeArray(lines, "amplitude", pts.p.amplitude);
        writeArray(lines, "weight", pts.p.weight);
        std::fprintf(lines, "\"black_fixed\": %s,\n", blackFixed ? "true" : "false");
        writeArray(lines, "free", { freeI, freeB });
        writeArray(lines, "bounded_line", { I, B, double(bounded) }, false);
        std::fprintf(lines, "}%s\n", (t + 1 < 40) ? "," : "");
    }
    std::fprintf(lines, "]\n");
    std::fclose(lines);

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
    checkErrors();
    checkPlaneStats();
    checkLimit();
    checkOptions();
    checkNoGrainLevel();
    checkGrainlessChannel();
    checkNoGrainFlag();
    checkNoSignal();
    checkNonNegativeIntensity();
    checkBoundAmplitude();
    checkNonNegativeAmplitude();
    checkNonFinite();
    checkCompare();
    checkSnappedEdges();
    checkAccuracy();
    checkBlur();
    checkBlurRoundTrip();
    std::printf("grain fit: %.1f s\n", seconds(start));

    return SxCheck::summary("grain fit");
}
