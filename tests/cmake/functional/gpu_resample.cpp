// functional_gpu_resample: the C++ reference build of the GPU resampling kernel ofxsGPUTransformNone
// (gpu/ofxsGPUResample.h, doc/gpu-filters.md Sections 3 to 6 and 10) against the CPU render of Downscale Filtering
// None (gpu_resample_cases.h: ofxsFilterTransformCentre and ofxsFilterInterpolate2D).
//
// What it checks, for the 13 filters, with and without Deringing and Black Outside, in both arithmetics (mixed and
// float-float): every output sample within R12 plus the per-pixel path's term of Section 6, and of the CPU's class
// (NaN, +-inf, finite) but for class ties at the overflow threshold; on noisy, mixed-sign and special-float plates
// (+-inf, NaN, values near FLT_MAX whose float sums overflow where the CPU's double doesn't, subnormals); under the
// identity, half-pixel translations, a rotation with a scale, a perspective, and at x near 7600. It prints, per
// arithmetic, the samples past R12 alone (which the path's term accepts) and the largest error in units of R12.
// With --study, the precision study of the design (Section 7.2) on 1920x1080 plates instead, one line per case.
//
// Why: the kernel is the GPU's twin of the CPU's per-pixel interpolation, and the reference build runs the same
// source on every platform, without a GPU, so that its arithmetic is checked in CI.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "SxCheck.h"
#include "gpu_resample_cases.h"

#include "ofxsGPUReference.h"
OFXS_GPU_REFERENCE_BEGIN
#include "ofxsGPUResample.h"
OFXS_GPU_REFERENCE_END

namespace {
using SxCheck::check;
using namespace SxResample;
namespace R = OFX::GPUReference;

void
referenceRender(const OfxsGPUTransformParams& p,
                const Plate& src,
                std::vector<float>& out)
{
    out.assign( (std::size_t)(p.win.x2 - p.win.x1) * (p.win.y2 - p.win.y1) * 4, -12345.f );
    const OfxRectI win = { p.win.x1, p.win.y1, p.win.x2, p.win.y2 };
    const std::uint8_t* s = reinterpret_cast<const std::uint8_t*>( src.data.data() );
    std::uint8_t* d = reinterpret_cast<std::uint8_t*>( out.data() );
    R::forEachPixel(win, [&](int ix, int iy) { R::ofxsGPUTransformNone(&p, s, d, ix, iy); });
}

struct Case
{
    const char* name;
    OfxRectI bounds;
    OfxRectI win;
    OFX::Matrix3x3 H;
};

std::vector<Case>
cases()
{
    std::vector<Case> v;
    const OfxRectI b = { 0, 0, 96, 80 };
    const OfxRectI w = { -6, -5, 50, 40 }; // the edges included
    v.push_back( { "identity", b, w, OFX::Matrix3x3() } );
    v.push_back( { "half-pixel translation", b, w, OFX::Matrix3x3(1., 0., 0.5, 0., 1., -0.25, 0., 0., 1.) } );
    v.push_back( { "rotation 17 degrees, scale 0.9", b, w, rotation(17., 3.3, -2.1, 48., 40., 0.9) } );
    v.push_back( { "rotation 2 degrees, magnified 1.7", b, w, rotation(2., 20.3, 7.7, 48., 40., 1.7) } );
    v.push_back( { "perspective", b, w, perspective(48., 40.) } );
    const OfxRectI bf = { 7560, 0, 7656, 80 };
    v.push_back( { "rotation 2 degrees at x ~ 7600", bf, OfxRectI{ 7570, 4, 7630, 50 }, rotation(2., 20.3, 7.7, 7600., 40.) } );

    return v;
}

void
runChecks()
{
    long pastR12[2] = { 0, 0 };
    double maxRatio[2] = { 0., 0. };
    for (const Case& cs : cases()) {
        for (Content content : { Content::eNoisy, Content::eMixedSign, Content::eSpecial }) {
            Plate src(cs.bounds);
            fill(src, content, 7u);
            for (OFX::FilterEnum filter : kFilters) {
                for (int opts = 0; opts < 4; ++opts) {
                    const bool deringing = (opts & 1) != 0;
                    const bool blackOutside = (opts & 2) != 0;
                    std::vector<float> cpu;
                    cpuRender(filter, cs.H, cs.win, src, blackOutside, deringing, false, cpu);
                    for (int arith = 0; arith < 2; ++arith) {
                        const OfxsGPUTransformParams p = paramsFor(filter, cs.H, cs.win, src, blackOutside, deringing, false, arith);
                        std::vector<float> g;
                        referenceRender(p, src, g);
                        Stats s;
                        compare(filter, cs.H, cs.win, src, blackOutside, g, cpu, s);
                        pastR12[arith] += s.pastR12;
                        maxRatio[arith] = (std::max)(maxRatio[arith], s.maxR12Ratio);
                        const std::string what = std::string(cs.name) + ", " + contentName(content) + ", " + filterName(filter) +
                                                 (deringing ? ", Deringing" : "") + (blackOutside ? ", Black Outside" : "") +
                                                 (arith ? ", float-float" : ", mixed");
                        check(s.pastThreshold == 0 && s.classDiff == 0,
                              what + ": within R12 and the path's term, of the CPU's class" +
                              (s.firstFailure.empty() ? std::string() : " (first: " + s.firstFailure + ")"));
                    }
                }
            }
        }
    }
    // the overflow recomputation: rows of +-3e38 whose float sums overflow, the exact values in range
    {
        Plate src( OfxRectI{ 0, 0, 24, 24 } );
        for (int y = 0; y < 24; ++y) {
            for (int x = 0; x < 24; ++x) {
                for (int c = 0; c < 4; ++c) {
                    src.at(x, y, c) = ( (x + y + c) % 2 ) ? 3e38f : -3e38f + (float)c * 1e37f;
                }
            }
        }
        const OFX::Matrix3x3 H(1., 0., 0.5, 0., 1., 0.37, 0., 0., 1.);
        const OfxRectI win = { 3, 3, 20, 20 };
        for (OFX::FilterEnum filter : kFilters) {
            for (int deringing = 0; deringing < 2; ++deringing) {
                std::vector<float> cpu;
                cpuRender(filter, H, win, src, false, deringing != 0, false, cpu);
                for (int arith = 0; arith < 2; ++arith) {
                    std::vector<float> g;
                    referenceRender(paramsFor(filter, H, win, src, false, deringing != 0, false, arith), src, g);
                    Stats s;
                    compare(filter, H, win, src, false, g, cpu, s);
                    check(s.pastThreshold == 0 && s.classDiff == 0,
                          std::string("near FLT_MAX, ") + filterName(filter) + (deringing ? ", Deringing" : "") +
                          (arith ? ", float-float" : ", mixed") + ": the CPU's finite values where the float sums overflow" +
                          (s.firstFailure.empty() ? std::string() : " (first: " + s.firstFailure + ")"));
                }
            }
        }
    }
    // Clamp (eFilterClampNegative's): negative results are 0
    {
        Plate src( OfxRectI{ 0, 0, 32, 32 } );
        fill(src, Content::eMixedSign, 3u);
        const OFX::Matrix3x3 H = rotation(11., 0.3, 0.2, 16., 16.);
        const OfxRectI win = { 2, 2, 30, 30 };
        std::vector<float> cpu;
        cpuRender(OFX::eFilterLanczos6, H, win, src, false, false, true, cpu);
        std::vector<float> g;
        referenceRender(paramsFor(OFX::eFilterLanczos6, H, win, src, false, false, true, OFXS_GPU_ARITH_MIXED), src, g);
        Stats s;
        compare(OFX::eFilterLanczos6, H, win, src, false, g, cpu, s);
        check(s.pastThreshold == 0 && s.classDiff == 0 && *std::min_element( g.begin(), g.end() ) >= 0.f,
              "Clamp: negative results are 0, the others the CPU's");
    }
    for (int arith = 0; arith < 2; ++arith) {
        std::printf("%s: %ld samples past R12 alone (accepted by the path's term), largest error %.3g R12\n",
                    arith ? "float-float" : "mixed", pastR12[arith], maxRatio[arith]);
    }
}

// --study: the precision of both arithmetics against the CPU on 1920 x 1080 plates (Section 7.2)
void
runStudy()
{
    const OfxRectI frame = { 0, 0, 1920, 1080 };
    struct StudyCase
    {
        const char* name;
        Content content;
        OfxRectI bounds;
        OfxRectI win;
        OFX::Matrix3x3 H;
    };
    const StudyCase studies[] = {
        { "smooth", Content::eSmooth, frame, frame, rotation(2., 20.3, 7.7, 960., 540.) },
        { "noisy", Content::eNoisy, frame, frame, rotation(2., 20.3, 7.7, 960., 540.) },
        { "mixed-sign noisy", Content::eMixedSign, frame, frame, rotation(2., 20.3, 7.7, 960., 540.) },
        { "noisy, x ~ 7600", Content::eNoisy, OfxRectI{ 7344, 412, 7856, 668 }, OfxRectI{ 7344, 412, 7856, 668 },
          rotation(2., 20.3, 7.7, 7600., 540.) },
        { "mixed-sign, x ~ 7600", Content::eMixedSign, OfxRectI{ 7344, 412, 7856, 668 }, OfxRectI{ 7344, 412, 7856, 668 },
          rotation(2., 20.3, 7.7, 7600., 540.) },
    };
    const OFX::FilterEnum filters[] = { OFX::eFilterCubic, OFX::eFilterKeys, OFX::eFilterLanczos4, OFX::eFilterLanczos6, OFX::eFilterSinc4 };
    std::printf("study | case | filter | arithmetic | past R12 | largest error / R12 | largest relative | past threshold\n");
    for (const StudyCase& st : studies) {
        Plate src(st.bounds);
        fill(src, st.content, 11u);
        for (OFX::FilterEnum filter : filters) {
            std::vector<float> cpu;
            cpuRender(filter, st.H, st.win, src, false, false, false, cpu);
            for (int arith = 0; arith < 2; ++arith) {
                std::vector<float> g;
                referenceRender(paramsFor(filter, st.H, st.win, src, false, false, false, arith), src, g);
                Stats s;
                compare(filter, st.H, st.win, src, false, g, cpu, s);
                std::printf("study | %s | %s | %s | %.3g %% | %.3g | %.3g | %ld\n", st.name, filterName(filter),
                            arith ? "float-float" : "mixed", 100. * s.pastR12 / (double)s.samples, s.maxR12Ratio,
                            s.maxRel, s.pastThreshold + s.classDiff);
            }
        }
    }
}
} // namespace

int
main(int argc,
     char** argv)
{
    SxMock::install();
    if ( (argc > 1) && !std::strcmp(argv[1], "--study") ) {
        runStudy();

        return 0;
    }
    runChecks();

    return SxCheck::summary("gpu resample");
}
