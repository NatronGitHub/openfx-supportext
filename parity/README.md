# Reference-host parity tools

**TL;DR.** Small tools for parity tests, which render the same scene in a
host under test and in a reference host (Foundry's Nuke) and compare the
pixels: a writer of reference-host scripts from OFX nodes, a node-by-node
comparison with the reference host, tiles for images too large for the
reference host's free edition, an OCIO configuration copy that the reference
host accepts, SeNoise's histogram against the reference host's Noise, the
statistics of a grain with their comparison, the numpy twin of the grain
fit of `ofxsGrainFit.h`, and the reference renders of Downscale Filtering's
Rows (compat). The plug-in repositories call them through their `SupportExt`
submodule.

## Summary

A parity test of a whole scene starts from a project of the host under test
and needs the same scene as a reference-host script. `nk.py` writes that
script: its node blocks, groups and masks, the layout of the node graph, and
one converter per OFX plug-in (openfx-misc, openfx-io, CImg), which maps the
node's parameters onto the reference node's knobs and writes a row of the
mapping table, saying how exact the mapping is. The host under test's side
reads its own project format and gives `nk.py` a context, through which the
converters read the parameter values, and registers its own built-in nodes
there. `refhost_diff.py` then renders the script in the reference host node
by node, one image per node and frame, and compares each with the image that
the host under test wrote for the same node.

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
lookup mapping one onto the other is built from. Then, a grain is random, so
the grain tests compare its statistics rather than its pixels:
`grainstats.py` measures them and compares two grains within bounds set by
their sampling errors, and `grainfit.py`, the numpy twin of the C++ library
`ofxsGrainFit.h`, fits a grain generator's parameters to a sample. Last,
`rows_compat.py` serves SupportExt's own tests: it renders the scenes of
Downscale Filtering's Rows (compat) in the reference host and writes the
table that the C++ test of that option compares with.

## Introduction

The dependency goes one way only: Natron-Tests and the plug-in repositories
may depend on SupportExt, but SupportExt never depends on Natron, Natron-Tests
or a plug-in repository. This directory therefore holds only code that is
independent of Natron: no Natron binary, no Natron Python API, no Natron
project format, and no Natron paths or environment variables. The parity tests
themselves, and any code that reads a host's project files or runs a
particular host, belong to the repositories that run them. Natron-Tests keeps
the Natron-dependent layer: dumping Natron projects, converting Natron's
built-in nodes and giving `nk.py` its context, rendering with NatronRenderer,
and finding Natron's bundled OCIO configuration (its `natron_ocio.py`).

The first section below says how a repository calls the tools, the next eight
describe them (the script writer, the node-by-node comparison, the tiles, the
OCIO copy, the noise histograms, the grain statistics, the grain fit and
Rows (compat)'s reference renders), then come the requirements and the
tests, and last, why the Transform3x3 Clamp helpers of `tests/cmake/tools/`
are not part of this set.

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

## Scripts: nk.py

`nk.py` is a module, not a command. Its `convert(ctx, node)` writes one
node's block, `emit()` the blocks of a node list (groups and masks included),
`mapping_table()` the mapping table of the nodes that `emit()` converted, and
`layout()` places the nodes as the host under test's graph does. Each
converter is keyed by its plug-in ID and returns the reference class, its
knobs, its inputs and the rows of the mapping table. The class is a reference
node class or one of four pseudo-classes (`PSEUDO_CLASSES`) that `emit()`
writes as a group or a gizmo: `GroupBody` (a group of several reference
nodes), `RawGroup` (a group of ready script text), `ReadPremult` (a Read and
a Premult) and `TiledRead` (the gizmo below); the module docstring gives the
knobs of each. A node whose plug-in has no converter, or whose converter
refuses one of its values (it raises `Refused`, a `ValueError`, for a choice
that the reference node lacks, or a value that a script can't hold: a NaN, an
infinity), becomes a placeholder, a labelled NoOp on its first input: the
conversion goes on, and the placeholder's row and the context's
`placeholders` give the reason. Any other error of a converter stops the
conversion, as does a node name that is not a valid reference-host name (a
`ValueError`); the values that contain spaces or TCL's special characters are
quoted (`tcl_quote()`). A known difference
between the plug-in and the reference node is written as a row of that table,
never reproduced (the reference host's defects included), so the measured
difference stays visible.

The context is an object of the caller's, and everything that the host adds to
the OFX plug-ins reaches `nk.py` through it, so `nk.py` names no host node,
knob or file format. Its methods give the effective values of a node's
parameters (`p`, `v`, `opt`, `animated`, `value_script`, `scalar`, `vec`,
`process_channels`), with x of the canonical 2D parameters (`canonical_xy`, by
plug-in ID and major version) already in pixels, a node's inputs by clip name
(`inputs`, `input_slots`), its plug-in ID and major version (`plugin`,
`saved_plugin`, `version`), the saved curves of a parameter with named key
interpolations (`curves`), the host's mask channel and planes (`mask`, `plane`,
`layer`), the note for a one-channel plane read as RGBA (`one_channel_note`),
and the caller's own note on a node for its mapping row (`note`). Its
attributes hold the host's own converters and the plug-ins that read their
planes themselves (`converters`, `planes_handled`), the parameters read so far
(`used`), the layers, the placeholders written for unknown and refused nodes,
and whether the target is the free non-commercial edition (`non_commercial`).
`layout()` and `backdrop_text()` take the width of the host's default node,
which scales its positions. The module docstring lists the methods with their
arguments, and `test_nk.py` has a minimal context made of dictionaries.

The script names its paths through placeholders: `@NK_DIR@/tiles` for the
tiles and `@PROJECT_DIR@/...` for the project's files, as the caller's Read
converters write them. The caller replaces `@NK_DIR@` with the script's
directory (or a TCL expression for it), and `refhost_diff.py` replaces the
`@PROJECT_DIR@` and `@TILES_DIR@` that are left when it loads the script.

## Comparisons: refhost_diff.py

`refhost_diff.py` renders the script in the reference host and compares it
with the host under test, node by node. For every node on the rendered path,
the reference host writes `WORK/out/ref_<node>.<frame>.exr` (32-bit float,
linear, cropped to the project format), and the host under test is expected to
have written `WORK/out/<test>_<node>.<frame>.exr` the same way. Before
rendering, the `ref` step removes the reference images of the nodes and frames
it probes, so that a probe that fails leaves a missing frame, not an image of
an earlier run. In a batched run, the reference host sometimes writes the
image of the previous probe's last frame as a probe's first frame, not every
time; after the batch, a probe whose first image has the same pixels as the
previous probe's last image is probed again alone on that frame, and its new
image is kept (two nodes may legitimately give the same image). The step
prints a `RETRY` line for each, writes them to `WORK/retries.json`, and the
`cmp` step notes them in `WORK/MAPPING.md`. The `cmp` step gives the mean and
maximum absolute difference per channel of each pair, over the pixels that are
finite in both images, counts apart the pixels that are not finite in one
image (a NaN in both is equal), and runs `idiff` on the nodes of
`--idiff-nodes`. It then writes `WORK/MAPPING.md`, a copy of the mapping table
of `--mapping` with the measured differences, the non-finite mismatches and
the missing frames in its last column; `--mapping` itself is left as it is.
The `bake` step makes the Roto shapes of `--roto` through the reference host's
Python roto API, writes their curves into the script and, for the free
edition, saves its `.nknc` copy; the module docstring gives the schema of the
`--roto` file. A caller that renders its own side can import the module and
reuse its options (`add_arguments()`) and steps (`bake()`, `run_ref()`,
`compare()`), as Natron-Tests does for Natron:

    python3 SupportExt/parity/refhost_diff.py --project-dir DIR \
        --nk SCRIPT.nk --roto ROTO.json --tiles TILES.json --ocio CONFIG \
        --work /tmp/DIR --test PREFIX --steps ref,cmp

The reference host runs through `refhost.py`, which calls the program named by
`$REFHOST_RUN` as `$REFHOST_RUN SCRIPT.py LOG`: it runs the script in the
reference host's Python, writes its output to `LOG`, stops it after
`$REFHOST_TIMEOUT` seconds and exits with the host's status.
`noise_quantiles.py` and `rows_compat.py` run their scripts through
`refhost.run_checked()`, which also fails when the log has no `DONE`. A step
that fails raises `RefhostError`; the command reports it and exits with status
1, as it does when a reference run or `idiff` fails.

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
key's X/Y Rotate are SeNoise version 1's, which turns the lattice otherwise
than version 2: `nk.py` uses an entry for a node of either version whose
lattice plane has the entry's normal (the same plane: the entry holds as it
does for another size or translation), with the reference's Noise at the
entry's rotations. The reference host runs through `refhost.py`, as for
`refhost_diff.py` above.

## Grain statistics: grainstats.py

`grainstats.py` is a module, not a command. Its input is numpy arrays: the
grain of one channel, the output minus the input, as `(h, w)` or `(frames, h,
w)`, and optionally a mask of the pixels to measure, such as those of one
source level. `grain_statistics(values, lags, mask)` gives, for that channel:

- the histogram: the mean, the standard deviation σ, and the quantiles at
  `RANKS` of the grain minus its mean, divided by σ;
- the radial power spectrum, in the rings of `SPECTRUM_BINS` (in cycles per
  pixel) and normalised to a sum of 1, and its centroid, the mean frequency,
  which gives the grain size (not measured with a mask, since it needs every
  pixel);
- the autocorrelation at each `(dx, dy)` pixel lag, so that the correlation
  along x and along y are apart;
- the pixel count and the correlation area, the sum of the squared
  autocorrelation over the lags up to `area_lag` (32 pixels by default);
- the standard error of each compared value.

A grain whose σ is below `FLAT` has no grain: all its statistics are 0 but the
mean. A NaN or an infinity among the measured values raises a `ValueError`: it
would make every statistic NaN, which a search for the largest difference
skips. `pair_correlation(first, second)` is the correlation of two grains, two
frames or two seeds, both minus their means (0 if either is flat), and with
`lag=(dx, dy)` that of `first(x, y)` and `second(x + dx, y + dy)` where both
exist, such as a grain and its shifted repeat; a lag or a mask that leaves no
pair of pixels, or a NaN or an infinity among the paired values, raises a
`ValueError`. `compare_repeat(correlation)` checks that a pair that must repeat
correlates at least `REPEAT`; a NaN correlation fails it.
`channel_correlation(grain)` gives the matrix of the correlations between the
channels of an `(h, w, channels)` grain.

The standard errors come from the effective number of independent samples,
the pixel count divided by the correlation area: neighbouring pixels of a
grain are correlated, so a sample of large grain holds fewer independent
values than pixels. With several frames, the counts add up. A grain made of
white noise has an area of 1 square pixel, and the area is never taken below
that; SeGrain's grain, measured on its noise at sizes 3 to 12 pixels, has
about 0.31 size². The standard error of the mean uses the sum of the
autocorrelation instead of its squares. Each measured autocorrelation is
biased by the mean subtracted from the grain, which makes that sum too small
on small images and masks, so the lags summed are at most half the measured
pixels, and the sum is corrected for the bias and kept at least the area:
gradient noise, which has no power at frequency 0, has a true sum of 0, and
its mean's error is then that of the area. The standard error of a lag uses
Bartlett's formula on the measured autocorrelation, and those of the
spectrum and the centroid the number of frequencies in each ring.

`compare(expected, actual, tolerances)` compares the statistics of one channel
of two grains, each given as a list of samples (one per seed, say), and
returns a `Check` per statistic: the value where its difference is largest
relative to its bound, the difference, the bound, their ratio (infinite
against a flat side) and whether it passes. The compared values are the mean
in σ, the logs of σ (the intensity) and of the centroid (the size), the shape
quantiles, the spectrum (as the L1 distance of the mean spectra, bounded by
the sum of the errors of its rings) and the lags. `compare_correlation()`
does the same for a correlation between channels, frames or seeds. Two sets
of tolerances are given:

- `TOLERANCES`: the bound is the larger of a floor and 4 standard errors of
  the difference, computed from each sample's effective number of samples.
  It works with a single sample on each side.
- `SPREAD_TOLERANCES`: the bound is a floor plus 4 standard errors of the
  difference, computed from the spread of the samples of each side, which
  needs several samples.

With `paired=True` and `SPREAD_TOLERANCES`, `compare()` compares each sample
with the sample of the same rank on the other side (seed s with seed s): the
difference is the largest over those pairs, and the bound the floor plus the
number of standard errors times the sampling spread, the largest difference
between two samples of one side, which `sample_spread(sides, statistic)`
gives. A test replaces the floors and that number with `_replace()`, as here
for a bound of twice the spread of the seeds:

    tolerances = grainstats.SPREAD_TOLERANCES._replace(
        floors=dict.fromkeys(grainstats.STATISTICS, 0.), standard_errors=2.)
    checks = grainstats.compare(expected, actual, tolerances, paired=True)

The two plug-in repositories each keep their rule, and their results. The
grain tests of openfx-misc compare the seeds' means with `SPREAD_TOLERANCES`
(or a case's own floors), through `compare()` and `compare_correlation()`,
and check their seed repeats with `compare_repeat()`. The SeGrain tests of
openfx-io compare seed s with seed s, paired as above, and bound the
differences by each case's own tolerances, twice the sampling spread that
`sample_spread()` measured.

## Grain fit: grainfit.py

`grainfit.py` is a module, the numpy twin of `ofxsGrainFit.h`, which fits a
lattice-noise grain generator (SeGrain, GrainOFX) to a grain sample; the
method and its accuracy are in [doc/film-grain.md](../doc/film-grain.md). It
has the C++ library's functions and structures, with Python names:
`measure(frames, source, options)` gives a `SampleStats`, the statistics of
the sample per source level; `plane_stats(field)` the statistics of the
generator's noise on one plane, from a vectorized function of the plane's
coordinates; a `Model` holds three of them and the generator's conventions;
`fit(stats, model, options)` gives a `Fit`: the sizes along x and y, the
mix, the intensities and the blacks, the flags of the sizes below the
noise's limit, and the blur of the three fields with its flags (identified,
ambiguous) and its evidence; and
`compare(expected, actual)` compares two samples. Its standard deviation and
lag correlations are the same quantities as `grain_statistics()`'s with a
mask. A change to one of the twins is made in the other.

Two `compare()` functions: a parity test of a plug-in against the reference
host uses `grainstats.py`'s, which compares one channel's full statistics
(quantiles, spectrum, lags) with its 2-D correlation area. A round trip of a
fit, from a sample to the fitted generator's grain, uses `grainfit.py`'s (or
the C++ `compare()`), which compares what `measure()` gives, level by level,
as the generator's C++ test does.

## Rows (compat)'s reference renders: rows_compat.py

Downscale Filtering's Rows (compat) reproduces the reference host's Rows, its
defects included ([doc/filtering.md](../doc/filtering.md)), and
`functional_rows_compat` checks it against the reference host's own 32-bit
float renders, stored in `tests/cmake/functional/rows_compat.inc` (and those
of infinite, NaN and large samples in `rows_compat_inf.inc`).
`rows_compat.py` regenerates these files, from black-box renders only: the
reference host's own Transform, CornerPin2D and Card3D nodes, driven through
its Python API, and read back with `Node.sample()` at pixel centres. It runs
in four steps, each a subcommand described in its docstring: `jobs` writes the
scenes to render (with openfx-misc's `tests/nuke` cases of those three nodes
when given), `render` renders them in the reference host through `refhost.py`,
`scenes` writes the inverse transform and source of each scene for the C++
tool `rows_compat_measure` of `tests/cmake/tools/`, which renders them with
Rows and Rows (compat), and `inc` writes the table from the reference values
and those renders; `infinc` writes `rows_compat_inf.inc` from the jobs `inf` and `reach` in
the same way, and fails if Rows (compat) differs from the reference at any
of their pixels: that table has no expected failures. The samples and twins
of `rows_compat.inc` depend on the implementation at the time they were
written, so both tables are regenerated after a change to Rows (compat).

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
- `refhost_diff.py` needs numpy, the OpenImageIO Python module, `idiff` for
  `--idiff-nodes`, the reference host (through `$REFHOST_RUN`), and
  `oiiotool` or Pillow for the tiles.
- `grainstats.py` and `grainfit.py` need numpy.
- `rows_compat.py` needs numpy for its `jobs`, `scenes`, `inc` and `infinc`
  steps, and the reference host (through `$REFHOST_RUN`) for `render`.
- `nk.py`, `refhost.py` and `ref_ocio.py` need only the standard library.

## Tests

`test_nk.py` tests `nk.py` with a context made of dictionaries: every converter
on its plug-in at its defaults (a table of the defaults of the latest majors,
in a 640x480 project, with the reference node class of each), and each
parameter of that table moved off its default, a choice to one other option,
except a few listed with their reasons (it changes the script or a mapping row
that names it, or the converter refuses it by name), the pixel coordinates of
the canonical 2D parameters, the SeNoise lookup, NoiseOFX's noise size, pixel
aspect ratio, Period, Inject, mask wiring, and mask and premult channels,
GrainOFX's knobs and its sizes at a pixel aspect ratio of 2, and the text and
layout of a script with a node registered by the caller and a placeholder, the
formatting and quoting of the values, masks, planes and the mapping table.
`test_refhost_diff.py` tests the parts of `refhost_diff.py` and
`refhost.py` that need no reference host: the script parsers, the bake of the
Roto curves, the summaries of the differences, the measured column of
`MAPPING.md` and the runner and its check of `DONE`, with a fake
`$REFHOST_RUN`; its check of the
differences of one frame needs numpy and is skipped without it. Both need only
the standard library. `test_grainstats.py` tests `grainstats.py` on synthetic
grain, white noise through a Gaussian filter: two seeds pass, also on small
images and masks, and a 10 % size change fails with both sets of tolerances
and paired, the sampling spread of a side is the largest difference between
its seeds, a grain repeats and independent grain doesn't, a cosine has its
known centroid, anisotropic grain has other correlations along x and y, a
grain correlates with itself at 1 and with independent grain near 0, a shifted
copy correlates at 1 at its lag, also with a mask, the correlation area of
Gaussian grain is its 2π s², gradient noise keeps a mean's error, and wrong
inputs are refused, lags without a pair and NaN and infinite values included
(those outside the mask leave the statistics finite); it needs numpy and is
skipped without it. `test_grainfit.py` tests `grainfit.py` on
samples of SeGrain's model on the fBm of `ofxsNoise.h` (ported to numpy there,
its recorded values checked): the fit recovers the parameters, reports the
sizes below the limit and fixes the black of a single level, gives a channel
whose levels are all 0 an intensity of 0 and its mean amplitude as the black,
fixes the black of a channel flat at a level above 0 beside channels that
spread, reports the sizes at the lookup's coarse end of a clean plate that
doesn't match the sample, refuses a sample without grain (`SampleError`, also
for float rounding at the level 100), bounds a negative intensity at 0 with
`non_negative_intensity`, with and without a fixed black, bounds a line whose
amplitude would be negative at the edge of the sampled levels with
`non_negative_amplitude` (and `bound_amplitude()` gives the least squares of a
brute-force grid search under that bound), identifies a
blur
of 1 pixel, with and without a mix, with the intensity and the black of the
grain before the blur, and none in unblurred grain, a black strip without grain
and pixels that aren't finite leave the fit unchanged, the measured statistics
are `grainstats.py`'s, two seeds compare equal and a 10 % size change doesn't;
with `GRAINFIT_CPP` naming the C++ test program `functional_grain_fit`, it also
checks that the twin gives the C++ results on that program's samples, within
1e-9 of each statistic's scale. It needs numpy and is skipped without it.
`test_rows_compat.py` tests the parts of `rows_compat.py` that need no
reference host: the inverse transforms of the Transform (a translation, a scale
about a centre, a rotation, on points mapped by hand), of four point pairs and
of Card3D (its defaults are the identity, a turn in its plane is the
Transform's rotation, a card twice as far is a scale of one half, a tilt keeps
the centre and its horizontal line), the source expressions against numpy, and
the `render` step with a fake `$REFHOST_RUN`, which fails on a non-zero status
or a log without `DONE`; all but the `render` checks need numpy and are skipped
without it. SupportExt's CI runs the five (`test_grainfit.py` with the C++
program):

    python3 -I parity/test_nk.py
    python3 -I parity/test_refhost_diff.py
    python3 -I parity/test_grainstats.py
    python3 -I parity/test_rows_compat.py
    GRAINFIT_CPP=<functional_grain_fit> python3 -I parity/test_grainfit.py

The reference-host renders themselves are checked by the parity tests that
call the tools, locally.

## The Transform3x3 Clamp helpers

`tests/cmake/tools/clamp_parity_probe.py` and `clamp_parity_header.py` also
talk to the reference host, but they stay with the test they feed. The probe
records the reference host's renders of a few Transform scenes once. The
header writer turns that record into `transform3x3_clamp_parity.h`, the data
of SupportExt's own C++ test of Transform3x3's Clamp. They share no code with
the tools here, and no other repository calls them.
