// functional_gpu_pow: ofxsGPUFFPow (gpu/ofxsGPUPow.h), the power of a float-float number in the GPU kernels, built as C++
// (ofxsGPUReference.h), against the double power (gpu_pow_cases.h):
// - within 3e-7 of it, which the plain pow(x.hi, y.hi) is not: the test checks that too, up to the exponent 100, so that
//   it can't pass without the correction;
// - the plain pow's own result for an x that is 0, negative, subnormal, infinite or NaN, and for a power that overflows
//   or underflows.
// functional_gpu_runtime runs the same cases on a device. Needs no device here. Prints the largest error of each
// exponent, one line per failed check, then the summary line, and exits with 0 if all passed.
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>

#include "SxCheck.h"
#include "gpu_pow_cases.h"

#include "ofxsGPUReference.h"
OFXS_GPU_REFERENCE_BEGIN
#include "ofxsGPUPow.h"
OFXS_GPU_REFERENCE_END

namespace {

namespace R = OFX::GPUReference;
using SxCheck::check;

bool
sameFloat(float a,
          float b)
{
    return ( std::isnan(a) && std::isnan(b) ) || (a == b);
}

R::OfxsGPUFF
split(double v)
{
    const float hi = (float)v;

    return R::ofxsGPUMakeFF( hi, (float)(v - (double)hi) );
}

} // namespace

int
main()
{
    struct Worst { double corrected = 0., plain = 0.; };
    std::map<double, Worst> worst; // by |y|
    double plainWorst = 0.;

    for ( const SxGPUPow::Case& c : SxGPUPow::cases() ) {
        Worst& w = worst[std::fabs(c.y)];
        const float r = R::ofxsGPUFFPow( R::ofxsGPUMakeFF(c.xHi, c.xLo), R::ofxsGPUMakeFF(c.yHi, c.yLo) );
        w.corrected = (std::max)( w.corrected, SxGPUPow::error(r, c) );
        w.plain = (std::max)( w.plain, SxGPUPow::error(R::pow(c.xHi, c.yHi), c) );
    }
    check(worst.size() == 15, "every exponent has cases");
    for (const auto& w : worst) {
        char what[200];
        std::snprintf(what, sizeof(what), "y = +-%g: relative error %.3g (plain pow: %.3g)", w.first, w.second.corrected, w.second.plain);
        std::printf("%s\n", what);
        check(w.second.corrected <= 3e-7, what);
        plainWorst = (std::max)(plainWorst, (w.first <= 101.) ? w.second.plain : 0.);
    }
    check(plainWorst > 3e-6, "the plain pow is not enough at the exponent 100");

    static const float special[] = { 0.f, -0.f, 1e-40f, FLT_TRUE_MIN, HUGE_VALF, -HUGE_VALF, NAN, -1.f };
    for (float x : special) {
        for (float y : { 0.01f, 0.5f, 1.f, 3.f, 100.f, -2.f }) {
            for (float lo : { 0.f, 1e-45f, -1e-45f }) { // (an x.lo that a division by x.hi would blow up)
                const float r = R::ofxsGPUFFPow( R::ofxsGPUMakeFF(x, lo), R::ofxsGPUMakeFF(y, 1e-9f) );
                check( sameFloat( r, R::pow(x, y) ), "x = " + std::to_string(x) + ", y = " + std::to_string(y) + ": the plain pow" );
            }
        }
    }
    check( R::ofxsGPUFFPow( split(10.0000001), split(100.) ) == HUGE_VALF, "an overflow is infinite" );
    check( R::ofxsGPUFFPow( split(9.9999999), split(100.) ) == HUGE_VALF, "an overflow with a negative correction is infinite, not NaN" );
    check( R::ofxsGPUFFPow( split(0.10000001), split(100.) ) == 0.f, "an underflow is 0" );

    return SxCheck::summary("gpu pow");
}
