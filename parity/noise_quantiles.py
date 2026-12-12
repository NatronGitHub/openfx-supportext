#!/usr/bin/env python3
"""Measures a SENOISE_QUANTILES entry of make_nk.py: SeNoise's and the Noise's histograms.

Usage:
  REFHOST_RUN=... python3 noise_quantiles.py --tables .../SeExpr/SeNoiseTables.h \\
      --work /tmp/DIR --type fbm --octaves 10 --gain 0.32 --lacunarity 2 \\
      [--xrotate 27 --yrotate 27]

For one type, octaves, gain, lacunarity and X/Y Rotate (27 by default, the plug-in's default),
it samples both noises on 1920x1080 images at two sizes (9.1 and 40) and 16 z slices each, and
prints the values at the same 26 ranks (spread as a normal distribution's, -4 to 4 standard
deviations), as a SENOISE_QUANTILES entry whose key holds the rotations. Natron's SeNoise is
computed with SeExpr's noise formula (its gradient table read from SeNoiseTables.h, in the SeExpr
library's sources, src/SeExpr/SeNoiseTables.h), which gives Natron's pixels to float rounding;
the reference's Noise is rendered headless through $REFHOST_RUN (see node_diff.py).

The size, the z slice and the translation change neither histogram: the quantiles of the two
sizes differ by about 0.006 at the ends (4 standard deviations) and by 0.003 from the pooled
values, the sampling spread there. The rotation is in the key because the reference has been
measured only at 27 degrees; on Natron's side, X/Y Rotate 2 to 80 moves the quantiles by at most
0.005.
"""

import argparse
import json
import math
import os
import re
import subprocess
import sys

import numpy as np
import OpenImageIO as oiio

WIDTH, HEIGHT = 1920, 1080
SIZES = (9.1, 40.0)
SLICES = [0.3 + 1.37 * k for k in range(16)]
RANKS = [0.5 * (1 + math.erf(t / math.sqrt(2))) for t in np.linspace(-4, 4, 26)]


def gradients(path):
    """SeExpr's 3D gradient table.

    Args:
      path: SeExpr's SeNoiseTables.h.

    Returns:
      A (514, 3) array of the gradients.
    """
    with open(path) as f:
        text = f.read()
    g = re.search(r'NOISE_TABLES<3>::g\[514\]\[3\]=\{(.*?)\};', text, re.S).group(1)
    return np.array([float(v) for v in re.findall(r'-?[\d.]+(?:e-?\d+)?', g)]).reshape(-1, 3)


def lattice_hash(i0, i1, i2):
    """SeExpr's hash of a lattice point (a Mersenne-Twister tempering of an LCG)."""
    m, c = np.uint32(1664525), np.uint32(1013904223)
    s = np.zeros(i0.shape, np.uint32)
    with np.errstate(over='ignore'):
        for idx in (i0, i1, i2):
            s = s * m + idx.astype(np.int64).astype(np.uint32) + c
    s ^= s >> np.uint32(11)
    s ^= (s << np.uint32(7)) & np.uint32(0x9d2c5680)
    s ^= (s << np.uint32(15)) & np.uint32(0xefc60000)
    s ^= s >> np.uint32(18)
    return ((((s & np.uint32(0xff0000)) >> np.uint32(4)) + (s & np.uint32(0xff)))
            & np.uint32(0xff)).astype(np.int64)


def se_noise(grad, p):
    """SeExpr's gradient noise: quintic fade, trilinear blend.

    Args:
      grad: the gradient table of gradients().
      p: the x, y and z coordinates of the points, three arrays of the same shape.

    Returns:
      The noise at the points, an array of that shape.
    """
    f = [np.floor(v) for v in p]
    i = [v.astype(np.int64) for v in f]
    w0 = [p[k] - f[k] for k in range(3)]
    w = (w0, [v - 1 for v in w0])
    vals = []
    for corner in range(8):
        off = [(corner >> k) & 1 for k in range(3)]
        g = grad[lattice_hash(i[0] + off[0], i[1] + off[1], i[2] + off[2])]
        vals.append(sum(g[..., k] * w[off[k]][k] for k in range(3)))
    a = [t * t * t * (t * (6 * t - 15) + 10) for t in w0]
    for k in range(3):
        vals = [(1 - a[k]) * vals[2 * j] + a[k] * vals[2 * j + 1] for j in range(len(vals) // 2)]
    return vals[0]


def senoise(grad, args, size, z):
    """Natron's SeNoise output on a WIDTH x HEIGHT image (render scale 1, square pixels).

    Args:
      grad: the gradient table of gradients().
      args: the parsed command line (type, octaves, gain, lacunarity, xrotate, yrotate).
      size: the noise size, in pixels.
      z: the noise z.

    Returns:
      A (HEIGHT, WIDTH) array, row 0 at the bottom of the image (y up, as in OFX).
    """
    yy, xx = np.mgrid[0:HEIGHT, 0:WIDTH].astype(float)
    x, y = (xx + 1.0) / size, (yy + 1.0) / size  # pixel centres in canonical coordinates
    zz = np.full_like(x, z)
    c, s = math.cos(math.radians(args.xrotate)), math.sin(math.radians(args.xrotate))
    x, y, zz = x, c * y + s * zz, -s * y + c * zz  # X Rotate
    c, s = math.cos(math.radians(args.yrotate)), math.sin(math.radians(args.yrotate))
    x, y, zz = y, s * x + c * zz, c * x - s * zz  # Y Rotate
    p, out, weight = [x, y, zz], 0.0, 1.0
    for _ in range(args.octaves):
        n = se_noise(grad, p)
        out = out + (np.abs(n) if args.type == 'turbulence' else n) * weight
        weight *= args.gain
        p = [v * args.lacunarity + 1234 for v in p]
    return out if args.type == 'turbulence' else 0.5 + 0.5 * out


REFERENCE_SCRIPT = '''
import nuke
cfg = %r
nuke.addFormat('%%d %%d 1 NQ' %% (cfg['w'], cfg['h']))
nuke.root()['format'].setValue('NQ')
n = nuke.nodes.Noise(inputs=[nuke.nodes.Constant(color=0, format='NQ')])
n['output'].fromScript('rgba')
n['type'].setValue('fBm' if cfg['type'] == 'fbm' else 'turbulence')
for k in ('octaves', 'gain', 'lacunarity', 'xrotate', 'yrotate'):
    n[k].setValue(cfg[k])
n['gamma'].setValue(1)
n['nyquist'].setValue(False)
w = nuke.nodes.Write(inputs=[n], file_type='exr', datatype='32 bit float', raw=True,
                     channels='rgba')
for name, size, z in cfg['items']:
    n['size'].setValue(size)
    n['zoffset'].setValue(z)
    w['file'].setValue('%%s/%%s.####.exr' %% (cfg['dir'], name))
    nuke.execute(w, 1, 1)
print('DONE')
'''


def reference_values(args, items):
    """The reference's Noise, rendered headless.

    Args:
      args: the parsed command line.
      items: the images, [(name, size, z)].

    Returns:
      The red channel of every image, one flat array.
    """
    runner = os.environ.get('REFHOST_RUN')
    if not runner:
        sys.exit('noise_quantiles.py: set REFHOST_RUN (see node_diff.py)')
    cfg = {'w': WIDTH, 'h': HEIGHT, 'type': args.type, 'octaves': args.octaves,
           'gain': args.gain, 'lacunarity': args.lacunarity, 'xrotate': args.xrotate,
           'yrotate': args.yrotate, 'items': items, 'dir': args.work}
    script = os.path.join(args.work, 'ref_noise.py')
    with open(script, 'w') as f:
        f.write(REFERENCE_SCRIPT % cfg)
    log = os.path.join(args.work, 'ref_noise.log')
    failed = subprocess.call([runner, script, log], stdout=sys.stderr) != 0
    if not failed:
        with open(log) as f:
            failed = 'DONE' not in f.read()
    if failed:
        sys.exit('noise_quantiles.py: the reference render failed, see %s' % log)
    return np.concatenate([
        np.asarray(oiio.ImageBuf('%s/%s.0001.exr' % (args.work, name)).get_pixels(
            oiio.FLOAT))[..., 0].ravel() for name, _, _ in items])


def main():
    """Measures both histograms and prints the SENOISE_QUANTILES entry as JSON."""
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--tables', required=True, help="SeExpr's SeNoiseTables.h")
    ap.add_argument('--work', required=True,
                    help='the directory of the reference script, its log and its images')
    ap.add_argument('--type', choices=('fbm', 'turbulence'), default='fbm')
    ap.add_argument('--octaves', type=int, required=True)
    ap.add_argument('--gain', type=float, required=True)
    ap.add_argument('--lacunarity', type=float, required=True)
    ap.add_argument('--xrotate', type=float, default=27.0, help='X Rotate, in degrees')
    ap.add_argument('--yrotate', type=float, default=27.0, help='Y Rotate, in degrees')
    args = ap.parse_args()
    os.makedirs(args.work, exist_ok=True)
    items = [('s%g_z%d' % (s, k), s, z) for s in SIZES for k, z in enumerate(SLICES)]
    grad = gradients(args.tables)
    natron = np.concatenate([senoise(grad, args, s, z).ravel() for _, s, z in items])
    ref = reference_values(args, items)
    entry = {'key': [args.type, args.octaves, args.gain, args.lacunarity, args.xrotate,
                     args.yrotate],
             'ref': [round(v, 4) for v in np.quantile(ref, RANKS)],
             'natron': [round(v, 4) for v in np.quantile(natron, RANKS)]}
    json.dump(entry, sys.stdout)
    print()


if __name__ == '__main__':
    main()
