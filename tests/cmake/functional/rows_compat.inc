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
    { "d3c/cubic/47.99/0", "near a tie (remains)", kRowsCompatLine, 256, 512, 512, 1.0, { 0, 0, 512, 512 }, OFX::eFilterCubic, false, { 47.989999999999995, 0.0, -12029.439999999999, 0.0, 47.989999999999995, -12029.439999999999, 0.0, 0.0, 1.0 }, { 249, 256, 263, 257 }, 0, 5 },
};

const RowsCompatSample kRowsCompatSamples[] = {
    { 249, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 253, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 256, 256, { 0.0106811523f, 0.f, 0.f, 0.0106811523f } },
    { 257, 256, { 0.f, 0.f, 0.f, 0.f } },
    { 261, 256, { 0.f, 0.f, 0.f, 0.f } },
};

const Residual kResiduals[] = {
    { "d3c/cubic/47.99/0", 1, 0.00036 }, // near a tie (remains): 1 pixel, up to 0.00034
};
