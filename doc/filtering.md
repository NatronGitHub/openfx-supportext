Filtering and transforms in SupportExt
======================================

This note covers the filters of `ofxsFilter.h`, the render paths of
`Transform3x3Plugin` (`ofxsTransform3x3.cpp`, `ofxsTransform3x3Render.h`,
`ofxsTransform3x3Processor.h`), and the Downscale Filtering parameter. Pixel
centres are at integer + 0.5. J is the derivative of the inverse transform
(source per output pixel), and s₁ ≥ s₂ are its singular values.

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
- **Clamp** (`ofxsFilterUsesClamp`): in the released plug-in versions
  (`eFilterClampSourceRange`), a stage whose weights can be negative clamps
  its result to the range of its nearby inputs when Clamp is checked, not to
  the range of the whole source. Per pixel, and in each pass of the unscaled
  two-pass render, each 1D interpolation is clamped to the two pixels that
  bracket the sample, so the result stays within the 2×2 nearest pixels. Exact
  where the transform scales down, and Rows at every scale, clamp to every
  source pixel the kernel reads. Feline clamps each probe, on the
  Gaussian-filtered values (see Feline). Supersampling, where the transform
  scales down, clamps only its centre sample. With Black outside, a black
  pixel counts as 0: per pixel and in the unscaled two-pass render, any pixel
  outside the source's bounds; in the stages that read taps (Exact, Rows,
  Feline), a pixel beyond the RoD. A stage with nonnegative weights cannot
  overshoot and is not clamped. The column shows the filters whose own kernel
  has negative weights.

- **Clamp and Deringing in the new plug-in versions**
  (`eFilterClampNegative`): two independent checkboxes, both off by default.
  - **Clamp** clamps as the reference host does, with every filter: the output
    is set to 0 where it is negative, before the mask and Mix, and values
    above 0 are kept. Rows also sets to 0, in each source column under the
    line, the result of its filter across the line, before it filters along
    the line. The source is not clipped. The other paths (Supersampling,
    Exact, Feline, and None) set only the output to 0, so where the first
    pass has negative values (a source with negative values, or the ringing
    of a sharp filter), Clamp's result with Rows can differ from theirs.
  - **Deringing** is the range clamp above, per pass: in a stage whose weights
    can be negative, each 1D pass is clamped to the minimum and maximum of the
    values it read, tracked in its tap loop. Each row result lies in its row's
    range, so the second pass's range lies within the released 2D range:
    Deringing lets less ringing through. Each path clamps in the order it
    filters. Per pixel (None too, at every scale), in the unscaled two-pass
    render (axis-aligned transforms that scale nothing down), Supersampling
    where the transform scales down (its centre sample) and in Feline's
    probes, the released clamp is already separable and is kept: along the
    source rows (x), each interpolation to the two values that bracket the
    sample, then along the columns (y), to the two row results that bracket
    it. Exact, where the transform scales down, clamps each row's sum to the
    range of its taps in that row, then the sum of those row results to their
    range; Exact's axis-aligned two-pass render does the same, rows first
    (each source row's results are computed once and kept for the next output
    lines). Rows, at every scale, clamps each column's sum (across the
    line) to the range of the pixels it read, then the sum along the line to
    the range of those column results, where Clamp clips its first pass. A
    black tap counts as 0 in its pass's range, and a row (Rows: a column) with
    no tap in the bounds as a first-pass result of 0. A NaN result stays NaN
    on every path: in Exact and Rows a pass that read only NaNs has an empty
    range and is not clamped; per pixel, Supersampling and Feline, the clamp
    keeps a NaN (the released versions' Feline gives it the smaller bracketing
    value). Clamping the rows first or the columns first gives different
    results at a corner or a diagonal edge; the clamp test measures the
    difference. Deringing alone renders as the released Clamp, except in Exact
    where the transform scales down, in Rows, and where the released Feline
    turns a NaN into a number. No filter, path or Downscale Filtering
    option except Rows (compat) makes a NaN from infinite samples: per pixel
    and in two passes, Box's area integral, Supersampling, Exact, Feline,
    Rows and the motion blur's mean all weigh an infinite sample as a huge
    value, so it gives ±inf at the pixels that read it (nothing where its
    weight is 0, and a finite value where infinities of both signs and of
    exactly equal weights cancel; weights that differ by a rounding leave
    the sign of that rounding), and Clamp then gives the range of the taps
    as above. Each pass takes its own limit: a pass result that is ±inf is
    a sample of the next pass. Exact and Feline take their limits in the
    same order in their per-pixel and two-pass renders (the columns first,
    or with Deringing the rows first), so the two give the same limits.
    Feline's lazy render (where it caches the source filtered by its Gaussian)
    filters with the Gaussian along x, then along y, then with the filter,
    where its per-pixel render merges them: where infinities of both signs
    meet, the two can give opposite infinities, or an infinity against a
    finite value (with Deringing, +inf against 0), in either direction. Only a
    NaN sample gives NaN. Rows (compat) keeps its plain sums, unguarded, where
    infinities of both signs give NaN, as the reference host's Rows does
    (measured, see "Rows (compat)").
  - **Both:** each pass is clamped to its range, then (Rows' first pass)
    clipped, and the output is clipped last.
  - **At the identity** (where the plug-in sees one: no transform, or a
    directional blur of Amount 0; without motion blur, between a source and an
    output of the same pixel aspect ratio, at every render scale), the source
    passes through, whatever the filter, Clamp and Deringing, as in the
    reference host: Clamp only sets its negative values to 0, before the mask
    and Mix. Deringing alone is then a plain identity, and so is Clamp where
    the mask and Mix keep the source (Mix 0, outside the mask, no channel).
    The released versions' Clamp filters at the identity.
  - **Concatenation:** when a host folds a chain of transforms into one, the
    effect that renders the folded transform applies its own filter settings,
    Clamp and Deringing included, as it does for Filter.
- **Exact zeros:** the weights at nonzero integer offsets are exactly 0.0 and
  the centre's exactly 1.0. The sinc-based weights are set exactly there,
  rather than taken from sin(πk)/(πk) in double (`ofxsFilterSinc`,
  `ofxsFilterSincWeights`, and Exact's widened taps,
  `ofxsFilterPrefilterSincWeights`). This is what lets the copy path include
  these filters.

The render paths
----------------

Transform3x3's processor takes, in this order, the first path that applies.
Each gives the per-pixel interpolation's result within a few units in the
last place, except where the copy says otherwise.

1. **Copy**: an integer translation, quarter turn or flip at scale 1,
   with an interpolating filter. The output is a pixel copy, which is the
   interpolation's result where no sample is NaN, except that -0 stays -0
   (the interpolation gives +0). An infinite sample is copied, as the
   interpolation's limit gives it (its neighbours' weights are exactly 0, and
   a zero weight ignores its sample). A NaN sample is copied as it is, where
   the interpolation would spread it to the neighbouring pixels. Rows
   (compat) copies only where it reads no sample of weight 0 (see "Rows
   (compat)" below).
2. **Two passes**: an axis-aligned or axis-swapping transform. The
   vertical pass sums the source rows into one line, and the horizontal pass
   samples that line.
   - Where nothing is scaled down, the output is the per-pixel
     interpolation within a few units in the last place (the compiler may
     fuse the multiply-adds of the two paths differently), as the tests check.
   - With Downscale Filtering None, the same holds at every scale, scaled
     down or not, for the axis-aligned transforms. With the axes swapped, the
     second pass reads every source row that the window's columns cover,
     about d W rows per output row (W the window's width, d the source
     pixels per output pixel along the output rows), against T² taps per
     pixel for a filter of T taps per axis: with d above T, None is rendered
     per pixel, as Supersampling is wherever a pixel is scaled down.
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

With Downscale Filtering Rows, the render is the pixel copy or the row
buffer (`OfxsFilterRowsRow`): along each output row, the filter across the
row of each source column (or row) that the row reads is computed once and
kept for the next pixels, which then only filter along the row. With motion
blur (one pixel per call), Rows renders per pixel
(`ofxsFilterInterpolate2DRows`), as the row buffer does where a pixel's step
along the row is wider than 64 source pixels (near the horizon of a
perspective). The row buffer weighs each column's sum where the per-pixel
render weighs each pixel, and draws the row's line once per row where the
per-pixel render draws it from each pixel. So a transform with motion blur
and the same transform without it may differ by float rounding: a few
values by a unit in the last place, and near a horizon, where the rounding
of the line moves a tap to the next table entry, a few by up to 6.4e-3
(measured). Affine transforms in the passes of eFilterClampNegative (Clamp,
and Deringing with the filters that it clamps) render the same within a few
units in the last place; with the filters that Deringing doesn't clamp, such
as Bilinear and Cubic, Deringing alone renders as the plain filter, within
float rounding. Rows doesn't take the two passes or the lazy Feline.

Downscale Filtering
-------------------

The choice `kParamFilterDownscale` (`ofxsFilterDescribeParamDownscale`). The
indices are `FilterDownscaleEnum`, in the order Exact, Rows, Rows (compat),
Feline, Supersampling, None (see "Choosing an option" below for why). The C++
default argument is Exact; a plug-in version that rendered with supersampling
before the parameter existed passes Supersampling, so that its projects render
as before. The plug-ins of openfx-misc pass Exact in their new versions
(Transform, TransformMasked, Card3D, CornerPin and CornerPinMasked from
version 2, Reformat from version 3) and Supersampling in their released ones,
and DirBlur passes Supersampling. A `Transform3x3Plugin` without the parameter
renders with Supersampling. A value outside the options fails the render with
"Unknown downscale filtering", as an unknown Filter does.

- **Exact**: the chosen filter's kernel is widened by the norm of each row of J
  (up to 64) along each source axis (`ofxsFilterInterpolate2DPrefilter`). This
  is exact where the rows of J are orthogonal (scales, quarter turns,
  rotations with a uniform scale). Elsewhere (skews, rotated non-uniform
  scales, perspective), it blurs the footprint's long axis and aliases along
  its short one. With Black Outside, the image's edges are antialiased (as
  with Supersampling, Feline and Rows): the derivatives are kept outside the
  source, so that the output
  pixels outside it get the widened kernel too (instead of the plain filter),
  and the edge fades out as it fades in. Where the image is scaled down, these
  are the pixels whose footprint, grown by the widened kernel's reach (R w − ½
  source pixels, about R output pixels, R the filter's radius and w the
  width), meets the source, and the others are black,
  which the widened kernel would give them: the whole fade is rendered, Lanczos
  rings included (`ofxsFilterEdgeCovers`, `ofxsFilterEdgeReach`). The RoD grows
  by that reach where the image is scaled down. Where it is not scaled down,
  the pixels outside the image keep the plain filter, so the kernel filters give
  the same output as before; Box, whose supersampling integrates the pixel's
  footprint at every scale, is antialiased there too (it integrates the
  bounding box of the footprint in the source, which the box grows by). With
  Box, the box grows by Box's footprint for the widths bounded with Exact's cap
  of 64, under Supersampling, Exact, Feline and Rows. On a constant
  1920 × 1080 image rotated by 0.5 radian and by 45°, scaled by 1/32, 1/40,
  1/64 and 1/128, the render of the RoD with Box sums to the image's area
  within 0.01 %. An image
  smaller than an output pixel or two does not sum to its area: Box
  integrates the bounding box of the footprint, which the rotated output grid
  does not tile, so the image counts once for each output pixel whose box
  holds it, over the box's area (rotated by 0.5 radian, 1.84 output pixels; a
  40 × 30 image scaled down to 1/64, inside the boxes of two output pixels,
  sums to 2 / 1.84 of its area). Without a
  box (a corner of the source behind the camera),
  the pixels outside the source keep the plain filter.

  The edge decides which output pixels outside the source get the filter, and
  with which derivatives; Clamp and Deringing then apply to them as to any
  other pixel. Deringing clamps each pass of the widened kernel to the values
  it read, the black taps beyond the source counting as 0, so it trims the
  rings of the fade outside the source as it does inside. Clamp (new versions)
  sets the output to 0 where it is negative, the fade included, after the
  render; the released Clamp clamps an edge pixel as any other (above), a
  black pixel counting as 0. The pixels beyond the edge are black either way.
  With motion blur, each sample's transform has its own edge.

  "Scaled down" is measured in pixels, above 1 by more than 1e-9
  (`ofxsFilterWidthScalesDown`, as for the prefilters of Exact and Feline), so
  that a rotation at scale 1 is not scaled down whatever its rounding. On
  non-square pixels, a rotation at scale 1 in canonical coordinates scales one
  axis down (by up to the square of the pixel aspect ratio), so its edge grows. A fielded
  render decides on the frame's transform, as the RoD does: in field lines, a
  rotation at scale 1 scales an axis down by up to 2, and its edge would
  otherwise reach beyond the RoD. The RoD grows by the larger reach of the two fields, in
  canonical units: a field line is two canonical rows, so it grows twice as
  much in y (Cubic at 1/2: 1 pixel in x, 2 in y).
- **Rows**: follows the design of the reference host's Transform filter,
  along the rows of the output and across them ("Rows" below); Rows
  (compat) adds the reference's defects back. Apart from None with Box, Rows
  and Rows (compat) are the only options that change the image where it is
  not scaled down: a rotated image comes out a little softer than with
  Exact. Where a rotation, or a skew that tilts the rows, scales the image
  down, it aliases more than Exact. With Black Outside, its edges are
  antialiased as Exact's, up to the reach of its widened filters. It is not a
  default of any plug-in.
- **Rows (compat)**: Rows with the reference host's defects, to render as it
  does, within about 1e-6 where its rules are known ("Rows (compat)" below).
  It is not a default of any plug-in.
- **Feline**: the elliptical Gaussian (EWA, Heckbert 1989) of each output
  pixel's footprint, approximated by Feline (McCormack, Perry, Farkas and
  Jouppi, SIGGRAPH 1999; WRL research report 99/1): isotropic Gaussian probes
  along the ellipse's major axis. The chosen filter interpolates the source
  filtered by those Gaussians, which add to its own reconstruction only the
  prefilter of the downscale. Where the image is not scaled down, the output is
  the chosen filter. It is closer to EWA than Exact where the footprint is not
  aligned with the source axes, and further where it is (see the measurements).
  With Black Outside, its edges are antialiased as Exact's, up to its own
  reach (`ofxsFilterPrefilterFelineReach`) plus one source pixel.
- **Supersampling**: each output pixel averages a regular grid of samples
  over its footprint in the source, 1 to 81 per axis depending on the scale
  ("Supersampling" below). This is the filtering of the versions before this
  parameter, and the default that released plug-in versions pass. With Black
  Outside, its edges are antialiased as Exact's (above), up to the reach of its
  samples: the footprint, plus half a pixel for the bilinear samples, or the
  chosen filter's support for the centre one. Impulse, the filter of draft
  renders, reads one pixel at every scale: it has no such edge. Outside the
  source, a pixel is supersampled when its samples read the image: the
  bounding box of its footprint, grown by half a pixel, meets the source. This
  holds for every caller of `ofxsFilterInterpolate2DSuper`, also the plug-ins
  that call it with their own derivatives (GodRays, the Distortion plug-ins).
- **None**: one sample per output pixel with the chosen filter, whatever the
  scale ("None" below). It aliases where the image is scaled down, and its
  edges with Black Outside are the chosen filter's, at every scale. It is not
  a default of any plug-in.

The options are listed in the order of their indices, which projects store.
A plug-in whose transform is only a scale, a translation, flips and a quarter
turn (Reformat), where Exact is exact, offers Exact and Supersampling only
(`eFilterDownscaleSetExactSupersampling`), at the indices 0 and 1;
`Transform3x3Plugin` tells the two choices apart by their number of options
(`ofxsFilterDownscaleNOptions`), then maps the index to the option
(`ofxsFilterDownscaleFromIndex`). A plug-in that offers None offers all the
options.

**Draft renders** use Supersampling with the Impulse filter, whatever the
Filter and Downscale Filtering values. Transform3x3 never supersamples
Impulse, so a draft render takes the nearest source pixel at the centre of
each output pixel: the same image as None with Impulse. With Impulse, on the
Mac, Exact, Feline and Supersampling take 0.95 to 1.1 times None's time on the
transforms of "Choosing an option" (Feline 1.6 times on the smaller rotated
window), and Rows 1.6 to 3.5 times (the Impulse table that
`filtering_table.sh` prints), so the choice of Supersampling for drafts
changes neither their image nor their speed.

**In a plug-in.** Describe the choice with
`ofxsFilterDescribeParamDownscale(desc, page, default, set)`, or through
`Transform3x3DescribeInContextEnd(…, eTransform3x3FilteringSincPrefilter, default)`:
the default is Exact, and Supersampling for the versions released before the
parameter. A plug-in that renders by
itself calls `ofxsFilterInterpolate2DPrefilter` (Exact),
`ofxsFilterInterpolate2DFeline` (Feline, with one `OfxsFilterFelineGaussCache`
per thread) with the derivatives J at each pixel, or
`ofxsFilterInterpolate2DSuper` (Supersampling) or `ofxsFilterInterpolate2D`
(None), renders Supersampling in
draft renders, and widens its source RoI as in "The RoI rules" below. Rows is only
supported through `Transform3x3Plugin`: besides `ofxsFilterInterpolate2DRows`,
its render keeps the derivatives outside the source, and its RoI follows its
own rules. The antialiased edge of Supersampling, Exact, Feline and Rows is
also the render's (`transform3x3InterpolateRow`,
`OfxsFilterPrefilterSeparable` and `OfxsFilterFelineLazy`): a plug-in that calls
`ofxsFilterInterpolate2DPrefilter` or `ofxsFilterInterpolate2DFeline` with the
derivatives of `ofxsFilterTransformPixel` and Black Outside gets the plain
filter outside the source.

### Choosing an option: speed and correctness

This section compares the five options on one footing: how fast each renders,
how much detail it keeps, and how much aliasing it lets through, and explains
the order of the options and the default. Rows (compat) is not among them: it
is Rows with the reference host's defects, for renders that must match it, and
its cost against Rows is in "Rows (compat)" below. The
correctness numbers come from an analytic resolution chart, so that none of
the options serves as the reference.

**In short.** Exact is the default, and the first option: it is the only one
that removes the moiré on every transform measured, at every downscale. With
Cubic, on the Mac, it is also faster than Supersampling wherever Supersampling
filters (from a downscale of 1/√3 on; above it, on affine transforms without
motion blur, Supersampling renders as None, and as fast), and the fastest option
that filters up to a downscale of 16 but for Rows on the axis-aligned scales
(beyond, Feline is faster than Exact, as it stops widening its filter). The other options follow by decreasing correctness, and
None, the fastest, comes last:

1. **Rows** equals Exact with Cubic on the axis-aligned scales by powers of
   2, comes within a few thousandths of it on the other axis-aligned scales
   and on the perspective, but aliases on rotations scaled down (four times
   Exact's far aliasing with Cubic), and with Cubic costs more on rotations
   and perspective; it follows the design of the reference host's Transform
   filter. Rows (compat)
   comes right after it: the same filter with the reference host's defects.
2. **Feline** is about as correct as Exact on scales and rotations up to a
   downscale of 16 and aliases beyond; on the perspective it lets through
   half the far aliasing of Supersampling (three times Exact's with Cubic,
   twenty times with Lanczos4). It costs more than Exact, most on rotations
   and perspective.
3. **Supersampling** is, with Cubic, the sharpest filtering option on most
   transforms, but it leaves a faint moiré and is the slowest option at heavy
   downscales; at 1/1.5 it renders as None does, and as fast on affine
   transforms without motion blur. It renders as the plug-in versions before
   the parameter, which keep it as their default.
4. **None** is the fastest and the sharpest, and aliases fully; it stays the
   last option.

The rest of this section defines the measures, then gives the tables and
figures behind this order.

**The chart.** The source is a sector star: the sinusoidal star of
[ISO 12233:2014](https://www.iso.org/standard/59419.html), also known as a Siemens star, which the standard's s-SFR
method uses for the sharpness of cameras. About the centre
of the source, in polar coordinates $(r, \theta)$,

```math
I(r, \theta) = \tfrac{1}{2} + \tfrac{1}{2} \cos(n \theta),
```

with $n$ cycles around the circle. Along the ring of radius $r$ the star has
a single frequency, $f(r) = n / (2 \pi r)$ cycles per source pixel, so one
chart holds every orientation and every frequency, and it is as fair to
rotations and perspective as to scales. Each source pixel is the exact mean of $I$
over its square (`ofxsSectorStar.h`), and the disc
$`r \lt r_0 = n / (2 \pi \cdot 0.45)`$, where the star
would pass 0.45 cycles per source pixel, is set to its mean $\tfrac12$: the
source itself does not alias. The source is 2048² float RGBA, and $n$ is
chosen for each transform so that the output's Nyquist frequency falls on the
ring of radius 200 source pixels along the most scaled-down direction, well
inside the chart (radius 1000).

**Where each output pixel lands.** The centre $q$ of an output pixel maps to
$p = H(q)$ in the source through the inverse transform $H$, and $J$ is the
derivative of $H$ there. The star's phase $n\theta$ then varies, across the
output, with the local frequency

```math
\mathbf{g}(q) = \frac{1}{2\pi} J^\top \nabla_p (n \theta)
             = \frac{n}{2 \pi r} J^\top \begin{pmatrix} -\sin\theta \\ \cos\theta \end{pmatrix}
```

in cycles per output pixel. The output grid can represent the frequencies
with $`\|\mathbf{g}\|_\infty \lt \tfrac12`$. The ideal output, the star
band-limited to what the output grid can hold, is
$\tfrac12 + \tfrac12 \beta \cos(n\theta)$ where
$`\|\mathbf{g}\|_\infty \lt \tfrac12`$, and $\tfrac12$ elsewhere; here
$\beta = \mathrm{sinc}(f_x) \mathrm{sinc}(f_y)$ is the small loss
that the source pixels' own box mean causes at the local source frequency
$(f_x, f_y)$, close to 1 except near the output's Nyquist frequency at the
smallest downscales and in the upscale.

**The measures.** Each is taken over the output pixels whose source point lies
between $r_0$ (plus a small margin) and the chart's radius.

**Sharpness (MTF).** The pixels are grouped in cells by $`\|\mathbf{g}\|`$
(bins 5 % wide) and by angle (sectors of at least 8 cycles). In each cell, a
least-squares fit gives $o \approx c_0 + a \cos(n\theta) + b \sin(n\theta)$,
and the modulation is
$M = \sqrt{a^2 + b^2} / (\tfrac12 \bar\beta)$, where $\bar\beta$ is the
cell's mean $\beta$. The MTF at a frequency is the median of $M$ over the
sectors. An ideal filter has $M = 1$ up to the Nyquist frequency. The table
gives the MTF at half the output's Nyquist frequency, $g = 0.25$, and at
$g = 0.4$.

**Aliasing.** Where $`\|\mathbf{g}\|_\infty \ge 0.55`$, the ideal output is
flat, and whatever remains of the star is aliasing:

```math
A = \frac{\mathrm{RMS}(o - \tfrac12)}{\tfrac12}.
```

Near the Nyquist frequency every practical filter leaks, so the table also
gives the **far aliasing**, the same RMS over
$`\|\mathbf{g}\|_\infty \ge 1`$ only, at least twice the Nyquist frequency:
that is the moiré that a correct prefilter must remove (at 1/2, the source
has no such frequencies).

**SNR.** A summary of both, against the ideal output, over the pixels with
$`\|\mathbf{g}\|_\infty \le 0.25`$ or $`\|\mathbf{g}\|_\infty \ge 0.55`$ (the
transition band between them is left out, since every filter trades it
differently):

```math
\mathrm{SNR} = 10 \log_{10} \frac{\sum (o_\text{ideal} - \tfrac12)^2}{\sum (o - o_\text{ideal})^2} \ \mathrm{dB}.
```

It weighs the frequencies by the area of the chart that holds them, so
low frequencies count more than high ones: read it with the two measures
above, not instead of them.

**Why it is fair.** The reference is analytic, not one of the options, and
the chart is the same for every option and every transform; it covers every
orientation, so a rotation or a perspective is measured as a scale is. Each
option is rendered by the real `Transform3x3Plugin::render`, on the render path
that it takes in a plug-in. The reference is the band-limited star, not the
mean of the star over each output pixel's footprint: that box mean is what
Supersampling approximates, and it aliases itself (the box's transfer function
has side lobes beyond the Nyquist frequency), so it would score
Supersampling's moiré as correct and an option that removes it as wrong.

**Speed.** One thread, float RGBA, on an Apple M5 Pro (Apple clang, -O3), the
median of 15 rounds in which the options alternate, on a shared machine (a
load of about 15): the absolute times vary from run to run, but the ratios
between options hold, since each round runs all of them. The timed source is
not the star but a sum of four sinusoids across the band, at the same size. The window is 512 × 512
about the centre of the source; where that window leaves the source (1/8 and
beyond), the times are those of the largest centred window inside it, so
that the pixels outside the source, which every option renders quickly, do
not dilute them. The times are in ns per output pixel, and relative to None,
which takes one sample per pixel. The ratios between options depend on the
machine. On an x86-64 server built for x86-64-v2 (GCC 13, -O3, an AMD EPYC
7R32), where GCC computes the four channels of a pixel one by one rather than
as one vector of four doubles (`OfxsFilterD4`, which needs AVX), one run of
the same program (15 rounds, a load of 6 to 13 on 8 cores) measured Exact 1.6
to 20 times faster than Supersampling with Cubic from 1/2 on; Rows took 0.75
to 1.6 times Exact's time with Cubic, and about half of it with Lanczos4 on
the rotations and the perspective.

**Results with Cubic.**

| Transform | Option | ns per pixel | × None | MTF(0.25) | MTF(0.4) | Aliasing | Far aliasing | SNR (dB) |
|---|---|---|---|---|---|---|---|---|
| scale 1/2 | Exact | 15 | 2.0 | 0.84 | 0.64 | 0.16 | — | 22.1 |
| | Rows | 13 | 1.8 | 0.84 | 0.64 | 0.16 | — | 22.1 |
| | Feline | 23 | 3.1 | 0.80 | 0.57 | 0.12 | — | 20.6 |
| | Supersampling | 60 | 8.1 | 0.86 | 0.69 | 0.20 | — | 23.1 |
| | None | 7 | 1.0 | 0.92 | 0.81 | 0.29 | — | 24.4 |
| scale 1/8 | Exact | 78 | 9.2 | 0.85 | 0.65 | 0.13 | 0.006 | 22.1 |
| | Rows | 63 | 7.5 | 0.85 | 0.65 | 0.13 | 0.006 | 22.1 |
| | Feline | 126 | 15.0 | 0.83 | 0.61 | 0.13 | 0.009 | 21.2 |
| | Supersampling | 348 | 41.4 | 0.90 | 0.75 | 0.20 | 0.067 | 23.2 |
| | None | 8 | 1.0 | 1.00 | 0.99 | 0.63 | 0.537 | 16.1 |
| scale 1/32 | Exact | 1049 | 33.0 | 0.85 | — | 0.12 | 0.011 | 20.9 |
| | Rows | 750 | 23.6 | 0.85 | — | 0.12 | 0.011 | 20.9 |
| | Feline | 892 | 28.1 | 0.95 | — | 0.39 | 0.146 | 18.3 |
| | Supersampling | 2980 | 93.7 | 0.90 | — | 0.20 | 0.058 | 21.9 |
| | None | 32 | 1.0 | 1.00 | — | 0.76 | 0.869 | 12.8 |
| rotated 30°, 1/8 | Exact | 154 | 5.1 | 0.85 | 0.65 | 0.13 | 0.007 | 20.1 |
| | Rows | 175 | 5.8 | 0.85 | 0.66 | 0.18 | 0.027 | 19.6 |
| | Feline | 450 | 14.8 | 0.83 | 0.62 | 0.13 | 0.010 | 19.3 |
| | Supersampling | 375 | 12.4 | 0.90 | 0.76 | 0.21 | 0.060 | 21.1 |
| | None | 30 | 1.0 | 1.00 | 0.99 | 0.66 | 0.600 | 13.4 |
| perspective, about 1/3 | Exact | 55 | 3.2 | 0.85 | 0.64 | 0.14 | 0.007 | 21.4 |
| | Rows | 68 | 4.0 | 0.85 | 0.65 | 0.14 | 0.007 | 21.4 |
| | Feline | 299 | 17.7 | 0.83 | 0.62 | 0.14 | 0.019 | 20.3 |
| | Supersampling | 69 | 4.1 | 0.89 | 0.74 | 0.20 | 0.042 | 22.6 |
| | None | 17 | 1.0 | 0.98 | 0.95 | 0.54 | 0.447 | 17.4 |
| upscale ×2 | Exact | 3 | 1.0 | — | — | — | — | 13.6 |
| | Rows | 5 | 1.5 | — | — | — | — | 13.6 |
| | Feline | 3 | 1.0 | — | — | — | — | 13.6 |
| | Supersampling | 3 | 0.9 | — | — | — | — | 13.6 |
| | None | 3 | 1.0 | — | — | — | — | 13.6 |

The MTF at 0.4 is missing at 1/32, where the 64-pixel output holds too few
pixels near that frequency; the upscale has no frequency above the output's
Nyquist frequency, and its sharpness is that of the filter alone: its MTF at
$g = 0.125$ (half the source's Nyquist frequency) is 0.84 with every option
(0.96 with Lanczos4).
The perspective scales by 1/2.3 to 1/4.2 across the 512-pixel window.

What the table shows:

- **Exact** removes the moiré: its far aliasing is 0.006 to 0.011, a fifth to a
  tenth of Supersampling's, at every scale and on the rotation and the
  perspective. It is also the fastest option that filters but for Rows on the
  axis-aligned scales (2 to 9 times None up to 1/8), and 1.25 to 10 times
  faster than Supersampling with Cubic, on every
  transform that Supersampling filters (from 1/√3 on).
  The price is a little sharpness with Cubic: 0.85 at half the Nyquist
  frequency against Supersampling's 0.90.
- **Rows** equals Exact with Cubic on the axis-aligned scales by powers of 2
  (1/2 to 1/32: every measure is the same), and comes within a few
  thousandths of it on the other axis-aligned scales, where its table rounds
  the width to 64 / E (at 1/2.5, MTF 0.851 against 0.847 and aliasing 0.149
  against 0.143), with Lanczos4 (far aliasing 0.003 against 0.001 at 1/4 and
  1/8), and on the perspective. On the rotation it aliases: it lets
  four times Exact's far aliasing through with Cubic (0.027 against 0.007)
  and nine times with Lanczos4 (0.014 against 0.002), as its width across a
  row is |Jyy|, the reference's, smaller than the rotated row's footprint
  ("The rules" under "Rows"): choose Exact there. It is faster than
  Exact on the axis-aligned scales (0.6 to 0.95 times its time with Cubic,
  the less the larger the downscale),
  1.15 to 1.3 times slower on the rotation and the perspective with Cubic
  (with Lanczos4 it is faster than Exact there: 11 against 17 ms on the
  rotation, 23 against 37 ms on the perspective), and its
  upscale is about 1.5 times slower than the other options'. On a rotation by
  30° at scale 1, which the tables leave out, Rows is a little softer than
  Exact's plain filter (0.83 at half the Nyquist frequency against 0.85, 0.62
  against 0.65 at 0.4; with Lanczos4, 0.94 against 0.96 and 0.72 against
  0.79), and takes 2.4 times Exact's time with Cubic.
- **Feline** comes close to Exact's correctness on the scales and the
  rotation up to 1/16, but costs more, especially on rotations (2.5 to 2.9
  times Exact) and in perspective (5.5 times). Beyond 1/16, its Gaussians stop
  growing (`kOfxsFilterFelineMaxWidth`) and it aliases: at 1/32 its far aliasing
  is 0.15. On the perspective, its far aliasing (0.019 with Cubic, 0.020 with
  Lanczos4) is half Supersampling's (0.042 and 0.040), three times Exact's
  with Cubic and twenty times with Lanczos4. With Cubic, its fits leave a
  residual of 0.017 on the perspective and 0.030 on the rotation by 30° at
  1/2, where the other filtering options leave 0.007 or less: its Gaussian is
  discrete, and passes copies of the source's spectrum that the output's grid
  folds onto other frequencies wherever the sample positions fall at varying
  sub-pixel phases of the source's grid: a scale that is not a whole number,
  or a rotation ("Feline as implemented").
  Its strength is the strongly anisotropic footprints (skews, rotated
  non-uniform scales), which "Feline as implemented" measures.
- **Supersampling** is, with Cubic, the sharpest of the filtering options on
  most transforms, but it leaves
  about 0.06 of far aliasing (visible as faint moiré at the star's centre),
  and it is the slowest at heavy downscales (40 times None at 1/8, 90 at
  1/32). At 1/1.5, it renders exactly as None does (every measure is the
  same), and on affine transforms without motion blur it takes None's
  render (0.95 to 1.05 times None's time, at 1/1.5, on the rotation at scale 1
  and on the upscale).
- **None** is the fastest and the sharpest, and it aliases fully beyond the
  Nyquist frequency: use it only where the source has no fine detail.

**Results with Lanczos4.**

| Transform | Option | ns per pixel | × None | MTF(0.25) | MTF(0.4) | Aliasing | Far aliasing | SNR (dB) |
|---|---|---|---|---|---|---|---|---|
| scale 1/2 | Exact | 20 | 2.2 | 0.96 | 0.79 | 0.13 | — | 31.4 |
| | Rows | 17 | 1.9 | 0.96 | 0.79 | 0.13 | — | 31.5 |
| | Feline | 26 | 2.9 | 0.86 | 0.67 | 0.16 | — | 23.4 |
| | Supersampling | 72 | 7.9 | 0.87 | 0.70 | 0.21 | — | 23.3 |
| | None | 9 | 1.0 | 0.99 | 0.97 | 0.42 | — | 23.1 |
| scale 1/8 | Exact | 141 | 8.2 | 0.95 | 0.76 | 0.10 | 0.001 | 30.3 |
| | Rows | 105 | 6.1 | 0.95 | 0.76 | 0.10 | 0.003 | 30.4 |
| | Feline | 137 | 7.9 | 0.83 | 0.62 | 0.13 | 0.010 | 21.3 |
| | Supersampling | 353 | 20.4 | 0.90 | 0.75 | 0.20 | 0.066 | 23.2 |
| | None | 17 | 1.0 | 1.00 | 1.00 | 0.68 | 0.624 | 15.5 |
| scale 1/32 | Exact | 2210 | 34.7 | 0.95 | — | 0.09 | 0.002 | 29.5 |
| | Rows | 1500 | 23.5 | 0.95 | — | 0.09 | 0.003 | 29.6 |
| | Feline | 957 | 15.0 | 0.95 | — | 0.39 | 0.147 | 18.3 |
| | Supersampling | 2979 | 46.8 | 0.90 | — | 0.20 | 0.058 | 21.9 |
| | None | 64 | 1.0 | 1.00 | — | 0.77 | 0.894 | 12.7 |
| rotated 30°, 1/8 | Exact | 547 | 6.5 | 0.95 | 0.77 | 0.13 | 0.002 | 26.3 |
| | Rows | 363 | 4.3 | 0.96 | 0.79 | 0.19 | 0.014 | 23.7 |
| | Feline | 557 | 6.6 | 0.83 | 0.62 | 0.13 | 0.010 | 19.4 |
| | Supersampling | 394 | 4.7 | 0.90 | 0.76 | 0.21 | 0.060 | 21.1 |
| | None | 84 | 1.0 | 1.00 | 1.00 | 0.68 | 0.644 | 13.1 |
| perspective, about 1/3 | Exact | 141 | 3.7 | 0.95 | 0.77 | 0.11 | 0.001 | 29.9 |
| | Rows | 88 | 2.3 | 0.95 | 0.76 | 0.11 | 0.004 | 29.8 |
| | Feline | 448 | 11.6 | 0.85 | 0.65 | 0.15 | 0.020 | 21.1 |
| | Supersampling | 85 | 2.2 | 0.89 | 0.74 | 0.21 | 0.040 | 22.6 |
| | None | 38 | 1.0 | 1.00 | 1.00 | 0.59 | 0.482 | 16.8 |
| upscale ×2 | Exact | 4 | 1.0 | — | — | — | — | 22.1 |
| | Rows | 6 | 1.4 | — | — | — | — | 22.1 |
| | Feline | 4 | 1.0 | — | — | — | — | 22.1 |
| | Supersampling | 4 | 1.0 | — | — | — | — | 22.1 |
| | None | 4 | 1.0 | — | — | — | — | 22.1 |

**With Lanczos4,** Exact and Rows gain the most: their MTF at half the
Nyquist frequency rises to 0.95 and Exact's far aliasing falls to 0.001 to
0.002 (SNR 26 to 31 dB, against 21 to 23 for Supersampling, whose sharpness
and aliasing barely change with the filter at these scales, since it averages
samples over the footprint). Exact costs more with Lanczos4's wider kernel: it
stays faster than Supersampling on the axis-aligned scales (0.2 to 0.75 times
its time), but becomes slower on the rotation (1.2 to 1.4 times) and in
perspective (1.7 times); there Rows is the fastest filtering option on the
rotations, and Rows and Supersampling are about as fast on the perspective
(23 and 22 ms).

**The star through each option.** The two figures show the centre of the
star with Cubic (the central 96 × 96 output pixels, enlarged twice), through
Exact, Rows, Feline, Supersampling and None, from left to right, with white
gaps between the panels. The first is scaled by 1/8. The flat grey region
in the middle, four lobes that touch at the centre, is where the star is
beyond the output's Nyquist frequency along an output axis; Exact, Rows and
Feline leave it flat, Supersampling leaves faint moiré in it, and None strong
moiré.

![The centre of the sector star scaled by 1/8, with Cubic, through Exact, Rows, Feline, Supersampling and None, from left to right](filtering/star-scale-1-8.png)

The second is the same star rotated by 30° and scaled by 1/8. The lobes
follow the output's axes, not the star's; Rows, which filters along the
output's rows and filters across them by |Jyy|, less than the rows'
footprint, leaves moiré in them (its far aliasing is 0.027, against Exact's
0.007).

![The centre of the sector star rotated by 30° and scaled by 1/8, with Cubic, through Exact, Rows, Feline, Supersampling and None, from left to right](filtering/star-rotated-30-1-8.png)

The numbers and the figures come from
`tests/cmake/tools/filtering_table/filtering_table.sh`, which builds a program
against this tree that renders the star through `Transform3x3Plugin` on the
test host of `tests/cmake/common` and prints the measures and the timings as
CSV, then turns them into these tables and the figures of `doc/filtering/`
(`filtering_table.py`):

```sh
tests/cmake/tools/filtering_table/filtering_table.sh <openfx checkout> <output directory>
```

### Supersampling

**What it does.** Each output pixel is the mean of a regular grid of samples,
without jitter (renders are repeatable), spread over its footprint in the
source: the parallelogram that the output pixel maps to, spanned by the two
columns of J, Jx = (∂fx/∂x, ∂fy/∂x) and Jy = (∂fx/∂y, ∂fy/∂y)
(`ofxsFilterInterpolate2DSuper`, `ofxsFilterInterpolate2DSuperInternal`).
In effect, a box filter over the footprint, each of its samples
reconstructed with the bilinear filter.

**The grid.** Along each output axis, d = ‖Jx‖ (or ‖Jy‖) is the distance in
source pixels between two neighbouring output pixels. Where d ≤ 1 on both
axes, nothing is scaled down, and the pixel is the chosen filter's
interpolation at its centre, as with None. Otherwise each axis gets n = 3ᵏ
samples, with s = min(log₃ d, 4) (s = 0 where d ≤ 1) and k = ⌈s − ½⌉ (s
rounded to the nearest integer, halves down):

| d, source pixels per output pixel | scale 1/d | samples on the axis |
|---|---|---|
| up to √3 ≈ 1.73 | 0.577 or more | 1 |
| up to 3^1.5 ≈ 5.20 | 0.192 or more | 3 |
| up to 3^2.5 ≈ 15.6 | 0.0642 or more | 9 |
| up to 3^3.5 ≈ 46.8 | 0.0214 or more | 27 |
| beyond | less | 81, the cap (k ≤ 4) |

With p the source position of the output pixel's centre, the samples are at
p + (i / nx) Jx + (j / ny) Jy, for i = −(nx − 1)/2 … (nx − 1)/2 and j =
−(ny − 1)/2 … (ny − 1)/2: the centres of an nx × ny grid of equal cells
over the footprint, about one per source pixel (their spacing d / n is
between 1/√3 and √3 source pixels, and grows beyond the cap). Every sample has the same weight,
1 / (nx ny). The centre sample (i = j = 0) is the chosen filter's
interpolation, clamped with Clamp; the others are bilinear, without Clamp.
With one sample per axis (no axis scaled below 1/√3), the pixel is that
centre sample alone, None's render: for an affine transform without motion
blur, where that holds at every pixel, Transform3x3 then renders None, in two
passes where the transform is axis-aligned or swaps the axes, with the same
output (except with Box, below). Exact and Feline render None too where they
scale nothing down, so that a rotation at scale 1 takes None's time.

Two filters are not sampled on that grid:
- **Box** integrates the source over the axis-aligned bounding box of the
  footprint, divided by its area (`ofxsFilterIntegrate2d`,
  `ofxsFilterIntegrateBox`), wherever J is not 0: at every scale, not only
  where the image is scaled down.

  Under a perspective (where the inverse transform of the render, with the
  one that the host attached to the source image, is not affine),
  Transform3x3 integrates instead the bounding box of the output pixel's four
  corners projected into the source, in every mode but None
  (`ofxsFilterInterpolate2DBoxCorners`, with `ofxsFilterPixelCornersBox`). It
  holds the image of the pixel, and stays within the source that a host
  fetches for a tile. The parallelogram linearized at the pixel's centre
  reaches beyond both where the perspective compresses the source.

  An affine transform keeps the parallelogram, which is then the image of the
  pixel. So does a pixel with a corner behind the camera; its RoI is then
  unbounded.

  With Black Outside, the edge (below) still decides from the linearized
  footprint which pixels outside the source get Box: a pixel whose corner
  box meets the source, but whose linearized footprint grown by the edge's
  reach does not, is black or the plain filter.

  The plug-ins that call `ofxsFilterInterpolate2DSuper` with their own
  derivatives (GodRays, the Distortion plug-ins) integrate the
  parallelogram's bounding box. Under a perspective that the host
  concatenates upstream of GodRays, a tile of its Box render may read beyond
  the source fetched for it, so it may differ from the whole render.

- **Impulse** is never supersampled by Transform3x3: it takes the nearest
  source pixel at every scale, as with None.

Outside the source, it depends on Black Outside:
- **With Black Outside**, Transform3x3 keeps the derivatives outside the
  source, and antialiases the image's edges (Exact in the list above): an
  output pixel whose footprint, grown by the reach of its samples (half a
  pixel, or the chosen filter's support for the centre sample), meets the
  source is supersampled; beyond, it is black where the image is scaled down,
  else the plain filter. Without that edge (a corner of the source behind the
  camera), and for a plug-in that calls `ofxsFilterTransformPixel` itself, a
  pixel whose centre maps more than half a source pixel outside the source has
  no derivatives (J = 0), and gets the plain filter. In
  `ofxsFilterInterpolate2DSuper`, a pixel whose centre falls outside the source
  is the centre's value, with no other sample, where the bounding box of its
  footprint, grown by half a pixel (the reach of a bilinear sample), misses the
  source's bounds: every sample would read black there. Otherwise it is
  supersampled.
- **Without Black Outside**, the source's edge pixels repeat outside it. A
  pixel whose centre maps more than half a source pixel beyond the left or
  right edge has no derivatives of the source x (beyond the bottom or top
  edge, of the source y): its footprint is flattened onto the edge, and its
  samples spread only along the edge, over the repeated edge pixels. Box's
  bounding box then has no area, and Box takes the nearest pixel. Beyond a
  corner, both are 0, and the pixel gets the plain filter.

**Cost.** nx × ny interpolations per output pixel: about d² for a uniform
scale by 1/d (between d²/3 and 3d²), up to 81 × 81 = 6561 below a scale of
about 1/47. It grows with the downscale, as Exact's does, and much faster
than None's, which stays at one.

**What to expect.** The box over the footprint removes most of the aliasing
of a downscale, without ringing (the bilinear samples have no negative
weights). Its limits:
- an axis scaled by 0.577 or more has one sample: it is not filtered, and
  aliases as with None (a uniform downscale to 0.6 is None's render, except
  with Box);
- each step of the table changes the number of samples at once, so an
  animated scale that crosses a threshold (0.577, 0.192, …) shows a step in
  sharpness;
- fine regular patterns keep a faint moiré, since a box over the footprint
  passes some of the frequencies above the output's Nyquist frequency, and
  the samples can be up to √3 source pixels apart (more beyond the cap);
- the chosen filter weighs only the centre sample, 1 / (nx ny) of the result:
  scaled down, the image looks the same whatever the Filter, and softer than
  Exact or Feline with a sharp filter such as Lanczos.

**Compared with the other options.** It is None where no axis is scaled
below 0.577, except with Box. Exact and Feline widen the chosen filter by the scale instead:
the filter's character is kept at every scale, the result changes gradually
with the scale, and Feline also follows the footprint of rotations, skews and
perspectives. Use Supersampling to render the projects made before this
parameter as they were (the released plug-in versions default to it), or for
a moderate downscale where its box is enough.

### None

**What it does.** Each output pixel is the chosen filter's interpolation at
the source position of its centre (`ofxsFilterInterpolate2D`), whatever J:
the filter's kernel keeps its own radius, in source pixels, at every scale,
and nothing widens it or averages several samples. Where nothing is scaled
down, this is what Supersampling, Exact and Feline render too. With Box, one
sample has no area: Box is then the nearest source pixel, as Impulse, at
every scale, where the other options integrate it over the footprint.

**Cost.** One interpolation per output pixel at every scale, the fastest
option. Scales and flips are rendered in two passes at every scale (path 2
above), and quarter turns while the output rows are scaled by 1/T or more (T
the filter's taps per axis), the same output within a few units in the last
place; the other transforms, and Box and Impulse (which have no two-pass
steps), are rendered per pixel, or copied where path 1 applies. The source
RoI is not widened: it is Supersampling's.

**What to expect.** Scaled down by 1/d, neighbouring samples are d source
pixels apart, and the details smaller than an output pixel are skipped
rather than averaged: they alias. Thin lines and sharp edges come out jagged
or broken, fine regular patterns (checkers, fabrics, grids, text) show
moiré, and in an animation the skipped details flicker and crawl as the
samples move across them. The smoothing filters (Mitchell, Parzen, Notch)
reduce it a little; nothing removes it.

**When to use it.** For speed, where aliasing doesn't matter (previews,
rough work); where the source has no detail finer than the output pixels
(it is soft or already blurred, or scaled down by little); or where each
output pixel must be the filter's value at one point of the source rather
than an average over an area (data such as motion vectors or depth, where an
average can make values that are not in the source). Supersampling is None
where no axis is scaled below 0.577, except with Box, and a draft render is
None with Impulse.

### Rows

**Why it exists.** Rows follows the design of the reference host's Transform
filter, without its defects ("What still differs" below). The reference host
is the compositing application that the compatibility tests of openfx-misc
compare its plug-ins with; this document does not name it. To match renders
made there pixel by pixel, or to keep the exact look of a project made there,
choose Rows (compat), which adds the reference's defects back. Otherwise
prefer Exact or Feline, or Rows for its look: where nothing is scaled down,
Rows spreads a pixel only along the output rows, not across them. Unlike
Exact and Feline, Rows changes the image even there (a rotated picture comes
out a little softer than with Exact). What it does not do well: where a
rotation, or a skew that tilts the rows, scales the image down, it aliases
more than Exact, as the reference does (its width across a row, in "The rules"
below).

**The idea.** The output is rendered row by row. One output row, mapped back
to the source, is a straight line across the source image. Rows filters along
that line first, then across it:

1. Along the line, the filter is centred on the sample. It is widened to the
   step between the samples of two neighbouring output pixels: a row scaled
   down by 3 averages about 3 source pixels per output pixel.
2. Across the line, in each source column that the first filter takes in, a
   second filter is centred on the line itself, not on the sample. It is
   widened to the step between two output rows.

The second filter follows the line. So a rotated picture is not softened
across its rows, as it is when both filters are centred on the sample.

**The symbols.** The output pixel (x, y) samples the source at (fx, fy), in
source pixels (pixel centres are at integer + 0.5). J is the derivative of that
position: Jxx = ∂fx/∂x, Jxy = ∂fx/∂y, Jyx = ∂fy/∂x and Jyy = ∂fy/∂y. One step
along an output row moves the sample by (Jxx, Jyx) source pixels, and one step
to the next row by (Jxy, Jyy). A filter "widened by w" is its kernel stretched
w times: its weight at a distance d is the kernel's at d / w. Widths below 1
are 1 (the filter is never narrowed). From 64 / 1.5 the table below reads one
entry per pixel, so wider filters are the same (Rows clamps the widths to 64,
as Exact does; Feline's stop at 16).

**The table.** The reference does not evaluate its kernels at the exact
distance of each tap. It reads them from a table of 64 entries per source
pixel, and a filter widened by w steps through it by round(64 / w) entries per
pixel. A tap exactly between two entries (a tie) reads the lower (more
negative) one. These roundings move each tap's position in the kernel by up to
half an entry: 1/128 pixel at the width 1, w/128 for a filter widened by w.
That is visible: up to 0.016 on a hard-edged checker moved by a fraction of a
pixel, and the tie alone changes whole columns where a scale puts the samples
between two entries. So Rows reads the same table, the same way.

**An example.** One white pixel on black, turned by 30° about its centre with
Cubic, gives 0.054 to its two neighbours in its row and nothing to the pixels
above and below it (measured on the reference host: 0.05376). With the other
options, all eight neighbours get a part.

**The rules** (`ofxsFilterInterpolate2DRows`):

- The line follows the source axis it is closest to. If |Jxx| ≥ |Jyx|, it
  follows the rows of the source:
  - along x, the filter is centred on fx and widened by |Jxx|;
  - in each source column i that it takes in, along y, the filter is centred
    on the line, at fy + (Jyx / Jxx) (i + 0.5 − fx), and widened by |Jyy|.
- Otherwise the same with x and y exchanged: along y, centred on fy and widened
  by |Jyx|; in each source row, along x, centred on the line and widened by
  |Jxy|.
- The width across a row is the reference's: |Jyy| (or |Jxy|), the height of
  one step to the next output row, not the height of the row's own image in
  the source column, |det J / Jxx| (or |det J / Jyx|). The two are the same
  where the row is level in the source (scales, translations, flips, skews
  along the rows, keystones of vertical lines). Where it slopes (a rotation,
  a skew across the rows, most perspectives), |Jyy| is the smaller: cos² θ of
  the footprint on a rotation by θ (0.75 at 30°), and 0.2 % to 3.6 % below it
  on the perspective rows measured. So Rows renders rotations as the
  reference does, and where a rotation, or a skew that tilts the rows,
  scales the image down, Rows is a little sharper than Exact but **filters
  too little across the rows, and aliases**: rotated by 30° and scaled by 1/8, its far aliasing is
  0.027 with Cubic against Exact's 0.007, and 0.014 with Lanczos4 against
  0.002 ("Choosing an option"). Choose Exact for those transforms. Widening
  the filter by the footprint would remove most of that aliasing (0.009 with
  Cubic, measured), but it softens every rotated picture, also where nothing
  is scaled down, and departs from the reference's look, which is what Rows
  is for: Rows keeps |Jyy|.
- The weights of each axis are divided by their sum.
- The table (`ofxsFilterRowsTable`): a filter widened by w reads
  E = round(64 / w) entries per pixel (`ofxsFilterRowsEntries`), at least 1:
  the reference keeps widening its filters until E is 1 (from w = 64 / 1.5),
  and so does Rows (its widths are clamped to 64, `kOfxsFilterRowsMaxWidth`,
  which renders as any clamp from 64 / 1.5): one kernel widened by w, not a
  pyramid of downscaled images. Measured with line and point impulses for
  every filter at downscales of 8 to 48, sweeps of the shift and the scale,
  and Card3D's Lens-In (downscales of 4 to 48), Rows gives the reference's
  values to about 2e-6 (2e-7 on Card3D), but Mitchell (below). For example,
  the two centre pixels of a 32 × 32 opaque card scaled down by 20 are 0.5906
  and 0.5714.
  The remaining differences come from the way the reference reads the
  table, which Rows (compat) reproduces where its rule is known (see "Rows
  (compat)" below): beyond a downscale of 48 the reference reads, for every
  tap, the entry after its distance, where Rows reads the nearest one; taps
  within single precision of a tie but off it in exact arithmetic (as with
  rotations by 45° scaled down) read their nearest entry in Rows, where the
  reference rounds them onto the tie; and a few taps near a tie read the
  other entry in the reference for a reason not found, in both modes (up to
  2.2e-2 on a checker, "What remains" below). The tap of
  the pixel i, at the signed distance d = i + 0.5 − c from
  its filter's centre c, reads the entry ⌈d E − ½⌉: the nearest entry, and at
  a tie the lower one, toward −∞ (−23 for −22.5, 22 for 22.5). Rows computes
  it as i E + ⌈E / 2 − ½ − c E⌉, computed once for all the taps, so
  that taps on a tie in exact arithmetic (as with scales by 0.7), a few ulps
  off it in double, read the entry of the tie, as the reference does. Where
  c itself carries a rounding error (a perspective, or coefficients of the
  transform that are not exact in binary), a tap within that error of a tie
  can read either entry, depending on how the compiler rounds c E (whether it
  fuses the multiply-add): measured, up to 2.5e-3 on 8 pixels of a keystone
  with Lanczos4 between GCC 13 builds with fused multiply-adds
  (-march=x86-64-v3) and without. No rounding rule removes this: any rule has
  a boundary, and some samples land on it within their rounding.
- The table of Mitchell is the Mitchell–Netravali cubic of B = C = ⅓, as in
  the other options (8/9 at 0, 1/18 at one pixel).
- The truncated kernels of Lanczos4, Lanczos6 and Sinc4 do not sum to 1 over
  taps one pixel apart. Their tables are corrected: the entry within half a
  pixel of the sample (−32 < entry ≤ 32) is 1 minus the other entries one
  pixel apart.
- With Black Outside, the edge is antialiased as with Exact (above): where
  the image is scaled down, the output pixels outside the source get the
  widened filters as far as they reach the source, reach(wx) + reach(wy) − ½
  source pixels beyond the footprint (`ofxsFilterEdgeReach`, with reach as
  in "The RoI rules"), and the others are black; the RoD grows by that reach.
  Where it is not scaled down, every output pixel keeps Rows' own filter,
  along the rotated row (unlike Exact, which keeps the plain filter beyond
  the pixels that the image covers), and the RoD grows by its reach at the
  width 1, 2 R + 1/64 − ½ source pixels. Either way the render is that of the
  source padded with black. The reference cuts its edge instead, which Rows
  does not reproduce (Rows (compat) does).
- Impulse is the nearest pixel along the row, then, in its column, the
  nearest pixel on the line. Box is supersampled where the image is scaled
  down, as with Supersampling, Exact and Feline (the reference has no Box).

**What was measured.** Every rule comes from the reference host's renders,
sampled at pixel centres to 5 to 7 digits: one white pixel through 70 affine
transforms (translations, scales, rotations, skews and their products); every
filter on a translated checker; Mitchell's kernel from translations by k / 64
pixel; ties from openfx-misc's scale by 0.4 of a checker, about pixel x = 16
(exact ties, 6.5 and 19.5 entries away: half up instead of half down changes
that render by 1.3e-2); the reference's cut of the edge with Black Outside
from scales by 0.3, 0.5 and 0.8, with the edge moved by 1/20 pixel; and its
cut near the corners from an opaque card rotated by 15°, 30° and 45° and
scaled by 0.5, 0.25 and 0.1 (every output pixel). The test
`functional_rows_reference` compares Rows with 30 of these renders (ramps and
a white pixel, every filter, the edges and corners, and the pixel aspect ratio
16/15), within 1e-5, the column of its scales by 0.7 and 0.55 whose taps are
on ties in exact arithmetic included, but within 1.4e-3 with Mitchell
(below): each such scene has its own bound, just
above its measured difference, and is also an expected failure at 1e-5; its
edge scenes differ where the reference cuts the edge (below), and
are compared with a count of pixels allowed past those tolerances.

**What each rule explains.** Each rule is needed to match the reference host
on the compatibility cases of openfx-misc. The table gives the largest
difference with the reference over each case's compared pixels, with Rows and
with Rows less one rule:

| Case | Rows | the second filter on the sample | no 1/64 table | sinc tables not corrected |
|---|---|---|---|---|
| rotate 30, ramp | 2e-7 | 1.1e-2 | 1.3e-3 | — |
| translate, scale, skew, rotate, ramp | 2e-7 | 0.44 | 1.9e-2 | — |
| Mitchell, translate 0.3, 0.6 | 1.3e-3 | — | 1.3e-2 | — |
| Lanczos4, translate 0.3, 0.6 | 1e-7 | — | 1.5e-2 | 1.4e-2 |
| Lanczos6, translate 0.3, 0.6 | 2e-7 | — | 1.6e-2 | 4.2e-3 |
| Sinc4, translate 0.3, 0.6 | 3e-7 | — | 1.7e-2 | 0.16 |
| Lanczos4, scale 0.5, checker | 2e-7 | — | — | 2.0e-3 |

(—: no difference.) The translations by 0.3125, 0.59375 are on the 1/64 grid:
they differ in the last column only, by about the same amounts. Mitchell
differs because of its B and C (below).

**What still differs.** Rows differs from the reference where the reference
has defects: roundings and rules that its users don't choose and that no other
option has. Rows (compat) reproduces them, and its section below lists each
one with its size and when it applies. In short, on the reference's renders:
Mitchell's table (up to 1.3e-3 on a white pixel rotated by 30°, 2.1e-2 on a
ramp scaled by 0.7 and 0.55); taps near a tie in single precision (up to 0.16
with Sinc4 scaled by 0.4); the entries beyond a downscale of 48 (up to 4.2e-4
on a line, 0.11 on a point scaled differently along x and y); the cut of the
edge with Black Outside (up to 4.8e-2 at the edge of a picture scaled by
0.45); the width across a row in perspective (up to 5.4e-2 on a checker in a
wide corner pin); and the edge repeated along the rows with Black Outside
where a step along the row is one source pixel, as in a translation or a skew
(up to 1.2 on the column beside an opaque card with Lanczos4). A few pixels
near ties of the table differ from the reference in both modes ("What
remains", in "Rows (compat)"). Supersampling, Exact and Feline differ from the
reference on those translations too: like Rows, they filter the edge with
black.

**The cost.** Rows reads (2 reach(wa) + 1) × (2 reach(wc) + 1) taps per
output pixel (reach below), up to 129 × 129 with Cubic and 385 × 385 with
Lanczos6, as Exact at its cap of 64 (Feline stops at 16): the cost grows with
the square of the widths, up to a downscale of about 43 (64 / 1.5, one table
entry per pixel), and stays there beyond, where Exact's goes on growing up to
64. It matters where many output pixels are scaled down that much: the band
near the horizon of a perspective transform (CornerPin, Card3D), where every
pixel is at the largest reach (at a downscale of 64, 16 times the taps
per pixel at 16, and about 25 times the time with Lanczos6 in a
single-threaded benchmark of Exact), and where the source RoI grows from 93 to 382 source pixels
on each side with Lanczos6 (the host clips it to the source's RoD). The tap arrays, on the stack, are sized
per filter (`ofxsFilterRowsMaxTaps`, 387 for Lanczos6), and the taps are
bounded by their size. That is the cost per pixel. The row buffer, which
renders Rows outside motion blur, filters each source column (or row) that a
row reads across the row once per output row, (2 reach(wc) + 1) taps, and
each pixel then reads (2 reach(wa) + 1) of those results. The weights of the
taps across the row depend only on the entries per pixel and the phase of
the first tap's entry, so they are tabulated once per render thread. Where
the row has no slope (an axis-aligned scale), the columns share their taps,
and are computed together, a few ahead of the pixel, in blocks of a few
columns whose sums (and with Clamp, their ranges) stay in registers over a
group of eight taps, rather than going through memory at every tap. Where
the row has a slope, each column finds the phase of its first tap from the
reciprocal of the entries per pixel, not by an integer division. On one
thread, from a 1024 × 1024 float RGBA source, the row buffer renders
Lanczos4 in 8.9 ms where the per-pixel render takes 39 ms (a downscale by 3
with a mild perspective, on a 340 × 340 window), 3.8 against 22 ms (a
downscale by 3, 340 × 340), 11 against 47 ms (a rotation by 20 degrees with
a downscale by 2, 512 × 512) and 3.5 against 12 ms (an upscale by 2,
512 × 512), with Apple clang on arm64.
Where the transform is also axis-aligned and affine (a scale, a translation,
a flip), without motion blur, the source position along a row depends on x
only: each output column's taps along the row are computed once per render
window, not at each pixel, and each row's columns once per run of 256 pixels
(`transform3x3RenderRowsAligned`). The sums are the same, in the same order,
so the output is that of the row buffer, but for the compiler's fusing of
multiply-adds. Each row also finds which of its pixels the edge's fade
blackens with Black Outside, and skips their columns, and a row whose pixels
are all black is skipped, so a window that is mostly outside the scaled-down
source costs little. On the sector star with Cubic ("Choosing an option"),
an upscale by 2 takes 1.5 times None's time (1.4 with Lanczos4), and the
axis-aligned downscales 0.6 to 0.95 times Exact's (13 ns per pixel at 1/2,
63 at 1/8, 750 at 1/32, on windows inside the image), also on 512-pixel
windows that cross the image's edge (4.6 ms at 1/8 and 3.5 ms at 1/32,
against Exact's 6.0 and 5.7 ms). Rows (compat) renders these transforms
through the same path. The rest of the gap on an upscale is the
table: Rows reads its kernels from the table of 64 entries per pixel even at
the width 1, where the other options evaluate the plain filter, so it can't
take their render without changing its output.

The tests `functional_prefilter_rows` (the table, the ties, the definition,
the reach, the edge's reach and the cap), `functional_rows_reference` (the
renders of the reference host), `functional_rows_buffer` (the row buffer
against the per-pixel render, in every mode, in tiles and with threads) and
`functional_transform3x3_paths` (Rows' render paths,
its RoD, its whole fade with Black Outside, and tiles rendered from their RoI)
check Rows.

### Rows (compat)

**Why it exists.** Rows follows the reference host's design: the filter
along the output rows, then across them, read from the same table. It leaves
out what in the reference is a defect rather than a design: a constant
rounded to two digits, distances rounded to single precision, an edge cut
where the filter still reaches the source, entries read half an entry late
beyond a downscale of 48. Rows (compat) adds these defects back, so that it
renders as the reference does, within about 1e-6 wherever their rules are
known. Choose it to compare renders with the reference pixel by pixel, or to
keep the exact look of a project made there. Rows stays as it is: its output
does not change.

**What it shares with Rows.** Everything that is not listed below: the
table, the rules, the reach, the RoI (larger in perspective, see the width
across a row below), the row buffer and its fast paths (the phase tables,
the columns computed together where the row has no slope, the per-pixel
fallback). It is the same code: the kernels and the row buffer take a traits
type (`OfxsFilterRowsTraits` for Rows, `OfxsFilterRowsCompatTraits` for Rows
(compat)) whose flags turn each difference on at compile time
(`if constexpr`), and `transform3x3InterpolateRow` picks one of the two for
each row. Rows' renders do not change, bit for bit (on Apple clang and GCC),
and neither does its speed (see the cost, below).

**Infinite samples.** Rows (compat) keeps its plain sums, as the reference
does: where infinities of both signs meet in a sum, it gives NaN, as plain
float arithmetic does, and a negative lobe turns an infinite sample into the
infinity of the other sign. Rows takes their limit instead (see Clamp,
above): where the two signs meet, it gives the infinity of the larger weight.
Measured on black-box renders of a source whose red channel holds +inf, −inf
or NaN at one pixel, or two infinities side by side, of the same sign or of
opposite signs, on backgrounds of 0, 0.25 and a ramp, scaled down by 2, 3
and 8, and rotated by 30° and scaled down by 3, with Impulse, Bilinear,
Cubic, Mitchell and Lanczos4, and with Clamp (126 scenes, 8 × 8 output pixels
each around the samples, 1238 of them not finite in the reference), Rows
(compat) gives the reference's value at every pixel: the same NaN or
infinity, the finite values within 4.2e-7, the samples that the reference
reads at a weight of 0 included (see "Samples of weight 0", below). Rows
differs at 593 of those pixels: where infinities of both signs meet, and
where the reference reads an infinity or a NaN at a weight of 0.

**The differences from Rows.** Each one is the reference's, measured on its
renders (black-box renders of 32-bit float pictures, sampled at pixel
centres); the sizes are the largest differences of Rows from those renders,
and of Rows (compat) from them, over the compared pixels.

| Difference | What Rows (compat) does | When it applies | Rows | Rows (compat) |
|---|---|---|---|---|
| Mitchell's table | B = C = 0.33 instead of ⅓ (0.89 at 0, 0.055 at one pixel) | Mitchell | 2.1e-2 | 2.4e-7 |
| Taps near a tie | each tap's distance in entries rounded to single precision first, so a tap within about 1e-7 (relative) of a tie is on it and reads the lower entry | taps near a tie, mostly scales and rotations by 45° scaled down | 0.16 | 3.6e-7 |
| Entries beyond a downscale of 48 | every tap reads the entry ⌊d⌋ + 1 of its distance d in entries, not the nearest one, where the filter is widened by more than 48, per axis | downscales beyond 48 along an axis | 0.11 | 1.1e-6 |
| The cut of the edge | with Black Outside, only the output pixels that overlap the image of the source's RoD grown by one source pixel on each side (by more than an edge) are rendered, the others are black | Black Outside, every filter but Box | 4.8e-2 | 3.6e-7 |
| The width across a row in perspective | in each source column, the width of a line between the widths at the row's two ends, as the reference sizes it | perspective, rows that follow the source rows | 5.4e-2 | 3.1e-2 (below) |
| Samples of weight 0 | the source pixels near the filter that the reference reads at a weight of 0 are read too, so that an infinity or a NaN there makes the pixel NaN (0 × inf); Mitchell's and Parzen's weights at −2 are −3 · 2⁻⁵² and 2⁻⁵², not 0 | a source with an infinity or a NaN, every kernel filter (the weights at −2 also on a source with a sample of 2²⁴ or more) | not NaN where the reference is | exact |
| Impulse | on a translation, a tie goes to the lower pixel; with Black Outside, where the edge repeats along the row, the edge pixel up to half a pixel beyond the source; without it, the row's line stops one pixel beyond the source | Impulse: translations by half pixels, skews | 1 pixel (0.031 on a ramp of 1/32 per pixel) | exact |
| The edge repeated along the row | with Black Outside, the taps along the row beyond the source read its edge column, and the line is crossed at that column; across the row, black | Black Outside, affine with one source pixel per step along the row (∂fx/∂x = 1, \|∂fy/∂x\| ≤ 1): translations and skews, not translations by whole pixels | 1.2 | 3.6e-7 |

- **Mitchell's table.** The reference's Mitchell–Netravali cubic has
  B = C = 0.33, a rounding of ⅓. Measured on translations by k / 64 pixel
  and on a white pixel rotated by 30°.
- **Taps near a tie.** The tap of the pixel i reads the entry
  ⌈(i + ½ − c) E − ½⌉ (the rules of Rows). The reference computes the
  distance (i + ½ − c) E in single precision, then rounds it. Rows (compat)
  does the same for the taps of a filter near a tie, those within the
  rounding of single precision (`ofxsFilterRowsNearTie`); the other taps read
  the entries that Rows computes once for all of them, which are the same.
- **Entries beyond a downscale of 48.** Where the filter is widened by at
  most 48, the reference reads the nearest entry to each tap's distance d (in
  entries), as Rows does. Where it is widened by more, it reads the entry
  ⌊d⌋ + 1 for every tap (`ofxsFilterRowsNextEntry`): the nearest entry to
  d + ½, half an entry later on average; at an integer d, the entry after it,
  and at a tie (d an integer plus ½), the entry after the lower one. Where the
  fraction of d is above ½, that is the nearest entry, so about half the taps
  read the entry after Rows'. The change is between 48 and 48.0001, along each
  axis on its own. Measured with line impulses at shrinks of 9 to 128, odd
  ones included, at every phase (integer distances, ties and the fractions
  between them), and with point impulses shrunk differently along x and y.
- **The cut of the edge.** With Black Outside, the reference renders an
  output pixel only if it overlaps the image of the source's RoD grown by one
  source pixel on each side: the image quadrilateral, not its bounding box,
  and a pixel that only touches it (a translation by whole pixels along an
  axis) is black. Where the image is scaled down, its filters still reach the
  source from beyond the cut, so the edge ends on a step. Measured on scales
  by 0.3 to 0.8, an opaque card rotated by 15°, 30° and 45° and scaled by
  0.5, 0.25 and 0.1, and sub-pixel translations of a card.
- **The width across a row in perspective.** The reference does not use
  |Jyy| at each pixel. The output row is the strip [y, y + 1]; its two ends
  are its pixels of lowest and highest x inside the image of the source's
  RoD grown by one pixel (kept inside the project's format when the output
  passes it), with the widths wL and wR at their centres. Each source column
  c gets wL + (wR − wL)(c − O) / (B − A), kept between wL and wR, where
  [A, B] are the source columns that the row reads, from the ends' positions
  and steps, and O the first of them that exists (`ofxsFilterRowsCrossOfRow`).
  This applies to the rows that follow the source rows in perspective; the
  others keep |Jyy|. It depends on the format
  (`Transform3x3ProcessorBase::setRowsFormat`, from the project's size and
  offset; without them, the output is taken to fit the format) and on the
  source's RoD. A tile's rows can reach beyond the tile, up to the row's ends,
  so the source RoI of Rows (compat) is sized from the widths of the whole
  rows (`ofxsFilterRowsWidthsRegion`), and is larger than Rows' on tiled
  renders; with an infinite or empty source RoD, it takes the widths of every
  column, up to the cap. This is a bound: on every tiled case tested (corner
  pins and keystones with Cubic, Lanczos4 and Lanczos6, tiles down to 5 × 3
  pixels, fields), Rows' own RoI already holds what the tiles read. The rule
  was measured by a contributor on about 200
  rows of 30 corner pins, one white source pixel at a time.
- **Samples of weight 0.** The reference reads source pixels that the
  filter gives a weight of 0: the taps beyond the end of its kernel, up to a
  distance of 2 in the filter's coordinates (3 for Lanczos6), and those on
  its zeros (Lanczos at the integers), where 0 times an infinity or a NaN is
  NaN. Let n be the number of entries per source pixel
  (`ofxsFilterRowsEntries`: 64 divided by the widening, at most 64) and
  RZ = 64 · max(R, 2) the reach in entries (128, or 192 for Lanczos6;
  `ofxsFilterRowsZeroReach`). Where the filter is widened (n < 64), the
  reference reads every tap whose distance d in entries is within
  |d| < RZ; where it is not (n = 64: upscales, rotations, translations), the
  taps whose rounded entry e is in (−RZ, RZ], one more on the positive side.
  Along the row, it reads them unless one step along the output row is
  exactly one source pixel forward along the axis that the row follows
  (∂fx/∂x = 1 where the row follows the source rows: translations and skews
  along x; a step of 1.001, or −1 for a flip, reads them). Where the row
  follows the source columns, as on a quarter turn, Rows (compat) applies
  the same rule to ∂fy/∂x, which was not measured on its own: an exact
  quarter turn whose step is −1 reads them, one whose step is +1 does not
  (the rotation by 90° that was measured carries the rounding of its
  cosine, and so a slope). Across the row, it reads
  them only where the row has a slope (∂fy/∂x ≠ 0, a rounding error
  included: rotations by 90° and 180° read them, a skew along x does not).
  The tables of Mitchell (B = C = 0.33) and Parzen are not exactly 0 at the
  entry −128: −3 · 2⁻⁵² and 2⁻⁵², which a sample of 1e30 makes visible
  (−1.30e14 and 3.40e13 at the pixel that reads it there); the other
  filters, and the entry +128, are exactly 0. Rows (compat) reads the same
  taps (`ofxsFilterRowsZeroTapsPixel`), after the filter, with the same
  weights. So it copies the pixels of a flip or a quarter turn
  (`renderPixelCopy`) only where it reads none of them: a step of +1 along
  the row, or a source that it finds tame (finite and under 2²⁴). Measured
  on black-box renders of one +inf, or of 1e30, on a background of 0 (about
  270 scenes): scales by ½ centred at 15.49 and 15.51 (taps at 127.68
  entries read, at 128 and 128.32 not read), upscales, sub-pixel
  translations, flips, skews along x and y, rotations by 30°, 90° and 180°,
  scales of 1.001 and of 1 along x with 2 along y, with every
  filter. This explains the pixels that the earlier measurement left
  unexplained: the pixels along the row on either side of an infinity
  scaled down with Bilinear and Cubic (kernels of radius 1 read up to 2),
  and the pixels across the row of the rotated scenes, among them the one
  pixel with Lanczos4 (a zero of the kernel). A finite sample read at a
  weight of 0 adds nothing, and one read at the weights at −2 adds at most
  3 · 2⁻⁵² of its value along the row and as much across it: below 2²⁴,
  less than 2⁻²⁵, half a float ulp of 1. So where the samples that a render
  may read are all finite and below 2²⁴ in magnitude, Rows (compat) leaves
  these taps out: each render call, and each thread of it, scans the source
  pixels that its output pixels may read (`transform3x3RowsFootprint`: the
  image of its window grown by the reach of these taps), and renders per
  pixel, with these taps and the weights at −2, when it finds an infinity,
  a NaN or a sample of 2²⁴ or more there (`transform3x3SourceTame`). A
  sample of 1e30 thus gives the reference's −1.30e14 or 3.40e13 at the pixel
  that reads it at −2, where its own weight is 0. Impulse and Box read none
  of these taps, and skip the scan. The source RoI that Rows (compat) asks
  for holds the same reach (`ofxsFilterRowsZeroReachPixels`), so that a
  tile reads the samples that the whole render reads.
- **Impulse.** Rows takes the nearest pixel along the row, then the
  nearest one on the row's line, and at a tie (a position on a pixel edge)
  the upper one. The reference does the same, but for three cases
  (`ofxsFilterRowsImpulseCompat`). On a translation (the derivatives those
  of the identity), a tie goes to the lower pixel, on both axes; scales by 2
  and ½, skews, flips, a rotation by 180° and a scale by 1.001 keep the upper
  one. With Black Outside, where the taps along the row repeat the edge (see
  below), the edge pixel is read up to half a pixel beyond the source along
  the row (at 32.25 and −0.25, not at 32.75 and −0.75), black further out.
  Without Black Outside, where the row has a slope, the row's line stops
  where it leaves the source grown by one pixel across the row: the pixels
  beyond read the last column (or row) inside it, not the edge pixel of
  their own column; that column may be any distance along the row from
  the pixel's position, so a tile whose source RoI reaches more than one
  source pixel beyond the source asks for the whole source too. Measured
  on a source whose pixels hold their index
  x + 32 y, with and without Black Outside: translations by ±0.5, 1.5 and
  2.5 pixels along x and y, and by 0.4999, 0.5001 and 0.25, a downscale and
  an upscale by 2 on ties, skews along x and y by 0.5, flips, rotations by
  90° and 180°, scales by 1.001.
- **The edge repeated along the row.** With Black Outside, where one step
  along the output row is one source pixel along x and the row follows the
  source rows (a sub-pixel translation along either axis, or a skew), the
  reference repeats the source's edge column into the taps along the row
  beyond it, and filters across the row where the row's line crosses that
  column; across the row, the taps beyond the source are black. Combined with
  the cut, the column beside each side of a card comes out opaque. A
  translation by whole pixels along both axes is a copy, black beyond the
  source. Measured on translations of an opaque card along x, y and both,
  with Cubic, Bilinear and Lanczos4, on skews, and on openfx-misc's Card3D
  translated with Rifman; scales by 0.9 and 1.2 and a rotation by 5° don't
  repeat the edge. The transform (`ofxsFilterRowsRepeatsEdge`) is taken up to
  its homogeneous scale, and compared with that rule within 1e-9, as it is
  computed (from four corner pins, or through the pixel aspect ratio).

**What remains.** The reference renders a few pixels in a way that no rule
found explains. Rows (compat) differs from it there, as Rows does:

- **Near a tie.** A tap within about 0.005 to 0.015 entry of a tie, but not
  on it, can read the other entry. At a shrink of 47.99, one compared pixel
  of a line differs in each of the 16 phases measured, by up to 3.4e-4 (the
  test compares one phase). An opaque card rotated by 15° and scaled by 0.5
  differs at 20 pixels (1.05e-2), scaled by 0.25 at 10 pixels (4.0e-3), and
  scaled by 0.1 at 2 pixels (1.1e-3); at 30° and 0.5, at 14 pixels
  (4.6e-4). A ramp and a checker rotated by 75° with the pixel aspect ratio
  16/15 differ at 10 pixels each (7.0e-4 and 2.2e-2). Rows (compat) uses
  the rule of the taps near a tie, above. Accumulating the positions along
  the row in single precision does not explain these taps.
- **A card translated and rotated by 5°.** Two pixels near a corner differ,
  by up to 4.3e-4, in both modes, for a reason not found.
- **The cut, rotated by 30° and scaled by 0.1.** Two output pixels of a
  square card that overlap the card by 4 % of their area (2 % with the pixel
  aspect ratio 16/15) are left black by the reference, which renders the two
  pixels that a quarter turn of the card maps them to: no rule on the overlap
  separates them. Those 2 pixels differ, by up to 0.13 (0.11 with the pixel
  aspect ratio 16/15).
- **The width in perspective.** The rule gives the reference's entries in
  every column for about 60 % of the rows, and in all but one column for
  80 %. Elsewhere a column is one entry off (the rounding of A), and rows that
  enter the source through its bottom far to the right, or a source cropped
  on its left with an output past the format, are not fitted. On the 14
  perspective scenes measured (three corner pins with Cubic, Lanczos4 and
  Mitchell, two crops, openfx-misc's two CornerPin2D scenes, and Card3D turned
  about y), 1.5 to 11 % of the compared pixels differ from the reference by
  more than 1e-5, by up to 1.7e-2 on the checker of a corner pin (1.2e-2 on
  its ramps) and 3.1e-2 on openfx-misc's checker shrunk by about 3 (Rows: 5
  to 88 % of them, by up to 5.4e-2).
- **Perspective rows that follow the source columns.** Where a row in
  perspective follows the source columns (|Jxx| < |Jyx|, a picture turned by
  more than 45° in perspective), Rows (compat) keeps |Jxy| across the row, as
  Rows does: the reference's width there was not measured.
- **Card3D, skewed by 20° and rotated by 30°.** Eleven pixels near ties of
  the table differ by 1e-3 to 2.7e-3, and one pixel at the edge by 6.4e-2, in
  both modes, for a reason not found.
- **Impulse on a quarter turn.** A rotation by 90° with a translation by
  half a pixel puts every pixel on a tie across the row: the reference reads
  the lower pixel in regions that follow no rule found (836 compared values
  differ) (the rounding of its
  matrix, whose cosine is 6e-17, is a candidate that a render can't
  confirm); Rows (compat) reads the upper one, as on the other rotations.
- **The edge of a picture rotated or skewed and scaled down.** With Black
  Outside, a card rotated by 1° and scaled by ½ differs at 27 to 44 compared
  pixels along its edges, by up to 4.1e-3 (Bilinear, Cubic, Keys, Mitchell,
  Lanczos4), where the filters reach the source from beyond the cut; skewed
  by 0.3 along x or y and scaled by ½, at 6 corner pixels that the cut
  renders in one and leaves black in the other, by up to 0.042 (0.069 with
  Lanczos6, scaled by ½ along y only); on a source of larger values the same
  pixels differ more (up to 7.9 on the pixel index). Neither the overlap of
  the pixel's image with the source grown by one pixel nor that of its
  bounding box separates them. Without Black Outside, the same rotations
  differ beyond the source (24 to 234 values, up to 0.7 relative to the
  pixel index), where the reference extends the edge along the row's line, as
  its Impulse does (above), in a way not found for the kernel filters.
- **The edge repeated along the row, beyond those measured.** Only
  translations, skews, scales and a small rotation were measured. Other
  transforms with ∂fx/∂x = 1 (a flip of y, a skew with a perspective) follow
  the rule above without a measurement.

**The cost.** Rows (compat) keeps the fast paths of Rows, with four
exceptions. Before it renders, each render call (each thread, for its
rows) scans the source pixels that it may read for an infinity, a NaN or a
sample of 2²⁴ or more, and renders per pixel, with the samples of weight 0,
where it finds one (not with Impulse and Box).
The scan reads about 85 GB/s (0.2 ms for a whole 1024 × 1024 RGBA float
source, one thread, Apple clang, arm64; about 0.5 ms with GCC 13 on x86-64;
it tests the exponent bits, so that GCC vectorizes it): it costs that on the renders that
read the whole source (the downscales), half of it on an upscale by 2, and
on tiled renders only the tile's footprint (16 tiles of 256 × 256 pixels, a
render call each: 16 to 42 % faster than a scan of the whole source for
every tile). The taps of a filter near a tie are rounded one by one, without
the phase tables of the row buffer (only the columns whose position is within
single precision of a tie). In perspective, the width across the row changes
from one source column to the next, so the row buffer recomputes the taps of
a column where its width changes, and draws the line of widths once per
output row (`ofxsFilterRowsCrossOfRow`); the columns computed together for an
axis-aligned scale are not affected, as a scale has no perspective. With
Black Outside, the cut keeps the output pixels that meet the image of the
source, a quadrilateral computed once per row: each of its tests bounds x
along the row, so those pixels are one run, found from each end of the row
(`ofxsFilterRowsCompatRun`), with a test for each pixel outside it only. An
axis-aligned affine transform without motion blur takes Rows' aligned path
("The cost" in "Rows"), with the cut and the taps that repeat the edge.
With motion blur, the cut and
the widths are computed again for the transform of each sample. On tiled
renders in perspective, the source RoI of each tile covers the ends of its
rows, so it is larger than Rows'. Measured with `rows_bench`
(`tests/cmake/tools/rows_bench.cpp`: a 1024 × 1024 RGBA float picture, runs
of 3 rounds that alternate the modes, the smallest median of 7 runs, one
thread), Rows (compat) takes, against Rows, with Cubic and with Lanczos4:

| Scene | Apple clang, arm64 | GCC 13, x86-64 |
|---|---|---|
| downscale by 3 | +9.5 %, +9 % | +11 %, +5.5 % |
| downscale by 8 | +30.5 %, +14.5 % | +25 %, +10 % |
| perspective that shrinks the picture by about 3 | +20.5 %, +16.5 % | +41 %, +28.5 % |
| keystone with Black Outside | +34 %, +30.5 % | +43.5 %, +37 % |
| rotation by 20°, scaled by ½ | +19 %, +8 % | +13 %, +11.5 % |
| the same with motion blur | +13 %, +13.5 % | +5.5 %, +2 % |
| upscale by 2 | +1 %, +2 % | −15.5 %, −3 % |
| translation by a fraction of a pixel with Black Outside | −10.5 %, −3 % | −10 %, −4.5 % |
| rotation by 20°, in 16 tiles of 256 × 256 pixels | −10.5 %, −2 % | +3.5 %, +9 % |

Rows' renders are bit-identical to those of Rows built without Rows (compat),
with both compilers (`rows_bench hash`). The row buffer skips the taps of the
columns beyond the source, which are all zero samples: numbering them would
take three quarters of the render of a keystone with Black Outside (the table
above), whose taps across the row near the horizon are the widest. With
GCC, the speed of Rows changes by up to 30 % with the layout of unrelated code
in the same file, and by up to 12 % on the rotations and perspectives with
what GCC inlines into the row buffer: `ofxsFilterRowsColumn` stays out of
line, with its sums inlined, which both compilers render fast. Each change of
these headers is therefore measured again. The Apple clang column above has
a noise of a few percent (a shared machine). Both variants are instantiated for every depth, number of
components and filter, which makes the render's objects
(`ofxsTransform3x3Render1.cpp` to `ofxsTransform3x3Render4.cpp`, one per number
of components) and the plug-ins that link them larger: openfx-misc's `Misc.ofx` grows from 26.0 to 28.8 MB
(+11 %) with Apple clang on arm64, and from 40.3 to 44.7 MB (+11 %) with GCC
on x86-64.

**The tests.** `functional_rows_reference` renders its 30 scenes in both
modes: Rows (compat) is within 1e-5 of every one, the Mitchell scenes and the
edges included, which are expected failures of Rows. `functional_rows_compat`
compares Rows (compat), per pixel and through the row buffer, with 59 of the
reference's 32-bit float renders (each difference above, on ramps, cards,
checkers, and line and point impulses, and openfx-misc's CornerPin2D and
Card3D scenes), sampled every 4 pixels and at every pixel that differed when
they were written: 34 of them within 1e-5; the 25 others, those of "What
remains" and the perspective scenes, are strict expected failures at 1e-5,
each with a twin that allows its pixels past 1e-5 up to a bound, set just
above the deviation measured with Apple clang on arm64 and GCC on x86-64 (CI
prints the deviations of every platform). It also checks the rules on their
own: the entries at 48 and beyond, on ties and off them, the pixels that the
cut renders, and the transforms that repeat the edge. On the 126 scenes of
infinite and NaN samples, the 24 scenes that pin the reach of the samples
of weight 0, and 6 scenes of Impulse on the index of each pixel (its ties
and edges, one of them without Black Outside; `rows_compat_inf.inc`), it compares the red channel, which
holds them, per pixel and through the row buffer, at every pixel: the same
NaN or infinity, or within 1e-5 (relative beyond 1). `parity/rows_compat.py`
writes its tables (`rows_compat.inc`, and `rows_compat_inf.inc` from its
jobs `inf` and `reach`, which it refuses to write if any pixel differs) from
the reference's renders
and `tests/cmake/tools/rows_compat_measure.cpp`. `functional_rows_buffer` renders
Rows (compat) through the row buffer against its per-pixel render, in every
mode, in tiles and with threads, translations and skews included;
`functional_prefilter_rows` checks the widths in perspective against the
reference's entries on four rows of three corner pins, and their use by the
render; `functional_transform3x3_roi` checks that its renders read only their
RoI, and that tiles rendered in perspective from their RoI equal the whole
render. `functional_transform3x3_paths` renders Rows (compat) through the
plug-in on sources with an infinity and a NaN, or a sample of 1e30: the row
buffer, the aligned path, the pixel maps, motion blur, the whole window and
its tiles give the per-pixel render with the samples of weight 0; setting
every source pixel outside the footprint that a render scans to NaN changes
none of its pixels (affine, perspective and motion blur); and tiles rendered
from the source RoI equal the whole render, on a source with infinities.
`tests/cmake/tools/rows_bench.cpp` measures the speed of both modes,
and hashes Rows' renders to compare two versions.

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

with s the singular value of J, capped at 16 (Exact's widths go on to 64). Feline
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
  texels. Here it is the Gaussian sampled at the integer offsets |n| ≤ ⌈4√v⌉,
  normalised, its width chosen so that its variance over those taps is exactly
  v, the small ones included, where a Gaussian sampled at the width √v has
  almost none; it is the identity at v = 0. Its transfer function is the
  continuous Gaussian's, periodised, so that it removes the frequencies of a
  downscale as the continuous Gaussian does. Lindeberg's discrete Gaussian
  exp(−v) Iₙ(v) (Iₙ the modified Bessel function), also exact in variance, was
  rejected: its transfer function exp(−v (1 − cos 2πf)) is much weaker at
  those frequencies (0.16 against 0.07 at 1/3 cycle per pixel and a downscale
  of 1/3), and it lets through two to three times as much far aliasing (on
  the sector star with Cubic, 0.017 against 0.0085 at 1/4, and 0.056 against
  0.019 on the perspective).
- **Aligned footprints** (the rows of J orthogonal): the same probes, along the
  longer source axis. The Gaussian and the interpolation are separable, so the
  probes' taps are merged per axis, and the two-pass path renders them as the
  per-pixel evaluation (no difference measured; the tests allow 2 units in the
  last place). The aligned and unaligned computations agree
  where they meet (a rotation by 10⁻⁹ degrees, within 10⁻⁴).
- **Clamp** (`eFilterClampSourceRange`) and **Deringing**
  (`eFilterClampNegative`), which clamp Feline the same way (except that
  Deringing keeps a NaN probe NaN): the Gaussian and the line have nonnegative
  weights and don't clamp. The interpolation clamps as the chosen filter does:
  each row to its two nearest values, then the column to its two nearest rows,
  on the Gaussian-filtered values. A probe that clamps can't be merged, so
  with Clamp and a filter whose kernel has negative weights, aligned
  footprints are rendered per pixel.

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
| rotated 16:2 | 0.62–0.63 | 1.10–1.11 |
| perspective | 0.17–0.19 | 0.77–0.79 |
| aligned: scale 1/8, 1/2 | 7.1–15.0 | 18–113 |
| aligned: rotation, uniform 1/4 | 2.1–3.4 | 2.3–13.0 |

The test asserts at most 1.15 on the unaligned footprints; the worst measured
is 1.11. It checks only the unaligned rows; the aligned rows come from the
same renders, with the check left out. On aligned footprints Feline is
2 to 113 times further from EWA than Exact, which is exact for them: Feline's
Gaussian is discrete, on the source grid, before the interpolation, so the
copies of the image's spectrum at the multiples of the sampling frequency are
attenuated only by the interpolation kernel; Exact and EWA filter
continuously. The same copies raise Feline's fit residual on the sector star
("Choosing an option") wherever the output's grid is not a whole-number
subsampling of the source's, a scale that is not an integer or a rotation,
since the grid then folds them onto other frequencies than the star's. With
Cubic, it is 0.017 on the perspective and 0.030 on the rotation by 30° at 1/2
(rendered lazily), against 0.002 to 0.003 at the integer scales 1/2 to 1/16,
where the copies fold back onto the star's own frequency; the other filtering
options leave 0.007 or less on those transforms. An experimental build that
convolves the Gaussian with the interpolation in continuous coordinates, in the
per-pixel and two-pass renders only, brought the perspective's residual to
0.002; the lazy render could not share such a filter between the probes, and
the residual is kept. Without the probe line along the major axis (a separable
Gaussian of each axis's own width) the gap was 2 to 24 times, with a jump of
up to 0.07 where the footprint stops being aligned; the probe line everywhere
keeps Feline continuous. For aligned transforms, Exact is the better choice.

This table and the sector star of "Choosing an option" seem to disagree on
perspectives: here Feline is closer to EWA than Exact, there it lets through
three times Exact's far aliasing. They measure different things on different
perspectives. The perspective here is strongly anisotropic (its singular
values reach 16), where the long axis of the footprint is what matters, and
the measure is the distance from EWA, Feline's own target: an elliptical
Gaussian, which Exact's two widened kernels approximate poorly on a rotated
ellipse. The star's perspective is nearly isotropic, a scale by 1/2.3 to
1/4.2, and the star measures the distance from the band-limited ideal, which
Exact's widened kernels, with their sharper cut, approach more closely than a
Gaussian does. The
star's perspective adds nothing of its own to Feline's numbers there: a
uniform scale by 1/2.5, in the middle of its range, gives Feline as much far
aliasing and as large a fit residual (0.030 and 0.026 with Cubic, against
0.019 and 0.017 on the perspective), where the scale by 1/4 gives 0.009 and
0.002. A scale by 1/2.5 is affine and aligned, so Feline renders it in two
passes, while it renders the perspective per pixel, with the derivatives of
each pixel and without the lazy render, which is for affine transforms only:
neither the derivatives nor the lazy render explain the difference. What
does is where the samples fall: at 1/2.5 the output pixels sample the source
at sub-pixel phases that vary from pixel to pixel, so the discrete Gaussian's
copies of the spectrum, above, do not cancel, and the Gaussian's softer cut
than a widened kernel's lets more of the far band through (with Lanczos4,
Feline's far aliasing is 0.033 at 1/2.5, Exact's 0.002). A rotation varies
the phases too, whatever the scale: rotated by 30 degrees at 1/2, Feline's
fit residual is 0.030 with Cubic, Exact's 0.007. At 1/4 the phases repeat
every four source pixels, and Feline comes close to Exact. The far aliasing
at 1/2.5 is measured on 32 pixels of the star, the only ones in its far band
at that scale (against 860 at 1/4), so it is a coarse figure.

**Speed** (64 × 64 windows about the centre of a 4096² source, Apple clang
-O3): the Feline render the processor takes with Cubic (two passes, lazy or per
pixel, by the cost rule), the per-pixel and the lazy renders forced, and Exact
per pixel with three filters. The program that measured it is not in the
repository. A perspective, where Feline computes its Gaussian at every pixel
(an affine transform computes it once), is not in this table: its speed is in
"Choosing an option", which `filtering_table` measures.

| Footprint | Feline (path) | Feline per pixel | Feline lazy | Exact Cubic | Exact Keys | Exact Lanczos6 |
|---|---|---|---|---|---|---|
| skew 1 at 1/4 | 258 (lazy) | 300 | 259 | 72 | 182 | 421 |
| rotated 45°, 4:1 | 99 (lazy) | 203 | 96 | 46 | 105 | 207 |
| rotated 45°, 8:1 | 173 (lazy) | 347 | 173 | 97 | 251 | 548 |
| rotated 45°, 16:1 | 369 (lazy) | 745 | 385 | 232 | 852 | 1994 |
| rotated 30°, 8:2 | 287 (lazy) | 381 | 270 | 86 | 244 | 568 |
| rotated 30°, 16:4 | 915 (lazy) | 1131 | 922 | 216 | 884 | 2369 |
| scale 1/8, 1/2 | 53 (two passes) | 274 | — | 56 | 149 | 326 |
| rotated 30°, uniform 1/2 | 65 (lazy) | 108 | 66 | 29 | 65 | 131 |
| rotated 30°, uniform 1/4 | 185 (per pixel) | 184 | 206 | 60 | 145 | 309 |
| rotated 30°, uniform 1/8 | 392 (per pixel) | 392 | 808 | 136 | 445 | 1052 |
| rotated 30°, uniform 1/16 | 1339 (per pixel) | 1266 | 3431 | 427 | 2227 | 5084 |
| rotated 30°, uniform 1/32 | 2256 (per pixel) | 2290 | — | 2766 | 9278 | 21609 |

The cost rule takes the faster path in every case. Feline costs 1.6 to 4.2
times Exact with Cubic (about as much in two passes, and less at 1/32, where
Exact's widths go past Feline's cap), at most 1.4 times Exact with Keys, and
less than Exact with Lanczos6 in every case.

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

**The caps.** σ_F and Feline's RoI reach stop at a downscale of 16
(`kOfxsFilterFelineMaxWidth`, which sizes its Gaussians); Exact's widths and
RoI reach at 64 (`kOfxsFilterPrefilterMaxWidth`), as Rows' do (see "Rows").
Beyond its cap, a footprint aliases.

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

`Transform3x3Plugin::getRegionsOfInterest` expands the source RoI by the
filter's own support R (`ofxsFilterExpandRoI`), in source pixels, and in y in
field lines (2 canonical rows), since the RoI action doesn't know the field.
`Transform3x3Plugin::getPrefilterRoIExpansion` widens it beyond that, in
canonical coordinates, by the larger of the unfielded and the fielded render's
margin:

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
- **Rows**: reach(wx) + reach(wy) − R, with the widths of Exact's bound but
  clamped to 64, where
  reach(w) = (64 R + ½) / round(64 / w) is how far the taps of a filter
  widened by w reach in its table (`ofxsFilterRowsReach`, which the taps use
  too), at most 64 R + ½. The table rounds the width up by as much as 50 %
  (one entry per pixel from w = 64 / 1.5). On each axis, the
  filter along the row reaches reach(w) of its width, and the filter across
  it reaches that of its own width, plus the shift of the line, at most the
  reach along the row (the line's slope is at most 1). With Impulse, half a
  source pixel: it reads the nearest pixel on the line, which is at most half
  a source pixel from the sample's.
- **canTransform**: a host that concatenates the transform with upstream ones
  (Natron) renders a footprint up to half a source pixel larger than this
  effect's, so half a pixel is added on each side.
- **Box**, in every mode but None: the RoI is that of the output pixels
  that cover the output region (in y, of field lines). Under a perspective,
  Box integrates the bounding box of each pixel's projected corners (see
  Supersampling above). The bounding box of the covering pixels' image in the
  source, which is the RoI, holds every such box. So does the box that a host
  builds by mapping the RoI's corners to an upstream source and rounding
  outward (Natron), under a perspective that it concatenates from upstream
  and that the RoI action can't see.

With Black Outside off, a source RoI whose near end is before an edge of the
source RoD plus the edge strip gets that strip added
(`ofxsTransformRoIToNearestEdge`): 2 pixels in x, a field line (2 rows) in y.
The taps beyond the edge are clamped to it. A larger RoI starts no later, so
it gets the strip too: it never gives fewer pixels once clipped to the RoD.

Extend Edges (an opt-in checkbox, with Black Outside off) only widens the
RoD, to the bounding box of the transformed source RoD and the source RoD.
Every output pixel renders as with Black Outside off, in every motion blur
sample: outside the source, the filters clamp their taps to the source's
edge. That holds exactly where nothing is scaled down; where the transform
scales down, a pixel outside the source drops the downscale widening across
the edge. Beyond each edge its edge pixels repeat in streaks, and beyond
each corner a wedge takes the corner pixel's colour. Pixels whose source
point is behind the camera or at infinity stay transparent, as with Black
Outside off. The RoI needs nothing more than the edge strip above, which is
added before an infinite RoI (an output region across the horizon of a
perspective) falls back to the project; where the host clamps the RoI
itself, the fallback keeps the source RoD instead of losing it.

The tests `functional_prefilter_roi` (the width bound, Feline's reach),
`functional_prefilter_rows` (Rows' reach) and
`functional_transform3x3_roi` (the RoI action's conversion to canonical
coordinates) check these rules.
