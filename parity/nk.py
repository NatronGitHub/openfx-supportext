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
"""Writes reference-host scripts (.nk text) from OFX nodes, node by node.

The host-independent core of a conversion: the .nk writer (node blocks, groups,
masks, the layout of the node graph) and the converters of OFX plug-ins
(openfx-misc, openfx-io, CImg), each keyed by its plug-in ID. A converter
returns (class, knobs, {reference input index: input label}, rows), where rows
are (parameter mapping, exactness) notes for the mapping table; emit() writes
the nodes and mapping_table() the table.

The class is a reference-host node class, or one of PSEUDO_CLASSES, which
node_text() expands:
- 'GroupBody': a Group; knobs['_g'] is the GroupBody of its nodes;
- 'RawGroup': a Group of ready .nk text: knobs['_text'] (its body) and
  knobs['_n'] (its number of inputs);
- 'ReadPremult': a Group of a Read (knobs['read'], its knobs) and a Premult;
- 'TiledRead': the TiledRead gizmo of TiledRead.gizmo; knobs['_tiling'] is the
  make_tiles.Tiling, knobs['colorspace'] the file's colourspace,
  knobs['_premult'] whether the file is unpremultiplied, and
  knobs['auto_alpha'] 'true' for an opaque RGB file.
The text names the tiles' directory '@NK_DIR@/tiles', and the caller's Read
converters name the project's files '@PROJECT_DIR@/...'. The caller replaces
@NK_DIR@ with the script's directory (or a TCL expression for it) and may make
@PROJECT_DIR@ relative to it; refhost_diff.py replaces the @PROJECT_DIR@ and
@TILES_DIR@ left when it pastes the script.

The caller reads its own project format and gives the converters a context.
Everything the host adds to the OFX plug-ins (its mask and plane selectors, its
curve format, its node names) reaches nk.py through it. The context provides:
- p(node, name), v(node, name, dim), opt(node, name), animated(node, name, dim),
  value_script(node, name, dim, scale, offset), scalar(node, name, dim),
  vec(node, name, n, scale), process_channels(node, default): the effective
  values of the plug-in's parameters (the context applies the pixel aspect
  ratio: x of the canonical 2D parameters of canonical_xy() is in pixels); opt()
  gives a choice as the plug-in's option ID (such as 'cubic'), not its label;
- par: that pixel aspect ratio;
- inputs(node): {input label: source node}; input_slots(node): [(index, label,
  source or None)]; the labels are the plug-in's clip names;
- plugin(node), saved_plugin(node): the plug-in ID (as rendered, and as
  saved); version(node): the plug-in major version;
- curves(node, name): the saved curves of a parameter, each a list of keys
  (time, value, interpolation, left slope, right slope), the interpolation
  named 'constant', 'linear', 'smooth', 'catmull-rom', 'cubic', 'horizontal',
  'free' or 'broken'; or None;
- mask(node): the mask channel ('R', 'G', 'B' or 'A' of the mask input's
  colour plane), or None when the node is not masked; it raises Refused for a
  mask that has no counterpart;
- plane(node, label): the plane that the node reads from its input label, or
  writes (label None); None for the colour plane;
- layer(plane): the reference layer of a plane ('rgba' for the colour plane);
- one_channel_note(plane): the note for a one-channel plane read as RGBA, or
  None;
- note(node): a note of the caller's on the node for its mapping row, or None;
- converters ({plug-in ID: converter}) and planes_handled (plug-in IDs that
  read their planes themselves): the host's own nodes, which the caller
  registers there;
- used ({node: parameter names read}), layers ({reference layer: channels}),
  placeholders ([(node, plug-in ID)] of the nodes without a converter, and
  [(node, 'plug-in ID refused (reason)')] of those whose converter refused a
  value: both become placeholders, and the conversion goes on) and
  non_commercial (the free edition of the reference host).

No reference-host defect is reproduced: a known difference is a note in the
mapping table.
"""

import math
import re

FORMAT_NAME = 'ProjectFormat'

# The classes that a converter may return besides the reference host's own
# (node_text() writes them; see the module docstring)
PSEUDO_CLASSES = ('GroupBody', 'RawGroup', 'ReadPremult', 'TiledRead')


class Refused(ValueError):
    """A converter's refusal of a value that it can't convert.

    convert() makes the node a placeholder with the message as its reason; any
    other exception is an error of the converter and stops the conversion.
    """


def fmt(x):
    """Formats a number for .nk text: an integer when it is one, else repr.

    Raises:
        Refused: x is not finite.
    """
    if isinstance(x, bool):
        return 'true' if x else 'false'
    if isinstance(x, int):
        return str(x)
    x = float(x)
    if not math.isfinite(x):
        raise Refused('non-finite value %r' % x)
    if x == int(x) and abs(x) < 2**53:
        return str(int(x))
    return repr(x)


_BARE = re.compile(r'[A-Za-z0-9_.+-]+')

_NODE_NAME = re.compile(r'[A-Za-z_][A-Za-z0-9_]*')

_TCL_SPECIAL = re.compile(r'[\\"$\[\]]')


def tcl_quote(text, always=False):
    """A string as a .nk value: bare if it is one plain word, else quoted.

    The quoted form escapes the characters that TCL interprets inside double
    quotes (backslash, double quote, dollar and brackets). Values that are
    TCL on purpose (expressions, curves, {lists}) are not passed through it.

    Args:
        text: the string, such as a file path, a colourspace or a label.
        always: quote even a plain word (knobs that the reference host
            writes quoted).
    """
    if not always and _BARE.fullmatch(text):
        return text
    return '"%s"' % _TCL_SPECIAL.sub(r'\\\g<0>', text)


# The 2D positions and sizes that the converters write in canonical
# coordinates, by their OFX double type (XY and XYAbsolute) or by the plug-in's
# convention (GrainOFX's Plain sizes): the reference host has them in pixels, so
# x is divided by the pixel aspect ratio (y is the same in both).
# Keyed by plug-in ID, or by (plug-in ID, major version) for a plug-in whose
# majors have different parameters; look them up with canonical_xy().
CANONICAL_XY = {
    'net.sf.cimg.CImgBlur': {'size'},
    'net.sf.openfx.TransformPlugin': {'translate', 'center'},
    # version 1, built from Transform; version 2 has other parameters
    ('net.sf.openfx.DirBlur', 1): {'translate', 'center'},
    'net.sf.openfx.GodRays': {'translate', 'center'},
    'net.sf.openfx.CornerPinPlugin': {
        '%s%d' % (s, i) for s in ('to', 'from') for i in range(1, 5)
    },
    'net.sf.openfx.CropPlugin': {'bottomLeft', 'size'},
    'net.sf.openfx.Radial': {'bottomLeft', 'size'},
    'net.sf.openfx.Ramp': {'point0', 'point1'},
    'net.sf.openfx.SeNoise': {
        'noiseSize',
        'transformTranslate',
        'transformCenter',
    },
    'net.sf.openfx.NoisePlugin': {
        'noiseSize',
        'transformTranslate',
        'transformCenter',
        'p0',
        'p1',
    },
    # its sizes are canonical, the reference Grain2's in pixels
    'net.sf.openfx.GrainPlugin': {'redSize', 'greenSize', 'blueSize'},
}


def canonical_xy(plugin, major):
    """The canonical 2D parameters of a plug-in major version (CANONICAL_XY).

    Args:
        plugin: the plug-in ID.
        major: the plug-in major version.

    Returns:
        A frozenset of the names of the parameters whose x is divided by the
        pixel aspect ratio: the entry of (plugin, major), else that of plugin,
        else an empty one.
    """
    return frozenset(
        CANONICAL_XY.get((plugin, major), CANONICAL_XY.get(plugin, ()))
    )


# The reference host's names of the plug-ins' filters (the option IDs of
# SupportExt's ofxsFilter.h), for its Transform and CornerPin2D, as the
# reference cases of openfx-misc name them (tests/nuke/cases/Transform.py and
# CornerPin.py); the reference has no box filter there.
REF_FILTERS = {
    'impulse': 'impulse',
    'bilinear': 'linear',
    'cubic': 'cubic',
    'keys': 'Keys',
    'simon': 'Simon',
    'rifman': 'Rifman',
    'mitchell': 'Mitchell',
    'parzen': 'Parzen',
    'notch': 'notch',
    'lanczos4': 'Lanczos4',
    'lanczos6': 'Lanczos6',
    'sinc4': 'Sinc4',
}


# The reference LensDistortion's filter names are not in any reference case:
# only the plug-in's default filter, which has the same name, is converted.
REF_LENS_FILTERS = {'cubic': 'cubic'}


def ref_filter(ctx, node, names=REF_FILTERS):
    """The reference name of the plug-in's filter.

    Raises:
        Refused: the filter has no reference counterpart in names.
    """
    f = ctx.opt(node, 'filter')
    if f not in names:
        raise Refused('filter %s not converted: %s' % (f, node))
    return names[f]


def scale_dims(ctx, node, uniform='uniform'):
    """The dimensions of the scale that x and y use: x for both when Uniform."""
    return (0, 0) if ctx.v(node, uniform) else (0, 1)


def scale_knob(ctx, node, scale='scale', uniform='uniform'):
    """The scale knob: one value with Uniform, which ignores the y scale."""
    if ctx.v(node, uniform):
        return ctx.scalar(node, scale)
    return ctx.vec(node, scale, 2)


def mask_knobs(ctx, node, knobs):
    """Sets the mask channel of a masked node, from the context's mask."""
    chan = ctx.mask(node)
    if chan is not None:
        knobs['maskChannelInput'] = 'rgba.' + NK_CHANNEL[chan]
        if ctx.v(node, 'maskInvert'):
            knobs['invert_mask'] = 'true'


def mix_knob(ctx, node, knobs, name='mix'):
    """Sets the reference mix knob from the plug-in's mix, unless it is 1."""
    if ctx.p(node, name) is not None and (
        ctx.animated(node, name) or ctx.v(node, name) != 1.0
    ):
        knobs['mix'] = ctx.scalar(node, name)


class GroupBody:
    """The body of a reference Group, built node by node.

    It is rendered under the Group's name.

    Inputs are the labels 'in0', 'in1'... of the group inputs, or the labels of
    the nodes added before; the last node added is the output. Node names are
    '<group>_<label>'.
    """

    def __init__(self, n_inputs):
        self.n_inputs = n_inputs
        self.nodes = []

    def add(self, label, cls, knobs, inputs):
        self.nodes.append((label, cls, knobs, inputs))
        return label

    def text(self, name):
        txt = 'Group {\n inputs %d\n name %s\n}\n' % (self.n_inputs, name)
        for i in range(self.n_inputs):
            txt += (
                'Input {\n inputs 0\n%s name %s_in%d\n}\nset N%s_in%d [stack'
                ' 0]\n' % (' number %d\n' % i if i else '', name, i, name, i)
            )
        for label, cls, knobs, inputs in self.nodes:
            full = '%s_%s' % (name, label)
            for src in reversed(inputs):
                txt += 'push %s\n' % ('$N%s_%s' % (name, src) if src else '0')
            txt += node_text(full, cls, dict(knobs), len(inputs))
            txt += 'set N%s [stack 0]\n' % full
        return txt + 'push $N%s_%s\nOutput {\n name Output1\n}\nend_group\n' % (
            name,
            self.nodes[-1][0],
        )


NK_CHANNEL = {'R': 'red', 'G': 'green', 'B': 'blue', 'A': 'alpha'}


def is_colour(ctx, plane):
    """True if the plane is the colour plane (its reference layer is rgba)."""
    return ctx.layer(plane) == 'rgba'


def plane_exprs(ctx, plane, use=(True, True, True, True)):
    """Expressions giving RGBA from a plane, as the host under test reads it.

    None for the colour plane.

    use: Merge's A/B channel checkboxes (an unchecked channel is 0).
    """
    if is_colour(ctx, plane) and all(use):
        return None, None
    if is_colour(ctx, plane):
        src = ['r', 'g', 'b', 'a']
        note = None
    else:
        layer = ctx.layer(plane)
        chans = ctx.layers[layer]
        full = ['%s.%s' % (layer, c) for c in chans]
        note = None
        if len(chans) == 1:
            src = full * 4
            note = ctx.one_channel_note(plane)
        elif len(chans) == 2:
            src = full + ['0', '1']
        elif len(chans) == 3:
            src = full + ['1']  # an RGB plane is opaque
        else:
            src = full[:4]
    return [s if u else '0' for s, u in zip(src, use)], note


def expr_knobs(exprs):
    """The expr0..expr3 knobs of an Expression from four expressions."""
    return {'expr%d' % i: '"%s"' % e for i, e in enumerate(exprs)}


# Each converter returns (class, knobs, {reference_input_index: host_label},
# rows) where rows are (parameter mapping, exactness) notes for the mapping
# table.


SOFT_LIGHT = (
    '2*A{c}<=1 ? B{c}-(1-2*A{c})*B{c}*(1-B{c}) : 4*B{c}<=1 ? '
    'B{c}+(2*A{c}-1)*(((16*B{c}-12)*B{c}+4)*B{c}-B{c}) : '
    'B{c}+(2*A{c}-1)*(sqrt(B{c})-B{c})'
)


SCREEN = '(A{c}<=1 || B{c}<=1) ? A{c}+B{c}-A{c}*B{c} : max(A{c}, B{c})'


# The plug-in's formula of the merges whose reference counterpart differs, and
# why, in Merge 1 and 2. Merge 3's operators are the reference's (openfx-misc
# Merge.cpp, its 3.0 notes, and MergeV3.h, which matches the reference's
# renders of every operator that openfx-misc's reference cases cover,
# tests/nuke/cases/Merge.py): it has none.
MERGE_EXPRESSIONS = {
    'soft-light': (
        SOFT_LIGHT,
        (
            'Merge 1 and 2 use the SVG Compositing (2009/2015) formula; the'
            ' reference\'s soft-light uses the SVG 1.2 (2004) formula and gives'
            ' alpha a+b'
        ),
    ),
    'screen': (
        SCREEN,
        (
            'Merge 1 and 2 compute A+B-AB when A or B is at most 1 and'
            ' max(A, B) otherwise; the reference takes max(A, B) as soon as A'
            ' or B is outside [0, 1]'
        ),
    ),
}


def merge_expression(ctx, node, op):
    """A Merge as a MergeExpression of the plug-in's formula.

    The formula covers the alpha too, alpha masking included.
    """
    formula, why = MERGE_EXPRESSIONS[op]
    knobs = {
        'expr%d' % i: '"%s"' % formula.format(c=c) for i, c in enumerate('rgba')
    }
    # alpha masking (SupportExt mergePixel): alpha is a+b-ab for the maskable
    # operations
    masking = bool(ctx.v(node, 'screenAlpha')) and op != 'screen'
    if masking:
        knobs['expr3'] = '"Aa+Ba-Aa*Ba"'
    mix_knob(ctx, node, knobs)
    mask_knobs(ctx, node, knobs)
    rows = [
        '%s: %s; so the node is a MergeExpression with the plug-in\'s formula'
        ' on %s; mix %s (blends with B, as the plug-in)'
        % (
            op,
            why,
            (
                'R, G and B, and alpha a+b-ab (alpha masking)'
                if masking
                else 'every channel, alpha included'
            ),
            knobs.get('mix', 1),
        ),
        'exact',
    ]
    return conv_merge_planes(
        ctx,
        node,
        ('MergeExpression', knobs, {0: 'B', 1: 'A', 'mask': 'Mask'}, rows),
    )


# The reference's Merge2 operations, as openfx-misc's reference cases list them
# (tests/nuke/cases/Merge.py, MERGE_OPERATORS); the plug-in's other operators
# (freeze, grain-extract, grain-merge, pinlight, reflect, and the HSL modes hue,
# saturation, color and luminosity) have no counterpart
MERGE_REFERENCE_OPERATORS = (
    'atop',
    'average',
    'color-burn',
    'color-dodge',
    'conjoint-over',
    'copy',
    'difference',
    'disjoint-over',
    'divide',
    'exclusion',
    'from',
    'geometric',
    'hard-light',
    'hypot',
    'in',
    'mask',
    'matte',
    'max',
    'min',
    'minus',
    'multiply',
    'out',
    'over',
    'overlay',
    'plus',
    'screen',
    'soft-light',
    'stencil',
    'under',
    'xor',
)


# Merge 1 and 2's operators whose formula differs from the reference's (and
# Merge 3's) outside [0, 1], and those whose alpha weighs the inputs, which
# Merge 3 and the reference clamp to [0, 1] there (openfx-misc Merge.cpp, its
# 3.0 notes; MergeV3.h)
MERGE_V12_OUTSIDE_UNIT = (
    'color-burn',
    'color-dodge',
    'exclusion',
    'geometric',
    'hard-light',
    'overlay',
)
MERGE_ALPHA_WEIGHTED = (
    'atop',
    'conjoint-over',
    'disjoint-over',
    'in',
    'mask',
    'matte',
    'out',
    'over',
    'stencil',
    'under',
    'xor',
)


def merge_v12_differences(op, masking):
    """Where Merge 1 and 2's op differs from the reference's, and exactness.

    Returns:
        (the differences, the exactness), or ([], 'exact').
    """
    diffs = []
    if op == 'divide':
        diffs.append('divide gives 0 where B <= 0, the reference A')
    if op in MERGE_V12_OUTSIDE_UNIT:
        diffs.append('the %s formula differs outside [0, 1]' % op)
    if op in MERGE_ALPHA_WEIGHTED:
        diffs.append(
            'an alpha outside [0, 1] is not clamped where it weighs the inputs'
        )
    if masking:
        diffs.append(
            'alpha masking only sets the output alpha, where the reference\'s'
            ' also leaves each input unchanged where the other one has zero'
            ' alpha'
        )
    if not diffs:
        return [], 'exact'
    if masking or op == 'divide':
        return diffs, 'approximate'
    return diffs, 'approximate (exact with colours and alphas in [0, 1])'


def conv_merge(ctx, node):
    """Converts a net.sf.openfx.MergePlugin node (see the module docstring)."""
    op = ctx.opt(node, 'operation')
    if op not in MERGE_REFERENCE_OPERATORS:
        raise Refused(
            'Merge operation %s not converted (no reference operator): %s'
            % (op, node)
        )
    version = ctx.version(node)
    if op in MERGE_EXPRESSIONS and version < 3:
        return merge_expression(ctx, node, op)
    knobs = {'operation': op}
    if ctx.v(node, 'screenAlpha'):
        knobs['screen_alpha'] = 'true'
    bbox = ctx.opt(node, 'bbox')
    if bbox and bbox != 'union':
        knobs['bbox'] = bbox
    mix_knob(ctx, node, knobs)
    mask_knobs(ctx, node, knobs)
    rows = [
        'operation %s, alpha masking %s, bbox %s, mix %s'
        % (op, bool(ctx.v(node, 'screenAlpha')), bbox, knobs.get('mix', 1))
    ]
    if op in MERGE_EXPRESSIONS:
        rows.append(
            'version %d: Merge 3\'s %s is the reference\'s (%s)'
            % (version, op, MERGE_EXPRESSIONS[op][1])
        )
    exact = 'exact'
    if version < 3:
        diffs, exact = merge_v12_differences(
            op, bool(ctx.v(node, 'screenAlpha'))
        )
        if diffs:
            rows.append(
                'version %d: Merge 1 and 2 differ from the reference (Merge 3'
                ' follows it): %s' % (version, '; '.join(diffs))
            )
    note = ctx.note(node)
    if note:
        rows.append(note)
    return conv_merge_planes(
        ctx,
        node,
        ('Merge2', knobs, {0: 'B', 1: 'A', 'mask': 'Mask'}, rows + [exact]),
    )


def rgba4(ctx, node, name, default):
    """An RGBA parameter as a .nk value, or None at the default value."""
    vals = [ctx.v(node, name, d) for d in range(4)]
    if ctx.animated(node, name) or any(
        ctx.animated(node, name, d) for d in range(4)
    ):
        return '{%s}' % ' '.join(
            ctx.value_script(node, name, d) for d in range(4)
        )
    if all(abs(v - default) < 1e-12 for v in vals):
        return None
    if len(set(vals)) == 1:
        return fmt(vals[0])
    return '{%s}' % ' '.join(fmt(v) for v in vals)


# The plug-ins' (un)premult (SupportExt's ofxsUnPremult and ofxsPremult): the
# colour is divided by the alpha where it is above FLT_EPSILON, and multiplied
# by the alpha of the result, 0 where it is negative. The reference's own
# (un)premult leaves the pixels whose alpha is above 1 unchanged (an Unpremult
# of alpha 4.6, a Premult of alpha 1.04: measured), and its colour nodes never
# process the channel they (un)premultiply by. So both are Expressions.
UNPREMULT = 'a > 1.1920929e-07 ? {c}/a : {c}'


PREMULT = '{c}*max(a, 0)'


ALPHA_CLAMP = 'max(a, 0)'


def premult_group(ctx, node, res, clamp_black=False, premult_colour=True):
    """Rebuilds a colour node with the plug-in's (un)premult on as a group.

    The group has an Expression dividing the colour by the alpha, the node on
    its channels without unpremult (the alpha included when the plug-in
    processes it), an Expression multiplying the colour by the new alpha, and
    the mix with the source (Merge copy).

    Args:
        ctx: the conversion context.
        node: the node name.
        res: the converter's (class, knobs, inputs, rows) for the node.
        clamp_black: clamp the colour at 0 before the premult, as the plug-in's
            clamp black does (for the nodes whose reference counterpart has no
            such clamp).
        premult_colour: multiply the colour by the new alpha; False for a
            node whose new alpha is a matte, which the plug-in writes over an
            unpremultiplied colour (HSVTool's Output Alpha).

    Returns:
        res unchanged when the node does not unpremultiply, else the group's
            conversion.
    """
    cls, knobs, inmap, rows = res
    if knobs.get('unpremult') != 'rgba.alpha':
        return res
    inner = {
        k: v
        for k, v in knobs.items()
        if k not in ('unpremult', 'maskChannelInput', 'invert_mask', 'mix')
    }
    g = GroupBody(1)
    g.add(
        'unpremult',
        'Expression',
        {
            'expr%d' % i: '"%s"' % UNPREMULT.format(c=c)
            for i, c in enumerate('rgb')
        },
        ['in0'],
    )
    g.add('op', cls, inner, ['unpremult'])
    premult = {
        'expr%d' % i: (
            '"%s"' % (PREMULT if premult_colour else '{c}').format(
                c='max(%s, 0)' % c if clamp_black else c
            )
        )
        for i, c in enumerate('rgb')
    }
    premult['expr3'] = (
        '"%s"' % ALPHA_CLAMP
    )  # the plug-in's premult writes max(alpha, 0)
    g.add('premult', 'Expression', premult, ['op'])
    if 'mix' in knobs:
        g.add(
            'mix',
            'Merge2',
            {'operation': 'copy', 'mix': knobs['mix']},
            ['in0', 'premult'],
        )
    mask = {
        k: v
        for k, v in knobs.items()
        if k in ('maskChannelInput', 'invert_mask')
    }
    last = rows[-1:]
    rows = rows[:-1] + [
        '(un)premult as the plug-in: an Expression dividing the colour by the'
        ' alpha (above FLT_EPSILON), the node on %s without unpremult, an'
        ' Expression %s and clamping the'
        ' alpha at 0, as the plug-in\'s premult does (the reference\'s own'
        ' unpremult skips alphas above 1 and never processes the alpha)'
        % (
            knobs.get('channels', 'rgb'),
            'multiplying the colour by the new alpha'
            if premult_colour
            else 'leaving the colour unpremultiplied under the new alpha',
        )
    ]
    rows += last
    return ('GroupBody', dict({'_g': g}, **mask), inmap, rows)


def conv_grade(ctx, node):
    """Converts a net.sf.openfx.GradePlugin node (see the module docstring)."""
    knobs = {'channels': ctx.process_channels(node, 'rgb')}
    for nat, nk, dflt in (
        ('blackPoint', 'blackpoint', 0.0),
        ('whitePoint', 'whitepoint', 1.0),
        ('black', 'black', 0.0),
        ('white', 'white', 1.0),
        ('multiply', 'multiply', 1.0),
        ('offset', 'add', 0.0),
        ('gamma', 'gamma', 1.0),
    ):
        s = rgba4(ctx, node, nat, dflt)
        if s is not None:
            knobs[nk] = s
    if ctx.v(node, 'reverse'):
        knobs['reverse'] = 'true'
    knobs['black_clamp'] = fmt(bool(ctx.v(node, 'clampBlack')))
    knobs['white_clamp'] = fmt(bool(ctx.v(node, 'clampWhite')))
    if ctx.v(node, 'premult'):
        knobs['unpremult'] = 'rgba.alpha'
    mix_knob(ctx, node, knobs)
    mask_knobs(ctx, node, knobs)
    rows = [
        'same parameters (offset = add); clamp black %s; unpremult %s;'
        ' channels %s'
        % (
            knobs['black_clamp'],
            bool(ctx.v(node, 'premult')),
            knobs['channels'],
        )
    ]
    return premult_group(
        ctx,
        node,
        ('Grade', knobs, {0: 'Source', 'mask': 'Mask'}, rows + ['exact']),
    )


def conv_colorcorrect(ctx, node):
    """Converts a net.sf.openfx.ColorCorrectPlugin node.

    See the module docstring.
    """
    knobs = {'channels': ctx.process_channels(node, 'rgb')}
    for rng, prefix in (
        ('Master', ''),
        ('Shadows', 'shadows.'),
        ('Midtones', 'midtones.'),
        ('Highlights', 'highlights.'),
    ):
        for nat, nk, dflt in (
            ('Saturation', 'saturation', 1.0),
            ('Contrast', 'contrast', 1.0),
            ('Gamma', 'gamma', 1.0),
            ('Gain', 'gain', 1.0),
            ('Offset', 'offset', 0.0),
        ):
            s = rgba4(ctx, node, rng + nat, dflt)
            if s is not None:
                knobs[prefix + nk] = s
    if ctx.v(node, 'premult'):
        knobs['unpremult'] = 'rgba.alpha'
    mix_knob(ctx, node, knobs)
    mask_knobs(ctx, node, knobs)
    if ctx.v(node, 'clampWhite'):
        raise Refused('ColorCorrect clamp white: %s' % node)
    clamp = bool(ctx.v(node, 'clampBlack'))
    if [ctx.v(node, 'range', d) for d in range(2)] not in (
        [0, 1],
        [None, None],
    ):
        raise Refused(
            'ColorCorrect tone range %s: %s'
            % ([ctx.v(node, 'range', d) for d in range(2)], node)
        )
    lookup = tone_lookup(ctx, node, clamp)
    if lookup:
        knobs['lookup'] = lookup
        tones = (
            'the tone ranges saved as cubic keys with the chord slopes, which'
            ' the host under test evaluates as straight lines, extrapolated'
            ' linearly: the same keys in the reference\'s lookup%s'
            % (
                '; with clamp black, flat past an end where the plug-in clamps'
                ' the weight at 0'
                if clamp
                else ''
            )
        )
    else:
        tones = (
            'the default tone ranges (horizontal keys): a smoothstep, flat past'
            ' the end keys, in both hosts (measured: a synthetic render)'
        )
    rows = [
        'same parameters (%s); %s'
        % (
            ', '.join(
                '%s %s' % kv
                for kv in knobs.items()
                if kv[0] not in ('channels', 'lookup')
            ),
            tones,
        )
    ]
    if clamp and 'unpremult' in knobs:
        rows.append(
            'clamp black: the reference\'s ColorCorrect has none, the premult'
            ' Expression clamps the colour at 0'
        )
        exact = 'exact'
    elif clamp:
        rows.append('clamp black on in the plug-in, none in the reference')
        exact = 'approximate (no black clamp)'
    else:
        exact = 'exact'
    return premult_group(
        ctx,
        node,
        ('ColorCorrect', knobs, {0: 'Source', 'mask': 'Mask'}, rows + [exact]),
        clamp_black=clamp,
    )


# The plug-in's default tone ranges (shadow, highlight): (position, value) of
# the keys
TONE_RANGES = [[(0.0, 1.0), (0.09, 0.0)], [(0.5, 0.0), (1.0, 1.0)]]


def tone_lookup(ctx, node, clamp_black):
    """The reference ColorCorrect lookup of the plug-in's tone ranges.

    None for the default lookup.

    The plug-in's default keys (also a fresh node's) are horizontal: a
    smoothstep between the keys, flat past them, as the reference's default
    lookup. Older projects save cubic keys with the chord slopes, which the host
    under test evaluates as straight lines, extrapolated linearly (a cubic key
    with one neighbour is linear): the same keys in the lookup, which
    extrapolates its end slopes. Linear keys are refused: the host under test
    extrapolates them flat. The plug-in's clamp black also clamps the curves at
    0, and a flat key just past an end where a curve goes below 0 stops it
    there. Other curves are refused.
    """
    ctx.used.setdefault(node, set()).add('toneRanges')
    curves = ctx.curves(node, 'toneRanges')
    if not curves:
        return None
    if (
        all(
            k[2] == 'horizontal' and k[3] == 0 and k[4] == 0
            for keys in curves
            for k in keys
        )
        and [[tuple(k[:2]) for k in keys] for keys in curves] == TONE_RANGES
    ):
        return None
    out = []
    for name, keys in zip(('shadow', 'highlight'), curves):
        chords = [(b[1] - a[1]) / (b[0] - a[0]) for a, b in zip(keys, keys[1:])]
        if (
            len(keys) < 2
            or any(k[2] != 'cubic' for k in keys)
            or any(abs(c - chords[0]) > 1e-6 for c in chords)
            or any(
                abs(k[3] - chords[0]) > 1e-6 or abs(k[4] - chords[0]) > 1e-6
                for k in keys
            )
        ):
            raise Refused(
                'ColorCorrect tone range not a default or a straight line: %s'
                % node
            )
        keys = [(k[0], k[1], chords[0]) for k in keys]
        if clamp_black:
            if any(k[1] < 0 for k in keys):
                raise Refused(
                    'ColorCorrect clamp black with a negative tone range: %s'
                    % node
                )
            # an end that goes below 0 outwards must be at 0 (else it crosses 0
            # further out)
            if (keys[0][2] > 0 and keys[0][1] != 0) or (
                keys[-1][2] < 0 and keys[-1][1] != 0
            ):
                raise Refused(
                    'ColorCorrect clamp black with a tone range crossing 0: %s'
                    % node
                )
            if keys[0][2] > 0:
                keys = [(keys[0][0] - 1e-6, 0.0, 0.0)] + keys
            if keys[-1][2] < 0:
                keys = keys + [(keys[-1][0] + 1e-6, 0.0, 0.0)]
        out.append(
            '%s {curve %s}'
            % (
                name,
                ' '.join(
                    'x%s %s s%s' % (fmt(x), fmt(y), fmt(sl))
                    for x, y, sl in keys
                ),
            )
        )
    return '{%s}' % ' '.join(out)


REF_SIZE_PER_PLUGIN = (
    2.0 * math.sqrt(2.0 * math.log(2.0)) / 2.4
)  # FWHM / the plug-in's size


def conv_blur(ctx, node):
    """Converts a net.sf.cimg.CImgBlur node (see the module docstring)."""
    sx, sy = ctx.v(node, 'size', 0), ctx.v(node, 'size', 1)
    if ctx.v(node, 'uniform'):
        # the canonical x size for both: only x is in pixels in sx
        sy = sx * ctx.par
    nx, ny = sx * REF_SIZE_PER_PLUGIN, sy * REF_SIZE_PER_PLUGIN
    knobs = {
        'channels': ctx.process_channels(node, 'rgba'),
        'size': fmt(nx) if nx == ny else '{%s %s}' % (fmt(nx), fmt(ny)),
        'filter': 'gaussian',
        'quality': '1000',
    }
    # The reference's "crop" clips the input to the format before blurring (the
    # edge pixels are then repeated); the plug-in's "crop to format" only clips
    # the output, and blurs the pixels of its input outside the format (often
    # black): no crop gives the plug-in's pixels.
    knobs['crop'] = 'false'
    mix_knob(ctx, node, knobs)
    mask_knobs(ctx, node, knobs)
    boundary = ctx.opt(node, 'boundary')
    rows = [
        'size %s %s (sigma = size/2.4) -> Gaussian size (FWHM) %.4g %.4g,'
        ' quality 1000 (no downscaling); plug-in filter %s (IIR), reference'
        ' Gaussian (FIR); boundary %s%s'
        % (
            fmt(sx),
            fmt(sy),
            nx,
            ny,
            ctx.opt(node, 'filter'),
            boundary,
            (
                ' (the reference repeats the edge pixels: same)'
                if boundary == 'nearest'
                else ' (black outside; the reference repeats the edge pixels)'
            ),
        ),
        (
            'crop off: the reference crop clips the input, the plug-in\'s crop'
            ' to format only the output'
        ),
    ]
    if ctx.opt(node, 'filter') == 'box':
        knobs['size'] = fmt(sx) if sx == sy else '{%s %s}' % (fmt(sx), fmt(sy))
        knobs['filter'] = 'box'
        rows[0] = 'size %s %s, filter box (the same size); boundary %s' % (
            fmt(sx),
            fmt(sy),
            boundary,
        )
    rows = ['; '.join(rows), 'approximate']
    crop = bool(ctx.v(node, 'cropToFormat'))
    # CImg's premult: the colour divided by the alpha before the blur,
    # multiplied by the (new) alpha after it, as the colour nodes do
    premult = bool(ctx.v(node, 'premult')) and knobs['channels'] != 'alpha'
    if premult and (
        ctx.opt(node, 'premultChannel') not in (None, 'a', 'A')
        or ctx.v(node, 'mix') not in (None, 1)
    ):
        raise Refused(
            'CImg Blur premult on %s, mix %s: %s'
            % (ctx.opt(node, 'premultChannel'), ctx.v(node, 'mix'), node)
        )
    if boundary != 'black' and not crop and not premult:
        return ('Blur', knobs, {0: 'Source', 'mask': 'Mask'}, rows)
    # the reference repeats the edge pixels of the input's bounding box: a
    # BlackOutside first; the plug-in's crop to format clips the output to the
    # format
    # (black outside): a Crop after
    g = GroupBody(1)
    last = 'in0'
    if premult:
        g.add(
            'unpremult',
            'Expression',
            {
                'expr%d' % i: '"%s"' % UNPREMULT.format(c=c)
                for i, c in enumerate('rgb')
            },
            [last],
        )
        last = 'unpremult'
    if boundary == 'black':
        g.add('black', 'BlackOutside', {}, [last])
        last = 'black'
        rows.insert(
            -1,
            'boundary black: a BlackOutside before the Blur (the reference'
            ' repeats the edge pixels outside the bounding box)',
        )
    g.add(
        'blur',
        'Blur',
        {
            k: v
            for k, v in knobs.items()
            if k not in ('maskChannelInput', 'invert_mask')
        },
        [last],
    )
    last = 'blur'
    if premult:
        premult_knobs = {
            'expr%d' % i: '"%s"' % PREMULT.format(c=c)
            for i, c in enumerate('rgb')
        }
        ch = knobs['channels']
        if ch == 'rgba' or ('rgba.alpha' in ch and '-rgba.alpha' not in ch):
            premult_knobs['expr3'] = (
                '"%s"' % ALPHA_CLAMP
            )  # the alpha it blurs, clamped at 0
        g.add('premult', 'Expression', premult_knobs, [last])
        last = 'premult'
        rows.insert(
            -1,
            'premult: an Expression dividing the colour by the alpha (above'
            ' FLT_EPSILON) before the Blur, and one multiplying it by the alpha'
            ' after it; past the frame, where the alpha of the input\'s'
            ' bounding box may be below 1, the unpremultiplied border is spread'
            ' into the frame by the Blur, and the two hosts\' bounding boxes'
            ' differ there',
        )
    if crop:
        g.add(
            'crop',
            'Crop',
            {'box': '{0 0 {width} {height}}', 'crop': 'true'},
            [last],
        )
        rows.insert(
            -1,
            'crop to format: a Crop to the format, black outside, after the'
            ' Blur',
        )
    mask = {
        k: v
        for k, v in knobs.items()
        if k in ('maskChannelInput', 'invert_mask')
    }
    inmap = {0: 'Source', 'mask': 'Mask'}
    return ('GroupBody', dict({'_g': g}, **mask), inmap, rows)


def conv_dilate(ctx, node):
    """Converts a net.sf.cimg.CImgDilate node (see the module docstring)."""
    sx, sy = ctx.v(node, 'size', 0), ctx.v(node, 'size', 1)
    knobs = {
        'channels': ctx.process_channels(node, 'rgba'),
        'size': fmt(sx) if sx == sy else '{%s %s}' % (fmt(sx), fmt(sy)),
    }
    mix_knob(ctx, node, knobs)
    mask_knobs(ctx, node, knobs)
    rows = [
        'size %s %s is a half-size: (2 size + 1)-pixel square structuring'
        ' element, as the reference Dilate size %s; channels %s'
        % (sx, sy, knobs['size'], knobs['channels']),
        'exact',
    ]
    return ('Dilate', knobs, {0: 'Source', 'mask': 'Mask'}, rows)


def conv_noise(ctx, node):
    """Converts a net.sf.cimg.CImgNoise node (see the module docstring)."""
    sigma = ctx.v(node, 'sigma')
    ch = ctx.process_channels(node, 'rgba')
    if ctx.opt(node, 'type') not in (None, 'gaussian', 'Gaussian'):
        raise Refused(
            'CImgNoise type %s: %s' % (ctx.opt(node, 'type'), node)
        )
    # CImg's premult (ofxsPremult): the noise is added to the colour divided
    # by the alpha, and multiplied by the (new) alpha after it, as the colour
    # nodes do (premult_group); nothing to do on the alpha alone, as in Blur
    premult = bool(ctx.v(node, 'premult')) and ch != 'alpha'
    if premult and (
        ctx.opt(node, 'premultChannel') not in (None, 'a', 'A')
        or ctx.v(node, 'premultInvert')
    ):
        raise Refused(
            'CImgNoise premult on %s%s: %s'
            % (
                ctx.opt(node, 'premultChannel'),
                ' inverted' if ctx.v(node, 'premultInvert') else '',
                node,
            )
        )
    # one pair of random seeds per channel: CImg draws each channel
    # independently
    expr = (
        '{c} + {s} * sqrt(-2 * log(max(1e-12, random(x, y, frame * 8 + {a}))))'
        ' * cos(2 * pi * random(x, y, frame * 8 + {b}))'
    )
    chans = 'rgba' if 'alpha' in ch or ch == 'rgba' else 'rgb'
    knobs = {
        'expr%d' % i: (
            '"%s"' % expr.format(c=c, s=fmt(sigma), a=2 * i + 1, b=2 * i + 2)
        )
        for i, c in enumerate(chans)
    }
    if premult:
        knobs['unpremult'] = 'rgba.alpha'
    mix_knob(ctx, node, knobs)
    mask_knobs(ctx, node, knobs)
    rows = [
        '%s noise, sigma %s, on %s -> Expression with Gaussian noise of the'
        ' same sigma (Box-Muller on random(), independent in each channel); the'
        ' random values differ%s'
        % (
            ctx.opt(node, 'type'),
            sigma,
            ch,
            '; mix %s' % knobs['mix'] if 'mix' in knobs else '',
        ),
        'approximate (random)',
    ]
    return premult_group(
        ctx, node, ('Expression', knobs, {0: 'Source', 'mask': 'Mask'}, rows)
    )


def conv_transform(ctx, node):
    """Converts a net.sf.openfx.TransformPlugin node.

    See the module docstring.
    """
    knobs = {
        'translate': ctx.vec(node, 'translate', 2),
        'rotate': ctx.scalar(node, 'rotate'),
        'scale': scale_knob(ctx, node),
        'skewX': ctx.scalar(node, 'skewX'),
        'skewY': ctx.scalar(node, 'skewY'),
        'skew_order': ctx.opt(node, 'skewOrder'),
        'center': ctx.vec(node, 'center', 2),
        'filter': ref_filter(ctx, node),
        'clamp': fmt(bool(ctx.v(node, 'clamp'))),
        'black_outside': fmt(bool(ctx.v(node, 'black_outside'))),
    }
    if ctx.v(node, 'invert'):
        knobs['invert_matrix'] = 'true'
    rows = [
        'same parameters (translate, rotate, scale, skew, center, filter %s,'
        ' black outside)'
        % knobs['filter']
    ]
    exact = 'exact'
    pure_translation = (
        not ctx.animated(node, 'rotate')
        and not ctx.v(node, 'rotate')
        and all(
            not ctx.animated(node, 'scale', d) and ctx.v(node, 'scale', d) == 1
            for d in scale_dims(ctx, node)
        )
        and all(
            not ctx.animated(node, s) and not ctx.v(node, s)
            for s in ('skewX', 'skewY')
        )
    )
    sub_pixel = any(
        ctx.animated(node, 'translate', d) or ctx.v(node, 'translate', d) % 1
        for d in range(2)
    )
    # Downscale Filtering; a plug-in older than the parameter supersamples
    downscale = ctx.opt(node, 'downscaleFiltering') or 'supersampling'
    if (
        knobs['filter'] != 'impulse'
        and downscale not in ('rows', 'rowsCompat')
        and not (
            table_exact(ctx, node)
            and (downscale == 'exact' or not transform_scales_down(ctx, node))
        )
    ):
        # the same kernel in both hosts (cubic: B = 0, C = 0, bit-identical
        # weights), read from the reference's table
        rows.append(
            'the reference reads the kernel from a table of 64 entries per'
            ' pixel, along the output rows, every round(64 x scale) entries'
            ' when scaling down, as the plug-in\'s downscale filtering "rows"'
            ' does (which matches it to about 1e-08), and "rowsCompat" with its'
            ' defects; the plug-in\'s downscale filtering %s evaluates the'
            ' filter at the exact positions, %s'
            % (downscale, DOWNSCALE_WHEN_SCALED_DOWN[downscale])
        )
        exact = (
            'approximate (filter sampled exactly, the reference through a'
            ' 1/64-pixel table)'
        )
        if downscale != 'exact' and transform_scales_down(ctx, node):
            exact = (
                'approximate (downscale filtering %s, which the reference'
                ' doesn\'t have, scales down)' % downscale
            )
    # (Rows (compat) repeats the edge on these as the reference does)
    if (
        pure_translation
        and sub_pixel
        and ctx.v(node, 'black_outside')
        and downscale != 'rowsCompat'
    ):
        rows.append(
            'a sub-pixel translation with black outside: the reference fills'
            ' the 1 or 2 border pixels from the repeated edge (only the'
            ' outermost is black), the plug-in filters the edge with black'
        )
        exact = 'approximate (border pixels)'
    mb = ctx.v(node, 'motionBlur')
    if mb:
        knobs['motionblur'] = fmt(mb)
        knobs['shutter'] = fmt(ctx.v(node, 'shutter'))
        knobs['shutteroffset'] = ctx.opt(node, 'shutterOffset')
        rows.append(
            'motion blur %s, shutter %s, offset %s: the sampling differs'
            % (mb, knobs['shutter'], knobs['shutteroffset'])
        )
        exact = 'approximate (motion blur samples)'
    if ctx.v(node, 'transformAmount') != 1.0:
        raise Refused('transformAmount')
    return ('Transform', knobs, {0: 'Source'}, rows + [exact])


# What the plug-in's Downscale Filtering options do where the transform scales
# down (SupportExt doc/filtering.md), besides Rows and Rows (compat)
DOWNSCALE_WHEN_SCALED_DOWN = {
    'exact': 'and widens it by exactly 1 / scale when scaling down',
    'supersampling': (
        'and when scaling down averages a grid of 1 to 81 samples per axis'
        ' over each pixel\'s footprint (one unwidened sample down to a scale'
        ' of 0.577), which the reference doesn\'t do'
    ),
    'feline': (
        'and when scaling down filters each pixel\'s footprint with an'
        ' elliptical Gaussian (Feline), which the reference doesn\'t do'
    ),
    'none': (
        'and when scaling down takes one unwidened sample per pixel, which the'
        ' reference doesn\'t do'
    ),
}


def transform_scales_down(ctx, node):
    """True unless the Transform is known not to scale anything down.

    A still transform without skew whose scales are all at least 1 (at most 1
    with Invert) scales nothing down: its rotation keeps the distances.
    """
    dims = scale_dims(ctx, node)
    if any(ctx.animated(node, 'scale', d) for d in dims) or any(
        ctx.animated(node, n) for n in ('rotate', 'skewX', 'skewY')
    ):
        return True
    if ctx.v(node, 'skewX') or ctx.v(node, 'skewY'):
        return True
    scales = [abs(ctx.v(node, 'scale', d)) for d in dims]
    if ctx.v(node, 'invert'):
        return any(s > 1 for s in scales)
    return any(s < 1 for s in scales)


def table_exact(ctx, node):
    """True if every Transform sample is on an entry of the reference's table.

    The reference reads its filter from a table of 64 entries per pixel.

    That is a still scale and translation (no rotation or skew) whose source
    positions of the pixel centres, (x + 0.5 - center - translate) / scale +
    center, are whole table entries from the pixel centres (1/64 pixel, 1 / (64
    x scale) when scaling down, with an integer table step 64 x scale): the
    table then gives the exact kernel values (an integer translation, a scale of
    0.5).
    """

    dims = scale_dims(ctx, node)
    if any(
        ctx.animated(node, n, d)
        for n, k in (
            ('rotate', (0,)),
            ('skewX', (0,)),
            ('skewY', (0,)),
            ('scale', dims),
            ('translate', (0, 1)),
            ('center', (0, 1)),
        )
        for d in k
    ):
        return False
    if ctx.v(node, 'rotate') or ctx.v(node, 'skewX') or ctx.v(node, 'skewY'):
        return False

    def whole(v):
        return abs(v - round(v)) < 1e-9

    for d in range(2):
        s = ctx.v(node, 'scale', dims[d])
        tr, c = (ctx.v(node, n, d) for n in ('translate', 'center'))
        if not s or not whole(64 / s) or (s < 1 and not whole(64 * s)):
            return False
        # the offset of the samples from the pixel centres, in table entries:
        # scaled by the table step 64 x scale when scaling down
        if not whole(64 * min(s, 1) * ((0.5 - c - tr) / s + c - 0.5)):
            return False
    return True


def conv_cornerpin(ctx, node):
    """Converts a net.sf.openfx.CornerPinPlugin node.

    See the module docstring.
    """
    knobs = {}
    for i in range(1, 5):
        knobs['to%d' % i] = ctx.vec(node, 'to%d' % i, 2)
        knobs['enable%d' % i] = fmt(bool(ctx.v(node, 'enable%d' % i)))
        knobs['from%d' % i] = ctx.vec(node, 'from%d' % i, 2)
    knobs['filter'] = ref_filter(ctx, node)
    knobs['black_outside'] = fmt(bool(ctx.v(node, 'black_outside')))
    rows = [
        'to/from/enable 1-4 (only point 1 enabled: a translation), filter %s'
        % knobs['filter'],
        'exact',
    ]
    return ('CornerPin2D', knobs, {0: 'Source'}, rows)


def conv_crop(ctx, node):
    """Converts a net.sf.openfx.CropPlugin node (see the module docstring)."""
    x, y = ctx.v(node, 'bottomLeft', 0), ctx.v(node, 'bottomLeft', 1)
    w, h = ctx.v(node, 'size', 0), ctx.v(node, 'size', 1)
    knobs = {
        'box': '{%s %s %s %s}' % (fmt(x), fmt(y), fmt(x + w), fmt(y + h)),
        'softness': fmt(ctx.v(node, 'softness')),
        'reformat': fmt(bool(ctx.v(node, 'reformat'))),
        'intersect': fmt(bool(ctx.v(node, 'intersect'))),
        'crop': fmt(bool(ctx.v(node, 'blackOutside'))),
    }
    rows = [
        'box %s, softness %s, reformat %s, intersect %s, black outside %s'
        % (
            knobs['box'],
            knobs['softness'],
            knobs['reformat'],
            knobs['intersect'],
            knobs['crop'],
        ),
        'exact',
    ]
    return ('Crop', knobs, {0: 'Source'}, rows)


def color4(ctx, node, name):
    """The four values of an RGBA parameter."""
    return [ctx.v(node, name, d) for d in range(4)]


def conv_ramp(ctx, node):
    """Converts a net.sf.openfx.Ramp node (see the module docstring)."""
    p0 = [ctx.v(node, 'point0', d) for d in range(2)]
    p1 = [ctx.v(node, 'point1', d) for d in range(2)]
    c0, c1 = color4(ctx, node, 'color0'), color4(ctx, node, 'color1')
    # the plug-in evaluates the ramp at the pixel centres (x + 0.5, y + 0.5),
    # the reference at the pixel coordinates (x, y): the reference points are
    # half a pixel lower and to the left
    knobs = {
        'p0': '{%s %s}' % tuple(fmt(v - 0.5) for v in p0),
        'p1': '{%s %s}' % tuple(fmt(v - 0.5) for v in p1),
        'type': ctx.opt(node, 'type'),
    }
    if all(c == 0 for c in c0):
        knobs['color'] = '{%s}' % ' '.join(map(fmt, c1))
        note = 'color0 0 -> no change; color1 -> color'
    elif all(c == 0 for c in c1):
        knobs['color'] = '{%s}' % ' '.join(map(fmt, c0))
        knobs['invert'] = 'true'
        note = (
            'color1 0, color0 %s -> color %s with invert (the ramp goes from p0'
            ' to p1)' % (c0, c0)
        )
    else:
        raise Refused(
            'Ramp with two non-zero colours, color0 %s and color1 %s: %s'
            % (c0, c1, node)
        )
    rows = [
        'p0 %s, p1 %s, type %s; %s; the points shifted by -0.5 pixel (the'
        ' plug-in samples the ramp at the pixel centres, the reference at the'
        ' pixel corners)' % (p0, p1, knobs['type'], note),
        'exact',
    ]
    colour = c1 if all(c == 0 for c in c0) else c0
    if 'Source' in ctx.inputs(node) and colour[3] != 1:
        # the plug-in puts the ramp over its source; the reference's Ramp mixes
        # the source and the colour by the ramp, which is the same only for an
        # opaque colour: a Ramp on black, then a Merge over
        g = GroupBody(1)
        g.add(
            'black',
            'Constant',
            {'channels': 'rgba', 'color': '0', 'format': '"%s"' % FORMAT_NAME},
            [],
        )
        g.add('ramp', 'Ramp', knobs, ['black'])
        merge = {'operation': 'over'}
        mix_knob(ctx, node, merge)
        g.add('over', 'Merge2', merge, ['in0', 'ramp'])
        rows[0] += (
            '; colour alpha %s: a Ramp on black, then a Merge over the source'
            ' (the plug-in puts the ramp over its source)'
            % fmt(colour[3])
        )
        return ('GroupBody', {'_g': g}, {0: 'Source'}, rows)
    mix_knob(ctx, node, knobs)
    return ('Ramp', knobs, {0: 'Source', 'mask': 'Mask'}, rows)


# The plug-in's Radial falloff curves of t in [0, 1] (SupportExt ofxsCurves.h),
# as Expressions of t
RADIAL_FALLOFFS = {
    'quadratic': '({t} < 0.5 ? 2 * pow({t}, 2) : 1 - 2 * pow(1 - {t}, 2))',
    'linear': '{t}',
    'smooth0': 'pow({t}, 2) * (2 - {t})',
    'smooth1': '{t} * (1 + {t} * (1 - {t}))',
    'smooth': 'pow({t}, 2) * (3 - 2 * {t})',
}


def conv_radial(ctx, node):
    """Radial: the reference's Radial, or an Expression of the plug-in's curve.

    The reference's Radial has one falloff: a smoothstep of the distance at the
    pixel centres (measured to 2e-07). The plug-in's version 3 draws its
    softness at the pixel centres too, and a softness narrower than a pixel as
    softness 0; before version 3, at the pixel corner closest to the centre,
    with the edge antialiased by the pixel corners. So the reference's Radial
    is used for version 3 with the smooth falloff and colour 0 black; otherwise
    an Expression computes the plug-in's falloff, whatever its choice, from
    openfx-misc's Radial.cpp. An Expression with an input, and a rotated
    ellipse, are refused. The Expression assumes a pixel aspect ratio of 1
    (Radial.cpp divides the x radius by it).
    """
    x, y = ctx.v(node, 'bottomLeft', 0), ctx.v(node, 'bottomLeft', 1)
    w, h = ctx.v(node, 'size', 0), ctx.v(node, 'size', 1)
    c0, c1 = color4(ctx, node, 'color0'), color4(ctx, node, 'color1')
    version = ctx.version(node)
    falloff = ctx.opt(node, 'falloff') or (
        'smooth' if version >= 3 else 'quadratic'
    )
    if falloff not in RADIAL_FALLOFFS:
        raise Refused('Radial falloff %s: %s' % (falloff, node))
    # the plug-in's Angle (version 2.2 and later) turns the ellipse; the
    # reference's Radial has no rotation, and neither has the Expression
    if ctx.animated(node, 'rectangleAngle') or ctx.v(node, 'rectangleAngle'):
        raise Refused('Radial rectangleAngle not converted: %s' % node)
    knobs = {
        'area': '{%s %s %s %s}' % (fmt(x), fmt(y), fmt(x + w), fmt(y + h)),
        'softness': fmt(ctx.v(node, 'softness')),
        'plinear': fmt(bool(ctx.v(node, 'plinear'))),
        'color': '{%s}' % ' '.join(map(fmt, c1)),
    }
    if version >= 3 and falloff == 'smooth' and not any(c0):
        return (
            'Radial',
            knobs,
            {0: 'Source', 'mask': 'Mask'},
            [
                'area = bottom-left + size %s, softness %s, falloff smooth (the'
                ' reference\'s, at the pixel centres as in version 3), plinear'
                ' %s, color1 -> color'
                % (knobs['area'], knobs['softness'], knobs['plinear']),
                (
                    'exact if the plug-in\'s version 3 is the same smoothstep'
                    ' (the reference\'s is, to 2e-07; not rendered here)'
                ),
            ],
        )
    if 'Source' in ctx.inputs(node):
        raise Refused(
            'Radial version %d with an input, falloff %s, color0 %s: %s'
            % (version, falloff, c0, node)
        )
    # the plug-in's own falloff, in an Expression (pixel indices x y; centre and
    # radius in pixels), where s is the falloff of t = (1 - d) / softness:
    # - version 3 with a softness of a pixel or more (Radial.cpp:
    #   pixelCenterSoftness()): d at the pixel centre, no other antialiasing;
    # - otherwise, d at the pixel corner closest to (dc) and farthest from (df)
    #   the centre, t of dc, antialiased by (1 - dc) / (df - dc) on the edge
    #   (version 3 draws a softness narrower than a pixel as softness 0)
    cx, cy, rx, ry = x + w / 2.0 - 0.5, y + h / 2.0 - 0.5, w / 2.0, h / 2.0
    soft = ctx.v(node, 'softness')
    centre = version >= 3 and soft * min(rx, ry) >= 1
    if version >= 3 and not centre:
        soft = 0

    def centre_dist():
        return 'sqrt(pow((x - %s) / %s, 2) + pow((y - %s) / %s, 2))' % (
            fmt(cx),
            fmt(rx),
            fmt(cy),
            fmt(ry),
        )

    def corner_dist(op):
        # Radial.cpp: a coordinate moves half a pixel towards (op '-') or away
        # from (op '+') the centre only when it is half a pixel from it or more
        def axis(v, c, r):
            u = 'abs(%s - %s)' % (v, fmt(c))
            return 'pow((%s >= 0.5 ? %s %s 0.5 : %s) / %s, 2)' % (
                u,
                u,
                op,
                u,
                fmt(r),
            )

        return 'sqrt(%s + %s)' % (axis('x', cx, rx), axis('y', cy, ry))

    lin = 'clamp((1 - dc) / %s)' % fmt(soft) if soft > 0 else '1'
    smooth = RADIAL_FALLOFFS[falloff].format(t=lin)
    if bool(ctx.v(node, 'plinear')):
        smooth = 'pow(%s, 3)' % smooth
    v = (
        's'
        if centre
        else '(dc >= 1 ? 0 : s * (df <= 1 ? 1 : (1 - dc) / (df - dc)))'
    )
    knobs_e = expr_knobs(
        ['%s + %s * %s' % (fmt(a), fmt(b - a), v) for a, b in zip(c0, c1)]
    )
    temps = [('dc', centre_dist() if centre else corner_dist('-'))]
    if not centre:
        temps.append(('df', corner_dist('+')))
    temps.append(('s', smooth))
    for i, (name, expr) in enumerate(temps):
        knobs_e['temp_name%d' % i] = name
        knobs_e['temp_expr%d' % i] = '"%s"' % expr
    g = GroupBody(0)
    g.add(
        'black',
        'Constant',
        {'channels': 'rgba', 'color': '0', 'format': '"%s"' % FORMAT_NAME},
        [],
    )
    g.add('color', 'Expression', knobs_e, ['black'])
    if centre:
        where = 'at the pixel centres'
    else:
        where = 'at the pixel corner closest to the centre, antialiased edge'
        if version >= 3:
            where += ', the softness narrower than a pixel drawn as 0'
    rows = [
        'area = bottom-left + size %s, softness %s, falloff %s, plinear %s;'
        ' color0 %s and color1 %s: an Expression computing the plug-in\'s'
        ' falloff (version %d: %s) on a Constant, since the reference\'s'
        ' Radial has a smoothstep falloff at the pixel centres from a black'
        ' colour 0'
        % (
            knobs['area'],
            knobs['softness'],
            falloff,
            knobs['plinear'],
            c0,
            c1,
            version,
            where,
        )
    ]
    return ('GroupBody', {'_g': g}, {}, rows + ['exact up to float rounding'])


def conv_constant(ctx, node):
    """Converts a net.sf.openfx.ConstantPlugin node.

    See the module docstring.
    """
    c = color4(ctx, node, 'color')
    knobs = {
        'channels': 'rgba',
        'color': '{%s}' % ' '.join(map(fmt, c)),
        'format': '"%s"' % FORMAT_NAME,
    }
    return (
        'Constant',
        knobs,
        {},
        [
            'color %s, size %sx%s (the project format)'
            % (c, ctx.v(node, 'size', 0), ctx.v(node, 'size', 1)),
            'exact',
        ],
    )


def conv_shuffle(ctx, node):
    """Shuffle: each output channel from a plane of A or B, or 0 or 1.

    Every output channel here comes from A or is a constant: an Expression on A.
    Otherwise, a Shuffle2 with both inputs.
    """
    srcs = []
    for name in ('outputR', 'outputG', 'outputB', 'outputA'):
        o = ctx.opt(node, name) or str(ctx.v(node, name))
        if o in ('0', '1'):
            srcs.append((None, o))
            continue
        inp, rest = o.split('.', 1)
        plane, ch = rest.rsplit('.', 1)
        srcs.append((inp, '%s.%s' % (ctx.layer(plane), NK_CHANNEL.get(ch, ch))))
    desc = ' '.join(c if i is None else '%s.%s' % (i, c) for i, c in srcs)
    if all(i in (None, 'A') for i, _ in srcs):
        knobs = expr_knobs([c for _, c in srcs])
        return (
            'Expression',
            knobs,
            {0: 'A'},
            ['R G B A from %s (an Expression on A)' % desc, 'exact'],
        )
    slot = {'A': 0, 'B': 1}
    maps = []
    for i, ((inp, c), dst) in enumerate(
        zip(srcs, ('red', 'green', 'blue', 'alpha'))
    ):
        if inp is None:
            raise Refused('Shuffle constant with two inputs: %s' % node)
        layer, chan = c.split('.')
        if layer != 'rgba':
            raise Refused('Shuffle2 from a layer: %s' % node)
        ci = ['red', 'green', 'blue', 'alpha'].index(chan)
        maps.append(
            'rgba.%s %d %d rgba.%s 0 %d' % (chan, slot[inp], ci, dst, i)
        )
    knobs = {
        'fromInput1': '{{1} B A}',
        'in1': 'rgba',
        'fromInput2': '{{0} B A}',
        'in2': 'rgba',
        'out1': 'rgba',
        'mappings': '"4 %s"' % ' '.join(maps),
    }
    return (
        'Shuffle2',
        knobs,
        {0: 'B', 1: 'A'},
        ['R G B A from %s' % desc, 'exact'],
    )


def conv_premult(ctx, node):
    """Converts a net.sf.openfx.Premult node (see the module docstring)."""
    return (
        'Premult',
        {'channels': 'rgb'},
        {0: 'Source'},
        ['premultiply RGB by alpha', 'exact'],
    )


def conv_invert(ctx, node):
    """Converts a net.sf.openfx.Invert node (see the module docstring)."""
    knobs = {'channels': ctx.process_channels(node, 'rgb')}
    if ctx.v(node, 'clamp'):
        knobs['clamp'] = 'true'
    mix_knob(ctx, node, knobs)
    mask_knobs(ctx, node, knobs)
    return (
        'Invert',
        knobs,
        {0: 'Source', 'mask': 'Mask'},
        ['channels %s' % knobs['channels'], 'exact'],
    )


def conv_ocio_look(ctx, node):
    """Converts a fr.inria.openfx.OCIOLookTransform node.

    See the module docstring.
    """
    if ctx.v(node, 'singleLook') is False or (
        ctx.v(node, 'singleLook') is None and ctx.v(node, 'lookCombination')
    ):
        raise Refused(
            'OCIOLookTransform singleLook off, look combination %r: %s'
            % (ctx.v(node, 'lookCombination'), node)
        )
    ctx.used.setdefault(node, set()).add(
        'lookCombination'
    )  # ignored with a single look
    knobs = {
        'channels': 'rgb',
        'in_colorspace': tcl_quote(ctx.v(node, 'ocioInputSpace')),
        'out_colorspace': tcl_quote(ctx.v(node, 'ocioOutputSpace')),
        'look': tcl_quote(ctx.opt(node, 'lookChoice'), always=True),
    }
    if ctx.opt(node, 'direction') != 'forward':
        knobs['invert'] = 'true'
    if ctx.v(node, 'premult'):
        knobs['unpremult'] = 'rgba.alpha'
    mix_knob(ctx, node, knobs)
    return (
        'OCIOLookTransform',
        knobs,
        {0: 'Source', 'mask': 'Mask'},
        [
            'look "%s", %s to %s, unpremult %s, the same OCIO config'
            % (
                ctx.opt(node, 'lookChoice'),
                knobs['in_colorspace'],
                knobs['out_colorspace'],
                bool(ctx.v(node, 'premult')),
            ),
            'exact (OCIO v1 and v2 may round differently)',
        ],
    )


def lut_curve(samples, keys):
    """A reference lookup curve through the saved keys.

    Its slopes come from the samples.
    """
    parts = []
    for t, v, _interp, left, right in keys:
        parts.append('x%s %s s%s t%s' % (fmt(t), fmt(v), fmt(left), fmt(right)))
    return '{curve %s}' % ' '.join(parts)


def conv_colorlookup(ctx, node):
    """Converts a net.sf.openfx.ColorLookupPlugin node.

    See the module docstring.
    """
    ctx.used.setdefault(node, set()).add('lookupTable')
    curves = ctx.curves(node, 'lookupTable')
    names = ['master', 'red', 'green', 'blue', 'alpha']
    lut = ' '.join(
        '%s %s' % (n, lut_curve(None, c)) for n, c in zip(names, curves)
    )
    knobs = {'channels': 'rgba', 'lut': '{%s}' % lut}
    if ctx.v(node, 'premult'):
        knobs['unpremult'] = 'rgba.alpha'
    mix_knob(ctx, node, knobs)
    mask_knobs(ctx, node, knobs)
    rows = [
        (
            'master curve (keys and slopes copied); red, green, blue, alpha'
            ' identity; master mode "standard" (R + master - x, here = master)'
        ),
        'exact if the curves interpolate alike',
    ]
    return ('ColorLookup', knobs, {0: 'Source', 'mask': 'Mask'}, rows)


def conv_tracker(ctx, node):
    """Converts a net.sf.openfx.TrackerPM node (see the module docstring)."""
    note = ctx.note(node)
    return (
        'Tracker4',
        {},
        {0: 'Source'},
        [
            'not on the rendered path' + (' (%s)' % note if note else ''),
            'not rendered',
        ],
    )


def merge_channel_use(ctx, node, prefix):
    """The R, G, B, A checkboxes of a Merge (prefix AChannels...)."""
    return tuple(ctx.v(node, prefix + c) is not False for c in 'RGBA')


def conv_merge_planes(ctx, node, res):
    """Merge reading other planes, or only some channels of A or B.

    Other planes: planes other than the colour plane.

    The plug-in's A channels / B channels checkboxes set the unchecked channels
    of that input to 0; an unchecked output channel is B's. In the reference, an
    Expression on each input copies the plane into rgba (zeroing the unchecked
    channels), then the merge runs. The plug-in's mix, mask and unchecked output
    channels take the original B, so a node that has unchecked B channels
    together with a mix, a mask or an unchecked output channel of the same name
    is refused.
    """
    cls, knobs, inmap, rows = res
    pa, pb = ctx.plane(node, 'A'), ctx.plane(node, 'B')
    ua, ub = merge_channel_use(ctx, node, 'AChannels'), merge_channel_use(
        ctx, node, 'BChannels'
    )
    uo = merge_channel_use(ctx, node, 'OutputChannels')
    ea, na = plane_exprs(ctx, pa, ua)
    eb, nb = plane_exprs(ctx, pb, ub)
    if ea is None and eb is None and all(uo):
        return res
    if not all(ub) and (
        'mix' in knobs
        or ctx.mask(node)
        or any(not b and not o for b, o in zip(ub, uo))
    ):
        # the plug-in blends with B and keeps B's unchecked output channels
        # unzeroed; the reference Merge would see the zeroed B
        raise Refused(
            'Merge with unchecked B channels and a mix, a mask or the same'
            ' output channels unchecked: %s' % node
        )
    g = GroupBody(2)
    ins = ['in0', 'in1']
    notes = []
    for i, (e, plane, use, note, lab) in enumerate(
        ((eb, pb, ub, nb, 'B'), (ea, pa, ua, na, 'A'))
    ):
        if e is None:
            continue
        g.add('plane' + lab, 'Expression', expr_knobs(e), [ins[i]])
        ins[i] = 'plane' + lab
        notes.append(
            '%s: plane %s%s copied into rgba (Expression)%s'
            % (
                lab,
                'colour' if is_colour(ctx, plane) else plane,
                (
                    ''
                    if all(use)
                    else ', channels %s only (the others 0)'
                    % ''.join(c for c, u in zip('RGBA', use) if u)
                ),
                '; ' + note if note else '',
            )
        )
    inner = {
        k: v
        for k, v in knobs.items()
        if k not in ('maskChannelInput', 'invert_mask')
    }
    g.add('op', cls, inner, ins)
    if not all(uo):
        copy = {}
        k = 0
        for c, u in zip(('red', 'green', 'blue', 'alpha'), uo):
            if not u:
                copy['from%d' % k] = 'rgba.' + c
                copy['to%d' % k] = 'rgba.' + c
                k += 1
        g.add('keepB', 'Copy', copy, ['op', ins[0]])
        notes.append(
            'output channels %s only (the others are B\'s: Copy from B)'
            % ''.join(c for c, u in zip('RGBA', uo) if u)
        )
    mask = {
        k: v
        for k, v in knobs.items()
        if k in ('maskChannelInput', 'invert_mask')
    }
    rows = rows[:-1] + notes + rows[-1:]
    return ('GroupBody', dict({'_g': g}, **mask), inmap, rows)


# HSVTool's Output Alpha options, as the reference HSVTool's knobs: Source
# is output none, the others a Conversion (hue is its default), as in
# openfx-misc's reference cases (tests/nuke/cases/HSVTool.py)
HSV_OUTPUT_ALPHA = {
    'source': ('output', 'none'),
    'hue': ('Conversion', 'hue'),
    'saturation': ('Conversion', 'saturation'),
    'brightness': ('Conversion', 'brightness'),
    'minhuesaturation': ('Conversion', 'min(hue,sat)'),
    'minhuebrightness': ('Conversion', 'min(hue,brt)'),
    'minsaturationbrightness': ('Conversion', 'min(sat,brt)'),
    'min': ('Conversion', 'all'),
}


def conv_hsvtool(ctx, node):
    """HSVTool: the reference's HSVTool has the same controls.

    The same hue, saturation and brightness controls, Set Saturation and Set
    Brightness, and the Output Alpha (HSV_OUTPUT_ALPHA), whose coefficient
    also weights the adjustments, in the reference and from the plug-in's
    version 2. Version 1 weights them by min(all).
    """
    refused = ['enableRectangle'] if ctx.v(node, 'enableRectangle') else []
    output_alpha = ctx.opt(node, 'outputAlpha') or 'hue'
    if output_alpha not in HSV_OUTPUT_ALPHA:
        refused.append('outputAlpha %s' % output_alpha)
    # Output Alpha's Invert has no reference counterpart; no effect with
    # Source (HSVTool.cpp)
    if output_alpha != 'source' and ctx.v(node, 'outputAlphaInvert'):
        refused.append('outputAlphaInvert')
    if refused:
        raise Refused(
            'HSVTool %s not converted: %s' % (', '.join(refused), node)
        )
    hr = [ctx.v(node, 'hueRange', d) for d in range(2)]
    sr = [ctx.v(node, 'saturationRange', d) for d in range(2)]
    br = [ctx.v(node, 'brightnessRange', d) for d in range(2)]
    knobs = {
        'srccolor': (
            '{%s}' % ' '.join(fmt(ctx.v(node, 'srcColor', d)) for d in range(3))
        ),
        'dstcolor': (
            '{%s}' % ' '.join(fmt(ctx.v(node, 'dstColor', d)) for d in range(3))
        ),
        'huesrcs': '{%s %s}' % tuple(map(fmt, hr)),
        'huerotation': ctx.scalar(node, 'hueRotation'),
        'huerolloffrange': ctx.scalar(node, 'hueRangeRolloff'),
        'satsrcs': '{%s %s}' % tuple(map(fmt, sr)),
        'saturation': ctx.scalar(node, 'saturationAdjustment'),
        'satrolloffrange': ctx.scalar(node, 'saturationRangeRolloff'),
        'brtsrcs': '{%s %s}' % tuple(map(fmt, br)),
        'brightness': ctx.scalar(node, 'brightnessAdjustment'),
        'brtrolloffrange': ctx.scalar(node, 'brightnessRangeRolloff'),
    }
    set_sat = bool(ctx.v(node, 'setSaturation'))
    set_brt = bool(ctx.v(node, 'setBrightness'))
    if set_sat:
        knobs['setsaturation'] = 'true'
    if set_brt:
        knobs['setbrightness'] = 'true'
    alpha_knob, alpha_value = HSV_OUTPUT_ALPHA[output_alpha]
    if output_alpha != 'hue':
        knobs[alpha_knob] = tcl_quote(alpha_value)
    for nat in (
        'hueRotationGain',
        'saturationAdjustmentGain',
        'brightnessAdjustmentGain',
    ):
        if ctx.v(node, nat) != 1.0:
            raise Refused('HSVTool %s: %s' % (nat, node))
    clamp = bool(ctx.v(node, 'clampBlack'))
    premult = bool(ctx.v(node, 'premult'))
    if premult and ctx.opt(node, 'premultChannel') not in (None, 'a', 'A'):
        raise Refused(
            'HSVTool premult on %s: %s'
            % (ctx.opt(node, 'premultChannel'), node)
        )
    src = ctx.plane(node, 'Source')
    if premult and not is_colour(ctx, src):
        # a layer: (un)premult by its own alpha; an RGB layer is opaque, so it
        # changes nothing
        if len(ctx.layers.get(ctx.layer(src), ())) == 4:
            raise Refused('HSVTool premult on an RGBA layer: %s' % node)
        premult = False
    rows = [
        'hue range %s, rotation %s, rolloff %s; saturation range %s,'
        ' adjustment %s%s, rolloff %s; brightness range %s, adjustment %s%s,'
        ' rolloff %s; clamp black %s (%s); output alpha %s -> %s %s'
        % (
            hr,
            ctx.v(node, 'hueRotation'),
            ctx.v(node, 'hueRangeRolloff'),
            sr,
            ctx.v(node, 'saturationAdjustment'),
            ' (set)' if set_sat else '',
            ctx.v(node, 'saturationRangeRolloff'),
            br,
            ctx.v(node, 'brightnessAdjustment'),
            ' (set)' if set_brt else '',
            ctx.v(node, 'brightnessRangeRolloff'),
            clamp,
            (
                'the premult Expression clamps the colour at 0'
                if clamp and premult
                else 'the reference does not clamp'
            ),
            output_alpha,
            alpha_knob,
            alpha_value,
        ),
        'approximate (HSV conversion)',
    ]
    if ctx.version(node) < 2:
        # HSVTool.cpp: weightByOutputAlpha and clampBrightness from version 2
        rows.insert(
            1,
            'version 1: the adjustments are weighted by min(all), the'
            ' reference\'s by the Output Alpha coefficient: approximate in the'
            ' rolloffs'
            + (
                '; a brightness offset is not clamped at 0, the reference\'s'
                ' is'
                if not set_brt and (
                    ctx.animated(node, 'brightnessAdjustment')
                    or (ctx.v(node, 'brightnessAdjustment') or 0) < 0
                )
                else ''
            ),
        )
    if premult:
        knobs['unpremult'] = 'rgba.alpha'
    return premult_group(
        ctx,
        node,
        ('HSVTool', knobs, {0: 'Source', 'mask': 'Mask'}, rows),
        clamp_black=clamp,
        # HSVTool.cpp: only premultiplies its output with Output Alpha Source
        premult_colour=(output_alpha == 'source'),
    )


def onoff4(ctx, node, name):
    """A four-dimensional parameter as one .nk value, or a {list}."""
    vals = [ctx.v(node, name, d) for d in range(4)]
    return (
        fmt(vals[0])
        if len(set(vals)) == 1
        else '{%s}' % ' '.join(map(fmt, vals))
    )


def conv_clamp(ctx, node):
    """Converts a net.sf.openfx.Clamp node (see the module docstring)."""
    knobs = {
        'channels': ctx.process_channels(node, 'rgba'),
        'minimum': onoff4(ctx, node, 'minimum'),
        'minimum_enable': fmt(bool(ctx.v(node, 'minimumEnable'))),
        'maximum': onoff4(ctx, node, 'maximum'),
        'maximum_enable': fmt(bool(ctx.v(node, 'maximumEnable'))),
        'MinClampTo': onoff4(ctx, node, 'minClampTo'),
        'MinClampTo_enable': fmt(bool(ctx.v(node, 'minClampToEnable'))),
        'MaxClampTo': onoff4(ctx, node, 'maxClampTo'),
        'MaxClampTo_enable': fmt(bool(ctx.v(node, 'maxClampToEnable'))),
    }
    if ctx.v(node, 'premult'):
        knobs['unpremult'] = 'rgba.alpha'
    mix_knob(ctx, node, knobs)
    mask_knobs(ctx, node, knobs)
    rows = [
        'same parameters (minimum %s, maximum %s, clamp-to values and their'
        ' switches); unpremult %s; channels %s'
        % (
            knobs['minimum'],
            knobs['maximum'],
            bool(ctx.v(node, 'premult')),
            knobs['channels'],
        ),
        'exact',
    ]
    return premult_group(
        ctx, node, ('Clamp', knobs, {0: 'Source', 'mask': 'Mask'}, rows)
    )


def conv_multiply(ctx, node):
    """Converts a net.sf.openfx.MultiplyPlugin node.

    Major 3 processes A by default, and with (Un)premult on it leaves the
    alpha out of the operation and re-multiplies the colour by the input's
    alpha, with the reference's (un)premult rule
    (PremultRuleEnum::ePremultRuleReference in ofxsMaskMix.h, measured on
    the reference host's Multiply with unpremult by alpha, its edges included:
    alpha <= 0, subnormal, above 1, infinite or NaN), so the node converts as it
    is. Major 2 leaves A unchecked by default, and with (Un)premult on it
    processes the alpha when A is checked and premultiplies by the new alpha,
    with the legacy rule (PremultRuleEnum::ePremultRuleLegacy), which the
    reference's own unpremult never does: premult_group() rebuilds it.

    Args:
        ctx: the conversion context.
        node: the name of the node.

    Returns:
        The converted node, as the converters return it.

    Raises:
        Refused: (Un)premult is on with Invert.
    """
    major = ctx.version(node)
    premult = bool(ctx.v(node, 'premult'))
    # The plug-in applies Invert (MultiplyProcessor's ofxsUnPremult and
    # ofxsPremultMaskMixPix by 1 - alpha), which no unpremult knob does.
    if premult and ctx.v(node, 'premultInvert'):
        raise Refused('Multiply premult on inverted: %s' % node)
    # premultChannel is ignored: it is a secret parameter that Multiply passes
    # to ofxsUnPremult and ofxsPremultMaskMixPix (ofxsMaskMix.h), which leave
    # it unused, so they always use the alpha.
    # Multiply.cpp: A (Process A) is on by default from version 3
    default = 'rgba' if major >= 3 else 'rgb'
    knobs = {
        'channels': ctx.process_channels(node, default),
        'value': onoff4(ctx, node, 'value'),
    }
    if premult:
        knobs['unpremult'] = 'rgba.alpha'
    mix_knob(ctx, node, knobs)
    mask_knobs(ctx, node, knobs)
    rows = [
        'value %s, channels %s, unpremult %s'
        % (knobs['value'], knobs['channels'], premult),
        'exact',
    ]
    res = ('Multiply', knobs, {0: 'Source', 'mask': 'Mask'}, rows)
    if major >= 3:
        if premult:
            rows.insert(
                1,
                'version 3: the reference\'s own unpremult by alpha, which'
                ' leaves the alpha out of the operation and premultiplies by'
                ' the input\'s alpha, as the plug-in does',
            )
            rows[-1] = (
                'exact (measured on the reference host at the edges of the'
                ' (un)premult rule too: alpha <= 0, subnormal, above 1,'
                ' infinite and NaN; mix and mask were not measured)'
            )
        return res
    return premult_group(ctx, node, res)


def godrays_1_colour_differs(ctx, node, dim):
    """True if GodRays 1's ray colours may differ from the reference's.

    Version 1 takes a power mean of From and To Color in the space of Gamma,
    each at least 0.001. The reference's colours, and version 2's, go
    geometrically, each at least 0.001^(1/Gamma), or 0 for a Gamma of 0 or
    less. Both are the same at Gamma 1, and for equal colours above the floors.
    """
    gamma = None if ctx.animated(node, 'gamma', dim) else ctx.v(
        node, 'gamma', dim
    )
    if gamma == 1:
        return False
    if any(ctx.animated(node, n, dim) for n in ('fromColor', 'toColor')):
        return True
    start, end = (ctx.v(node, n, dim) for n in ('fromColor', 'toColor'))
    if gamma is None:
        floor = 1.0  # above the floor of any Gamma
    else:
        floor = max(0.001, 0.001 ** (1 / gamma) if gamma > 0 else 0.0)
    return start != end or start < floor


def conv_godrays(ctx, node):
    """Converts a net.sf.openfx.GodRays node (see the module docstring)."""
    refused = [n for n in ('skewX', 'skewY', 'invert') if ctx.v(node, n)]
    # the filter's clamp and deringing, off their version 2 defaults: the
    # reference GodRays has its own sampling, without them. Black Outside off
    # (version 1's default, which the upgrade of a version 1 node keeps)
    # repeats the edge pixels where the reference is black: approximate at the
    # edges, in every version
    major = ctx.version(node)
    black_outside = ctx.v(node, 'black_outside')
    if black_outside is None:
        black_outside = major >= 2
    if major >= 2:
        refused += [n for n in ('clamp', 'deringing') if ctx.v(node, n)]
    if refused:
        raise Refused(
            'GodRays %s not converted: %s' % (', '.join(refused), node)
        )
    knobs = {'channels': ctx.process_channels(node, 'rgba')}
    if any(
        ctx.animated(node, 'translate', d) or ctx.v(node, 'translate', d)
        for d in range(2)
    ):
        knobs['translate'] = ctx.vec(node, 'translate', 2)
    knobs.update({
        'rotate': ctx.scalar(node, 'rotate'),
        'scale': scale_knob(ctx, node),
        'center': ctx.vec(node, 'center', 2),
        'from_color': (
            '{%s}'
            % ' '.join(ctx.value_script(node, 'fromColor', d) for d in range(4))
        ),
        'to_color': (
            '{%s}'
            % ' '.join(ctx.value_script(node, 'toColor', d) for d in range(4))
        ),
        'gamma': (
            '{%s}'
            % ' '.join(ctx.value_script(node, 'gamma', d) for d in range(4))
        ),
        'steps': ctx.scalar(node, 'steps'),
        'max': fmt(bool(ctx.v(node, 'max'))),
    })
    mix_knob(ctx, node, knobs)
    mask_knobs(ctx, node, knobs)
    rows = [
        'same parameters (%srotate, scale %s, center, from colour %s, to colour'
        ' %s, gamma, steps %s, max %s); plug-in filter %s, the reference has'
        ' its own sampling'
        % (
            (
                'translate %s, ' % knobs['translate']
                if 'translate' in knobs
                else ''
            ),
            knobs['scale'],
            knobs['from_color'],
            knobs['to_color'],
            knobs['steps'],
            knobs['max'],
            ctx.opt(node, 'filter'),
        ),
        'approximate (sampling)',
    ]
    if major < 2 and any(
        godrays_1_colour_differs(ctx, node, d) for d in range(4)
    ):
        rows[1:] = [
            "approximate colours of the rays (version 1: a power mean of From"
            ' and To Color in the space of Gamma, each at least 0.001; the'
            " reference's go geometrically, each at least 0.001^(1/Gamma), as"
            ' in version 2)',
            'approximate (colours, sampling)',
        ]
    if major < 2 and any(
        ctx.animated(node, 'scale', d) or ctx.v(node, 'scale', d) <= 0
        for d in scale_dims(ctx, node)
    ):
        rows.insert(
            1,
            'approximate where the scale is 0 or less (version 1: the rays'
            ' flip through the centre; the reference takes the absolute value)',
        )
    if not black_outside:
        rows.insert(
            1,
            'approximate at the frame edges (black_outside off: the plug-in'
            ' repeats the edge pixels, the reference is black there)',
        )
    return ('GodRays', knobs, {0: 'Source', 'mask': 'Mask'}, rows)


def conv_lensdistortion(ctx, node):
    """Converts a net.sf.openfx.LensDistortion node.

    Version 5's model named after the reference host is the model of the
    reference's LensDistortion2 (its classic model), with the knob mapping of
    openfx-misc's parity cases (tests/nuke/cases/LensDistortion.py); versions
    2 to 4 convert to the reference's LensDistortion, as measured on
    Natron-Tests' projects. The plug-in normalises the distortion over its
    input format from version 3, unless Use Source RoD is on, and over its
    input's region of definition before; the reference over its input format,
    which below a TiledRead is the last tile's. So the reference node is always
    after a Reformat to the project format: it gives the reference the
    plug-in's input format, and the region of definition of a full-frame
    input.
    """
    refused = [
        '%s %s' % (name, ctx.opt(node, name))
        for name, default in (('model', 'nuke'), ('outputMode', 'Image'))
        if ctx.opt(node, name) != default
    ]
    if refused:
        raise Refused(
            'LensDistortion %s not converted: %s' % (', '.join(refused), node)
        )
    version = ctx.version(node)
    squeeze = ctx.v(node, 'anamorphicSqueeze')
    asym = [ctx.v(node, 'asymmetricDistortion', d) for d in range(2)]
    undistort = ctx.opt(node, 'direction') != 'Distort'
    filt = ref_filter(ctx, node, REF_LENS_FILTERS)
    if version >= 5:
        # a spherical lens has no squeeze, twist, scale or asymmetry
        anamorphic = ctx.opt(node, 'lens') == 'anamorphic'
        knobs = {
            'output': 'Undistort' if undistort else 'Redistort',
            'distortionDenominator0': ctx.scalar(node, 'k1'),
            'distortionDenominator1': ctx.scalar(node, 'k2'),
            'centre': ctx.vec(node, 'center', 2),
            'lens': 'Anamorphic' if anamorphic else 'Spherical',
        }
        if anamorphic:
            knobs.update({
                'anamorphicSqueeze': ctx.scalar(node, 'anamorphicSqueeze'),
                'anamorphicTwist': ctx.scalar(node, 'anamorphicTwist'),
                'anamorphicScale': ctx.vec(node, 'anamorphicScale', 2),
                'distortionDenominatorX00': fmt(asym[0]),
                'distortionDenominatorY00': fmt(asym[1]),
            })
        cls = 'LensDistortion2'
        rows = [
            'the plug-in\'s model named after the reference host is the'
            ' reference\'s LensDistortion2 classic model: k1, k2 ->'
            ' distortionDenominator0, 1, center -> centre, lens %s%s; direction'
            ' %s -> output %s; filter %s (the reference\'s default, as in'
            ' openfx-misc\'s parity cases)'
            % (
                knobs['lens'],
                ' (squeeze, twist, scale, asymmetric -> distortionDenominator'
                'X00, Y00)' if anamorphic else
                ' (squeeze, twist, scale and asymmetric have no effect)',
                ctx.opt(node, 'direction'),
                knobs['output'],
                filt,
            ),
            'approximate (%s)' % (
                'the reference inverts the model approximately: up to 0.012'
                ' in openfx-misc\'s parity cases' if undistort
                else 'filtering: 2e-3 in openfx-misc\'s parity cases'),
        ]
    else:
        knobs = {
            'lensType': (
                'Anamorphic' if squeeze != 1.0 or any(asym) else 'Spherical'
            ),
            'distortion1': ctx.scalar(node, 'k1'),
            'distortion2': ctx.scalar(node, 'k2'),
            'distortionCenter': ctx.vec(node, 'center', 2),
            'anamorphicSqueeze': fmt(squeeze),
            'asymmetricDistortion': '{%s %s}' % tuple(map(fmt, asym)),
            'invertDistortion': fmt(undistort),
            'filter': filt,
        }
        cls = 'LensDistortion'
        rows = [
            'the plug-in\'s model named after the reference host: k1 ->'
            ' distortion1, k2 -> distortion2, center -> distortion center,'
            ' squeeze, asymmetric distortion %s (the reference applies it to'
            ' anamorphic lenses only: lens type %s); direction %s; filter %s'
            % (
                asym,
                knobs['lensType'],
                ctx.opt(node, 'direction'),
                knobs['filter'],
            ),
            'approximate (distortion model)',
        ]
    g = GroupBody(1)
    g.add(
        'format',
        'Reformat',
        {
            'format': '"%s"' % FORMAT_NAME,
            'resize': 'none',
            'center': 'false',
            'pbb': 'true',
        },
        ['in0'],
    )
    g.add('lens', cls, knobs, ['format'])
    if version >= 3 and not ctx.v(node, 'useRoD'):
        domain = (
            'version %d, Use Source RoD (useRoD) off: both normalise the'
            ' distortion over the input format,'
            ' which below a TiledRead is the last tile\'s in the reference: a'
            ' Reformat to the project format first (no resize, the pixels kept'
            ' in place, the bounding box kept) gives the reference the'
            ' plug-in\'s, the same when the input\'s format is the project'
            ' format' % version
        )
    else:
        domain = (
            '%s: the plug-in normalises the distortion over the region of'
            ' definition of its input, the reference over its input format: a'
            ' Reformat to the project format first (no resize, the pixels kept'
            ' in place, the bounding box kept), which gives the same domain'
            ' when the input covers the project format'
            % ('version 2' if version < 3 else 'Use Source RoD (useRoD) on')
        )
    rows.insert(-1, domain)
    return ('GroupBody', {'_g': g}, {0: 'Source'}, rows)


# The reference's Noise against SeNoise (SeExpr's noise), measured over 150
# configurations: its fBm has 1.2099 times the amplitude of SeNoise's around
# 0.5, for any size, octaves, lacunarity, gain, z and transform (X/Y rotate not
# 0); its turbulence is 1.2866 SeNoise's minus 0.0180 per octave weight
# (gain^i). A Grade after the Noise applies the inverse.
FBM_AMPLITUDE = 1.2099


TURBULENCE_SCALE, TURBULENCE_OFFSET = 1.2866, 0.0180


# The whole histogram, where it is measured: for (type, octaves, gain,
# lacunarity, X Rotate, Y Rotate), the values of the reference's Noise and of
# SeNoise at the same 26 ranks (spread as a normal distribution's, -4 to 4
# standard deviations), from noise_quantiles.py (next to this file; its 'ref'
# and 'senoise' lists; 1920x1080, two sizes and 16 z slices each). The size, z
# and translation do not change them: a size of 40 against one of 9.1 moves the
# quantiles by about 0.006 at the ends (4 standard deviations), 0.003 against
# the pooled entry, which is the sampling spread there. The reference is
# measured only at the rotations of the key, which are SeNoise version 1's
# (senoise_quantiles_key() matches other rotations by their plane); on
# SeNoise's side, X/Y Rotate 2 to 80 moves the quantiles by at most 0.005. A
# ColorLookup maps the first onto the second instead of the Grade. For other
# parameters, the Grade (below) matches the mean and the standard deviation
# only.
SENOISE_QUANTILES = {
    ('fbm', 10, 0.32, 2.0, 27.0, 27.0): (
        (
            0.0707,
            0.1022,
            0.1366,
            0.1702,
            0.2009,
            0.2304,
            0.2611,
            0.2952,
            0.3311,
            0.3671,
            0.4034,
            0.4408,
            0.4779,
            0.5144,
            0.5527,
            0.5941,
            0.6376,
            0.6820,
            0.7252,
            0.7638,
            0.7987,
            0.8313,
            0.8618,
            0.8903,
            0.9171,
            0.9416,
        ),
        (
            0.1674,
            0.1868,
            0.2076,
            0.2286,
            0.2506,
            0.2740,
            0.2990,
            0.3258,
            0.3544,
            0.3846,
            0.4163,
            0.4492,
            0.4831,
            0.5171,
            0.5509,
            0.5838,
            0.6154,
            0.6456,
            0.6743,
            0.7012,
            0.7261,
            0.7494,
            0.7713,
            0.7917,
            0.8107,
            0.8284,
        ),
    ),
}


def senoise_plane_normal(version, x_rotate, y_rotate):
    """The normal of the plane of the lattice that SeNoise samples.

    The noise at a pixel is that of a point of a plane through the 3D lattice;
    X/Y Rotate turn that plane, by version (openfx-io SeNoise.cpp): version 1
    by rotY rotX, with rotX = Rx(-X Rotate) and rotY a rotation about y with
    permuted axes; version 2 by Rx(-X Rotate) Ry(-Y Rotate) (SupportExt's
    noisePlane()). Two rotations with the same normal (and the same Z) sample
    the same plane, turned about the normal: another window of the same noise,
    for which a measured histogram holds as it does for another size or
    translation.
    """
    sx, cx = math.sin(math.radians(x_rotate)), math.cos(math.radians(x_rotate))
    sy, cy = math.sin(math.radians(y_rotate)), math.cos(math.radians(y_rotate))
    if version < 2:
        return (sx, cy * cx, -sy * cx)
    return (-sy, sx * cy, cx * cy)


def senoise_quantiles_key(ctx, node, noise_type):
    """The SENOISE_QUANTILES key of the SeNoise node, or None.

    The keys' X/Y Rotate are version 1's: a node of another version, or other
    rotations, matches a key whose plane has the same normal (to 1e-9).
    Animated octaves, gain or lacunarity match none (conv_senoise() refuses
    animated rotations).
    """
    names = ('fbmOctaves', 'fbmGain', 'fbmLacunarity')
    if any(ctx.animated(node, n) for n in names):
        return None
    params = (
        noise_type,
        int(ctx.v(node, 'fbmOctaves')),
        round(ctx.v(node, 'fbmGain'), 6),
        round(ctx.v(node, 'fbmLacunarity'), 6),
    )
    normal = senoise_plane_normal(
        ctx.version(node), ctx.v(node, 'XRotate'), ctx.v(node, 'YRotate')
    )
    for key in SENOISE_QUANTILES:
        if key[:4] == params and all(
            abs(a - b) < 1e-9
            for a, b in zip(normal, senoise_plane_normal(1, *key[4:]))
        ):
            return key
    return None


def quantile_curve(ref, senoise):
    """The ColorLookup curve mapping each reference quantile onto SeNoise's.

    Each quantile is mapped onto SeNoise's quantile of the same rank.

    Linear between the keys, and continued past the end keys along the end
    segments (two keys 10 further out), so the curve is monotone everywhere;
    equal distributions give the identity.
    """
    keys = []
    for x, y in zip(ref, senoise):
        if keys and (x <= keys[-1][0] or y < keys[-1][1]):
            raise ValueError('quantiles not increasing')
        keys.append((x, y))
    if len(keys) < 2:
        raise ValueError('fewer than two quantiles')
    (x0, y0), (x1, y1) = keys[0], keys[1]
    (xa, ya), (xb, yb) = keys[-2], keys[-1]
    keys = (
        [(x0 - 10, y0 - 10 * (y1 - y0) / (x1 - x0))]
        + keys
        + [(xb + 10, yb + 10 * (yb - ya) / (xb - xa))]
    )
    return '{curve L %s}' % ' '.join(
        'x%s %s' % (fmt(round(x, 6)), fmt(round(y, 6))) for x, y in keys
    )


def conv_senoise(ctx, node):
    """Converts SeNoise: the reference's Noise, then SeNoise's histogram.

    A ColorLookup maps the noise onto SeNoise's histogram when SENOISE_QUANTILES
    has its parameters, else a Grade gives SeNoise's mean and standard
    deviation.

    Only the fBm and turbulence types are converted, without input, mask, mix, Z
    slope, ramp, skew or transform amount, and with X/Y Rotate off the lattice
    axes (the amplitude ratio is measured there): anything else raises
    ValueError.
    """
    noise_type = ctx.opt(node, 'noiseType')
    if noise_type not in ('fbm', 'turbulence') or ctx.v(node, 'noiseColored'):
        raise Refused(
            'SeNoise type %s%s: %s'
            % (
                noise_type,
                ', noiseColored' if ctx.v(node, 'noiseColored') else '',
                node,
            )
        )
    refused = [lab for lab in ('Source', 'Mask') if ctx.inputs(node).get(lab)]
    for name, default in (
        ('mix', 1),
        ('noiseZSlope', 0),
        ('transformSkewX', 0),
        ('transformSkewY', 0),
        ('transformAmount', 1),
        ('replace', False),
    ):
        if ctx.p(node, name) is not None and (
            ctx.animated(node, name) or ctx.v(node, name) != default
        ):
            refused.append(name)
    # the ramp multiplies the noise: none, or a constant color1 of 1, keeps it
    # unchanged
    if ctx.opt(node, 'rampType') not in (None, 'none') or any(
        ctx.v(node, 'rampColor1', d) not in (None, 1) for d in range(4)
    ):
        refused.append('ramp (rampType, rampColor1)')
    for name in ('XRotate', 'YRotate'):
        # within 1 degree of a lattice axis, where the amplitude ratio no longer
        # holds
        if (
            ctx.animated(node, name)
            or abs(math.remainder(ctx.v(node, name) or 0, 90)) < 1
        ):
            refused.append(name)
    if refused:
        raise Refused(
            'SeNoise %s not converted: %s' % (', '.join(refused), node)
        )
    knobs = {
        'output': ctx.process_channels(node, 'rgba'),
        'type': 'fBm' if noise_type == 'fbm' else 'turbulence',
        'size': ctx.vec(node, 'noiseSize', 2),
        'zoffset': ctx.scalar(node, 'noiseZ'),
        'octaves': ctx.scalar(node, 'fbmOctaves'),
        'lacunarity': ctx.scalar(node, 'fbmLacunarity'),
        'gain': ctx.scalar(node, 'fbmGain'),
        'gamma': '1',
        'nyquist': 'false',
        'xrotate': ctx.scalar(node, 'XRotate'),
        'yrotate': ctx.scalar(node, 'YRotate'),
        'translate': ctx.vec(node, 'transformTranslate', 2),
        'rotate': ctx.scalar(node, 'transformRotate'),
        'scale': scale_knob(
            ctx, node, 'transformScale', 'transformScaleUniform'
        ),
        'center': ctx.vec(node, 'transformCenter', 2),
    }
    # the SENOISE_QUANTILES key; values not in the table keep the Grade
    key = senoise_quantiles_key(ctx, node, noise_type)
    rows = [
        '%s, size %s, z %s, octaves %s, lacunarity %s, gain %s, x/y rotate %s'
        ' %s, transform: the same values; gamma 1 (SeNoise has no'
        ' gamma); Nyquist clipping off (SeNoise keeps every octave)'
        % (
            knobs['type'],
            knobs['size'],
            knobs['zoffset'],
            knobs['octaves'],
            knobs['lacunarity'],
            knobs['gain'],
            knobs['xrotate'],
            knobs['yrotate'],
        )
    ]
    if key is not None and tuple(map(fmt, key[4:])) != (
        knobs['xrotate'],
        knobs['yrotate'],
    ):
        # the reference's noise at the rotations it was measured at; the
        # node's own sample the same plane of SeNoise's lattice
        knobs['xrotate'], knobs['yrotate'] = map(fmt, key[4:])
        rows.append(
            'x/y rotate %s %s on the reference: the rotations of the measured'
            ' histogram, whose SeNoise version 1 plane is this version %d'
            ' node\'s (the same normal: the same noise, turned about it)'
            % (knobs['xrotate'], knobs['yrotate'], ctx.version(node))
        )
    g = GroupBody(0)
    g.add('noise', 'Noise', knobs, [])
    if key is not None:
        ref, senoise = SENOISE_QUANTILES[key]
        g.add(
            'histogram',
            'ColorLookup',
            {
                'channels': knobs['output'],
                'lut': '{master %s}' % quantile_curve(ref, senoise),
            },
            ['noise'],
        )
        rows.append(
            'then a ColorLookup on %s mapping each quantile of the reference\'s'
            ' noise onto SeNoise\'s at the same rank (%d ranks measured for'
            ' these type, octaves, gain, lacunarity and X/Y rotate, linear'
            ' between them), so the whole histogram is SeNoise\'s; the pattern'
            ' is another noise function (SeExpr\'s noise lattice), with the'
            ' same size, octaves and motion' % (knobs['output'], len(ref))
        )
        return (
            'GroupBody',
            {'_g': g},
            {},
            rows + ['approximate (another noise function, the same histogram)'],
        )
    if noise_type == 'fbm':
        multiply = 1.0 / FBM_AMPLITUDE
        add = 0.5 * (1.0 - multiply)
        how = (
            'the reference\'s fBm has %s times the amplitude of SeNoise\'s'
            ' around 0.5' % FBM_AMPLITUDE
        )
    else:
        if ctx.animated(node, 'fbmOctaves') or ctx.animated(node, 'fbmGain'):
            raise Refused(
                'SeNoise turbulence with animated octaves or gain: %s' % node
            )
        octaves, gain = int(ctx.v(node, 'fbmOctaves')), ctx.v(node, 'fbmGain')
        weights = sum(gain**i for i in range(octaves))
        multiply = 1.0 / TURBULENCE_SCALE
        add = TURBULENCE_OFFSET * weights / TURBULENCE_SCALE
        how = (
            'the reference\'s turbulence is %s times SeNoise\'s minus %s'
            ' sum(gain^i) = %s: the Grade applies the inverse'
            % (
                TURBULENCE_SCALE,
                TURBULENCE_OFFSET,
                fmt(round(TURBULENCE_OFFSET * weights, 4)),
            )
        )
    grade = {
        'channels': knobs['output'],
        'multiply': fmt(round(multiply, 4)),
        'add': fmt(round(add, 4)),
        'black_clamp': 'false',
    }
    g.add('scale', 'Grade', grade, ['noise'])
    rows.append(
        'no histogram measured for these type, octaves, gain, lacunarity and'
        ' X/Y rotate (noise_quantiles.py measures one): a Grade on %s, multiply'
        ' %s, add %s, no clamp: %s (measured over 150 configurations), so the'
        ' standard deviation and the mean are SeNoise\'s; the pattern is'
        ' another noise function (SeExpr\'s noise lattice), with the same size,'
        ' octaves and motion, and the histogram tails differ (kurtosis 2.92 in'
        ' the reference\'s basis noise, 2.53 in SeExpr\'s)'
        % (grade['channels'], grade['multiply'], grade['add'], how)
    )
    return (
        'GroupBody',
        {'_g': g},
        {},
        rows + ['approximate (another noise function, the same statistics)'],
    )


# The z period of NoiseOFX that gives the reference Noise's lattice: with x and
# y 0, a positive multiple of 16 selects SupportExt's periodic z lattice
# (ofxsNoise.h), which repeats every 16 cells along z, as the reference's does,
# with its statistics. NoiseOFX's default, 0, is its aperiodic hashed lattice,
# which has more contrast at the same size.
NOISE_REF_Z_PERIOD = 16


# The colour plane's ID in the options of NoiseOFX's mask menus, which name a
# channel '<plane ID>.<channel>' on hosts with the multiplane suites, and 'r',
# 'g', 'b' or 'a' on the others (SupportExt's ofxsMaskFromInput)
COLOUR_PLANE = 'uk.co.thefoundry.OfxImagePlaneColour'


def noise_mask_channel(ctx, node, name):
    """The reference channel of one of NoiseOFX's mask menus, or None.

    Args:
        ctx: the context.
        node: the NoiseOFX node.
        name: the menu, maskChannelMask or maskChannelInput.

    Returns:
        The channel, such as 'rgba.alpha', or None for the option none.

    Raises:
        Refused: the channel is in another layer than the colour plane.
    """
    option = ctx.opt(node, name)
    if option in (None, 'none'):
        return None
    prefix = COLOUR_PLANE + '.'
    channel = option[len(prefix) :] if option.startswith(prefix) else option
    if channel.upper() not in NK_CHANNEL:
        raise Refused(
            'NoiseOFX %s %s not converted: %s' % (name, option, node)
        )
    return 'rgba.' + NK_CHANNEL[channel.upper()]


def noise_premult(ctx, node):
    """The reference's premult channels from premultR to premultA, or None."""
    chans = ''.join(c for c in 'RGBA' if ctx.v(node, 'premult' + c))
    if not chans:
        return None
    named = {'RGBA': 'rgba', 'RGB': 'rgb', 'A': 'alpha'}
    if chans in named:
        return named[chans]
    return '{%s}' % ' '.join('rgba.' + NK_CHANNEL[c] for c in chans)


def noise_period_row(period):
    """The mapping row of NoiseOFX's Period (x, y, z), which has no knob."""
    px, py, pz = period
    if px == 0 and py == 0 and pz > 0 and pz % NOISE_REF_Z_PERIOD == 0:
        return (
            'period %s: the reference\'s lattice, which repeats every 16 cells'
            ' along z' % (period,)
        )
    row = (
        'period %s: the reference has no period, and its lattice is the'
        ' plug-in\'s at period (0, 0, 16); this one is another lattice'
        % (period,)
    )
    if period == (0, 0, 0):
        row += ', which has about 10 % more contrast at size 50'
    return row


def noise_rows(knobs, period, mask_rows):
    """The mapping rows of a NoiseOFX node converted to the knobs."""
    rows = [
        '%(type)s, size %(size)s (noiseSize: the plug-in\'s size is its area),'
        ' z %(zoffset)s, octaves %(octaves)s, Nyquist %(nyquist)s, lacunarity'
        ' %(lacunarity)s, gain %(gain)s, gamma %(gamma)s, x/y rotate'
        ' %(xrotate)s %(yrotate)s, transform: the same values' % knobs,
        noise_period_row(period),
    ]
    values = dict(
        {'premult': 'none', 'color': '1'},
        **knobs,
        mask=''.join('; ' + r for r in mask_rows),
    )
    if 'ramp' in knobs:
        values['colour'] = (
            'ramp %(ramp)s from color0 %(color0)s at p0 %(p0)s to color'
            ' %(color)s at p1 %(p1)s' % values
        )
    else:
        values['colour'] = 'color %(color)s' % values
    rows.append(
        'output %(output)s, premult %(premult)s, clip to %(cliptype)s, replace'
        ' %(replace)s, invert %(invert)s, opacity %(opacity)s,'
        ' %(colour)s%(mask)s' % values
    )
    return rows


def conv_noiseofx(ctx, node):
    """Converts NoiseOFX (net.sf.openfx.NoisePlugin): the reference's Noise.

    Each knob takes the value of the plug-in's parameter of the same name,
    with these exceptions: the transform's parameters have the prefix
    transform, Mask Invert is invert_mask, and the noise size is noiseSize,
    since NoiseOFX's size is its generated area, as in the other generators.
    The reference takes the size, the translation, the centre and the ramp's
    points in pixels (their x is divided by the pixel aspect ratio,
    CANONICAL_XY), but applies Rotate and the skews in canonical coordinates,
    as NoiseOFX does (measured on a format of pixel aspect ratio 2): they are
    written unchanged.
    The reference has no Period: its lattice is NoiseOFX's with a z period
    that is a positive multiple of NOISE_REF_Z_PERIOD (x and y 0), and another
    Period is a row of the mapping table. The pattern itself differs (another
    gradient hash), so the conversion is approximate: the same statistics, not
    the same pixels.

    Raises:
        Refused: an Extent other than Default (the reference has no area),
            a mask channel in another layer than the colour plane, or a mask
            on a node that reads or writes another plane than the colour
            plane (plane_wrap() would take the mask knobs off the Noise).
    """
    extent = ctx.opt(node, 'extent')
    if extent not in (None, 'default'):
        raise Refused(
            'NoiseOFX extent %s not converted (the reference\'s Noise has no'
            ' area): %s' % (extent, node)
        )
    knobs = {'output': ctx.process_channels(node, 'rgba')}
    premult = noise_premult(ctx, node)
    if premult:
        knobs['premult'] = premult
    knobs.update({
        'cliptype': ctx.opt(node, 'cliptype'),
        'replace': fmt(bool(ctx.v(node, 'replace'))),
        'invert': fmt(bool(ctx.v(node, 'invert'))),
        'opacity': ctx.scalar(node, 'opacity'),
    })
    mask_rows = []
    if ctx.inputs(node).get('Mask'):
        mask = noise_mask_channel(ctx, node, 'maskChannelMask') or 'none'
        knobs['maskChannelMask'] = mask
        mask_rows.append('mask channel %s of the Mask input' % mask)
    from_source = noise_mask_channel(ctx, node, 'maskChannelInput')
    if from_source:
        knobs['maskChannelInput'] = from_source
        mask_rows.append(
            'mask channel %s of Source (the Mask input not used)' % from_source
        )
    if mask_rows:
        planes = [ctx.plane(node, 'Source'), ctx.plane(node, None)]
        if not all(is_colour(ctx, plane) for plane in planes):
            raise Refused(
                'NoiseOFX mask with planes %s (Source, output): %s'
                % (planes, node)
            )
        if ctx.v(node, 'maskInvert'):
            knobs['invert_mask'] = 'true'
            mask_rows.append('inverted')
    if mask_rows and ctx.v(node, 'inject'):
        # without a mask, neither writes anything into mask.a
        knobs['inject'] = 'true'
        mask_rows.append('inject: the mask is also written into mask.a')
    scale = scale_knob(ctx, node, 'transformScale', 'transformScaleUniform')
    knobs.update({
        'type': 'fBm' if ctx.opt(node, 'type') == 'fbm' else 'turbulence',
        'size': ctx.vec(node, 'noiseSize', 2),
        'zoffset': ctx.scalar(node, 'zoffset'),
        'octaves': ctx.scalar(node, 'octaves'),
        'nyquist': fmt(bool(ctx.v(node, 'nyquist'))),
        'lacunarity': ctx.scalar(node, 'lacunarity'),
        'gain': ctx.scalar(node, 'gain'),
        'gamma': ctx.scalar(node, 'gamma'),
        'translate': ctx.vec(node, 'transformTranslate', 2),
        'rotate': ctx.scalar(node, 'transformRotate'),
        'scale': scale,
        'skewX': ctx.scalar(node, 'transformSkewX'),
        'skewY': ctx.scalar(node, 'transformSkewY'),
        'skew_order': ctx.opt(node, 'transformSkewOrder'),
        'center': ctx.vec(node, 'transformCenter', 2),
        'invert_matrix': fmt(bool(ctx.v(node, 'invertMatrix'))),
        'xrotate': ctx.scalar(node, 'xrotate'),
        'yrotate': ctx.scalar(node, 'yrotate'),
    })
    colour = rgba4(ctx, node, 'color', 1.0)
    if colour is not None:
        knobs['color'] = colour
    ramp = ctx.opt(node, 'ramp')
    if ramp not in (None, 'none'):
        knobs.update({
            'ramp': ramp,
            'p1': ctx.vec(node, 'p1', 2),
            'color0': rgba4(ctx, node, 'color0', 0.0) or '0',
            'p0': ctx.vec(node, 'p0', 2),
        })
    period = tuple(int(ctx.v(node, 'period', d)) for d in range(3))
    rows = noise_rows(knobs, period, mask_rows)
    rows.append(
        'approximate (another gradient hash: the same statistics, not the same'
        ' pattern)'
    )
    # the reference's Noise applies its own mask input, input 1, even in the
    # free edition's terminal mode (measured on the reference host), so the
    # Mask is input 1, not emit()'s 'mask' input and its Keymix group
    return ('Noise', knobs, {0: 'Source', 1: 'Mask'}, rows)


GRAIN_CHANNELS = ('red', 'green', 'blue')


def conv_grain(ctx, node):
    """Converts GrainOFX (net.sf.openfx.GrainPlugin): the reference's Grain2.

    The knobs map one to one: seed; per channel (red, green, blue) its size
    (redSize to red_size...), its irregularity (redIrregularity to red_i...)
    and its intensity (redIntensity to red_m...); black, minimum, maskgrain
    (Apply Only Through Alpha, maskGrain) and maskinvert (maskInvert). The
    plug-in's sizes are canonical and the reference's in pixels, which its
    Noise nodes use without the pixel aspect ratio, so the width is divided by
    it and the height kept (CANONICAL_XY). The context carries no render or
    proxy scale: the sizes are those of render scale 1.
    The reference's presets knob is a menu of commands that set the other
    knobs, not a value: it is not written, and the plug-in's Presets (which
    also only sets the other parameters) is a row of the mapping table. The
    pattern differs (another gradient hash), so the conversion is
    approximate: the same statistics, not the same pixels.
    """
    knobs = {'seed': ctx.scalar(node, 'seed')}
    for c in GRAIN_CHANNELS:
        knobs['%s_size' % c] = ctx.vec(node, '%sSize' % c, 2)
    for c in GRAIN_CHANNELS:
        knobs['%s_i' % c] = ctx.scalar(node, '%sIrregularity' % c)
    for c in GRAIN_CHANNELS:
        knobs['%s_m' % c] = ctx.scalar(node, '%sIntensity' % c)
    knobs.update({
        'black': ctx.vec(node, 'black', 3),
        'minimum': ctx.vec(node, 'minimum', 3),
        'maskgrain': fmt(bool(ctx.v(node, 'maskGrain'))),
        'maskinvert': fmt(bool(ctx.v(node, 'maskInvert'))),
    })
    rows = [
        'seed %(seed)s, size %(red_size)s %(green_size)s %(blue_size)s (x in'
        ' pixels), irregularity %(red_i)s %(green_i)s %(blue_i)s, intensity'
        ' %(red_m)s %(green_m)s %(blue_m)s, black %(black)s, minimum'
        ' %(minimum)s, maskgrain %(maskgrain)s, maskinvert %(maskinvert)s'
        % knobs,
        'presets %s: not written (the reference\'s presets knob is a menu of'
        ' commands; the values it set are the knobs above)'
        % ctx.opt(node, 'presets'),
        'approximate (another gradient hash: the same statistics, not the same'
        ' pattern)',
    ]
    return ('Grain2', knobs, {0: 'Source'}, rows)


def conv_solid(ctx, node):
    """Converts a net.sf.openfx.Solid node (see the module docstring)."""
    c = [ctx.v(node, 'color', d) for d in range(3)]
    knobs = {
        'channels': 'rgba',
        'color': '{%s 1}' % ' '.join(map(fmt, c)),
        'format': '"%s"' % FORMAT_NAME,
    }
    return (
        'Constant',
        knobs,
        {},
        ['color %s, alpha 1 (an RGB Solid is opaque)' % c, 'exact'],
    )


def conv_switch(ctx, node):
    """Converts a net.sf.openfx.switchPlugin node (see the module docstring)."""
    # the input of index i, by its label (the host looks the inputs up by
    # label)
    labels = {i: lab for i, lab, _ in ctx.input_slots(node)}
    knobs = {'which': ctx.scalar(node, 'which')}
    return ('Switch', knobs, labels, ['which %s' % knobs['which'], 'exact'])


def knob_lines(knobs, indent=' '):
    """The .nk lines of the knobs, one per knob, in their order."""
    return ''.join('%s%s %s\n' % (indent, k, v) for k, v in knobs.items())


def node_text(name, cls, knobs, n_inputs, mask=False):
    """The .nk block of a node.

    With mask, its mask input follows the n_inputs others.
    """
    if cls == 'TiledRead':
        # the gizmo: one Read per tile, put in place and added to a black
        # transparent Constant of the output format, then converted from the
        # file's colourspace
        gk = knobs['_tiling'].knobs('@NK_DIR@/tiles')
        gk['in_colorspace'] = tcl_quote(knobs['colorspace'])
        if knobs.get('auto_alpha') == 'true':
            gk['auto_alpha'] = 'true'
        if knobs['_premult']:
            gk['premultiplied'] = 'true'
        gk['format'] = gk.pop('format')  # last, as in the gizmo's panel
        return 'TiledRead {\n inputs 0\n%s name %s\n}\n' % (
            knob_lines(gk),
            name,
        )
    if cls == 'GroupBody':
        return knobs['_g'].text(name)
    if cls == 'RawGroup':
        return 'Group {\n inputs %d\n name %s\n}\n%send_group\n' % (
            knobs['_n'],
            name,
            knobs['_text'],
        )
    if cls == 'ReadPremult':
        read = knobs['read']
        return (
            'Group {\n inputs 0\n name %s\n}\n'
            ' Read {\n  inputs 0\n%s  name %s_read\n }\n'
            ' Premult {\n  name %s_premult\n }\n'
            ' Output {\n  name Output1\n }\n'
            'end_group\n' % (name, knob_lines(read, '  '), name, name)
        )
    head = '%s {\n' % cls
    if mask:
        head += ' inputs %d+1\n' % n_inputs
    elif n_inputs == 0:
        head += ' inputs 0\n'
    elif n_inputs != 1:
        head += ' inputs %s\n' % n_inputs
    return head + knob_lines(knobs) + ' name %s\n}\n' % name


def masked_group_text(name, cls, knobs, n_in):
    """A group: the node without its mask, then a Keymix by the mask alpha."""
    inner = {
        k: v
        for k, v in knobs.items()
        if k not in ('maskChannelInput', 'invert_mask')
    }
    txt = 'Group {\n inputs %d\n name %s\n}\n' % (n_in + 1, name)
    for i in range(n_in + 1):
        txt += ' Input {\n  inputs 0\n%s  name %s_in%d\n }\n' % (
            '  number %d\n' % i if i else '',
            name,
            i,
        )
        txt += ' set N%s_in%d [stack 0]\n' % (name, i)
    for i in reversed(range(n_in)):
        txt += ' push $N%s_in%d\n' % (name, i)
    body = node_text(name + '_op', cls, inner, n_in)
    txt += ''.join(' ' + line + '\n' for line in body.splitlines())
    txt += ' set N%s_op [stack 0]\n' % name
    txt += ' push $N%s_in%d\n push $N%s_op\n push $N%s_in0\n' % (
        name,
        n_in,
        name,
        name,
    )
    invert = '  invertMask true\n' if knobs.get('invert_mask') == 'true' else ''
    txt += ' Keymix {\n  inputs 3\n  maskChannel %s\n%s  name %s_mask\n }\n' % (
        knobs.get('maskChannelInput', 'rgba.alpha'),
        invert,
        name,
    )
    return txt + ' Output {\n  name Output1\n }\nend_group\n'


def topo(nodes, deps):
    """The nodes in an order where each node comes after its inputs."""
    order, seen = [], set()

    def visit(n):
        if n in seen:
            return
        seen.add(n)
        for d in deps[n]:
            visit(d)
        order.append(n)

    for n in nodes:
        visit(n)
    return order


def convert(ctx, n):
    """The reference node of node n.

    It is made by its converter, wrapped for the planes it reads. A node
    without a converter, or whose converter refuses a value (Refused, a masked
    node whose mask the converter doesn't map included), is a placeholder(), so
    that the conversion goes on; any other error stops it.
    """
    converters = dict(CONVERTERS, **ctx.converters)
    plugin = ctx.plugin(n)
    if plugin not in converters:
        plugin = ctx.saved_plugin(n)
    if plugin not in converters:
        return placeholder(ctx, n, plugin)
    try:
        res = plane_wrap(ctx, n, converters[plugin](ctx, n))
        mask_lab = res[2].get('mask')
        # ctx.mask() too refuses a mask channel that the host can't map
        if (
            mask_lab
            and mask_lab in ctx.inputs(n)
            and 'maskChannelInput' not in res[1]
            and ctx.mask(n) is not None
        ):
            raise Refused('mask not converted: %s' % n)
    except Refused as e:
        # a refused value: the conversion goes on, and lists the reason
        return placeholder(ctx, n, plugin, str(e))
    return res


def placeholder(ctx, node, plugin, refused=None):
    """Converts a node without a conversion into a placeholder.

    The placeholder is a labelled NoOp on its first connected input.

    Args:
        ctx: the context.
        node: the node.
        plugin: its plug-in ID.
        refused: why its converter refused it (the ValueError's message), or
            None when the plug-in has no converter.
    """
    what = (
        'no conversion of %s' % plugin
        if refused is None
        else '%s refused (%s)' % (plugin, refused)
    )
    ctx.placeholders.append((node, plugin if refused is None else what))
    inputs = sorted((i, lab) for i, lab, src in ctx.input_slots(node) if src)
    knobs = {
        'tile_color': '0xff0000ff',
        'label': tcl_quote('PLACEHOLDER: %s' % what, always=True),
    }
    return (
        'NoOp',
        knobs,
        {0: inputs[0][1]} if inputs else {},
        [
            'PLACEHOLDER: %s; a NoOp passes its first input through'
            % (
                'the converter has no mapping for %s' % plugin
                if refused is None
                else 'the converter of %s refused it: %s' % (plugin, refused)
            ),
            'not converted',
        ],
    )


def plane_wrap(ctx, node, res):
    """The node on the host's input and output planes.

    The host reads input Source from the plane, and writes the output plane,
    that the context gives for the node.

    When either is not the colour plane, the node becomes a Group: an Expression
    copies the input plane into rgba (as the host reads it), the node runs, and
    when the output plane is a layer a Copy puts the result's rgb back into that
    layer of the input (its rgba unchanged).
    """
    cls, knobs, inmap, rows = res
    plugin = ctx.plugin(node)
    if plugin in PLANES_HANDLED or plugin in ctx.planes_handled:
        return res
    src, dst = ctx.plane(node, 'Source'), ctx.plane(node, None)
    if is_colour(ctx, src) and is_colour(ctx, dst):
        return res
    n_in = max([i for i in inmap if isinstance(i, int)] + [-1]) + 1
    g = GroupBody(n_in)
    ins = ['in%d' % i for i in range(n_in)]
    notes = []
    if not is_colour(ctx, src):
        exprs, note = plane_exprs(ctx, src)
        g.add('plane', 'Expression', expr_knobs(exprs), ['in0'])
        ins[0] = 'plane'
        notes.append(
            'input plane %s copied into rgba (Expression)%s'
            % (src, '; ' + note if note else '')
        )
    inner = {
        k: v
        for k, v in knobs.items()
        if k not in ('maskChannelInput', 'invert_mask')
    }
    g.add('op', cls, inner, ins)
    if not is_colour(ctx, dst):
        layer = ctx.layer(dst)
        chans = ctx.layers[layer]
        copy = {}
        for i, c in enumerate(chans[:4]):
            copy['from%d' % i] = 'rgba.' + ['red', 'green', 'blue', 'alpha'][i]
            copy['to%d' % i] = '%s.%s' % (layer, c)
        g.add('back', 'Copy', copy, ['in0', 'op'])
        notes.append(
            'output plane %s: the result is copied back into that layer of the'
            ' input (Copy), the input rgba passes through, as in the host under'
            ' test' % dst
        )
    mask = {
        k: v
        for k, v in knobs.items()
        if k in ('maskChannelInput', 'invert_mask')
    }
    rows = rows[:-1] + notes + rows[-1:]
    knobs = dict({'_g': g}, **mask)
    return ('GroupBody', knobs, inmap, rows)


def emit(ctx, nodes, prefix=''):
    """The .nk text of the nodes, and their conversions.

    The nodes are those of one context: the project, or a group.
    """
    for n in nodes:
        if not _NODE_NAME.fullmatch(n):
            raise ValueError('not a reference-host node name: %r' % n)
    conv = {n: convert(ctx, n) for n in nodes}
    deps, wired = {}, {}
    for n in nodes:
        cls, knobs, inmap, rows = conv[n]
        ins = ctx.inputs(n)
        lab2idx = {lab: i for i, lab in inmap.items()}
        w = {}
        for lab, src in ins.items():
            if lab2idx.get(lab) == 'mask' and ctx.mask(n) is None:
                rows.insert(0, 'mask input %s not used (the mask is off)' % src)
                continue
            if lab not in lab2idx:
                rows.insert(
                    0,
                    'input %s (%s) not connected in the reference' % (lab, src),
                )
                continue
            w[lab2idx[lab]] = src
        wired[n] = w
        deps[n] = [d for d in w.values() if d in conv]
    order = topo(nodes, deps)
    out = []
    for n in order:
        cls, knobs, inmap, rows = conv[n]
        w = dict(wired[n])
        mask = w.pop('mask', None)
        n_in = (max(w) + 1) if w else 0
        if mask:
            # a mask is an extra input after the regular ones ("inputs N+1"),
            # pushed first
            n_in = max(n_in, 2 if cls == 'Merge2' else 1)
            out.append('push $N%s%s\n' % (prefix, mask))
        for i in reversed(range(n_in)):
            out.append(
                'push $N%s%s\n' % (prefix, w[i]) if i in w else 'push 0\n'
            )
        if mask and (ctx.non_commercial or cls in PSEUDO_CLASSES):
            out.append(masked_group_text(n, cls, knobs, n_in))
            why = (
                'the non-commercial reference host ignores the mask input of a'
                ' node in terminal mode'
                if ctx.non_commercial
                else 'a group has no mask input'
            )
            rows.insert(
                -1,
                'masked: %s, so the node is a group of the same node without'
                ' its mask and a Keymix (B = input %s, A = the node, mask ='
                ' channel %s of the mask input), which is what the plug-in does'
                ' (B + (result - B) * mix * mask)'
                % (
                    why,
                    'B' if cls == 'Merge2' else 'Source',
                    knobs.get('maskChannelInput', 'rgba.alpha'),
                ),
            )
        elif mask:
            out.append(node_text(n, cls, knobs, n_in, mask=True))
            rows.insert(
                -1,
                'masked: the mask input is connected, mask channel %s'
                % knobs.get('maskChannelInput', 'rgba.alpha'),
            )
        else:
            out.append(node_text(n, cls, knobs, n_in))
        out.append('set N%s%s [stack 0]\n' % (prefix, n))
    return ''.join(out), conv, order


# The readable names of the pseudo-classes in the mapping table
PSEUDO_NAMES = {
    'ReadPremult': 'Group (Read + Premult)',
    'TiledRead': 'TiledRead gizmo (Read tiles + Transform + Merge)',
    'GroupBody': 'Group',
    'RawGroup': 'Group',
}


def mapping_table(ctx, conv, order, node_column='node'):
    """The mapping table (Markdown) of the nodes that emit() converted.

    One row per node: the node, its plug-in ID, the reference node, the
    parameter mapping, its exactness and a {diff:NODE} placeholder, which
    refhost_diff.py replaces with the measured difference.

    Args:
        ctx: the context of emit().
        conv: emit()'s conversions, {node: (class, knobs, inputs, rows)}.
        order: emit()'s order of the nodes.
        node_column: the header of the first column.
    """
    lines = [
        '| %s | plug-in | reference node | parameter mapping |'
        ' exact/approximate | per-node difference |\n' % node_column,
        '|---|---|---|---|---|---|\n',
    ]
    for n in order:
        cls, _knobs, _inmap, rows = conv[n]
        mapping = '; '.join(rows[:-1]).replace('|', '\\|')
        ref = PSEUDO_NAMES.get(cls, cls)
        lines.append(
            '| %s | %s | %s | %s | %s | {diff:%s} |\n'
            % (n, ctx.plugin(n), ref, mapping, rows[-1], n)
        )
    return ''.join(lines)


# Node graph layout. Both graphs have y pointing down; the host's positions are
# the top-left corners of its nodes, the reference's of its tiles (default
# 80x18, a Dot 12x12): every node keeps its centre, scaled by the ratio of the
# default widths (the host gives its own), so the graph has the same shape.
TILE_SIZE = {'Dot': (12, 12)}


DEFAULT_TILE_SIZE = (80, 18)


COLUMN_STEP = (
    60  # vertical spacing of the nodes the converter adds inside its groups
)


def layout_scale(node_width):
    """The scale from host positions whose default node is node_width wide."""
    return float(DEFAULT_TILE_SIZE[0]) / node_width


def tile_pos(gui, cls, scale):
    """The reference position of a node of class cls at host position gui."""
    tw, th = TILE_SIZE.get(cls, DEFAULT_TILE_SIZE)
    return (
        int(round(scale * (gui['x'] + gui['w'] / 2.0) - tw / 2.0)),
        int(round(scale * (gui['y'] + gui['h'] / 2.0) - th / 2.0)),
    )


def backdrop_text(name, gui, node_width):
    """A reference backdrop: the name, colour, place and size of the host's."""
    scale = layout_scale(node_width)
    rgb = [max(0, min(255, int(round(c * 255)))) for c in gui['color']]
    return (
        'BackdropNode {\n inputs 0\n name %s\n label %s\n tile_color'
        ' 0x%02x%02x%02xff\n xpos %d\n ypos %d\n bdwidth %d\n bdheight %d\n}\n'
        % (
            name,
            name,
            rgb[0],
            rgb[1],
            rgb[2],
            int(round(scale * gui['x'])),
            int(round(scale * gui['y'])),
            int(round(scale * gui['w'])),
            int(round(scale * gui['h'])),
        )
    )


def layout(text, positions, child_positions, node_width):
    """Gives every node block of the .nk text an xpos and a ypos.

    A node with a counterpart in the host's graph (at the top level, or inside a
    group of the host, from the group's own positions) gets its place; the nodes
    a converter group adds (planes, masks, tiles, crops) are stacked in a column
    inside that group, which is itself placed where the host's node is.
    """
    scale = layout_scale(node_width)
    top = positions
    stack = [{'pos': top, 'k': 0}]
    out, block, cls = [], None, None
    for line in text.splitlines(True):
        if block is None:
            m = re.match(r'^(\s*)([A-Za-z0-9_]+) \{$', line.rstrip('\n'))
            if m:
                block, cls = [line], m.group(2)
                continue
            if line.strip() == 'end_group':
                stack.pop()
            out.append(line)
            continue
        block.append(line)
        if line.strip() != '}':
            continue
        names = [
            b.split(None, 1)[1].strip()
            for b in block
            if b.strip().startswith('name ')
        ]
        name = names[0] if names else ''
        ctx = stack[-1]
        if cls != 'Root' and not any(
            b.strip().startswith('xpos ') for b in block
        ):
            gui = ctx['pos'].get(name) if ctx['pos'] else None
            if gui:
                x, y = tile_pos(gui, cls, scale)
            else:
                x, y = 0, COLUMN_STEP * ctx['k']
                ctx['k'] += 1
            indent = re.match(r'^(\s*)', block[0]).group(1) + ' '
            block.insert(
                len(block) - 1,
                '%sxpos %d\n%sypos %d\n' % (indent, x, indent, y),
            )
        out.extend(block)
        if cls == 'Group':
            child = child_positions.get(name) if ctx['pos'] is top else None
            stack.append({'pos': child, 'k': 0})
        block = None
    return ''.join(out)


# the OFX plug-ins that read their input planes themselves (the others go
# through plane_wrap)
PLANES_HANDLED = ('net.sf.openfx.MergePlugin', 'net.sf.openfx.ShufflePlugin')


CONVERTERS = {
    'net.sf.openfx.MergePlugin': conv_merge,
    'net.sf.openfx.GradePlugin': conv_grade,
    'net.sf.openfx.ColorCorrectPlugin': conv_colorcorrect,
    'net.sf.cimg.CImgBlur': conv_blur,
    'net.sf.cimg.CImgDilate': conv_dilate,
    'net.sf.cimg.CImgNoise': conv_noise,
    'net.sf.openfx.TransformPlugin': conv_transform,
    'net.sf.openfx.CornerPinPlugin': conv_cornerpin,
    'net.sf.openfx.CropPlugin': conv_crop,
    'net.sf.openfx.Ramp': conv_ramp,
    'net.sf.openfx.Radial': conv_radial,
    'net.sf.openfx.ConstantPlugin': conv_constant,
    'net.sf.openfx.ShufflePlugin': conv_shuffle,
    'net.sf.openfx.Premult': conv_premult,
    'net.sf.openfx.Invert': conv_invert,
    'fr.inria.openfx.OCIOLookTransform': conv_ocio_look,
    'net.sf.openfx.ColorLookupPlugin': conv_colorlookup,
    'net.sf.openfx.TrackerPM': conv_tracker,
    'net.sf.openfx.HSVToolPlugin': conv_hsvtool,
    'net.sf.openfx.Clamp': conv_clamp,
    'net.sf.openfx.MultiplyPlugin': conv_multiply,
    'net.sf.openfx.GodRays': conv_godrays,
    'net.sf.openfx.LensDistortion': conv_lensdistortion,
    'net.sf.openfx.SeNoise': conv_senoise,
    'net.sf.openfx.NoisePlugin': conv_noiseofx,
    'net.sf.openfx.GrainPlugin': conv_grain,
    'net.sf.openfx.Solid': conv_solid,
    'net.sf.openfx.switchPlugin': conv_switch,
}
