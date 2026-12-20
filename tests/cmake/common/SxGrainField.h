// The grain field of the grain fit tests (functional_grain_fit, functional_grain_analyze): the noise of channel k of
// GrainOFX and SeGrain's version 2, the 2-octave fBm of ofxsNoise.h (lacunarity 2, gain 0.5) at
// Rx(-a) Ry(-a) (X, Y, z), with a = 45 degrees times the irregularity and z = frame + (1 + k) seed + irregularity / 2.
#ifndef SX_TEST_SXGRAINFIELD_H
#define SX_TEST_SXGRAINFIELD_H

#include <cmath>

#include "ofxsMacros.h" // OFXS_PI
#include "ofxsNoise.h"

namespace SxGrainField {

// The noise of channel k at the plane point (X, Y) of frame, in noise units.
inline double
grainField(int k,
           double frame,
           double irregularity,
           double seed,
           double X,
           double Y)
{
    const double a = irregularity * 45. * OFXS_PI / 180.;
    const double ca = std::cos(a);
    const double sa = std::sin(a);
    const double z = frame + (1 + k) * seed + irregularity / 2.;
    const double x0 = X * ca - z * sa; // Ry(-a) (X, Y, z) = (x0, Y, z0), then Rx(-a)
    const double z0 = X * sa + z * ca;
    const double q[3] = { x0, Y * ca + z0 * sa, -Y * sa + z0 * ca };
    double n;
    OFX::Noise::fbm<3, 1>(q, &n, 2, 2., 0.5);

    return n;
}

} // namespace SxGrainField

#endif // SX_TEST_SXGRAINFIELD_H
