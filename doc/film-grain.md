# Film grain: its statistics, its models, and fitting a generator to a sample

**TL;DR.** Film grain is measured by its standard deviation per brightness level (the RMS granularity) and by its
power spectrum (the Wiener spectrum). Grain generators built on lattice noise, such as SeGrain and GrainOFX, are a
noise field per channel scaled by an affine function of the level. That makes their statistics a closed-form function
of their parameters, and `ofxsGrainFit.h` inverts that function to fit a generator to a grain sample with 1-D
lookups, plus a grid over a Gaussian blur of the grain. On samples of the generator itself, it recovers the sizes
within about 2 % on 512 × 512 pixels per level, and blurs of 0.5 to 2 pixels within 0.07 pixel for grain of 0.5 to 3
pixels on 128 × 128 pixels or more (0.3 pixel for grain of 8 pixels). Measuring such a sample takes about 0.3 s, the
generator's noise statistics 0.2 s per channel, and the fit a few milliseconds.

## Summary

Photographic science measures grain as the fluctuation of optical density seen through a small aperture: the RMS
granularity. Selwyn's law makes it nearly independent of the aperture, and the Wiener spectrum describes its spatial
structure. The granularity depends on the mean density. Because density is a logarithm of the transmittance, grain
that is Gaussian in density becomes multiplicative and log-normal, so positively skewed, in linear light.

Two families of models synthesise grain. Physical models, such as the Boolean model of Newson, Delon and Galerne,
place random grains and filter them, and so produce all these statistics at once. Statistical models, those of the
video codecs, shape Gaussian noise. AV1 uses an auto-regressive filter and a piecewise-linear scaling function of the
intensity. The film grain message of H.264 and H.265 (HEVC), which ITU-T H.274 carries for H.266 (VVC), uses
band-limited noise per intensity interval. The
codecs' encoders estimate these parameters from the video. [Zhang, Wang, Tian and Pappas 2023](#ref-zhang2023) derive
the Boolean model's statistics analytically, render from them in real time, and estimate the model's parameters from
scanned grain: the closest published work to fitting a grain generator.

The generators of the OpenFX plug-ins belong to a third family. They sample a 3-D lattice noise on a plane, one plane
per channel, scale it by an affine function of the level, and optionally mix the channels towards the luminance.
Their noise's variance and autocorrelation, in noise units, depend only on the noise and on the plane, never on the
size, the intensity or the mix. So the covariance of the grain at any pixel lag is a closed-form expression of the
parameters. Its inverse takes five steps: the colour mix from the inter-channel correlations, a scale per level from
the variances, the per-channel autocorrelations by un-mixing, the sizes by a lookup on the noise's autocorrelation, and
the intensity and black by a line fit. On samples of the generator, the sizes come back within about 2 % on regions of
512 × 512 pixels per level. On 64 × 64, they come back within 5 % for grain up to 3.3 pixels, and within 23 % for grain
of 20 pixels. A blur after the grain, by a lens, a scanner or a Blur node, makes it look coarser: the fit also looks up
a Gaussian blur, one for the three channels, jointly with the sizes, on the noise's 2-D autocorrelation, and gives the
intensity of the grain before the blur.

What the fit can't do is as important. The autocorrelation of a gradient noise on a plane dips below 0 past its first
zero, and grain finer than the size whose one-pixel lag reaches that zero, 1.06 to 1.2 pixels for the fBm of
`ofxsNoise.h`, can't be sized: finer sizes give the same lag-1 correlations again. The fit reports such a size
as below the limit. A blur is identified from 0.5 pixel (the threshold is 0.4) when it lowers the misfit clearly
enough, and the fit says when the sample can't tell a blur from none. Blurs wider than 3 pixels, the top of the
lookup, are reported as not identified, with the sizes of unblurred coarser grain, and the size and the intensity of
grain blurred by about half its size or more are poorly identified. The irregularity can't be identified, and the skew of real grain can't be reproduced by a symmetric
noise. So the fit reports these rather than inventing values.

## Introduction

Matching a synthetic grain to a scan needs two things: the statistics that describe grain well, and a way to set a
generator's parameters so that its grain has those statistics. This article covers both.

Sections 1 to 3 follow the history of the measures: the RMS granularity and Selwyn's law, then the Wiener spectrum,
then how grain depends on the density and what that does in linear light. Sections 4 and 5 review the models that
synthesise grain, the physical Boolean model and the codecs' statistical models, and what a plug-in can borrow from
them. Section 6 describes the lattice-noise generators of the OpenFX plug-ins, and why their statistics have a closed
form. Section 7 says which statistics to measure, for a parity test and for a fit. Section 8 gives the fit itself, as
`ofxsGrainFit.h` implements it, with its accuracy and its limits, and the comparison of two grains. The References
follow.

## 1. RMS granularity and Selwyn's law

The standard measure of film grain is the **RMS granularity**. It is the standard deviation $\sigma_D$ of the optical
density $D = -\log_{10} T$, where $T$ is the transmittance, read by a microdensitometer through a circular aperture of
48 µm on a uniformly exposed patch, usually at a mean density of 1.0 ([Keelan 2002](#ref-keelan2002);
[Wikipedia, Film grain](#ref-wiki-grain)). Film data sheets quote it multiplied by 1000, per stock and per dye layer
([Kodak VISION3 5219/7219](#ref-kodak5219)).

**Selwyn's law** says that for an aperture much larger than the grains, $\sigma_D\sqrt{A}$ is constant, where $A$ is
the aperture's area ([Wikipedia, Film grain](#ref-wiki-grain), section "Selwyn granularity", which defines the
Selwyn granularity $`G = \sigma\sqrt{2a}`$ for an aperture of area $a$). That is the behaviour of white
noise averaged over $A$. For a digital scan, it means that the per-pixel $\sigma$ depends on the scan resolution: a
4K scan, whose pixel has a quarter of a 2K pixel's area, has twice the per-pixel $\sigma$ of grain that a pixel does
not resolve.

A generator whose grain is band-limited at a frequency of $1/\mathrm{size}$ cycles per pixel does not follow Selwyn's
law for sizes above a pixel: scaling its size keeps $\sigma$ constant. That is right for grain that the scan resolves.
It is also why a generator's presets hold for one scan resolution only. SeGrain's help, for example, says that its
presets "are the correct size for 2K scans", and that its global size factor, Size > All, is for scans that are not 2K;
choosing a preset resets that factor to 1 ([SeGrain](#ref-segrain)). The factor scales the sizes only: by Selwyn's law
above, a scan of the same film at another resolution also has another per-pixel $\sigma$ for the grain that its pixels
don't resolve, so it may need other intensities as well.

## 2. The Wiener spectrum

One number can't tell fine grain from coarse grain of the same RMS. The **Wiener spectrum**, the power spectral
density of the density fluctuations $\Delta D$, does:

```math
W(u, v) = \lim_{A \to \infty} \frac{1}{A}\, \mathbb{E}\left|\mathcal{F}[\Delta D](u, v)\right|^2 .
```

[Jones 1955](#ref-jones1955) introduced it for photographic granularity. Its integral is the variance (Parseval's
theorem), and Selwyn's law is the statement that $W$ is flat at low frequencies, with $\sigma_D^2 A \to W(0, 0)$. In
medical and digital imaging the same quantity is called the noise power spectrum (NPS).

A test that compares two grains can use the radial average of $|\mathcal{F}(g)|^2$, normalised to a sum of 1, and its
centroid. That is the shape of the Wiener spectrum, and its integral is compared separately through $\sigma$. Two
features of real grain need more than this. First, the **anisotropy**: film scanners (line-array CCDs) and the film's
transport make $W(u, v)$ differ along $x$ and $y$, and so do lattice noises, whose lattice is not isotropic. So a
comparison should look at the spectra or autocorrelations along $x$ and along $y$, not only at their radial average.
Second, the **low-frequency end**: a gradient noise's spectrum vanishes at 0, while real grain's is flat there, as
Selwyn's law says. A distance between normalised spectra sees this only weakly.

## 3. Grain against density, and density against linear light

The granularity depends on the mean density: the data sheets of colour negative plot it against the density, per dye
layer ([Kodak VISION3 5219/7219](#ref-kodak5219)).

The fluctuations are additive in **density**, but compositing works in **linear light**, where the value is
proportional to the transmittance $T = 10^{-D}$. For a negative inverted to a positive, it is proportional to
$10^{+\gamma D}$ up to constants, and Cineon-style log scans encode $D$ linearly in their code values. If
$D = \bar D + \delta$, with $\delta$ Gaussian of standard deviation $\sigma_D$, then in linear light

```math
v = \bar v\, 10^{\pm\delta} = \bar v\, e^{\pm s z}, \qquad s = \ln(10)\, \sigma_D, \qquad z \sim \mathcal{N}(0, 1),
```

a **log-normal** variable. Its relative standard deviation is $\sqrt{e^{s^2} - 1} \approx s$, the same at every
level, so its standard deviation is proportional to the level $\bar v$: the grain is multiplicative. Its skewness is
$(e^{s^2} + 2)\sqrt{e^{s^2} - 1} \approx 3s$, positive with either sign of the exponent, since $e^{-sz}$ and $e^{sz}$
have the same distribution. With $\sigma_D = 0.02$, $s = 0.046$: a relative standard deviation of 4.6 % and a skew of
+0.14, that is, a longer tail above the mean.

A generator of the form $`g = F\,(c\,m + b)`$, with a noise $F$, a level $c$, an intensity $m$ and a black $b$, has a
multiplicative term ($m$), which is the right first-order behaviour of a constant density granularity in linear
light, and an additive term ($b$). It can't represent a granularity that varies with the density in any other way
than affinely, and if $F$ is symmetric, it can't represent the log-normal skew. A "log domain" option would add both:
apply the grain as $c \cdot 10^{F m'}$, or as $`c + F\,\sigma(c)`$ with a tabulated $\sigma(c)$.

## 4. Physical rendering: the Boolean model

[Newson, Delon and Galerne 2017](#ref-newson2017cgf) model the emulsion as a
[Boolean model](https://en.wikipedia.org/wiki/Boolean_model_(probability_theory)): disks (the grains) of random radius,
centred on a Poisson process whose intensity is set per pixel from the input's grey level $u$, so that the expected
covered fraction is $u$:

```math
\lambda = \frac{1}{\pi\, \mathbb{E}[r^2]} \ln \frac{1}{1 - u} .
```

The image is the covered indicator, filtered by a Gaussian that stands for the optics or the scanner, and sampled at
any resolution by Monte Carlo. The companion article, [Newson, Faraj, Galerne and Delon 2017](#ref-newson2017ipol),
gives the algorithm and its parameters (the mean grain radius, its log-normal spread and the filter's standard
deviation), with an online demo and code.

The model gives what a lattice noise lacks. Its variance depends on the level as a bell shape, like $u(1 - u)$ after
filtering, small in the deep shadows and the highlights. Its histogram's shape depends on the level, skewed near 0 and
1. Its spectrum is that of filtered disks, flat at low frequencies, as Selwyn's law says. Its result does not depend on
the resolution. It is therefore a physical, resolution-independent reference. Its parameters are physical, and the
two articles fit none of them to scans. Its Monte Carlo rendering is also much slower than a lattice noise.

Two later works make the Boolean model fast. [Zhang, Wang, Tian and Pappas 2023](#ref-zhang2023) derive statistics of
the model analytically and render grain from them, about six orders of magnitude faster than the Monte Carlo
simulation, when the individual grains are not visible. They also give formulas that estimate the model's parameters
from scanned film grain images. [Tian and Pappas 2026](#ref-tian2026) simulate grain from the random-dot model over a
wide range of magnifications and optical blurs, accounting for its signal dependence and spatial correlation. They
report sharper images than the Monte Carlo simulation, with similar grain, including at low magnification with low
blur, where the Monte Carlo simulation fails, and note that the statistical approximation of 2023 is faster but
can't be used at high magnification or low blur. (This summary follows the two articles' abstracts.)

## 5. Statistical synthesis in the video codecs

Codecs remove grain before encoding and synthesise it again after decoding, so they model it statistically, with few
parameters, and their encoders estimate those parameters from the video.

**AV1.** [Norkin and Birkbeck 2018](#ref-norkin2018) and the [AV1 specification](#ref-av1spec) (its film grain
synthesis process) define a grain template of white Gaussian noise filtered by a causal 2-D **auto-regressive** filter
of lag $L \le 3$, with $2L(L + 1)$ coefficients for luma (24 at $L = 3$) and one more coefficient from luma for each
chroma plane. A **piecewise-linear scaling function** $f(Y)$, of up to 14 points for luma, sets the amplitude, and the
grain is added as $Y + f(Y)\cdot\mathrm{grain}$. Random $32 \times 32$ offsets into the template, with optional overlap
blending, and a per-frame seed vary it. FFmpeg's implementation is `ff_aom_apply_film_grain` in
[libavcodec/aom_film_grain.c](#ref-ffmpeg-aom).

**H.274.** The film grain characteristics SEI message of H.264 and H.265 (HEVC), which [ITU-T H.274](#ref-h274) carries
for H.266 (VVC), with the same syntax in the three ([FFmpeg's parser](#ref-ffmpeg-sei)), describes the grain per colour
component and per **intensity interval** (up to 256, each with its own parameters), with two models: **frequency
filtering** (Gaussian noise band-limited in the DCT domain by horizontal and vertical cut-off frequencies, scaled per
interval) and **auto-regression**. The blending is additive or multiplicative. FFmpeg implements the frequency-filtering
model only, in `ff_h274_apply_film_grain` ([libavcodec/h274.c](#ref-ffmpeg-h274)), and always adds the grain: it ignores
the blending mode.

**What a plug-in can borrow.** The scaling function, yes: AV1's $f(Y)$ and H.274's intervals are exactly a
$\sigma(c)$ curve, of which the affine $`c\,m + b`$ is the 2-point case, and an encoder gets it in closed form from the
residuals' standard deviation binned by intensity. The spatial model, not directly: AV1's coefficients and H.274's
cut-off frequencies describe the spectrum on the integer pixel grid, and an AR template depends on the resolution,
while a plug-in's size is a continuous scale that must follow the render scale and proxies. What can be borrowed is
the idea of a few spectral parameters fitted from the NPS. For colour, AV1 couples chroma to luma through one
coefficient, a cross-correlation term, of which a mix towards luminance is a cruder form. For time, both codecs use a
new seed per frame, so their grain is temporally independent.

## 6. Lattice-noise grain generators

The grain generators of the OpenFX plug-ins, SeGrain in openfx-io and GrainOFX in openfx-misc, follow the design of
the Grain nodes of compositing applications: a 3-D gradient noise per channel, sampled on a plane, scaled by the level.

### 6.1 The model

Per channel $c$, the generator adds a grain $`r_c = a_c(v)\, n_c`$ to the source level $v$, where:

- $`a_c(v) = v\, m_c + b_c`$ is the amplitude, with intensity $m_c$ and black $b_c$, optionally clamped by a minimum;
- $n = M f$ mixes independent noise fields $f_k$, with $`M = (1 - \rho) I + \rho\, \mathbf{1} w^T`$, a mix towards the
  luminance of weights $w$ (Rec. 709 in SeGrain), or $M = I$ when there is no mix;
- $`f_k(x, y) = F(R_k\, (x / s_{x,k},\ y / s_{y,k},\ z_k))`$ samples a 3-D noise $F$ (a fractional Brownian motion of
  gradient noise, with its octaves, lacunarity and gain) on a plane given by a rotation $R_k$, set from the
  irregularity, and an offset $z_k$, set from the frame, the seed, the channel and the irregularity. The size
  $(s_x, s_y)$ is in pixels.

The fields $f_k$ are independent because their $z_k$ differ by multiples of the seed. Let $V_k$ and
$\rho_k(u_x, u_y)$ be the variance and the normalised autocorrelation of $F$ on the plane $R_k(X, Y, z_k)$, in noise
units. They depend only on $F$, $R_k$ and $z_k$, never on the size, the intensity, the black or the mix. So, at a
pixel lag $d = (d_x, d_y)$:

```math
\mathrm{Cov}\big(r_c(p),\, r_{c'}(p + d)\big) = a_c\, a_{c'} \sum_k M_{ck}\, M_{c'k}\, V_k\, \rho_k\!\left(\frac{d_x}{s_{x,k}}, \frac{d_y}{s_{y,k}}\right) .
```

Everything the parameters control is in this expression, which section 8 inverts.

### 6.2 What the irregularity does

The irregularity only rotates the plane that slices the 3-D noise, and adds half its value to the plane's $z$ offset.
Cutting a nearly isotropic noise at another angle changes the pattern but hardly its statistics. With the 2-octave fBm
of `ofxsNoise.h`, sampled at a size of 3.3 pixels on 512 × 512 pixels, the standard deviation of $F$ is 0.287 to 0.289
at irregularities 0.3 to 1.5, within 0.8 %. At irregularities 0 and 2, the plane is a lattice plane: its $z$ is an
integer when the frame and the seed are, and a gradient noise, which is 0 on its lattice, loses variance there (0.277 to
0.279) and shows its lattice. (These numbers, and the measured ones of sections 6.3, 8.4, 8.5, 8.6 and 8.8, come from
[`film-grain-numbers.py`](film-grain-numbers.py), on two seeds.) A lattice noise that is periodic along $z$, as the
reference host's is with a period of 16 cells (`ofxsNoise.h` describes its measurement), also repeats in time on such a
plane: the grain of frame 1 and frame 17 is then identical at irregularity 0. So the irregularity is better read as "how
far from the lattice", and values near 0 and 2 are best avoided.

### 6.3 Time

A new frame moves the plane by one noise unit along $z$, so successive frames are nearly independent. Measured on the
fBm of `ofxsNoise.h` (256 × 256 pixels, sizes 1.5 and 3.3), the correlation between successive frames is −0.03 to
−0.04 at irregularities 0.6 and 1.3, and within ±0.02 at a lag of two or 16 frames. At irregularity 0 it is within
±0.03 at every lag. The small negative lag-1 correlation comes from the gradient noise's anticorrelated neighbours
along $z$.

## 7. Which statistics to measure

For a **parity test** between two generators of the form of section 6.1, the histogram of the grain per channel and
per level (its standard deviation and the quantiles of the normalised grain) and the power spectrum per channel are
enough: they determine everything the parameters control. Three additions make such a test sharper at little cost:
the cross-channel correlation (3 numbers per level), which tests the mix; the lag-1 and lag-16 temporal correlations
of each channel, which catch a lattice's period along $z$; and the spectrum or autocorrelation along $x$ and along $y$
separately, which catches anisotropy.

For a **fit to real grain**, the same statistics are needed, plus:

- $\sigma(c)$ as a curve, binned over many levels: the closed-form source of $m$ and $b$, and the evidence of whether
  an affine $\sigma(c)$ is enough;
- the cross-channel correlation matrix, the source of $\rho$;
- the temporal correlation, to check that the sample's grain is independent from frame to frame (scanned grain is; a
  denoised or recompressed plate may not be);
- the histogram's shape (skew and quantiles): measured and reported, never fitted, since a symmetric noise can't
  change it. A log-normal skew is the sign that the grain was made in density.

What lattice-noise generators can't represent, in the order of how much it matters for matching real grain: a
granularity that depends on the density other than affinely; the log-normal skew of density grain in linear light;
cross-channel correlations other than a mix towards the luminance; an anisotropic spectrum other than the lattice's;
and a spectrum that is flat at low frequencies.

## 8. Fitting a generator to a sample

We found no published method that fits a lattice-noise grain generator. The closest work, the parameter estimation of
[Zhang, Wang, Tian and Pappas 2023](#ref-zhang2023), estimates the Boolean model's physical parameters from scans. The
method below borrows from the AV1 encoder's noise model ([libaom](#ref-libaom-noise)): the amplitude in closed form
from binned standard deviations, and the spatial parameters from the correlations. It inverts the expression of
section 6.1 with 1-D lookups, except for a blur of the grain, which takes a grid over the blur, each point with the size
lookup (section 8.6).

### 8.1 Pipeline

The fit has a measurement stage, which only looks at the sample, and an inversion stage, which also needs the
generator's model, that is, the plane statistics $V_k$ and $\rho_k$ of its noise:

```mermaid
flowchart LR
  S["grain sample, and optionally its clean source"] --> M["measure(): level bins, variances, lag-0 correlations, autocovariances along x and y, skew, frame lags"]
  G["generator: its noise on each channel's plane, mix weights, size convention"] --> P["planeStats(): V and rho of the noise on each plane, in noise units"]
  M --> F["fit()"]
  P --> F
  F --> R["sizes along x and y per channel, blur, mix, intensity, black, residual, skew, below-limit and blur flags"]
```

The sample's statistics come from [`measure()`](../ofxsGrainFit.cpp#L841-L860), the generator's from
[`planeStats()`](../ofxsGrainFit.h#L384-L398) and [`planeStatsOfGrid()`](../ofxsGrainFit.cpp#L948-L1013), computed once
per irregularity, seed and frame, and [`fit()`](../ofxsGrainFit.cpp#L1706-L1933) combines them. All three are in
`ofxsGrainFit.h`, in the namespace `OFX::GrainFit`, with a numpy twin in [`parity/grainfit.py`](../parity/grainfit.py)
that gives the same results within the rounding.

### 8.2 Measurement

`measure()` bins the pixels by their source level, in equal-width bins of the mean of the source's three channels (their
edges snapped to a grid of cells, below): the clean source when it is given, otherwise a box mean of the sample over a
radius `localMeanRadius`, which also acts as a high-pass filter on real plates. That box mean must stay within a flat
region: across the edge of two levels, it adds their step to the grain. Pixels that aren't finite are left out (the box
mean is that of the finite values), and so are the pixels at the generator's minimum clamp and the bins of fewer than 64
pixels. Leaving out the clamped pixels cuts the lower tail of the grain at the levels where the clamp acts, whose
standard deviation then comes out low and skew positive: such levels are best left out of the sample. Per bin, it
records the mean level of each channel, the standard deviation and the skew of each channel, the 3 × 3 correlation at
lag 0, the autocovariance of each channel at the pixel lags 1 to a quarter of the region's smaller side, along $x$ and
along $y$, and, when several frames are given, the correlations at the frame lags. The autocovariance at a lag is the
mean product of the pixel pairs at that lag that are both in the bin, the same quantity as `parity/grainstats.py`
measures with a mask.

`measure()` reads the frames once, one at a time ([`MeasureAccumulator`](../ofxsGrainFit.h#L218-L352)), so that a long
sample needs the memory of one frame, of the frames of the largest frame lag before it and of tables whose size depends
on the lags, not on the frames; `analyzeSample()` fetches each frame from its clip once, so the frame count of an
analysis costs time, not memory. Since the range of the levels is known only once every frame is read, each frame's
pixels go into cells of the level value: cells of a width $w = 2^e$ on the multiples of $w$, 32 per bin up to 8 bins
(256 cells), that cover the range read so far, at the finest width that holds it. When a frame's levels fall outside,
the cells move and, while the range spans more cells than there are, double their width; a level $v$ keeps its cell,
since $\lfloor v / 2w \rfloor = \lfloor \lfloor v / w \rfloor / 2 \rfloor$. The bins are the equal-width bins of the
whole range with their edges moved to the nearest cell boundary: within half a cell, at most $1/32$ of a bin up to 8
bins (a bin spans 16 to 32 cells). It is the one difference from binning on the exact edges: on a source of a few flat
levels, the bins and their statistics are the same; where the levels spread (a local mean, a ramp), some pixels near an
edge change bins. How much the fit changes depends on how many pixels the levels between an exact edge and its
snapped edge hold. On levels spread over flat areas (a local mean of random levels), the fitted sizes change by
$0.2\,\%$ at most in `functional_grain_fit`. On a clean ramp with a source, each column is one level, so a column whose
level falls between the two edges moves to the next bin whole: on a ramp of 128 by 128 pixels, 128 pixels, a sixteenth
of a bin, cross each edge that they straddle, and the fitted sizes, the intensities and the blacks (relative to the
channel's amplitude) change by up to $0.42\,\%$, $0.48\,\%$ and $0.49\,\%$, the mix by $6 \cdot 10^{-4}$; a ramp whose
columns all fall on the same side of both edges keeps the same bins. The change is largest on a sample whose bins
between strips hold only the pixels at their edges, where the box mean adds the step between the strips to the grain:
up to $7.6\,\%$ on the sizes.

Each statistic is computed per frame, on the grain centred on the frame's own means, and merged into the totals of the
frames before, never summed as raw powers over the whole sample, which would lose precision to cancellation when the
grain's mean is large against its standard deviation, and small terms in large sums. For two sets $A$ and $B$ of $n_A$
and $n_B$ pixels, with $n = n_A + n_B$ and $\delta = \bar x_B - \bar x_A$, the merged mean is
$(n_A \bar x_A + n_B \bar x_B) / n$ and the sum of the squared deviations
$M_2 = M_{2,A} + M_{2,B} + \delta^2 n_A n_B / n$ (Chan, Golub and LeVeque, *Updating Formulae and a Pairwise Algorithm
for Computing Sample Variances*, Stanford report STAN-CS-79-773, 1979). The co-moments between the channels merge in
the same way (Schubert and Gertz, *Numerically Stable Parallel Computation of (Co-)Variance*, SSDBM 2018), and the sums
of the cubed deviations as

$$
M_3 = M_{3,A} + M_{3,B} + \delta^3 \frac{n_A n_B (n_A - n_B)}{n^2} + 3 \delta \frac{n_A M_{2,B} - n_B M_{2,A}}{n}
$$

(Terriberry, *Computing Higher-Order Moments Online*, 2008). These sums are kept per cell, and merged into bins at the
end. The pixel pairs at a lag (along $x$, along $y$, or across frames) are kept per pair of cells: their count $P$ and
the sums $\sum a b$, $\sum a$ and $\sum b$ of the two grains, each centred on its cell's reference mean (the cell's
mean in its first frame). They move to other means exactly: with $a' = a + e_a$ and $b' = b + e_b$,

$$
\sum a' b' = \sum a b + e_b \sum a + e_a \sum b + P e_a e_b,
$$

so the totals move to the bins' means at the end. Since a later, wider range can bring any two cells into one bin,
each lag keeps every pair of cells that has pairs: a vector of their sums, in the order of their first pair, and a
table of 16-bit indices into it for each pair of cells (128 KB at 256 cells). Along a row, the pairs that stay in the
same pair of cells are summed first and added to their entry once. The grain is a difference of single-precision
floats, so its products and cubes stay within the range of a double (about $10^{-135}$ to $10^{117}$ when it isn't 0):
no scaling is needed against underflow or overflow. On the snapped edges, the statistics are those of all the frames
at once within a relative $2 \cdot 10^{-11}$ in `functional_grain_measure`, on a grain whose mean is $3 \cdot 10^4$
times its standard deviation, and the bins and pixel counts are the same.

The memory is bounded whatever the number of frames: about 85 bytes per pixel for one frame's buffers (100 without a
source), 32 per pixel for each frame of the largest frame lag before, and per lag the index table and 84 bytes per pair
of cells that has pairs. On a sample of 256 × 256 pixels with 32 lags, a frame lag of 1 and 8 bins, that is 15 MB on a
source of 4 flat levels, 25 MB on a textured source, and 40 to 100 MB with the local mean, whose cells change from pixel
to pixel, for 4 to 256 frames alike. In all, `analyzeSample()` holds about 142 bytes per pixel with a frame lag of 1,
with a source or a local mean alike (without a source, the box mean's buffers take about the room of the source's
plane), and 32 more per further frame of the largest frame lag: 1.3 GB on a DCI 4K frame of
4096 × 2160 pixels, 2.4 GB at 4096 × 4096 ($2^{24}$ pixels, the largest window that it measures) and 4.0 GB there with
a frame lag of 4. A frame then takes 5 to 7 ms with a source and 16 to 21 ms with the local mean on
one thread (Apple M-series, clang -O2). Most of that time goes to the pairs, which are added one pair table at a time
(each lag along $x$ and $y$, each frame lag), each table a task that `analyzeSample()` runs on the host's threads
through the multithread suite: on 8 threads, a frame takes 2 to 5 ms. Each table's sums are added in the same order
whatever the threads, so the statistics are the same to the bit.

The plane statistics are measured once per generator setting: `planeStats()` samples the generator's noise on each
channel's plane on a grid of 2048 × 2048 points, $1/16$ of a noise unit apart, and records its variance and its 2-D
autocorrelation up to 4 noise units along $X$ and $Y$, beyond the 2 lattice cells of a gradient noise's support. The
2-D autocorrelation is the mean product of the sample pairs at each lag, computed as the inverse Fourier transform of
the squared magnitude of the transform of the grid padded with zeros, through the header-only FFT
[pocketfft](https://github.com/mreineck/pocketfft); its rows along $X$ and $Y$ serve the size lookup, and the whole
table the blur (section 8.6).

### 8.3 Inversion

The inversion runs in five steps, in this order because each one uses the results of the previous ones.

1. **Colour mix** ([`fitMix()`](../ofxsGrainFit.cpp#L1029-L1050)). The model's lag-0 correlation between channels depends
   only on $\rho$ and the $V_k$: it is a ratio of quadratics in $\rho$. A 1-D lookup over $\rho \in [-1, 0.999]$,
   refined by a parabola, matches it to the measured correlations, pooled over the levels where both channels have
   grain. A pair of channels that has no such level is left out; when no pair has one (grain in one channel only),
   the mix can't be identified, and the fit reports 0, as fixed.
2. **Scale per level** ([`unmix()`](../ofxsGrainFit.cpp#L1104-L1126)). With $\rho$ known, the variance of each mixed
   channel $n_c$ is known, and the measured variance gives $a_c = \sqrt{\mathrm{Var}(r_c) / \mathrm{Var}(n_c)}$ at each
   level.
3. **Un-mixing** ([`channelRho()`](../ofxsGrainFit.cpp#L1061-L1078) and [`unmix()`](../ofxsGrainFit.cpp#L1104-L1126)). The
   cross terms vanish, because the fields are independent, so the normalised autocovariance of channel $c$ at lag $d$ is
   $`\sum_k A_{ck}\, \rho_k(d / s_k)`$ with $A_{ck} = M_{ck}^2 V_k$. The channels' autocorrelations are pooled over the
   levels where the channel has grain, each level weighing by its pixels: a level without grain, such as a black area
   with a black of 0, drops out. Inverting the 3 × 3 matrix $A$ gives $\rho_k(d / s_k)$ for each field, along $x$ and
   along $y$. A sigma of at most $10^{-6} \max(1, |L|)$ at the level $L$, the float rounding of a copy of the clean
   source, counts as no grain. A channel without grain at any level (the fit's `noGrain`, which also sets its intensity
   to 0, and its black to 0 unless `FitOptions::fixedBlack` fixes it), such as a plate's channel whose grain was
   removed, measures nothing of its own field, yet under a mix that field still enters the other channels' grain, with
   the weights $A_{ck}$. With two measured channels and three fields, the un-mixing needs one more equation: the hidden
   field's autocorrelation, assumed, takes the place of the missing channel's row. The fit takes the autocorrelation of
   the size that the caller gives for that channel (`FitOptions::noGrainSize`): a generator gives the Size at which it
   will render that channel, so that the other channels' sizes are those that reproduce the sample beside it. A size of
   0 along either axis is a channel without a field at all (a generator's Size 0): its variance is 0, and it enters
   nothing. Without a size, the fit assumes the mean of the measured channels' autocorrelations, which is exact, up to
   the estimation noise, when the hidden field has their size: every channel's autocorrelation is then that of the
   common field. Otherwise the other sizes are off by a fraction of the difference. On strips of 256 pixels at a mix of
   0.3, with a hidden size of 2.4 pixels beside red 3.2 × 2.6 and blue 4 × 3.4, the given size brings the red and blue
   sizes within 0.6 % (the same accuracy as with green's grain present), and the mean within 2.5 %, too fine as the
   hidden field is the finest. Under a blur (section 8.6), the hidden field takes the identified blur too: with its size
   given, its blurred autocorrelation and variance are those of that size; without it, the mean of the measured fields'
   blurred lengths. The blur's own limits then dominate: on strips of 128 pixels under a blur of 1 pixel, the red and
   blue sizes come out within 9 % when all the sizes are 3 pixels, and within 13 % at the sizes above, with or without
   the given size, and the mix within 0.025. Taking the missing channel's autocorrelation as a measured 0 instead, as a
   channel that has nothing to measure would give, makes the sizes 3.5 % too fine and the mix 0.04. The sample
   constrains the hidden size only through the small off-diagonal weights of the un-mixing, about 0.08 at a mix of 0.3,
   and not at all without a mix. A lookup of it against the residual finds it within 3 % on those strips, but it would
   add a lookup around the others for little: the generator renders the hidden field at its own Size anyway, so the fit
   takes that Size rather than fitting it.
4. **Sizes** ([`fitLength()`](../ofxsGrainFit.cpp#L1130-L1156), [`sizeLimits()`](../ofxsGrainFit.cpp#L285-L306)). Each
   $\rho_k$ is a known curve, decreasing from 1 to its first zero, so a 1-D lookup on it, by least squares over the
   lags, gives $s_{x,k}$ and $s_{y,k}$, reported at a render scale of 1. The lookup keeps to the sizes whose one-pixel
   lag falls before the minimum that follows that zero (section 8.5). A grid over a Gaussian blur of the grain, one
   for the three fields, each point with the size lookups, then gives the blur; when one is identified, steps 1, 3
   and 4 run again with each field's variance $V_k$ times the blur's variance factor $r_k$, and give the mix and
   the sizes under the blur (section 8.6).
5. **Intensity and black** ([`fitLine()`](../ofxsGrainFit.cpp#L1554-L1605)). A line fit of $a_c$ against the level,
   weighted by the pixel counts, gives $m_c$ and $b_c$, channel by channel. A channel whose levels don't spread can't
   tell the two apart. At a single level $L \neq 0$, its black $b$ is fixed at 0, unless the caller gives another value,
   and $m_c = (a_c - b) / L$. At the level 0, as in the green and blue of a red plate, the channel has no signal to
   scale the grain by: its amplitude is its black, $b_c = a_c$, and every intensity fits it equally well, so the fit
   gives it 0. The other channels are fitted as they are, so a red plate's red keeps its own line. Grain of about the same
   amplitude at every level, such as digital noise, gives a slope near 0, often negative. A generator whose intensity
   can't be negative would clamp it to 0 and keep the line's black, which then renders the grain too strong at the
   sample's levels; with `FitOptions::nonNegativeIntensity`, the fit gives such a channel the least-squares line
   under that bound instead: an intensity of 0, and a black equal to the pixel-weighted mean amplitude (a fixed black
   stays as it is). This also holds at a single level $L < 0$, as on a float plate, where $(a_c - 0) / L$ is negative:
   the bound tells the intensity from the black there, so the black is no longer fixed at 0 and keeps the grain.
   A generator that renders the amplitude $m_c L + b_c$ with either sign (a negative amplitude flips the grain, which
   the sample can't tell) sets `FitOptions::nonNegativeAmplitude` instead: the line is fitted with no sign constraint,
   and where it is negative at the channel's lowest or highest level $L_{\min}$, $L_{\max}$ (a line is negative
   somewhere in that range only there), [`boundAmplitude()`](../ofxsGrainFit.cpp#L1608-L1704) replaces it with the
   least-squares line, in the same weights, under $m_c L_{\min} + b_c \ge 0$ and $m_c L_{\max} + b_c \ge 0$. The
   problem is convex with two parameters, so its optimum is the feasible point of least squares among its
   Karush-Kuhn-Tucker points: the line through $(L_{\min}, 0)$, feasible at $L_{\max}$ if $m_c \ge 0$, the line through
   $(L_{\max}, 0)$, feasible at $L_{\min}$ if $m_c \le 0$, and $m_c = b_c = 0$. With a fixed black, the intensity
   alone is clamped into the interval that satisfies both. A channel without grain is not bounded, and
   `Fit::amplitudeBounded` says which channels got the bound.

The fit also reports the residual ([`residual()`](../ofxsGrainFit.cpp#L1519-L1543)), the RMS difference between the
measured autocorrelations of the channels with grain and those of the fitted model, and the measured skew.

### 8.4 Accuracy

The functional test of `ofxsGrainFit.h`,
[`tests/cmake/functional/grain_fit.cpp`](../tests/cmake/functional/grain_fit.cpp), renders samples of the generator
model of section 6.1 on the 2-octave fBm of `ofxsNoise.h`: one square strip per level, at the levels 0.1, 0.25, 0.5 and
1, with the intensities (0.5, 0.55, 1) and the blacks (0.02, 0.01, 0). It fits 48 cases per strip size: 2 seeds, the
irregularities 0.3, 0.6 and 1.3, the mixes 0 and 0.4, and four sets of sizes. On the strips of 512 pixels, the slowest,
it fits 16: one seed and the irregularities 0.3 and 1.3. These are samples of the model itself, the easiest case: they
test the inversion, not how well the model fits real grain. The test prints the largest errors, which are:

| strip, per level | sizes | size (relative) | $\rho$ | intensity (relative) | black |
|---|---|---|---|---|---|
| 512 × 512 | 1.5 to 3.3 px | 1.0 % | 0.0006 | 0.6 % | 0.0014 |
| 512 × 512 | anisotropic, 2 to 12 px | 0.7 % | 0.003 | 1.1 % | 0.002 |
| 512 × 512 | 8, 12 and 20 px | 1.9 % | 0.014 | 3.4 % | 0.008 |
| 128 × 128 | 1.5 to 3.3 px | 2.2 % | 0.005 | 2.1 % | 0.006 |
| 128 × 128 | anisotropic, 2 to 12 px | 5.9 % | 0.015 | 4.5 % | 0.014 |
| 128 × 128 | 8, 12 and 20 px | 10 % | 0.034 | 10 % | 0.029 |
| 64 × 64 | 1.5 to 3.3 px | 4.2 % | 0.019 | 5.0 % | 0.009 |
| 64 × 64 | anisotropic, 2 to 12 px | 6.9 % | 0.030 | 16 % | 0.022 |
| 64 × 64 | 8, 12 and 20 px | 22 % | 0.095 | 20 % | 0.051 |

The errors grow with the size relative to the region, because a region of large grain holds few independent samples:
about the pixel count divided by the correlation area, which is about $`0.35\,s^2`$ to $`0.36\,s^2`$ for this noise
from 3.3 to 12 pixels ($`0.49\,s^2`$ at 1.5 pixels). With the C++ library built with optimizations, `measure()` takes
about 300 ms on four strips of 512 × 512 pixels at its default largest lag (128 pixels, a quarter of the side), 170 ms
at a largest lag of 64, 4 ms on four of 128 × 128, and `fit()` 4.2 to 7.5 ms, most of it in the blur's grid;
`planeStats()` takes about 0.2 s per plane, 0.13 s to sample the noise and 0.05 s for the transforms.
Irregularities 0 and 2 are left out of the test: their planes are lattice planes (section 6.2), whose statistics
depend on where the pixels fall on the lattice.

### 8.5 Below the limit

Sizes finer than a limit can't be identified. The autocorrelation of a gradient noise on a plane, past its first zero
$u_0$, dips below 0 (by 0.02 to 0.16 here), to a minimum, before it vanishes at the edge of the noise's support. A
size whose one-pixel lag falls in that dip has a negative lag-1 correlation, and so does a finer size whose one-pixel
lag falls past the minimum: the two give the same correlations, and the longer lags, which fall beyond the support,
can't tell them apart. The limit is therefore the size whose one-pixel lag reaches the first zero, $1 / u_0$ pixels
for a size convention of one noise unit per size. For the fBm of `ofxsNoise.h`, over two seeds, the three channels'
planes, and $x$ and $y$:

| irregularity | 0 | 0.3 | 0.6 | 1 | 1.3 | 1.5 | 2 |
|---|---|---|---|---|---|---|---|
| limit, pixels | 1.30 to 1.47 | 1.06 to 1.20 | 1.07 to 1.19 | 1.14 to 1.17 | 1.11 to 1.18 | 1.08 to 1.17 | 1.30 to 1.47 |

On the lattice planes of irregularities 0 and 2, real grain of 1.3 pixels can thus be below the limit. The size
lookup keeps to the sizes above $1 / u_{\min}$, where $u_{\min}$ is the lag of the minimum of that negative lobe, so
that it never jumps to the finer branch.

A size is reported as below the limit when its field's lag-1 correlation is at most 3 standard errors above 0 (the
standard error being $1 / \sqrt{N}$ for $N$ measured pixels), or when the lookup lands below the limit. Its size is
then the limit, and `belowLimit` is set. A blur of such grain is still identified (section 8.6): the grain is then
white noise, blurred.

### 8.6 A blur of the grain

A blur after the grain, by a lens, a scanner, a resize or a Blur node after the generator, smooths it, and the size
lookup alone reads blurred grain as coarser, weaker grain. So the fit also looks up a Gaussian blur, one for the three
channels, jointly with the sizes ([`fitBlur()`](../ofxsGrainFit.cpp#L1438-L1481)). This section gives the model of a blurred field, the
lookup, the rules that decide whether a blur is identified, and the measured accuracy.

A blur by the sampled Gaussian kernel $K$ of standard deviation $\sigma$ pixels (radius $\lceil 4\sigma \rceil$,
normalised) is $g(\mathbf p) = \sum_{\mathbf a} K(a_x) K(a_y) f(\mathbf p - \mathbf a)$. The covariance of $g$ at a
lag $\mathbf d$ sums $K(a_x) K(a_y) K(b_x) K(b_y) C(\mathbf d + \mathbf a - \mathbf b)$ over $\mathbf a$ and
$\mathbf b$, and gathering the terms of equal $\mathbf e = \mathbf d + \mathbf a - \mathbf b$ turns the sums over
$\mathbf a$ into $K_2 = K \star K$. For a field of variance $V_k$, normalised autocorrelation $\rho_k$ and sizes $s_x$
and $s_y$, the blurred autocovariance is thus

```math
C_b(\mathbf d) = V_k \sum_{\mathbf e} \rho_k(e_x / s_x, e_y / s_y)\, K_2(d_x - e_x)\, K_2(d_y - e_y) ,
```

over the 2-D integer lags $\mathbf e$. Its lag 0 is $V_k r_k$, with the variance factor
$`r_k = \sum_{\mathbf e} \rho_k(e_x / s_x, e_y / s_y)\, K_2(e_x)\, K_2(e_y)`$, and the blurred normalised
autocorrelation is $C_b(\mathbf d) / (V_k r_k)$. A field below the limit is white noise ($\rho_k$ is 1 at the lag 0
and 0 elsewhere), whose blurred autocorrelation is $K_2(d) / K_2(0)$. This needs the plane's autocorrelation at 2-D
lags, not only along $X$ and $Y$: `planeStats()` records the 2-D table, interpolated bilinearly, on 2048 × 2048
points. On 1024 × 1024, the table's estimation noise starts to show: on 16 fits of unblurred grain of 1.5 and 3 pixels,
the evidence below reaches 2.9 and the sizes 2.9 % off, against 0 and 1.9 % on 2048 × 2048.

The lookup takes the blurs $\sigma = 0, 0.1, \ldots, 3$ pixels of the sample, on the lags 1 to 32. At each, it finds
each field's best length along each axis among white noise and 60 lengths, log-spaced from the limit (section 8.5) to
twice the unblurred size, the same across as along; white noise is white along both axes, or along neither. The
lengths below the limit are left out because, under a blur, they give the same autocorrelations as lengths above it,
and white noise stands for them. Each axis's best length is refined by a parabola through its neighbours on the
log-length grid, so that the misfit doesn't depend on where the grid falls. A field's misfit is divided by the
variance of the estimation noise of a lag correlation: its correlation area (section 8.4) over its pixel count, times
the square of its un-mixing gain $`\sum_c |A^{-1}_{kc}|\, \mathrm{Var}(n_c)`$, which is 1 without a mix. The three
fields' misfits are summed, and the blur of least sum, refined by a parabola through its neighbours, is the blur read.
The **evidence** is the drop of that sum from no blur to the best blur of at least 0.4 pixel, so it is in units of the
estimation noise: unblurred grain gives a small evidence, and a blur that the sample shows clearly a large one.

A blur is identified when it is at least `kBlurIdentifiable` (0.4 pixel) and its evidence at least `kBlurEvidence`
(20). Below 0.4 pixel the sampled kernel's weights one pixel from its centre are about $`e^{-1 / (2 \cdot 0.4^2)} = 4\,\%`$ of its centre's,
and the blur hardly changes the grain. The margin of the evidence was measured on the functional test's fits:

- **Unblurred grain** (112 fits, section 8.4) gives an evidence of at most 11.3, on strips of 64 pixels with sizes of
  8 to 20 pixels, and at most 10.3 elsewhere (strips of 512 pixels, anisotropic sizes); 2.4 or less for the other
  sizes.
- **Identified blurs** (102 fits, below) give an evidence of at least 24.1, for grain of 8 pixels under 0.5 pixel on
  strips of 512.
- **Unidentified blurs** of coarse grain give 1.8 to 9.5 (8 pixels under 0.5 on strips of 128) and 2.8 to 11.8
  (8 pixels under 1 on strips of 64).

So the threshold of 20 leaves a factor of about 1.8 over unblurred grain and of 1.2 under the weakest identified blur.
Between `kBlurAmbiguous` (15) and 20, the fit sets `blurAmbiguous`: the sample can't tell a blur from none; none
of the test's fits falls in that band. It also sets it, rather than identifying the blur, when the evidence is
higher but the best blur is finer than 0.4 pixel, or is the lookup's top, 3 pixels, which the parabola can't refine:
the blur is then only known to be at least 3 pixels. Grain of 1.5 pixels under a blur of 3.5 pixels, at the
irregularity 0.3 on strips of 128, is such a case (an evidence of 28.5).

When a blur is identified, the fit runs steps 1, 3 and 4 of section 8.3 again with each field's variance
$V_k r_k$: the colour mix (unless it is fixed), the un-mixing, and the sizes, looked up at the blur read. Steps 2 and
5 then give the generator's intensity and black, before the blur: rendering the fitted parameters and blurring by
`blurSigma` gives back the sample's grain. Otherwise `blurSigma` is 0, and the sizes are those of the size lookup
alone. A mix makes the channels share their fields, so one blur fits them all.

The functional test renders the generator of section 8.4, with the mix 0 unless said otherwise, the irregularities
0.3 and 1.3, and blurs it by the sampled kernel: one seed on strips of 512 pixels per level, two on strips of 128
and 64. Over the fits of each case, the blurs read, from the lowest to the highest (– where none is identified), and
the largest errors of the sizes, of the intensities (relative) and of the blacks (absolute) are, on strips of 512 /
128 pixels:

| grain | blur | blur read, 512 | blur read, 128 | size | intensity | black |
|---|---|---|---|---|---|---|
| 0.5 px | 1 px | 1.00 to 1.02 | 1.01 to 1.03 | – | 2.2 / 11 % | 0.001 / 0.008 |
| 0.5 px | 1.5 px | 1.52 to 1.53 | 1.52 to 1.55 | – | 8.6 / 27 % | 0.002 / 0.012 |
| 1.5 px | 0.5 px | 0.48 | 0.47 to 0.49 | 8.0 / 10 % | 7.7 / 11 % | 0.002 / 0.003 |
| 1.5 px | 1 px | 0.97 | 0.96 to 0.97 | 33 / 39 % | 23 / 24 % | 0.003 / 0.005 |
| 1.5 px | 1.5 px | 1.47 to 1.48 | 1.45 to 1.49 | 28 / 84 % | 19 / 21 % | 0.005 / 0.005 |
| 1.5 px | 2 px | 1.97 to 1.99 | 1.93 to 2.01 | 33 / 185 % | 21 / 62 % | 0.006 / 0.007 |
| 3 px | 0.5 px | 0.51 to 0.52 | 0.50 to 0.52 | 1.5 / 3.2 % | 2.7 / 4.3 % | 0.003 / 0.003 |
| 3 px | 1 px | 0.99 | 0.96 to 0.99 | 4.7 / 8.7 % | 2.9 / 7.7 % | 0.002 / 0.004 |
| 3 px | 1.5 px | 1.47 to 1.49 | 1.45 to 1.48 | 15 / 17 % | 12 / 13 % | 0.001 / 0.005 |
| 3 px | 2 px | 1.96 to 1.98 | 1.95 to 1.98 | 63 / 64 % | 146 / 115 % | 0.024 / 0.042 |
| 8 px | 0.5 px | 0.46 to 0.55 | – | 1.8 / 4.2 % | 2.2 / 7.3 % | 0.002 / 0.007 |
| 8 px | 1 px | 1.07 | 0.93 to 1.13 | 1.7 / 8.0 % | 4.0 / 6.5 % | 0.002 / 0.008 |
| 8 px | 2 px | 2.01 to 2.08 | 1.70 to 1.96 | 4.2 / 13 % | 5.9 / 16 % | 0.003 / 0.011 |
| 1.5 px, mix 0.4 | 1 px | 0.96 to 0.97 | 0.96 to 0.98 | 33 / 51 % | 23 / 26 % | 0.003 / 0.006 |
| 3 px, mix 0.4 | 1 px | 0.97 to 0.98 | 0.94 to 0.98 | 6.7 / 9.5 % | 5.4 / 9.0 % | 0.001 / 0.006 |

The sizes of grain of 0.5 pixel, below the limit, aren't checked: they read at most 1.24 pixels on strips of 512, and
up to 3 pixels on strips of 128 under a blur of 1.5. On strips of 64 pixels, the blurs of 0.5 and 1 pixel are read
within 0.08 pixel for grain of 0.5 to 3 pixels, with sizes within 12 % for grain of 1.5 pixels under 0.5 and of 3 pixels under 1, 50 % for grain of
1.5 pixels under 1, and intensities within 12 to 42 %; a blur of 1 pixel of grain of 8 pixels isn't identified there
(evidence 2.8 to 11.8).

So blurs from 0.5 pixel are read within 0.07 pixel for grain up to 3 pixels, and within 0.3 pixel for grain of
8 pixels. A blurred field's autocorrelation is close to that of a slightly coarser field under a slightly narrower
blur, so the size and the intensity are poorly identified when the blur is about half the size or more: the sizes of
grain of 1.5 pixels under 1 pixel come back 33 to 39 % off, those of grain of 3 pixels under 1 within 9 %, and the
intensity of grain of 3 pixels under 2 pixels up to 146 % off.

What such an error costs is what a render of the fitted parameters looks like next to the sample. The functional test
fits samples on strips of 128 pixels, renders the fit (with its blur, if identified) on another seed, and compares
the two with `compare()` (section 8.8), which counts the statistics (the standard deviations, autocorrelations and
correlations between channels per level, 792 here) that differ by more than its tolerance of 4 standard errors. Two
renders of the same parameters fail about 0.05 of them by chance (the Gaussian tail past 4 standard errors, 6e-5 of
792), and the generator's own parameters on that seed fail none in every case below:

| grain | blur | irregularity | blur read | sizes read | failed statistics, of 792 | residual |
|---|---|---|---|---|---|---|
| 1.5 px | 1 px | 0.3 | 0.97 | 1.07 to 2.09 | 2 | 0.009 |
| 3 px | 1.5 px | 0.3 | 1.47 | 3.01 to 3.49 | 0 | 0.014 |
| 8 px | 0.5 px | 0.3 | – | 7.85 to 8.23 | 2 | 0.018 |
| 1.5 px | 2 px | 0.3 | 2.01 | 1.19 to 3.49 | 1 | 0.015 |
| 3 px | 2 px | 0.3 | 1.97 | 1.24 to 3.23 | 0 | 0.018 |
| 1.5 px | 2.5 px | 0.3 | 2.52 | 1.20 to 3.48 | 0 | 0.018 |
| 1.5 px | 2.5 px | 0.6 | 2.45 | 1.09 to 5.54 | 1 | 0.020 |
| 3 px | 3 px | 0.3 | 2.87 | 1.26 to 6.90 | 0 | 0.024 |
| 1.5 px | 3.5 px | 0.3 | – (ambiguous) | 13.42 to 15.10 | 0 | 0.027 |
| 1.5 px | 3.5 px | 0.6 | – | 13.12 to 15.06 | 0 | 0.034 |

So the renders of the fits fail at most 2 of the 792 statistics, where chance alone gives about 0.05: a small real
departure, from the errors of the sizes and the intensities under a blur comparable to the size, which the test
allows. The test prints the statistics that fail. Those of 1.5 pixels under 1 pixel are the green standard deviation
of the darkest level and of the third, 9 and 8 % low. Those of 8 pixels under 0.5 and of 1.5 pixels under 2 pixels
are blue autocorrelations at lags of 24 to 29 pixels, where the sample's grain has little left. The one of
1.5 pixels under 2.5 pixels at irregularity 0.6 is the blue standard deviation of the darkest level, 28 % low: the
most visible of them, in the shadows' blue grain. A blur past the lookup's top isn't identified, and its grain reads as unblurred grain: grain of 1.5 pixels
under 3.5 pixels as grain of 13.1 to 15.1 pixels, 3.7 to 4.3 times $\sigma$, whose render matches the sample. The
residual grows with the blur, from 0.01 to 0.03, as the fitted shape departs from the blurred one.

### 8.7 What else the fit can't identify

The irregularity can't be identified, since it changes the statistics only near 0 and 2, and there it trades against the
intensity: the fit uses the generator's current value, through the planes of its model. The sign of a size is not
identifiable either. The skew is measured and reported, never fitted. In a channel with a single level other than 0, the
black is fixed (at 0, or at the caller's value), unless the bound on the intensity fits it; in a channel without signal,
the intensity is 0; and a mix can be fixed too, or left out for a generator without one. The field of a channel without
grain is assumed, not measured (section 8.3), and with grain in one channel only, the mix is 0. A generator that can't
render a blur can ask for the fit without one: the blur is then never identified, the sizes are those of the unblurred
fit, and the evidence of a blur is still reported. On real plates, image content adds to the grain, so the sample should
be a flat region with its clean source, or the box-mean high-pass should be used, which also takes away some of the
grain of large sizes. Each frame has its own clean source, so a moving plate can be measured over several frames. Sizes
coarser than 100 sample pixels per noise unit, the end of the lookup, are reported at that end, or beyond it after a
blur refit, and `aboveLimit` says so. Real grain is much finer, so such a size comes from image detail in the sample or
from a clean source that doesn't match it. The three channels share one mix and one un-mixing, so such a sample corrupts
the fit of the other channels too, even where their sizes aren't flagged; its residual is high (about 0.12, against
0.004 to 0.03 on real grain). When any channel has `aboveLimit`, a plug-in should warn and set no parameter from the
fit.

### 8.8 Comparing two grains

A round trip, from a plate to a fit and then to a synthesis, should give an image with the plate's statistics.
`compare()` checks that, statistic by statistic, level by level and channel by channel: the standard deviation, the
autocorrelation along $x$ and $y$ at the lags 1 to 32, the 3 × 3 correlation and the frame correlations. Each
tolerance is the larger of a fixed floor (5 % on the standard deviation, 0.03 on the correlations, 0.05 on the frame
correlations) and four standard errors of the difference. The standard errors come from the effective number of
samples of each side, the pixel count divided by the correlation area, the sum of the squared autocorrelation over
the 2-D lags. [`compare()`](../ofxsGrainFit.cpp#L1967-L2045) takes that area as separable, the product of the sums
along $x$ and along $y$, which is 0.97 to 0.99 times the 2-D sum that `parity/grainstats.py` computes, on this noise
from 1.5 to 12 pixels. A small sample so
gets a wider tolerance, and a real difference still fails: in the functional test, three other seeds pass, and a 10 %
change of the size or of the intensity fails.

## References

- <a id="ref-av1spec"></a>Alliance for Open Media. *AV1 Bitstream & Decoding Process Specification*, the film grain
  synthesis process. https://aomediacodec.github.io/av1-spec/ ↩ [§5](#5-statistical-synthesis-in-the-video-codecs)
- <a id="ref-libaom-noise"></a>Alliance for Open Media. libaom, `aom_dsp/noise_model.c` (noise estimation for film
  grain synthesis). https://aomedia.googlesource.com/aom/+/refs/heads/main/aom_dsp/noise_model.c ↩
  [§8](#8-fitting-a-generator-to-a-sample)
- <a id="ref-ffmpeg-aom"></a>FFmpeg n8.1.4, `libavcodec/aom_film_grain.c`, `ff_aom_apply_film_grain` (line 68).
  https://git.ffmpeg.org/gitweb/ffmpeg.git/blob/n8.1.4:/libavcodec/aom_film_grain.c#l68 ↩
  [§5](#5-statistical-synthesis-in-the-video-codecs)
- <a id="ref-ffmpeg-sei"></a>FFmpeg n8.1.4, `libavcodec/h2645_sei.c`, `decode_film_grain_characteristics` (the film
  grain characteristics message of H.264, HEVC and VVC).
  https://github.com/FFmpeg/FFmpeg/blob/n8.1.4/libavcodec/h2645_sei.c ↩
  [§5](#5-statistical-synthesis-in-the-video-codecs)
- <a id="ref-ffmpeg-h274"></a>FFmpeg n8.1.4, `libavcodec/h274.c`, `ff_h274_apply_film_grain` (line 245).
  https://git.ffmpeg.org/gitweb/ffmpeg.git/blob/n8.1.4:/libavcodec/h274.c#l245 ↩
  [§5](#5-statistical-synthesis-in-the-video-codecs)
- <a id="ref-h274"></a>ITU-T. *Recommendation H.274: Versatile supplemental enhancement information messages for coded
  video bitstreams* (the film grain characteristics SEI). https://www.itu.int/rec/T-REC-H.274 ↩
  [§5](#5-statistical-synthesis-in-the-video-codecs)
- <a id="ref-jones1955"></a>R. C. Jones. "New Method of Describing and Measuring the Granularity of Photographic
  Materials". *Journal of the Optical Society of America* 45(10):799, 1955. https://doi.org/10.1364/JOSA.45.000799 ↩
  [§2](#2-the-wiener-spectrum)
- <a id="ref-keelan2002"></a>B. W. Keelan. *Handbook of Image Quality: Characterization and Prediction*. Marcel
  Dekker, 2002. https://books.google.com/books?id=E45MTZn17gEC&pg=PA12 ↩ [§1](#1-rms-granularity-and-selwyns-law)
- <a id="ref-kodak5219"></a>Kodak. *KODAK VISION3 500T Color Negative Film 5219 / 7219*, technical data (diffuse RMS
  granularity through a 48 µm aperture, "multiply by 1000", and granularity curves against density per layer).
  https://www.kodak.com/content/products-brochures/Film/VISION3_5219_7219_Technical-data.pdf ↩
  [§1](#1-rms-granularity-and-selwyns-law), [§3](#3-grain-against-density-and-density-against-linear-light)
- <a id="ref-newson2017cgf"></a>A. Newson, J. Delon, B. Galerne. "A Stochastic Film Grain Model for
  Resolution-Independent Rendering". *Computer Graphics Forum* 36(8):684–699, 2017.
  https://doi.org/10.1111/cgf.13159 (preprint: https://hal.science/hal-01520260) ↩
  [§4](#4-physical-rendering-the-boolean-model)
- <a id="ref-newson2017ipol"></a>A. Newson, N. Faraj, B. Galerne, J. Delon. "Realistic Film Grain Rendering". *Image
  Processing On Line* 7:165–183, 2017. https://doi.org/10.5201/ipol.2017.192 (demo and code:
  https://www.ipol.im/pub/art/2017/192/) ↩ [§4](#4-physical-rendering-the-boolean-model)
- <a id="ref-norkin2018"></a>A. Norkin, N. Birkbeck. "Film Grain Synthesis for AV1 Video Codec". *2018 Data
  Compression Conference*, pp. 3–12, 2018. https://doi.org/10.1109/DCC.2018.00008 ↩
  [§5](#5-statistical-synthesis-in-the-video-codecs)
- <a id="ref-segrain"></a>openfx-io, `SeExpr/SeGrain.cpp`: the plug-in's description, the hint of its global size
  factor, Size > All, and the preset choice, which resets that factor to 1.
  https://github.com/NatronGitHub/openfx-io/blob/94e1845d2c5e18d02656470d1c67aebf5ada84fb/SeExpr/SeGrain.cpp#L92
  https://github.com/NatronGitHub/openfx-io/blob/94e1845d2c5e18d02656470d1c67aebf5ada84fb/SeExpr/SeGrain.cpp#L227
  https://github.com/NatronGitHub/openfx-io/blob/94e1845d2c5e18d02656470d1c67aebf5ada84fb/SeExpr/SeGrain.cpp#L862 ↩
  [§1](#1-rms-granularity-and-selwyns-law)
- <a id="ref-tian2026"></a>D. Tian, T. N. Pappas. "Efficient Digital Film Grain Simulation". *IEEE Transactions on
  Image Processing* 35:8851–8862, 2026. https://doi.org/10.1109/TIP.2026.3719463 ↩
  [§4](#4-physical-rendering-the-boolean-model)
- <a id="ref-wiki-grain"></a>Wikipedia. "Film grain", sections "RMS granularity" (which cites Keelan 2002 for the
  definition) and "Selwyn granularity" (which cites H. I. Bjelkhagen, *Silver-Halide Recording Materials*, Springer,
  1995, and R. E. Jacobson et al., *The Manual of Photography*, Focal Press, 2000).
  https://en.wikipedia.org/wiki/Film_grain ↩ [§1](#1-rms-granularity-and-selwyns-law)
- <a id="ref-zhang2023"></a>K. Zhang, J. Wang, D. Tian, T. N. Pappas. "Film Grain Rendering and Parameter
  Estimation". *ACM Transactions on Graphics* 42(4):1–14, 2023. https://doi.org/10.1145/3592127 ↩
  [Summary](#summary), [§4](#4-physical-rendering-the-boolean-model), [§8](#8-fitting-a-generator-to-a-sample)
