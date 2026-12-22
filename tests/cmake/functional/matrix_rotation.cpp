// functional_matrix_rotation: the rotations of ofxsMatrix2D.h (#296).
// - exact: at the multiples of 90 degrees, as plug-ins compute them (ofxsToRadians(90 k), as
//   Transform and GodRays do, or k * (pi / 2)), ofxsSinCos gives exactly 0 and +-1, and so do
//   ofxsSinCosDegrees and ofxsMatRotation.
// - exact about a centre: the same quarter turns about a centre, built as Transform builds them
//   (ofxsMatInverseTransformCanonical, ofxsMatTransformCanonical), are the exact matrices, translation
//   included.
// - unchanged: at every other angle, ofxsMatRotation(r), ofxsMatRotation(-r) (as Transform.cpp,
//   GodRays, SeNoise and ReadSVG call it), ofxsMatRotationAroundPoint and the canonical builders, from
//   radians and from degrees, are the matrices that std::sin and std::cos give, built as before #296
//   (the ref* copies below), within kUlps units in the last place of the matrix's largest entry (and
//   1). A released plug-in renders these angles, and its output must not change beyond rounding:
//   compilers merge sin(x) and cos(x) into one sincos call, which differs from them by one ulp at a
//   few angles in some libms (macOS arm64), and contract the multiply-adds of the translations, which
//   is fine. Each matrix is built in its own non-inlined function, as a plug-in's call is. The test is
//   also built at -O2 with -ffp-contract=fast (and -mfma on x86-64 where the CPU has it):
//   functional_matrix_rotation_contract.
// The angles: every hundredth of a degree in [-720, 720], random radians and degrees, the doubles
// next to the quarter turns, 0, -0 and tiny angles.
//
// Prints one line per failed check (at most 20), and exits with 0 if all passed.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>

#include "SxCheck.h"

#include "ofxsMatrix2D.h"

#if defined(_MSC_VER)
#define SX_NOINLINE __declspec(noinline)
#else
#define SX_NOINLINE __attribute__( (noinline) )
#endif

namespace {

using SxCheck::gFailures;

// the builders as they were before #296 (ofxsMatrix2D.h at 472a249), with std::cos and std::sin
inline OFX::Matrix3x3
refRotation(double rads)
{
    double c = std::cos(rads);
    double s = std::sin(rads);

    return OFX::Matrix3x3(c, s, 0, -s, c, 0, 0, 0, 1);
}

inline OFX::Matrix3x3
refRotationAroundPoint(double rads,
                       double px,
                       double py)
{
    return OFX::ofxsMatTranslation(px, py) * ( refRotation(rads) * OFX::ofxsMatTranslation(-px, -py) );
}

inline OFX::Matrix3x3
refInverseTransformCanonical(double translateX,
                             double translateY,
                             double scaleX,
                             double scaleY,
                             double skewX,
                             double skewY,
                             bool skewOrderYX,
                             double rads,
                             double centerX,
                             double centerY)
{
    if (std::fabs(scaleX) < FLT_MIN ) {
        scaleX = scaleX > 0 ? FLT_MIN : -FLT_MIN;
    }
    if (std::fabs(scaleY) < FLT_MIN ) {
        scaleY = scaleY > 0 ? FLT_MIN : -FLT_MIN;
    }

    return OFX::ofxsMatTranslation(centerX, centerY) *
           OFX::ofxsMatScale(1. / scaleX, 1. / scaleY) *
           OFX::ofxsMatSkewXY(-skewX, -skewY, !skewOrderYX) *
           refRotation(rads) *
           OFX::ofxsMatTranslation(-translateX, -translateY) *
           OFX::ofxsMatTranslation(-centerX, -centerY);
}

inline OFX::Matrix3x3
refTransformCanonical(double translateX,
                      double translateY,
                      double scaleX,
                      double scaleY,
                      double skewX,
                      double skewY,
                      bool skewOrderYX,
                      double rads,
                      double centerX,
                      double centerY)
{
    return OFX::ofxsMatTranslation(centerX, centerY) *
           OFX::ofxsMatTranslation(translateX, translateY) *
           refRotation(-rads) *
           OFX::ofxsMatSkewXY(skewX, skewY, skewOrderYX) *
           OFX::ofxsMatScale(scaleX, scaleY) *
           OFX::ofxsMatTranslation(-centerX, -centerY);
}

// The matrices, each in its own non-inlined function: m = 0 to 6 below, the new code and the
// reference (ref = true) built by the same expression. The transform parameters are not
// constants, as in a plug-in (volatile: the compiler can't fold them).
volatile double gTx = 12.5, gTy = -7.25, gSx = 1.3, gSy = 0.7, gKx = 0.1, gKy = -0.2, gCx = 320., gCy = 240.;
const int kMatrices = 7;
const char* const kNames[kMatrices] = {
    "ofxsMatRotation(r)", "ofxsMatRotation(-r)", "ofxsMatRotationAroundPoint", "ofxsMatInverseTransformCanonical",
    "ofxsMatTransformCanonical", "ofxsMatInverseTransformCanonical(ofxsToRadians(deg))",
    "ofxsMatTransformCanonical(ofxsToRadians(deg)), skew order YX"
};

SX_NOINLINE OFX::Matrix3x3 newM0(double r) { return OFX::ofxsMatRotation(r); }
SX_NOINLINE OFX::Matrix3x3 refM0(double r) { return refRotation(r); }
SX_NOINLINE OFX::Matrix3x3 newM1(double r) { return OFX::ofxsMatRotation(-r); }
SX_NOINLINE OFX::Matrix3x3 refM1(double r) { return refRotation(-r); }
SX_NOINLINE OFX::Matrix3x3 newM2(double r) { return OFX::ofxsMatRotationAroundPoint(r, gCx, gCy); }
SX_NOINLINE OFX::Matrix3x3 refM2(double r) { return refRotationAroundPoint(r, gCx, gCy); }
SX_NOINLINE OFX::Matrix3x3 newM3(double r) { return OFX::ofxsMatInverseTransformCanonical(gTx, gTy, gSx, gSy, gKx, gKy, false, r, gCx, gCy); }
SX_NOINLINE OFX::Matrix3x3 refM3(double r) { return refInverseTransformCanonical(gTx, gTy, gSx, gSy, gKx, gKy, false, r, gCx, gCy); }
SX_NOINLINE OFX::Matrix3x3 newM4(double r) { return OFX::ofxsMatTransformCanonical(gTx, gTy, gSx, gSy, gKx, gKy, false, r, gCx, gCy); }
SX_NOINLINE OFX::Matrix3x3 refM4(double r) { return refTransformCanonical(gTx, gTy, gSx, gSy, gKx, gKy, false, r, gCx, gCy); }
// from degrees, as Transform's getInverseTransformCanonical (r is then in degrees)
SX_NOINLINE OFX::Matrix3x3 newM5(double d) { return OFX::ofxsMatInverseTransformCanonical(gTx, gTy, gSx, gSy, gKx, gKy, false, OFX::ofxsToRadians(d), gCx, gCy); }
SX_NOINLINE OFX::Matrix3x3 refM5(double d) { return refInverseTransformCanonical(gTx, gTy, gSx, gSy, gKx, gKy, false, OFX::ofxsToRadians(d), gCx, gCy); }
SX_NOINLINE OFX::Matrix3x3 newM6(double d) { return OFX::ofxsMatTransformCanonical(gTx, gTy, gSx, gSy, gKx, gKy, true, OFX::ofxsToRadians(d), gCx, gCy); }
SX_NOINLINE OFX::Matrix3x3 refM6(double d) { return refTransformCanonical(gTx, gTy, gSx, gSy, gKx, gKy, true, OFX::ofxsToRadians(d), gCx, gCy); }

OFX::Matrix3x3
build(int m,
      bool ref,
      double a)
{
    switch (m) {
    case 0: return ref ? refM0(a) : newM0(a);
    case 1: return ref ? refM1(a) : newM1(a);
    case 2: return ref ? refM2(a) : newM2(a);
    case 3: return ref ? refM3(a) : newM3(a);
    case 4: return ref ? refM4(a) : newM4(a);
    case 5: return ref ? refM5(a) : newM5(a);
    default: return ref ? refM6(a) : newM6(a);
    }
}

// prints a failed check (counted by SxCheck::fails()), the first 20 only
void
report(const char* what)
{
    if (gFailures <= 20) {
        std::printf("FAIL %s\n", what);
    }
}

// whether rads is a quarter turn as ofxsSinCos detects it (the angles that the reference must not cover)
bool
isQuarterTurn(double rads)
{
    const double a = std::fabs(rads);
    const double k = std::nearbyint( a / (OFX::ofxsPi() / 2) );

    return k != 0. && k < 1e15 && ( OFX::ofxsToRadians(90. * k) == a || k * (OFX::ofxsPi() / 2) == a );
}

// unchanged: the 7 matrices at the angle a (radians for m < 5, degrees for m >= 5), against the reference, within
// kUlps units in the last place of the largest entry of the reference (and of 1)
constexpr double kUlps = 4.;
long gAngles = 0;
long gMatrices = 0;
void
checkUnchanged(double rads,
               double deg)
{
    ++gAngles;
    for (int m = 0; m < kMatrices; ++m) {
        const double a = (m < 5) ? rads : deg;
        if ( (m < 5) ? isQuarterTurn(a) : isQuarterTurn( OFX::ofxsToRadians(a) ) ) {
            continue;
        }
        const OFX::Matrix3x3 n = build(m, false, a);
        const OFX::Matrix3x3 r = build(m, true, a);
        ++gMatrices;
        double scale = 1.;
        for (int i = 0; i < 9; ++i) {
            scale = std::fmax( scale, std::fabs(r.m[i]) );
        }
        bool close = true;
        for (int i = 0; i < 9; ++i) {
            close = close && ( std::fabs(n.m[i] - r.m[i]) <= kUlps * 0x1p-52 * scale );
        }
        if ( SxCheck::fails(!close) ) {
            char buf[256];
            std::snprintf(buf, sizeof buf, "unchanged: %s at %.17g %s: not the matrix of std::sin and std::cos within %g ulp",
                          kNames[m], a, (m < 5) ? "radians" : "degrees", kUlps);
            report(buf);
        }
    }
}

void
testUnchanged()
{
    for (long i = -72000; i <= 72000; ++i) { // every hundredth of a degree, as radians and as degrees
        const double deg = i * 0.01;
        checkUnchanged(OFX::ofxsToRadians(deg), deg);
    }
    std::mt19937 g(296);
    std::uniform_real_distribution<double> ur(-20., 20.);
    std::uniform_real_distribution<double> ud(-1000., 1000.);
    for (int i = 0; i < 200000; ++i) {
        checkUnchanged( ur(g), ud(g) );
    }
    // the doubles next to the quarter turns, both forms, both signs: they are not quarter turns
    for (int k = -40; k <= 40; ++k) {
        for (double q : { OFX::ofxsToRadians(90. * k), k * (OFX::ofxsPi() / 2) }) {
            double lo = q;
            double hi = q;
            double dlo = 90. * k;
            double dhi = 90. * k;
            for (int j = 0; j < 4; ++j) {
                lo = std::nextafter(lo, -HUGE_VAL);
                hi = std::nextafter(hi, HUGE_VAL);
                dlo = std::nextafter(dlo, -HUGE_VAL);
                dhi = std::nextafter(dhi, HUGE_VAL);
                checkUnchanged(lo, dlo);
                checkUnchanged(hi, dhi);
            }
        }
    }
    for (double a : { 0., -0., 1e-300, -1e-300, 4e-17, -4e-17, 1e-8, -1e-8 }) {
        checkUnchanged(a, a);
    }
    std::printf("unchanged: %ld angles, %ld matrices against the reference\n", gAngles, gMatrices);
}

// exact: the quarter turns k = -40..40 (k != 0), as ofxsToRadians(90 k) and as k * (pi / 2)
void
testExact()
{
    int n = 0;
    for (int k = -40; k <= 40; ++k) {
        if (k == 0) {
            continue;
        }
        const int q = ( (k % 4) + 4 ) % 4;
        const double se = (q == 1) ? 1. : (q == 3) ? -1. : 0.;
        const double ce = (q == 0) ? 1. : (q == 2) ? -1. : 0.;
        const OFX::Matrix3x3 Re(ce, se, 0, -se, ce, 0, 0, 0, 1);
        for (int form = 0; form < 3; ++form) {
            double s;
            double c;
            OFX::Matrix3x3 R;
            if (form == 0) {
                OFX::ofxsSinCos(OFX::ofxsToRadians(90. * k), &s, &c);
                R = OFX::ofxsMatRotation( OFX::ofxsToRadians(90. * k) );
            } else if (form == 1) {
                OFX::ofxsSinCos(k * (OFX::ofxsPi() / 2), &s, &c);
                R = OFX::ofxsMatRotation( k * (OFX::ofxsPi() / 2) );
            } else {
                OFX::ofxsSinCosDegrees(90. * k, &s, &c);
                R = OFX::ofxsMatRotation( -OFX::ofxsToRadians(-90. * k) );
            }
            ++n;
            if ( SxCheck::fails( (s != se) || (c != ce) || !(R == Re) ) ) {
                char buf[256];
                std::snprintf(buf, sizeof buf, "exact: %d degrees (%s): sin %.17g, cos %.17g instead of %g, %g",
                              90 * k, form == 0 ? "ofxsToRadians" : form == 1 ? "k * pi / 2" : "ofxsSinCosDegrees", s, c, se, ce);
                report(buf);
            }
        }
    }
    std::printf("exact: %d quarter turns\n", n);
}

// exact about a centre: the quarter turns k = -40..40 (k != 0) about a centre, built as Transform builds them from
// its parameters (ofxsMatInverseTransformCanonical, or ofxsMatTransformCanonical when inverted), from degrees
// (ofxsToRadians(90 k)) and as k * (pi / 2), are the matrices with the exact cos and sin, translation included
// (#296: with the rounded cos and sin, 270 degrees about (320, 240) gave a translation y of -79.999999999999943,
// which ofxsMatSnapNegligible doesn't touch). A centre on a pixel corner or centre ((320, 240), that of 640x480, for
// |k| <= 4, the case of #296, then random), scales by powers of 2 and a translation that brings the output's (0, 0) to the source point (px, py),
// so that every entry of the exact matrix is representable, whatever the order of the operations.
void
testExactAboutCentre()
{
    std::mt19937 g(296);
    std::uniform_real_distribution<double> u(0., 1.);
    const double kScales[4] = { 1., 0.5, 0.25, 2. };
    int n = 0;
    for (int k = -40; k <= 40; ++k) {
        if (k == 0) {
            continue;
        }
        const int q = ( (k % 4) + 4 ) % 4;
        const double s = (q == 1) ? 1. : (q == 3) ? -1. : 0.;
        const double c = (q == 0) ? 1. : (q == 2) ? -1. : 0.;
        for (int form = 0; form < 2; ++form) {
            const double rads = form ? k * (OFX::ofxsPi() / 2) : OFX::ofxsToRadians(90. * k);
            for (int invert = 0; invert < 2; ++invert) {
                const bool fixed = std::abs(k) <= 4; // (320, 240): the case of #296
                const double cx = fixed ? 320. : std::floor( (u(g) - 0.5) * 2000 ) / 2;
                const double cy = fixed ? 240. : std::floor( (u(g) - 0.5) * 2000 ) / 2;
                const double scaleX = kScales[g() % 4];
                const double scaleY = kScales[g() % 4];
                const double px = 40. + (g() % 160);
                const double py = 30. + (g() % 120);
                double tx;
                double ty;
                OFX::Matrix3x3 He;
                OFX::Matrix3x3 H;
                if (!invert) {
                    // src = C + diag(1/scale) Rot (out - T - C), Rot = (c s; -s c) (ofxsMatRotation)
                    const double ax = (px - cx) * scaleX; // = Rot (-T - C)
                    const double ay = (py - cy) * scaleY;
                    tx = -cx - (c * ax - s * ay); // -T - C = Rot^T (ax, ay)
                    ty = -cy - (s * ax + c * ay);
                    He = OFX::Matrix3x3(c / scaleX, s / scaleX, px,
                                        -s / scaleY, c / scaleY, py,
                                        0, 0, 1);
                    H = OFX::ofxsMatInverseTransformCanonical(tx, ty, scaleX, scaleY, 0., 0., false, rads, cx, cy);
                } else {
                    // src = C + T + Rot^T diag(scale) (out - C)
                    const double bx = -cx * scaleX; // diag(scale) (-C)
                    const double by = -cy * scaleY;
                    tx = px - cx - (c * bx - s * by);
                    ty = py - cy - (s * bx + c * by);
                    He = OFX::Matrix3x3(c * scaleX, -s * scaleY, px,
                                        s * scaleX, c * scaleY, py,
                                        0, 0, 1);
                    H = OFX::ofxsMatTransformCanonical(tx, ty, scaleX, scaleY, 0., 0., false, rads, cx, cy);
                }
                bool same = true;
                for (int i = 0; i < 3; ++i) {
                    for (int j = 0; j < 3; ++j) {
                        same = same && ( H(i, j) == He(i, j) );
                    }
                }
                ++n;
                if ( SxCheck::fails(!same) ) {
                    char buf[512];
                    std::snprintf(buf, sizeof buf, "exact about a centre: %s%d degrees (%s) about (%g, %g), scale (%g, %g): "
                                  "translation (%.17g, %.17g) instead of (%g, %g), or not the exact rotation",
                                  invert ? "inverted " : "", 90 * k, form ? "k * pi / 2" : "ofxsToRadians", cx, cy, scaleX, scaleY,
                                  H(0, 2), H(1, 2), He(0, 2), He(1, 2));
                    report(buf);
                }
            }
        }
    }
    std::printf("exact about a centre: %d quarter turns\n", n);
}
} // namespace

int
main()
{
    testExact();
    testExactAboutCentre();
    testUnchanged();
    return SxCheck::summary("matrix rotation");
}
