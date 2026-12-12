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
It must be a file: built-in configurations (ocio://...) are not supported.

The tool reads the configuration line by line, not as YAML. It supports
active_displays, active_views and search_path written on one line each, at
the start of the line: `search_path: luts` or `search_path: "luts:more"`
(single or double quotes), and `active_views: [a, b]` or a bare value. It
refuses, with an error, these keys written as block lists (`- item` lines
under the key) or as flow lists for search_path, rather than write a broken
copy. Every other line is copied unchanged.

Usage:
  ref_ocio.py [--config CONFIG] [--out FILE]

FILE defaults to ocio/config.ocio, next to the reference scripts that read it.
"""

import argparse
import os
import re
import sys


def source_config(config=None):
    """Returns the OCIO configuration to copy: config, else $OCIO.

    Args:
        config: an OCIO configuration file, or None.

    Raises:
        ValueError: no configuration is given and $OCIO is not set, or the
            configuration is a built-in one (ocio://...) or not a file.
    """
    config = config or os.environ.get('OCIO')
    if not config:
        raise ValueError('give --config, or set OCIO')
    if config.startswith('ocio://'):
        raise ValueError(
            '%s: built-in configurations are not supported; give the '
            'configuration file' % config
        )
    if not os.path.isfile(config):
        raise ValueError('%s: no such configuration file' % config)
    return config


_KEYS = ('active_displays:', 'active_views:', 'search_path:')


def _continues(lines, i):
    """Tells whether the value of the key on lines[i] goes on past that line.

    Args:
        lines: the lines of the configuration.
        i: the index of the line of the key.

    Returns:
        True if the next line that is neither blank nor a comment is indented
        or is a `- ` list item, as in a YAML block list.
    """
    for line in lines[i + 1:]:
        if not line.strip() or line.lstrip().startswith('#'):
            continue
        return line[0] in ' \t-'
    return False


def _unquote(value):
    """Returns value without its enclosing quotes or its trailing comment."""
    if value[:1] in ('"', "'"):
        end = value.find(value[0], 1)
        if end > 0:
            return value[1:end]
    return re.split(r'\s#', value, maxsplit=1)[0].rstrip()


def write_reference_config(src, dst):
    """Writes the copy of src that the reference host accepts, as dst.

    Args:
        src: the OCIO configuration file to copy.
        dst: the copy to write; its directory is created if needed.

    Returns:
        dst.

    Raises:
        ValueError: src writes active_displays, active_views or search_path
            in a form that the tool does not support (see the module
            docstring).
    """
    base = os.path.dirname(os.path.abspath(src))
    with open(src) as f:
        lines = f.readlines()
    out = []
    for i, line in enumerate(lines):
        if not line.startswith(_KEYS):
            out.append(line)
            continue
        key, value = line.split(':', 1)
        value = value.strip()
        if _continues(lines, i):
            raise ValueError(
                '%s:%d: %s is a block list or goes on over several lines; '
                'write it on one line' % (src, i + 1, key)
            )
        if key != 'search_path':
            continue
        if value.startswith('['):
            raise ValueError(
                '%s:%d: search_path is a list; write it as one string, '
                '"dir1:dir2"' % (src, i + 1)
            )
        paths = _unquote(value).split(':')
        out.append(
            'search_path: "%s"\n'
            % ':'.join(os.path.join(base, p) for p in paths)
        )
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
        print(write_reference_config(source_config(args.config), args.out))
    except (ValueError, OSError) as e:
        sys.exit('ref_ocio.py: %s' % e)


if __name__ == '__main__':
    main()
