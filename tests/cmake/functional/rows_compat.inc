// rows_compat.inc: the reference host's Transform, CornerPin2D and Card3D renders for functional_rows_compat, 32-bit
// float, written by parity/rows_compat.py (inc) from black-box renders of the reference host, sampled at pixel
// centres (see that script to regenerate it): per scene its name, the difference it shows, the source (kind,
// argument, format, pixel aspect ratio, RoD), the filter, the Clamp (negatives clipped), the inverse transform
// in pixels (output to source), the window compared (inside the reference's bounding box and the format), and
// its samples: every pixel where Rows (compat) differed from the reference by more than 1e-5 when it was written,
// up to 60 of those where only Rows did, and every 4th pixel along x and y; then the twins of the scenes where
// Rows (compat) still differs (kResiduals): the pixels past 1e-5, and a bound 5 % over the largest difference,
// rounded up to two digits.
const RowsCompatScene kRowsCompatScenes[] = {
    { "d3b/cubic/47/2", "entries beyond a downscale of 48", kRowsCompatLine, 258, 512, 512, 1.0, { 0, 0, 512, 512 }, OFX::eFilterCubic, false, { 47.0, 0.0, -11776.0, 0.0, 47.0, -11776.0, 0.0, 0.0, 1.0 }, { 249, 256, 263, 257 }, 0, 4 },
    { "d3/cubic/48/3", "entries beyond a downscale of 48", kRowsCompatLine, 259, 512, 512, 1.0, { 0, 0, 512, 512 }, OFX::eFilterCubic, false, { 48.0, 0.0, -12032.0, 0.0, 48.0, -12032.0, 0.0, 0.0, 1.0 }, { 249, 256, 263, 257 }, 4, 4 },
    { "d3c/cubic/48.0001/39", "entries beyond a downscale of 48", kRowsCompatLine, 295, 512, 512, 1.0, { 0, 0, 512, 512 }, OFX::eFilterCubic, false, { 48.0001, 0.0, -12032.0256, 0.0, 48.0001, -12032.0256, 0.0, 0.0, 1.0 }, { 249, 256, 263, 257 }, 8, 5 },
    { "d3/cubic/50/6", "entries beyond a downscale of 48", kRowsCompatLine, 262, 512, 512, 1.0, { 0, 0, 512, 512 }, OFX::eFilterCubic, false, { 50.0, 0.0, -12544.0, 0.0, 50.0, -12544.0, 0.0, 0.0, 1.0 }, { 249, 256, 263, 257 }, 13, 6 },
    { "d3/Lanczos6/64/0", "entries beyond a downscale of 48", kRowsCompatLine, 256, 512, 512, 1.0, { 0, 0, 512, 512 }, OFX::eFilterLanczos6, false, { 64.0, 0.0, -16128.0, 0.0, 64.0, -16128.0, 0.0, 0.0, 1.0 }, { 250, 256, 262, 257 }, 19, 7 },
    { "d3/cubic/128/32", "entries beyond a downscale of 48", kRowsCompatLine, 288, 512, 512, 1.0, { 0, 0, 512, 512 }, OFX::eFilterCubic, false, { 128.0, 0.0, -32512.0, 0.0, 128.0, -32512.0, 0.0, 0.0, 1.0 }, { 252, 256, 260, 257 }, 26, 2 },
    { "d3c/cubic/47.99/0", "near a tie (remains)", kRowsCompatLine, 256, 512, 512, 1.0, { 0, 0, 512, 512 }, OFX::eFilterCubic, false, { 47.989999999999995, 0.0, -12029.439999999999, 0.0, 47.989999999999995, -12029.439999999999, 0.0, 0.0, 1.0 }, { 249, 256, 263, 257 }, 28, 5 },
};

const RowsCompatSample kRowsCompatSamples[] = {
    { 249, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 253, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 257, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 261, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 249, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 253, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 257, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 261, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 249, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 253, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 256, 256, { 0.0131835938f, 0.f, 0.f, 0.0131835938f } },
    { 257, 256, { 0.0078125f, 0.f, 0.f, 0.0078125f } },
    { 261, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 249, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 253, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 255, 256, { 0.0078125f, 0.f, 0.f, 0.0078125f } },
    { 256, 256, { 0.0126123428f, 0.f, 0.f, 0.0126123428f } },
    { 257, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 261, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 250, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 253, 256, { 0.000364125561f, 0.f, 0.f, 0.000364125561f } },
    { 254, 256, { -0.00206479314f, 0.f, 0.f, -0.00206479314f } },
    { 255, 256, { 0.00917276274f, 0.f, 0.f, 0.00917276274f } },
    { 256, 256, { 0.00991043076f, 0.f, 0.f, 0.00991043076f } },
    { 257, 256, { -0.00215264689f, 0.f, 0.f, -0.00215264689f } },
    { 258, 256, { 0.000395124371f, 0.f, 0.f, 0.000395124371f } },
    { 252, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 256, 256, { 0.00817859173f, 0.f, 0.f, 0.00817859173f } },
    { 249, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 253, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 256, 256, { 0.0106811523f, 0.f, 0.f, 0.0106811523f } },
    { 257, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 261, 256, { 0.f, 0.f, 0.f, 0.f } },
};

const Residual kResiduals[] = {
    { "d3c/cubic/47.99/0", 1, 0.00036 }, // near a tie (remains): 1 pixel, up to 0.00034
};
