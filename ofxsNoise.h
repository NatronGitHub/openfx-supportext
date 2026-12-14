/* -*- mode: c++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4; -*- */
/* ***** BEGIN LICENSE BLOCK *****
 * This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
 * (C) 2018-2026 The Natron Developers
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
 * Lattice gradient noise and its fractal sums (header only).
 *
 * The noise is Ken Perlin's gradient noise: "An image synthesizer" (SIGGRAPH 1985) and
 * "Improving noise" (SIGGRAPH 2002), with the cubic fade 3t^2 - 2t^3 of the 1985 paper, and a public
 * integer hash (lowbias32) instead of a permutation table. In 3D the gradients are the 12 cube edge
 * vectors of the 2002 paper (16 entries, 4 of them repeated); the 1D and 2D noises have their own
 * 8 gradients, which give the distributions of the reference's 1D and 2D noises (measured), and 4D
 * the 32 hypercube edge vectors.
 * The gradient index is the chained hash of all the lattice coordinates, so the lattice repeats only
 * every 2^32 cells along each axis: an animated z does not loop. Measured: the 3D std is 0.258
 * (kurtosis 2.64), the correlation of noise(p) and noise(p + (0, 0, 1)) is -0.025, and the 4D std is
 * 0.272.
 * Periods (NoisePeriod): a period of P cells along an axis takes each lattice coordinate along it
 * modulo P before the hash, so that the noise at in + P (along that axis) is the noise at in (bit for
 * bit where in + P is exact in double, else within the rounding of in + P), and the other axes don't
 * repeat; 0 (the default) is aperiodic, the lattice above, bit for bit. fbm and
 * turbulence loop with the same period only if the lacunarity is an integer (octave i moves by
 * P lacunarity^i cells, a multiple of P only then). A lattice that the caller rotates (a plug-in's
 * rotation, which mixes the axes) hides the period.
 * A period along x, y or w keeps the statistics of the lattice above, and so does a period along z
 * that is not a multiple of the gradient table's size (16 entries in 3D, 32 in 4D). A period along z
 * that is a multiple of it (3D and 4D) also changes the lattice along z: z, in [0, P), is left out
 * of the hash chain and added to the hash of the other coordinates, not hashed again, so the corners
 * next to each other along z take consecutive table entries, the wrap included, and the noise also
 * repeats every 16 (32 in 4D) cells. Consecutive entries of the 3D table are negatively correlated
 * (their mean dot product is -0.31, against 2 for an entry with itself), so z neighbours partly
 * cancel. Measured: the 3D std is 0.229 (kurtosis 2.92) and the correlation of noise(p) and
 * noise(p + (0, 0, 1)) is -0.28; in 4D the std is 0.279. In 3D this is the reference host's lattice:
 * its Noise repeats every 16 cells along z when its lattice is not rotated (measured: at zoffset + 16,
 * within 5e-6, and not at + 8 or + 16.5; its default rotation hides it), with these statistics, so a
 * converted graph uses the periods (0, 0, 16). With any other period along z, the corners on each
 * side of the wrap could not take consecutive entries, and the statistics would change in that cell,
 * so those periods keep the hashed lattice.
 * The API has the shape of SeExpr's noise functions (SeNoise): the input and output dimensions are
 * template parameters, and the vectors are arrays of double.
 *
 *   uint32_t hash32(uint32_t v, uint32_t seed = 0)
 *       lowbias32(v ^ seed).
 *   void noise<dIn, dOut>(const double* in, double* out, uint32_t seed = 0,
 *                         const NoisePeriod& period = NoisePeriod())
 *       gradient noise at in (dIn = 1 to 4), within +-1 (1D, 2D), about +-1 (3D) or about +-1.5 (4D)
 *       (see noise()), 0 at the lattice points;
 *       each of the dOut (1 to 3) components is an independent noise.
 *   void fbm<dIn, dOut>(const double* in, double* out, int octaves, double lacunarity, double gain,
 *                       uint32_t seed = 0, const NoisePeriod& period = NoisePeriod())
 *       the fractal sum of octaves noises, octave i at in * lacunarity^i with the weight gain^i.
 *   void turbulence<dIn, dOut>(... the same arguments ...)
 *       the same sum of the absolute values of the noises.
 *   int nyquistOctaves(int octaves, double lacunarity, double cellsPerPixel)
 *       how many of the octaves to compute: up to the first one past the Nyquist limit.
 *
 * Reproducibility: the values are frozen (plug-ins' rendered output depends on them) to about 1e-15,
 * not bit for bit, across compilers and platforms: whether the compiler contracts a * b + c into a
 * fused multiply-add (arm64 does by default, x86_64 without FMA cannot) changes the last bits.
 */

#ifndef openfx_supportext_ofxsNoise_h
#define openfx_supportext_ofxsNoise_h

#include <cassert>
#include <cmath>
#include <stdint.h> // uint32_t, int64_t

namespace OFX {
namespace Noise {
// lowbias32, a public-domain 32-bit integer mixer (Chris Wellons, "Prospecting for Hash Functions",
// https://nullprogram.com/blog/2018/07/31/), of v ^ seed.
inline uint32_t
hash32(uint32_t v,
       uint32_t seed = 0)
{
    v ^= seed;
    v ^= v >> 16;
    v *= 0x7feb352dU;
    v ^= v >> 15;
    v *= 0x846ca68bU;
    v ^= v >> 16;

    return v;
}

// Beyond this lattice coordinate, the noise is 0: the double has no fraction left there, and the
// lattice index would overflow.
inline constexpr double kMaxCoord = 1e15;

// The periods of the lattice along x, y, z and w, in lattice cells (see the header comment): 0 is
// aperiodic, and no period is negative. The axes beyond the noise's dimension are ignored.
//     NoisePeriod{ { 0, 0, 16 } } // repeats every 16 cells along z
struct NoisePeriod
{
    int cells[4] = { 0, 0, 0, 0 };
};

namespace detail {
// The gradients of the 1D noise: +-2 (3/8 each) and 0 (1/4), twice the x component of a uniform
// choice of kGradients2, as the reference's 1D noise (measured).
inline constexpr double kGradients1[8] = { 2, -2, 2, -2, 2, -2, 0, 0 };

// The gradients of the 2D noise: the 8 vectors (+-1, +-1), (+-1, 0) and (0, +-1), equally often, as
// the reference's 2D noise (measured).
inline constexpr double kGradients2[8][2] = {
    { 1, 1 }, { -1, 1 }, { 1, -1 }, { -1, -1 }, { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 },
};

// The gradients of the 3D noise: Perlin's 12 cube edge vectors, with 4 of them repeated (Perlin 2002).
inline constexpr double kGradients3[16][3] = {
    { 1, 1, 0 }, { -1, 1, 0 }, { 1, -1, 0 }, { -1, -1, 0 },
    { 1, 0, 1 }, { -1, 0, 1 }, { 0, 1, 1 }, { 0, -1, 1 },
    { 1, 0, -1 }, { -1, 0, -1 }, { 0, 1, -1 }, { 0, -1, -1 },
    { 1, 1, 0 }, { -1, 1, 0 }, { 0, -1, 1 }, { 0, -1, -1 },
};

// The gradients of the 4D noise: the 32 edge vectors of the hypercube (one coordinate 0, the
// others +-1).
inline constexpr double kGradients4[32][4] = {
    { 0, 1, 1, 1 }, { 0, 1, 1, -1 }, { 0, 1, -1, 1 }, { 0, 1, -1, -1 },
    { 0, -1, 1, 1 }, { 0, -1, 1, -1 }, { 0, -1, -1, 1 }, { 0, -1, -1, -1 },
    { 1, 0, 1, 1 }, { 1, 0, 1, -1 }, { 1, 0, -1, 1 }, { 1, 0, -1, -1 },
    { -1, 0, 1, 1 }, { -1, 0, 1, -1 }, { -1, 0, -1, 1 }, { -1, 0, -1, -1 },
    { 1, 1, 0, 1 }, { 1, 1, 0, -1 }, { 1, -1, 0, 1 }, { 1, -1, 0, -1 },
    { -1, 1, 0, 1 }, { -1, 1, 0, -1 }, { -1, -1, 0, 1 }, { -1, -1, 0, -1 },
    { 1, 1, 1, 0 }, { 1, 1, -1, 0 }, { 1, -1, 1, 0 }, { 1, -1, -1, 0 },
    { -1, 1, 1, 0 }, { -1, 1, -1, 0 }, { -1, -1, 1, 0 }, { -1, -1, -1, 0 },
};

// The gradient of the lattice point p (32-bit two's complement coordinates, already taken modulo the
// periods): the chained hash of its coordinates, from the last to the first, starting from seed.
// With zTablePeriodic (a period along z that is a multiple of the table's size), in 3D and 4D, z
// (p[2], in [0, P)) is left out of the chain and added to the hash, not hashed again (see the header
// comment); the 1D and 2D noises ignore it.
template <int dIn>
inline const double*
gradient(const int64_t* p,
         uint32_t seed,
         bool zTablePeriodic)
{
    const bool zAdded = dIn >= 3 && zTablePeriodic;
    uint32_t h = seed;
    for (int k = dIn - 1; k >= 0; --k) {
        if (k != 2 || !zAdded) {
            h = hash32(static_cast<uint32_t>(p[k]), h);
        }
    }
    if (zAdded) {
        h += static_cast<uint32_t>(p[2]);
    }
    if (dIn == 1) {
        return &kGradients1[h & 7U];
    }
    if (dIn == 2) {
        return kGradients2[h & 7U];
    }
    if (dIn == 4) {
        return kGradients4[h & 31U];
    }

    return kGradients3[h & 15U];
}

// No period is negative (see NoisePeriod).
inline void
assertPeriod(const NoisePeriod& period)
{
    for (int k = 0; k < 4; ++k) {
        assert(period.cells[k] >= 0);
    }
    (void)period; // NDEBUG
}

// Perlin's cubic fade curve, 3t^2 - 2t^3.
inline double
fade(double t)
{
    return t * t * (3. - 2. * t);
}

// One gradient noise at p (see noise()).
template <int dIn>
inline double
noise1(const double* p,
       uint32_t seed,
       const NoisePeriod& period)
{
    double t[dIn], f[dIn];
    int64_t cell[dIn], corner[dIn];
    for (int k = 0; k < dIn; ++k) {
        if ( !(std::fabs(p[k]) < kMaxCoord) ) {
            return 0.; // also NaN
        }
        const double cellFloor = std::floor(p[k]);
        cell[k] = static_cast<int64_t>(cellFloor);
        t[k] = p[k] - cellFloor;
    }
    // the dot products of the corner gradients with the offsets from the corners; bit k of c is
    // the corner's offset along axis k
    double v[1 << dIn];
    const int zTable = (dIn == 4) ? 32 : 16; // the size of the gradient table (3D and 4D)
    const bool zTablePeriodic = period.cells[2] > 0 && period.cells[2] % zTable == 0;
    for (int c = 0; c < (1 << dIn); ++c) {
        for (int k = 0; k < dIn; ++k) {
            corner[k] = cell[k] + ( (c >> k) & 1 );
            const int64_t P = period.cells[k];
            if (P > 0) {
                corner[k] = ( (corner[k] % P) + P ) % P; // floor modulo
            }
        }
        const double* g = gradient<dIn>(corner, seed, zTablePeriodic);
        double dot = 0.;
        for (int k = 0; k < dIn; ++k) {
            const double d = t[k] - ( (c >> k) & 1 );
            dot = (k == 0) ? (g[0] * d) : (dot + g[k] * d);
        }
        v[c] = dot;
    }
    // blended with the fade along x, then y, then z, then w
    for (int k = 0; k < dIn; ++k) {
        f[k] = fade(t[k]);
    }
    for (int k = 0; k < dIn; ++k) {
        for (int c = 0; c < ( 1 << (dIn - 1 - k) ); ++c) {
            v[c] = v[2 * c] + f[k] * (v[2 * c + 1] - v[2 * c]);
        }
    }

    return v[0];
}

// The seed of output component j.
inline uint32_t
componentSeed(uint32_t seed,
              int j)
{
    return seed ^ (static_cast<uint32_t>(j) * 0x9e3779b9U);
}

template <int dIn, int dOut, bool absolute>
inline void
fractalSum(const double* in,
           double* out,
           int octaves,
           double lacunarity,
           double gain,
           uint32_t seed,
           const NoisePeriod& period)
{
    for (int j = 0; j < dOut; ++j) {
        out[j] = 0.;
    }
    double amplitude = 1.;
    double frequency = 1.;
    for (int i = 0; i < octaves; ++i) {
        double p[dIn];
        for (int k = 0; k < dIn; ++k) {
            p[k] = in[k] * frequency;
        }
        for (int j = 0; j < dOut; ++j) {
            const double n = noise1<dIn>( p, componentSeed(seed, j), period );
            out[j] += amplitude * (absolute ? std::fabs(n) : n);
        }
        amplitude *= gain;
        frequency *= lacunarity;
    }
}
} // namespace detail

// Gradient noise (Perlin 1985, 2002) at in, a point of the dIn-dimensional lattice (1 to 4): the
// gradients of the corners of its lattice cell, dotted with the offsets from these corners, blended
// with the cubic fade along each axis in turn. Each of the dOut components (1 to 3) is a noise with
// its own seed. The values are within +-(G_0 + ... + G_dIn-1)/2, where G_k is the largest |component
// k| of the gradients: the noise is the sum over the axes k of the fade blends of g_k (t_k - c_k), and
// with s = t - 1/2, (1 - f(t)) t + f(t) (1 - t) = 1/2 - 3 s^2 + 4 s^4 <= 1/2. That is +-1 in 1D
// (gradients +-2) and in 2D, which they reach (at the cell centres whose corner gradients all point to
// the centre, or all away from it). The bounds for any gradients of the tables' shape are about
// 1.045 in 3D and 1.545 in 4D. Measured at 3 x 10^7 random points: the 3D
// noise goes beyond +-1 at about 1 point in 3 x 10^7, by about 1 % at most, and the 4D noise at about
// 1 point in 10^5.
// Measured: 1D and 2D reach exactly 1 on a dense scan (2^20 cells at steps of 1/1024, 512 x 512 cells
// at steps of 1/64), and their rms over random points is 0.425 and 0.259 (from the gradient tables,
// integrated; 0.426 and 0.259 at 10^6 random points), against the reference's 0.433 and 0.2595
// (rebuilt from its measured gradients at 601 and 1170 lattice points). They are 0 at the lattice
// points and beyond kMaxCoord (or at NaN); the noise is continuous, with a continuous derivative.
template <int dIn, int dOut>
inline void
noise(const double* in,
      double* out,
      uint32_t seed = 0,
      const NoisePeriod& period = NoisePeriod())
{
    static_assert(dIn >= 1 && dIn <= 4, "noise: dIn is 1 to 4");
    static_assert(dOut >= 1 && dOut <= 3, "noise: dOut is 1 to 3");
    detail::assertPeriod(period);
    for (int j = 0; j < dOut; ++j) {
        out[j] = detail::noise1<dIn>( in, detail::componentSeed(seed, j), period );
    }
}

// Fractional Brownian motion: the sum over the octaves i = 0 .. octaves - 1 of gain^i times the noise
// at in * lacunarity^i (Perlin 1985). 0 octaves give 0.
template <int dIn, int dOut>
inline void
fbm(const double* in,
    double* out,
    int octaves,
    double lacunarity,
    double gain,
    uint32_t seed = 0,
    const NoisePeriod& period = NoisePeriod())
{
    static_assert(dIn >= 1 && dIn <= 4, "fbm: dIn is 1 to 4");
    static_assert(dOut >= 1 && dOut <= 3, "fbm: dOut is 1 to 3");
    detail::assertPeriod(period);
    detail::fractalSum<dIn, dOut, false>(in, out, octaves, lacunarity, gain, seed, period);
}

// Turbulence: the same sum as fbm(), of the absolute values of the noises (Perlin 1985).
template <int dIn, int dOut>
inline void
turbulence(const double* in,
           double* out,
           int octaves,
           double lacunarity,
           double gain,
           uint32_t seed = 0,
           const NoisePeriod& period = NoisePeriod())
{
    static_assert(dIn >= 1 && dIn <= 4, "turbulence: dIn is 1 to 4");
    static_assert(dOut >= 1 && dOut <= 3, "turbulence: dOut is 1 to 3");
    detail::assertPeriod(period);
    detail::fractalSum<dIn, dOut, true>(in, out, octaves, lacunarity, gain, seed, period);
}

// The number of octaves of a fractal sum to compute, out of octaves (at least 1), at the Nyquist
// limit: octave i > 0 is computed only while octave i - 1 has fewer than 0.5 lattice cells per pixel,
// that is |lacunarity|^(i-1) * cellsPerPixel < 0.5. So the last octave computed is the first one at
// or past the limit (up to |lacunarity| * 0.5 cells per pixel), and octave 0 is always computed.
// cellsPerPixel is the lattice step of one output pixel along the pixel axis where it is the
// smallest, which is lenient (the other axis may alias first); this is the reference's rule, as
// measured, and the plug-ins' goldens follow it.
inline int
nyquistOctaves(int octaves,
               double lacunarity,
               double cellsPerPixel)
{
    const int count = (octaves > 1) ? octaves : 1;
    const double factor = std::fabs(lacunarity);
    double frequency = 1.; // of octave i - 1
    for (int i = 1; i < count; ++i) {
        if ( !(frequency * cellsPerPixel < 0.5) ) {
            return i;
        }
        frequency *= factor;
    }

    return count;
}
} // namespace Noise
} // namespace OFX

#endif // openfx_supportext_ofxsNoise_h
