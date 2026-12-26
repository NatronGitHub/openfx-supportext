# GPU filters and the Transform3x3 path: the design

## TL;DR

The resampling filters of `ofxsFilter.h` and the Transform3x3 render (Transform, TransformMasked, CornerPin, CornerPinMasked, Reformat and Card3D) get OpenCL and Metal kernels, built on SupportExt's GPU layer. Each kernel runs the CPU's own algorithm, path by path: source positions in float-float arithmetic from matrices that the host computes in double, weights computed in the kernel, short per-pixel sums in float and long sums in float-float. In a microbenchmark of the motion-blur case with Cubic, a sample costs 0.15 to 0.19 ns on an Apple M5 Pro and 0.048 to 0.066 ns on an NVIDIA A10G within the precision rule: 2.4 to 3.1 times under the target per 1920×1080 frame (about 4 ms for a smooth plate, 10 ms for a noisy one) on the A10G, and 3 to 5 % above it on the M5 Pro, before the real kernel's overhead. Plain float arithmetic would be about twice as fast but fails that rule on detailed images; float-float everywhere would cost about twice as much, and is the alternative to this recommendation. Transform3x3's base class holds one `OFX::GPUInstanceDecision`, which derives from declared rules both what the instance tells the host and whether a frame must render on the CPU, so that Rows (compat), the one CPU-only option, never reaches a GPU render.

## Summary

SupportExt resamples images through one header, `ofxsFilter.h`. It has 13 filters, from Impulse to Lanczos6, two clamps (Clamp and Deringing), and five ways of filtering where a transform scales the image down: None (one sample per pixel), Supersampling (a grid of bilinear samples), Exact (the filter widened by the inverse scale), Rows (filtering across the output's rows, then along them) and Feline (probes along the footprint's major axis). A sixth option, Rows (compat), reproduces a reference host's defects. The Transform3x3 code of `ofxsTransform3x3*` drives these filters for six plug-ins of openfx-misc, and adds motion blur and directional blur by averaging up to 1000 transforms with an adaptive number of samples per pixel.

[SupportExt's GPU layer](gpu-layer.md) already provides the kernel dialect, float-float sums that follow the CPU's rules for infinities and NaNs, image fetches, the mask and mix stage, and a C++ build of every kernel that serves as the test reference. This design adds device functions for the filters, a kernel per downscale path that ports its CPU function, source positions computed in float-float, a one-dimensional resampling kernel for the two-pass renders, the motion-blur kernel with the CPU's hash, sample order and variance test, and the per-instance GPU decision.

Precision follows the layer's rule, R12: a GPU result within a relative $10^{-5}$ of the CPU's, with an absolute floor of $10^{-6}$, in the same NaN or infinity class. A microbenchmark of the motion-blur case settles where float-float is needed. Positions must be float-float: in float, 12 to 25 % of the outputs of a detailed 1920×1080 image miss R12, and 76 to 83 % at $x \approx 7600$. The short sums of a per-pixel filter can be float: with float-float positions and float weights and sums, every output of the Cubic case met R12, at half the cost of float-float everywhere. That mixed arithmetic is the recommendation; float-float everywhere is the alternative, and the choice is the maintainer's. Where weights or sums are float, the threshold adds a term proportional to the absolute weighted sum, derived per filter. Where a discrete decision (a supersampling level, a tap count, a motion-blur sample count) is taken per pixel from positions that the two sides round differently, the decision may differ at its boundary; the tests count these decision ties and check each against the CPU function evaluated with the GPU's decision. Decisions that depend only on the transform or on the output row are taken by the host with the CPU's own code, so they never differ.

The per-instance decision lives in Transform3x3's base class. A rule says that Downscale Filtering at Rows (compat) needs the CPU. While that parameter is constant (neither animated nor driven by an expression) at that value, the instance declares "false" for its GPU APIs; otherwise it declares what its descriptor declared, and the render checks its own frame's value and returns `kOfxStatGPURenderFailed` before any GPU work when that frame needs the CPU. The helper is the only writer of those properties, which a check in CI enforces.

The work splits into three pull requests, each first in SupportExt: the per-pixel paths with the instance decision (2 to 2.5 weeks), motion blur (1.5 weeks), and the two-pass renders, directional blur and the plain renders (2.5 to 3.5 weeks); the plug-ins declare GPU support only once the last one lands. The main limits are Exact's cost per pixel at strong downscales, which the render bounds by bands and by splitting the sample loop across launches, and the motion-blur pixels whose sample count differs from the CPU's.

## Introduction

A transform is the most common node in a compositing graph, and with motion blur one of the slowest: each output pixel averages tens to thousands of filtered samples. Measured on the CPU, a motion-blurred Transform of a production project takes 124 to 287 ms per 1920×1080 frame on 8 threads, and a GPU kernel of 4 to 10 ms would make that node 11 to 18 times faster, even for a host that copies images between nodes. The CPU code is careful about correctness (the filters' tails, high dynamic range, infinite and NaN values, downscaling without aliasing), and a user switching a host's GPU preference must see the same image. That is why this design ports algorithms rather than writing GPU approximations, why most of it is about precision, and why it measures the cost of that precision before committing to it.

The article follows the order in which the work builds. [Section 1](#1-requirements) states the requirements, which add to the layer's. [Section 2](#2-what-runs-on-the-gpu) lists what is ported. [Section 3](#3-source-positions-jacobians-and-discrete-decisions) explains how source positions and their derivatives are computed, since every path depends on them. [Section 4](#4-the-filters) covers the filters' weights, sums and clamps, and [Section 5](#5-the-downscale-paths) the five downscale paths. [Section 6](#6-precision-and-thresholds) gathers the precision analysis into one table. [Section 7](#7-cost-measurements-and-limits-per-launch) gives the measured cost, the frame-time estimate and the limits per launch that follow from it. [Section 8](#8-the-transform3x3-path) turns to the Transform3x3 render, motion blur first. [Section 9](#9-the-per-instance-gpu-decision) designs the per-instance decision, [Section 10](#10-tests) the tests, and [Section 11](#11-pull-requests-and-estimates) the pull requests. [Section 12](#12-alternatives-and-limits) ends with the alternatives and the known limits.

This is a separate article rather than a part of the layer's. The layer's article describes a general mechanism used by every later port and is already long; this one describes one consumer of it, with its own precision analysis, cost model and instance logic. The layer's article reserves, in its Section 12, the conventions that Section 3 here fills in, and two additions here (float-float scratch buffers and `sinpi`) update its Sections 3.4 and 4.3 in the pull requests that bring them. Two of its rules change with this design and are updated with it: Metal renders may commit more than one command buffer (its Sections 6.4 and 6.8), and every device must round to nearest (its Section 8.1); the layer's code follows in the first pull request of [Section 11](#11-pull-requests-and-estimates).

Line references are to SupportExt at commit cb6f380 ([SupportExt](#ref-supportext)) unless another repository is named. `F:` stands for [`ofxsFilter.h`](../ofxsFilter.h), `P:` for [`ofxsTransform3x3Processor.h`](../ofxsTransform3x3Processor.h) and `T:` for [`ofxsTransform3x3.cpp`](../ofxsTransform3x3.cpp).

## 1. Requirements

The requirements R1 to R17 of [SupportExt's GPU layer](gpu-layer.md#1-requirements) apply unchanged: float-only kernels with no fast math (R3), deterministic kernels without atomics (R10), the CPU render kept (R11), the precision rule R12, no GPU path for compat options (R15) and the instance "supported" property for CPU-only parameters (R17). This design adds the following ones, which the next sections meet.

| ID | Requirement |
|---|---|
| F1 | Every filter, Clamp and Deringing in the mode of the latest major versions, and every downscale path except Rows (compat) have a GPU path. |
| F2 | Each GPU path computes what its CPU function computes, in the same order where the CPU's rounding is part of the result (float accumulations, float-rounded squares). It never substitutes a different algorithm whose output is only close. |
| F3 | Filter weights are computed in the kernel, never by a texture unit. |
| F4 | Discrete decisions that the CPU takes per transform or per output row are taken by the host, in double, with the CPU's own functions. |
| F5 | Source positions are accurate to about $10^{-8}$ pixel for images up to $2^{20}$ pixels wide. |
| F6 | A launch does a bounded amount of work, in total and per work item, and its scratch memory stays within a budget, so that no device watchdog stops it and no allocation exceeds the device. |
| F7 | The instance's "supported" properties and the render's per-frame fallback derive from the same rules, in one SupportExt object, which is the only writer of those properties. |
| F8 | The CPU output doesn't change. |

F2 is what keeps the comparison meaningful: the GPU may be more accurate than the CPU in places, but it never has a different definition. F8 follows from it: making the CPU's float accumulations double, for example, would change its output, with its own version switch, and is out of scope.

## 2. What runs on the GPU

With the requirements set, this section lists the scope. The filters are those of `FilterEnum` ([F:189-204](../ofxsFilter.h#L189-L204)): Impulse, Box, Bilinear, Cubic, Keys, Simon, Rifman, Mitchell, Parzen, Notch, Lanczos4, Lanczos6 and Sinc4. Their radii are 0 (Impulse, Box), 1 (Bilinear, Cubic), 2 (the six BC cubics from Keys to Notch, Lanczos4 and Sinc4) and 3 (Lanczos6) ([F:1329-1352](../ofxsFilter.h#L1329-L1352)).

| Item | GPU | Why |
|---|---|---|
| 13 filters, per pixel (Downscale Filtering None) | yes | [Section 4](#4-the-filters) |
| Clamp and Deringing, mode `eFilterClampNegative` | yes | the mode of the latest majors ([F:232-297](../ofxsFilter.h#L232-L297)) |
| Clamp, mode `eFilterClampSourceRange` | no | only released older majors use it, and they declare no GPU support |
| Supersampling, Exact, Rows, Feline | yes | [Section 5](#5-the-downscale-paths) |
| Rows (compat) | no | a compat option (R15) |
| Black Outside, Extend Edges | yes | the layer's fetch edges and the CPU's edge rules ([Section 4.3](#43-black-outside-and-the-edges)) |
| Motion blur, directional blur | yes | [Section 8](#8-the-transform3x3-path) |
| Mask, Mix, Invert Mask | yes | the layer's mask and mix stage |
| Draft renders | yes | the render forces Supersampling ([T:518-519](../ofxsTransform3x3.cpp#L518-L519)), which is ported |
| Half-float images, more than one API enabled | no | the layer's rules ([SupportExt's GPU layer, Section 12](gpu-layer.md#12-what-the-layer-provides-for-later-steps-and-what-is-left-out)) |

The draft render is ported because it is a speed setting, not a compat option, and its path is a ported one. Rows (compat) is the only parameter value of the Transform3x3 plug-ins that selects a CPU-only path; it is what the per-instance decision of [Section 9](#9-the-per-instance-gpu-decision) watches.

## 3. Source positions, Jacobians and discrete decisions

Every path starts from the source position of an output pixel's centre and from the derivatives of that position, so this section comes first. On the CPU, `ofxsFilterTransformCentre` ([F:5788-5803](../ofxsFilter.h#L5788-L5803)) maps the centre $(x + 0.5, y + 0.5)$ by the inverse transform $H$, a 3×3 matrix in double, to the homogeneous point $(t_x, t_y, t_z)$, rejects $t_z \le 0$, and divides: $f_x = t_x / t_z$, $f_y = t_y / t_z$. `ofxsFilterHomographyJacobian` ([F:4377-4386](../ofxsFilter.h#L4377-L4386)) gives the derivatives $J$, and `ofxsFilterTransformPixel` ([F:5816-5846](../ofxsFilter.h#L5816-L5846)) zeroes them outside the source bounds.

### 3.1 Positions in float-float

A float has 24 bits, so at $x \approx 8000$ its spacing is about $5 \cdot 10^{-4}$ pixel. The microbenchmark of [Section 7.1](#71-the-microbenchmark) measures what that does: with positions in float, 12 to 25 % of the motion-blurred outputs of a noisy 1920×1080 image miss R12, with relative errors up to $1.4 \cdot 10^{-4}$, and 76 to 83 % at $x \approx 7600$. So positions are float-float, by the two conventions that the layer reserved ([SupportExt's GPU layer, Section 12](gpu-layer.md#12-what-the-layer-provides-for-later-steps-and-what-is-left-out)). For each matrix $H$, the host computes in double the homogeneous image of the centre of the window's first pixel, $`p_0 = H\,(x_1 + 0.5,\ y_1 + 0.5,\ 1)^T`$, and the matrix's first two columns $h_x$ and $h_y$. The image of the centre of the pixel at offset $(i, j)$ from that corner is then

```math
p(i, j) = p_0 + i\, h_x + j\, h_y ,
```

the CPU's value up to the order of its double operations. The host passes $p_0$, $h_x$ and $h_y$ as float-float pairs (`OfxsGPUFF`, a float and the float of its remainder), nine pairs per matrix. The kernel computes each component with the layer's exact products (`ofxsGPUTwoProd`, [Muller et al. 2018](#ref-muller)) and double-word additions (`ofxsGPUFFAdd`); $i$ and $j$ are integers below $2^{24}$, so they are exact floats. It then divides in float-float, by one correction step: $q = t_x^{hi} / t_z^{hi}$, then $`r = t_x - q\, t_z`$ computed with an exact product, then $q + r / t_z^{hi}$. This needs one new helper in `gpu/ofxsGPUDialect.h`, `ofxsGPUFFDiv`; its relative error is a small multiple of $u^2 = 2^{-48}$, where $u = 2^{-24}$ is the float unit roundoff ([Joldes, Muller and Popescu 2017](#ref-joldes) give double-word division algorithms and their bounds). At $x = 10^6$ this is about $10^{-8}$ pixel, which meets F5. The microbenchmark's float-float variants reproduce the double reference within $1.5 \cdot 10^{-7}$ relative on every output.

The test $t_z \le 0$ is made on the float-float $t_z$, whose sign is exact except where $|t_z|$ is within about $2^{-44}$ of the terms it sums, that is on the horizon of a perspective; such pixels are decision ties ([Section 3.3](#33-discrete-decisions)).

### 3.2 Jacobians

The derivatives are needed only to choose and size the downscale filter. For an affine matrix (the last row $`(0, 0, 1)`$), $J$ is the same for every pixel, and the host computes it once per matrix in double, with `ofxsFilterHomographyJacobian`. Under a perspective, the kernel computes it per pixel in float-float from $p(i, j)$ and the matrix's last row, with the CPU's formula; its relative error is again a small multiple of $u^2$, except where the formula itself cancels.

### 3.3 Discrete decisions

Several steps turn a real number into an integer or a branch: the supersampling level of `ofxsFilterSuperLevel` ([F:2678-2685](../ofxsFilter.h#L2678-L2685)), Exact's widths and tap counts ([F:2890-2927](../ofxsFilter.h#L2890-L2927)), Rows' table entries ([F:3542-3546](../ofxsFilter.h#L3542-L3546)), Feline's numbers of probes and Gaussian taps, the integer pixel of a tap, the inside test of Black Outside, and the sample count of motion blur. A decision computed from slightly different inputs differs where the input lies on its boundary. Two rules keep these differences rare and visible.

First, a decision that depends only on the matrix (every decision of an affine transform but the tap pixels) or only on the output row (the row buffer's line, [Section 5.4](#54-rows)) is taken by the host, in double, with the CPU's own function, and passed to the kernel. It is then the CPU's decision, bit for bit (F4).

Second, a decision taken per pixel in the kernel may still differ from the CPU's at its boundary. Such a pixel is a decision tie. The tests of [Section 10](#10-tests) find the ties by recomputing, in the C++ reference build, each pixel's decisions both ways; they count them, bound their number per test image, and compare each tied pixel with the CPU function evaluated at the GPU's positions and derivatives (rounded to double), at the threshold of Section 6. A tie is a pixel where a discontinuity of the CPU algorithm itself lies within the positions' error of the sample, about $10^{-10}$ pixel at $x \approx 8000$, except for motion blur's sample count, whose ties [Section 8.2](#82-motion-blur) treats separately.

## 4. The filters

With positions in hand, this section covers what every path computes at a position: the weights, the weighted sum and the clamps. The per-pixel interpolation of the CPU is `ofxsFilterInterpolate2D` ([F:2231-2381](../ofxsFilter.h#L2231-L2381)): a separable sum of $2R \times 2R$ taps ([F:2170-2182](../ofxsFilter.h#L2170-L2182)) at the addresses of `ofxsFilterTapAddresses` ([F:1968-2009](../ofxsFilter.h#L1968-L2009)), with the weights of `ofxsFilterKernel` ([F:1405-1434](../ofxsFilter.h#L1405-L1434)); Bilinear and Cubic interpolate the rows, then the column, through `ofxsFilterLinearCubic2D` ([F:2031-2060](../ofxsFilter.h#L2031-L2060)).

### 4.1 Weights in the kernel

The GPU computes every weight in the kernel, in float (F3), from the fractional offset $d$ of the position, which it takes from the float-float $f_x$ without loss.

**Impulse, Box, Bilinear and Cubic.** Impulse and Box take one tap, of weight 1. Bilinear and Cubic interpolate between two taps $I_c$ and $I_n$, per row, then along the column (`ofxsFilterLinear` and `ofxsFilterCubic`, [F:1011-1047](../ofxsFilter.h#L1011-L1047)): Bilinear as $`I_c + d\,(I_n - I_c)`$, Cubic as $`I_c + d^2 \left( (-3 I_c + 3 I_n) + d\,(2 I_c - 2 I_n) \right)`$, the two-tap cubic of weights $1 - s$ and $s$ with $s = d^2 (3 - 2 d)$. The kernel evaluates these same expressions, in float, which gives the CPU's NaN where a zero weight meets an infinite tap ([Section 8.2](#82-motion-blur) needs that); a test checks the NaN and infinity class of both expressions for infinite taps at $d = 0$, $0 \lt d \lt 1$ and $d = 1$. Where the float expression overflows and the CPU's double one doesn't, the kernel recomputes it ([Section 4.2](#42-sums-limits-and-the-clamps)).

**The BC cubics** (Keys, Simon, Rifman, Mitchell, Parzen and Notch) are piecewise cubic polynomials with constant coefficients ([F:1074-1133](../ofxsFilter.h#L1074-L1133)), evaluated by Horner's rule.

**The sinc filters** (Lanczos4, Lanczos6 and Sinc4, [F:1486-1541](../ofxsFilter.h#L1486-L1541)) follow the CPU's construction. The CPU mirrors the offset to $e = \min(d, 1 - d)$, so that the taps are at the distances $x = e + m$, $m = R - 1, \ldots, -R$; for Sinc4 it computes $\sin(\pi e)$; for Lanczos it computes the window's $\cos(\pi e / R)$ and $\sin(\pi e / R)$, obtains $\sin(\pi e)$ from them by $R - 1$ rotations by the same angle ([F:1505-1519](../ofxsFilter.h#L1505-L1519)), and each tap's $\sin(\pi x / R)$ from them and the exact constants $\cos(m \pi / R)$ and $\sin(m \pi / R)$ ([F:1436-1472](../ofxsFilter.h#L1436-L1472), [F:1528](../ofxsFilter.h#L1528)); each weight is $R \sin(\pi x) \sin(\pi x / R) / (\pi x)^2$ for Lanczos and $\sin(\pi x) / (\pi x)$ for Sinc4, and the weights are divided by their sum. The kernel does the same in float, the same rotations and constants included, with `cospi` and `sinpi` of $e / R$ (Lanczos) or `sinpi` of $e$ (Sinc4), which OpenCL bounds at 4 ulp ([OpenCL C](#ref-opencl-c), Section 7.4) and Metal at 4 ulp too, in its single-precision table without fast math ([MSL](#ref-msl), Table 8.1). `sinpi` is not among the math functions of the layer's dialect, and C++17 has none: the pull request that brings these filters adds `sinpi` and `cospi` to the dialect's list ([SupportExt's GPU layer, Section 3.4](gpu-layer.md#34-math-functions)), and the C++ reference build defines them as the double sine and cosine of $\pi r$ with $`r = x - 2\,\mathrm{round}(x / 2)`$, which is exact in double, rounded to float, within an ulp.

The error of these float weights is best stated as an absolute bound on the normalized weights, since a weight near a zero crossing of the kernel has a large relative error but a small absolute one. A float emulation of the kernel's computation (the CPU's form above, each operation rounded to float, `sinpi` and `cospi` off by up to 4 ulp in the worst of their sign combinations, the normalizing sum exact and the division rounded once), over 4001 offsets, gives a largest error $\eta$ of $4.2u$ for Lanczos4, $6.1u$ for Lanczos6 and $2.0u$ for Sinc4, with $u = 2^{-24}$; the normalization's own error is included. The BC cubics' Horner evaluation and Bilinear's and Cubic's weights stay below that. Every normalized weight is at most 1 in magnitude, so the threshold uses one absolute bound for every filter, $\eta \le 16u = 2^{-20}$, a margin of 2.6 over Lanczos6 and 3.8 over Lanczos4; the tests measure $\eta$, the largest absolute error of the normalized weights, on each backend and fail above $2^{-20}$. Since the absolute weights sum to at most 1.25 (Lanczos4), 1.54 (Lanczos6) and 2.00 (Sinc4) per axis, this term is not inside R12 in general: for non-negative data it stays inside R12 only where $\sum_k |w_k v_k|$ is not much larger than the result, which a dark line between bright pixels breaks.

### 4.2 Sums, limits and the clamps

The CPU sums in double, and where its sum is NaN, recomputes it with the limit rule `OfxsFilterLimit` ([F:733-822](../ofxsFilter.h#L733-L822), applied through `ofxsFilterWeightedSumLimit`, [F:1143-1156](../ofxsFilter.h#L1143-L1156)): a NaN flag, a coefficient of the infinite taps, and a finite part. The layer's accumulator `OfxsGPUSum` ([SupportExt's GPU layer, Section 8.2](gpu-layer.md#82-sums-of-many-terms)) keeps the three in one pass, with a float-float finite part.

This design uses that accumulator for the long sums only: Exact, Rows' sums across the row, Feline's probes and the Gaussian taps merged into them, where a pass may have tens to hundreds of taps. The short sums of the per-pixel paths (at most $2R = 6$ taps per pass, 36 per sample) are float sums in the CPU's order, which cost about half as much ([Section 7.1](#71-the-microbenchmark)); where a float sum is NaN, the kernel evaluates the sample again with the limit rule, as the CPU does. Where a float evaluation is infinite or NaN although none of the sample's $2R \times 2R$ source taps is infinite or NaN, the float arithmetic overflowed where the CPU's double doesn't: Bilinear between $-3 \cdot 10^{38}$ and $3 \cdot 10^{38}$ at $d = 0.5$ gives $+\infty$ in float and 0 in double, Cubic's $3 I_n$ overflows from about $1.1 \cdot 10^{38}$, and a lobe above 1 or a run of same-sign lobes does the same. The kernel tests each pass's raw float result, before its Deringing clamp, as well as the sample: a row that overflowed to $+\infty$ part-way, while its exact value lies between its two bracketing taps, would otherwise be clamped to a finite bracket and hide the overflow. On that rare branch, it recomputes the whole sample in the CPU's two passes ([F:2170-2182](../ofxsFilter.h#L2170-L2182)), kept scaled so that nothing overflows. Each row goes through the layer's accumulator `OfxsGPUSum` with its weights $w_x$ scaled by an exact $2^{-3}$, since $\sum |w_x| \le 2.00$ (Sinc4) gives the bit of headroom that the layer's scaling rule requires ([SupportExt's GPU layer, Section 8.2](gpu-layer.md#82-sums-of-many-terms)), and its result stays scaled, in float-float. With Deringing, the scaled row is clamped against its two bracketing taps, scaled by the same factor, as the CPU clamps it. The column of scaled rows is summed and clamped the same way, and the result is scaled back once, with the layer's exact-overflow rule, so that it is infinite exactly where the exact value is beyond the float range. The passes must stay separate because the CPU keeps its row results in double: a sinc or BC row whose positive lobes sum to more than 1 (Lanczos4's reach about 1.13) can have an exact result above FLT_MAX that the column's negative lobes bring back into range. Without Deringing, these two passes give the one-sum result of the $(2R)^2$ taps up to rounding, so one form serves both cases. Bilinear and Cubic need the recomputation only for the overflow of their expressions: their weights are convex, so a row's exact result never exceeds its taps. The same holds where the per-pixel interpolation is a part of another path, Supersampling's centre sample and Feline's probes; Exact and Rows use `OfxsGPUSum` throughout and are unaffected. That keeps the CPU's class in every pixel, up to the class ties at the overflow threshold of [Section 6](#6-precision-and-thresholds). The check is one `isfinite` per pass, next to the NaN check, and the test of the source taps runs only on that rare branch; the tests include such taps, with and without Deringing ([Section 10](#10-tests)). A float sum of $n$ terms adds at most about $n u \sum_k |w_k v_k|$ ([Higham 2002](#ref-higham), Chapter 4, the bound of recursive summation), which is the same order as the float weights' term, so float-float sums would buy nothing there. [Section 6](#6-precision-and-thresholds) adds both terms to the threshold.

Clamp and Deringing, in the mode of the latest majors (`eFilterClampNegative`, [F:232-297](../ofxsFilter.h#L232-L297)), are comparisons and a clip at 0, so they add no rounding. Deringing clamps each pass in the CPU's own way: per pixel, in the unscaled two-pass render, in Supersampling's centre sample and in Feline's probes, each 1D interpolation to the two values that bracket the sample (`ofxsFilterClampVal`, [F:682-697](../ofxsFilter.h#L682-L697)); in Exact and Rows, each pass to the range of the values it read, tracked in the tap loop (`ofxsFilterClampToPass`, [F:3164-3171](../ofxsFilter.h#L3164-L3171)). A NaN stays NaN. Clamp sets the render's negative output to 0 before the mask and mix (`ofxsFilterClipNegative`, [F:333-348](../ofxsFilter.h#L333-L348)) and, in Rows, the first pass's results. A clamp is 1-Lipschitz, so a result within the threshold stays within it after clamping.

### 4.3 Black Outside and the edges

Outside the source's bounds, the CPU repeats the edge pixel up to the region of definition and gives black beyond it, and with Black Outside it antialiases the edge of the transformed image (`OfxsFilterEdge` and its functions, [F:6907-6992](../ofxsFilter.h#L6907-L6992)). The layer's fetch already provides the black and nearest edges; the kernel adds the edge's coverage per pixel, with the CPU's formula, from the float-float position. The inside tests of `ofxsFilterTransformPixel` are decisions of [Section 3.3](#33-discrete-decisions).

## 5. The downscale paths

The filters of Section 4 alias where a transform scales the image down, which is what Downscale Filtering addresses (`FilterDownscaleEnum`, [F:121-129](../ofxsFilter.h#L121-L129)). Each option is a different CPU function, and each gets a GPU path that ports it. They are presented from the cheapest, None, to the ones that filter the whole footprint.

### 5.1 None

None is the per-pixel interpolation of Section 4 at every scale. Its device function is the building block of the others, and the one that every motion-blur sample calls.

### 5.2 Supersampling

`ofxsFilterInterpolate2DSuper` ([F:2693-2786](../ofxsFilter.h#L2693-L2786)) averages a grid of $3^{k_x} \times 3^{k_y}$ samples over the pixel's footprint, with levels $k \le 4$ from `ofxsFilterSuperLevel`, so at most 6561: the centre one with the user's filter, the others bilinear ([F:2420-2440](../ofxsFilter.h#L2420-L2440); the centre of the grid is the centre sample, not an extra one). The Box filter instead integrates the source over the footprint's bounding box ([F:2555-2600](../ofxsFilter.h#L2555-L2600)). The CPU accumulates both in float.

The GPU port follows the CPU's order and its float accumulation (F2), with the levels as decisions of Section 3.3. A float-float sum would be closer to the exact mean, but then the comparison would measure the CPU's own float error, which for $N = 6561$ samples may reach $`(N - 1)\, u`$ times the mean of their absolute values ([Higham 2002](#ref-higham)), about $4 \cdot 10^{-4}$, far above R12. Following the same order doesn't make the two sums equal, since the samples differ by a few ulp, so the threshold adds the bound of both float sums, $`2 (N - 1)\, u\, \overline{|s|}`$, and the tests count the pixels that need it.

### 5.3 Exact

`ofxsFilterInterpolate2DPrefilter` ([F:3487-3527](../ofxsFilter.h#L3487-L3527)) widens the filter by the inverse scale along each axis, by a width clamped to $[1, 64]$ ([F:2923-2927](../ofxsFilter.h#L2923-L2927)), and sums a separable set of taps ([F:3108-3131](../ofxsFilter.h#L3108-L3131)): up to $2 \cdot 3 \cdot 64 + 1 = 385$ per axis for Lanczos6, so up to about $1.5 \cdot 10^5$ per pixel. The weights are normalized to a sum of 1 per axis (`OfxsFilterTaps`, [F:2932-2945](../ofxsFilter.h#L2932-L2945)). The sum is `ofxsFilterPrefilterSumOf` ([F:3259-3430](../ofxsFilter.h#L3259-L3430)), in double, row by row, with Deringing's per-row clamp. Impulse and Box are not kernels ([F:219-222](../ofxsFilter.h#L219-L222)), and Exact falls back to Supersampling for them, as on the CPU.

Per pixel, the GPU computes each axis's weights once (2 × 385 at most) and sums the rows with `OfxsGPUSum`, each row clamped as on the CPU, then the column of row results. The layer's two-pass bound applies, with $n$ the total number of taps: for $1.5 \cdot 10^5$ taps, $`n\, 2^{-44} \approx 8.4 \cdot 10^{-9}`$ of $\sum |w v|$.

Where the transform is axis-aligned, the CPU renders Exact in two passes (`OfxsFilterPrefilterSeparable`, [F:7033-7575](../ofxsFilter.h#L7033-L7575)), which agree with the per-pixel render within 2 ulp in its tests. That render is a resampling, not a convolution: each output position of a line has its own taps, start and count, built from $f_x$ and $J$; a rotation by 90° swaps lines and columns; and the intermediate line is in double ([F:7567](../ofxsFilter.h#L7567)). The layer's 1D pass, a convolution with one table of weights and a float intermediate ([SupportExt's GPU layer, Section 9.4](gpu-layer.md#94-the-separable-1d-pass)), doesn't fit. So this design adds a 1D resampling kernel, `ofxsGPUResample1D`: per output position, it computes the CPU's taps in the kernel, sums them with `OfxsGPUSum`, clamps as the CPU does, and writes a float-float intermediate, so that the second pass reads it at the CPU's precision. It turns the cost per pixel from $n_x n_y$ taps into $n_x + n_y$. Feline's aligned footprints use the same kernel ([Section 5.5](#55-feline)).

### 5.4 Rows

`ofxsFilterInterpolate2DRows` ([F:4182-4369](../ofxsFilter.h#L4182-L4369)) filters across the output's row first, along the line that the row traces in the source, then along the row, with weights from a table of 385 entries per filter (`ofxsFilterRowsTable`, [F:3636-3669](../ofxsFilter.h#L3636-L3669)). Without motion blur, the CPU renders Rows through a row buffer (`OfxsFilterRowsRow`, [F:4434-5367](../ofxsFilter.h#L4434-L5367)): each source column's sum across the row is computed once per output row and reused by the next pixels, with the row's line drawn once per row. The row buffer and the per-pixel function, which draws the line from each pixel's position and derivatives, agree within an ulp, except near the horizon of a perspective, where the per-pixel rounding of the line can move a tap to the next table entry and change a few values by up to $6.4 \cdot 10^{-3}$ ([Filtering and transforms in SupportExt](filtering.md), measured there).

So without motion blur the GPU mirrors the row buffer. The host computes each output row's line, in double, with the CPU's code: one computation per row, which holds every decision that the row buffer takes per row (F4). A first kernel computes, for each output row of a band and each source column that the row reads, the column's sum across the row with `OfxsGPUSum`, clamped and clipped as the CPU's first pass, into a scratch buffer of float-float pairs. A second kernel filters along each row from that buffer. The table is uploaded once, each entry the CPU's double split into a float-float pair (`OfxsGPUWeight`). Where the row buffer itself falls back to the per-pixel function (a step along the row wider than 64 source pixels, near the horizon), the GPU does too. With motion blur, the CPU renders Rows per pixel ([Filtering and transforms in SupportExt](filtering.md)), and so does each GPU sample ([Section 8.2](#82-motion-blur)).

The scratch buffer is the band's rows times the source columns per row times the components times 8 bytes: for a 4096-wide source rotated and scaled to 1/4 in RGBA, about 134 KB per output row, so 145 MB for 1080 rows. The bands of [Section 7.3](#73-limits-per-launch-bands-sample-batches-and-the-cost-cap) bound it. Float-float scratch buffers and their fetch are new to the layer, whose scratch buffers are float ([SupportExt's GPU layer, Section 4.3](gpu-layer.md#43-scratch-and-uploaded-buffers)); the pull request that brings them updates that section.

Rows (compat), the same algorithm with the reference host's own roundings ([F:3605-3614](../ofxsFilter.h#L3605-L3614)), is not ported.

### 5.5 Feline

`ofxsFilterInterpolate2DFeline` ([F:6694-6742](../ofxsFilter.h#L6694-L6742)) finds the footprint's ellipse from $J$ (`ofxsFilterFelineFootprint`, [F:6295-6335](../ofxsFilter.h#L6295-L6335)), places up to 16 probes along its major axis, and sums the probes, each the chosen filter's interpolation of the source filtered by a Gaussian, whose parameters come from a Newton iteration ([F:5981-6040](../ofxsFilter.h#L5981-L6040)). Where the footprint is axis-aligned, it is the separable product of per-axis taps, which the CPU renders in two passes through `OfxsFilterPrefilterSeparable`, and the GPU through `ofxsGPUResample1D`. For other affine transforms, the CPU caches the filtered source per tile of 16 × 16 output pixels, in float (`OfxsFilterFelineLazy`, [F:7589-8035](../ofxsFilter.h#L7589-L8035)), which its comments bound to a few ulp of the per-pixel definition.

The GPU computes the definition per pixel, without the cache. The CPU's measurements bound what that costs: the per-pixel render takes 1.2 to 2.1 times the lazy one on anisotropic footprints (745 against 385, in the table's time per pixel, at 45° and 16:1), and is faster than the lazy one on uniform downscales from 1/4 (184 against 206 at 1/4, 1266 against 3431 at 1/16) ([Filtering and transforms in SupportExt](filtering.md), the Feline speed table). So the GPU does at most about twice the CPU's work. The costliest case is Clamp with a kernel that has negative weights, where every probe interpolates its own Gaussian-filtered neighbourhood (`ofxsFilterFelineProbeClamped`, [F:6399-6477](../ofxsFilter.h#L6399-L6477)); [Section 7.2](#72-cost-per-path) lists it. The footprint and the Gaussian are computed by the host per matrix for an affine transform (F4), and by the kernel per pixel in float-float under a perspective, with the probe and tap counts as decisions of Section 3.3.

## 6. Precision and thresholds

Sections 4 and 5 each found the errors of their path; this section gathers them into the thresholds that the tests apply. Every comparison is between a GPU output $g$ and the CPU's output $c$ for the same pixel and channel. The base is R12 with the layer's term for float-float sums ([SupportExt's GPU layer, Section 8.2](gpu-layer.md#82-sums-of-many-terms)):

```math
|g - c| \le \max(10^{-5} |c|, 10^{-6}) + n\, 2^{-44} \sum_k |w_k v_k| + T_{\mathrm{path}} ,
```

where $n$ is the number of taps, $w_k$ and $v_k$ the weights and values, and $T_{\mathrm{path}}$ the path's own term. For one pass of $n$ taps, with float weights (Section 4.1) and, on the per-pixel paths, a float sum (Section 4.2), it is

```math
T_{\mathrm{pass}} = 2^{-20} \sum_k |v_k| + 2 n u \sum_k |w_k v_k| ,
```

the second term only where the sum is float. For two passes, the second pass's values are the first pass's results $r_j$, and each first-pass error carries into the second weighted by $|w_j|$; so $T_{\mathrm{path}}$ is the second pass's $T_{\mathrm{pass}}$ on the $r_j$ plus $\sum_j |w_j|$ times each row's $T_{\mathrm{pass}}$.

| Path | $T_{\mathrm{path}}$ | Origin |
|---|---|---|
| None and every per-pixel sample | two $T_{\mathrm{pass}}$, float sums | float weights, float sums of at most 6 taps per pass |
| Supersampling, Box integral | $`2 (N - 1)\, u\, \overline{\lvert s \rvert}`$ for $N$ samples, plus the centre sample's term | the CPU's and the GPU's float sums |
| Exact, Rows, Feline | two $T_{\mathrm{pass}}$, weight term only | float weights, float-float sums |
| Motion and directional blur | the mean of the samples' terms | [Section 8.2](#82-motion-blur) |

The terms are inside R12 where $\sum_k |w_k v_k|$ is not much larger than $|c|$, as for non-negative weights and data (Bilinear, Cubic, the positive lobes of smooth data): in the microbenchmark's Cubic case, every output met R12 alone. They are outside it in general, which is why they are in $T_{\mathrm{path}}$: a dark line between bright pixels, mixed-sign data, or high dynamic range with cancellation. For 8-bit and 16-bit outputs the rule stays one code value, as in the layer. Each extra term is reported separately: the tests count the samples that pass only because of a term, so that a regression that a term would hide shows as a jump in that count. Decision ties ([Section 3.3](#33-discrete-decisions)) are compared at the same threshold against the CPU function evaluated with the GPU's decision. A result within $T_{\mathrm{path}}$, about $2^{-20} \sum_k |v_k|$, of the float overflow threshold $2^{128} - 2^{103}$ may be finite on one side and infinite on the other: that band is a class tie, counted with the decision ties rather than as a failure, and the tests near FLT_MAX allow for it. The layer's subnormal rule (R13) applies unchanged.

These thresholds follow the project's rule for GPU renders ([Natron maintainer guide, Code (plug-ins)](https://natron.readthedocs.io/en/rb-2.6/maintainers/guidelines.html#code-plug-ins)): GPU against CPU within a relative $10^{-5}$ with an absolute floor of $10^{-6}$, looser only where the plug-in's precision analysis says why, and each extra term above comes from that analysis. The weight term is forced for the sinc filters, since kernels compute in float (R3) and no backend has a float-float `sinpi`. The float-sum term is a choice, made for the factor of about 2 that [Section 7.1](#71-the-microbenchmark) measures, and is of the same order as the weight term: $2 n u = 12u$ for a pass of 6 taps, against $16u$.

## 7. Cost, measurements and limits per launch

The thresholds fix what the kernels must compute; this section measures what that costs, sets the precision choices that the measurement supports, and derives the limits of each launch.

### 7.1 The microbenchmark

The case is the one that the CPU measurements single out: a motion-blurred Transform with Cubic, RGBA float, 1920×1080, which takes 124 ms per frame on 8 CPU threads for a smooth plate and 287 ms for a noisy one, so a GPU kernel of 4 to 10 ms gains 11 to 18 times. The benchmark kernel, written in the layer's dialect and built with the layer's options (OpenCL C 1.2 with correctly rounded division; MSL 3.0 with the safe math mode and precise functions), runs one pixel per work item, in 16 × 8 work-groups, with a fixed number of samples: per sample, the CPU's hash and van der Corput index in integers, a position from one of 1000 matrices (a translation of 20 pixels and a rotation of 2° over the shutter), the Cubic interpolation of 2 × 2 taps in each of 4 channels, and the sums of the samples and of their float-rounded squares. Three variants differ in their arithmetic:

- **float-float**: positions and division, weights, `OfxsGPUSum` per tap and the sums of the samples all in float-float;
- **mixed**: float-float positions and division and float-float sums of the samples; float weights and float tap sums in the CPU's form;
- **float**: everything in float.

Each was compared with a double reference of the CPU's algorithm (positions from $H$ in double, the CPU's Cubic per row then per column in double, each sample rounded to float, sums in double) on three images: a smooth 1920×1080 plate, a noisy one (uniform random values), and a noisy 512×256 window at $x \approx 7600$ of an 8192-wide source. The times are the kernel's on the device (OpenCL profiling events, Metal's GPU start and end times), the median of five runs after a warm-up, measured on 2026-12-26; the Mac was shared with other work at the time.

| Device | Variant | ns per sample | Frame, 13 samples per pixel, smooth–noisy (ms) | Frame, 30 samples, smooth–noisy (ms) | Outputs past R12 |
|---|---|---:|---:|---:|---|
| Apple M5 Pro (Metal) | float-float | 0.31–0.39 | 8.4–10.4 | 22.3–23.3 | none (largest relative error $1.2 \cdot 10^{-7}$) |
| | mixed | 0.15–0.19 | 4.1–5.1 | 10.5 | none ($1.5 \cdot 10^{-7}$) |
| | float | 0.082–0.10 | 2.2 | 5.4–6.4 | smooth: none; noisy: 12–25 %; at $x \approx 7600$: 76–83 % (up to $3.7 \cdot 10^{-4}$) |
| NVIDIA A10G (OpenCL) | float-float | 0.090–0.093 | 2.5 | 5.6 | none |
| | mixed | 0.048–0.066 | 1.3–1.4 | 4.0–4.1 | none |
| | float | 0.026–0.040 | 0.7 | 2.5 | as on Metal |
| PoCL 5, AMD EPYC 7R32, 4 cores (OpenCL CPU device) | float-float | 115–121 | 3200 | 7100–7400 | none |
| | mixed | 57–61 | 1600 | 3500–3700 | none |
| | float | 6–15 | 170–210 | 370–960 | as above |

The frame columns are the full 1920×1080 frame (PoCL's smaller window scaled to it), on the smooth plate, then the noisy one where the two differ; the precision column covers all three images. The cost per sample is the frame time over the samples, so it varies with the sample count too: the A10G's mixed variant costs 0.048 to 0.052 ns per sample at 13 samples and 0.064 to 0.066 ns at 30. Float-float everywhere costs 3.6 to 4.7 times float on the M5 Pro and 2.2 to 3.6 times on the A10G, rather than the 10 to 25 times that an operation count suggests (PoCL, on a CPU, comes closer, at 7 to 20 times): the work that the three variants share, the integer index and the fetches, and the GPUs' latency hiding dilute the float-float arithmetic. The mixed variant costs 1.6 to 2.3 times float. Plain float is not an option: it misses R12 on detailed images, increasingly with the coordinates, and its misses come from its positions, since mixed differs from float only in its positions, its division and its sums of samples, and a float sum of at most 30 samples adds only about $30u \approx 1.8 \cdot 10^{-6}$ relative. Only Cubic was measured, whose weights are non-negative; for the sinc filters, the counts per threshold term of Section 10 are the check, and the first pull request re-runs the benchmark with Lanczos6 on mixed-sign data. PoCL, the OpenCL CPU device of the Linux CI, is a test device, not a production target, and its times only bound the CI's test durations.

### 7.2 Cost per path

The frame time is the per-sample cost times the pixels times the mean number of samples per pixel, $\bar N$. The CPU measurements don't give $\bar N$ for the measured Transform, but they bound it: at least $N_{\min} = 13$, and the noisy plate takes 2.3 times the smooth one's time, which an adaptive sampler spends on samples. The target is per plate: the CPU measurements' estimate of the copies gives about 4 ms for the smooth plate and 10 ms for the noisy one. With $\bar N \approx 13$ for the smooth plate and $\approx 30$ for the noisy one, the cells to compare are the smooth plate at 13 samples and the noisy plate at 30: the mixed variant gives 4.1 and 10.5 ms on the M5 Pro, 3 and 5 % above the target, and 1.3 and 4.1 ms on the A10G, 3.1 and 2.4 times under it; float-float everywhere gives 8.4 and 23.3 ms on the M5 Pro, 2.1 and 2.3 times the target, and meets it on the A10G. The real kernel adds what the benchmark leaves out: the adaptive loop's checks, the limit path and the limit accumulator of [Section 8.2](#82-motion-blur) (one more float-float addition per sample and channel), the edges, and the mask and mix. That overhead is not measured here; the motion-blur pull request measures the real kernel on the same plates, with $\bar N$. So the design recommends the mixed arithmetic of Sections 4 and 6, float-float positions and long sums, float weights and short sums: it is the only variant near the target that passes R12. The choice is the maintainer's: float-float everywhere is the alternative, at about twice the cost on Apple GPUs.

The other paths scale from the same per-tap cost. Supersampling costs up to 6561 bilinear samples per pixel; Exact $(2R)^2$ taps per source pixel read, at any scale (the taps per pixel grow as $1/(s_x s_y)$ for scales $s_x$ and $s_y$, while the output has $s_x s_y$ times the source's pixels), so a whole frame costs about $(2R)^2$ times the source area, up to 36 taps per source pixel for Lanczos6, although one pixel at 1/64 has $1.5 \cdot 10^5$; Rows' two passes cost about $2R$ per source pixel read plus $2R$ per output pixel; Feline at most about twice its CPU per-pixel cost (Section 5.5), and most in its clamped case, with a Gaussian patch per probe. These paths don't pay off on their own for a host that copies images between nodes, but each motion-blur sample may use them.

### 7.3 Limits per launch: bands, sample batches and the cost cap

A launch that runs too long is stopped: Windows resets a GPU that doesn't finish within its timeout, two seconds by default ([TDR](#ref-tdr)), and Metal aborts a command buffer whose execution takes too long (`MTLCommandBufferErrorTimeout`, [Metal headers](#ref-metal-headers)). Three limits keep every launch short (F6), with a target of about 100 ms per launch on the CI's devices, which the first pull request measures and sets per backend. On OpenCL's in-order queue, each launch is what the watchdogs see. On Metal, the watchdog measures a command buffer, so the render commits one command buffer per group of launches that fits the budget, in order on the host's queue, which executes them in order; the layer's convention of one command buffer per render, and its failure rule, change with it: after the first commit, a failure leaves the committed groups running, as on OpenCL, which is harmless since they write only scratch buffers and the render's outputs ([SupportExt's GPU layer, Sections 6.4 and 6.8](gpu-layer.md#64-metal)).

**Bands** bound a launch's total work and memory. The host estimates each band's cost from its own rows (the tap counts that $J$ gives at the band's corners, or per row where the host already has per-row data, as for Rows), rather than from the window's corners, which overestimate near a horizon. It also bounds each band's scratch memory, the Rows buffer of Section 5.4 or the intermediate of `ofxsGPUResample1D`, to a budget of the smaller of 256 MB and an eighth of the device's memory (`CL_DEVICE_GLOBAL_MEM_SIZE`, `recommendedMaxWorkingSetSize`), and each allocation to the device's largest (`CL_DEVICE_MAX_MEM_ALLOC_SIZE`). An allocation that still fails returns `kOfxStatGPUOutOfMemory`. Bands are launched in order on the in-order queue, so the result doesn't depend on the split.

**Sample batches** bound the work of one work item, which bands can't: with Motion Blur 100, a pixel may take $N_{\max} = 4000$ samples of Exact at 1/64 under Lanczos6, about $6 \cdot 10^8$ taps. The motion-blur kernel therefore runs at most $K$ samples per pixel per launch, with $K$ set so that $K$ times the samples' tap count fits the budget, and keeps each pixel's state between launches in a scratch buffer: the float-float sums and sums of squares of each channel, the limit accumulators, the sample number, the target count and the weights' sum. The CPU's checks of the variance happen when the sample number reaches the target, wherever the launches split the loop, so the result is the same as in one launch; a later launch skips the pixels that are done.

**The cost cap** sends to the CPU what one sample alone can't fit: if one sample of one pixel exceeds a launch's budget, the render returns `kOfxStatGPURenderFailed` before any GPU work. At the measured costs, no ported path reaches it (one sample of Exact at 1/64 under Lanczos6, $1.5 \cdot 10^5$ taps, takes milliseconds on one work item), so the cap is a guard for devices much slower than those measured.

**Divergence.** On SIMT hardware, a group of 32 or so work items takes the time of its slowest. The adaptive loop makes neighbouring pixels of a noisy area take different counts, so a noisy plate costs more on the GPU, relative to a smooth one, than the CPU's ratio of 2.3. Two-dimensional work-groups (16 × 8 in the benchmark), whose pixels have correlated counts, limit this; the motion-blur pull request measures it on the noisy plate.

## 8. The Transform3x3 path

With the filters and their costs known, the Transform3x3 render can use them. This section follows its CPU flow and says what each step becomes, starting with motion blur, the case that pays off.

### 8.1 The render flow and the GPU decision

`Transform3x3Plugin::render` ([T:1370-1393](../ofxsTransform3x3.cpp#L1370-L1393)) dispatches on the components and depth, and `setupAndProcess` ([T:361-545](../ofxsTransform3x3.cpp#L361-L545)) reads the parameters at the render's time, gets the inverse transforms (`getRenderInverseTransforms`, [T:241-357](../ofxsTransform3x3.cpp#L241-L357)) and runs the processor. With a nonzero shutter and Motion Blur, it takes 1000 matrices over the shutter (`getInverseTransforms`, [T:1650-1689](../ofxsTransform3x3.cpp#L1650-L1689)), collapsed to one when they are all equal; with Directional Blur and Motion Blur, up to 1000 along the blur, with weights ([T:286-320](../ofxsTransform3x3.cpp#L286-L320)). The processor then chooses a path per window ([P:1161-1181](../ofxsTransform3x3Processor.h#L1161-L1181)): a pixel copy, the two-pass separable render, the aligned Rows render, the prefiltered two-pass render, the general row render, or the motion-blur render.

The GPU render keeps all of this host code: the matrices are computed by the same functions, in double, and only the processor's work moves to the device. The first call of `render` is the instance decision's check ([Section 9.3](#93-the-render-check)); with an API, the render builds a `GPURender` and calls the processor's GPU entry point, which picks the GPU path as the CPU's processor picks its own. The CPU's alternative renders of one window agree within a few ulp (`functional_transform3x3_paths` checks this), so the GPU need not copy the CPU's choice, except for Rows ([Section 5.4](#54-rows)). The pass-through at the identity ([T:450-456](../ofxsTransform3x3.cpp#L450-L456)) stays a copy.

The matrices go into a read-only global buffer, as the layer requires for variable-length data ([SupportExt's GPU layer, Section 4.1](gpu-layer.md#41-parameter-blocks-and-tables)): 1000 matrices of nine float-float pairs take 72,000 bytes, more than the 64 KB that OpenCL guarantees for a constant buffer ([OpenCL API](#ref-opencl-api), `CL_DEVICE_MAX_CONSTANT_BUFFER_SIZE`). Each entry also carries what the CPU computes once per matrix for the samples: with Black Outside, the edge cut of the transform (`transform3x3EdgeCutOf`, [P:284-299](../ofxsTransform3x3Processor.h#L284-L299)), and for an affine transform, the Jacobian and the decisions of Section 3.3.

### 8.2 Motion blur

`renderRowsMotionBlur` ([P:1467-1648](../ofxsTransform3x3Processor.h#L1467-L1648)) renders each pixel by adaptive Monte Carlo sampling of the shutter. The diagram shows the loop, which the GPU kernel runs per pixel as written, split into batches across launches where Section 7.3 requires.

```mermaid
flowchart TD
    A["seed0 = hash(hash(x + c) + y)"] --> B["sample k: matrix t from seed, then seed + 1"]
    B --> C["filtered sample of matrix t, rounded to float"]
    C --> D["accumulate the sample and its float-rounded square"]
    D --> E{"k + 1 reached the target count?"}
    E -- no --> B
    E -- yes --> F["mean and variance; target = var / e², capped"]
    F --> G{"target above the count reached?"}
    G -- yes --> B
    G -- no --> H{"mean is NaN?"}
    H -- yes --> I["the limit sum of the same samples"]
    H -- no --> J["output the mean"]
    I --> J
```

The constants are those of [P:44-47](../ofxsTransform3x3Processor.h#L44-L47), with $m$ the Motion Blur parameter (0 to 100) and $V$ the depth's maximum value: at most $N_{\max} = \lfloor 40 m \rfloor$ samples, at least $N_{\min} = \max(13, \lfloor N_{\max} / 3 \rfloor)$, and a target error $e = m V / 1000$. The seed is a 32-bit integer hash of the pixel ([P:1651-1660](../ofxsTransform3x3Processor.h#L1651-L1660)) whose constant $`c = \lfloor 65536\, m \rfloor`$ the host computes from the double $m$, as the CPU truncates it. Each sample's matrix comes from the base-2 van der Corput value of its seed, the seed's bits reversed times $2^{-32}$ ([P:221-231](../ofxsTransform3x3Processor.h#L221-L231)): for the first $N_{\min}$ samples, the stratified index $`\lfloor (k + v)\, N / N_{\min} \rfloor`$ for the sample number $k$, the van der Corput value $v$ and the $N$ matrices; then $\lfloor v N \rfloor$. After each batch, each channel's variance, unbiased (or, with weights, biased), gives a target count $\mathrm{var} / e^2$, capped at $N_{\max}$, compared in double before it is converted, and raised only while the count is below $N_{\max}$. With weights, the mean and variance are updated only while the weights' sum is positive ([P:1592-1617](../ofxsTransform3x3Processor.h#L1592-L1617)).

**The index is exact.** The CPU computes it in double, but exactly: with $`v = r\, 2^{-32}`$ for the reversed seed $r$, the product $`(k\, 2^{32} + r)\, N`$ is below $1333 \cdot 2^{32} \cdot 1000 \lt 2^{53}$, so exact in double; the quotient by $N_{\min} 2^{32}$ is either an integer or at least $1 / (N_{\min} 2^{32})$ from the next one, more than half an ulp of a value below 1000, so its single rounding never crosses an integer; and after $N_{\min}$, $r N$ is exact. The kernel computes the same floor in integers, with the dialect's 64-bit integer type (`OFXS_GPU_INT64`), and gets the CPU's index for every sample.

**The samples and their squares follow the CPU's roundings.** The CPU rounds each sample to float (`tmpPix`), adds it to a double sum, and adds its square, a product of two floats rounded to float before the double addition ([P:1552-1561](../ofxsTransform3x3Processor.h#L1552-L1561)); with weights, it multiplies the float-rounded square by the double weight. That rounding of the squares is part of the result, since the variance sets the sample count: with a mean $\mu$, each square carries an error up to $u \mu^2$, so the CPU's variance carries noise of about $u \mu^2$, which raises its target above $N_{\min}$ once $\mu$ exceeds about $1.5 \cdot 10^4 e$ (15 at Motion Blur 1 for float images). Exact squares would make high-dynamic-range regions take $N_{\min}$ samples on the GPU where the CPU takes up to $N_{\max}$. So the kernel squares each float sample in float, as the high part of `ofxsGPUTwoProd` (the rounded product, safe from contraction), and adds it to a float-float sum, which stands in for the CPU's double sum: the two sums differ by at most about $`n\, 2^{-48} \sum s^2`$, about $1.4 \cdot 10^{-11}$ relative at $n = 4000$, far below the samples' own difference of about $10^{-7}$. The microbenchmark's kernels already do this. The kernel computes the mean, the variance and the target count in float-float too, with `ofxsGPUFFDiv` for the quotients and $e^2$ (the CPU's `maxErr2`) computed by the host in double and passed as a float-float pair; it compares the target with the count and with $N_{\max}$, and truncates it, on the float-float value. The error of these steps, a few $u^2 \mu^2$, is far below the float squares' noise $u \mu^2$, so it adds nothing visible to the ties below.

**The samples' NaN class follows `_sampleRow`.** For Bilinear and Cubic, the CPU's samples omit the limit test of the per-pixel render ([P:490-492](../ofxsTransform3x3Processor.h#L490-L492)), so a sample is NaN where a zero weight meets an infinite tap, although its limit is finite; that NaN makes the variance NaN, which keeps the count. Where the mean ends NaN, the CPU replays the same samples through the limit-aware interpolation and sums their limits ([P:1622-1641](../ofxsTransform3x3Processor.h#L1622-L1641)). The kernel computes the plain sample in the CPU's form (Section 4.1), with the overflow recomputation of Section 4.2, so a sample is NaN or infinite where the CPU's is (up to the class ties at the overflow threshold of Section 6), and its count is the CPU's. Every sample also goes into a limit accumulator per channel (`OfxsGPUSum`), weighted as on the CPU: the plain sample, or, where the plain sample is NaN, the limit-aware one. The accumulator takes every sample, as the CPU's replay does, because the main case of a NaN mean has no NaN sample: $+\infty$ and $-\infty$ samples, or an infinite sample of weight 0, make the mean NaN, and the result comes from the limits of those infinite samples. Where the mean ends NaN, the output is the accumulator's result over the weights' sum or the count, as on the CPU, without a replay.

**Sample-count ties.** The GPU's samples differ from the CPU's by their threshold, about $\delta \approx 10^{-7}$ relative in the microbenchmark, so each check's target $\mathrm{var}/e^2$ moves by about

```math
\Delta n \approx \frac{2 \delta \mu \sqrt{n}}{e}
```

for a channel of mean $\mu$ and standard deviation about $e \sqrt{n}$, and the count differs from the CPU's where the target falls within $\Delta n$ of an integer. These are estimates, not measurements. At Motion Blur 1 ($e = 10^{-3}$ for float images), $\mu = 0.5$ and $n = 20$, $\Delta n \approx 5 \cdot 10^{-4}$ per channel and check, so a few pixels in a thousand once four channels and a few checks count; at Motion Blur 10, ten times fewer; at $\mu = 100$, $\Delta n$ is 200 times larger and many pixels differ. The effect of one sample more or fewer on the mean is about $e / \sqrt{n}$ in absolute value: above R12 for values near 1 (about $2 \cdot 10^{-4}$ at Motion Blur 1), below it for high-dynamic-range values, whose relative change is $e / (\mu \sqrt{n})$. The tests therefore compare each pixel as follows. The C++ reference build reports its sample count per pixel; where it equals the CPU's, the outputs must agree within the samples' threshold, averaged; where it differs, the test recomputes the CPU's mean over the GPU's count (the samples are deterministic, since the seeds are) and compares with that. The motion-blur pull request measures the tied pixels at Motion Blur 1, 10 and 100, on images of low and high dynamic range, and sets each case's bound just above the measurement.

**Rows under motion blur** is per pixel on the CPU: each sample calls `ofxsFilterInterpolate2DRows`, which draws the line from the sample's position and derivatives ([P:1528](../ofxsTransform3x3Processor.h#L1528)). The kernel does the same, per pixel and per sample, with the line's boundary cases as decision ties; a table of lines per matrix and row would be the row buffer's construction, and would reproduce the $6.4 \cdot 10^{-3}$ difference of Section 5.4 instead of the CPU's output.

### 8.3 Directional blur

Directional blur uses the same loop with a weight per matrix, $(1 - \lvert a \rvert / a_{\mathrm{to}})^{f}$ for the amount $a$ of the matrix, the Amount $a_{\mathrm{to}}$ and the fading $f$, or 1 without fading ([T:314-320](../ofxsTransform3x3.cpp#L314-L320)), and the weighted, biased variance. The host computes the weights in double and uploads them as float-float pairs next to the matrices; the kernel weights its sums with them, the squares rounded to float before the weight as on the CPU. It is the same kernel as motion blur, with the weighted branch.

### 8.4 The plain filters

Without blur, one matrix is rendered with the paths of Sections 4 and 5: the per-pixel kernel, `ofxsGPUResample1D` twice for an axis-aligned transform (Exact, aligned Feline, and the unscaled two-pass render), and the Rows kernels. A translation by whole pixels is a copy, as on the CPU. The mask and mix stage is the layer's `ofxsGPUMaskMixPix`; Transform3x3 has no premultiplication step. Clamp's clip of the output comes before the mask and mix, as on the CPU.

### 8.5 The six plug-ins

The plug-ins call the base class, so they need little of their own. Transform (major 2), TransformMasked, CornerPin (major 2) and CornerPinMasked use every option. Reformat (major 3) has no motion blur and offers only Exact and Supersampling, so it never needs the CPU. Card3D (major 2) computes its matrices from its cameras and clip formats on the host, as now. When a host folds a chain of transforms into one (the `OFX_EXTENSIONS_NUKE` transform extension), the folded matrix is computed on the host in double, as now. The instance decision lives in `Transform3x3Plugin` ([Section 9.2](#92-gpuinstancedecision-in-the-base-class)), which already fetches the parameters and whose `changedParam` every subclass must call ([ofxsTransform3x3.h:141-142](../ofxsTransform3x3.h#L141-L142)); so each plug-in adds only `ofxsGPUDescribe` in its latest major's describe.

## 9. The per-instance GPU decision

The render of Section 8.1 needs to know, before any GPU work, whether a frame needs the CPU; the host needs to know, before it asks for a GPU render, whether the instance can do one. This section designs the one object that answers both.

### 9.1 What OFX says, and what hosts do

The OpenCL and Metal "supported" properties exist on descriptors and on instances. OFX says, for each of them, "An instance inherits the value set on the plug-in descriptor until the plug-in sets this property on the instance; a host must not substitute its own default at the instance level" ([OFX GPU](#ref-ofx-gpu), `kOfxImageEffectPropOpenCLRenderSupported` and `kOfxImageEffectPropMetalRenderSupported`). The OpenGL property adds that a v1.4 host expects "that the plug-in can during instance change switch from true to false and false to true". When a GPU render fails, "the host should retry the render with OpenGL rendering disabled"; OpenCL and Metal renders return the same status, `kOfxStatGPURenderFailed`, and [SupportExt's GPU layer](gpu-layer.md#7-errors-and-fallback) relies on hosts doing the same for them. A host of OFX 1.4 or 1.5.1 may ignore an instance's write or keep the descriptor's value, which is one reason why the render's own check is mandatory.

The Support library of the NatronGitHub fork has instance setters for these properties ([OFX fork, instance setters](#ref-ofx-fork-627)): `setSupportsOpenCLRender`, `setSupportsOpenCLImagesRender`, `setSupportsMetalRender` (next to the existing `setSupportsMetalTextureRender`), `setSupportsCudaRender` and `setSupportsCudaStream`, which don't throw on a host that doesn't know the property. HostSupport and Natron 2.6 enable an API when either of its two modes is "true": OpenCL buffers or images, Metal buffers or textures (`bufferApiSupport`, `Engine/GPURender.cpp`, lines 93-123, [Natron](#ref-natron)). So turning an API off sets both of its modes, as the setters' documentation says.

Whether a parameter varies is given by `kOfxParamPropIsAnimating`, "Set by a host on a parameter instance to indicate if the parameter has a non-constant value set on it. This can be as a consequence of animation or of scripting modifying the value, or of a parameter being connected to an expression in the host" ([OFX param](#ref-ofx-param)). The Support library reads it with `ValueParam::getIsAnimating()` ([OFX fork](#ref-ofx-fork)). Natron 2.6 answers it from a get hook, true where the parameter, or the parameter it is linked to, has an expression or keyframes ([Natron](#ref-natron), `isAnimatingForOfx`).

Natron 2.6 reads an instance's GPU support at every render: the render asks the node for its GPU levels (`Engine/EffectInstanceRenderRoI.cpp`, line 1450), which reads the instance's property set each time (`OfxEffectInstance::supportsGPURender`, `Engine/OfxEffectInstance.cpp`, lines 3672-3678, "the instance's properties, which kOfxActionInstanceChanged may change"), after the descriptor's support. It calls `changedParam` when a parameter changes, its animation and expressions included: setting a keyframe reaches `evaluateValueChange` and the instance-changed action (`Engine/KnobImpl.h`, about line 1375); so do setting an expression from the interface (`Gui/KnobUndoCommand.cpp`, line 968), changing one from Python outside a project load (`Engine/PyParameter.cpp`, lines 928-935), and removing an animation (`Engine/Knob.cpp`, line 1888). A project load sets expressions without reporting a change (`KnobHelper::setExpressionInternal`, `Engine/Knob.cpp`, lines 4100-4185), so after a load a property can be stale until the next change ([Natron](#ref-natron)). One reference host is known not to call `changedParam` when a linked animation changes ([T:90-94](../ofxsTransform3x3.cpp#L90-L94)). The design below is correct whatever the host reports.

### 9.2 `GPUInstanceDecision`, in the base class

One object per instance, a member of `Transform3x3Plugin` built in its constructor, holds the decision (`ofxsGPUDecision.h`, in the component `GPU_DECISION`, which needs no GPU backend, so that `TRANSFORM3X3` depends on it without the layer's backends). It reads the instance's inherited "supported" properties once, before it writes any: that is what the plug-in's describe declared, filtered by the environment variable, so the APIs never need to be passed, and a plug-in whose describe declared none (GodRays and TestPosition, which also derive from the base class, or an older major) never declares any. It is then given its rules, each a parameter and the values that need the CPU, combined by "or". There is no predicate function: the object reads its own parameters, so a rule can't read anything else.

```cpp
namespace OFX {
class GPUInstanceDecision
{
public:
    /// Reads the instance's inherited OpenCL, Metal and CUDA "supported" properties: the APIs it may declare
    explicit GPUInstanceDecision(ImageEffect& effect);
    /// The CPU is needed where param has one of these options
    void cpuWhen(ChoiceParam& param, std::initializer_list<int> options);
    /// The instance properties, from the rules (end of the constructor, and changedParam)
    void update(double time);
    /// update(args.time) if name is the name of a rule's parameter
    void changedParam(const InstanceChangedArgs& args, const std::string& name);
    /// The render's check, its first call: nothing for a CPU render; throws kOfxStatGPURenderFailed for a GPU render
    /// whose API the instance doesn't declare, or at a time that needs the CPU (Section 9.3)
    void checkRender(const RenderArguments& args) const;
    /// Whether time needs the CPU, by the rules (the render's check and the tests)
    bool needsCPU(double time) const;
};
} // namespace OFX
```

Transform3x3 uses it in three places:

```cpp
// Transform3x3Plugin::Transform3x3Plugin, after fetching the parameters
if (_downscale && (_downscaleOptions == eFilterDownscaleSetAll)) {
    _gpu.cpuWhen(*_downscale, { eFilterDownscaleRowsCompat }); // its index in the set of all the options
}
_gpu.update(0.);

// Transform3x3Plugin::changedParam
_gpu.changedParam(args, paramName);

// Transform3x3Plugin::render, first line
_gpu.checkRender(args);
```

Only Choice rules exist, since that is all the planned uses need; Boolean and Double rules come with the first plug-in that needs them.

`update(time)` sets the instance properties. A rule's parameter counts as varying if `getIsAnimating()` is true, if it has keyframes (`getNumKeys()`, which every host's parameter suite provides), or if the host doesn't know the property: the decision is then conservative. If no rule's parameter varies and a rule matches (the parameters are constant, so the time doesn't matter: `update` is given the time of the change, or 0 in the constructor), the instance declares "false" for every API it may declare, in both of its modes (OpenCL buffers and images, Metal buffers and textures); otherwise it declares each mode again as the descriptor did: `ofxsGPUDescribe` declares the buffer modes only. `changedParam` calls `update` for a rule's parameter, for any reason of the change, and ignores the others.

Every read is non-throwing, so that the plug-in keeps working on an OFX 1.4 host. The inherited GPU properties are read with the Support library's non-throwing `propGetString`; a property that the host lacks gives no API, so nothing is written and the plug-in renders on the CPU. `getIsAnimating()` throws `OFX::Exception::PropertyUnknownToHost` on a host without `kOfxParamPropIsAnimating` (`ValueParam::getIsAnimating`, [OFX fork](#ref-ofx-fork)); the decision catches it and counts the parameter as varying.

A stale property can't produce a wrong image. A stale "false", after a load or on a host that doesn't report a change, makes the host render on the CPU, which is correct and only slower, until the next change; a stale "true" leads to a GPU render that the render check turns into a CPU render. The property is a hint that saves failed attempts, and the render check is the guarantee.

### 9.3 The render check

`checkRender(args)` is the first call of the render. It does nothing for a CPU render. For a GPU render, it throws `kOfxStatGPURenderFailed` if the instance's descriptor didn't declare the API that the arguments enable (an OpenCL render where either OpenCL mode is declared, a Metal buffer or texture render where that mode is, a CUDA render where CUDA is), or if a rule matches at `args.time`, before any image is fetched or any GPU buffer allocated. The GPU entry point then takes the API from the arguments with `ofxsGPUApiFromArgs`; the check itself needs no backend, so a build without the component `GPU` refuses every GPU render too. The CPU's `setupAndProcess` reads Downscale Filtering at the render's time only, not across the shutter ([T:518-519](../ofxsTransform3x3.cpp#L518-L519)), so the rules at `args.time` decide exactly what the CPU would render. A draft render forces Supersampling, which the GPU could render even at a Rows (compat) frame; the check still sends that frame to the CPU, which is correct, and rare enough not to deserve a special case. The same rules serve both decisions, so they can't diverge. The GPU entry point may still return `kOfxStatGPURenderFailed` before any GPU work for reasons that are not parameters, such as the cost cap of Section 7.3.

### 9.4 One writer of the properties

Plug-ins never write the "supported" properties. `ofxsGPUDescribe` writes the descriptor's; `GPUInstanceDecision` writes the instance's, through the Support library's instance setters, for the plug-ins whose CPU-only paths are Choice options, such as Transform3x3's. `ofxsGPUSetInstanceSupport` ([SupportExt's GPU layer, Section 6.1](gpu-layer.md#61-the-interface)) stays for the plug-ins whose GPU paths depend on more than a Choice parameter, such as openfx-misc's Blur, whose version 5 decides from its filter, its orders, its boundary and its source's components; a plug-in uses one or the other, never both. SupportExt needs the openfx commit that brings the setters, which CONTRIBUTING.md lists. Two checks enforce the rule. A CMake test of SupportExt, `functional_gpu_one_writer`, scans its sources, the tests and the openfx submodule left out, for the setters (`setSupportsOpenCLRender`, `setSupportsOpenCLImagesRender`, `setSupportsOpenCLBuffersRender`, `setSupportsMetalRender`, `setSupportsMetalTextureRender`, `setSupportsCudaRender`, `setSupportsCudaStream`) and the property names, and fails on any use outside the layer's `ofxsGPU.h` and `ofxsGPU.cpp` and the decision's `ofxsGPUDecision.h` and `ofxsGPUDecision.cpp`. The same scan (`tests/cmake/functional/gpu_one_writer.cmake`) runs over openfx-misc in the CI job of SupportExt that already checks it out to build it, and can run in the CI of each plug-in repository that adopts the GPU layer. Review rejects any other way of writing the properties.

### 9.5 Tests of the decision

The tests run on SupportExt's mock host (`tests/cmake/common/MockHost.h`), which keeps parameters with keys and rates, and properties that a test sets, `kOfxParamPropIsAnimating` and the GPU "supported" properties among them. In `functional_gpu_decision`, a small test effect has one Choice parameter and one rule; `functional_transform3x3_roi` checks the rule of Transform3x3 on Rows (compat). The cases are:

- the parameter constant on the rule's option: the instance properties are "false", OpenCL images and Metal textures included; on another option, "true"; changes back and forth through `changedParam` follow;
- the parameter with keys that reach the rule's option at some times, and the same parameter constant but with `kOfxParamPropIsAnimating` set, as for an expression: the properties stay "true"; a GPU render at a matching time throws `kOfxStatGPURenderFailed`, and at the other times passes the check;
- a host that doesn't know `kOfxParamPropIsAnimating`, with the parameter constant on the rule's option and no keys: nothing throws, the properties stay "true", and a GPU render at that time throws `kOfxStatGPURenderFailed`;
- a descriptor that declared no GPU API, and a host without the GPU properties: the instance never declares one, and the host without the properties gets no write;
- a GPU render of an API that the descriptor didn't declare is refused, a Metal texture render where only Metal buffers are declared among them, and an OpenCL render passes where only OpenCL images are declared.

Two errors need no test, since they can't be written: a rule takes its parameter by reference, so it can't be null, and reading a parameter that no rule registered is impossible, since the rules are the only code that reads parameters.

## 10. Tests

The decision's tests close the instance logic; this section covers the numerical ones, which follow the layer's plan ([SupportExt's GPU layer, Section 11](gpu-layer.md#11-test-plan)). There are three levels.

The C++ reference build of the new kernels runs against the CPU functions on every platform, with no GPU, in `functional_gpu_reference`. It covers each filter on each path, with and without Deringing and Clamp, Black Outside and Extend Edges, 1 to 4 components, every depth; transforms that are identities, translations by whole and half pixels, rotations, scales from 4 down to 1/64 and anisotropic, and perspectives up to their horizon; positions up to $2^{20}$; data that are smooth, steps, high dynamic range, mixed sign, near FLT_MAX (taps of opposite signs near FLT_MAX among them, whose float evaluation overflows and whose recomputation must give the CPU's finite value, a sinc row whose exact result exceeds FLT_MAX while the sample is finite, and, with Deringing on, a row whose float partial sum overflows while its exact value lies between its bracketing taps, Section 4.2), ±∞ and NaN. Every comparison applies Section 6's threshold, and the report gives, per path, the count of samples that needed each extra term, and the count of decision ties.

The same tests run on the devices: PoCL in the Linux CI (the OpenCL CPU device), Metal on the macOS runner and on a Mac with a GPU, and OpenCL on an NVIDIA GPU on ec2. The device results are compared with the C++ reference build of the same kernels, at R12 plus the weight term of Section 6 counted twice (the device's `sinpi` and the reference's differ by up to their two bounds), and with the CPU functions, at Section 6's thresholds. Each device's weight error $\eta$, the largest absolute error of its normalized weights, is measured on its own, and the test fails above $2^{-20}$. The device tests also check that the device rounds to nearest, which the error-free transformations assume ([SupportExt's GPU layer, Section 8.1](gpu-layer.md#81-float-arithmetic-on-every-device)).

For Transform3x3, `functional_transform3x3_paths` gains a GPU case per path, and motion blur gets the test that it lacks today: the per-pixel sample count and the mean of the CPU, recorded by an instrumented build of the C++ reference, compared with the GPU's as [Section 8.2](#82-motion-blur) describes, at Motion Blur 1, 10 and 100, on low and high dynamic range, with and without directional blur, and with batches split across launches against one launch. The first pull request also re-runs the microbenchmark of Section 7.1 with the real device functions, on the three devices, with Cubic and with Lanczos6 on mixed-sign data, and reports its numbers. Tests that render through Natron belong to the Natron-Tests repository, where the project keeps every test that runs Natron; they follow once the plug-ins adopt the kernels.

## 11. Pull requests and estimates

The tests of Section 10 are written with the code they test, so each pull request carries its own. The order brings motion blur's device functions first, since motion blur is what pays off and its samples need only the per-pixel paths.

| Pull request | Content | Estimate |
|---|---|---|
| S3a: per-pixel paths and the instance decision | `ofxsGPUFFDiv`, the positions, `sinpi` and `cospi` in the dialect, the 13 filters; the per-pixel paths (None, Supersampling with Box, Exact, Rows and Feline per pixel); the edges; the bands and the cost cap; `GPUInstanceDecision` with the instance setters, its tests and its CI check; the reference and device tests; in the layer, the `CL_FP_ROUND_TO_NEAREST` device check, the rounding-mode device test and Metal's command buffer per group of launches; the microbenchmark re-run | 2 to 2.5 weeks |
| S4a: motion blur | the Transform3x3 GPU entry point, the matrix table, the motion-blur kernel with its batches and limit accumulators, the sample-count tests | 1.5 weeks |
| S3b/S4b: two-pass renders, directional blur and plain renders | `ofxsGPUResample1D` (Exact and aligned Feline), Rows' row-buffer kernels and their float-float scratch, directional blur, the one-matrix renders of Section 8.4, Reformat; the layer's Sections 4.3 and 9.4 updated | 2.5 to 3.5 weeks |

Together that is 6 to 7.5 weeks. The estimate assumes about 2000 lines of the CPU's numerics to port (the Rows row buffer alone is 930 lines), a reference build that recomputes every decision both ways, three device targets, and review rounds like the layer's. Each pull request is in SupportExt. The plug-ins declare GPU support only once the last one lands, with one submodule bump in openfx-misc that adds `ofxsGPUDescribe` to the six plug-ins' latest majors, so that no plug-in ever declares support for a path that has no GPU kernel yet.

## 12. Alternatives and limits

The last section records what was considered and not chosen, and what the design leaves open.

**Float everywhere.** Twice as fast as the mixed arithmetic in the microbenchmark, but its positions miss R12 on 12 to 83 % of the outputs of detailed images, increasingly with the coordinates. It would need an exception to R12 for every transform.

**Float-float everywhere.** One threshold term fewer, at twice the cost of the mixed arithmetic: 8.4 to 23.3 ms per frame on the M5 Pro, 2.1 to 2.3 times the target. It is the alternative to the recommended mixed arithmetic, for the maintainer to choose. The sums it makes more accurate are short, so their float error is the same order as the float weights'.

**Texture sampling.** The texture units' bilinear filter would be faster for None and Supersampling, but its interpolation weights have a reduced, device-specific fixed-point precision, far outside R12; it is excluded by F3.

**Double precision on the device.** OpenCL's `cl_khr_fp64` would make positions and sums simple, but it is missing or slow on many consumer GPUs and absent from Metal.

**Double accumulation in the CPU's Supersampling.** It would make Supersampling's comparison tight, but it changes the CPU's output, which F8 forbids without a version switch; it is a separate decision.

**Feline's cache on the GPU.** If Feline proves slow on the GPU for affine transforms, a separable Gaussian prefilter of each band, through the layer's own 1D pass with fixed weights, is the alternative.

**Declaring support after S4a.** The plug-ins could declare GPU support once motion blur is ported, with the render returning `kOfxStatGPURenderFailed` once the transforms are computed when the processor's path has no kernel yet. That brings the gain earlier, at the cost of a failed attempt per frame without blur and of a rule that is removed later; the design waits for the last pull request instead.

**Limits.** Only Cubic was benchmarked. Exact at strong downscales stays expensive per pixel, although not per frame (Section 7.2). The motion-blur sample counts can differ from the CPU's at some pixels, which the tests bound but can't exclude, and which change the output by about $e / \sqrt{n}$ there. The real motion-blur kernel's overhead over the microbenchmark, and the cost of divergence on noisy plates, are measured in S4a. After a project load in Natron, an instance property can stay stale until the next change, which costs only speed.

## References

<a id="ref-supportext"></a>**[SupportExt]** NatronGitHub, openfx-supportext, `master` at commit cb6f380d842923c8c8cfd4d3ca58460cbc52187b, https://github.com/NatronGitHub/openfx-supportext/tree/cb6f380d842923c8c8cfd4d3ca58460cbc52187b: `ofxsFilter.h`, `ofxsTransform3x3.cpp`, `ofxsTransform3x3.h`, `ofxsTransform3x3Processor.h`, `ofxsGPU.cpp`, `doc/gpu-layer.md`, `doc/filtering.md`. Line ranges in the text are at this commit. ↩ [Introduction](#introduction)

<a id="ref-ofx-gpu"></a>**[OFX GPU]** Academy Software Foundation, OpenFX, `include/ofxGPURender.h`, `main` at commit aace78e0b263f3b3b63d5e6df5af345b2847c10f, https://github.com/AcademySoftwareFoundation/openfx/blob/aace78e0b263f3b3b63d5e6df5af345b2847c10f/include/ofxGPURender.h: `kOfxImageEffectPropOpenGLRenderSupported` (lines 40-66), the render-failure statuses (lines 222-243), `kOfxImageEffectPropMetalRenderSupported` (ending at line 744) and `kOfxImageEffectPropOpenCLRenderSupported` (lines 897-918). OpenFX 1.5.1 (tag `OFX_Release_1.5.1`) defines the same properties. ↩ [§9.1](#91-what-ofx-says-and-what-hosts-do)

<a id="ref-ofx-param"></a>**[OFX param]** Academy Software Foundation, OpenFX, `include/ofxParam.h`, the same commit, `kOfxParamPropIsAnimating` (ending at line 303), https://github.com/AcademySoftwareFoundation/openfx/blob/aace78e0b263f3b3b63d5e6df5af345b2847c10f/include/ofxParam.h. ↩ [§9.1](#91-what-ofx-says-and-what-hosts-do)

<a id="ref-ofx-fork"></a>**[OFX fork]** NatronGitHub, openfx, `master` at commit 5c1a9941ff797659379ee2f98db3d1aebd95b40e, https://github.com/NatronGitHub/openfx/tree/5c1a9941ff797659379ee2f98db3d1aebd95b40e/Support: `ValueParam::getIsAnimating()` (`Support/include/ofxsParam.h` line 1594, `Support/Library/ofxsParams.cpp` lines 2435-2438). ↩ [§9.1](#91-what-ofx-says-and-what-hosts-do)

<a id="ref-ofx-fork-627"></a>**[OFX fork, instance setters]** NatronGitHub, openfx, `Support/include/ofxsImageEffect.h` at commit 74a419e98b05bb43b1a588b45b161b04229cd352 (its `master`), https://github.com/NatronGitHub/openfx/blob/74a419e98b05bb43b1a588b45b161b04229cd352/Support/include/ofxsImageEffect.h#L2298-L2332: the instance setters of the OpenCL, Metal and CUDA "supported" properties (lines 2298-2332), with their documentation that turning an API off includes its other mode and that a host may ignore them (lines 2300-2315). ↩ [§9.1](#91-what-ofx-says-and-what-hosts-do)

<a id="ref-natron"></a>**[Natron]** NatronGitHub, Natron, `RB-2.6` at commit d7d2ae8927f87b27b6acd761977a0e85a72ddc23, https://github.com/NatronGitHub/Natron/tree/d7d2ae8927f87b27b6acd761977a0e85a72ddc23: `Engine/OfxParamInstance.cpp` (the get hook on `kOfxParamPropIsAnimating`, lines 433-436; `isAnimatingForOfx`, lines 480-499, with the expression and keyframe test at line 493; the hook's answer, lines 524-526); `Engine/EffectInstanceRenderRoI.cpp` line 1450; `Engine/GPURender.cpp` lines 93-123 (`bufferApiSupport`); `Engine/OfxEffectInstance.cpp` lines 3672-3678; `Engine/KnobImpl.h` about line 1375; `Gui/KnobUndoCommand.cpp` line 968; `Engine/PyParameter.cpp` lines 928-935; `Engine/Knob.cpp` lines 1888 and 4100-4185. ↩ [§9.1](#91-what-ofx-says-and-what-hosts-do)

<a id="ref-opencl-c"></a>**[OpenCL C]** Khronos Group, *The OpenCL C Specification*, version 3.0 (unified), Section 7.4, "Relative Error as ULPs": `sin`, `cos`, `sinpi` and `cospi` at most 4 ulp, `x / y` at most 2.5 ulp (correctly rounded with `-cl-fp32-correctly-rounded-divide-sqrt`), `fma` correctly rounded, https://registry.khronos.org/OpenCL/specs/3.0-unified/html/OpenCL_C.html. ↩ [§4.1](#41-weights-in-the-kernel)

<a id="ref-opencl-api"></a>**[OpenCL API]** Khronos Group, *The OpenCL API Specification*, version 3.0 (unified), `clGetDeviceInfo`: `CL_DEVICE_MAX_CONSTANT_BUFFER_SIZE`, "The minimum value is 64 KB", https://registry.khronos.org/OpenCL/specs/3.0-unified/html/OpenCL_API.html. ↩ [§8.1](#81-the-render-flow-and-the-gpu-decision)

<a id="ref-msl"></a>**[MSL]** Apple, *Metal Shading Language Specification*, version 4.1 (2026-06-04), Section 8.4, Table 8.1, "Accuracy of single-precision floating-point operations and functions" (without fast math): `sinpi`, `cospi`, `sin` and `cos` at most 4 ulp, `x / y` and `fma` correctly rounded; Section 8.2, "Rounding Mode", "Either round ties to even or round toward zero rounding mode may be supported for single-precision […] operations", https://developer.apple.com/metal/Metal-Shading-Language-Specification.pdf. ↩ [§4.1](#41-weights-in-the-kernel)

<a id="ref-metal-headers"></a>**[Metal headers]** Apple, Metal framework, `MTLCommandBuffer.h`, macOS SDK 27.3: `MTLCommandBufferErrorTimeout`, "Execution of this command buffer took too long, execution of this command was interrupted and aborted", with the framework reference at https://developer.apple.com/documentation/metal/mtlcommandbuffererror. ↩ [§7.3](#73-limits-per-launch-bands-sample-batches-and-the-cost-cap)

<a id="ref-tdr"></a>**[TDR]** Microsoft, "Testing and Debugging TDR During Driver Development", Windows drivers documentation, `TdrDelay` ("effectively the timeout threshold", default 2 seconds), https://learn.microsoft.com/en-us/windows-hardware/drivers/display/tdr-registry-keys. ↩ [§7.3](#73-limits-per-launch-bands-sample-batches-and-the-cost-cap)

<a id="ref-muller"></a>**[Muller et al. 2018]** J.-M. Muller, N. Brunie, F. de Dinechin, C.-P. Jeannerod, M. Joldes, V. Lefèvre, G. Melquiond, N. Revol and S. Torres, *Handbook of Floating-Point Arithmetic*, 2nd ed., Birkhäuser (Springer International Publishing), 2018, https://doi.org/10.1007/978-3-319-76526-6: Chapter 4, "Basic Properties and Algorithms" (pp. 97-162), the error-free sum and the exact product with an FMA. ↩ [§3.1](#31-positions-in-float-float)

<a id="ref-joldes"></a>**[Joldes, Muller and Popescu 2017]** M. Joldes, J.-M. Muller and V. Popescu, "Tight and rigorous error bounds for basic building blocks of double-word arithmetic", *ACM Transactions on Mathematical Software* 44(2), 2017, article 15, pp. 15:1-15:27, https://doi.org/10.1145/3121432, open-access copy https://hal.science/hal-01351529: division of a double-word by a float and by a double-word, with their relative error bounds. ↩ [§3.1](#31-positions-in-float-float)

<a id="ref-higham"></a>**[Higham 2002]** N. J. Higham, *Accuracy and Stability of Numerical Algorithms*, 2nd ed., SIAM, 2002, Chapter 4, "Summation", pp. 79-92, https://doi.org/10.1137/1.9780898718027.ch4: the error bound of recursive summation, $\gamma_{n-1} \sum_i |x_i|$ with $\gamma_k = k u / (1 - k u)$. ↩ [§4.2](#42-sums-limits-and-the-clamps), [§5.2](#52-supersampling)
