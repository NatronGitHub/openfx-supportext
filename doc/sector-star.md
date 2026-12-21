# The sector star, exactly box-filtered

## TL;DR

`ofxsSectorStar.h` computes the exact mean of a sector star, sinusoidal or binary, over a pixel's
footprint: a square, any parallelogram (an affine view), any simple polygon, or the image-space box
of a perspective view. The method turns each area integral into a sum of one-dimensional integrals
over the footprint's edges (Green's theorem), which have a closed form near the centre and are
computed by Gauss–Legendre quadrature elsewhere. The results are within $3.0\cdot10^{-12}$ of a
brute-force quadrature on 900 random footprints and 18 worst cases of the fast path, within
$6.6\cdot10^{-12}$ on 206 squares with 4,000 to 100,000 cycles, and within $1.5\cdot10^{-10}$ just
before the vanishing line of a perspective view. A 1920×1080 frame takes about one second on one
thread. The Python twin `tools/sectorstar.py` gives the same values within a tolerance of
$5\cdot10^{-12}$ (measured: $1.3\cdot10^{-12}$).

## Summary

A sector star is a disc divided into $N$ periods of a pattern that depends only on the angle. The
header defines it with $\cos(N\theta+\varphi)$, so that the phase $\varphi=0$ puts a maximum at
$\theta=0$, between an inner and an outer radius, with constant levels inside and outside. A pixel's
value is the mean of the chart over its footprint: a box filter, the response of a sensor with a
100 % fill factor, or less with an aperture. Point sampling and supersampling only approximate that
mean, and both alias near the centre, where the periods are shorter than a pixel. The exact value is
the ground truth for comparing filters (resampling, downscaling, blurs) and the pixels of a clean
test pattern.

The computation rests on one identity: the integral of a function of the angle over a polygon is a
sum over its edges of a one-dimensional integral along each edge. The 1-form behind it vanishes at
the centre, so footprints that contain or touch the centre need no special case. Near the centre an
edge subtends a wide angle, and its integral of $e^{iN\theta}$ has a closed form: an asymptotic
series of a few terms when $N$ is large, a recurrence of $N/2+1$ steps otherwise, so that the cost
of a pixel does not grow with $N$. Far from it, the closed form loses accuracy to cancellation, and an 8-point
Gauss–Legendre rule, written relative to a reference phase, is both faster and more accurate. The
inner and outer circles clip each edge, the parts outside a circle being replaced by the circle's
arc. The binary star is cut along its sector edges into triangles and sectors. Under a homography,
the image-space box is the chart-space quadrilateral with a weight on the same 1-form, which keeps
the box filter of the output pixel exact. A footprint that lies inside the annulus and sees a small
phase change takes a cheap tensor Gauss–Legendre rule instead. Near the vanishing line of a
perspective view, the footprint's preimage is far from the centre, and the rounding grows with that
distance.

## Introduction

The sinusoidal star of ISO 12233:2014, also known as a Siemens star, measures a camera's resolution
in every direction at once: its local frequency, $N/(2\pi r)$ cycles per unit at the radius $r$,
rises towards the centre, and each circle holds a single frequency. Imatest's documentation of its
star chart says that "ISO 12233 recommends 144 or 72 cycles", that "sinusoidally-modulated stars are
preferred", and that the inner circle "may have 1/10, 1/20 the diameter of the outer circle or may
be omitted" ([Imatest, Star chart](https://docs.imatest.com/docs/starchart)). The standard itself is
not freely available, so the header takes no further detail from it: the levels, the radii, the phase and the
waveform are parameters.

The rest of this note first defines the chart and the means that the header computes, then derives
the edge identity, the two ways of computing an edge integral, the clipping circles and the binary
star. It then covers the footprints (parallelograms, polygons and the perspective box), the accuracy
and the cost, and last, the Python twin and the tests.

## 1. The chart and its box means

In chart coordinates about the centre $(c_x, c_y)$, with $(r,\theta)$ the polar coordinates, the
chart is

```math
f(r,\theta)=\begin{cases} \text{inner} & r<r_{\min} \\ m + a\,s(N\theta+\varphi) & r_{\min}\le r\le r_{\max} \\ \text{outer} & r>r_{\max} \end{cases}
\qquad s=\cos \text{ (sinusoidal) or } \mathrm{sign}\circ\cos \text{ (binary)},
```

with $m$ the mean and $a$ the amplitude, $a=m\cdot$ modulation, the modulation being
$(\max-\min)/(\max+\min)$. A rotation of the chart by $\psi$ is a phase of $N\psi$. The mean over a
footprint $P$ of area $|P|$ splits into areas and one angular integral. With $D_r$ the disc of
radius $r$ and $`G_r=\iint_{P\cap D_r}e^{iN\theta}\,dA`$,

```math
\bar f(P)=\frac{1}{|P|}\Big[\text{outer}\,\big(|P|-|P\cap D_{r_{\max}}|\big)+\text{inner}\,|P\cap D_{r_{\min}}|
+m\big(|P\cap D_{r_{\max}}|-|P\cap D_{r_{\min}}|\big)+a\,\mathrm{Re}\big(e^{i\varphi}(G_{r_{\max}}-G_{r_{\min}})\big)\Big].
```

For the binary star, the last term is $a$ times the integral of $\mathrm{sign}\cos(N\theta+\varphi)$
over $P\cap(D_{r_{\max}}\setminus D_{r_{\min}})$. The header's functions are:

| Function | Footprint |
|---|---|
| `meanOverPolygon` | any simple polygon in chart coordinates, either orientation |
| `meanOverParallelogram` | $(x,y)\pm e_1/2\pm e_2/2$: a pixel of an affine view |
| `meanOverRow` | a row of pixels of an affine view, given its pixel-to-chart matrix and an aperture |
| `meanOverBoxHomography` | the image-space box of a perspective view (sinusoidal star) |
| `value`, `localFrequency` | the chart at a point; $N/(2\pi r)$ along $e_\theta$ |

An aperture smaller than the pixel, a fill factor $k$, is the footprint scaled by $\sqrt k$ about its
centre. Non-square pixels and render scales are part of the pixel-to-chart matrix: in OpenFX's
canonical coordinates, a pixel is a rectangle of $\text{PAR}/s_x$ by $1/s_y$
([OpenFX coordinate systems](https://github.com/AcademySoftwareFoundation/openfx/blob/main/Documentation/sources/Reference/ofxCoordSystem.rst)).

## 2. The edge identity

For $g$ a function of $\theta$ alone, take the 1-form $`\omega=\tfrac12 g(\theta)(x\,dy-y\,dx)`$.
Since $`x\,dy-y\,dx=r^2\,d\theta`$, $`d\omega=g(\theta)\,r\,dr\wedge d\theta=g\,dA`$, and
[Green's theorem](https://en.wikipedia.org/wiki/Green%27s_theorem) gives, for a polygon with the
edges $(q_0,q_1)$,

```math
\iint_P g\,dA=\oint_{\partial P}\omega=\tfrac12\sum_{\text{edges}}(q_0\times q_1)\int_0^1 g\big(\theta(q_0+t(q_1-q_0))\big)\,dt,
```

because along an edge $`x\,dy-y\,dx=(q_0\times q_1)\,dt`$. The form is continuous at the centre, where
it vanishes, so the identity holds for any simple polygon, whether it contains the centre, has a
vertex on it or not. The angle never wraps: each edge only needs the signed angle that it subtends,
in $(-\pi,\pi]$, and an edge whose line passes through the centre contributes 0. The cross products
are computed as $q_0\times(q_1-q_0)$, so that their rounding is relative to the edge's length, not
to the distance to the centre.

## 3. The edge integral of $e^{iN\theta}$

### 3.1 A closed form, near the centre

Let the edge's line be at the distance $d$ from the centre, with its normal at the angle $\alpha$,
and let $u=\theta-\alpha\in(-\pi/2,\pi/2)$ and $s=\tan u$. Then $r=d\sec u$, and the signed
triangle $(O,q_0,q_1)$ contributes

```math
T=\frac{d^2}{2}\,e^{iN\alpha}J_N,\qquad J_N=\int_{u_0}^{u_1}e^{iNu}\sec^2u\,du .
```

The identity $`e^{imu}=2\cos u\,e^{i(m-1)u}-e^{i(m-2)u}`$ gives two recurrences. With
$`E_m=\int e^{imu}\,du=\tfrac{2}{m}\sin\tfrac{m\Delta u}{2}\,e^{im\bar u}`$ ($\bar u$ the middle angle)
and $`K_m=\int e^{imu}\sec u\,du`$,

```math
K_m=2E_{m-1}-K_{m-2},\qquad J_m=2K_{m-1}-J_{m-2},
```

```math
J_0=s_1-s_0,\quad J_1=K_0+i(\sec u_1-\sec u_0),\quad K_0=\mathrm{asinh}s_1-\mathrm{asinh}s_0,\quad K_1=\Delta u+i\ln\frac{\cos u_0}{\cos u_1}.
```

$J_N$ takes $N/2+1$ steps, for an odd or even $N$. The differences are computed without
cancellation: $s_1-s_0=L/d$ exactly, the asinh and log differences with log1p when their arguments
are close, and $\Delta u=\mathrm{atan2}(s_1-s_0,1+s_0s_1)$. Still, the recurrence's phases $N\alpha$
and $m\bar u$ are large angles, its steps accumulate their rounding, and the edges' contributions,
each about $rL/2$, cancel down to the pixel's area: its error grows about like $N^2r\varepsilon$.
Measured on whole 720×486 frames of a star of radius 240 against the brute force of section 7, it
is $2.9\cdot10^{-12}$ at 144 cycles, $6.4\cdot10^{-7}$ at 4,000, $8.5\cdot10^{-6}$ at 20,000 and
$1.2\cdot10^{-4}$ at 100,000, at radii from 15 to 240. That is small only for few cycles.

For a large $N$, the recurrence's $N/2+1$ steps also make a pixel's cost grow with $N$: that frame
took 232 s at 100,000 cycles on one thread of an Apple M-series Mac. Integration by parts gives
$J_N$ from the edge's ends alone instead.
Since $\sec^2$ is analytic on $(-\pi/2,\pi/2)$, with $`P_k(s)=\frac{d^k}{du^k}\sec^2u`$, a polynomial in
$s$ ($P_0=1+s^2$, $P_{k+1}=(1+s^2)P_k'$), and $A_k=P_k/N^{k+1}$, $K$ integrations by parts give

```math
J_N=\sum_{k=0}^{K-1}\Big[-i^{k+1}A_k(s)\,e^{iNu}\Big]_{u_0}^{u_1}+R_K,\qquad
R_K=\frac{(-1)^K}{(iN)^K}\int_{u_0}^{u_1}e^{iNu}P_K\,du .
```

$P_k$ has the parity of $k$ and nonnegative coefficients, so $|P_K(s)|=P_K(|s|)$ grows with $|s|$,
and since $P_K=dP_{K-1}/du$,

```math
|R_K|\le\frac{1}{N^K}\int_{u_0}^{u_1}|P_K|\,du\le|A_{K-1}(s_0)|+|A_{K-1}(s_1)| :
```

the remainder is at most the size of the last terms kept, a bound computed with the sum, not an
estimate. The terms fall like $(k|s|/N)^k$, so the series is asymptotic: it reaches any precision
only where $N$ is large against $|s|$. The header sums it until the last terms' size is at most
$\tfrac{\varepsilon}{2}J_0$, with $J_0=s_1-s_0\ge|J_N|$, a truncation error below the rounding of the
triangle's area. It takes the series when $N\ge56\max(1,|s_0|,|s_1|)$, with at most 40 terms. At
that ratio it always converges: it takes at most 29 terms, at the corner $N=56$, $|s|=1$, where the
singularity at $s=\pm i$ is $\pi/4$ away, at most 27 on 72,000 random edges, about 7 at a ratio of
1,000 and 4 at 100,000, while at a ratio of 52 a few short edges still needed more than 40. Each
end's phase $N\theta'$ comes from its point's angle from the reference direction of section 3.2,
computed within about an ulp, so it holds no large angle, and the series' rounding is that of its first
terms, $(1+s^2)/N$ at each end: against a quadrature of $J_N$ whose phases are exact, the series is
within $2.7\varepsilon(1+s^2)$ on a grid and on random edges with $N$ from 40 to 100,000 (the test's
bound is 4).
The recurrence remains for the edges whose $|s|$ is above $N/56$: those whose line passes within
$56/N$ times their ends' distance of the centre, a few near the centre's pixel, and for $N$ below 56.

### 3.2 Gauss–Legendre with a reference phase, away from it

Away from the centre an edge subtends a small angle, and its integrand is smooth. Two rewritings
make [Gauss–Legendre quadrature](https://en.wikipedia.org/wiki/Gauss%E2%80%93Legendre_quadrature)
accurate there. First, with $\theta_\text{ref}$ the angle of the footprint's vertex mean,

```math
e^{iN\theta}=e^{iN\theta_\text{ref}}\big(1+(e^{iN\theta'}-1)\big),\qquad \theta'=\theta-\theta_\text{ref},
\qquad e^{ix}-1=2i\sin\tfrac{x}{2}\,e^{ix/2}.
```

The constant part integrates to the area, computed with the vertices relative to their mean, and
only the small remainder goes through the edges, which removes the cancellation between them.
Second, the pieces are fixed in advance: the edge is split at its closest point to the centre and at
$s=\pm2^k$, so that each piece is no longer than its distance to the integrand's singularities at
$s=\pm i$, then into pieces that subtend at most $\min(1/N,\pi/8)$ radians, a phase change of at
most 1, with 8 points each. A node's angle $\theta'$ is that of the edge's first vertex, computed
within about an ulp from Kahan's form of the cross product (two fused multiply-adds, within about
an ulp, $2u$ with $u=2^{-53}$, whatever the compiler contracts), plus the angle from that
vertex to the node, $`\mathrm{atan2}\big(t\,(q_0\times\Delta q),\,q_0\cdot q_0+t\,q_0\cdot\Delta q\big)`$:
the node's rounded position never enters it. An angle computed from a rounded position would be off
by about $\varepsilon$, so by $N\varepsilon$ in phase, weighted by triangles of about $rL/2$ that
cancel down to the pixel's area; the oscillation averages these phase errors over the pixel, and the
error measured was about $0.15\varepsilon r^2$ times the amplitude ($10^{-9}$ at a radius of
6,000), falling as $N$ grows at a fixed radius. The closed form's series and the arcs of section 4
take their ends' angles the same way, so that the pieces agree on each vertex and their large end
terms cancel. An edge whose phase span $N|\Delta\theta|$ exceeds 8 takes the closed
form instead; for a unit pixel, such an edge is within about $N/8$ units of the centre.

```mermaid
flowchart TD
    A[footprint] --> B{"parallelogram inside the annulus,<br/>phase span at most 2.5?"}
    B -- yes --> D["8x8 tensor Gauss-Legendre<br/>of the point function"]
    B -- no --> E["polygon path: clip each edge<br/>by the circles r_min and r_max"]
    E --> F{"edge phase span<br/>above 8?"}
    F -- yes --> S{"N at least<br/>56 max(1, abs s)?"}
    S -- yes --> G["asymptotic series,<br/>a few terms"]
    S -- no --> R["closed form,<br/>(N/2+1)-step recurrence"]
    F -- no --> H["edge Gauss-Legendre<br/>with the reference phase"]
    E --> I["arcs: closed form"]
```

### 3.3 The tensor rule for most pixels

A parallelogram that lies inside the annulus, with a phase span $\Phi$ (the cycles times the angle
it subtends) of at most 2.5, takes an $8\times8$ tensor Gauss–Legendre rule of the point function.
For $n$ points on $[-1,1]$, the standard error bound
([Gaussian quadrature, error estimates](https://en.wikipedia.org/wiki/Gaussian_quadrature#Error_estimates),
after Kahaner, Moler and Nash, *Numerical Methods and Software*, 1989, §5.2) is

```math
E_n=\frac{2^{2n+1}(n!)^4}{(2n+1)\,\big((2n)!\big)^3}\,f^{(2n)}(\xi),\qquad -1<\xi<1 .
```

For $e^{ikx}$ with $k=\Phi/2$, a phase that changes linearly across the footprint, the mean's error
is at most $4\cdot10^{-17}$ at $\Phi=2.5$ with $n=8$. Across a wide footprint the angle is not linear
in the footprint's coordinates, so the higher derivatives are larger, and the threshold comes from
measurements against a $64\times64$ rule over the worst footprints, thin tangential parallelograms at
$N=7$: $3.3\cdot10^{-14}$ at $\Phi=2.5$, $5.5\cdot10^{-13}$ at 3 and $4.2\cdot10^{-11}$ at 4. A star
with fewer cycles would take the rule nearer the centre, where the angle is still less linear (an
error of $3\cdot10^{-6}$ at $N=1$), so for $N\lt 7$ the span is counted as if $N$ were 7: the limit is
then on the angle that the footprint subtends, $2.5/7$ radians. A
$4\times4$ rule stays below $10^{-13}$ only up to $\Phi=0.3$, and taking it there saves about 15 % of
a frame's time, which isn't worth a second rule. The tensor rule averages values with positive
weights, so it has no cancellation, and most of a star's pixels take it.

## 4. The circles $r_{\min}$ and $r_{\max}$

$P\cap D_r$ is bounded by the parts of the edges inside the disc and by arcs of the circle. In polar
terms, each signed triangle $(O,q_0,q_1)$ clipped by the disc is $`\{\rho\le\min(\rho_\text{edge}(\theta),r)\}`$
over the edge's angles. So each edge is split at its crossings with the circle, from a quadratic
solved in its stable form. The parts inside keep the edge formula, and each part outside is replaced
by the arc over the same angles, which contributes $`\tfrac{r^2}{2}\int e^{iN\theta}\,d\theta`$, or
$\tfrac{r^2}{2}\Delta\theta$ for the area. An arc's start angle is its vertex's angle from the reference
direction, as for the edges (section 3.2), so that its end terms, about $r^2/N$, cancel those of the
edges that meet it. This is the classic polygon–disc intersection, with an
angular weight. When the outer circle doesn't cut the footprint, its area inside the disc is the
footprint's exact area.

## 5. The binary star

The binary star's angular function is piecewise constant. Each piece of an edge or arc is cut at the
angles where $\cos(N\theta+\varphi)$ changes sign, the points of an edge at those angles being
ray–line intersections. Each sub-piece then contributes $\pm\tfrac12(a\times b)$, a triangle, or
$\pm\tfrac{r^2}{2}\Delta\theta$, a sector. The result is the exact area of the footprint's
intersection with the light sectors minus that with the dark ones, at a cost proportional to the
number of sector edges that cross the footprint.

## 6. Perspective views

A homography $H$ maps lines to lines, so the preimage of an image pixel is a quadrilateral. But the
image-space box mean is not the uniform mean over that quadrilateral, because the Jacobian varies
across it. With $x=H(y)$ for $y$ relative to the star's centre, $c'=H(0)$ and
$D(y)=h_{31}y_1+h_{32}y_2+h_{33}$, triangle areas transform as

```math
(x-c')\times dx=\frac{\det H}{h_{33}\,D(y)^2}\;(y\times dy),
```

so the image-space integral of a function of the chart angle is the chart-space edge sum with the
weight $\det H/(h_{33}D^2)$ on the 1-form. Along an edge $D$ is linear, the weighted area has the
closed form $\tfrac12(q_0\times q_1)/(D_0D_1)$, and the weighted angular integral uses the pieces of
section 3.2. The circles clip as before in chart space, with the weight on the arcs. With
perspective terms up to $10^{-3}$ per pixel, a strong corner pin, the uniform mean over the
preimage differs from the box mean by up to $7\cdot10^{-4}$. That was measured with the Python twin
on 300 pixels at random positions under random homographies with such terms, comparing
`mean_over_polygon` on each pixel's preimage with `mean_over_box_homography`. This is why
`meanOverPolygon` is the ground truth for a chart-space footprint and `meanOverBoxHomography` for an output pixel of a
perspective view. The binary star under perspective is not implemented (the function returns NaN);
it would need the sector cuts of section 5 with the weighted areas. A box whose image-space
denominator is not positive at its centre and its corners, one that reaches or crosses the vanishing
line, has no finite preimage, and the function returns NaN; a box of zero area returns the chart's
value at the preimage of its centre.

Near the vanishing line, the preimage's distance $r$ to the centre grows without bound, $10^6$ to
$10^9$ within 1.5 pixels of the line for perspective terms of $10^{-3}$, and the rounding grows like
$r\varepsilon$ with it: the header's results there were measured within $8\cdot10^{-11}$ of an
image-space composite Gauss–Legendre rule (64 intervals of 24 points per axis), and within $1.5\cdot10^{-10}$ of the brute force,
whose own rounding grows the same way. The test's cases there have a tolerance of $5\cdot10^{-10}$.

## 7. Accuracy and cost

The test `tests/cmake/functional/sector_star.cpp` compares the header with a brute-force quadrature
that shares no code with it: in polar coordinates about the image of the centre (a homography maps
the rays from the centre to rays), the intervals of each ray inside the footprint come from ray
casting, the radial integral over them is exact because the chart is constant along a ray between
the circles, and the angle is integrated by adaptive Gauss–Kronrod 7-15 with breakpoints at the
vertices, the circle crossings and the sector edges. The table gives the largest differences, on
values in $[0,1]$, from one run of `functional_sector_star 100` (100 random footprints per family;
the test's argument, 6 by default in CI) built with Apple clang at -O2 on an Apple M-series Mac:

| Family | Max difference |
|---|---:|
| squares, $r$ from $10^{-3}$ to 1500, full and half-area apertures | 1.3e-13 |
| affine parallelograms (singular values 0.2 to 5), $r$ up to 300 | 3.6e-14 |
| parallelograms containing the centre | 2.9e-14 |
| parallelograms touching it (a vertex, an edge's midpoint) | 2.5e-13 |
| straddling $r_{\min}=20$ | 5.6e-15 |
| a pixel containing the whole centre disc | 1.3e-15 |
| straddling $r_{\max}=875$ | 1.3e-13 |
| binary star (centre, $r_{\min}$, $r_{\max}$, affine) | 2.5e-13 |
| perspective boxes | 2.5e-12 |
| squares with 4,000 to 100,000 cycles, $r$ from $N/1000$ to $N/2$ | 5.7e-12 |
| squares with 4,000 to 100,000 cycles straddling $r_{\max}=875$ or $r_{\min}=875$ | 1.1e-13 |
| squares around the centre or with an edge $10^{-6}$ from it, 4,000 to 100,000 cycles (6, fixed) | 6.2e-15 |
| the fast path's worst cases at its threshold (18, fixed) | 1.5e-13 |
| perspective boxes within 1.5 pixels of the vanishing line (3, fixed) | 1.4e-10 |

The same run with GCC 13 on x86-64 gives at most $3.0\cdot10^{-12}$ apart from many cycles,
$6.6\cdot10^{-12}$ with many cycles ($4.2\cdot10^{-12}$ for x86-64-v3), and $6.7\cdot10^{-11}$ next to the
vanishing line; Apple clang with `-ffp-contract=fast` gives $5.8\cdot10^{-12}$ with many cycles. Those
largest errors are in the squares with 100,000 cycles far from the centre: against a quadrature in
long double, the header is within $5.2\cdot10^{-12}$ there and the brute force within
$2.2\cdot10^{-12}$. A vertex angle off by an ulp puts $N\varepsilon$ times its angle from the
reference direction, about $L/r$, into the phase, over triangles of about $rL/2$ that cancel down to
the pixel's area: an error of the order of $N\varepsilon L^2$, which does not fall with the radius.
They are 10,000 times below the rounding of a float pixel. For the brute force, a star with 1,000
cycles or more gets a break every quarter period of the angle, so that each adaptive piece follows
a phase change of at most $\pi/4$.

The timings are from a loop over the 1080 rows of a 1920×1080 frame of an ISO-like star ($N=144$,
$r_{\max}=875$, $r_{\min}=44$, centred), one `meanOverRow` call per row, and from 100,000 calls of
`meanOverBoxHomography` on unit boxes under a homography with perspective terms of $4\cdot10^{-4}$,
built with Apple clang at -O2 and run on one thread of the same Mac: about 1.0 s per frame and
1.4 µs per perspective box. `tests/cmake/tools/sector_star_bench.cpp` times a 720×486 frame of a
centred star of radius 240 on the same Mac: 0.14 s at 144 cycles, 0.15 s at 4,000, 0.09 s at
20,000 and 0.09 s at 100,000, where the recurrence alone took 0.14 s, 7.7 s, 45 s and 232 s.

## 8. The Python twin and the tests

`tools/sectorstar.py` has the header's functions with Python names (`mean_over_polygon` and so
on) and the same formulas, in the standard library only, so that an analysis script gets the C++
values. A change to one twin is made in the other. `tools/test_sectorstar.py` checks the exact
properties (the levels, the whole star, the quarters of a square, a rotation as a phase, affine and
perspective homographies) and, given the C++ test program, the agreement of the two twins: the
program writes its cases and results with `--dump`, and the Python twin recomputes them,
within the tolerance written with each case:
$5\cdot10^{-12}$ (measured: $1.3\cdot10^{-12}$ with Apple clang on arm64 and with GCC 13 on x86-64),
or $5\cdot10^{-10}$ near the vanishing line (measured: $6.7\cdot10^{-11}$). CTest runs the
twin check as `functional_sector_star_twin` wherever Python 3 is found.
Both twins also check that a zero-area box gives the chart's value, and that a box at or behind the
vanishing line gives NaN. The Python test checks the fast path against a $40\times40$ rule at its
threshold, and the C++ test against the brute force. The C++ test also checks the exact properties,
and that `meanOverRow` is `meanOverParallelogram` pixel by pixel.

SupportExt's CI runs `tools/test_sectorstar.py` with the other tools' tests, where the comparison
with the C++ program is skipped, and through `functional_sector_star_twin`. By hand, with the
program built from `tests/cmake` (its argument sets the random cases per family, 6 by default):

```sh
python3 -I tools/test_sectorstar.py -v
SECTORSTAR_CPP=<build>/functional/functional_sector_star python3 -I tools/test_sectorstar.py -v
<build>/functional/functional_sector_star 100
```

