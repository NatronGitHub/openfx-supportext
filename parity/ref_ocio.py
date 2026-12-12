#!/usr/bin/env python3
"""Writes the copy of Natron's OCIO configuration that the reference host reads.

The reference scripts use the configuration that Natron renders the projects with: the blender
configuration of OpenColorIO-Configs. That configuration lists an unknown display (DCIP3) in
active_displays, which the reference host's OCIO v2 rejects. The copy leaves out the
active_displays and active_views lines (all the displays stay available) and makes its search
path absolute, so it works from any directory. No colour space or look changes.

The configuration is --config, else $OCIO, else the one bundled with the Natron of
--natron-renderer (Resources/OpenColorIO-Configs/blender/config.ocio in its installation).

Usage:
  ref_ocio.py [--config CONFIG] [--natron-renderer PATH] [--out FILE]

FILE defaults to ocio/config.ocio, where the reference scripts look for it (next to them).
"""

import argparse
import os
import sys

BUNDLED = os.path.join('Resources', 'OpenColorIO-Configs', 'blender', 'config.ocio')


def natron_config(config=None, natron_renderer=None):
    """Returns the OCIO configuration Natron uses: config, else $OCIO, else Natron's own.

    Args:
        config: an OCIO configuration file, or None.
        natron_renderer: the NatronRenderer of an installed Natron, or None.

    Raises:
        ValueError: no configuration is given or found.
    """
    config = config or os.environ.get('OCIO')
    if config:
        return config
    if natron_renderer:
        exe_dir = os.path.dirname(os.path.realpath(natron_renderer))
        # bin/ (Linux, Windows) or Contents/MacOS/ (macOS), next to Resources/
        bundled = os.path.join(exe_dir, os.pardir, BUNDLED)
        if os.path.exists(bundled):
            return os.path.normpath(bundled)
        raise ValueError('no %s next to %s: set OCIO' % (BUNDLED, natron_renderer))
    raise ValueError('set OCIO, or give the NatronRenderer of an installed Natron')


def write_reference_config(src, dst):
    """Writes the copy of the configuration src that the reference host accepts, as dst.

    Returns:
        dst.
    """
    base = os.path.dirname(os.path.abspath(src))
    out = []
    with open(src) as f:
        for line in f:
            if line.startswith(('active_displays:', 'active_views:')):
                continue
            if line.startswith('search_path:'):
                paths = line.split(':', 1)[1].strip().strip('"').split(':')
                line = 'search_path: "%s"\n' % ':'.join(os.path.join(base, p) for p in paths)
            out.append(line)
    os.makedirs(os.path.dirname(os.path.abspath(dst)), exist_ok=True)
    with open(dst, 'w') as f:
        f.writelines(out)
    return dst


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--config', help='the OCIO configuration (default: $OCIO, else Natron\'s)')
    ap.add_argument('--natron-renderer', help='the NatronRenderer of an installed Natron')
    ap.add_argument('--out', default=os.path.join('ocio', 'config.ocio'),
                    help='the copy to write (default: ocio/config.ocio)')
    args = ap.parse_args(argv)
    try:
        src = natron_config(args.config, args.natron_renderer)
    except ValueError as e:
        sys.exit('ref_ocio.py: %s' % e)
    print(write_reference_config(src, args.out))


if __name__ == '__main__':
    main()
