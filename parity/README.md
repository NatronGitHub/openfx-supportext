# Reference-host parity tools

**TL;DR.** Small tools for parity tests, which render the same scene in a
host under test and in a reference host (Foundry's Nuke) and compare the
pixels: tiles for images too large for the reference host's free edition, an
OCIO configuration copy that the reference host accepts, and SeNoise's
histogram against the reference host's Noise. The plug-in repositories call
them through their `SupportExt` submodule.

## Summary

Two obstacles come up in nearly every parity test. The free non-commercial
edition of the reference host refuses images larger than 1920x1080:
`make_tiles.py` cuts such an image into at most 4x4 exact tiles, and
`TiledRead.gizmo` reads them back in place. The reference host's OCIO v2
rejects some configurations that other hosts accept, such as the blender
configuration of
[OpenColorIO-Configs](https://github.com/imageworks/OpenColorIO-Configs):
`ref_ocio.py` writes a copy that it accepts, with no change to any colour
space or look. A third tool serves a narrower purpose: openfx-io's SeNoise
and the reference host's Noise have the same parameters but different
histograms, and `noise_quantiles.py` measures both, which is what a colour
lookup mapping one onto the other is built from.

## Introduction

The dependency goes one way only: Natron-Tests and the plug-in repositories
may depend on SupportExt, but SupportExt never depends on Natron, Natron-Tests
or a plug-in repository. This directory therefore holds only code that is
independent of Natron: no Natron binary, no Natron Python API, no Natron
project format, and no Natron paths or environment variables. The parity tests
themselves, and any code that reads a host's project files or runs a
particular host, belong to the repositories that run them. Natron-Tests keeps
the Natron-dependent tools (dumping Natron projects, converting them into
reference-host scripts, rendering with NatronRenderer), and its own copy of
`ref_ocio.py` keeps `natron_config()`, which finds Natron's bundled OCIO
configuration and which its `node_diff.py` calls.

The first section below says how a repository calls the tools, the next three
describe them, then come the requirements, and last, why the Transform3x3
Clamp helpers of `tests/cmake/tools/` are not part of this set.

## Calling the tools from a repository

The plug-in repositories have SupportExt as a submodule named `SupportExt`,
so the tools are at `SupportExt/parity/` in their checkouts. They run as
commands:

    python3 SupportExt/parity/make_tiles.py big.png --name Read1 --out tiles
    python3 SupportExt/parity/ref_ocio.py --config config.ocio

A Python test suite can also import them by putting that directory on
`sys.path`:

    sys.path.insert(0, os.path.join(REPO_ROOT, 'SupportExt', 'parity'))
    import make_tiles
    import ref_ocio

The calling repository keeps the work directories that the tools write (the
tiles, the OCIO copy) out of its own history with its `.gitignore`. A change
to a tool reaches a caller only when it bumps its submodule. When the change
alters a generated script or a measured difference, the bump goes in the same
pull request as the regenerated files.

## Tiles: make_tiles.py and TiledRead.gizmo

`make_tiles.py` cuts an image or an image sequence into the tiles that
`TiledRead.gizmo` reads. The grid has at most 4x4 tiles, with rows counted
from the top. Every tile has the same size except those of the last column
and the last row, which get what is left. The tiles are PNG files with the
input's bit depth, or OpenEXR files for floating-point input. The tool prints
a `TiledRead` node with its knob values, and writes them as JSON with
`--json`. `make_tiles.plan()` gives the same tiling to a script that imports
it.

`TiledRead.gizmo` puts the tiles back together. It reads each tile raw, moves
it into place by whole pixels with an impulse filter, and adds the tiles to a
black transparent Constant of the output format. The tiles don't overlap, so
the sum is exact. It then converts the input colourspace to the working space.
Its output format is the size of the last tile, because the free edition also
refuses larger formats; the full image is its bounding box, so a node that
clips to the format (a Crop to format, a Write to a format without a data
window) sees only that corner. This directory must be on the reference host's
plug-in path for the gizmo to be found.

## OCIO: ref_ocio.py

`ref_ocio.py` copies the OCIO configuration given by `--config`, else by
`$OCIO` (the OCIO library's own variable), to `--out` (default
`ocio/config.ocio`). The copy leaves out the `active_displays` and
`active_views` lines, so every display stays available, and it makes the
search path absolute, so the copy works from any directory. A script that
imports it calls `ref_ocio.write_reference_config(src, dst)`. Finding a
host's bundled configuration is left to the caller.

The tool reads the configuration line by line, not as YAML. It supports these
three keys written on one line each, at the start of the line:
`search_path: luts` or `search_path: "luts:more"` (single or double quotes),
and `active_views: [a, b]` or a bare value. It refuses, with an error, these
keys written as block lists (`- item` lines under the key) and a flow list
(`[a, b]`) for `search_path`, instead of writing a broken copy. It also
refuses a missing file and the built-in configurations (`ocio://...`).

## Noise histograms: noise_quantiles.py

`noise_quantiles.py` takes one noise type (fBm or turbulence), octave count,
gain, lacunarity and X/Y rotation. It computes SeNoise with
[SeExpr](https://github.com/wdas/SeExpr)'s noise formula, reading its gradient
table from SeExpr's `SeNoiseTables.h`, and renders the reference host's Noise
headless at the same parameters. Each noise is sampled at two sizes and
sixteen z slices. The tool prints one JSON entry, with the parameters as its
key and both noises' values at the same 26 ranks (`ref` and `senoise`). The
reference host runs through the program named by `$REFHOST_RUN`, called as
`$REFHOST_RUN SCRIPT.py LOG`, which runs the script in the reference host's
Python, writes its output to `LOG` and exits with the host's status.

## Requirements

The tools need Python 3.8 or later and its standard library. Some steps need
more:

- `make_tiles.py` cuts the tiles with `oiiotool` (OpenImageIO), found
  through `--oiiotool`, `$OIIOTOOL` or the `PATH`. Without it, Pillow cuts
  8-bit images and 16-bit grey PNG or TIFF files. Other inputs need
  `oiiotool`.
- `noise_quantiles.py` needs numpy, the OpenImageIO Python module, the
  reference host (through `$REFHOST_RUN`), and `SeNoiseTables.h` from the
  SeExpr library's sources.
- `ref_ocio.py` needs only the standard library.

None of these tools has unit checks yet, so SupportExt's CI doesn't run them.
The parity tests that call them check them, locally.

## The Transform3x3 Clamp helpers

`tests/cmake/tools/clamp_parity_probe.py` and `clamp_parity_header.py` also
talk to the reference host, but they stay with the test they feed. The probe
records the reference host's renders of a few Transform scenes once. The
header writer turns that record into `transform3x3_clamp_parity.h`, the data
of SupportExt's own C++ test of Transform3x3's Clamp. They share no code with
the tools here, and no other repository calls them.
