// functional_noise_plane: noisePlane() and NoisePlane (ofxsNoise.h), the rotated plane of the noise that
// NoiseOFX and Grain (openfx-misc; Grain is in its pull request 705) and SeGrain 2 (openfx-io) build, each
// with its own copy of the formula.
//
// What it checks:
// - the copies: noisePlane() gives the plane of each plug-in's code (the ref* copies below, verbatim
//   from NoiseOFX's getNoiseValues, Grain's getChannels and SeGrain's setValues for version 2), over
//   random matrices, depths and angles, every degree in [-720, 720] and the quarter turns; the largest
//   difference against each copy is printed, in ulp of the largest component of each column.
//   NoiseOFX's and Grain's copies are the helper's formula: within 4 ulp (they differ only where the
//   compiler contracts differently). SeGrain 2 multiplies the matrices (another association: within
//   4 ulp) and takes std::sin and std::cos of the same radians, which are the helper's values except at
//   the quarter turns, where ofxsSinCos gives exact 0 and +-1 and std::sin and std::cos leave a residual
//   of about k 6.1e-17 at k 90 degrees (sin(4 pi) is -4.9e-16). Its bound adds that residual: with d
//   the largest residual of the sine and cosine, each entry of the rotation is off by at most
//   2 d + d^2, so each component of the rotated column R c by at most (2 d + d^2) |c|_1, with
//   |c|_1 <= sqrt(3) |c|_2 = sqrt(3) |R c|_2 <= 3 max|(R c)_i|, and one ulp of the column (of its largest
//   component) is more than max|(R c)_i| / 2^53: at most (2 d + d^2) 3 2^53 ulp of the column. Measured: 4.1 ulp at the quarter turns past
//   360 degrees, at most 2 ulp elsewhere (Apple clang arm64, GCC 13 x86-64);
// - point() and cellsPerPixel() give what NoiseOFX's noiseValue and getNoiseValues (and Grain's copies of
//   them) compute, within 4 ulp, and the hand values of exact planes; matrix() has the columns dx, dy and
//   origin, and its product with (x, y, 1) is point(x, y) on an exact plane;
// - hand values: no rotation gives the columns of m and z unchanged, bit for bit; the last row of m is
//   ignored; Y Rotate 90 maps the x axis to z and z to -x, X Rotate 90 maps y to -z and z to y,
//   exactly (right-handed rotations by -90 degrees); the rotation keeps the lengths and the angles of
//   the columns.
// Why: the plug-ins' copies are replaced by the helper, and their rendered output must stay within a
// few ulp. SeGrain 1 and SeNoise 1 have another rotation, which stays in their own code.
//
// Prints one line per failed check (at most 20), and exits with 0 if all passed.
#include <algorithm>
#include <cfloat>
#include <cstddef>
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include "SxCheck.h"

#include "ofxCore.h" // OfxPointD
#include "ofxsNoise.h"

namespace {

using OFX::Matrix3x3;
using OFX::Point3D;
using OFX::Noise::NoisePlane;
using OFX::Noise::noisePlane;
using SxCheck::sameBits;

// NoiseOFX (openfx-misc Noise/Noise.cpp, NoisePlugin::getNoiseValues): m and z as there, the angles in degrees
NoisePlane
refNoise(const Matrix3x3& m,
         double z,
         double xRotate,
         double yRotate)
{
    NoisePlane r;
    NoisePlane* nv = &r;
    // the 3D rotation: about Y by -yrotate, then about X by -xrotate
    double sy, cy, sx, cx;
    OFX::ofxsSinCosDegrees(-yRotate, &sy, &cy);
    OFX::ofxsSinCosDegrees(-xRotate, &sx, &cx);
    // columns: (m00, m10, 0), (m01, m11, 0), (m02, m12, z)
    const double col[3][3] = {
        { m.m[0], m.m[3], 0. }, { m.m[1], m.m[4], 0. }, { m.m[2], m.m[5], z },
    };
    double* out[3] = { nv->dx, nv->dy, nv->origin };
    for (int k = 0; k < 3; ++k) {
        const double X = col[k][0], Y = col[k][1], Z = col[k][2];
        const double X1 = cy * X + sy * Z;
        const double Z1 = -sy * X + cy * Z;
        out[k][0] = X1;
        out[k][1] = cx * Y - sx * Z1;
        out[k][2] = sx * Y + cx * Z1;
    }

    return r;
}

// Grain (openfx-misc Grain/Grain.cpp, GrainPlugin::getChannels), for a size that is not 0
NoisePlane
refGrain(const OfxPointD& size,
         const OfxPointD& renderScale,
         double parOk,
         double irregularity,
         double z)
{
    NoisePlane ch;
    // the columns of the plane, before the 3D rotation
    const double col[3][3] = {
        { parOk / (renderScale.x * size.x), 0., 0. },
        { 0., 1. / (renderScale.y * size.y), 0. },
        { 0., 0., z },
    };
    // about Y by -a, then about X by -a
    // (the same angle for both)
    double s, c;
    OFX::ofxsSinCosDegrees(-45. * irregularity, &s, &c);
    double* out[3] = { ch.dx, ch.dy, ch.origin };
    for (int j = 0; j < 3; ++j) {
        const double X = col[j][0], Y = col[j][1], Z = col[j][2];
        const double X1 = c * X + s * Z;
        const double Z1 = -s * X + c * Z;
        out[j][0] = X1;
        out[j][1] = c * Y - s * Z1;
        out[j][2] = s * Y + c * Z1;
    }

    return ch;
}

constexpr double kSizeMin = 0.001; // minimum grain size (SeGrain's #define kSizeMin)

// SeGrain 2 (openfx-io SeExpr/SeGrain.cpp, SeGrainProcessorBase::setValues): its matrix maps the pixel
// (x, y, 1) to the lattice, so its columns are dx, dy and origin; zoffset is its
// (staticSeed ? 0. : _time) + (1 + c) * seed + irregularity[c] / 2.
NoisePlane
refSeGrain2(const double size[2],
            const OfxPointD& _renderScale,
            double irregularity,
            double zoffset)
{
    Matrix3x3 sizeMat(1. / _renderScale.x / (std::max)(size[0], kSizeMin), 0., 0.,
                      0., 1. / _renderScale.y / (std::max)(size[1], kSizeMin), 0.,
                      0., 0., zoffset);
    double rads = irregularity * 45. * OFXS_PI / 180.;
    double ca = std::cos(rads);
    double sa = std::sin(rads);
    // Rx(-a)
    Matrix3x3 rotX(1, 0, 0,
                   0, ca, sa,
                   0, -sa, ca);
    // Ry(-a)
    Matrix3x3 rotY(ca, 0, -sa,
                   0, 1, 0,
                   sa, 0, ca);
    const Matrix3x3 t = rotX * rotY * sizeMat;
    NoisePlane r;
    for (int i = 0; i < 3; ++i) {
        r.dx[i] = t.m[3 * i];
        r.dy[i] = t.m[3 * i + 1];
        r.origin[i] = t.m[3 * i + 2];
    }

    return r;
}

// the largest difference between a and b, in ulp of the largest magnitude of each column
double
ulpDiff(const double a[3],
        const double b[3])
{
    double scale = 0., d = 0.;
    for (int i = 0; i < 3; ++i) {
        scale = (std::max)( scale, (std::max)( std::fabs(a[i]), std::fabs(b[i]) ) );
        d = (std::max)( d, std::fabs(a[i] - b[i]) );
    }
    if (scale == 0.) {
        return d; // both 0: 0
    }

    return d / std::ldexp( 1., std::ilogb(scale) - (DBL_MANT_DIG - 1) );
}

double
ulpDiff(const NoisePlane& a,
        const NoisePlane& b)
{
    return (std::max)( (std::max)( ulpDiff(a.dx, b.dx), ulpDiff(a.dy, b.dy) ), ulpDiff(a.origin, b.origin) );
}

constexpr double kMaxUlp = 4.;
int gPrinted = 0;

// counts one comparison of the helper with a copy (within maxAllowed ulp), and keeps the largest difference
double
compare(const NoisePlane& helper,
        const NoisePlane& ref,
        const char* copy,
        double* maxUlp,
        const std::string& what,
        double maxAllowed = kMaxUlp)
{
    const double d = ulpDiff(helper, ref);
    *maxUlp = (std::max)(*maxUlp, d);
    if ( !SxCheck::count(d <= maxAllowed) && (gPrinted++ < 20) ) {
        std::printf("FAIL %s: %s, %g ulp (at most %g)\n", copy, what.c_str(), d, maxAllowed);
    }

    return d;
}

// SeGrain 2's bound at the irregularity (see the header comment): kMaxUlp plus the effect of the residual of
// std::sin and std::cos at the quarter turns, where ofxsSinCos is exact; just kMaxUlp at the other angles
double
seGrainBound(double irregularity,
             bool* quarterTurn)
{
    const double rads = irregularity * 45. * OFXS_PI / 180.;
    double s, c;
    OFX::ofxsSinCosDegrees(irregularity * 45., &s, &c);
    const double d = (std::max)( std::fabs(std::sin(rads) - s), std::fabs(std::cos(rads) - c) );
    *quarterTurn = (std::fmod(irregularity * 45., 90.) == 0.); // a multiple of 90 degrees

    return kMaxUlp + (2. * d + d * d) * 3. * std::ldexp(1., DBL_MANT_DIG);
}

// NoiseOFX's lattice point (openfx-misc Noise/Noise.cpp, noiseValue; Grain's lattice point is the same)
void
refPoint(const NoisePlane& nv,
         double x,
         double y,
         double out[3])
{
    const double p[3] = {
        nv.origin[0] + x * nv.dx[0] + y * nv.dy[0],
        nv.origin[1] + x * nv.dx[1] + y * nv.dy[1],
        nv.origin[2] + x * nv.dx[2] + y * nv.dy[2],
    };
    for (int i = 0; i < 3; ++i) {
        out[i] = p[i];
    }
}

// NoiseOFX's cells per pixel (openfx-misc Noise/Noise.cpp, getNoiseValues; Grain's is the same)
double
refCellsPerPixel(const NoisePlane& p)
{
    const NoisePlane* nv = &p;
    const double cellsPerPixel = (std::min)( std::sqrt(nv->dx[0] * nv->dx[0] + nv->dx[1] * nv->dx[1] + nv->dx[2] * nv->dx[2]),
                                             std::sqrt(nv->dy[0] * nv->dy[0] + nv->dy[1] * nv->dy[1] + nv->dy[2] * nv->dy[2]) );

    return cellsPerPixel;
}

bool
sameVec(const double a[3],
        double x,
        double y,
        double z)
{
    return sameBits(a[0], x) && sameBits(a[1], y) && sameBits(a[2], z);
}

double
dot(const double a[3],
    const double b[3])
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
} // namespace

int
main()
{
    using SxCheck::check;

    std::mt19937_64 rng(727);
    std::uniform_real_distribution<double> angle(-720., 720.);
    std::uniform_real_distribution<double> unit(-1., 1.);
    std::uniform_real_distribution<double> positive(0.01, 100.);

    // the angles: every degree in [-720, 720], random ones, the quarter turns and tiny ones
    std::vector<double> angles;
    for (int d = -720; d <= 720; ++d) {
        angles.push_back(d);
    }
    for (int i = 0; i < 2000; ++i) {
        angles.push_back( angle(rng) );
    }
    for (const double a : { -0., 1e-300, -1e-12, 90. * (1 + DBL_EPSILON), 89.999999999999 }) {
        angles.push_back(a);
    }

    double maxNoise = 0., maxGrain = 0., maxSeGrain = 0., maxSeGrainOther = 0., maxPoint = 0., maxCells = 0.;
    for (std::size_t i = 0; i < angles.size(); ++i) {
        const double a = angles[i];
        const std::string what = "angle " + std::to_string(a);
        // NoiseOFX: a random affine transform, scaled by the size, as getNoiseValues builds it
        {
            const double xRotate = a, yRotate = angles[(i * 7919) % angles.size()];
            const Matrix3x3 m = OFX::ofxsMatScale( 1. / positive(rng), 1. / positive(rng) ) *
                                OFX::ofxsMatInverseTransformCanonical(100. * unit(rng), 100. * unit(rng),
                                                                      2. * unit(rng), 2. * unit(rng),
                                                                      unit(rng), unit(rng), (i % 2) == 1,
                                                                      OFX::ofxsToRadians( angle(rng) ),
                                                                      500. * unit(rng), 500. * unit(rng) ) *
                                OFX::ofxsMatScale( 16. / 15. / 0.5, 1. / 0.5 );
            const double z = 1000. * unit(rng);
            const NoisePlane p = noisePlane(m, z, xRotate, yRotate);
            compare(p, refNoise(m, z, xRotate, yRotate), "NoiseOFX", &maxNoise, what);
            // point() and cellsPerPixel(), at a random pixel
            const double x = 4000. * unit(rng), y = 4000. * unit(rng);
            double got[3], expected[3];
            p.point(x, y, got);
            refPoint(p, x, y, expected);
            for (int k = 0; k < 3; ++k) {
                const double terms = std::fabs(p.origin[k]) + std::fabs(x * p.dx[k]) + std::fabs(y * p.dy[k]);
                const double ulps = std::fabs(got[k] - expected[k]) / (terms * DBL_EPSILON);
                maxPoint = (std::max)(maxPoint, ulps);
                check(ulps <= kMaxUlp, what + ": point() is NoiseOFX's lattice point");
            }
            const double cells = p.cellsPerPixel(), cellsRef = refCellsPerPixel(p);
            const double cellsUlps = std::fabs(cells - cellsRef) / (cellsRef * DBL_EPSILON);
            maxCells = (std::max)(maxCells, cellsUlps);
            check(cellsUlps <= kMaxUlp, what + ": cellsPerPixel() is NoiseOFX's");
        }
        // Grain and SeGrain 2: the irregularity a / 45, the same angle about x and y
        {
            const double irregularity = a / 45.;
            const OfxPointD size = { positive(rng), positive(rng) };
            const OfxPointD rs = { (i % 3) ? 1. : 0.5, (i % 5) ? 1. : 0.25 };
            const double parOk = (i % 2) ? 1. : 2.;
            const double z = 1000. * unit(rng) + irregularity / 2.; // the frame plus (k + 1) seed plus that
            const Matrix3x3 mGrain(parOk / (rs.x * size.x), 0., 0., 0., 1. / (rs.y * size.y), 0., 0., 0., 1.);
            compare(noisePlane(mGrain, z, 45. * irregularity, 45. * irregularity),
                    refGrain(size, rs, parOk, irregularity, z), "Grain", &maxGrain, what);
            const double size2[2] = { size.x, size.y };
            const Matrix3x3 mSeGrain(1. / rs.x / size.x, 0., 0., 0., 1. / rs.y / size.y, 0., 0., 0., 1.);
            bool quarterTurn = false;
            const double bound = seGrainBound(irregularity, &quarterTurn);
            const double d = compare(noisePlane(mSeGrain, z, irregularity * 45., irregularity * 45.),
                                     refSeGrain2(size2, rs, irregularity, z), "SeGrain 2", &maxSeGrain, what, bound);
            if (!quarterTurn) {
                maxSeGrainOther = (std::max)(maxSeGrainOther, d);
            }
        }
    }
    std::printf("largest difference, in ulp of the column: NoiseOFX %g, Grain %g, SeGrain 2 %g (%g away from the quarter turns)\n",
                maxNoise, maxGrain, maxSeGrain, maxSeGrainOther);
    std::printf("largest difference of point() and cellsPerPixel(), in ulp: %g, %g\n", maxPoint, maxCells);

    // hand values
    const Matrix3x3 m(0.5, -0.25, 3., 0.125, 2., -7., 0., 0., 1.);
    {
        const NoisePlane p = noisePlane(m, 5., 0., 0.);
        check(sameVec(p.dx, 0.5, 0.125, 0.) && sameVec(p.dy, -0.25, 2., 0.) && sameVec(p.origin, 3., -7., 5.),
              "no rotation: the columns of m and z, bit for bit");
        // the last row of m is ignored: z is passed on its own
        const Matrix3x3 projective(0.5, -0.25, 3., 0.125, 2., -7., 1., 2., 3.);
        const NoisePlane a = noisePlane(m, 5., 33., -71.), b = noisePlane(projective, 5., 33., -71.);
        bool same = true;
        for (int k = 0; k < 3; ++k) {
            same = same && sameBits(a.dx[k], b.dx[k]) && sameBits(a.dy[k], b.dy[k]) && sameBits(a.origin[k], b.origin[k]);
        }
        check(same, "the last row of m is ignored");
    }
    {
        // point() and cellsPerPixel() of an exact plane
        NoisePlane p;
        p.dx[0] = 3.; p.dx[1] = 4.; p.dy[2] = 2.; p.origin[0] = 0.5; p.origin[1] = -1.; p.origin[2] = 8.;
        double q[3];
        p.point(2., -3., q);
        check(sameVec(q, 6.5, 7., 2.), "point(2, -3) is origin + 2 dx - 3 dy");
        const Matrix3x3 mat = p.matrix();
        check(mat == Matrix3x3(3., 0., 0.5, 4., 0., -1., 0., 2., 8.), "matrix() has the columns dx, dy, origin");
        const Point3D r = mat * Point3D(2., -3., 1.);
        const double rv[3] = { r.x, r.y, r.z };
        check(sameVec(rv, 6.5, 7., 2.), "matrix() * (2, -3, 1) is point(2, -3)");
        check(sameBits(p.cellsPerPixel(), 2.), "cellsPerPixel() is min(|dx|, |dy|)");
        check(sameBits(NoisePlane().cellsPerPixel(), 0.), "cellsPerPixel() of the empty plane is 0");
    }
    {
        const Matrix3x3 id(1., 0., 0., 0., 1., 0., 0., 0., 1.);
        const NoisePlane y90 = noisePlane(id, 1., 0., 90.); // Ry(-90): x -> z, z -> -x
        check(sameVec(y90.dx, 0., 0., 1.) && sameVec(y90.dy, 0., 1., 0.) && sameVec(y90.origin, -1., 0., 0.),
              "Y Rotate 90 maps x to z and z to -x, exactly");
        const NoisePlane x90 = noisePlane(id, 1., 90., 0.); // Rx(-90): y -> -z, z -> y
        check(sameVec(x90.dx, 1., 0., 0.) && sameVec(x90.dy, 0., 0., -1.) && sameVec(x90.origin, 0., 1., 0.),
              "X Rotate 90 maps y to -z and z to y, exactly");
    }
    {
        // a rotation keeps the dot products of the columns (lengths and angles)
        const double c[3][3] = { { m.m[0], m.m[3], 0. }, { m.m[1], m.m[4], 0. }, { m.m[2], m.m[5], 5. } };
        const NoisePlane p = noisePlane(m, 5., 33., -71.);
        const double* r[3] = { p.dx, p.dy, p.origin };
        bool ok = true;
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) {
                ok = ok && std::fabs( dot(r[i], r[j]) - dot(c[i], c[j]) ) <= 1e-13;
            }
        }
        check(ok, "the rotation keeps the lengths and the angles of the columns");
    }

    return SxCheck::summary("noise plane");
}
