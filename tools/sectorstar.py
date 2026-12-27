#!/usr/bin/env python3
# ***** BEGIN LICENSE BLOCK *****
# This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
# (C) 2026 The Natron developers
#
# openfx-supportext is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 2 of the License, or
# (at your option) any later version.
#
# openfx-supportext is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with openfx-supportext.  If not, see <http://www.gnu.org/licenses/gpl-2.0.html>
# ***** END LICENSE BLOCK *****
"""The sector star, exactly box-filtered: the Python twin of ofxsSectorStar.h.

A sector star is a disc divided into `cycles` periods of a pattern that
depends only on the angle: the sinusoidal star of ISO 12233:2014, or its
binary (bar) variant. In chart coordinates, with (r, theta) the polar
coordinates about the centre (cx, cy):

    r <  r_min           inner
    r_min <= r <= r_max  mean + amplitude * cos(cycles * theta + phase)
                         (binary: sign(cos(...)) instead of cos)

so that phase 0 puts a maximum at theta = 0.
    r >  r_max           outer

The functions are those of the C++ header, with Python names and the same
formulas (doc/sector-star.md explains them), so that an analysis script gets
the C++ values within rounding: value(), local_frequency(),
mean_over_polygon(), mean_over_parallelogram(), mean_over_box_homography()
and mean_over_row(). A change to one twin is made in the other. Standard
library only.
"""

import cmath
import dataclasses
import fractions
import math
import sys

TWO_PI = 2.0 * math.pi
# edges whose phase span N |dtheta| is above this use the closed form, the
# others Gauss-Legendre
CLOSED_FORM_SPAN = 8.0

GL8 = ((-0.960289856497536232, -0.796666477413626740, -0.525532409916328986,
        -0.183434642495649805, 0.183434642495649805, 0.525532409916328986,
        0.796666477413626740, 0.960289856497536232),
       (0.101228536290376259, 0.222381034453374471, 0.313706645877887287,
        0.362683783378361983, 0.362683783378361983, 0.313706645877887287,
        0.222381034453374471, 0.101228536290376259))
# the largest phase span of a parallelogram that takes the tensor rule
# (mean_over_parallelogram), computed with at least TENSOR_MIN_CYCLES cycles:
# for fewer, the footprint would be nearer the centre, where the angle is less
# linear across it
TENSOR_SPAN = 2.5
TENSOR_MIN_CYCLES = 7
# the asymptotic series of _triangle_exp: at most SERIES_TERMS terms, taken
# when n >= SERIES_MIN_RATIO max(1, |s0|, |s1|)
SERIES_TERMS = 40
SERIES_MIN_RATIO = 56.0


@dataclasses.dataclass
class Params:
    """The chart (the C++ Params)."""

    cycles: int = 144        # N >= 1 (ISO 12233:2014: 144)
    phase: float = 0.0       # radians: 0 puts a maximum at theta = 0
    mean: float = 0.5
    amplitude: float = 0.5   # mean * modulation
    r_min: float = 0.0       # the radius of the centre disc (0: none)
    r_max: float = math.inf  # the outer radius
    inner: float = 0.5       # the value inside r_min
    outer: float = 0.5       # the value outside r_max
    binary: bool = False     # a square wave instead of the sinusoid
    cx: float = 0.0          # the centre
    cy: float = 0.0


def _cross(a, b):
    return a[0] * b[1] - a[1] * b[0]


def _cross_edge(a, b):
    """Returns cross(a, b), computed as cross(a, b - a).

    The rounding stays relative for a short edge far from the origin.
    """
    return a[0] * (b[1] - a[1]) - a[1] * (b[0] - a[0])


def _dot(a, b):
    return a[0] * b[0] + a[1] * b[1]


def _cross_accurate(a, b):
    """Returns cross(a, b) correctly rounded.

    The C++ crossAccurate (Kahan's algorithm) is within 2 units of the
    rounding of it; here, exact rational products: Python 3.11 has no
    math.fma.
    """
    frac = fractions.Fraction
    return float(frac(a[0]) * frac(b[1]) - frac(a[1]) * frac(b[0]))


def _angle_from(ref, q):
    """Returns the angle of q from the unit direction ref (C++ angleFrom)."""
    return math.atan2(_cross_accurate(ref, q), _dot(ref, q))


def _signed_angle(a, b):
    return math.atan2(_cross_edge(a, b), _dot(a, b))


def _sin_half_over(m, du):
    """2 sin(m du / 2) / m, and du for m = 0."""
    return du if m == 0 else 2.0 * math.sin(0.5 * m * du) / m


def _exp_i_minus_one(x):
    """exp(i x) - 1, accurate for a small x."""
    return 2j * math.sin(0.5 * x) * cmath.exp(0.5j * x)


class _Denominator:
    """D(y) = a y0 + b y1 + 1, y relative to the star's centre."""

    def __init__(self, a=0.0, b=0.0):
        self.a, self.b = a, b

    def affine(self):
        return self.a == 0.0 and self.b == 0.0

    def at(self, y):
        return self.a * y[0] + self.b * y[1] + 1.0


def _asinh_diff(s0, s1):
    """Returns asinh(s1) - asinh(s0) = log((s1 + h1) / (s0 + h0)).

    Without cancellation when s0 and s1 are close and large.
    """
    if s0 < 0.0 and s1 < 0.0:
        return -_asinh_diff(-s0, -s1)
    if s0 >= 0.0 and s1 >= 0.0:
        h0, h1 = math.hypot(1.0, s0), math.hypot(1.0, s1)
        ratio = (s1 + h1) / (s0 + h0)
        if ratio < 0.5 or ratio > 2.0:  # far from 1: no cancellation
            return math.log(ratio)
        ds = s1 - s0
        return math.log1p((ds + (s1 + s0) * ds / (h0 + h1)) / (s0 + h0))
    return math.asinh(s1) - math.asinh(s0)


def _sec_squared_series(s0, s1, n, phi0, phi1):
    """Returns exp(i c) J_n, J_n = integral exp(i n u) sec^2(u) du, or None.

    The C++ secSquaredSeries (its comment has the error bound), phi0 and phi1
    being n u0 + c and n u1 + c: the asymptotic series, the terms
    -i^(k+1) A_k(s) exp(i n u) at both ends, A_k = P_k / n^(k+1), until a
    term's size is at most epsilon/2 (s1 - s0); None when n is too small.
    """
    if n < SERIES_MIN_RATIO * max(1.0, abs(s0), abs(s1)):
        return None
    tol = 0.5 * sys.float_info.epsilon * (s1 - s0)
    c = [0.0] * (SERIES_TERMS + 5)
    c[0] = c[2] = 1.0 / n
    t0, t1 = s0 * s0, s1 * s1
    sum0 = sum1 = 0j
    ik = 1 + 0j
    for k in range(SERIES_TERMS):
        parity = k % 2
        a0 = a1 = 0.0
        for j in range(k + 2, -1, -2):
            a0 = a0 * t0 + c[j]
            a1 = a1 * t1 + c[j]
        if parity:
            a0 *= s0
            a1 *= s1
        sum0 += ik * a0
        sum1 += ik * a1
        if abs(a0) + abs(a1) <= tol:
            return -1j * (sum1 * cmath.exp(1j * phi1)
                          - sum0 * cmath.exp(1j * phi0))
        for m in range(1 - parity, k + 4, 2):
            c[m] = ((m + 1) * c[m + 1]
                    + ((m - 1) * c[m - 1] if m >= 1 else 0.0)) / n
        for j in range(parity, k + 3, 2):
            c[j] = 0.0
        ik *= 1j
    return None


def _sec_squared_recurrence(s0, s1, n):
    """Returns J_n = integral exp(i n u) sec^2(u) du by the recurrence.

    The C++ secSquaredRecurrence, n >= 1.
    """
    du = math.atan2(s1 - s0, 1.0 + s0 * s1)
    ubar = math.atan(s0) + 0.5 * du
    h0, h1 = math.hypot(1.0, s0), math.hypot(1.0, s1)
    q = (s1 - s0) * (s1 + s0) / (1.0 + s0 * s0)
    k0 = complex(_asinh_diff(s0, s1))
    k1 = complex(du, 0.5 * math.log1p(q) if abs(q) < 0.5
                 else math.log(h1 / h0))
    j0 = complex(s1 - s0)
    j1 = k0 + 1j * ((s1 - s0) * (s1 + s0) / (h0 + h1))
    if n == 1:
        return j1
    odd = n % 2 == 1
    k, m = (k0, 0) if odd else (k1, 1)
    j, jm = (j1, 1) if odd else (j0, 0)
    while jm < n:
        while m < jm + 1:
            k = (2.0 * _sin_half_over(m + 1, du)
                 * cmath.exp(1j * (m + 1) * ubar) - k)
            m += 2
        j = 2.0 * k - j
        jm += 2
    return j


def _triangle_exp(q0, q1, n, theta_ref, ref):
    """Returns the integral of exp(i n theta') dA over the triangle O q0 q1.

    The closed form of the C++ triangleExp, n >= 1, signed, theta' relative
    to theta_ref (ref its unit vector): the asymptotic series for a large n,
    else the recurrence.
    """
    c = _cross_edge(q0, q1)
    if c == 0.0:
        return 0j
    length = math.hypot(q1[0] - q0[0], q1[1] - q0[1])
    t = ((q1[0] - q0[0]) / length, (q1[1] - q0[1]) / length)
    d = c / length
    sign = 1.0
    if d < 0.0:
        q0, q1 = q1, q0
        t = (-t[0], -t[1])
        d = -d
        sign = -1.0
    s0 = _dot(q0, t) / d
    s1 = s0 + length / d
    series = _sec_squared_series(s0, s1, n, n * _angle_from(ref, q0),
                                 n * _angle_from(ref, q1))
    if series is not None:
        return sign * 0.5 * d * d * series
    alpha = math.atan2(-t[0], t[1])
    jn = _sec_squared_recurrence(s0, s1, n)
    return (cmath.exp(-1j * n * theta_ref)
            * (sign * 0.5 * d * d * cmath.exp(1j * n * alpha) * jn))


def _edge_sums(q0, q1, n, d0, d1, ref):
    """(area, wave) of one edge with the weight 1 / D^2 (the C++ edgeSums)."""
    c = _cross_edge(q0, q1)
    if c == 0.0:
        return 0.0, 0j
    area = 0.5 * c / (d0 * d1)
    if n == 0:
        return area, 0j
    dq = (q1[0] - q0[0], q1[1] - q0[1])
    length = math.hypot(dq[0], dq[1])
    d = abs(c) / length
    t_star = -_dot(q0, dq) / (length * length)
    s0 = -t_star * length / d
    s1 = (1.0 - t_star) * length / d
    ts = [0.0]
    if s0 < 0.0 < s1:
        ts.append(t_star)
    s_max = max(abs(s0), abs(s1))
    v = 1.0
    while v <= s_max and len(ts) < 128:
        if s0 < v < s1:
            ts.append(t_star + v * d / length)
        if s0 < -v < s1:
            ts.append(t_star - v * d / length)
        v *= 2.0
    ts.append(1.0)
    ts = sorted(min(1.0, max(0.0, t)) for t in ts)
    max_angle = min(1.0 / n, math.pi / 8)
    orientation = 1.0 if c > 0.0 else -1.0
    total = 0j
    # a node's angle: q0's plus the angle from q0 to the node (C++ edgeSums)
    theta0 = _angle_from(ref, q0)
    qq, qd = _dot(q0, q0), _dot(q0, dq)
    for ta, tb in zip(ts[:-1], ts[1:]):
        if tb <= ta:
            continue
        pa = (q0[0] + ta * dq[0], q0[1] + ta * dq[1])
        pb = (q0[0] + tb * dq[0], q0[1] + tb * dq[1])
        span = abs(_signed_angle(pa, pb))
        m = max(1, int(math.ceil(span / max_angle)))
        theta_a = math.atan2(pa[1], pa[0])
        u0 = ta
        for j in range(1, m + 1):
            u1 = tb
            if j < m:
                theta = theta_a + orientation * span * j / m
                e = (math.cos(theta), math.sin(theta))
                u1 = min(tb, max(ta, _cross(q0, e) / _cross(e, dq)))
            half_width, mid = 0.5 * (u1 - u0), 0.5 * (u0 + u1)
            acc = 0j
            for x, w in zip(*GL8):
                tt = mid + half_width * x
                den = d0 + tt * (d1 - d0)
                theta_rel = theta0 + math.atan2(tt * c, qq + tt * qd)
                acc += w * _exp_i_minus_one(n * theta_rel) / (den * den)
            total += acc * half_width
            u0 = u1
    return area, 0.5 * c * total


def _arc_sums(r, t0, dtheta, n, den, theta_ref):
    """(area, wave) of one arc (the C++ arcSums).

    t0 is the start vertex's angle relative to theta_ref (_angle_from).
    """
    if den.affine():
        area = 0.5 * r * r * dtheta
        if n == 0:
            return area, 0j
        return area, 0.5 * r * r * (
            _sin_half_over(n, dtheta) * cmath.exp(1j * n * (t0 + 0.5 * dtheta))
            - dtheta)
    max_angle = min(1.0 / max(n, 1), math.pi / 8)
    m = max(1, int(math.ceil(abs(dtheta) / max_angle)))
    h = dtheta / m
    area, wave = 0.0, 0j
    for j in range(m):
        mid = t0 + (j + 0.5) * h
        for x, w in zip(*GL8):
            theta_rel = mid + 0.5 * h * x
            theta = theta_ref + theta_rel  # for the position only
            d = den.at((r * math.cos(theta), r * math.sin(theta)))
            area += w / (d * d)
            if n != 0:
                wave += w * _exp_i_minus_one(n * theta_rel) / (d * d)
    f = 0.5 * r * r * 0.5 * h
    return area * f, wave * f


def _clip_segment(q0, q1, r):
    """Splits q0 -> q1 by the circle of radius r about the origin.

    Returns:
        A list of (inside, a, b), in order along the segment.
    """
    if math.isinf(r):
        return [(True, q0, q1)]
    if r <= 0.0:
        return [(False, q0, q1)]
    dq = (q1[0] - q0[0], q1[1] - q0[1])
    a = _dot(dq, dq)
    if a == 0.0:
        return []
    b = _dot(q0, dq)
    cc = _dot(q0, q0) - r * r
    disc = b * b - a * cc
    if disc <= 0.0:
        return [(False, q0, q1)]
    sq = math.sqrt(disc)
    if b >= 0.0:
        k = -(b + sq)
        ta, tb = k / a, (cc / k if k != 0.0 else 0.0)
    else:
        k = -b + sq
        ta, tb = cc / k, k / a
    if ta > tb:
        ta, tb = tb, ta
    if tb <= 0.0 or ta >= 1.0:
        return [(False, q0, q1)]
    pa = (q0[0] + ta * dq[0], q0[1] + ta * dq[1]) if ta > 0.0 else q0
    pb = (q0[0] + tb * dq[0], q0[1] + tb * dq[1]) if tb < 1.0 else q1
    pieces = []
    if ta > 0.0:
        pieces.append((False, q0, pa))
    pieces.append((True, pa, pb))
    if tb < 1.0:
        pieces.append((False, pb, q1))
    return pieces


def _region_sums(poly, r, n, theta_ref, den):
    """Returns (area, wave, clipped) of the polygon clipped to a disc.

    The C++ regionSums, for the disc of radius r.
    """
    if r <= 0.0:
        return 0.0, 0j, False
    ref = (math.cos(theta_ref), math.sin(theta_ref))
    area, wave, clipped = 0.0, 0j, False
    np_ = len(poly)
    for k in range(np_):
        for inside, a, b in _clip_segment(poly[k], poly[(k + 1) % np_], r):
            if inside:
                c = _cross_edge(a, b)
                if (den.affine()
                        and n * abs(math.atan2(c, _dot(a, b)))
                        > CLOSED_FORM_SPAN):
                    s_area = 0.5 * c
                    s_wave = _triangle_exp(a, b, n, theta_ref, ref) - s_area
                else:
                    s_area, s_wave = _edge_sums(a, b, n, den.at(a), den.at(b),
                                                ref)
            else:
                clipped = True
                s_area, s_wave = _arc_sums(r, _angle_from(ref, a),
                                           _signed_angle(a, b), n, den,
                                           theta_ref)
            area += s_area
            wave += s_wave
    return area, wave, clipped


def _binary_sectors(p, poly, r):
    """Returns the binary star's integral over the polygon clipped to a disc.

    The C++ binarySectors: the integral of sign(cos(N theta + phase)) =
    sign(sin(N theta + phase + pi/2)), exactly, over the disc of radius r.
    """
    if r <= 0.0:
        return 0.0
    n, phase = p.cycles, p.phase + 0.5 * math.pi
    total = 0.0
    np_ = len(poly)
    for k in range(np_):
        for inside, a, b in _clip_segment(poly[k], poly[(k + 1) % np_], r):
            theta_a = math.atan2(a[1], a[0])
            dtheta = _signed_angle(a, b)
            if dtheta == 0.0:
                continue
            lo = min(theta_a, theta_a + dtheta)
            hi = max(theta_a, theta_a + dtheta)
            k0 = math.floor((n * lo + phase) / math.pi) + 1
            k1 = math.ceil((n * hi + phase) / math.pi) - 1
            cuts = max(0, k1 - k0 + 1)
            dq = (b[0] - a[0], b[1] - a[1])
            prev, t0 = a, theta_a
            for j in range(cuts + 1):
                t1, nxt = theta_a + dtheta, b
                if j < cuts:
                    kk = k0 + j if dtheta > 0.0 else k1 - j
                    t1 = (kk * math.pi - phase) / n
                    e = (math.cos(t1), math.sin(t1))
                    t = _cross(a, e) / _cross(e, dq)
                    nxt = (a[0] + t * dq[0], a[1] + t * dq[1])
                mid = math.sin(n * 0.5 * (t0 + t1) + phase)
                sgn = 1.0 if mid > 0.0 else -1.0
                total += sgn * (0.5 * _cross_edge(prev, nxt) if inside
                                else 0.5 * r * r * (t1 - t0))
                prev, t0 = nxt, t1
    return total


def _centred_area(poly):
    """The signed area, with the vertices relative to their mean."""
    np_ = len(poly)
    gx = sum(q[0] for q in poly) / np_
    gy = sum(q[1] for q in poly) / np_
    a = 0.0
    for k in range(np_):
        p, q = poly[k], poly[(k + 1) % np_]
        a += (p[0] - gx) * (q[1] - gy) - (p[1] - gy) * (q[0] - gx)
    return 0.5 * a


def _mean_over_centred_polygon(p, poly, den, kappa, weighted_area):
    """The C++ meanOverCentredPolygon."""
    gx = sum(q[0] for q in poly)
    gy = sum(q[1] for q in poly)
    theta_ref = math.atan2(gy, gx) if (gx != 0.0 or gy != 0.0) else 0.0
    n = 0 if p.binary else p.cycles
    o_area, o_wave, o_clipped = _region_sums(poly, p.r_max, n, theta_ref, den)
    i_area, i_wave, _ = _region_sums(poly, p.r_min, n, theta_ref, den)
    sgn = 1.0 if weighted_area > 0.0 else -1.0
    area = abs(weighted_area)
    a_max = sgn * (kappa * o_area if o_clipped else weighted_area)
    a_min = sgn * kappa * i_area
    if p.binary:
        wave = sgn * (_binary_sectors(p, poly, p.r_max)
                      - _binary_sectors(p, poly, p.r_min))
    else:
        g = cmath.exp(1j * p.cycles * theta_ref) * (
            sgn * (a_max - a_min) + kappa * (o_wave - i_wave))
        wave = sgn * (cmath.exp(1j * p.phase) * g).real
    return (p.outer * (area - a_max) + p.inner * a_min
            + p.mean * (a_max - a_min) + p.amplitude * wave) / area


def value(p, x, y):
    """Returns the chart at the point (x, y), as the C++ value()."""
    dx, dy = x - p.cx, y - p.cy
    r = math.hypot(dx, dy)
    if r < p.r_min:
        return p.inner
    if r > p.r_max:
        return p.outer
    if r == 0.0:
        return p.mean
    s = math.cos(p.cycles * math.atan2(dy, dx) + p.phase)
    if p.binary:
        s = 1.0 if s > 0.0 else (-1.0 if s < 0.0 else 0.0)
    return p.mean + p.amplitude * s


def local_frequency(p, x, y):
    """Returns the local frequency at (x, y), as the C++ localFrequency().

    Returns:
        (f, fx, fy): f = cycles / (2 pi r), in cycles per unit, and its
        vector, along e_theta; infinite at the centre.
    """
    dx, dy = x - p.cx, y - p.cy
    r2 = dx * dx + dy * dy
    if r2 == 0.0:
        return (math.inf, math.inf, math.inf)
    k = p.cycles / (TWO_PI * r2)
    return (p.cycles / (TWO_PI * math.sqrt(r2)), -dy * k, dx * k)


def mean_over_polygon(p, pts):
    """Returns the exact mean over a simple polygon (C++ meanOverPolygon).

    Args:
        p: the chart.
        pts: a sequence of at least 3 (x, y) vertices, in chart
            coordinates, in either orientation.

    Returns:
        The mean, or the value at the first vertex if the area is 0.
    """
    poly = [(x - p.cx, y - p.cy) for x, y in pts]
    area = _centred_area(poly)
    if area == 0.0:
        return value(p, *pts[0])
    return _mean_over_centred_polygon(p, poly, _Denominator(), 1.0, area)


def mean_over_parallelogram(p, x, y, e1, e2):
    """Returns the exact mean over the parallelogram (x, y) +- e1/2 +- e2/2.

    The C++ meanOverParallelogram, with its tensor Gauss-Legendre fast path
    up to the phase span TENSOR_SPAN.
    """
    rad = 0.5 * math.hypot(abs(e1[0]) + abs(e2[0]), abs(e1[1]) + abs(e2[1]))
    dist = math.hypot(x - p.cx, y - p.cy)
    if (not p.binary and dist > rad and dist - rad > p.r_min
            and dist + rad < p.r_max
            and (max(p.cycles, TENSOR_MIN_CYCLES) * 2.0 * math.asin(rad / dist)
                 <= TENSOR_SPAN)):
        xs, ws = GL8
        acc = 0.0
        for xi, wi in zip(xs, ws):
            for xj, wj in zip(xs, ws):
                px = x + 0.5 * xi * e1[0] + 0.5 * xj * e2[0]
                py = y + 0.5 * xi * e1[1] + 0.5 * xj * e2[1]
                acc += wi * wj * math.cos(
                    p.cycles * math.atan2(py - p.cy, px - p.cx) + p.phase)
        return p.mean + p.amplitude * acc * 0.25
    ux, uy = x - p.cx, y - p.cy
    h1x, h1y, h2x, h2y = 0.5 * e1[0], 0.5 * e1[1], 0.5 * e2[0], 0.5 * e2[1]
    poly = [(ux - h1x - h2x, uy - h1y - h2y), (ux + h1x - h2x, uy + h1y - h2y),
            (ux + h1x + h2x, uy + h1y + h2y), (ux - h1x + h2x, uy - h1y + h2y)]
    area = _centred_area(poly)
    if area == 0.0:
        return value(p, x, y)
    return _mean_over_centred_polygon(p, poly, _Denominator(), 1.0, area)


def mean_over_box_homography(p, H, x0, y0, x1, y1):
    """Returns the exact mean over an image-space box of a perspective view.

    The C++ meanOverBoxHomography: the box filter of the output pixel
    [x0, x1] x [y0, y1], not the uniform mean over its chart-space
    preimage (which mean_over_polygon gives).

    Args:
        p: the chart.
        H: the homography from chart to image, 3x3 nested sequences, row
            major.
        x0, y0, x1, y1: the box, in image coordinates.

    Returns:
        The mean; NaN if the denominator h31 x + h32 y + h33 is not
        positive at the star's centre and at the box's preimage corners, or
        for the binary star under perspective; the value at the preimage of
        the box's centre for a box of zero area.
    """
    a, b = H[0][0], H[0][1]
    c = H[0][0] * p.cx + H[0][1] * p.cy + H[0][2]
    d, e = H[1][0], H[1][1]
    f = H[1][0] * p.cx + H[1][1] * p.cy + H[1][2]
    g, h = H[2][0], H[2][1]
    i = H[2][0] * p.cx + H[2][1] * p.cy + H[2][2]
    affine = g == 0.0 and h == 0.0
    if (p.binary and not affine) or not i > 0.0:
        return math.nan
    adj = ((e * i - f * h, -(b * i - c * h), b * f - c * e),
           (-(d * i - f * g), a * i - c * g, -(a * f - c * d)),
           (d * h - e * g, -(a * h - b * g), a * e - b * d))
    det = a * adj[0][0] + b * adj[1][0] + c * adj[2][0]

    def preimage(X, Y):
        # None, before any division, unless D(y) = det / w is positive
        w = adj[2][0] * X + adj[2][1] * Y + adj[2][2]
        if not w * det > 0.0:
            return None
        return ((adj[0][0] * X + adj[0][1] * Y + adj[0][2]) / w,
                (adj[1][0] * X + adj[1][1] * Y + adj[1][2]) / w)

    poly = []
    for X, Y in ((x0, y0), (x1, y0), (x1, y1), (x0, y1)):
        q = preimage(X, Y)
        if q is None:
            return math.nan
        poly.append(q)
    area = (x1 - x0) * (y1 - y0)
    if area == 0.0:
        # D is linear: positive at the corners, so at the centre
        q = preimage(0.5 * (x0 + x1), 0.5 * (y0 + y1))
        return value(p, p.cx + q[0], p.cy + q[1])
    if affine:
        return _mean_over_centred_polygon(p, poly, _Denominator(), 1.0,
                                          _centred_area(poly))
    return _mean_over_centred_polygon(p, poly, _Denominator(g / i, h / i),
                                      det / (i * i * i), area)


def mean_over_row(p, A, y, x0, x1, aperture):
    """Returns a row of pixels of an affine view (C++ meanOverRow).

    Args:
        p: the chart.
        A: the pixel-to-chart map, 2x3 nested sequences: chart = A (x, y, 1).
        y: the row.
        x0, x1: the pixels x0 <= x < x1, centred at (x + 0.5, y + 0.5).
        aperture: the footprint's scale about the pixel's centre (1: the
            full pixel; the fill factor is aperture^2).

    Returns:
        The list of the x1 - x0 means.
    """
    e1 = (A[0][0] * aperture, A[1][0] * aperture)
    e2 = (A[0][1] * aperture, A[1][1] * aperture)
    yc = y + 0.5
    out = []
    for x in range(x0, x1):
        xc = x + 0.5
        out.append(mean_over_parallelogram(
            p, A[0][0] * xc + A[0][1] * yc + A[0][2],
            A[1][0] * xc + A[1][1] * yc + A[1][2], e1, e2))
    return out
