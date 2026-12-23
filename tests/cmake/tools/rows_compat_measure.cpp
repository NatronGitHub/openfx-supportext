// rows_compat_measure: renders the scenes of a measure file with Rows and Rows (compat), per pixel and through the row
// buffer (transform3x3InterpolateRow, as functional_rows_compat renders them), and prints each window's RGBA, for
// parity/rows_compat.py, which compares them with the reference host's renders and writes
// tests/cmake/functional/rows_compat.inc. Built by tests/cmake on demand (target rows_compat_measure), not by default.
//
//   rows_compat_measure SCENES.txt > SCENES.out
//
// Input per scene (parity/rows_compat.py scenes): "scene NAME\n filter F par P black B clamp C H h0..h8\n
// src x1 y1 x2 y2 format x1 y1 x2 y2 window x1 y1 x2 y2\n" then "rle K" and K pairs "count value": the
// (x2 - x1) (y2 - y1) 4 floats of the source, rows bottom up. clamp: 0 none, 1 the source range, 2
// eFilterClampNegative's Deringing, 3 its Clamp (negatives clipped), 4 both. Output per scene and mode: "render NAME
// rows|compat pixel|buffer", then one line of RGBA values per row of the window. Exits with 2 if SCENES.txt can't be
// opened, 3 at a malformed scene.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "MockHost.h"

#include "ofxsFilter.h"
#include "ofxsTransform3x3Processor.h"

int
main(int argc, char** argv)
{
    SxMock::install();
    SxMock::Host host;
    SxMock::currentHost() = &host;
    if (argc != 2) {
        std::fprintf(stderr, "usage: rows_compat_measure SCENES.txt\n");

        return 2;
    }
    FILE* in = std::fopen(argv[1], "r");
    if (!in) {
        return 2;
    }
    char name[512];
    while (std::fscanf(in, " scene %511s", name) == 1) {
        int filter, black, sb[4], fb[4], wb[4];
        double par, h[9];
        int clampArg = 0;
        // a malformed scene ends the input (exit 3)
        bool read = std::fscanf(in, " filter %d par %lf black %d clamp %d H", &filter, &par, &black, &clampArg) == 4;
        for (double& v : h) {
            read = read && (std::fscanf(in, "%lf", &v) == 1);
        }
        read = read && (std::fscanf(in, " src %d %d %d %d format %d %d %d %d window %d %d %d %d", &sb[0], &sb[1], &sb[2], &sb[3], &fb[0],
                                    &fb[1], &fb[2], &fb[3], &wb[0], &wb[1], &wb[2], &wb[3]) == 12);
        int runs = 0; // run-length: runs pairs "count value"
        read = read && (std::fscanf(in, " rle %d", &runs) == 1);
        if ( !read || (sb[2] <= sb[0]) || (sb[3] <= sb[1]) ) {
            std::fprintf(stderr, "rows_compat_measure: malformed scene %s\n", name);
            std::fclose(in);

            return 3;
        }
        const int sw = sb[2] - sb[0], sh = sb[3] - sb[1];
        std::vector<float> data( (size_t)sw * sh * 4 );
        size_t at = 0;
        for (int r = 0; r < runs; ++r) {
            long count = 0;
            float v = 0.f;
            if (std::fscanf(in, "%ld %f", &count, &v) != 2) {
                std::fprintf(stderr, "rows_compat_measure: malformed pixels in scene %s\n", name);
                std::fclose(in);

                return 3;
            }
            for (long i = 0; i < count && at < data.size(); ++i) {
                data[at++] = v;
            }
        }
        SxMock::Props props;
        props.p[kOfxImagePropData] = { (void*)&data[0] };
        props.i[kOfxImagePropRowBytes] = { (int)(sw * 4 * sizeof(float)) };
        props.d[kOfxImagePropPixelAspectRatio] = { par };
        props.s[kOfxImageEffectPropComponents] = { kOfxImageComponentRGBA };
        props.s[kOfxImageEffectPropPixelDepth] = { kOfxBitDepthFloat };
        props.s[kOfxImageEffectPropPreMultiplication] = { kOfxImagePreMultiplied };
        props.i[kOfxImagePropRegionOfDefinition] = { sb[0], sb[1], sb[2], sb[3] };
        props.i[kOfxImagePropBounds] = { sb[0], sb[1], sb[2], sb[3] };
        props.s[kOfxImagePropField] = { kOfxImageFieldNone };
        props.s[kOfxImagePropUniqueIdentifier] = { "source" };
        props.d[kOfxImageEffectPropRenderScale] = { 1., 1. };
        std::unique_ptr<OFX::Image> image( new OFX::Image( props.handle() ) );
        const OFX::Matrix3x3 H(h[0], h[1], h[2], h[3], h[4], h[5], h[6], h[7], h[8]);
        void (*interpolateRow)(const OFX::Transform3x3Sampling&, const OFX::Matrix3x3&, int, int, int, float*) = nullptr;
        (void)OFX::ofxsFilterDispatch<OFX::eFilterSetSinc>( (OFX::FilterEnum)filter, false, [&](auto f, auto /*c*/) {
            interpolateRow = &OFX::transform3x3InterpolateRow<float, 4, decltype(f)::value>;
        } );
        const int w = wb[2] - wb[0];
        for (int mode = 0; mode < 4; ++mode) { // rows, compat; per pixel, row buffer
            // clamp: 0 none, 1 the source range, 2 eFilterClampNegative's Deringing, 3 its Clamp (negatives clipped), 4 both
            OFX::Transform3x3Sampling s = { image.get(), image->getBounds(), black != 0, false, clampArg == 1 || clampArg == 2 || clampArg == 4, false };
            if (clampArg >= 2) {
                s.clampMode = OFX::FilterClampEnum::eFilterClampNegative;
                s.clipNegative = (clampArg >= 3);
            }
            s.rows = true;
            s.rowsCompat = (mode & 1) != 0;
            s.rowsFormat = true;
            s.format = { fb[0], fb[1], fb[2], fb[3] };
            OFX::OfxsFilterRowsScratch scratch;
            s.rowsScratch = (mode & 2) ? &scratch : nullptr;
            std::printf("render %s %s %s\n", name, (mode & 1) ? "compat" : "rows", (mode & 2) ? "buffer" : "pixel");
            std::vector<float> out( (size_t)w * 4 );
            for (int y = wb[1]; y < wb[3]; ++y) {
                interpolateRow(s, H, y, wb[0], wb[2], &out[0]);
                for (int i = 0; i < w * 4; ++i) {
                    if (s.clipNegative && out[i] < 0.f) {
                        out[i] = 0.f; // (Transform3x3Processor clips the output rows)
                    }
                    std::printf("%.9g ", out[i]);
                }
                std::printf("\n");
            }
        }
    }
    std::fclose(in);

    return 0;
}
