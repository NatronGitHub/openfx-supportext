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
"""Cuts an image or an image sequence into the tiles that TiledRead.gizmo reads.

The non-commercial edition of the reference host refuses images larger than
1920x1080. TiledRead.gizmo (next to this file) puts such an image back together
from tiles that are exact copies of it: this tool cuts them and gives the
gizmo's knob values.

The grid has at most 4x4 tiles, with rows counted from the top of the image.
Every tile is tile_width x tile_height, except the tiles of the last column and
of the last row, which get what is left. Tile (row r, column c) of frame f is
written as NAME_tile<r>_<c>[.<f>].<ext>. The frame number has the input's
padding. The tiles are PNG files, 8 or 16 bits per channel like the input, or
OpenEXR files when the input holds floating-point values.

The tiles are cut with oiiotool (OpenImageIO), found through --oiiotool, then
$OIIOTOOL, then the PATH. oiiotool copies the pixels exactly, as OpenImageIO
decodes them. Without oiiotool, Pillow cuts the images that it reads: 8-bit
images, and 16-bit grey PNG or TIFF files. Other inputs (OpenEXR,
floating-point TIFF, 16-bit colour images) need oiiotool. A JPEG decoded by
Pillow may differ slightly from the same file decoded by OpenImageIO.

Usage:
    make_tiles.py INPUT [--frames A-B] [--max 1920x1080] [--out DIR]
                  [--name NAME] [--json FILE] [--oiiotool PATH]

INPUT is a file or a sequence pattern (%04d or ####). Without --frames, the
frame range of a pattern is that of the files that exist. The tool prints a
TiledRead node with the knob values (the file knob points at the tiles in DIR,
default tiles/), and writes them to --json FILE as JSON when asked.
"""

import argparse
import dataclasses
import glob
import json
import os
import re
import shutil
import subprocess
import sys
from typing import Optional, Tuple

DEFAULT_MAX = (1920, 1080)
MAX_GRID = 4  # TiledRead.gizmo has 4x4 Reads
FLOAT_EXTENSIONS = ('.exr', '.hdr')


@dataclasses.dataclass
class Tiling:
    """How one input is cut, and the TiledRead knob values that read it back.

    Attributes:
        input: the input file or sequence pattern (printf style, %04d).
        frames: (first, last) for a sequence, None for a single image.
        width: the width of the image.
        height: the height of the image.
        columns: the number of columns of tiles.
        rows: the number of rows of tiles.
        tile_width: the width of the tiles, except those of the last column.
        tile_height: the height of the tiles, except those of the last row.
        name: the prefix of the tile files.
        ext: the extension of the tile files ('.png' or '.exr').
        padding: the number of digits of the frame numbers (0 for a single
            image).
    """

    input: str
    frames: Optional[Tuple[int, int]]
    width: int
    height: int
    columns: int
    rows: int
    tile_width: int
    tile_height: int
    name: str
    ext: str
    padding: int

    @property
    def output_format(self):
        """The (width, height) of the gizmo's format: that of the last tile.

        The non-commercial edition refuses a format larger than 1920x1080, so
        the gizmo can't have the format of the image.
        """
        return (
            self.width - (self.columns - 1) * self.tile_width,
            self.height - (self.rows - 1) * self.tile_height,
        )

    def cuts(self):
        """Yields (row, column, x, y, width, height) for each tile.

        x and y are counted from the top left of the image.
        """
        for r in range(self.rows):
            y = r * self.tile_height
            h = min(self.tile_height, self.height - y)
            for c in range(self.columns):
                x = c * self.tile_width
                yield r, c, x, y, min(self.tile_width, self.width - x), h

    def tile_file(self, row, column, frame=None):
        """The file name of a tile (frame: None for a single image)."""
        base = '%s_tile%d_%d' % (self.name, row, column)
        if frame is not None:
            base += '.%0*d' % (self.padding, frame)
        return base + self.ext

    def pattern(self):
        """The tile file pattern of the gizmo's file knob.

        %r is the row and %c the column.
        """
        base = '%s_tile%%r_%%c' % self.name
        if self.frames:
            base += '.%%0%dd' % self.padding
        return base + self.ext

    def knobs(self, tiles_dir):
        """The TiledRead knob values, as .nk text, for tiles in tiles_dir."""
        first, last = self.frames or (1, 1)
        w, h = self.output_format
        return {
            'file': '"%s/%s"' % (tiles_dir, self.pattern()),
            'columns': str(self.columns),
            'rows': str(self.rows),
            'tile_width': str(self.tile_width),
            'tile_height': str(self.tile_height),
            'image_height': str(self.height),
            'first': str(first),
            'last': str(last),
            'format': '"%d %d 0 0 %d %d 1 %s_format"' % (w, h, w, h, self.name),
        }

    def frame_list(self):
        """The frames to cut: a list of ints, or [None] for a single image."""
        if not self.frames:
            return [None]
        return list(range(self.frames[0], self.frames[1] + 1))

    def input_file(self, frame):
        """The input file of a frame (None for a single image)."""
        return self.input if frame is None else self.input % frame


def printf_pattern(path):
    """Returns (pattern, padding): #### becomes %04d.

    The padding is 0 when path is not a sequence.
    """
    m = re.search(r'#+', path)
    if m:
        n = len(m.group(0))
        return path[: m.start()] + '%%0%dd' % n + path[m.end() :], n
    m = re.search(r'%0?(\d*)d', path)
    if m:
        return path, int(m.group(1) or 1)
    return path, 0


def existing_frames(pattern):
    """The (first, last) range of the existing files of a printf pattern."""
    m = re.search(r'%0?(\d*)d', pattern)
    if m is None:
        raise ValueError(
            '%s is not a sequence pattern (%%04d or ####)' % pattern
        )
    head, tail = pattern[: m.start()], pattern[m.end() :]
    regex = re.compile(re.escape(head) + r'(-?\d+)' + re.escape(tail) + '$')
    frames = []
    for path in glob.glob(glob.escape(head) + '*' + glob.escape(tail)):
        match = regex.match(path)
        if match is not None:
            frames.append(int(match.group(1)))
    frames.sort()
    if not frames:
        raise ValueError('no file matches %s' % pattern)
    return frames[0], frames[-1]


def find_oiiotool(explicit=None):
    """Returns the oiiotool to use.

    Args:
        explicit: an oiiotool executable, or None.

    Returns:
        explicit, else $OIIOTOOL, else the oiiotool on the PATH, else None.

    Raises:
        ValueError: the oiiotool found is not an executable file.
    """
    tool = explicit or os.environ.get('OIIOTOOL') or shutil.which('oiiotool')
    if tool and not (os.path.isfile(tool) and os.access(tool, os.X_OK)):
        raise ValueError('oiiotool not found or not executable: %s' % tool)
    return tool


def image_info(path, oiiotool=None):
    """Returns (width, height, is_float) for an image file.

    Args:
        path: the image file.
        oiiotool: the oiiotool executable, or None to use Pillow.

    Raises:
        ValueError: the image can't be read.
    """
    if oiiotool:
        out = subprocess.run(
            [oiiotool, '--info', path],
            capture_output=True,
            text=True,
            check=False,
        ).stdout
        m = re.search(r':\s*(\d+)\s*x\s*(\d+),\s*\d+\s*channel,\s*(\w+)', out)
        if not m:
            raise ValueError('oiiotool can not read %s' % path)
        return (
            int(m.group(1)),
            int(m.group(2)),
            m.group(3) in ('half', 'float', 'double'),
        )
    img = _pillow_open(path)
    return img.size[0], img.size[1], False


def plan(
    input_path, frames=None, max_size=DEFAULT_MAX, name=None, oiiotool=None
):
    """Computes the tiling of an image or a sequence, without cutting anything.

    Args:
        input_path: an image file, or a sequence pattern (%04d or ####).
        frames: (first, last) for a sequence; None takes the range of the
            files that exist.
        max_size: the largest (width, height) of a tile.
        name: the prefix of the tile files; None takes the input's base name.
        oiiotool: the oiiotool executable, or None to use Pillow.

    Returns:
        A Tiling.

    Raises:
        ValueError: the input can't be read, or needs more than 4x4 tiles.
    """
    pattern, padding = printf_pattern(input_path)
    if padding:
        frames = (
            (int(frames[0]), int(frames[1]))
            if frames
            else existing_frames(pattern)
        )
        first = pattern % frames[0]
    else:
        frames, first = None, pattern
    width, height, is_float = image_info(first, oiiotool)
    columns, rows = -(-width // max_size[0]), -(-height // max_size[1])
    if max(columns, rows) > MAX_GRID:
        raise ValueError(
            '%s is %dx%d: it needs %dx%d tiles of at most %dx%d, TiledRead '
            'reads at most %dx%d'
            % (
                first,
                width,
                height,
                columns,
                rows,
                max_size[0],
                max_size[1],
                MAX_GRID,
                MAX_GRID,
            )
        )
    if name is None:
        name = (
            os.path.basename(pattern).split('%')[0].split('.')[0].rstrip('._-')
            or 'image'
        )
    is_float = (
        is_float or os.path.splitext(pattern)[1].lower() in FLOAT_EXTENSIONS
    )
    return Tiling(
        input=pattern,
        frames=frames,
        width=width,
        height=height,
        columns=columns,
        rows=rows,
        tile_width=-(-width // columns),
        tile_height=-(-height // rows),
        name=name,
        ext='.exr' if is_float else '.png',
        padding=padding,
    )


def cut(tiling, tiles_dir, oiiotool=None):
    """Writes the tiles of every frame of a tiling into tiles_dir.

    Args:
        tiling: a Tiling from plan().
        tiles_dir: the output directory, made if needed.
        oiiotool: the oiiotool executable, or None to use Pillow.

    Returns:
        The list of the files written.

    Raises:
        ValueError: Pillow can't cut this input exactly (oiiotool is needed).
    """
    os.makedirs(tiles_dir, exist_ok=True)
    written = []
    for frame in tiling.frame_list():
        src = tiling.input_file(frame)
        if oiiotool:
            for r, c, x, y, w, h in tiling.cuts():
                dst = os.path.join(tiles_dir, tiling.tile_file(r, c, frame))
                subprocess.check_call(
                    [
                        oiiotool,
                        src,
                        '--cut',
                        '%dx%d+%d+%d' % (w, h, x, y),
                        '-o',
                        dst,
                    ]
                )
                written.append(dst)
        else:
            img = _pillow_open(src)
            for r, c, x, y, w, h in tiling.cuts():
                dst = os.path.join(tiles_dir, tiling.tile_file(r, c, frame))
                img.crop((x, y, x + w, y + h)).save(dst, 'PNG')
                written.append(dst)
    return written


def make_tiles(
    input_path,
    tiles_dir,
    frames=None,
    max_size=DEFAULT_MAX,
    name=None,
    oiiotool=None,
):
    """plan() then cut(): returns the Tiling."""
    tiling = plan(input_path, frames, max_size, name, oiiotool)
    cut(tiling, tiles_dir, oiiotool)
    return tiling


# Pillow modes that hold the pixels of the file exactly (8 bits, or 16-bit grey)
_PILLOW_EXACT_MODES = (
    '1',
    'L',
    'LA',
    'P',
    'PA',
    'RGB',
    'RGBA',
    'I;16',
    'I;16B',
    'I;16L',
)


def _pillow_open(path):
    """Opens an image with Pillow, checking that Pillow keeps its bit depth."""
    try:
        from PIL import Image  # pylint: disable=import-outside-toplevel
    except ImportError as e:
        raise ValueError(
            'neither oiiotool nor Pillow is available to read %s' % path
        ) from e
    if os.path.splitext(path)[1].lower() in FLOAT_EXTENSIONS:
        raise ValueError(
            '%s: Pillow does not read this format; use oiiotool' % path
        )
    try:
        img = Image.open(path)
        img.load()
    except OSError as e:
        raise ValueError(
            '%s: Pillow can not read it (%s); use oiiotool' % (path, e)
        ) from e
    depth = _bit_depth(path, img)
    if img.mode not in _PILLOW_EXACT_MODES or (
        depth > 8 and not img.mode.startswith('I;16')
    ):
        raise ValueError(
            '%s: Pillow can not copy this %d-bit %s image (mode %s) '
            'exactly; use oiiotool' % (path, depth, img.format, img.mode)
        )
    return img


def _bit_depth(path, img):
    """The bits per channel of the file (PNG, TIFF), else 8."""
    if img.format == 'PNG':
        with open(path, 'rb') as f:
            header = f.read(25)
        return header[24]
    if img.format == 'TIFF':
        bits = img.tag_v2.get(258, 8)
        return max(bits) if isinstance(bits, tuple) else bits
    return 8


def _parse_size(text):
    """Parses a size.

    Args:
        text: a size, as WxH.

    Returns:
        (width, height).

    Raises:
        ValueError: text is not WxH with positive integers.
    """
    match = re.fullmatch(r'(\d+)[xX](\d+)', text.strip())
    if not match or not all(int(v) for v in match.groups()):
        raise ValueError(
            '--max %s: give the size as WxH, e.g. 1920x1080' % text
        )
    return int(match.group(1)), int(match.group(2))


def _parse_frames(text):
    """Parses a frame range.

    Args:
        text: a range, as FIRST-LAST (the frames may be negative), or None
            or empty for the frames that exist.

    Returns:
        (first, last), or None if text is None or empty.

    Raises:
        ValueError: text is not FIRST-LAST with FIRST <= LAST.
    """
    if not text:
        return None
    match = re.fullmatch(r'(-?\d+)-(-?\d+)', text.strip())
    if not match or int(match.group(1)) > int(match.group(2)):
        raise ValueError(
            '--frames %s: give the range as FIRST-LAST, e.g. 1-10' % text
        )
    return int(match.group(1)), int(match.group(2))


def main(argv=None):
    """Cuts the tiles and prints the TiledRead node; see the module docstring.

    Args:
        argv: the command-line arguments, or None for sys.argv[1:].
    """
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    ap.add_argument(
        'input', help='an image file or a sequence pattern (%%04d or ####)'
    )
    ap.add_argument(
        '--frames',
        help='first-last, for a sequence (default: the files that exist)',
    )
    ap.add_argument(
        '--max', default='%dx%d' % DEFAULT_MAX, help='the largest tile (WxH)'
    )
    ap.add_argument(
        '--out',
        default='tiles',
        help='the directory of the tiles (default: tiles)',
    )
    ap.add_argument(
        '--name', help='the prefix of the tile files (default: from the input)'
    )
    ap.add_argument(
        '--json', help='also write the knob values to this JSON file'
    )
    ap.add_argument(
        '--oiiotool',
        help='the oiiotool executable (default: $OIIOTOOL, the PATH)',
    )
    args = ap.parse_args(argv)
    try:
        frames = _parse_frames(args.frames)
        oiiotool = find_oiiotool(args.oiiotool)
        if not oiiotool:
            print(
                'make_tiles.py: no oiiotool, cutting with Pillow',
                file=sys.stderr,
            )
        tiling = make_tiles(
            args.input,
            args.out,
            frames,
            _parse_size(args.max),
            args.name,
            oiiotool,
        )
    except ValueError as e:
        sys.exit('make_tiles.py: %s' % e)
    knobs = tiling.knobs(os.path.abspath(args.out))
    # the input colourspace (in_colorspace) is left to the user: it depends on
    # the file
    print(
        'TiledRead {\n inputs 0\n%s name %s\n}'
        % (''.join(' %s %s\n' % kv for kv in knobs.items()), tiling.name)
    )
    if args.json:
        first, last = tiling.frames or (1, 1)
        with open(args.json, 'w') as f:
            json.dump(
                {
                    'file': os.path.join(
                        os.path.abspath(args.out), tiling.pattern()
                    ),
                    'columns': tiling.columns,
                    'rows': tiling.rows,
                    'tile_width': tiling.tile_width,
                    'tile_height': tiling.tile_height,
                    'image_width': tiling.width,
                    'image_height': tiling.height,
                    'first': first,
                    'last': last,
                    'format': list(tiling.output_format),
                },
                f,
                indent=1,
            )


if __name__ == '__main__':
    main()
