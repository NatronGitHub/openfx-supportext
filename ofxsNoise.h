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
 * Lattice gradient noise, its fractal sums, and the rotated plane that an image samples it on
 * (header only).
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
 *   NoisePlane noisePlane(const Matrix3x3& m, double z, double xRotate, double yRotate)
 *       the plane of the lattice that a 2D image samples (see noisePlane()); its point(x, y, p) is
 *       the lattice point of the pixel (x, y), its matrix() the same as a Matrix3x3 of columns
 *       (dx, dy, origin), and its cellsPerPixel() is the argument of nyquistOctaves.
 *
 * Reproducibility: the values are frozen (plug-ins' rendered output depends on them) to about 1e-15,
 * not bit for bit, across compilers and platforms: whether the compiler contracts a * b + c into a
 * fused multiply-add (arm64 does by default, x86_64 without FMA cannot) changes the last bits.
 */

#ifndef openfx_supportext_ofxsNoise_h
#define openfx_supportext_ofxsNoise_h

#include <algorithm> // std::min
#include <cassert>
#include <cmath>
#include <iterator> // std::size
#include <stdint.h> // uint32_t, int64_t

#include "ofxsMatrix2D.h" // Matrix3x3, Point3D (NoisePlane::matrix), ofxsSinCosDegrees (noisePlane)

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
inline constexpr double kGradients1[8][1] = { { 2 }, { -2 }, { 2 }, { -2 }, { 2 }, { -2 }, { 0 }, { 0 } };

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

// The chained hashes of the 2^dIn corners of a lattice cell. lattice[k][b] is the coordinate along
// axis k (32-bit two's complement, already taken modulo the period) of the corners whose bit k is b;
// the hash of corner c is the chained hash of its coordinates, from the last axis to the first,
// starting from seed. With zAdded (a period along z that is a multiple of the table's size, 3D and
// 4D), z is left out of the chain and added to the hash, not hashed again (see the header comment).
// The corners that share their coordinates along the axes k to dIn - 1 share the chain down to axis
// k, so each axis k hashes once for each distinct chain: 2 + 4 + ... + 2^dIn hashes in all (one level
// fewer with zAdded).
template <int dIn>
inline void
cornerHashes(const uint32_t (&lattice)[dIn][2],
             uint32_t seed,
             bool zAdded,
             uint32_t (&h)[1 << dIn])
{
    // after axis k, h[j] is the chain of the corners whose bits along the hashed axes, from k up, are
    // the bits of j; in place, from the last j, as h[j >> 1] (the chain above k) is read before it is
    // overwritten
    h[0] = seed;
    int chains = 1;
    for (int k = dIn - 1; k >= 0; --k) {
        if (k == 2 && zAdded) {
            continue;
        }
        for (int j = 2 * chains - 1; j >= 0; --j) {
            h[j] = hash32(lattice[k][j & 1], h[j >> 1]);
        }
        chains *= 2;
    }
    if constexpr (dIn >= 3) {
        if (zAdded) {
            // the chain of corner c is h[c without its bit 2]: spread from the last c, as above
            for (int c = (1 << dIn) - 1; c >= 0; --c) {
                h[c] = h[( (c >> 3) << 2 ) | (c & 3)] + lattice[2][(c >> 2) & 1];
            }
        }
    }
}

// The gradient table of the dIn-dimensional noise (its size is a power of 2).
template <int dIn>
constexpr const auto&
gradientTable()
{
    if constexpr (dIn == 1) {
        return kGradients1;
    } else if constexpr (dIn == 2) {
        return kGradients2;
    } else if constexpr (dIn == 3) {
        return kGradients3;
    } else {
        return kGradients4;
    }
}

// The gradient of the lattice point whose hash is h (see cornerHashes()).
template <int dIn>
inline const double*
gradient(uint32_t h)
{
    return gradientTable<dIn>()[h % std::size( gradientTable<dIn>() )];
}

// The checks of the arguments of noise(), fbm() and turbulence(): the dimensions are in range, and
// no period is negative (see NoisePeriod).
template <int dIn, int dOut>
inline void
checkArguments(const NoisePeriod& period)
{
    static_assert(dIn >= 1 && dIn <= 4, "ofxsNoise: dIn is 1 to 4");
    static_assert(dOut >= 1 && dOut <= 3, "ofxsNoise: dOut is 1 to 3");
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
    double offsets[dIn][2]; // the offsets from the cell's two corners along each axis: t and t - 1
    uint32_t lattice[dIn][2]; // the cell's two coordinates along each axis (see cornerHashes())
    for (int k = 0; k < dIn; ++k) {
        if ( !(std::fabs(p[k]) < kMaxCoord) ) {
            return 0.; // also NaN
        }
        const double cellFloor = std::floor(p[k]);
        offsets[k][0] = p[k] - cellFloor;
        offsets[k][1] = offsets[k][0] - 1.;
        int64_t cell = static_cast<int64_t>(cellFloor);
        int64_t next = cell + 1;
        const int64_t P = period.cells[k];
        if (P > 0) {
            cell %= P; // floor modulo
            if (cell < 0) {
                cell += P;
            }
            next = (cell + 1 == P) ? 0 : cell + 1;
        }
        lattice[k][0] = static_cast<uint32_t>(cell);
        lattice[k][1] = static_cast<uint32_t>(next);
    }
    const int zTable = static_cast<int>( std::size( gradientTable<dIn>() ) ); // 16 in 3D, 32 in 4D
    const bool zAdded = dIn >= 3 && period.cells[2] > 0 && period.cells[2] % zTable == 0;
    uint32_t h[1 << dIn];
    cornerHashes<dIn>(lattice, seed, zAdded, h);
    // the dot products of the corner gradients with the offsets from the corners; bit k of c is
    // the corner's offset along axis k
    double v[1 << dIn];
    for (int c = 0; c < (1 << dIn); ++c) {
        const double* g = gradient<dIn>(h[c]);
        double dot = 0.;
        for (int k = 0; k < dIn; ++k) {
            const double d = offsets[k][(c >> k) & 1];
            dot = (k == 0) ? (g[0] * d) : (dot + g[k] * d);
        }
        v[c] = dot;
    }
    // blended with the fade along x, then y, then z, then w
    for (int k = 0; k < dIn; ++k) {
        const double f = fade(offsets[k][0]);
        for (int c = 0; c < ( 1 << (dIn - 1 - k) ); ++c) {
            v[c] = v[2 * c] + f * (v[2 * c + 1] - v[2 * c]);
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
            // an octave of 0 adds nothing, also where a huge gain made the amplitude infinite (inf * 0
            // is NaN)
            if (n != 0.) {
                out[j] += amplitude * (absolute ? std::fabs(n) : n);
            }
        }
        amplitude *= gain;
        frequency *= lacunarity;
    }
    // a sum of infinite octaves of opposite signs (inf - inf) has no limit: 0, as noise() is never NaN
    // either; so is a sum with a NaN gain
    for (int j = 0; j < dOut; ++j) {
        if ( std::isnan(out[j]) ) {
            out[j] = 0.;
        }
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
    detail::checkArguments<dIn, dOut>(period);
    for (int j = 0; j < dOut; ++j) {
        out[j] = detail::noise1<dIn>( in, detail::componentSeed(seed, j), period );
    }
}

// Fractional Brownian motion: the sum over the octaves i = 0 .. octaves - 1 of gain^i times the noise
// at in * lacunarity^i (Perlin 1985). 0 octaves give 0. Never NaN: where a huge gain makes gain^i
// infinite, an octave whose noise is 0 adds nothing, and the sum of infinite octaves of opposite signs
// is 0; with a NaN gain, the sum is 0 where an octave after the first is not 0.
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
    detail::checkArguments<dIn, dOut>(period);
    detail::fractalSum<dIn, dOut, false>(in, out, octaves, lacunarity, gain, seed, period);
}

// Turbulence: the same sum as fbm(), of the absolute values of the noises (Perlin 1985), also never
// NaN.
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
    detail::checkArguments<dIn, dOut>(period);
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

// The plane of the 3D noise that a 2D image samples. A plug-in maps the pixel (x, y) to the noise-plane
// point (u, v) = m (x, y) with a 2D affine matrix m (its transform and its size scaling), puts that plane at
// depth z, then turns it by -yRotate degrees about the lattice's y axis, then by -xRotate degrees about its
// x axis:
//
//     lattice point of the pixel (x, y) = Rx(-xRotate) Ry(-yRotate) (u, v, z) = origin + x dx + y dy
//
// dx, dy and origin are the rotated columns (m00, m10, 0), (m01, m11, 0) and (m02, m12, z). z is passed on
// its own: the last row of m is ignored (an affine m has (0, 0, 1)), so a matrix that keeps a depth in its
// (2, 2) entry must pass it as z.
// The rotations are right-handed (a positive angle turns counter-clockwise, seen from the positive axis),
// about the lattice origin: z and the translation of m turn with the plane, so with a nonzero z or
// translation a change of the angles also moves the part of the lattice that the image shows. Turning the
// sampling plane by -angle in the fixed lattice shows what the unturned plane would show of the lattice
// turned by +angle, so the image shows the noise turned by X Rotate and Y Rotate.
// This is the rotation of NoiseOFX's X Rotate and Y Rotate, which SeGrain's version 2 shares (with both
// angles 45 times the irregularity). The sines and cosines come from ofxsSinCosDegrees, exact at the
// multiples of 90 degrees.
struct NoisePlane
{
    double dx[3] = { 0., 0., 0. };
    double dy[3] = { 0., 0., 0. };
    double origin[3] = { 0., 0., 0. };

    // the lattice point of the pixel (x, y): origin + x dx + y dy, the input of fbm and turbulence
    void point(double x,
               double y,
               double p[3]) const
    {
        for (int i = 0; i < 3; ++i) {
            p[i] = origin[i] + x * dx[i] + y * dy[i];
        }
    }

    // the plane as the matrix of columns (dx, dy, origin), for callers that keep the plane as a Matrix3x3:
    // matrix() * Point3D(x, y, 1) is point(x, y) up to the order of the sum (a few ulp of its largest term)
    Matrix3x3 matrix() const
    {
        return Matrix3x3( Point3D(dx[0], dx[1], dx[2]),
                          Point3D(dy[0], dy[1], dy[2]),
                          Point3D(origin[0], origin[1], origin[2]) );
    }

    // the lattice step of one pixel along the pixel axis where it is the smallest, min(|dx|, |dy|): the
    // cellsPerPixel of nyquistOctaves
    double cellsPerPixel() const
    {
        return (std::min)( std::sqrt(dx[0] * dx[0] + dx[1] * dx[1] + dx[2] * dx[2]),
                           std::sqrt(dy[0] * dy[0] + dy[1] * dy[1] + dy[2] * dy[2]) );
    }
};

// The plane of the pixels: m maps the pixel (x, y) to the noise-plane (u, v), at depth z, turned
// about the lattice's y axis by -yRotate degrees, then about its x axis by -xRotate degrees.
inline NoisePlane
noisePlane(const Matrix3x3& m,
           double z,
           double xRotate,
           double yRotate)
{
    double sy, cy, sx, cx;
    ofxsSinCosDegrees(-yRotate, &sy, &cy);
    ofxsSinCosDegrees(-xRotate, &sx, &cx);
    // columns: (m00, m10, 0), (m01, m11, 0), (m02, m12, z)
    const double col[3][3] = {
        { m.m[0], m.m[3], 0. }, { m.m[1], m.m[4], 0. }, { m.m[2], m.m[5], z },
    };
    NoisePlane p;
    double* const out[3] = { p.dx, p.dy, p.origin };
    for (int k = 0; k < 3; ++k) {
        const double X = col[k][0], Y = col[k][1], Z = col[k][2];
        // about y, then about x
        const double X1 = cy * X + sy * Z;
        const double Z1 = -sy * X + cy * Z;
        out[k][0] = X1;
        out[k][1] = cx * Y - sx * Z1;
        out[k][2] = sx * Y + cx * Z1;
    }

    return p;
}
} // namespace Noise
} // namespace OFX

#endif // openfx_supportext_ofxsNoise_h
