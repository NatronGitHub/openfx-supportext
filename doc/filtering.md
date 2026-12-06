Filtering and transforms in SupportExt
======================================

This note covers the filters of `ofxsFilter.h`, the render paths of
`Transform3x3Plugin` (`ofxsTransform3x3.cpp`, `ofxsTransform3x3Processor.h`),
and the Downscale Filtering parameter. Pixel centres are at integer + 0.5. J
is the derivative of the inverse transform (source per output pixel), and s₁ ≥
s₂ are its singular values.

The filters
-----------

`FilterEnum`, in the order of the Filter choice. The plug-ins built on
Transform3x3 list the last three only with `eFilterSetSinc`.

| Filter | Kernel | Radius | Interpolating | Clamp | Exact zeros at integers |
|---|---|---|---|---|---|
| Impulse | nearest pixel | ½ | yes | no | yes |
| Box | area of the pixel (supersampled) | ½ | — (an area) | no | — |
| Bilinear | tent | 1 | yes | no | yes |
| Cubic | cubic Hermite, 1 + x²(2\|x\| − 3) | 1 | yes | no | yes |
| Keys | Mitchell–Netravali B = 0, C = ½ (Catmull–Rom) | 2 | yes | yes | yes |
| Simon | B = 0, C = ¾ | 2 | yes | yes | yes |
| Rifman | B = 0, C = 1 | 2 | yes | yes | yes |
| Mitchell | B = ⅓, C = ⅓ | 2 | no (smooths) | yes | — |
| Parzen | B = 1, C = 0 (cubic B-spline) | 2 | no (smooths) | no | — |
| Notch | B = 1.5, C = −¼ | 2 | no (smooths) | no | — |
| Lanczos4 | sinc(x) sinc(x/2) | 2 | yes | yes | yes |
| Lanczos6 | sinc(x) sinc(x/3) | 3 | yes | yes | yes |
| Sinc4 | sinc(x), truncated | 2 | yes | yes | yes |

- **Interpolating:** the kernel is 1 at 0 and 0 at the other integers, so the
  filter returns a pixel's value at its centre.
- **Clamp** (`ofxsFilterUsesClamp`): a stage whose weights can be negative
  clamps its result to the range of its inputs when Clamp is checked. A stage
  with nonnegative weights cannot overshoot and is not clamped. The column
  shows the filters whose own kernel has negative weights.
- **Exact zeros:** the weights at nonzero integer offsets are exactly 0.0 and
  the centre's exactly 1.0. The sinc-based weights are set exactly there,
  rather than taken from sin(πk)/(πk) in double (`ofxsFilterSinc`). This is what lets the
  copy path include these filters.

The render paths
----------------

Transform3x3's processor takes, in this order, the first path that applies.
Each gives the per-pixel interpolation's result.

1. **Copy**: an integer translation, quarter turn or flip at scale 1,
   with an interpolating filter, and no -0, NaN or ±inf among the samples read.
   The output is a pixel copy, bit for bit the interpolation.
2. **Two passes**: an axis-aligned or axis-swapping transform. The
   vertical pass sums the source rows into one line, and the horizontal pass
   samples that line.
   - Where nothing is scaled down, the output is the per-pixel
     interpolation bit for bit, as the tests check.
   - Scaled-down pixels with Downscale Filtering (`OfxsFilterPrefilterSeparable`,
     Exact's or Feline's taps) are summed in another order than the per-pixel
     prefilter, so the float output may differ from it in the last bit: at most
     1 unit in the last place was measured, and the tests allow 2. With
     Feline's taps, no difference was measured.
3. **Feline, lazily**: with Feline, another affine transform, where the
   cost rule below prefers it (`OfxsFilterFelineLazy`). The derivatives, the
   footprint and its probes are then the same at every pixel, and the probes
   of nearby pixels read the same values of the Gaussian-filtered source.
   Those values, and the first pass of their separable Gaussian, are computed
   where the probes' taps read them, once each, cached per tile of 16 × 16
   output pixels. They are stored in float, so the output may differ from the
   per-pixel one in the last place: at most 1 unit of 1 was measured, and the
   tests allow 2. The output is the same, byte for byte, however the host
   splits the image into render windows.
4. **Per pixel**: every other transform (perspective included), and every
   transform with motion blur (each sample is a transform; when the samples
   are all the same, the render is the single-transform one above).

With Downscale Filtering Rows, the render is the pixel copy or per pixel
(`ofxsFilterInterpolate2DRows`): the two passes and the lazy Feline are not
taken.

Downscale Filtering
-------------------

The choice `kParamFilterDownscale` (`ofxsFilterDescribeParamDownscale`). The
indices are `FilterDownscaleEnum`. The C++ default argument is Off, so that a
plug-in that passes nothing renders its projects as before; the plug-ins of
openfx-misc pass Exact in their new versions (Transform, TransformMasked,
Card3D, and CornerPin, CornerPinMasked and Reformat from version 2) and Off in
their released ones; DirBlur passes nothing (Off). A value outside the options
fails the render
with "Unknown downscale filtering", as an unknown Filter does.

- **Off**: the image is supersampled with the bilinear filter where it is
  scaled down. This is the filtering of the versions before this parameter,
  and the default that released plug-in versions pass.
- **Exact**: the chosen filter's kernel is widened by the norm of each row of J
  (up to 16) along each source axis (`ofxsFilterInterpolate2DPrefilter`). This
  is exact where the rows of J are orthogonal (scales, quarter turns,
  rotations with a uniform scale). Elsewhere (skews, rotated non-uniform
  scales, perspective), it blurs the footprint's long axis and aliases along
  its short one.
- **Feline**: the elliptical Gaussian (EWA, Heckbert 1989) of each output
  pixel's footprint, approximated by Feline (McCormack, Perry, Farkas and
  Jouppi, SIGGRAPH 1999; WRL research report 99/1): isotropic Gaussian probes
  along the ellipse's major axis. The chosen filter interpolates the source
  filtered by those Gaussians, which add to its own reconstruction only the
  prefilter of the downscale. Where the image is not scaled down, the output is
  the chosen filter. It is closer to EWA than Exact where the footprint is not
  aligned with the source axes, and further where it is (see the measurements).
- **Rows**: the filtering of the reference host's Transform, along the rows of
  the output (`ofxsFilterInterpolate2DRows`, "Rows as implemented" below). It
  is the only option that changes the image where it is not scaled down: a
  rotated image keeps harder pixels. It is not a default of any plug-in.

A plug-in whose transform is only a scale, a translation, flips and a
quarter turn (Reformat), where
Exact is exact, offers Off and Exact only (`eFilterDownscaleSetOffExact`).

Draft renders use Off.

**In a plug-in.** Describe the choice with
`ofxsFilterDescribeParamDownscale(desc, page, default, set)`, or through
`Transform3x3DescribeInContextEnd(…, eTransform3x3FilteringSincPrefilter, default)`,
with Off as the default of the released versions. A plug-in that renders by
itself calls `ofxsFilterInterpolate2DPrefilter` (Exact),
`ofxsFilterInterpolate2DFeline` (Feline, with one `OfxsFilterFelineGaussCache`
per thread) or `ofxsFilterInterpolate2DRows` (Rows) with the derivatives J at
each pixel, renders Off in draft renders, and widens its source RoI as in "The
RoI rules" below.

### Rows as implemented

A row of the output is a line across the source, of direction (Jxx, Jyx).

- If |Jxx| ≥ |Jyx|, the line follows the rows of the source. The filter along
  x is centred on the sample (fx) and widened by |Jxx|, the step along the row.
  In each source column i that it takes in, the filter along y is centred on
  the line, at fy + (Jyx / Jxx) (i + 0.5 − fx), and widened by |Jyy|.
- Otherwise the same with x and y exchanged: along y centred on fy and widened
  by |Jyx|; in each source row, along x centred on the line and widened by
  |Jxy|.
- Widths under 1 are 1, and they stop at 16 as Exact's. The weights of each
  axis are divided by their sum.
- The kernels are read from a table of 64 entries per pixel
  (`ofxsFilterRowsKernel`): a filter widened by w goes through it by
  round(64 / w) entries per pixel, and a tap d entries from the sample reads
  the entry ⌈d − 1/2⌉ (a tie reads the lower entry).
- The table of Mitchell is the cubic of B = C = 0.33 (0.89 at 0, 0.055 at one
  pixel), not 1/3. The tables of Lanczos4, Lanczos6 and Sinc4, whose truncated
  kernels do not sum to 1 over taps one pixel apart, are corrected: the entry
  within half a pixel of the sample (−32 < entry ≤ 32) is 1 minus the other
  entries one pixel apart.
- Impulse and Box are not kernel filters: they are `ofxsFilterInterpolate2D`.

So one white pixel turned by 30° with Cubic gives 0.054 to its two neighbours
in its row and nothing to the pixels above and below, where the other options
give all eight neighbours a part.

**Measured.** Every rule above was read from the reference's renders of one
white pixel: 70 affine transforms (translations, scales, rotations, skews and
their products) to 5 decimals, and every filter on a translated checker; the Mitchell kernel from
translations by k / 64 pixel; the tie from a scale of 0.7 about a pixel corner
with Lanczos4, where the samples of some rows fall between two source pixels.
What does not match:

- **Perspective.** The filter along the row matches (centre and width |Jxx|).
  The filter of the other axis is centred on the line, but its width is not
  |Jyy|: it is wider, by 3 to 8 % in a measured corner pin, it differs from
  one source column to the next within one output pixel, and none of the
  derivatives tried gives it (|Jyy| at the pixel or where the row crosses the
  column, the norms of the rows or of the columns of J, det J / |Jxx|, finite
  differences, the forward transform's). Rows uses |Jyy| at the pixel: on a
  hard-edged checker shrunk in perspective, the difference is 0.037 (0.059
  with Exact).
- **Near a tie.** The reference computes positions in single precision: a tap
  within about 0.01 entry of a tie may read the other entry, and at exactly 45 degrees it follows one axis or the other from a row to the next (isolated pixels,
  4 in 484 for a rotation by 75° at a pixel aspect ratio of 16/15).
- **The right edge** of a picture scaled down with Black Outside: the last
  column differs.

The test `functional_prefilter_rows` checks the table, the tie, the definition
and the reach.

### Feline as implemented

**The model.** Heckbert's resampling filter has the covariance
Σ_recon + c² J Jᵀ in the source: the reconstruction, plus the output pixel's
prefilter (the Gaussian of standard deviation c below) mapped into the source.
Here the chosen filter's interpolation, of blur σ_recon, stands for the whole
resampling filter where nothing is scaled down: it is what Transform renders
at scale 1, so it already plays the part of the pixel's prefilter there. Only
the prefilter beyond one source pixel is added, c² max(J Jᵀ − I, 0), and the
target is, along each axis of the footprint,

σ_total² = σ_recon² + c² max(s² − 1, 0),

with s the singular value of J, capped at 16 as Exact's widths are. Feline
adds to the interpolation the Gaussian that brings it to that total:
σ_F² = σ_total² − σ_recon², so σ_F = c √(max(s² − 1, 0)), whatever the filter
(σ_recon only sizes the probes, below). c = 0.39055 is the standard deviation
of the prefilter, the Gaussian exp(−2x²) − exp(−2) on |x| < 1 (one output
pixel). Below, "EWA" is this target, the elliptical Gaussian of
c² max(J Jᵀ − I, 0) followed by the chosen filter's interpolation.

At s ≤ 1 along both axes, σ_F = 0 and the output is the chosen filter, bit
for bit. It starts from 0 at scale 1 for every filter, so it is continuous,
with no switch.

**The probes.** In radius units (R = σ_F / c = √(max(s² − 1, 0)) per singular
value), the probes are laid out on the footprint's total radii, the
reconstruction included: T = √(R² + ρ²), with ρ = σ_recon / c from the table
`ofxsFilterFelineRecon` (the transfer-function fit below).

- **The line**, as in the paper on T: the probes are D = T₂ apart along the
  major axis, at the multiples k D with |k D| ≤ T₁ − D, weighted
  exp(−2 (k D / T₁)²). There are 2 T₁ / D − 1 of them, at most 16 (at the
  cap, 15 whole probes and two of weight ½); beyond that, the spacing is
  widened to D = 2 T₁ / 17.
- **The continuous count** (deviation): the paper rounds the count, which
  makes it jump where it crosses a half integer. Here the count's fractional
  part weighs the two probes beyond the line.
- **The radii** (deviation): the paper clamps the ellipse's radii to at least
  one texel. Here the probes are laid out on the total radii T = √(R² + ρ²),
  the reconstruction included (Heckbert's unified filter, which the paper
  mentions, with ρ for 1), and each probe is the interpolation (ρ) of a
  Gaussian of c R₂, so that it covers T₂. The probes are always at the
  multiples of D, with one at the centre; the paper offsets them by D/2 for an
  even count.
- **Each probe's Gaussian** has the variance c² max(D² − ρ², R₂²): the minor
  axis's R₂, or, where the cap widened the spacing, what the widening adds
  beyond the reconstruction. Over a sweep of 23 rotated footprints (anisotropy 1
  to 16, minor scale 1 to 4), the cap widens the probes of 4 (Cubic), 6 (Keys)
  and 9 (Lanczos6) of them, by at most 0.63, 0.66 and
  0.69 source pixels of standard deviation on the minor axis.
- **The Gaussian** (deviation): each probe is the chosen filter's
  interpolation of the source filtered by a discrete separable Gaussian, shared
  by all of a pixel's probes. The paper uses a mip-mapped Gaussian on the
  texels. Lindeberg's discrete Gaussian exp(−v) Iₙ(v) (Iₙ the modified Bessel
  function) is used, truncated to the taps |n| ≤ ⌈4√v⌉ and renormalised.
  Before the truncation its variance is exactly v for every v, the small ones
  included, where a sampled Gaussian has almost none,
  and it is the identity at v = 0.
- **Aligned footprints** (the rows of J orthogonal): the same probes, along the
  longer source axis. The Gaussian and the interpolation are separable, so the
  probes' taps are merged per axis, and the two-pass path renders them as the
  per-pixel evaluation (no difference measured; the tests allow 2 units in the
  last place). The aligned and unaligned computations agree
  where they meet (a rotation by 10⁻⁹ degrees, within 10⁻⁴).
- **Clamp**: the Gaussian and the line have nonnegative weights and
  don't clamp. The interpolation clamps as the chosen filter does: each row to
  its two nearest values, then the column to its two nearest rows, on the
  Gaussian-filtered values. A probe that clamps can't be merged, so with Clamp
  and a filter whose kernel has negative weights, aligned footprints are
  rendered per pixel.

**The lazy render and its cost rule.** For an affine transform, the lazy path
computes each value of the filtered source F and of its first pass H once per
tile, where the probes read them. The rule compares two estimates, in
multiply-adds per component and per output pixel, with n the probe count, R the
filter's radius and N the Gaussian's half width:

- lazy: n (2R)² for the interpolations, plus (2N + 1 + 8) for each value of F
  and of H that the pixel computes, with F at most min(n (2R)², |det J|) values
  and H at most min(F (2N + 1), |det J|);
- per pixel: n ((2R + 2N)² + 2 (2R)(2N + 1) + 64), the merged taps and their
  construction.

The lazy path is taken where its estimate is the
smaller, which matches the measurements below. Its memory is two regions of at
most 2¹⁸ source pixels (a tile's taps), each value 4 floats and an int with
RGBA: about 10 MB per thread. The last discrete Gaussian computed is kept by
the caller (per thread in the processor, per object in the two-pass and lazy
renders), not in thread-local storage, which macOS never unloads.

### Measurements

All on an Apple M5 Pro, one thread, float RGBA, Cubic unless stated;
ns per output pixel, on a shared machine: a rerun at a higher load was up to 2
times slower in places, so compare the columns of a row rather than absolute
times. The renders are compared with a brute-force evaluation of
the target (EWA above): the elliptical Gaussian exp(−2q²) − exp(−2), q < 1,
of radii √(max(s² − 1, 0)) along the singular directions of J, sampled 16 × 16 per
source pixel, each sample the chosen filter's interpolation
(`functional_prefilter_feline`), on a natural image (smooth waves and
hard-edged discs) and a zone plate. Exact is compared with the same reference.

**Quality.** The RMS from EWA of Feline divided by that of the best Exact
(Cubic, Keys or Lanczos6), with Keys and Cubic as the chosen filter:

| Footprint | Natural | Zone plate |
|---|---|---|
| skew 1 at 1/4 | 0.39–0.51 | 0.85–0.96 |
| rotated 4:1 | 0.24–0.25 | 0.31–0.37 |
| rotated 8:1 | 0.26 | 0.34 |
| rotated 16:1 | 0.20–0.21 | 0.20 |
| rotated 16:2 | 0.62–0.64 | 1.10–1.11 |
| perspective | 0.40–0.43 | 0.87–0.89 |
| aligned: scale 1/8, 1/2 | 7.0–14.7 | 18–113 |
| aligned: rotation, uniform 1/4 | 3.0–3.8 | 2.3–12.9 |

The test asserts at most 1.15 on the unaligned footprints; the worst measured
is 1.11. On aligned footprints Feline is 2 to 113 times further from EWA than
Exact, which is exact for them: Feline's Gaussian is discrete, on the source
grid, before the interpolation, so the copies of the image's spectrum at the
multiples of the sampling frequency are attenuated only by the interpolation
kernel; Exact and EWA filter continuously. Without the probe line along the
major axis (a separable Gaussian of each axis's own width) the gap was 2 to 24
times, with a jump of up to 0.07 where the footprint stops being aligned; the
probe line everywhere keeps Feline continuous. For aligned transforms, Exact is
the better choice.

**Speed** (64 × 64 windows of a 4096² source): the Feline render the processor
takes (two passes, lazy or per pixel, by the cost rule), the per-pixel and the
lazy renders forced, and Exact with three filters.

| Footprint | Feline (path) | Feline per pixel | Feline lazy | Exact Cubic | Exact Keys | Exact Lanczos6 |
|---|---|---|---|---|---|---|
| skew 1 at 1/4 | 412 (lazy) | 467 | 401 | 68 | 230 | 675 |
| rotated 45°, 4:1 | 120 (lazy) | 427 | 121 | 51 | 112 | 354 |
| rotated 45°, 8:1 | 243 (lazy) | 806 | 246 | 100 | 275 | 902 |
| rotated 45°, 16:1 | 555 (lazy) | 1304 | 550 | 241 | 946 | 2882 |
| rotated 30°, 8:2 | 388 (lazy) | 704 | 374 | 113 | 255 | 852 |
| rotated 30°, 16:4 | 1236 (lazy) | 1468 | 1235 | 245 | 1040 | 3002 |
| perspective | 606 (per pixel) | 595 | — | 115 | 363 | 1055 |
| scale 1/8, 1/2 | 48 (two passes) | 292 | — | 62 | 165 | 573 |
| rotated 30°, uniform 1/2 | 77 (lazy) | 131 | 77 | 36 | 67 | 235 |
| rotated 30°, uniform 1/4 | 211 (per pixel) | 211 | 266 | 59 | 154 | 521 |
| rotated 30°, uniform 1/8 | 455 (per pixel) | 443 | 1026 | 152 | 537 | 1522 |
| rotated 30°, uniform 1/16 | 1547 (per pixel) | 1543 | 4166 | 570 | 2382 | 5757 |
| rotated 30°, uniform 1/32 | 2145 (per pixel) | 2151 | 2167 | 1159 | 2851 | 6769 |

The cost rule takes the faster path in every case. Feline costs 2 to 6 times
Exact with Cubic (less in two passes), within a factor of 2 of Exact with Keys,
and less than Exact with Lanczos6.

**Rejected: a Gaussian pyramid.** For heavy uniform downscales, a
mip-map-like pyramid (discrete Gaussian of variance ¾ and halving per level,
the rest a Gaussian at the coarsest fitting level) was prototyped. It was
slower than the per-pixel render at every level (590 against 174 ns at 1/4,
9742 against 1727 at 1/16, in a run on a busier machine), 0.005 to 0.03 RMS
from the definition, and 2 to 3 times further from EWA from 1/4 on. The lazy
render pays where few probes share many filtered values (small downscales,
anisotropic footprints). For large uniform downscales, a probe needs a whole
column of first-pass values per tap, more than the merged taps of the
per-pixel render, and the cost rule then takes the per-pixel render.

**The 16× cap.** σ_F, Exact's widths and the RoI reach all stop at a downscale
of 16 (`kOfxsFilterPrefilterMaxWidth`); beyond it the output aliases.

### σ_interp, the reconstruction of each filter

σ_interp, written σ_recon above, was estimated three ways. Feline uses the
second, the transfer-function fit, in `ofxsFilterFelineRecon` (as ρ = σ_recon / c),
to lay its probes out on the footprint's total width.

1. **Second moment**, √(∫x²k / ∫k). This fails for interpolating kernels:
   the second moment of Keys (which reproduces quadratics), Lanczos4 and
   Lanczos6 is 0, and that of Simon, Rifman and Sinc4 is negative. Yet they all
   blur.
2. **Transfer function**: the response H(f) of the interpolation averaged over
   sub-pixel phases, fitted by exp(−2π²σ²f²) over f ∈ [0, 0.5] cycles per
   pixel. Over [0, 0.25], the sharp filters fit σ = 0.
3. **End to end**: the σ_interp that minimises the RMS difference to
   brute-force EWA of "the Gaussian of σ_total² − σ_interp², then the chosen
   interpolation". The test set: scales 1, 0.9, 0.75, 0.5, 0.25 and 1/16;
   anisotropy 1, 2 and 8; angles 0° and 20°; a natural image (smooth waves
   and hard-edged discs) and a zone plate; 144 renders of 20 × 20 pixels.

| Filter | 1: second moment | 2: H fit [0, 0.5] | 3: best | 3: best per scale (1, 0.9, 0.75, 0.5) |
|---|---|---|---|---|
| Impulse, Box | 0.289 | 0.298 | 0.327 | 0.25 0.35 0.35 0.50 |
| Bilinear | 0.408 | 0.420 | 0.574 | 0.55 0.55 0.45 0.45 |
| Cubic | 0.365 | 0.374 | 0.395 | 0.50 0.40 0.35 0.45 |
| Keys | 0 | 0.325 | 0.330 | 0.30 0.35 0.30 0.35 |
| Simon | < 0 | 0.301 | 0.270 | 0.25 0.25 0.25 0.25 |
| Rifman | < 0 | 0.277 | 0.216 | 0.15 0.20 0.20 0.20 |
| Mitchell | 0.333 | 0.409 | 0.475 | 0.55 0.55 0.40 0.45 |
| Parzen | 0.577 | 0.591 | 0.711 | 0.70 0.70 0.75 0.60 |
| Notch | 0.707 | 0.759 | ≥ 0.8 | 0.80 0.80 0.80 0.75 |
| Lanczos4 | 0 | 0.321 | 0.325 | 0.25 0.30 0.30 0.30 |
| Lanczos6 | 0 | 0.266 | 0.259 | 0.20 0.25 0.25 0.25 |
| Sinc4 | < 0 | 0.149 | 0 | 0 0 0 0 |

Findings:

- From scale 1 down to 0.5, the end-to-end optimum stays within about 0.15 of
  the transfer-function fit, and the mean RMS with the fit is within 3 × 10⁻⁴
  of that with the optimum. (Method 3 was run with an earlier Feline; method 2,
  which the code uses, depends only on the kernels.)
- Below 1/2, σ_interp cannot be identified: at 1/4 and 1/16 the end-to-end
  optimum runs to the search limit for every filter, since the interpolation's
  share of σ_total is negligible there and the measure is dominated by
  Feline's own shape (a line of round probes against EWA's ellipse).

The numbers come from the kernels of `ofxsFilterKernel`, reimplemented in a
one-channel program (not in the repository): method 2 averages each filter's transfer function over
64 sub-pixel phases before the fit, and method 3 renders the 144 cases above
against a brute-force EWA.

The RoI rules
-------------

`Transform3x3Plugin::getPrefilterRoIExpansion` widens the source RoI beyond
the filter's own support R (`ofxsFilterExpandRoI`), in canonical
coordinates, by the larger of the unfielded and the fielded render's margin:

- **Exact**: R (w − 1) source pixels per axis, where w is the bound of the
  prefilter widths over the output region (`ofxsFilterPrefilterWidthsBound`).
  The bound is exact for an affine transform. For a projective one it comes
  from the corners, and it is the cap where the horizon is in the region.
- **Feline**: its reach less R (`ofxsFilterPrefilterFelineReach`): the larger
  of Exact's R w (the pixels not scaled down) and w + ρ + R + ⌈4 c r⌉. The
  probes lie within the footprint's total half extent T₁ ≤ w + ρ of the sample
  along each axis; each reads the interpolation's R taps around it, each of
  them the Gaussian's ⌈4 c r⌉ taps around that, where r, the probes' radius,
  is at most max(√(min(wx, wy)² + ρ²), 2 (√(wx² + wy²) + ρ) / 17). The lazy render
  reads the same taps.
- **Rows**: R (wx + wy − 1) + 1, with the widths of Exact's bound. The filter
  of the other axis is centred on the line, up to the reach of the filter
  along the row away from the sample, and the table rounds the widths.
- **canTransform**: a host that concatenates the transform with upstream ones
  (Natron) renders a footprint up to half a source pixel larger than this
  effect's, so half a pixel is added on each side.

The tests `functional_prefilter_roi` (the width bound, Feline's reach),
`functional_prefilter_rows` (Rows' reach) and
`functional_transform3x3_roi` (the RoI action's conversion to canonical
coordinates) check these rules.
