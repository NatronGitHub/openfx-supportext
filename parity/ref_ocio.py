#!/usr/bin/env python3
# ***** BEGIN LICENSE BLOCK *****
# This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
# (C) 2018-2027 The Natron developers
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
"""Writes the copy of an OCIO configuration that the reference host reads.

A parity test renders both hosts with the same OCIO configuration, for example
the blender configuration of OpenColorIO-Configs. That configuration lists an
unknown display (DCIP3) in active_displays, which the reference host's OCIO v2
rejects. The copy leaves out the active_displays and active_views lines (all
the displays stay available) and makes its search path absolute, so it works
from any directory. No colour space or look changes.

The configuration is --config, else $OCIO (the OCIO library's own variable).

Usage:
  ref_ocio.py [--config CONFIG] [--out FILE]

FILE defaults to ocio/config.ocio, next to the reference scripts that read it.
"""

import argparse
import os
import sys


def source_config(config=None):
    """Returns the OCIO configuration to copy: config, else $OCIO.

    Args:
        config: an OCIO configuration file, or None.

    Raises:
        ValueError: no configuration is given and $OCIO is not set.
    """
    config = config or os.environ.get('OCIO')
    if not config:
        raise ValueError('give --config, or set OCIO')
    return config


def write_reference_config(src, dst):
    """Writes the copy of src that the reference host accepts, as dst.

    Args:
        src: the OCIO configuration file to copy.
        dst: the copy to write; its directory is created if needed.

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
                line = 'search_path: "%s"\n' % ':'.join(
                    os.path.join(base, p) for p in paths
                )
            out.append(line)
    os.makedirs(os.path.dirname(os.path.abspath(dst)), exist_ok=True)
    with open(dst, 'w') as f:
        f.writelines(out)
    return dst


def main(argv=None):
    """Writes the copy of --config (else $OCIO) as --out and prints its path."""
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    ap.add_argument('--config', help='the OCIO configuration (default: $OCIO)')
    ap.add_argument(
        '--out',
        default=os.path.join('ocio', 'config.ocio'),
        help='the copy to write (default: ocio/config.ocio)',
    )
    args = ap.parse_args(argv)
    try:
        src = source_config(args.config)
    except ValueError as e:
        sys.exit('ref_ocio.py: %s' % e)
    print(write_reference_config(src, args.out))


if __name__ == '__main__':
    main()
