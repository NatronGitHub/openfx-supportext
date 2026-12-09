/* -*- mode: c++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4; -*- */
/* ***** BEGIN LICENSE BLOCK *****
 * This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
 * (C) 2018-2027 The Natron Developers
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
 * the 32 hypercube edge vectors. Along x, y and w the lattice repeats every 2^32 cells.
 * Along z the gradient index is the hash of the other coordinates plus z, with no hash after the
 * sum (Perlin's table permutes it again), so the lattice is periodic along z with the period 16 in
 * 3D, like the reference's noise (measured), and 32 in 4D, and the corners next to each other along
 * z take consecutive entries. So an animated z loops every 16 cells only if the caller does not rotate
 * the lattice: the reference's Noise node, without its 3D rotation, repeats at zoffset + 16 (within
 * 5e-6, and not at + 8 or + 16.5), but with its default rotation (30, 30 degrees), which mixes z into
 * x and y, it does not. fbm and turbulence loop with it only if the lacunarity is an integer: octave
 * i samples z * lacunarity^i, which moves by 16 * lacunarity^i, a multiple of 16 only then.
 * The API has the shape of SeExpr's noise functions (SeNoise): the input and output dimensions are
 * template parameters, and the vectors are arrays of double.
 *
 *   uint32_t hash32(uint32_t v, uint32_t seed = 0)
 *       lowbias32(v ^ seed).
 *   void noise<dIn, dOut>(const double* in, double* out, uint32_t seed = 0)
 *       gradient noise at in (dIn = 1 to 4), within +-1 (1D to 3D) or +-1.5 (4D) (see noise()),
 *       0 at the lattice points;
 *       each of the dOut (1 to 3) components is an independent noise.
 *   void fbm<dIn, dOut>(const double* in, double* out, int octaves, double lacunarity, double gain,
 *                       uint32_t seed = 0)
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

// The gradient of the lattice point p (32-bit two's complement coordinates): the chained hash of
// its coordinates other than z (p[2]), from the last to the first, starting from seed, plus z (not
// hashed again: the period along z is that of the table, 16 or 32).
template <int dIn>
inline const double*
gradient(const int64_t* p,
         uint32_t seed)
{
    uint32_t h = seed;
    for (int k = dIn - 1; k >= 0; --k) {
        if (k != 2) {
            h = hash32(static_cast<uint32_t>(p[k]), h);
        }
    }
    if (dIn >= 3) {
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
       uint32_t seed)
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
    for (int c = 0; c < (1 << dIn); ++c) {
        for (int k = 0; k < dIn; ++k) {
            corner[k] = cell[k] + ( (c >> k) & 1 );
        }
        const double* g = gradient<dIn>(corner, seed);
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
           uint32_t seed)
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
            const double n = noise1<dIn>( p, componentSeed(seed, j) );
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
// the centre, or all away from it). The 3D noise stays within +-1 in practice (its bound for any
// gradients of the 2002 table's shape is about 1.045), and the 4D noise reaches +-1.5 (bound about
// 1.545), beyond +-1 at about 1 random point in 18000. Measured: 1D and 2D reach exactly 1 on a dense
// scan (2^20 cells at steps of 1/1024, 512 x 512 cells at steps of 1/64), and their rms over random
// points is 0.425 and 0.259 (from the gradient tables, integrated; 0.426 and 0.259 at 10^6 random
// points), against the reference's 0.433 and 0.2595 (rebuilt from its measured gradients at 601 and
// 1170 lattice points). They are 0 at the lattice points and beyond kMaxCoord (or at NaN); the noise is
// continuous, with a continuous derivative.
template <int dIn, int dOut>
inline void
noise(const double* in,
      double* out,
      uint32_t seed = 0)
{
    static_assert(dIn >= 1 && dIn <= 4, "noise: dIn is 1 to 4");
    static_assert(dOut >= 1 && dOut <= 3, "noise: dOut is 1 to 3");
    for (int j = 0; j < dOut; ++j) {
        out[j] = detail::noise1<dIn>( in, detail::componentSeed(seed, j) );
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
    uint32_t seed = 0)
{
    static_assert(dIn >= 1 && dIn <= 4, "fbm: dIn is 1 to 4");
    static_assert(dOut >= 1 && dOut <= 3, "fbm: dOut is 1 to 3");
    detail::fractalSum<dIn, dOut, false>(in, out, octaves, lacunarity, gain, seed);
}

// Turbulence: the same sum as fbm(), of the absolute values of the noises (Perlin 1985).
template <int dIn, int dOut>
inline void
turbulence(const double* in,
           double* out,
           int octaves,
           double lacunarity,
           double gain,
           uint32_t seed = 0)
{
    static_assert(dIn >= 1 && dIn <= 4, "turbulence: dIn is 1 to 4");
    static_assert(dOut >= 1 && dOut <= 3, "turbulence: dOut is 1 to 3");
    detail::fractalSum<dIn, dOut, true>(in, out, octaves, lacunarity, gain, seed);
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
