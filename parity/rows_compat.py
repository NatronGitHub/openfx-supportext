#!/usr/bin/env python3
# ***** BEGIN LICENSE BLOCK *****
# This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
# (C) 2018-2026 The Natron developers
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
"""Rows (compat)'s reference renders, and the test table made from them.

Downscale Filtering's Rows (compat) reproduces the reference host's Rows,
its defects included (doc/filtering.md, "Rows (compat)"), and
functional_rows_compat checks it against the reference host's own 32-bit
float renders, stored in tests/cmake/functional/rows_compat.inc. This script
makes that file, in four steps, from black-box renders only (the host's own
nodes and its Python API):

  rows_compat.py jobs DIR [MISC_CASES]
      writes the capture jobs DIR/jobs/<job>.json: the scenes (format, source
      expressions, crop, node, knobs, sampled window). MISC_CASES is
      <openfx-misc>/tests/nuke, whose Transform, CornerPin2D and Card3D cases
      make the job misc (skipped without it).
  rows_compat.py render DIR JOB...
      renders each scene of each job in the reference host, through
      refhost.py ($REFHOST_RUN): for each job, it writes the loader
      DIR/render_<job>.py, which calls capture() on DIR/jobs/<job>.json
      inside the host, and runs it with its log in DIR/render_<job>.log.
      capture() writes DIR/<job>.json, with the values of every pixel of the
      scene's window, read with Node.sample() at pixel centres (32-bit
      floats, stored as JSON doubles), and the scene's 32-bit float OpenEXR
      render in DIR/exr/<job>/. The step stops at the first job that fails.
  rows_compat.py scenes DIR JOB...
      writes DIR/measure/<job>.txt, the scenes for rows_compat_measure
      (tests/cmake/tools, built on demand), with the inverse transform of each
      in pixels: a Transform's from its knobs, a CornerPin2D's from its pins,
      a Card3D's from its card knobs (the matrix of openfx-misc's Card3D).
      Then, for each job: rows_compat_measure DIR/measure/<job>.txt >
      DIR/measure/<job>.out.
  rows_compat.py inc DIR OUT
      writes OUT (rows_compat.inc) from DIR/<job>.json and the measurements:
      the scenes of SCENES below, each with its samples (every pixel where
      Rows (compat) differs from the reference by more than 1e-5, up to
      ROWS_MAX of those where only Rows does, and every STEP-th pixel along x
      and y), and the twins of the scenes where Rows (compat) still differs
      (kResiduals: the pixels past 1e-5 and a bound just above the largest
      difference, 5 % over it, rounded up to two digits). The samples depend
      on the implementation at the time: regenerate after a change to
      Rows (compat), and check the twins on every CI platform.

  rows_compat.py infinc DIR OUT
      writes OUT (rows_compat_inf.inc) from DIR/<job>.json and
      DIR/measure/<job>.out (the scenes and rows_compat_measure steps) of the
      jobs inf and reach: the scenes of non-finite (and large) samples and
      the reference's red channel over their window (the only channel that
      holds them). Rows (compat) must render each of them as the reference
      does, per pixel and through the row buffer (the same NaN or infinity,
      or within 1e-5): it raises a ValueError at the first pixel where it
      doesn't.

jobs, scenes, inc and infinc need numpy; render needs the reference host,
through $REFHOST_RUN (refhost.py). Inside the host, rows_compat.py capture
DIR/jobs/<job>.json runs one job's capture by hand.
"""
import json
import math
import os
import re
import sys
import time

try:
    import numpy as np
except ImportError:  # render and capture don't need it
    np = None

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import refhost  # pylint: disable=wrong-import-position

TOLERANCE = 1e-5
STEP = 4
# at most this many of the pixels where only Rows differs, evenly spaced
ROWS_MAX = 60
FILTERS = ('impulse', 'box', 'linear', 'cubic', 'Keys', 'Simon', 'Rifman',
           'Mitchell', 'Parzen', 'notch', 'Lanczos4', 'Lanczos6',
           'Sinc4')  # FilterEnum's order
FILTER_ENUMS = {'impulse': 'Impulse', 'linear': 'Bilinear', 'cubic': 'Cubic',
                'Keys': 'Keys', 'Simon': 'Simon', 'Rifman': 'Rifman',
                'Mitchell': 'Mitchell', 'Parzen': 'Parzen', 'notch': 'Notch',
                'Lanczos4': 'Lanczos4', 'Lanczos6': 'Lanczos6',
                'Sinc4': 'Sinc4'}
# the reference's Clamp: negatives clipped (rows_compat_measure's clamp 3)
CLAMP = 3
PAR1615 = 1.0666666666666667
# the seconds that the reference host may take for one job (render)
RENDER_TIMEOUT = 1800

# ----------------------------------------------------------------------------
# jobs


def _tr(name, knobs, filt='cubic', fmt=(32, 32, 1.), src=None, crop=None,
        sample=(-4, -4, 36, 36)):
    """A Transform scene of knobs, Black Outside and no Clamp.

    Args:
        name: the scene's name.
        knobs: the Transform's knobs, besides filter, black_outside and clamp.
        filt: the filter's name, as the reference's filter knob takes it.
        fmt: the format, (width, height, pixel aspect ratio).
        src: the four source expressions, R, G, B and A (default RAMPS32).
        crop: the Crop box of the source, [x1, y1, x2, y2], or None.
        sample: the window sampled, (x1, y1, x2, y2).

    Returns:
        The scene, as the capture jobs hold it.
    """
    k = dict(knobs)
    k['filter'] = filt
    k['black_outside'] = True
    k['clamp'] = False
    return {'name': name, 'format': list(fmt), 'source': src or RAMPS32,
            'crop': crop, 'node': 'Transform', 'knobs': k,
            'sample': list(sample)}


# the source of functional_rows_reference: R, G ramps, B one white pixel at
# (16, 16), A = 1
RAMPS32 = ['(x + 0.5) / 32', '(y + 0.5) / 32', '(x == 16 && y == 16) ? 1 : 0',
           '1']
CHECK = 'fmod(floor(x / 4) + floor(y / 4), 2)'
CARD48 = ['(x + 0.5) / 48', '(y + 0.5) / 48', '0.5', '1']
# the perspectives of D6 (output to source, in pixels), from the
# contributor's tests
KEY = [0.8255638645163346, 0.020639096612908338, -5.035939573549639,
       -0.23371092638547672, 1.324361916184368, -3.895182106424612,
       -0.013409992808071619, -0.002308456934537244, 1.0]
MILD = [3.9752544606585576, -0.20922391898202997, -37.241857578801216,
        0.1793347876988824, 3.586695753977646, -44.83369692472057,
        0.008489485704780851, -0.0008316753139574417, 1.0]
WIDE = [2.925269760658717, -0.7313174401646794, -7.3131744016467914,
        0.11025587361261385, 1.5435822305765943, -9.70251687791002,
        0.012660236748738006, -0.01136764226658354, 1.0]


def _pins(h, w, ht):
    """The CornerPin2D pins of the output-to-source homography h.

    Args:
        h: the homography, nine numbers in row order.
        w: the format's width.
        ht: the format's height.

    Returns:
        The knobs from1 to from4 (the format's corners) and to1 to to4 (their
        images through the inverse of h).
    """
    hi = np.linalg.inv(np.array(h, float).reshape(3, 3))
    out = {}
    for i, (x, y) in enumerate(((0, 0), (w, 0), (w, ht), (0, ht))):
        p = hi @ np.array([x, y, 1.])
        out['from%d' % (i + 1)] = [x, y]
        out['to%d' % (i + 1)] = [float(p[0] / p[2]), float(p[1] / p[2])]
    return out


def _cp(name, h, w, ht, filt='cubic', crop=None):
    """A CornerPin2D scene of the homography h, on a checker and ramps.

    Args:
        name: the scene's name.
        h: the output-to-source homography in pixels, nine numbers.
        w: the format's width.
        ht: the format's height.
        filt: the filter's name.
        crop: the Crop box of the source, or None.

    Returns:
        The scene, with h itself as 'H' (scene_h() uses it as it is).
    """
    k = _pins(h, w, ht)
    k['filter'] = filt
    k['black_outside'] = True
    k['clamp'] = False
    src = [CHECK, '(x + 0.5) / %d' % w, '(y + 0.5) / %d' % ht, '1']
    return {'name': name, 'format': [w, ht, 1.], 'source': src, 'crop': crop,
            'node': 'CornerPin2D', 'knobs': k,
            'sample': [-2, -2, w + 2, ht + 2], 'H': h}


def _line(name, n, k, nf, sample=(256 - 9, 256, 256 + 10, 257)):
    """A downscale by n about (256, 256) of the vertical line at x = 256 + k.

    Args:
        name: the scene's name.
        n: the downscale factor.
        k: the line's offset from x = 256.
        nf: the filter's name.
        sample: the window sampled.

    Returns:
        The scene, on 512 x 512, with no OpenEXR render ('noexr').
    """
    line = 'x == %d ? 1 : 0' % (256 + k)
    src = [line, '0', '0', line]
    s = _tr(name, {'scale': 1. / n, 'center': [256, 256]}, nf,
            fmt=(512, 512, 1.), src=src, sample=sample)
    s['noexr'] = True
    return s


# the sources of the job inf: the red channel holds non-finite samples about
# (13, 13), isolated or side by side, on backgrounds of 0, 0.25 and a ramp
# (the reference's Expression node takes inf and nan); G a ramp, B 0.5, A 1
INF_SOURCES = (
    ('pinf0', '(x == 13 && y == 13) ? inf : 0'),
    ('pinf2', '(x >= 13 && x <= 14 && y == 13) ? inf : 0'),
    ('pinframp', '(x == 13 && y == 13) ? inf : (x + 0.5) / 32'),
    ('ninf25', '(x == 13 && y == 13) ? -(inf) : 0.25'),
    ('pninf',
     '(x == 13 && y == 13) ? inf : ((x == 14 && y == 13) ? -(inf) : 0)'),
    ('nan0', '(x == 13 && y == 13) ? nan : 0'))
# the downscales of the job inf, about the centre of the 32 x 32 format
INF_TRANSFORMS = (
    ('s2', {'scale': .5, 'center': [16, 16]}),
    ('s3', {'scale': 1. / 3, 'center': [16, 16]}),
    ('s8', {'scale': .125, 'center': [16, 16]}),
    ('r30s3', {'rotate': 30, 'scale': 1. / 3, 'center': [16, 16]}))
INF_FILTERS = ('cubic', 'impulse', 'linear', 'Mitchell', 'Lanczos4')
# the window of the job inf: every non-finite pixel of the reference's
# renders, and their finite neighbours
INF_WINDOW = (12, 12, 20, 20)


def inf_scenes():
    """The scenes of the job inf.

    Returns:
        For each of INF_SOURCES, its downscales (INF_TRANSFORMS) with each of
        INF_FILTERS, then its downscale by 2 with Cubic and Clamp; named
        <source>/<downscale>/<filter>[/clamp], with no OpenEXR render.
    """
    out = []
    for sname, expr in INF_SOURCES:
        src = [expr, '(y + 0.5) / 32', '0.5', '1']
        cases = [(tn, k, nf, False) for tn, k in INF_TRANSFORMS
                 for nf in INF_FILTERS]
        cases.append(INF_TRANSFORMS[0] + ('cubic', True))
        for tn, k, nf, clamp in cases:
            sc = _tr('%s/%s/%s%s' % (sname, tn, nf, '/clamp' if clamp else ''),
                     k, nf, src=src, sample=INF_WINDOW)
            sc['knobs']['clamp'] = clamp
            sc['noexr'] = True
            out.append(sc)
    return out


# the sources of the job reach: an infinite sample (as pinf0 of INF_SOURCES),
# a large finite one, 1e30, at (13, 13), and each pixel's index x + 32 y (the
# pixel that Impulse reads); G, B and A as in the job inf
REACH_SOURCES = {
    'pinf0': dict(INF_SOURCES)['pinf0'],
    'big0': '(x == 13 && y == 13) ? 1e30 : 0',
    'code': 'x + 32 * y'}
# the cases of the job reach, which pin where the reference reads samples of
# weight 0 (doc/filtering.md, "Rows (compat)", infinite samples): (source,
# name, knobs, filters). Along the row, a downscale by 2 about a centre that
# puts the sample 127.68 entries before or after the output pixel (read), or
# 128 entries (not); Lanczos6 191.68 entries; Mitchell's and Parzen's weights
# at the entry -128, with the large sample too; across the row, the same; a
# step of nearly one source pixel along the row (64 entries per pixel: one
# entry later on the side after the sample), a flip, an upscale; a step of
# exactly one pixel (no sample of weight 0 read along the row); a slope (the
# samples of weight 0 across the row are read): rotations, a skew of y, and a
# skew of x, which has none. Then Impulse (OfxsFilterRowsCompatTraits::
# impulseEdges): ties on translations by half pixels (the lower pixel) and on
# a downscale (the upper one), the edge repeated up to half a pixel beyond the
# source on a skew of x, and, without Black Outside (black_outside False), the
# line of a skew of y stopped one pixel beyond the source; each with its window
# where it is not REACH_WINDOW (source, name, knobs, filters, window)
REACH_CASES = (
    ('pinf0', 's2cx15.49', {'scale': .5, 'center': [15.49, 16]},
     ('cubic', 'Mitchell', 'Lanczos6')),
    ('pinf0', 's2cx15.51', {'scale': .5, 'center': [15.51, 16]},
     ('cubic', 'Mitchell', 'Lanczos6')),
    ('pinf0', 's2c15.5', {'scale': .5, 'center': [15.5, 15.5]},
     ('cubic', 'Keys')),
    ('big0', 's2cx15.51', {'scale': .5, 'center': [15.51, 16]},
     ('Mitchell', 'Parzen')),
    ('pinf0', 's2cy15.51', {'scale': .5, 'center': [16, 15.51]},
     ('Mitchell', 'Parzen', 'Keys')),
    ('pinf0', 'sx1.001', {'scale': [1. / 1.001, 1. / 1.001],
                          'center': [16, 16]}, ('cubic',)),
    ('pinf0', 'sxm1', {'scale': [-1., 1.], 'center': [16, 16]}, ('cubic',)),
    ('pinf0', 's0.5', {'scale': 2., 'center': [16, 16]}, ('cubic',)),
    ('pinf0', 't0.5', {'translate': [.5, .5]}, ('cubic',)),
    ('pinf0', 'sx1sy2', {'scale': [1., .5], 'center': [16, 16]}, ('Keys',)),
    ('pinf0', 'r30', {'rotate': 30, 'center': [16, 16]}, ('cubic',)),
    ('pinf0', 'r30ty0.6', {'rotate': 30, 'translate': [0., .6],
                           'center': [16, 16]}, ('cubic',)),
    ('pinf0', 'r30ty0.7', {'rotate': 30, 'translate': [0., .7],
                           'center': [16, 16]}, ('cubic',)),
    ('pinf0', 'r90', {'rotate': 90, 'center': [16, 16]}, ('cubic',)),
    ('pinf0', 'ky0.3', {'skewY': .3, 'center': [16, 16]}, ('cubic',)),
    ('pinf0', 'kx0.3', {'skewX': .3, 'center': [16, 16]}, ('cubic',)),
    ('code', 't0.5x0', {'translate': [.5, 0.]}, ('impulse',)),
    ('code', 't0x-0.5', {'translate': [0., -.5]}, ('impulse',)),
    ('code', 't1.5x0', {'translate': [1.5, 0.]}, ('impulse',)),
    ('code', 's0.5', {'scale': .5, 'center': [16, 16]}, ('impulse',)),
    ('code', 'kx0.5', {'skewX': .5, 'center': [16, 16]}, ('impulse',),
     (20, 2, 30, 12)),
    ('code', 'ky0.5', {'skewY': .5, 'center': [16, 16],
                       'black_outside': False}, ('impulse',), (20, 2, 30, 8)))
# the window of the job reach: the pixels that read the sample, in every case
REACH_WINDOW = (10, 10, 22, 22)


def reach_scenes():
    """The scenes of the job reach.

    Returns:
        For each of REACH_CASES, a scene per filter, named
        <source>/<name>/<filter>, with no OpenEXR render, on its window.
    """
    out = []
    for sname, name, knobs, filters, *window in REACH_CASES:
        src = [REACH_SOURCES[sname], '(y + 0.5) / 32', '0.5', '1']
        k = {n: v for n, v in knobs.items() if n != 'black_outside'}
        for nf in filters:
            sc = _tr('%s/%s/%s' % (sname, name, nf), k, nf, src=src,
                     sample=window[0] if window else REACH_WINDOW)
            sc['knobs']['black_outside'] = knobs.get('black_outside', True)
            sc['noexr'] = True
            out.append(sc)
    return out


def make_jobs(misc_cases=None):
    """The capture jobs.

    Args:
        misc_cases: the directory of openfx-misc's tests/nuke cases package,
            or None to leave out the job misc.

    Returns:
        {job: [scene]}, each scene as _tr() makes it (with, in misc, the
        case's OFX parameters as 'ofx' and its compared region as 'region').
    """
    jobs = {}
    c = [16.2, 15.9]
    # rows: the scenes of rows_reference.inc, sampled over the whole output
    # and beyond
    rows = [_tr('translate/cubic', {'translate': [.3, .6]}),
            _tr('scale/cubic', {'scale': [.7, .55], 'center': c}),
            _tr('skew/cubic', {'skewX': .3, 'skewY': -.15, 'center': c}),
            _tr('rotate30/cubic', {'rotate': 30, 'center': c}),
            _tr('rotate75/cubic', {'rotate': 75, 'center': c})]
    for nf in ('impulse', 'linear', 'Keys', 'Simon', 'Rifman', 'Mitchell',
               'Parzen', 'notch', 'Lanczos4', 'Lanczos6', 'Sinc4'):
        rows.append(_tr('rotate30/' + nf, {'rotate': 30, 'center': c}, nf))
    for nf in ('Mitchell', 'Lanczos4', 'Lanczos6', 'Sinc4'):
        rows += [_tr('translate/' + nf, {'translate': [.3, .6]}, nf),
                 _tr('scale/' + nf, {'scale': [.7, .55], 'center': c}, nf)]
    rows += [_tr('edge/Mitchell', {'scale': .5, 'center': [0, 0]}, 'Mitchell'),
             _tr('edge/Lanczos4', {'scale': .45, 'center': [0, 0]},
                 'Lanczos4'),
             _tr('pixel/rotate30/cubic',
                 {'rotate': 30, 'center': [16.5, 16.5]}),
             _tr('par/rotate30/cubic', {'rotate': 30, 'center': c},
                 fmt=(32, 32, PAR1615)),
             _tr('edge/rotate30/scale0.25/cubic',
                 {'rotate': 30, 'scale': .25, 'center': [16, 16]}),
             _tr('edge/rotate45/scale0.1/cubic',
                 {'rotate': 45, 'scale': .1, 'center': [16, 16]})]
    jobs['rows'] = rows
    # card: rotated and scaled cards, the same source; the cut on a pixel
    # edge; scale sweeps
    card = []
    for r in (15, 30, 45):
        for s in (.5, .25, .1):
            card.append(_tr('card/rotate%d/scale%g/cubic' % (r, s),
                            {'rotate': r, 'scale': s, 'center': [16, 16]}))
    for nf in ('Lanczos4', 'Sinc4', 'Keys'):
        for s in (.5, .25):
            card.append(_tr('card/rotate45/scale%g/%s' % (s, nf),
                            {'rotate': 45, 'scale': s, 'center': [16, 16]},
                            nf))
    card += [_tr('card/par/rotate30/scale0.1/cubic',
                 {'rotate': 30, 'scale': .1, 'center': [16, 16]},
                 fmt=(32, 32, PAR1615)),
             _tr('par/rotate75/cubic', {'rotate': 75, 'center': c},
                 fmt=(32, 32, PAR1615)),
             _tr('par/rotate75/cubic/checker', {'rotate': 75, 'center': c},
                 fmt=(32, 32, PAR1615),
                 src=[CHECK, '(x + 0.5) / 32', '(y + 0.5) / 32', '1'])]
    for s, t in ((.5, [.5, .5]), (.5, [.5, 0]), (.5, [0, .5]),
                 (.25, [.25, .25]), (.5, [0, 0])):
        card.append(_tr('cut/scale%g/translate%g,%g/cubic' % (s, t[0], t[1]),
                        {'scale': s, 'translate': t, 'center': [0, 0]}))
    for s in (.7, .55, .4):
        for cc in ([16, 16], c):
            card.append(_tr('sweep/scale%g/c%g,%g/cubic' % (s, cc[0], cc[1]),
                            {'scale': s, 'center': cc}))
            card.append(_tr('sweep/scale%g/c%g,%g/Sinc4' % (s, cc[0], cc[1]),
                            {'scale': s, 'center': cc}, 'Sinc4'))
    jobs['card'] = card
    # trans: sub-pixel translations of an opaque card, Black Outside; beyond
    # pure translations
    trans = []
    for t in ((0, .25), (0, .5), (.1, 0), (.25, 0), (.5, .25), (.3, .6),
              (-.3, -.6), (1, .25), (.25, 1), (2, 0), (.75, .75)):
        for nf in ('cubic', 'linear', 'Lanczos4'):
            trans.append(_tr('trans/card/%g,%g/%s' % (t + (nf,)),
                             {'translate': list(t)}, nf, fmt=(48, 48, 1.),
                             src=CARD48, crop=[8, 8, 40, 40],
                             sample=(2, 2, 46, 46)))
    for t in ((.3, .6), (.5, .25), (0, .25)):
        for nf in ('cubic', 'Lanczos4'):
            trans.append(_tr('trans/full/%g,%g/%s' % (t + (nf,)),
                             {'translate': list(t)}, nf,
                             sample=(-3, -3, 35, 35)))
    for nm, k in (('scale0.9', {'translate': [.3, .6], 'scale': .9,
                                'center': [24, 24]}),
                  ('rotate5', {'translate': [.3, .6], 'rotate': 5,
                               'center': [24, 24]}),
                  ('scale1.2', {'translate': [.3, .6], 'scale': 1.2,
                                'center': [24, 24]})):
        trans.append(_tr('trans/card/%s/cubic' % nm, k, 'cubic',
                         fmt=(48, 48, 1.), src=CARD48, crop=[8, 8, 40, 40],
                         sample=(0, 0, 48, 48)))
    jobs['trans'] = trans
    # persp: the perspective rows, through CornerPin2D
    persp = []
    for nf in ('cubic', 'Lanczos4', 'Mitchell'):
        persp += [_cp('persp/keystone64/' + nf, KEY, 64, 64, nf),
                  _cp('persp/mild64/' + nf, MILD, 64, 64, nf),
                  _cp('persp/wide96/' + nf, WIDE, 96, 48, nf)]
    persp += [_cp('persp/keystone64/crop40/cubic', KEY, 64, 64,
                  crop=[0, 0, 40, 64]),
              _cp('persp/keystone64/cropL10/cubic', KEY, 64, 64,
                  crop=[10, 0, 64, 64])]
    jobs['persp'] = persp
    # d3, d3b, d3c: line impulses at shrinks around 48, 512 x 512, about 256;
    # d3d: point impulses, per axis
    d3 = []
    for n in (44, 46, 48, 50, 52, 54, 56, 58, 60, 62, 63, 64, 65, 66, 70, 80,
              96, 128):
        for nf in ('cubic', 'Lanczos6'):
            for k in range(0, n, max(1, n // 16)):
                d3.append(_line('d3/%s/%d/%d' % (nf, n, k), n, k, nf))
    jobs['d3'] = d3
    d3b = []
    for n in (43, 45, 47, 48.1, 48.25, 48.5, 48.75, 49, 49.25, 49.5, 49.75,
              49.9, 42.5, 40.5, 33, 30.5, 25, 20.5, 13, 9):
        for nf in ('cubic', 'Lanczos6'):
            for k in range(0, int(n), max(1, int(n) // 16)):
                d3b.append(_line('d3b/%s/%g/%d' % (nf, n, k), n, k, nf))
    jobs['d3b'] = d3b
    jobs['d3c'] = [_line('d3c/cubic/%g/%d' % (n, k), n, k, 'cubic',
                         sample=(256 - 9, 256, 256 + 10, 257))
                   for n in (48.0001, 48.001, 48.01, 48.05, 47.99)
                   for k in range(0, 48, 3)]
    d3d = []
    for sx, sy in ((56, 20), (20, 56), (56, 50), (44, 52)):
        for k in (0, 5, 11):
            for nf in ('cubic', 'Lanczos6'):
                point = '(x == %d && y == %d) ? 1 : 0' % (256 + k, 256 + k)
                s = _tr('d3d/%s/%d,%d/%d' % (nf, sx, sy, k),
                        {'scale': [1. / sx, 1. / sy], 'center': [256, 256]},
                        nf, fmt=(512, 512, 1.), src=[point] * 2 + ['0', '1'],
                        sample=(250, 250, 263, 263))
                s['noexr'] = True
                d3d.append(s)
    jobs['d3d'] = d3d
    # inf: non-finite samples (doc/filtering.md, "Rows (compat)", infinite
    # samples)
    jobs['inf'] = inf_scenes()
    # reach: where the reference reads samples of weight 0 (the same)
    jobs['reach'] = reach_scenes()
    # misc: openfx-misc's tests/nuke cases of Transform, CornerPin2D and
    # Card3D (no masks, twins, motion blur)
    if misc_cases:
        sys.path.insert(0, misc_cases)
        import cases  # pylint: disable=import-outside-toplevel,import-error
        misc = []
        for cs in cases.CASES:
            node, knobs = cs['nuke']
            if (node not in ('Transform', 'CornerPin2D', 'Card3D')
                    or cs.get('compare') or cs.get('outliers') is not None
                    or 'clips' in cs or 'moving' in cs['name']
                    or cs.get('nuke_inputs')):
                continue
            k = {n: ({'script': str(v)} if isinstance(v, cases.Script) else v)
                 for n, v in knobs.items()}
            misc.append({
                'name': 'misc/' + cs['name'],
                'format': [cases.WIDTH, cases.HEIGHT, cases.PAR],
                'source': list(cases.IMAGES[cs['input']]['nuke']),
                'crop': None, 'node': node, 'knobs': k,
                'sample': [-2, -2, cases.WIDTH + 2, cases.HEIGHT + 2],
                'ofx': cs['ofx'][1],
                'region': list(cs.get('region') or (0, 0, 32, 32))})
        jobs['misc'] = misc
    return jobs


def write_jobs(d, misc_cases=None):
    """Writes the capture jobs of make_jobs() to d/jobs/<job>.json.

    Args:
        d: the work directory.
        misc_cases: openfx-misc's tests/nuke, or None (no job misc).
    """
    os.makedirs(os.path.join(d, 'jobs'), exist_ok=True)
    for name, sc in make_jobs(misc_cases).items():
        path = os.path.join(d, 'jobs', name + '.json')
        with open(path, 'w', encoding='utf-8') as f:
            json.dump({'scenes': sc}, f, indent=0)
        print(name, len(sc), 'scenes')

# ----------------------------------------------------------------------------
# render and capture (inside the reference host)


# the loader that render() writes for a job: it runs capture() in the
# reference host
LOADER = '''import sys
sys.argv = [%(script)r, 'capture', %(job)r]
sys.path.insert(0, %(dir)r)
import rows_compat
rows_compat.capture(%(job)r)
'''


def render(d, jobs, timeout=RENDER_TIMEOUT):
    """Runs capture() in the reference host on each job, through refhost.run.

    Args:
        d: the work directory, with the jobs in d/jobs/<job>.json.
        jobs: the jobs' names.
        timeout: the seconds the reference host may take for one job.

    Raises:
        SystemExit: the reference host is not set up ($REFHOST_RUN), or a
            job's run failed (a non-zero status, or no DONE in its log), with
            a message that names its log.
    """
    d = os.path.abspath(d)
    script = os.path.abspath(__file__)
    for job in jobs:
        job_path = os.path.join(d, 'jobs', job + '.json')
        loader = os.path.join(d, 'render_%s.py' % job)
        log = os.path.join(d, 'render_%s.log' % job)
        with open(loader, 'w', encoding='utf-8') as f:
            f.write(LOADER % {'script': script, 'job': job_path,
                              'dir': os.path.dirname(script)})
        refhost.run_checked(loader, log, timeout, 'rows_compat.py',
                            'job ' + job)
        sys.stderr.write('%s rendered\n' % job)


def capture(job_path):
    """Renders the scenes of a job in the reference host (Python only there).

    Writes DIR/<job>.json, for the job DIR/jobs/<job>.json: each scene with
    the reference's bounding box, the values of every pixel of its window
    (Node.sample() at pixel centres), and its OpenEXR render in DIR/exr/<job>/
    unless the scene has 'noexr'. Prints DONE at the end, which render() looks
    for in the log.

    Args:
        job_path: the job, DIR/jobs/<job>.json.
    """
    import nuke  # pylint: disable=import-outside-toplevel,import-error
    d = os.path.dirname(os.path.dirname(os.path.abspath(job_path)))
    with open(job_path, encoding='utf-8') as f:
        job = json.load(f)
    name = os.path.splitext(os.path.basename(job_path))[0]
    exrdir = os.path.join(d, 'exr', name)
    os.makedirs(exrdir, exist_ok=True)
    root = nuke.root()
    root['first_frame'].setValue(1)
    root['last_frame'].setValue(1)
    formats = {}
    for sc in job['scenes']:
        key = '%d %d %r' % tuple(sc['format'])
        if key not in formats:
            formats[key] = 'cap%d' % len(formats)
            nuke.addFormat('%s %s' % (key, formats[key]))
    first = formats['%d %d %r' % tuple(job['scenes'][0]['format'])]
    root['format'].setValue(first)
    c = nuke.nodes.Constant(format=first, color=0, first=1, last=1)
    e = nuke.nodes.Expression(inputs=[c])
    crop = nuke.nodes.Crop(inputs=[e], reformat=False, crop=False)
    nodes = {}
    defaults = {}
    for cls in sorted(set(sc['node'] for sc in job['scenes'])):
        n = getattr(nuke.nodes, cls)(inputs=[crop])
        for k in n.knobs():
            dflt = nuke.knobDefault(n.Class() + '.' + k)
            if dflt is not None:
                n[k].fromScript(dflt)
        nodes[cls] = n
        defaults[cls] = {k: n[k].toScript() for k in n.knobs()}
    wr = nuke.nodes.Write()
    wr['file_type'].setValue('exr')
    wr['datatype'].setValue('32 bit float')
    wr['channels'].setValue('rgba')
    out = {'host': nuke.NUKE_VERSION_STRING, 'job': name, 'scenes': []}
    t0 = time.time()
    last = {}
    channels = ('rgba.red', 'rgba.green', 'rgba.blue', 'rgba.alpha')
    for sc in job['scenes']:
        fmt = formats['%d %d %r' % tuple(sc['format'])]
        root['format'].setValue(fmt)
        c['format'].setValue(fmt)
        for i, ex in enumerate(sc['source']):
            e['expr%d' % i].setValue(ex)
        if sc.get('crop'):
            crop['disable'].setValue(False)
            crop['box'].setValue(sc['crop'])
        else:
            crop['disable'].setValue(True)
        n = nodes[sc['node']]
        for k in last.get(sc['node'], ()):
            n[k].fromScript(defaults[sc['node']][k])
        for k, v in sc['knobs'].items():
            if isinstance(v, dict):
                n[k].fromScript(v['script'])
            else:
                n[k].setValue(v)
        last[sc['node']] = list(sc['knobs'])
        x1, y1, x2, y2 = sc['sample']
        b = n.bbox()
        vals = [[[n.sample(ch, x + .5, y + .5) for ch in channels]
                 for x in range(x1, x2)] for y in range(y1, y2)]
        fn = None
        if not sc.get('noexr'):
            wr.setInput(0, n)
            fn = os.path.join(exrdir, sc['name'].replace('/', '_')
                              .replace(' ', '_') + '.exr')
            wr['file'].setValue(fn)
            nuke.execute(wr, 1, 1)
        out['scenes'].append(dict(
            sc, bbox=[b.x(), b.y(), b.x() + b.w(), b.y() + b.h()],
            values=vals, exr=fn and os.path.relpath(fn, d)))
    out['seconds'] = time.time() - t0
    path = os.path.join(d, name + '.json')
    with open(path, 'w', encoding='utf-8') as f:
        json.dump(out, f)
    print('DONE', name, len(job['scenes']), 'scenes', out['seconds'], 's')

# ----------------------------------------------------------------------------
# scenes: the inverse transforms, for rows_compat_measure


TKNOBS = {'translate', 'rotate', 'scale', 'skewX', 'skewY', 'center',
          'filter', 'black_outside', 'clamp'}
CKNOBS = ({'filter', 'black_outside', 'clamp'}
          | {'%s%d' % (a, i) for a in ('from', 'to') for i in range(1, 5)})
DKNOBS = {'translate', 'rotate', 'scaling', 'uniform_scale', 'skew',
          'lens_in_focal', 'lens_in_haperture', 'filter', 'black_outside',
          'clamp'}


def transform_h(k, par):
    """The Transform's inverse in pixels, from its knobs.

    Args:
        k: the knobs, in pixels of the format: translate, rotate (degrees),
            scale (a number or [x, y]), skewX, skewY, center. The order is
            the reference's default: rotate, then skew, then scale.
        par: the format's pixel aspect ratio.

    Returns:
        The output-to-source homography in pixels, a 3 x 3 numpy array.
    """

    def tr(tx, ty):
        return np.array([[1, 0, tx], [0, 1, ty], [0, 0, 1.]])
    t = k.get('translate', [0, 0])
    c = k.get('center', [0, 0])
    r = math.radians(k.get('rotate', 0))
    s = k.get('scale', 1)
    s = [s, s] if not isinstance(s, list) else s
    rot = np.array([[math.cos(r), -math.sin(r), 0],
                    [math.sin(r), math.cos(r), 0], [0, 0, 1]])
    sk = (np.array([[1, k.get('skewX', 0), 0], [0, 1, 0], [0, 0, 1]])
          @ np.array([[1, 0, 0], [k.get('skewY', 0), 1, 0], [0, 0, 1]]))
    p = np.diag([par, 1, 1.])  # in square pixels
    cc = p @ np.array([c[0], c[1], 1.])
    tt = p @ np.array([t[0], t[1], 0.])
    m = (tr(tt[0], tt[1]) @ tr(cc[0], cc[1]) @ rot @ sk
         @ np.diag([s[0], s[1], 1.]) @ tr(-cc[0], -cc[1]))
    return np.linalg.inv(np.linalg.inv(p) @ m @ p)


def homography(src, dst):
    """The homography that maps four points onto four others.

    Args:
        src: four points (x, y).
        dst: their images (u, v).

    Returns:
        H, a 3 x 3 numpy array with H[2, 2] = 1, such that H (x, y, 1) is
        proportional to (u, v, 1) for each pair (the direct linear
        transform, solved by SVD).
    """
    a = []
    for (x, y), (u, v) in zip(src, dst):
        a.append([x, y, 1, 0, 0, 0, -u * x, -u * y, -u])
        a.append([0, 0, 0, x, y, 1, -v * x, -v * y, -v])
    _, _, vt = np.linalg.svd(np.array(a, float))
    h = vt[-1].reshape(3, 3)
    return h / h[2, 2]


def _sincosd(t):
    """(sin, cos) of t degrees, exact at the multiples of 90 degrees.

    As ofxsSinCosDegrees.
    """
    if t % 90 == 0:
        return [(0., 1.), (1., 0.), (0., -1.), (-1., 0.)][int(t // 90) % 4]
    r = math.radians(t)
    return math.sin(r), math.cos(r)


def card3d_h(k, fw, fh, par):
    """The output-to-source homography in pixels of openfx-misc's Card3D.

    As Card3D.cpp (PosMatParam::getMatrix, CameraParam::getMatrix,
    getInverseTransformCanonical) with its defaults: orders SRT and ZXY, the
    card at Z = -1, no camera, no axis, the source and output formats the
    input's.

    Args:
        k: the card's knobs: translate, rotate and skew (degrees), scaling,
            uniform_scale, lens_in_focal and lens_in_haperture.
        fw: the format's width.
        fh: the format's height.
        par: the format's pixel aspect ratio.

    Returns:
        A 3 x 3 numpy array, normalized so that its [2, 2] is 1.
    """
    t = np.eye(4)
    t[:3, 3] = k.get('translate', [0, 0, -1])
    rs = []
    for ax, th in enumerate(k.get('rotate', [0, 0, 0])):
        s, c = _sincosd(th)
        r = np.eye(4)
        i, j = [(1, 2), (2, 0), (0, 1)][ax]
        r[i, i] = c
        r[i, j] = -s
        r[j, i] = s
        r[j, j] = c
        rs.append(r)
    rot = rs[1] @ rs[0] @ rs[2]  # ZXY: Ry Rx Rz
    sk = k.get('skew', [0, 0, 0])
    if any(sk):
        kk = np.eye(4)
        kk[0, 1] = math.tan(math.radians(sk[0]))
        kk[1, 0] = math.tan(math.radians(sk[1]))
        kk[1, 2] = math.tan(math.radians(sk[2]))
        rot = rot @ kk
    sc = k.get('scaling', [1, 1, 1])
    u = k.get('uniform_scale', 1)
    pos = t @ rot @ np.diag([sc[0] * u, sc[1] * u, sc[2] * u, 1.])
    m = -pos[:3][:, [0, 1, 3]]
    a = k.get('lens_in_haperture', 1.) / k.get('lens_in_focal', 1.)
    m[:, 0] *= a
    m[:, 1] *= a
    w = fw * par
    n = np.array([[1 / w, 0, -0.5], [0, 1 / w, -fh / (2 * w)], [0, 0, 1.]])
    d = np.array([[-w, 0, w / 2], [0, -w, fh / 2], [0, 0, 1.]])
    p = np.diag([par, 1, 1.])
    hi = np.linalg.inv(p) @ np.linalg.inv(d @ m @ n) @ p
    return hi / hi[2, 2]


def scene_h(sc):
    """The scene's inverse transform in pixels.

    Args:
        sc: the scene.

    Returns:
        (the 3 x 3 output-to-source homography, None), or (None, why the
        scene is skipped: its unsupported knobs, or its node class).
    """
    fw, fh, par = sc['format']
    k = sc['knobs']
    if sc.get('H'):
        return np.array(sc['H'], float).reshape(3, 3), None
    if sc['node'] == 'Transform':
        bad = set(k) - TKNOBS
        if bad:
            return None, 'knobs %s' % sorted(bad)
        return transform_h(k, par), None
    if sc['node'] == 'CornerPin2D':
        bad = set(k) - CKNOBS
        if bad or any('from%d' % i not in k for i in range(1, 5)):
            return None, 'knobs %s' % sorted(bad)
        hi = np.linalg.inv(homography([k['from%d' % i] for i in range(1, 5)],
                                      [k['to%d' % i] for i in range(1, 5)]))
        return hi / hi[2, 2], None
    if sc['node'] == 'Card3D':
        bad = set(k) - DKNOBS
        if bad:
            return None, 'knobs %s' % sorted(bad)
        return card3d_h(k, fw, fh, par), None
    return None, sc['node']


def _enclosed(e):
    """Whether e is one parenthesised expression, (...)."""
    if not (e.startswith('(') and e.endswith(')')):
        return False
    depth = 0
    for i, c in enumerate(e):
        depth += (c == '(') - (c == ')')
        if depth == 0 and i < len(e) - 1:
            return False
    return True


def _npexpr(e):
    """A source expression as a Python expression on numpy arrays.

    Rewrites the C forms that the jobs' expressions use: a ternary
    c ? a : b, as np.where(c, a, b) (a ternary in parentheses too), and
    a && b && ..., as ((a) & (b) & ...), each operand a comparison. The rest
    (comparisons, arithmetic, fmod, floor, inf and nan) is already valid
    Python.

    Args:
        e: the expression, as the reference's Expression node takes it.

    Returns:
        The Python expression, of x, y, fmod, floor, inf, nan and np.
    """
    e = e.strip()
    if '?' in e and _enclosed(e):
        return '(%s)' % _npexpr(e[1:-1])
    m = re.match(r'^\s*(.*?)\s*\?\s*(.*?)\s*:\s*(.*)$', e)
    if m:
        return 'np.where(%s, %s, %s)' % (_npexpr(m.group(1)),
                                         _npexpr(m.group(2)),
                                         _npexpr(m.group(3)))
    if '&&' not in e:
        return e
    inner = e[1:-1] if _enclosed(e) else e
    return '(%s)' % ' & '.join('(%s)' % a.strip() for a in inner.split('&&'))


def _run_lengths(vals):
    """vals as [count, value] runs of equal consecutive values."""
    runs = []
    for v in vals:
        if runs and runs[-1][1] == v:
            runs[-1][0] += 1
        else:
            runs.append([1, v])
    return runs


def write_scenes(d, jobs):
    """Writes the scenes of rows_compat_measure, from the captured jobs.

    For each job, reads d/<job>.json and writes d/measure/<job>.txt (per
    scene its filter, transform, source box, format and window, and the
    source pixels as 32-bit floats, run-length coded) and
    d/measure/<job>.meta.json (per scene its transform, or why it is
    skipped).

    Args:
        d: the work directory.
        jobs: the jobs' names.
    """
    os.makedirs(os.path.join(d, 'measure'), exist_ok=True)
    for job in jobs:
        with open(os.path.join(d, job + '.json'), encoding='utf-8') as f:
            ref = json.load(f)
        meta = []
        path = os.path.join(d, 'measure', job + '.txt')
        with open(path, 'w', encoding='utf-8') as f:
            for sc in ref['scenes']:
                h, why = scene_h(sc)
                if h is None:
                    meta.append({'name': sc['name'], 'skipped': why})
                    continue
                fw, fh, par = sc['format']
                k = sc['knobs']
                box = sc['crop'] or [0, 0, fw, fh]
                ys, xs = np.mgrid[box[1]:box[3], box[0]:box[2]].astype(float)
                env = {'fmod': np.fmod, 'floor': np.floor, 'x': xs, 'y': ys,
                       'inf': np.inf, 'nan': np.nan, 'np': np}
                # The expressions come from this script's own job files
                # (make_jobs(), or openfx-misc's cases), never from a user.
                # pylint: disable-next=eval-used
                chans = [np.broadcast_to(np.asarray(eval(_npexpr(e), env),
                                                    float),
                                         xs.shape).astype(np.float32)
                         for e in sc['source']]
                vals = np.stack(chans, axis=-1).flatten().tolist()
                f.write('scene %s\nfilter %d par %r black %d clamp %d H %s\n'
                        'src %d %d %d %d format 0 0 %d %d window %d %d %d %d\n'
                        % (sc['name'].replace(' ', '_'),
                           FILTERS.index(k.get('filter', 'cubic')), par,
                           1 if k.get('black_outside', True) else 0,
                           CLAMP if k.get('clamp') else 0,
                           ' '.join(repr(float(v)) for v in h.flatten()),
                           box[0], box[1], box[2], box[3], fw, fh,
                           *sc['sample']))
                runs = _run_lengths(vals)
                f.write('rle %d %s\n' % (len(runs), ' '.join(
                    '%d %.9g' % (n, v) for n, v in runs)))
                meta.append({'name': sc['name'], 'H': h.flatten().tolist()})
        path = os.path.join(d, 'measure', job + '.meta.json')
        with open(path, 'w', encoding='utf-8') as f:
            json.dump(meta, f)
        print(job, len(meta), 'scenes', sum('skipped' in m for m in meta),
              'skipped')

# ----------------------------------------------------------------------------
# inc: the table of functional_rows_compat


# what each scene shows (doc/filtering.md, "Rows (compat)")
LABELS = {'D1': "Mitchell's table", 'D2': 'taps near a tie',
          'D3': 'entries beyond a downscale of 48',
          'D4': 'near a tie (remains)', 'D5': 'the cut of the edge',
          'D5a': 'the cut (remains)', 'D6': 'the width in perspective',
          'D7': 'the edge repeated along the row', 'C3': "Card3D's card",
          'R': 'a translation and a rotation (remains)'}
# (job, scene, what it shows; a scene name ending in /* is the phase where
# Rows differs most)
SCENES = [
    ('rows', 'rotate30/Mitchell', 'D1'), ('rows', 'scale/Mitchell', 'D1'),
    ('rows', 'scale/Sinc4', 'D2'),
    ('card', 'sweep/scale0.7/c16,16/Sinc4', 'D2'),
    ('card', 'sweep/scale0.4/c16,16/Sinc4', 'D2'),
    ('card', 'sweep/scale0.7/c16.2,15.9/cubic', 'D2'),
    ('d3b', 'd3b/cubic/47/*', 'D3'), ('d3', 'd3/cubic/48/*', 'D3'),
    ('d3c', 'd3c/cubic/48.0001/*', 'D3'), ('d3', 'd3/cubic/50/*', 'D3'),
    ('d3', 'd3/Lanczos6/64/*', 'D3'), ('d3', 'd3/cubic/128/*', 'D3'),
    ('d3d', 'd3d/cubic/44,52/*', 'D3'), ('d3d', 'd3d/Lanczos6/56,20/*', 'D3'),
    ('d3c', 'd3c/cubic/47.99/*', 'D4'),
    ('card', 'card/rotate15/scale0.5/cubic', 'D4'),
    ('card', 'card/rotate15/scale0.25/cubic', 'D4'),
    ('card', 'card/rotate30/scale0.5/cubic', 'D4'),
    ('card', 'par/rotate75/cubic', 'D4'),
    ('card', 'par/rotate75/cubic/checker', 'D4'),
    ('card', 'card/rotate45/scale0.5/cubic', 'D5'),
    ('card', 'card/rotate15/scale0.1/cubic', 'D4'),
    ('card', 'card/rotate45/scale0.5/Lanczos4', 'D5'),
    ('card', 'cut/scale0.5/translate0.5,0/cubic', 'D5'),
    ('card', 'card/rotate30/scale0.1/cubic', 'D5a'),
    ('card', 'card/par/rotate30/scale0.1/cubic', 'D5a'),
    ('persp', 'persp/keystone64/cubic', 'D6'),
    ('persp', 'persp/keystone64/Lanczos4', 'D6'),
    ('persp', 'persp/keystone64/Mitchell', 'D6'),
    ('persp', 'persp/mild64/cubic', 'D6'),
    ('persp', 'persp/mild64/Lanczos4', 'D6'),
    ('persp', 'persp/mild64/Mitchell', 'D6'),
    ('persp', 'persp/wide96/cubic', 'D6'),
    ('persp', 'persp/wide96/Lanczos4', 'D6'),
    ('persp', 'persp/wide96/Mitchell', 'D6'),
    ('persp', 'persp/keystone64/crop40/cubic', 'D6'),
    ('persp', 'persp/keystone64/cropL10/cubic', 'D6'),
    ('misc', 'misc/CornerPin2D four pins', 'D6'),
    ('misc', 'misc/CornerPin2D shrink, checker', 'D6'),
    ('trans', 'trans/card/0,0.25/cubic', 'D7'),
    ('trans', 'trans/card/0.1,0/Lanczos4', 'D7'),
    ('trans', 'trans/card/0.3,0.6/linear', 'D7'),
    ('trans', 'trans/card/-0.3,-0.6/cubic', 'D7'),
    ('trans', 'trans/card/2,0/cubic', 'D7'),
    ('trans', 'trans/card/scale0.9/cubic', 'D7'),
    ('trans', 'trans/card/rotate5/cubic', 'R'), ('rows', 'skew/cubic', 'D7'),
    ('trans', 'trans/full/0.5,0.25/Lanczos4', 'D7'),
] + [('misc', 'misc/Card3D ' + n, 'C3') for n in (
    'scale 0.5', 'defaults', 'lens-in focal 50, aperture 36, Rows',
    'rotate z 90 impulse (exact quarter turn)',
    'rotate z 180 impulse (exact quarter turn)', 'rotate z 30',
    'rotate y 20, z 30', 'skew x 20, rotate z 30', 'translate z -2 (depth)',
    'translate z -1.6 (depth)',
    'filter Rifman, translate 0.3125,0.59375 pixels, clamp')]

# the comment at the top of rows_compat.inc, of ROWS_MAX and STEP
INC_HEADER = (
    "// rows_compat.inc: the reference host's Transform, CornerPin2D and"
    " Card3D renders for functional_rows_compat, 32-bit\n"
    "// float, written by parity/rows_compat.py (inc) from black-box renders"
    " of the reference host, sampled at pixel\n"
    "// centres (see that script to regenerate it): per scene its name, the"
    " difference it shows, the source (kind,\n"
    "// argument, format, pixel aspect ratio, RoD), the filter, the Clamp"
    " (negatives clipped), the inverse transform\n"
    "// in pixels (output to source), the window compared (inside the"
    " reference's bounding box and the format), and\n"
    "// its samples: every pixel where Rows (compat) differed from the"
    " reference by more than 1e-5 when it was written,\n"
    "// up to %d of those where only Rows did, and every %dth pixel along x"
    " and y; then the twins of the scenes where\n"
    "// Rows (compat) still differs (kResiduals): the pixels past 1e-5, and a"
    " bound 5 %% over the largest difference,\n"
    "// rounded up to two digits.\n")


def _source_kind(sc):
    """The source of a scene, as rows_compat.inc names it.

    Args:
        sc: the scene, with its source expressions.

    Returns:
        (the RowsCompatSource of functional_rows_compat, its argument: the
        column of a line, or the coordinates of a point, otherwise 0).

    Raises:
        ValueError: the expressions are none of the known sources.
    """
    s = sc['source']
    w = sc['format'][0]
    if s == ['(x + 0.5) / %d' % w, '(y + 0.5) / %d' % w,
             '(x == %d && y == %d) ? 1 : 0' % (w // 2, w // 2), '1']:
        return 'kRowsCompatRamps', 0
    if s == ['(x + 0.5) / %d' % w, '(y + 0.5) / %d' % w, '0.5', '1']:
        return 'kRowsCompatCard', 0
    if s[0] == CHECK and s[3] == '1':
        return 'kRowsCompatChecker', 0
    if s == ['-1 + 4 * ((x + 0.5) / 32)', '-0.5 + 2.5 * ((y + 0.5) / 32)',
             '1.5 - 2 * ((x + 0.5) / 32)', '1']:
        return 'kRowsCompatWideRamps', 0
    if s == ['-0.25 + 1.75 * ' + CHECK, '1 - 1.25 * ' + CHECK,
             '0.5 * ' + CHECK, '1']:
        return 'kRowsCompatWideChecker', 0
    m = re.match(r'x == (\d+) \? 1 : 0$', s[0])
    if m and s[3] == s[0] and s[1] == s[2] == '0':
        return 'kRowsCompatLine', int(m.group(1))
    m = re.match(r'\(x == (\d+) && y == \1\) \? 1 : 0$', s[0])
    if m and s[1] == s[0] and s[2] == '0' and s[3] == '1':
        return 'kRowsCompatPoint', int(m.group(1))
    raise ValueError('no source kind for ' + sc['name'])


_RENDERS = {}


def _renders(d, job, name):
    """The renders of a scene by rows_compat_measure, the output read once.

    Args:
        d: the work directory, with d/measure/<job>.out.
        job: the job's name.
        name: the scene's name.

    Returns:
        {mode/path: [row of values]}, one entry per 'render' block of the
        scene in the output (such as 'rows/buffer', 'compat/pixel' and
        'compat/buffer').
    """
    if (d, job) not in _RENDERS:
        out = {}
        cur = None
        path = os.path.join(d, 'measure', job + '.out')
        with open(path, encoding='utf-8') as f:
            for line in f:
                if line.startswith('render '):
                    _, n, mode, kind = line.split()
                    cur = out.setdefault(n, {}).setdefault(
                        mode + '/' + kind, [])
                elif cur is not None:
                    cur.append([float(v) for v in line.split()])
        _RENDERS[(d, job)] = out
    return _RENDERS[(d, job)].get(name.replace(' ', '_'), {})


def _bound(v):
    """5 % over v, rounded up to two significant digits."""
    v *= 1.05
    e = math.floor(math.log10(v)) - 1
    return math.ceil(v / 10 ** e - 1e-9) * 10 ** e


def _phase(d, job, prefix):
    """The scene of prefix where Rows differs most from the reference.

    The scenes of a prefix (such as 'd3/cubic/48/') are the phases of one
    impulse; this picks the one of the largest difference of Rows, inside
    the reference's bounding box (_inside()).

    Args:
        d: the work directory.
        job: the job's name.
        prefix: the start of the scenes' names.

    Returns:
        The scene's name.
    """
    best = None
    for name in _phases(d, job, prefix):
        rr = _renders(d, job, name)
        sc = _ref(d, job)[name]
        r = np.array(sc['values'], float)
        a = np.array(rr['rows/buffer']).reshape(r.shape)
        dev = (np.abs(a - r) * _inside(sc)[..., None]).max()
        if best is None or dev > best[0]:
            best = (dev, name)
    return best[1]


def _inside(sc):
    """The pixels of the scene's window inside its bounding box and format.

    Outside the reference's bounding box Node.sample() repeats the box's
    edge pixels, and outside the format it clamps to the format.

    Args:
        sc: the captured scene.

    Returns:
        A boolean numpy array of the window's shape (rows, columns).
    """
    r = np.array(sc['values'])
    sx, sy = sc['sample'][:2]
    ys, xs = np.mgrid[0:r.shape[0], 0:r.shape[1]]
    bb = sc['bbox']
    fw, fh = sc['format'][:2]
    return ((xs + sx >= max(bb[0], 0)) & (xs + sx < min(bb[2], fw))
            & (ys + sy >= max(bb[1], 0)) & (ys + sy < min(bb[3], fh)))


_REFS = {}


def _ref(d, job):
    """The captured scenes of a job, {name: scene}, read once."""
    if job not in _REFS:
        with open(os.path.join(d, job + '.json'), encoding='utf-8') as f:
            _REFS[job] = {s['name']: s for s in json.load(f)['scenes']}
    return _REFS[job]


def _phases(d, job, prefix):
    """The names of the job's scenes that start with prefix."""
    return [n for n in _ref(d, job) if n.startswith(prefix)]


def _float(c):
    """c as a C++ float literal of rows_compat.inc."""
    return '%.9gf' % c if c != int(c) else '%d.f' % int(c)


def write_inc(d, out):
    """Writes rows_compat.inc from the captures and the measurements.

    Args:
        d: the work directory, with d/<job>.json, d/measure/<job>.out and
            d/measure/<job>.meta.json for every job of SCENES.
        out: the file to write.
    """
    scenes = []
    samples = []
    residuals = []
    metas = {}
    for job, name, what in SCENES:
        if job not in metas:
            path = os.path.join(d, 'measure', job + '.meta.json')
            with open(path, encoding='utf-8') as f:
                metas[job] = {m['name']: m for m in json.load(f)}
        if name.endswith('/*'):
            name = _phase(d, job, name[:-1])
        sc = _ref(d, job)[name]
        h = metas[job][name]['H']
        r = np.array(sc['values'], float)
        fw, fh, par = sc['format']
        rr = _renders(d, job, name)
        a = np.array(rr['rows/buffer']).reshape(r.shape)
        modes = [np.array(rr[m]).reshape(r.shape)
                 for m in ('compat/pixel', 'compat/buffer')]
        sx, sy = sc['sample'][:2]
        bb = sc['bbox']
        x1, y1 = max(int(bb[0]), 0, sx), max(int(bb[1]), 0, sy)
        x2 = min(int(bb[2]), fw, sc['sample'][2])
        y2 = min(int(bb[3]), fh, sc['sample'][3])
        first = len(samples)
        grid, compat, rows = [], [], []
        for y in range(y1, y2):
            for x in range(x1, x2):
                v = r[y - sy, x - sx]
                cd = max(np.abs(c[y - sy, x - sx] - v).max() for c in modes)
                if cd > TOLERANCE:
                    compat.append((x, y, v, cd))
                elif np.abs(a[y - sy, x - sx] - v).max() > TOLERANCE:
                    rows.append((x, y, v, 0.))
                elif (x - x1) % STEP == 0 and (y - y1) % STEP == 0:
                    grid.append((x, y, v, 0.))
        rows = rows[::max(1, -(-len(rows) // ROWS_MAX))]
        samples += sorted(grid + compat + rows, key=lambda s: (s[1], s[0]))
        kind, arg = _source_kind(sc)
        crop = sc['crop'] or [0, 0, fw, fh]
        k = sc['knobs']
        scenes.append(
            '    { "%s", "%s", %s, %d, %d, %d, %r, { %d, %d, %d, %d },'
            ' OFX::eFilter%s, %s, { %s }, { %d, %d, %d, %d }, %d, %d },' % (
                name, LABELS[what], kind, arg, fw, fh, par, *crop,
                FILTER_ENUMS[k.get('filter', 'cubic')],
                'true' if k.get('clamp') else 'false',
                ', '.join(repr(float(v)) for v in h), x1, y1, x2, y2,
                first, len(samples) - first))
        if compat:
            worst = max(c[3] for c in compat)
            residuals.append(
                '    { "%s", %d, %.2g }, // %s: %d pixel%s that no rule'
                ' explains, up to %.3g' % (
                    name, len(compat), _bound(worst),
                    LABELS[what].replace(' (remains)', ''), len(compat),
                    's' if len(compat) > 1 else '', worst))
    with open(out, 'w', encoding='utf-8') as f:
        f.write(INC_HEADER % (ROWS_MAX, STEP))
        f.write('const RowsCompatScene kRowsCompatScenes[] = {\n'
                + '\n'.join(scenes) + '\n};\n\n')
        f.write('const RowsCompatSample kRowsCompatSamples[] = {\n')
        for x, y, v, _ in samples:
            f.write('    { %d, %d, { %s } },\n'
                    % (x, y, ', '.join(_float(c) for c in v)))
        f.write('};\n\n')
        f.write('const Residual kResiduals[] = {\n' + '\n'.join(residuals)
                + '\n};\n')
    print(len(scenes), 'scenes', len(samples), 'samples', len(residuals),
          'residuals')


# the RowsCompatInfSource of functional_rows_compat of each of INF_SOURCES and
# REACH_SOURCES
INF_KINDS = {'pinf0': 'kRowsCompatInfPlus', 'pinf2': 'kRowsCompatInfPair',
             'pinframp': 'kRowsCompatInfRamp', 'ninf25': 'kRowsCompatInfMinus',
             'pninf': 'kRowsCompatInfOpposite', 'nan0': 'kRowsCompatInfNaN',
             'big0': 'kRowsCompatInfLarge', 'code': 'kRowsCompatInfIndex'}

# the comment at the top of rows_compat_inf.inc
INF_HEADER = (
    "// rows_compat_inf.inc: the reference host's Transform renders of"
    " non-finite samples for functional_rows_compat,\n"
    "// 32-bit float, written by parity/rows_compat.py (infinc) from"
    " black-box renders of the reference host (the jobs\n"
    "// inf and reach), sampled at pixel centres: per scene its name, the"
    " source, the filter, the Clamp (negatives\n"
    "// clipped), Black Outside, the inverse transform in pixels (output to source), the"
    " window compared and its first value in\n"
    "// kRowsCompatInfRed, the reference's red channel over the window, row"
    " by row from the bottom (the other channels are\n"
    "// finite). Rows (compat) renders every one of them (doc/filtering.md,"
    " \"Rows (compat)\", infinite samples).\n")


def _same(a, b):
    """Whether a value a agrees with the reference's b.

    They agree when both are NaN, when they are the same infinity, or when
    they are finite and within TOLERANCE: absolute up to 1, so that the
    infinite, NaN and finite cases near 1 keep the standard tolerance, and
    relative to b beyond 1, for the large samples of the job reach (1e30, the
    index source), where a wrong pixel still differs by 1 or more. The twin of
    sameValue in tests/cmake/functional/rows_compat.cpp.
    """
    if math.isnan(a) or math.isnan(b):
        return math.isnan(a) and math.isnan(b)
    if math.isinf(a) or math.isinf(b):
        return a == b
    return abs(a - b) <= TOLERANCE * max(1., abs(b))


def _inf_float(c):
    """c as a C++ float of rows_compat_inf.inc.

    Returns kInf, -kInf or kNaN for those values, else the float literal.
    """
    if math.isnan(c):
        return 'kNaN'
    if math.isinf(c):
        return 'kInf' if c > 0 else '-kInf'
    return _float(c)


def write_infinc(d, out):
    """Writes rows_compat_inf.inc from the jobs inf and reach.

    Args:
        d: the work directory, with d/<job>.json, d/measure/<job>.out and
            d/measure/<job>.meta.json for the jobs inf and reach.
        out: the file to write.

    Raises:
        ValueError: Rows (compat) differs from the reference at a pixel, per
            pixel or through the row buffer: it must render every scene.
    """
    scenes, red = [], []
    for job in ('inf', 'reach'):
        with open(os.path.join(d, 'measure', job + '.meta.json'),
                  encoding='utf-8') as f:
            metas = {m['name']: m for m in json.load(f)}
        for name, sc in _ref(d, job).items():
            r = np.array(sc['values'], float)[..., 0]
            rr = _renders(d, job, name)
            modes = [np.array(rr[m]).reshape(r.shape + (4,))[..., 0]
                     for m in ('compat/pixel', 'compat/buffer')]
            x1, y1, x2, y2 = sc['sample']
            for (j, i), v in np.ndenumerate(r):
                if any(not _same(m[j, i], v) for m in modes):
                    raise ValueError('%s: Rows (compat) differs at (%d, %d),'
                                     ' where the reference is %r'
                                     % (name, x1 + i, y1 + j, v))
            k = sc['knobs']
            scenes.append(
                '    { "%s", %s, OFX::eFilter%s, %s, %s, { %s },'
                ' { %d, %d, %d, %d }, %d },' % (
                    name, INF_KINDS[name.split('/')[0]],
                    FILTER_ENUMS[k['filter']],
                    'true' if k['clamp'] else 'false',
                    'true' if k.get('black_outside', True) else 'false',
                    ', '.join(repr(float(v)) for v in metas[name]['H']),
                    x1, y1, x2, y2, sum(len(row) for row in red)))
            red += r.tolist()
    with open(out, 'w', encoding='utf-8') as f:
        f.write(INF_HEADER)
        f.write('const RowsCompatInfScene kRowsCompatInfScenes[] = {\n'
                + '\n'.join(scenes) + '\n};\n\n')
        f.write('const float kRowsCompatInfRed[] = {\n')
        for row in red:
            f.write('    %s,\n' % ', '.join(_inf_float(c) for c in row))
        f.write('};\n')
    print(len(scenes), 'scenes')


def main(argv):
    """Runs the step that argv names (see the module's docstring).

    Args:
        argv: the command line, without the program's name.

    Returns:
        0, or 2 (with the usage on stderr) for an unknown command line.
    """
    if len(argv) >= 2 and argv[0] == 'jobs':
        write_jobs(argv[1], argv[2] if len(argv) > 2 else None)
    elif len(argv) >= 3 and argv[0] == 'render':
        render(argv[1], argv[2:])
    elif len(argv) == 2 and argv[0] == 'capture':
        capture(argv[1])
    elif len(argv) >= 3 and argv[0] == 'scenes':
        write_scenes(argv[1], argv[2:])
    elif len(argv) == 3 and argv[0] == 'inc':
        write_inc(argv[1], argv[2])
    elif len(argv) == 3 and argv[0] == 'infinc':
        write_infinc(argv[1], argv[2])
    else:
        sys.stderr.write(__doc__)
        return 2
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
