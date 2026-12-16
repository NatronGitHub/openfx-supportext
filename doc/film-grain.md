# Film grain: its statistics, its models, and fitting a generator to a sample

**TL;DR.** Film grain is measured by its standard deviation per brightness level (the RMS granularity) and by its
power spectrum (the Wiener spectrum). Grain generators built on lattice noise, such as SeGrain and GrainOFX, are a
noise field per channel scaled by an affine function of the level. That makes their statistics a closed-form function
of their parameters, and `ofxsGrainFit.h` inverts that function to fit a generator to a grain sample without any
search over the parameters. On samples of the generator itself, it recovers the sizes within about 3 % on 512 × 512
pixels per level. Measuring such a sample takes about 0.3 s, the generator's noise statistics 0.1 s per channel, and
the fit itself about a millisecond.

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
the intensity and black by a line fit. On samples of the generator, the sizes come back within about 3 % on regions of
512 × 512 pixels per level. On 64 × 64, they come back within 7 % for grain up to 3.3 pixels, and within 23 % for grain
of 20 pixels.

What the fit can't do is as important. The autocorrelation of a gradient noise on a plane dips below 0 past its first
zero, and grain finer than the size whose one-pixel lag reaches that zero, 1.0 to 1.25 pixels for the fBm of
`ofxsNoise.h`, can't be sized: finer sizes give the same lag-1 correlations again. The fit reports such a size
as below the limit, with the softness of the Gaussian blur that has the measured lag-1 correlation. The irregularity
can't be identified, and the skew of real grain can't be reproduced by a symmetric noise. So the fit reports these
rather than inventing values.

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
It is also why a generator's presets hold for one scan resolution only: SeGrain's presets, for example, "are the
correct size for 2K scans", and its global size factor is for other scans ([SeGrain](#ref-segrain)).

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
0.279) and shows its lattice. (These numbers, and the measured ones of sections 6.3, 8.4, 8.5 and 8.7, come from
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
section 6.1, with 1-D lookups only: no search over several parameters at once, and no FFT.

### 8.1 Pipeline

The fit has a measurement stage, which only looks at the sample, and an inversion stage, which also needs the
generator's model, that is, the plane statistics $V_k$ and $\rho_k$ of its noise:

```mermaid
flowchart LR
  S["grain sample, and optionally its clean source"] --> M["measure(): level bins, variances, lag-0 correlations, autocovariances along x and y, skew, frame lags"]
  G["generator: its noise on each channel's plane, mix weights, size convention"] --> P["planeStats(): V and rho of the noise on each plane, in noise units"]
  M --> F["fit()"]
  P --> F
  F --> R["sizes along x and y per channel, mix, intensity, black, residual, skew, below-limit flags and softness"]
```

The sample's statistics come from [`measure()`](../ofxsGrainFit.cpp#L606-L633), the generator's from
[`planeStats()`](../ofxsGrainFit.h#L154-L168) and [`planeStatsOfGrid()`](../ofxsGrainFit.cpp#L635-L686), computed once
per irregularity, seed and frame, and [`fit()`](../ofxsGrainFit.cpp#L864-L917) combines them. All three are in
`ofxsGrainFit.h`, in the namespace `OFX::GrainFit`, with a numpy twin in [`parity/grainfit.py`](../parity/grainfit.py)
that gives the same results within the rounding.

### 8.2 Measurement

`measure()` bins the pixels by their source level, in equal-width bins of the mean of the source's three channels: the
clean source when it is given, otherwise a box mean of the sample over a radius `localMeanRadius`, which also acts as a
high-pass filter on real plates. That box mean must stay within a flat region: across the edge of two levels, it adds
their step to the grain. Pixels that aren't finite are left out (the box mean is that of the finite values), and so are
the pixels at the generator's minimum clamp and the bins of fewer than 64 pixels. Leaving out the clamped pixels cuts
the lower tail of the grain at the levels where the clamp acts, whose standard deviation then comes out low and skew
positive: such levels are best left out of the sample. Per bin, it records the mean level of each channel, the standard
deviation and the skew of each channel, the 3 × 3 correlation at lag 0, the autocovariance of each channel at the pixel
lags 1 to a quarter of the region's smaller side, along $x$ and along $y$, and, when several frames are given, the
correlations at the frame lags. The autocovariance at a lag is the mean product of the pixel pairs at that lag that are
both in the bin, the same quantity as `parity/grainstats.py` measures with a mask.

The plane statistics are measured once per generator setting: `planeStats()` samples the generator's noise on each
channel's plane on a grid of 1024 × 1024 points, $1/16$ of a noise unit apart, and records its variance and its
autocorrelation along $X$ and $Y$ up to 4 noise units, beyond the 2 lattice cells of a gradient noise's support.

### 8.3 Inversion

The inversion runs in five steps, in this order because each one uses the results of the previous ones.

1. **Colour mix** ([`fitMix()`](../ofxsGrainFit.cpp#L710-L723)). The model's lag-0 correlation between channels depends
   only on $\rho$ and the $V_k$: it is a ratio of quadratics in $\rho$. A 1-D lookup over $\rho \in [-1, 0.999]$,
   refined by a parabola, matches it to the measured correlations, pooled over the levels where both channels have
   grain.
2. **Scale per level** ([`unmix()`](../ofxsGrainFit.cpp#L755-L774)). With $\rho$ known, the variance of each mixed
   channel $n_c$ is known, and the measured variance gives $a_c = \sqrt{\mathrm{Var}(r_c) / \mathrm{Var}(n_c)}$ at each
   level.
3. **Un-mixing** ([`channelRho()`](../ofxsGrainFit.cpp#L734-L751) and [`unmix()`](../ofxsGrainFit.cpp#L755-L774)). The
   cross terms vanish, because the fields are independent, so the normalised autocovariance of channel $c$ at lag $d$ is
   $`\sum_k A_{ck}\, \rho_k(d / s_k)`$ with $A_{ck} = M_{ck}^2 V_k$. The channels' autocorrelations are pooled over the
   levels where the channel has grain, each level weighing by its pixels: a level without grain, such as a black area
   with a black of 0, drops out. Inverting the 3 × 3 matrix $A$ gives $\rho_k(d / s_k)$ for each field, along $x$ and
   along $y$.
4. **Sizes** ([`fitLength()`](../ofxsGrainFit.cpp#L778-L804), [`sizeLimits()`](../ofxsGrainFit.cpp#L262-L283)). Each
   $\rho_k$ is a known curve, decreasing from 1 to its first zero, so a 1-D lookup on it, by least squares over the
   lags, gives $s_{x,k}$ and $s_{y,k}$, reported at a render scale of 1. The lookup keeps to the sizes whose one-pixel
   lag falls before the minimum that follows that zero (section 8.5).
5. **Intensity and black** ([`fitLine()`](../ofxsGrainFit.cpp#L835-L861)). A line fit of $a_c$ against the level,
   weighted by the pixel counts, gives $m_c$ and $b_c$. With a single level, the two can't be told apart, and black is
   fixed at 0 unless the caller gives another value.

The fit also reports the residual ([`residual()`](../ofxsGrainFit.cpp#L807-L831)), the RMS difference between the
channels' measured autocorrelations and those of the fitted model, and the measured skew.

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
| 512 × 512 | 1.5 to 3.3 px | 2.7 % | 0.002 | 1.5 % | 0.0014 |
| 512 × 512 | anisotropic, 2 to 12 px | 1.9 % | 0.003 | 1.1 % | 0.002 |
| 512 × 512 | 8, 12 and 20 px | 3.1 % | 0.014 | 3.6 % | 0.008 |
| 128 × 128 | 1.5 to 3.3 px | 2.6 % | 0.005 | 2.5 % | 0.006 |
| 128 × 128 | anisotropic, 2 to 12 px | 5.3 % | 0.015 | 4.5 % | 0.014 |
| 128 × 128 | 8, 12 and 20 px | 11 % | 0.034 | 9.7 % | 0.029 |
| 64 × 64 | 1.5 to 3.3 px | 6.5 % | 0.018 | 5.1 % | 0.009 |
| 64 × 64 | anisotropic, 2 to 12 px | 7.5 % | 0.030 | 15 % | 0.022 |
| 64 × 64 | 8, 12 and 20 px | 23 % | 0.095 | 20 % | 0.051 |

The errors grow with the size relative to the region, because a region of large grain holds few independent samples:
about the pixel count divided by the correlation area, which is about $`0.35\,s^2`$ to $`0.36\,s^2`$ for this noise
from 3.3 to 12 pixels ($`0.49\,s^2`$ at 1.5 pixels). With the C++ library built with optimizations, `measure()` takes
about 300 ms on four strips of 512 × 512 pixels at its default largest lag (128 pixels, a quarter of the side), 170 ms
at a largest lag of 64, 4 ms on four of 128 × 128, and `fit()` about 1 ms; `planeStats()` takes about 0.1 s per plane.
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
| limit, pixels | 1.29 to 1.48 | 1.00 to 1.23 | 1.07 to 1.19 | 1.09 to 1.19 | 1.08 to 1.17 | 1.07 to 1.16 | 1.27 to 1.50 |

On the lattice planes of irregularities 0 and 2, real grain of 1.3 pixels can thus be below the limit. The size
lookup keeps to the sizes above $1 / u_{\min}$, where $u_{\min}$ is the lag of the minimum of that negative lobe, so
that it never jumps to the finer branch.

A size is reported as below the limit when its field's lag-1 correlation is at most 3 standard errors above 0 (the
standard error being $1 / \sqrt{N}$ for $N$ measured pixels), or when the lookup lands below the limit. Its size is
then the limit, and `belowLimit` is set. The fit then also reports a softness: the standard deviation $\sigma$, in
pixels, of a Gaussian blur of white noise whose lag-1 correlation is the measured one. White noise blurred by a
Gaussian of standard deviation $\sigma$ has the covariance of the Gaussian convolved with itself, a Gaussian of
variance $2\sigma^2$, so its autocorrelation and the softness are

```math
\rho(d) = e^{-d^2 / (4 \sigma^2)}, \qquad \sigma = \frac{1}{2 \sqrt{-\ln \rho(1)}} .
```

The softness is not a number (NaN) when $\rho(1) \le 0$. That is the case of grain made by a gradient-noise generator
below its limit, whose lag-1 correlation is negative or within the noise of 0; it is finite for a sample whose lag-1
correlation is positive, such as a scan whose sub-pixel grain the scanner's optics blurred. The functional test checks
the formula, and checks it on white noise blurred by a sampled Gaussian of 1 and 2 pixels, through `measure()`, within
3 %. The formula assumes a continuous Gaussian: for a kernel sampled at the pixels, it is within 3 % from a standard
deviation of 0.7 pixels, and biased low below (by 14 % at 0.5 pixels).

### 8.6 What else the fit can't identify

The irregularity can't be identified, since it changes the statistics only near 0 and 2, and there it trades against
the intensity: the fit uses the generator's current value, through the planes of its model. The sign of a size is not
identifiable either. The skew is measured and reported, never fitted. With a single level, the black is fixed (at 0,
or at the caller's value), and a mix can be fixed too, or left out for a generator without one. On real plates, image
content adds to the grain, so the sample should be a flat region with its clean source, or the box-mean high-pass
should be used, which also takes away some of the grain of large sizes. The clean source is the same for every frame,
so a moving plate needs one region per frame. Sizes coarser than 100 sample pixels per noise unit, the end of the
lookup, are reported as that end.

### 8.7 Comparing two grains

A round trip, from a plate to a fit and then to a synthesis, should give an image with the plate's statistics.
`compare()` checks that, statistic by statistic, level by level and channel by channel: the standard deviation, the
autocorrelation along $x$ and $y$ at the lags 1 to 32, the 3 × 3 correlation and the frame correlations. Each
tolerance is the larger of a fixed floor (5 % on the standard deviation, 0.03 on the correlations, 0.05 on the frame
correlations) and four standard errors of the difference. The standard errors come from the effective number of
samples of each side, the pixel count divided by the correlation area, the sum of the squared autocorrelation over
the 2-D lags. [`compare()`](../ofxsGrainFit.cpp#L950-L1021) takes that area as separable, the product of the sums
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
- <a id="ref-segrain"></a>openfx-io, `SeExpr/SeGrain.cpp`, the plug-in's description and the hint of its global size
  factor.
  https://github.com/NatronGitHub/openfx-io/blob/476bf9d14ea932e41210b44f8d53cccca0fcdb1c/SeExpr/SeGrain.cpp#L215 ↩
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
