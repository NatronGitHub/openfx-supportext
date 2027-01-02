# Functional tests: the contracts of supportext_add_sources() that the plug-in
# repositories rely on (the header of cmake/SupportExt.cmake: components and their
# dependencies, argument order, linking, calls from other directories), compile and
# link checks of SupportExt's header APIs, and test programs that run SupportExt code on
# the fake host of common/MockHost.h (functional_<name>_build builds one, functional_<name>
# runs it). Target and test names start with functional_.
# Several cases were first written for a bug of the helper's first version, fixed in #46.

# SupportExt with add_subdirectory, as the plug-in repositories do; the helper is then
# called from this directory, the parent of SupportExt's
add_subdirectory("${SX_SUPPORTEXT_DIR}" supportext)

# 1. A call from the parent of add_subdirectory(SupportExt) (it failed with "unknown
#    component THREADS", #46), with the components of a plug-in bundle that uses the
#    transforms, generators and overlays; helpers.cpp instantiates the helpers shared
#    with openfx-misc (#238, #239, #231) and a processor built as GodRays' (#305), and
#    position.cpp the header-only overlays, in one binary with those components.
sx_test_module(functional_parent helpers.cpp position.cpp)
supportext_add_sources(functional_parent COMPONENTS POSITION_INTERACT THREADS TRANSFORM3X3
                       TRANSFORM_INTERACT GENERATOR RAMP TRACKING)
# 2. Calling it again adds no source or link twice (#46).
get_property(_sources_before TARGET functional_parent PROPERTY SOURCES)
get_property(_libs_before TARGET functional_parent PROPERTY LINK_LIBRARIES)
supportext_add_sources(functional_parent COMPONENTS THREADS POSITION_INTERACT)
get_property(_sources_after TARGET functional_parent PROPERTY SOURCES)
get_property(_libs_after TARGET functional_parent PROPERTY LINK_LIBRARIES)
if(NOT _sources_after STREQUAL _sources_before OR NOT _libs_after STREQUAL _libs_before)
  message(FATAL_ERROR "a second supportext_add_sources() call added sources or links again")
endif()

# 3. Components, options and dependencies: each case is a module functional_<name> built
#    from <sources> (in this directory or common/), with one supportext_add_sources() call
#    per comma-separated argument list; the module must link and record the <expected>
#    components (SUPPORTEXT_COMPONENTS).
#    - position_interact_brings_text: the header-only overlays need TEXT (through OVERLAY,
#      as ofxsOverlayDraw.h's bitmapString calls TextRenderer), and no other component
#      pulls it in here (#46); position.cpp instantiates PositionInteract, a
#      PointsInteract subclass and both V2 overlay descriptors (#228, #223).
#    - rectangle_interact_brings_text, transform_interact_brings_text: RECTANGLE_INTERACT and
#      TRANSFORM_INTERACT alone bring TEXT (through OVERLAY): their headers include
#      ofxsOverlayDraw.h, and rectangle_text.cpp and transform_text.cpp call its bitmapString,
#      which calls TextRenderer, as a plug-in drawing text in its overlay does.
#      transform_interact_brings_text is built with -O3, where GCC emits inline code of the
#      component's sources that clang never emits. In openfx-misc#453, such code (the inline
#      PointsInteract code, as ofxsTransformInteract.cpp included ofxsPositionInteract.h) called
#      TEXT, which TRANSFORM_INTERACT didn't bring; transform_text.cpp now needs TEXT at every
#      level, and the -O3 build fails to link if such code calls any other component.
#    - ramp_brings_overlay, tracking_brings_overlay: RAMP and TRACKING alone record OVERLAY
#      (and TEXT): their headers include ofxsOverlayDraw.h too.
#    - all_with_opengl: ALL is every component and OPENGL (glad, EGL on Linux, dl) (#46).
#    - options_inside_components: OPENGL and EGL inside COMPONENTS don't end the list:
#      TEXT and FILEOPEN after them are still added (#46, openfx-io#102).
#    - option_before_components_two_calls: an option before COMPONENTS, then a second
#      call that adds new components and repeats one already added (EGL, through OPENGL)
#      (#46).
#    - openmp: ofxsOpenMP.cpp (a no-op without OpenMP) is added (#222), with PIN_LIBRARY, which it calls.
#    - gpu_plugin: GPU, which ALL leaves out, alone in a plug-in, whose unload is checked
#      below (section 8): on macOS, its Metal backend must leave no Objective-C metadata,
#      which can keep an image loaded (dyld never unloads a dylib that has it;
#      functional_gpu_no_objc checks the sections too).
#    - ogl_render_plugin: OGL_RENDER, which ALL leaves out too, in a plug-in, with the same checks of its unload
#      (functional_ogl_render_no_objc); THREADS brings in the OFX entry points, which it doesn't call.
#    <name>|<sources>|<calls>|<expected>
set(_cases
  "position_interact_brings_text|position.cpp|COMPONENTS POSITION_INTERACT|POSITION_INTERACT OVERLAY TEXT"
  "rectangle_interact_brings_text|rectangle_text.cpp|COMPONENTS RECTANGLE_INTERACT|RECTANGLE_INTERACT OVERLAY TEXT"
  "transform_interact_brings_text|transform_text.cpp|COMPONENTS TRANSFORM_INTERACT|TRANSFORM_INTERACT OVERLAY TEXT"
  "ramp_brings_overlay|component_only.cpp|COMPONENTS RAMP|RAMP OVERLAY TEXT"
  "tracking_brings_overlay|component_only.cpp|COMPONENTS TRACKING|TRACKING OVERLAY TEXT"
  "all_with_opengl|opengl.cpp|ALL|THREADS FILEOPEN LUT MULTIPLANE SHUTTER TRANSFORM3X3 TEXT OVERLAY POSITION_INTERACT TRANSFORM_INTERACT RECTANGLE_INTERACT GENERATOR RAMP TRACKING OGL_FUNCTIONS EGL PIN_LIBRARY OPENMP GRAINFIT OPENGL GLAD"
  "options_inside_components|opengl.cpp text.cpp|COMPONENTS THREADS OPENGL EGL TEXT FILEOPEN|THREADS OPENGL EGL TEXT FILEOPEN GLAD"
  "option_before_components_two_calls|opengl.cpp|OPENGL COMPONENTS LUT,COMPONENTS MULTIPLANE EGL|OPENGL GLAD EGL LUT MULTIPLANE"
  "openmp|openmp.cpp|COMPONENTS OPENMP|OPENMP PIN_LIBRARY"
  "ogl_render_plugin|component_only.cpp|COMPONENTS THREADS OGL_RENDER|OGL_RENDER"
  "gpu_plugin|component_only.cpp|COMPONENTS GPU|GPU")
foreach(_case IN LISTS _cases)
  string(REPLACE "|" ";" _fields "${_case}")
  list(GET _fields 0 _name)
  list(GET _fields 1 _srcnames)
  list(GET _fields 2 _calls)
  list(GET _fields 3 _expected)
  set(_sources "")
  string(REPLACE " " ";" _srcnames "${_srcnames}")
  foreach(_s IN LISTS _srcnames)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_s}")
      list(APPEND _sources "${CMAKE_CURRENT_SOURCE_DIR}/${_s}")
    else()
      list(APPEND _sources "${SX_COMMON_DIR}/${_s}")
    endif()
  endforeach()
  sx_test_module(functional_${_name} ${_sources})
  string(REPLACE "," ";" _calls "${_calls}")
  foreach(_call IN LISTS _calls)
    string(REPLACE " " ";" _args "${_call}")
    supportext_add_sources(functional_${_name} ${_args})
  endforeach()
  string(REPLACE " " ";" _expected "${_expected}")
  sx_expect_components(functional_${_name} ${_expected})
endforeach()
if(NOT MSVC)
  target_compile_options(functional_transform_interact_brings_text PRIVATE -O3)
endif()

# 4. A STATIC library with TEXT, linked into a MODULE: its links (OpenGL) must reach the
#    module's link, as $<LINK_ONLY:...> (#46). uses_static.cpp calls the library, so that
#    its archive members are pulled in.
add_library(functional_static STATIC "${SX_COMMON_DIR}/text.cpp")
set_target_properties(functional_static PROPERTIES POSITION_INDEPENDENT_CODE ON)
ofx_target_optflag(functional_static)
sx_test_warnings(functional_static)
supportext_add_sources(functional_static COMPONENTS TEXT)
sx_test_module(functional_uses_static uses_static.cpp)
target_link_libraries(functional_uses_static PRIVATE functional_static)

# 4b. The objects of TRANSFORM3X3, compiled once by supportext_object_library() as functional_objects_a's own sources
#     are, and linked into functional_objects_a and functional_objects_b (OBJECTS before and after COMPONENTS), which
#     call the component (objects.cpp): both link without undefined symbols, record TRANSFORM3X3, SHUTTER and GPU_DECISION, and
#     compile none of their sources; the object library gets functional_objects_a's compile definitions, also one set
#     after the call, and its position-independent code.
sx_test_module(functional_objects_a objects.cpp)
supportext_object_library(functional_objects LIKE functional_objects_a COMPONENTS TRANSFORM3X3)
supportext_add_sources(functional_objects_a OBJECTS functional_objects COMPONENTS THREADS TRANSFORM3X3)
target_compile_definitions(functional_objects_a PRIVATE SX_OBJECTS_LIKE=1)
sx_test_module(functional_objects_b objects.cpp)
supportext_add_sources(functional_objects_b COMPONENTS TRANSFORM3X3 OBJECTS functional_objects)
foreach(_t functional_objects_a functional_objects_b)
  sx_expect_components(${_t} TRANSFORM3X3 SHUTTER GPU_DECISION)
  get_property(_sources TARGET ${_t} PROPERTY SOURCES)
  if(_sources MATCHES "ofxsTransform3x3|ofxsShutter|ofxsGPUDecision")
    message(FATAL_ERROR "${_t} compiles the sources of functional_objects: ${_sources}")
  endif()
endforeach()
sx_expect_components(functional_objects TRANSFORM3X3 SHUTTER GPU_DECISION)
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/functional_objects_definitions.txt"
     CONTENT "$<TARGET_PROPERTY:functional_objects,COMPILE_DEFINITIONS>")
add_test(NAME functional_objects_definitions
         COMMAND "${CMAKE_COMMAND}" "-DFILE=${CMAKE_CURRENT_BINARY_DIR}/functional_objects_definitions.txt"
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/objects_definitions.cmake")
get_property(_pic TARGET functional_objects PROPERTY POSITION_INDEPENDENT_CODE)
if(NOT _pic)
  message(FATAL_ERROR "functional_objects: no position-independent code")
endif()
# 4c. The same objects in two programs run by ctest (objects_gpu.cpp): functional_objects_gpu with TRANSFORM3X3_GPU
#     of its own, whose GPU render the shared ofxsTransform3x3.cpp reaches, and functional_objects_cpu without it,
#     which has none
sx_test_program(functional_objects_gpu objects_gpu.cpp)
supportext_add_sources(functional_objects_gpu OBJECTS functional_objects COMPONENTS THREADS TRANSFORM3X3 TRANSFORM3X3_GPU)
target_compile_definitions(functional_objects_gpu PRIVATE SX_OBJECTS_GPU=1)
sx_expect_components(functional_objects_gpu TRANSFORM3X3 TRANSFORM3X3_GPU GPU)
sx_test_program(functional_objects_cpu objects_gpu.cpp)
supportext_add_sources(functional_objects_cpu OBJECTS functional_objects COMPONENTS THREADS TRANSFORM3X3)
foreach(_t functional_objects_gpu functional_objects_cpu)
  get_property(_sources TARGET ${_t} PROPERTY SOURCES)
  if(_sources MATCHES "ofxsTransform3x3(\\.cpp|Describe|Render)")
    message(FATAL_ERROR "${_t} compiles the sources of functional_objects: ${_sources}")
  endif()
endforeach()

# 5. The helper include()d from two sibling directories, as with several SupportExt copies
#    in one tree (failed with "unknown component", #46).
add_subdirectory(sibling_a)
add_subdirectory(sibling_b)

# 6. A target defined here, the helper called from a subdirectory: the imported targets it
#    links (OpenGL::GL) must be visible from here (#46).
sx_test_module(functional_otherdir "${SX_COMMON_DIR}/text.cpp")
add_subdirectory(otherdir)

# 7. Test programs run by ctest, on the fake host of common/MockHost.h (each source file says
#    what it checks and why):
#    - overlay_pen: the param writes of the overlays' pen logic (click, pressure-only and
#      sub-pixel motions, drags, a tablet's second penDown, the rotation bar) (#274), and a V1 draw
#      without an OpenGL context, which draws nothing (#325), the Ramp overlay with an unknown Type (#327), and the
#      host's keyboard modifiers, in the inArgs or from the key actions alone (OFX 1.4 hosts); also built as
#      functional_overlay_pen_sanitize;
#    - points_draw: the OpenGL calls (a recorder: the program defines the gl* functions) and the
#      DrawSuite calls (a fake DrawSuite) of PointsInteract's draws, against golden logs, and
#      its styled points (pointStyle()), and TransformInteract's motion path (DrawSuite only);
#    - prefilter_roi: the Downscale Filtering Exact RoI bound and the clamp of the taps the host
#      didn't fetch (#281), the two-pass render of the scale-only and 90-degree transforms (within a
#      few ulp of the per-pixel one, with the filter's taps and with Feline's), Feline's RoI reach, Exact's
#      widths beyond 16 (a scale by 1/40 gets its full width), the taps inside the bounds (the source pixels
#      themselves, with or without Black Outside), and the snap of the rotations by
#      multiples of 90 degrees built from cos and sin to the exact matrices (#291).
#      ofxsFilter.h is header-only: no component, only the Support library. prefilter_roi_contract
#      is the same program built with -O2 and floating-point contraction (#290, see below);
#    - prefilter_feline: Downscale Filtering's Feline (#292) computes its definition (within 1e-6, also
#      rendered lazily for the affine transforms), is the chosen filter where nothing is scaled down, is
#      continuous (its probe count, its aligned and unaligned computations), and is at most 1.15 times
#      the best Exact's RMS from a brute-force EWA for unaligned footprints. Header-only, as prefilter_roi, and
#      built with -O2 (see sx_test_optimise below);
#    - prefilter_rows: Downscale Filtering's Rows computes its definition (within 1e-6), its table (Mitchell
#      with B = C = 1/3, the sinc-based filters corrected), sends a tie to the lower entry, reads no pixel
#      beyond the reach of the RoI action, and widens its filters beyond 16 as the reference does. Header-only,
#      as prefilter_roi;
#    - rows_reference: Rows renders as the reference host's Transform on its renders of ramps and one white pixel
#      (rows_reference.inc: translations, scales, skews, rotations, every filter, the edges of pictures scaled down,
#      also rotated, and the pixel aspect ratio 16/15), through transform3x3InterpolateRow, within 1e-5; the column of
#      the scale scenes whose taps are on a tie in exact arithmetic and a few ulps off it in double included; the
#      Mitchell scenes (the reference's B = C = 0.33) and the edges that the reference cuts are strict expected
#      failures at 1e-5, each with a twin bound per scene (see rows_reference.cpp); Rows (compat) renders every scene
#      within 1e-5;
#    - rows_compat: Rows (compat) renders as the reference host's Transform and CornerPin2D, and openfx-misc's Card3D
#      on it, defects included, on its 32-bit float renders (rows_compat.inc), per pixel and through the row buffer, within 1e-5; the scenes it
#      does not reproduce are strict expected failures at 1e-5, each with a twin bound (see rows_compat.cpp); its
#      infinite, NaN and large samples (rows_compat_inf.inc), the samples of weight 0 that the reference reads
#      included, the same NaN or infinity as the reference or within 1e-5, at every pixel; and the rules of its defects
#      on their own;
#    - rows_buffer: Rows' row buffer (OfxsFilterRowsRow) renders as Rows per pixel, through
#      transform3x3InterpolateRow: within a few float ulps for affine transforms (the column sums come first), within
#      the rounding of the row's line in perspective, in tiles as in whole rows, and with threads as without;
#    - transform3x3_clamp: Clamp's eFilterClampNegative renders as the reference host's Transform's Clamp (#367), on
#      its renders of steps with negative values and values above 1 (transform3x3_clamp_parity.h, written by
#      tests/cmake/tools/clamp_parity_header.py), with Rows within 1e-6 at every pixel, and the other options as
#      their render without Clamp set to 0 where negative, through transform3x3InterpolateRow; and Deringing, the
#      range clamp per pass, against a reference that clamps each pass to the range of what it read (Exact and Rows,
#      with and without Clamp), Exact's axis-aligned two-pass render bit for bit, NaN kept, as the released Clamp
#      where that is already separable, and the difference between its two orders of passes on a diagonal edge
#      (printed);
#    - transform3x3_roi: the Downscale Filtering choice (#312), and the source RoI of Transform3x3Plugin's
#      RoI action with it (render scale, PAR, fields, Feline's reach, the canTransform rule) (#288, #292), and the opt-in
#      Extend Edges (the RoD with and without it, with Black Outside and at the identity, its enabled state and
#      describe, openfx-misc#534, and its render: the source's edge pixels repeat, also in tiles from the RoI and with
#      motion blur), and the edge handling of folded transforms (what
#      getTransform reports, and the render of a folded edge value, #350), and the draft getTransform of directional
#      blur at its Amount, and its fold with a rotation (#364), and motion blur over a shutter that doesn't contain the
#      current time, with a transform that is the identity only at that time (its render, isIdentity, RoI and RoD,
#      #419), and the GPU decision (Rows (compat) turns a declared GPU API off, and its GPU render fails before any
#      work, doc/gpu-filters.md Section 9), and purgeCaches (the GPU layer's purge on an instance that declared a GPU
#      API only); also built as functional_transform3x3_roi_sanitize, see below;
#    - generator_choices: GeneratorPlugin's RoD and clip preferences with Extent and Output Components values
#      that are not options (#327), and its From Source checkbox, which disables Frame Range and keeps it at the
#      Source's range, 1-1 without one, its time domain included, in the general and generator contexts (#425),
#      and the output PAR, set only on a host that supports multiple clip PARs, and the format with the output's PAR;
#      also built as functional_generator_choices_sanitize;
#    - matrix_rotation: ofxsMatrix2D.h's rotations are exact at the multiples of 90 degrees, also about
#      a centre as Transform builds them, translation included, and unchanged within a few ulp at every
#      other angle, as a released plug-in renders them (#296). Also built as functional_matrix_rotation_contract,
#      with the same options as prefilter_roi_contract, since the compiler's merging of sin and cos into
#      one sincos call is what could change the output;
#    - filter_dispatch: ofxsFilterDispatch() selects the filter and Clamp of the plug-ins' former
#      switches, for both filter sets (#303), ofxsFilterSincAxis() gives the closed-form sinc
#      weights and the clamped taps, ofxsFilterBCWeights() the (B, C) cubic filters' kernel with its exact
#      zeros, and the weights computed faster than from their formula (#427) are
#      within 1e-15 of it, with its exact zeros; Feline's discrete Gaussian is a sampled Gaussian of the
#      requested variance, which attenuates the frequencies of a downscale as the continuous one (#458).
#      Header-only, as prefilter_roi;
#    - choice_to_enum: ofxsChoiceToEnum() converts a Choice value to an enum only if it is one of its options,
#      and returns no value otherwise (#327); ofxsChoiceToEnumForRender() and ofxsRenderFailsUnless() fail the
#      render with a persistent message on an unknown value, and clear it on a known one (#348). Header-only;
#    - time_domain_union: ofxsTimeDomainUnionOfConnectedClips() gives the union of the connected clips' frame
#      ranges, unrounded, skips unconnected and null clips and NaN or empty ranges, is infinite on a side when a
#      counted clip is, and returns false (range unchanged) when no clip counts; ofxsFrameIsInfiniteMin/Max() tell
#      the infinite flags (Natron#3010). Header-only;
#    - coords_par: Coords::parOrOne() and formatToCanonical() give what the plug-ins' copies compute (bit for
#      bit, or within 2 ulp inside where that would round to one pixel more), a format's own pixels back through
#      toPixelEnclosing for every width up to 8192 at seven PARs and three offsets, and 1 for a PAR that is not > 0. Header-only, as
#      prefilter_roi;
#    - noise: ofxsNoise.h's hash and gradient noise give their recorded values, the 1D and 2D gradients have the
#      reference's distributions, the noise is within its bounds, continuous, not periodic along z (at 16 or
#      32), and 0 at the lattice points, a NoisePeriod repeats it bit for bit (on exact grid points) along its
#      axis only (fbm and turbulence with an integer lacunarity), a period along z that is a multiple of 16 (32
#      in 4D) gives the former periodic lattice (its recorded values and its statistics) and any other one the
#      hashed lattice, fbm and turbulence with 1 octave are the noise and its absolute value, they are never
#      NaN with a huge or NaN gain, and nyquistOctaves stops after the first octave at or past the Nyquist
#      limit. Header-only, as prefilter_roi;
#    - noise_plane: ofxsNoise.h's noisePlane() gives the rotated noise plane of NoiseOFX's and SeGrain 2's
#      former formulas within 4 ulp, plus, for SeGrain 2, a bound for its sine and cosine at the quarter turns,
#      over random matrices and angles (prints the largest difference against each); NoisePlane's
#      point() and cellsPerPixel() give NoiseOFX's values; no rotation keeps the columns bit for bit, the last row
#      of m is ignored, the quarter turns map the axes exactly, and the rotation keeps the lengths and angles.
#      Header-only, as prefilter_roi;
#    - sector_star: ofxsSectorStar.h's exact box means over footprints (squares, parallelograms, the centre,
#      across the inner and outer circles, the binary star, perspective boxes) within 2e-11 of a brute-force
#      polar quadrature (prints the largest difference per family; an argument sets the random footprints
#      per family, 6 by default), up to 100000 cycles, its worst tensor-rule footprints and footprints near
#      a vanishing line, the closed form's asymptotic series against a quadrature,
#      and its exact properties (the levels, quarters, rotation as a phase, affine and perspective
#      homographies, a zero-area box, the NaN of a broken precondition). Header-only, needs no OFX header;
#      functional_sector_star_twin checks tools/sectorstar.py against it;
#    - lut_exact: ofxsLut.h's unclamped sRGB functions, hueOf and the exact BT.709 Y'PbPr matrix give the
#      standards' values, and the clamped sRGB functions are unchanged;
#    - lut_nonfinite: the colour conversions of ofxsLut.h (HSV, HSL, HSI, Y'CbCr, Y'PbPr, Y'UV, XYZ, Lab, the
#      luminances) and their inverses make no NaN from infinite channels, give the documented limits (the hue of the
#      infinite channels' direction, opposite infinities that cancel, inf * 0 = 0, an infinite grey without colour
#      differences) and the right HSI of finite colours whose sums overflow, don't assert on NaN inputs, and their
#      finite round trips are within 4 ulp (8 for HSV and HSL);
#    - file_open: read_file_utf8() (FILEOPEN) reads a file with a UTF-8 name byte for byte, an empty file as empty,
#      and a missing one as false, a read error as false, and closes its file (#348);
#    - format_resolution: getFormatResolution() gives each format's label's size and PAR, and only for a Format
#      value that is an option, and setFormatSizeAndPar() writes the PAR and the size of an option only (#348);
#    - multiview_views: hostHasViews() and clampView() (ofxsMultiView.h) on a fake host with the multiview plane
#      suite, the Vegas stereoscopic suite or neither; the view params' describe and fetch on a host with views
#      or not, and view params or not (#348);
#    - premult_reference: the (un)premult rule ePremultRuleReference (ofxsMaskMix.h), the reference host's, at
#      every row of its edge table (alpha <= 0, in (0, 1), >= 1, +-inf, NaN, with and without Invert, float, 8-bit
#      and 16-bit), in ofxsUnPremult, ofxsPremult, the pixel functions and the premult copiers, and its measured
#      values, at subnormal alphas too; and that the default, ePremultRuleLegacy, gives the former results (#414);
#    - premult_changed: ofxsPremultDescribeParamChanged() describes the hidden param that records a user change of
#      (Un)premult, which ofxsPremultUpdateFromSourceClip() follows (#348), and ofxsPremultUpdateProcessAEnabled()
#      greys out A while (Un)premult is on with ePremultRuleReference, where ofxsPremultAlphaLeftOut() is true (#414);
#    - shared_helpers: the helpers that moved from openfx-misc (#475): Color::rec709Luminance (ofxsLut.h) is its
#      formula in double, bit for bit; mul0 (ofxsNonFinite.h) is 0 when a factor is 0, whatever the other; and
#      the components helpers of ofxsMerging.h convert a pixel to the Output's components, ask for a connected
#      clip's own RGBA, RGB or Alpha, and tell when an input's components differ from the Output's;
#      ofxsFrameRangeToInts (ofxsAnalysisScope.h) gives the whole frames of a range, clamped to the int range;
#      the curve colours of ofxsParamHelpers.h are those of the plug-ins; ofxsClipPreferences.h's Output follows
#      the shown clip while an analysis input keeps its own depth, as the spec allows in each context and host;
#      and ofxsForRows (ofxsForRows.h) covers the rows once, at most one range per thread and per row;
#    - filter_ties: ofxsNearestPixel() takes a source position within 1e-9 pixel of an edge as on the edge, and
#      Impulse and Box give the exact source pixel of a 90-degree rotation at PAR 16/15 (openfx-misc#492).
#      Header-only, as prefilter_roi;
#    - mock_host: the fake host's N setters give a property exactly the values given (a Choice's options
#      shrink with resetOptions);
#    - multiplane: MultiPlaneEffect's getClipPreferences sets the Output clip from the output plane selector,
#      in the general context only, and never remaps the selector's source clip (#246); its getPlaneNeeded
#      gives the constant 0 for every channel of a disconnected clip, whatever components the host reports
#      for it (#326); Color.R, G and B of an Alpha-only clip are 0 (#245), except Color.R with
#      setAlphaOnlyRedIsAlpha, which is the alpha as in Natron 2.5.0, for a connected clip only (#465); a
#      channel menu lists the planes created on the effect only if it asks for them, and can have a None
#      option (#372); getPlaneNeeded reads the selector and "All planes" at the time it is given (#474); a menu
#      with keepMissingOption keeps its selected option, last, when its clips lose it, and getPlaneNeeded fails for
#      it (in a channel menu of a disconnected clip, the constant 0), the describe helpers' and the fetch options'
#      keepsMissingOption arguments set it, and getClipComponentsWithMissingMessage posts the missing-channel error
#      when getClipComponents fails; the color plane among the created planes
#      (Natron lists it there) is skipped, without an assert (asserts on, NDEBUG or not);
#    - mask_fringe_premult_invert: the Fringe of the shared mask block and the Invert of the shared (un)premult
#      block (ofxsMaskMix.h) give the weights and quotients of openfx-misc's reference cases, and their
#      defaults the former results; the runtime channel selector helpers of ofxsRGBAProcessing.h
#      (openfx-misc#271); the default (un)premult of an infinite alpha, which gives a finite colour; an
#      infinite or overflowing unpremultiplied colour, which stays +-inf, with and without Invert; the mask
#      clamp (eMaskClampWeight) gives the weights measured on the reference host, Fringe on the raw mask then
#      Invert Mask included (but not its 0 on runs of masks of 1 or more at a row's ends), and its default the
#      former ones (#358), and
#      ofxsMaskClampFromMajor picks it from a first major version on; the mask clamped before Mix
#      (eMaskClampMask) gives clamp(mask) x Mix, as openfx-misc's Dissolve needs; the mix keeps infinities and gives
#      opposite infinities the one with the larger weight (0 for equal weights), and an infinite product beside a
#      finite one that overflows to the opposite infinity that infinity; ofxsMaskMixWeight is the weight
#      that ofxsMaskMixPix applies, bit for bit, for every mask, Mix and clamp (#405). Header-only, as prefilter_roi;
#    - merging: the Merge operators of ofxsMerging.h keep an infinite input (Plus of inf is inf), and
#      give the limit of their formula where it would make a NaN (inf - inf, inf * 0, inf / inf), each
#      infinity being the same huge value; the HSL modes give no NaN; MergeLimit's operator<, mergeLimitValue(),
#      mergeLimitDot(), leadingTerm(), isZero() and limitDiv(), which the colour plug-ins use; the fast path of ordinary inputs (#441), and
#      mergePixels() on rows with and without non-finite values (within a few ulp of mergePixel() in float), also
#      in place, and on 8-bit and 16-bit rows;
#      the output check of the operators that compute their plain formula on every input (a non-finite result
#      recomputed exactly, per pixel, per row and in place; a signaling NaN stays NaN). Header-only, as
#      mask_fringe_premult_invert, and built with -O2 (see sx_test_optimise below), so that mergePixels()
#      runs vectorized loops, as in the plug-ins;
#    - transform3x3_paths: Transform3x3Plugin's render gives the per-pixel interpolation of its kernel,
#      mixed and masked by ofxsMaskMix (bit for bit on integer depths, within 4 ulp in float, where the two
#      paths may contract differently), on every depth, masked, with Mix and motion blur (the
#      row driver, #303), and for the transforms that take the pixel copy (#313) or the two passes (#314);
#      the rotations with a uniform scale down (#315); Feline's lazy render of the affine transforms within
#      1e-6 (#292); Fringe on a mask, and its opt-in, and a channel selector in the render, the RoD and the RoI
#      and in ImageBlenderMasked (openfx-misc#271); the mask clamp in the render, ImageBlenderMasked and
#      PixelCopierMaskMix (#358). Built with -O2 (see sx_test_optimise below). Also built as
#      functional_transform3x3_paths_contract, with the options of prefilter_roi_contract;
#    - vector_identity: the float RGBA vector kernel (OfxsFilterD4) gives the per-channel doubles' output within a
#      few ulp, with this compiler's default contraction and with -ffp-contract=fast; see the comment before
#      sx_vector_identity below;
#    - unconnected_clips: GenericTrackerPlugin's and Transform3x3Plugin's constructors accept unconnected
#      clips that report the components None, as at createInstance (openfx-misc#535). Built with NDEBUG
#      undefined, the SupportExt sources too, so that their asserts run in any build type;
#    - choice_by_id: the shared choice params of defineChoiceParamByID() (Filter, Downscale Filtering, Shutter
#      Offset, By, Ramp Type, Skew Order, Extent, Output Components, Output Bit Depth; Ramp Type and Skew Order also
#      with their old names) are StrChoice params only on a host with StrChoice and the restore property (and
#      StrChoice animation, for those that animate), Choice params elsewhere (OFX 1.4 hosts), with the released
#      option IDs, defaults and animation on every host; Format stays a Choice param; Transform's Scale
#      has no hard range;
#    - grain_fit: ofxsGrainFit.h (GRAINFIT) on samples of SeGrain's model on ofxsNoise.h's fBm: the fitted sizes,
#      mix, intensities and blacks within the accuracy measured on strips of 512, 128 and 64 pixels (printed), the
#      sizes below the noise's limit, no blur on unblurred grain, the blur matrix (the blurs, sizes, intensities and
#      blacks of blurred grain, and the blurIdentified and blurAmbiguous flags) and its round trips, the options (one
#      level, a fixed mix, render scale, a local mean, the minimum clamp, frames, a level without grain, channels
#      without signal, a channel flat above 0, a clean plate that doesn't match (aboveLimit), the bound of
#      nonNegativeIntensity, with and without a fixed black, pixels that aren't finite, a negative row stride), the
#      refusal of a sample without grain, compare() (seeds pass, a 10 % size or intensity change fails), and
#      nonNegativeAmplitude (each bound active on rendered grain; boundAmplitude() against a brute-force search),
#      and the fit on measure()'s snapped bin edges against the exact edges (common/SxGrainMeasureRef.h), within
#      bounds set just above the changes measured. Built with -O2 (see sx_test_optimise below);
#      functional_grain_fit_twin checks parity/grainfit.py against it.
#    - grain_measure: the one-read measurement of ofxsGrainFit.h: LevelGrid's cells (doubling upwards, downwards and
#      both ways, the finest width that fits, every value keeping its cell, the snapped bin edges within half a
#      cell); MeasureAccumulator against common/SxGrainMeasureRef.h, the measurement of all the frames at once on
#      the same snapped edges (the same bins and counts, every statistic within 2e-11 of its scale, on samples whose
#      cells double, whose distant cells end in one bin, and whose grain mean is large against its sigma), and its
#      peak memory (operator new replaced), bounded from 4 to 256 frames and growing by less than a byte per pixel
#      and frame from 64 to 256 frames. Built with -O2.
#    - grain_analyze: GrainFit::analyzeSample() (ofxsGrainAnalyze.h, GRAINFIT) on the fake host, with synthetic grain
#      of GrainOFX's model: the fitted sizes, intensities and blacks on 8-bit, 16-bit and float RGBA and 8-bit RGB
#      samples, at render scales 1 and 0.5 and pixel aspect ratios 1 and 2, the fit options kept for a refit, the
#      sample window (partly outside the image), the clipped and transparent pixels left out, without a source (local
#      mean), the frames (the clip's range, a moving plate with a clean source per frame, missing images and a gap, a
#      later frame with smaller bounds, a host without temporal clip access, the progress and its cancel), the error
#      messages (std::bad_alloc's included) and the render scale and source recorded in the result. Built with -O2.
#    - grain_analyze_helpers: the plug-in side of Analyze Sample in ofxsGrainAnalyze.h, shared by SeGrain and
#      GrainOFX, on the fake host: describeFit()'s and describeCoarseFit()'s messages (each caveat, the labels of
#      DescribeOptions, the caller's fixed black and mix), setAnalyzedValue() on params with and without keys, and
#      setSampleDefaults()'s rectangle (under and over 256, odd sides), frame range (the whole clip up to
#      kMaxSampleFrames frames, else from the current frame or ending at the clip's last one), edit block and the
#      cases that keep the params.
sx_test_program(functional_overlay_pen overlay_pen.cpp)
supportext_add_sources(functional_overlay_pen COMPONENTS POSITION_INTERACT TRANSFORM_INTERACT
                       RECTANGLE_INTERACT GENERATOR RAMP TRACKING)
sx_test_program(functional_points_draw points_draw.cpp)
supportext_add_sources(functional_points_draw COMPONENTS POSITION_INTERACT TRANSFORM_INTERACT)
# its gl* functions and its current OpenGL context are found by the Support library's dlsym()
set_target_properties(functional_points_draw PROPERTIES ENABLE_EXPORTS ON)
sx_test_program(functional_prefilter_roi prefilter_roi.cpp)
target_include_directories(functional_prefilter_roi PRIVATE "${SX_SUPPORTEXT_DIR}")
target_link_libraries(functional_prefilter_roi PRIVATE openfx::Support)
# functional_prefilter_roi_contract: the same program, optimised (-O2) and with floating-point
# contraction across statements (-ffp-contract=fast, GCC's default for C++) and FMA instructions,
# so that its tolerances (separable, snap) are checked against what an optimising compiler that fuses
# a * b + c does: the unoptimised build contracts nothing on x86-64 GCC, as on the Linux job (#290).
# On x86-64, -mfma only if this CPU runs FMA instructions, checked at every configure (not kept in
# the cache, which a build tree moved to another machine would carry). Not with MSVC (no such flags).
if(NOT MSVC)
  set(_sx_contract_options -O2 -ffp-contract=fast)
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|i.86)$")
    include(CheckCXXSourceRuns)
    unset(SX_CPU_RUNS_FMA CACHE)
    set(CMAKE_REQUIRED_FLAGS -mfma)
    check_cxx_source_runs("int main() { return __builtin_cpu_supports(\"fma\") ? 0 : 1; }" SX_CPU_RUNS_FMA)
    unset(CMAKE_REQUIRED_FLAGS)
    if(SX_CPU_RUNS_FMA)
      list(APPEND _sx_contract_options -mfma)
    endif()
  endif()
  sx_test_program(functional_prefilter_roi_contract prefilter_roi.cpp)
  target_include_directories(functional_prefilter_roi_contract PRIVATE "${SX_SUPPORTEXT_DIR}")
  target_link_libraries(functional_prefilter_roi_contract PRIVATE openfx::Support)
  target_compile_options(functional_prefilter_roi_contract PRIVATE ${_sx_contract_options})
  message(STATUS "functional_prefilter_roi_contract: ${_sx_contract_options}")
  sx_test_program(functional_matrix_rotation_contract matrix_rotation.cpp)
  target_include_directories(functional_matrix_rotation_contract PRIVATE "${SX_SUPPORTEXT_DIR}")
  target_link_libraries(functional_matrix_rotation_contract PRIVATE openfx::Support) # (for its include directories)
  target_compile_options(functional_matrix_rotation_contract PRIVATE ${_sx_contract_options})
  message(STATUS "functional_matrix_rotation_contract: ${_sx_contract_options}")
  find_package(Threads REQUIRED)
  sx_test_program(functional_transform3x3_paths_contract transform3x3_paths.cpp)
  target_link_libraries(functional_transform3x3_paths_contract PRIVATE Threads::Threads)
  supportext_add_sources(functional_transform3x3_paths_contract COMPONENTS TRANSFORM3X3)
  target_compile_options(functional_transform3x3_paths_contract PRIVATE ${_sx_contract_options})
  set_tests_properties(functional_transform3x3_paths_contract PROPERTIES TIMEOUT 1800) # as functional_transform3x3_paths
endif()
# functional_vector_identity: vector_identity.cpp, built as is (_vector) and with OFXS_FILTER_NO_D4 (_scalar)
# with the same flags, optimised as the plug-in packages are (-O3; the Release build type with MSVC), and
# vector_identity.cmake compares their outputs: the float RGBA vector kernel gives the per-channel doubles' output
# within a few ulp. On x86-64 with GCC or clang (not on Windows, where ofxsFilter.h keeps GCC scalar), with -mavx and -mfma if
# this CPU runs them (checked at every configure), so that GCC enables the vector type (__AVX__) and both builds
# fuse multiply-adds. Also as functional_vector_identity_contract, with -ffp-contract=fast (GCC's default for C++,
# in ISO and GNU modes alike; clang's default is on). The two programs are built by their _build tests and run only by the comparison.
set(_sx_vector_options)
if(NOT MSVC)
  set(_sx_vector_options -O3)
  if(NOT WIN32 AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|i.86)$")
    include(CheckCXXSourceRuns)
    unset(SX_CPU_RUNS_AVX_FMA CACHE)
    set(CMAKE_REQUIRED_FLAGS "-mavx -mfma")
    check_cxx_source_runs("int main() { return __builtin_cpu_supports(\"avx\") && __builtin_cpu_supports(\"fma\") ? 0 : 1; }"
                          SX_CPU_RUNS_AVX_FMA)
    unset(CMAKE_REQUIRED_FLAGS)
    if(SX_CPU_RUNS_AVX_FMA)
      list(APPEND _sx_vector_options -mavx -mfma)
    endif()
  endif()
endif()
function(sx_vector_identity NAME)
  foreach(_kind vector scalar)
    # as sx_test_program, without the test that would run the program on its own
    add_executable(${NAME}_${_kind} vector_identity.cpp)
    target_include_directories(${NAME}_${_kind} PRIVATE "${OPENFX_DIR}/Support/Library" "${SX_COMMON_DIR}" "${SX_SUPPORTEXT_DIR}")
    target_link_libraries(${NAME}_${_kind} PRIVATE openfx::Support)
    ofx_target_optflag(${NAME}_${_kind})
    target_compile_options(${NAME}_${_kind} PRIVATE ${ARGN})
    sx_test_warnings(${NAME}_${_kind})
    add_test(NAME ${NAME}_${_kind}_build COMMAND "${CMAKE_COMMAND}" --build "${CMAKE_BINARY_DIR}" --target ${NAME}_${_kind})
    set_tests_properties(${NAME}_${_kind}_build PROPERTIES RESOURCE_LOCK sx_build_tree FIXTURES_SETUP ${NAME}_${_kind})
  endforeach()
  target_compile_definitions(${NAME}_scalar PRIVATE OFXS_FILTER_NO_D4)
  add_test(NAME ${NAME} COMMAND "${CMAKE_COMMAND}" "-DVECTOR=$<TARGET_FILE:${NAME}_vector>" "-DSCALAR=$<TARGET_FILE:${NAME}_scalar>"
           "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/${NAME}" "-DREQUIRE_VECTOR=${SX_REQUIRE_VECTOR_KERNEL}" -P "${CMAKE_CURRENT_SOURCE_DIR}/vector_identity.cmake")
  set_tests_properties(${NAME} PROPERTIES FIXTURES_REQUIRED "${NAME}_vector;${NAME}_scalar")
  message(STATUS "${NAME}: ${ARGN}")
endfunction()
sx_vector_identity(functional_vector_identity ${_sx_vector_options})
if(NOT MSVC)
  sx_vector_identity(functional_vector_identity_contract ${_sx_vector_options} -ffp-contract=fast)
endif()
# sx_test_optimise(<target>): -O2 with GCC and clang, for the test programs whose unoptimised build takes minutes
# (transform3x3_paths: 288 s at -O0, 29 s at -O2, on an Apple M-series Mac; prefilter_feline: 37 s and 5 s), and
# for merging, whose row checks need the vectorized loops of mergePixels() (at -O0, a vectorized test that
# takes a signaling NaN for a number, as in screen before its NaN-safe branch, can't happen), with
# the compiler's default contraction (no -ffp-contract option): clang's within a statement, as at -O0, where
# transform3x3_paths_contract adds -ffp-contract=fast; GCC, on x86-64 without -mfma, contracts nothing, as at -O0
# (on arm64, GCC's GNU-mode default fuses across statements at -O2, as the _contract build does). With MSVC, nothing
# is added (ci.yml builds the tests as Release, /O2). Asserts stay on (no NDEBUG).
function(sx_test_optimise TARGET)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(${TARGET} PRIVATE -O2)
  endif()
endfunction()
sx_test_program(functional_prefilter_feline prefilter_feline.cpp)
target_include_directories(functional_prefilter_feline PRIVATE "${SX_SUPPORTEXT_DIR}")
target_link_libraries(functional_prefilter_feline PRIVATE openfx::Support)
sx_test_optimise(functional_prefilter_feline)
sx_test_program(functional_prefilter_rows prefilter_rows.cpp)
target_include_directories(functional_prefilter_rows PRIVATE "${SX_SUPPORTEXT_DIR}")
target_link_libraries(functional_prefilter_rows PRIVATE openfx::Support)
sx_test_program(functional_rows_reference rows_reference.cpp)
target_include_directories(functional_rows_reference PRIVATE "${SX_SUPPORTEXT_DIR}")
target_link_libraries(functional_rows_reference PRIVATE openfx::Support)
sx_test_program(functional_rows_compat rows_compat.cpp)
target_include_directories(functional_rows_compat PRIVATE "${SX_SUPPORTEXT_DIR}")
target_link_libraries(functional_rows_compat PRIVATE openfx::Support)
sx_test_program(functional_rows_buffer rows_buffer.cpp)
target_include_directories(functional_rows_buffer PRIVATE "${SX_SUPPORTEXT_DIR}")
target_link_libraries(functional_rows_buffer PRIVATE openfx::Support)
find_package(Threads REQUIRED)
target_link_libraries(functional_rows_buffer PRIVATE Threads::Threads)
sx_test_optimise(functional_rows_buffer)
sx_test_program(functional_transform3x3_clamp transform3x3_clamp.cpp)
target_include_directories(functional_transform3x3_clamp PRIVATE "${SX_SUPPORTEXT_DIR}")
target_link_libraries(functional_transform3x3_clamp PRIVATE openfx::Support)
# functional_transform3x3_placement: where a Transform is worth the GPU (ofxsTransform3x3Placement.h), on the timings of
# both platforms whatever this one is: the timed transforms, those between and beyond them, and a transform that varies
sx_test_program(functional_transform3x3_placement transform3x3_placement.cpp "${SX_SUPPORTEXT_DIR}/ofxsTransform3x3Placement.cpp")
target_include_directories(functional_transform3x3_placement PRIVATE "${SX_SUPPORTEXT_DIR}")
target_link_libraries(functional_transform3x3_placement PRIVATE openfx::Support)
sx_test_program(functional_transform3x3_roi transform3x3_roi.cpp)
supportext_add_sources(functional_transform3x3_roi COMPONENTS TRANSFORM3X3)
# The *_sanitize programs: the same programs, built with -fsanitize=enum, which makes the load of an enum
# outside its values ("invalid enum load") stop the program. Their checks of Choice values that are not options
# then fail if SupportExt casts a value to its enum before checking it (ofxsChoiceToEnum), which no other check
# sees (#319, #327):
# - functional_transform3x3_roi_sanitize: the render, RoI and RoD with an unknown Filter (#306), Downscale
#   Filtering (#312) or Shutter Offset; also with -fsanitize=float-cast-overflow, for Rows (compat)'s conversions of a
#   source RoD (at a PAR below 1) and a project offset beyond the int range in pixels;
# - functional_overlay_pen_sanitize: the Ramp overlay with an unknown Type;
# - functional_generator_choices_sanitize: the generator's RoD with an unknown Extent; also with
#   -fsanitize=float-cast-overflow, for From Source's conversion of an infinite Source range to int.
# With Clang and GCC (both have -fsanitize=enum), so that the Linux job gates them; not on Windows (MSVC and
# clang-cl have no such option, and MinGW GCC no UBSan runtime).
sx_test_program(functional_generator_choices generator_choices.cpp)
supportext_add_sources(functional_generator_choices COMPONENTS GENERATOR)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU" AND NOT WIN32)
  sx_test_program(functional_transform3x3_roi_sanitize transform3x3_roi.cpp)
  supportext_add_sources(functional_transform3x3_roi_sanitize COMPONENTS TRANSFORM3X3)
  sx_test_program(functional_overlay_pen_sanitize overlay_pen.cpp)
  supportext_add_sources(functional_overlay_pen_sanitize COMPONENTS POSITION_INTERACT TRANSFORM_INTERACT
                         RECTANGLE_INTERACT GENERATOR RAMP TRACKING)
  sx_test_program(functional_generator_choices_sanitize generator_choices.cpp)
  supportext_add_sources(functional_generator_choices_sanitize COMPONENTS GENERATOR)
  foreach(_t functional_transform3x3_roi_sanitize functional_overlay_pen_sanitize functional_generator_choices_sanitize)
    target_compile_options(${_t} PRIVATE -fsanitize=enum -fno-sanitize-recover=enum)
    target_link_options(${_t} PRIVATE -fsanitize=enum)
  endforeach()
  foreach(_t functional_transform3x3_roi_sanitize functional_generator_choices_sanitize)
    target_compile_options(${_t} PRIVATE -fsanitize=float-cast-overflow -fno-sanitize-recover=float-cast-overflow)
    target_link_options(${_t} PRIVATE -fsanitize=float-cast-overflow)
  endforeach()
endif()
sx_test_program(functional_matrix_rotation matrix_rotation.cpp)
target_include_directories(functional_matrix_rotation PRIVATE "${SX_SUPPORTEXT_DIR}")
target_link_libraries(functional_matrix_rotation PRIVATE openfx::Support) # (for its include directories)
sx_test_program(functional_filter_dispatch filter_dispatch.cpp)
target_include_directories(functional_filter_dispatch PRIVATE "${SX_SUPPORTEXT_DIR}")
target_link_libraries(functional_filter_dispatch PRIVATE openfx::Support)
sx_test_program(functional_choice_to_enum choice_to_enum.cpp)
target_include_directories(functional_choice_to_enum PRIVATE "${SX_SUPPORTEXT_DIR}")
target_link_libraries(functional_choice_to_enum PRIVATE openfx::Support)
sx_test_program(functional_time_domain_union time_domain_union.cpp)
target_include_directories(functional_time_domain_union PRIVATE "${SX_SUPPORTEXT_DIR}")
target_link_libraries(functional_time_domain_union PRIVATE openfx::Support)
sx_test_program(functional_coords_par coords_par.cpp)
target_include_directories(functional_coords_par PRIVATE "${SX_SUPPORTEXT_DIR}")
target_link_libraries(functional_coords_par PRIVATE openfx::Support) # (for its include directories)
sx_test_program(functional_noise noise.cpp)
target_include_directories(functional_noise PRIVATE "${SX_SUPPORTEXT_DIR}")
sx_test_program(functional_noise_plane noise_plane.cpp)
target_include_directories(functional_noise_plane PRIVATE "${SX_SUPPORTEXT_DIR}")
target_link_libraries(functional_noise_plane PRIVATE openfx::Support) # (for its include directories)
# the Python 3 of the twin tests (functional_sector_star_twin, functional_grain_fit_twin): on macOS, the one on
# the PATH, e.g. MacPorts', before Xcode's framework, which has no numpy
set(Python3_FIND_FRAMEWORK LAST)
find_package(Python3 COMPONENTS Interpreter QUIET)
sx_test_program(functional_sector_star sector_star.cpp)
target_include_directories(functional_sector_star PRIVATE "${SX_SUPPORTEXT_DIR}")
# functional_sector_star_twin: the Python twin (tools/sectorstar.py) gives the C++ results on the cases that
# functional_sector_star --dump writes (tools/test_sectorstar.py runs it; standard library only); without a
# Python 3, the test is not defined
if(Python3_Interpreter_FOUND)
  # -X faulthandler: a native crash of the Python (which ctest reports as SegFault) prints the Python traceback
  add_test(NAME functional_sector_star_twin COMMAND "${Python3_EXECUTABLE}" -I -X faulthandler "${SX_SUPPORTEXT_DIR}/tools/test_sectorstar.py" -v)
  set_tests_properties(functional_sector_star_twin PROPERTIES FIXTURES_REQUIRED functional_sector_star
                       ENVIRONMENT "SECTORSTAR_CPP=$<TARGET_FILE:functional_sector_star>")
elseif(SX_REQUIRE_TWINS)
  message(FATAL_ERROR "SX_REQUIRE_TWINS is set, but there is no Python 3 (Python3_EXECUTABLE): functional_sector_star_twin can't be defined")
else()
  message(STATUS "functional_sector_star_twin: no Python 3, not defined")
endif()
sx_test_program(functional_lut_exact lut_exact.cpp)
supportext_add_sources(functional_lut_exact COMPONENTS LUT)
sx_test_program(functional_lut_nonfinite lut_nonfinite.cpp)
supportext_add_sources(functional_lut_nonfinite COMPONENTS LUT)
sx_test_program(functional_file_open file_open.cpp)
supportext_add_sources(functional_file_open COMPONENTS FILEOPEN)
sx_test_program(functional_format_resolution format_resolution.cpp)
supportext_add_sources(functional_format_resolution) # header-only: the include directories and openfx::Support
sx_test_program(functional_multiview_views multiview_views.cpp)
supportext_add_sources(functional_multiview_views) # header-only: the include directories and openfx::Support
sx_test_program(functional_premult_changed premult_changed.cpp)
supportext_add_sources(functional_premult_changed) # header-only: the include directories and openfx::Support
sx_test_program(functional_shared_helpers shared_helpers.cpp)
supportext_add_sources(functional_shared_helpers) # header-only: the include directories and openfx::Support
sx_test_program(functional_filter_ties filter_ties.cpp)
target_include_directories(functional_filter_ties PRIVATE "${SX_SUPPORTEXT_DIR}")
target_link_libraries(functional_filter_ties PRIVATE openfx::Support)
sx_test_program(functional_mask_fringe_premult_invert mask_fringe_premult_invert.cpp)
target_include_directories(functional_mask_fringe_premult_invert PRIVATE "${SX_SUPPORTEXT_DIR}")
target_link_libraries(functional_mask_fringe_premult_invert PRIVATE openfx::Support)
sx_test_program(functional_premult_reference premult_reference.cpp)
target_include_directories(functional_premult_reference PRIVATE "${SX_SUPPORTEXT_DIR}")
target_link_libraries(functional_premult_reference PRIVATE openfx::Support)
sx_test_program(functional_merging merging.cpp)
target_include_directories(functional_merging PRIVATE "${SX_SUPPORTEXT_DIR}")
target_link_libraries(functional_merging PRIVATE openfx::Support)
sx_test_optimise(functional_merging)
sx_test_program(functional_mock_host mock_host.cpp)
target_link_libraries(functional_mock_host PRIVATE openfx::Support)
sx_test_program(functional_multiplane multiplane.cpp)
supportext_add_sources(functional_multiplane COMPONENTS MULTIPLANE)
# asserts on in Release too: ofxsMultiPlane.cpp asserts that the color plane is never mapped as another plane
target_compile_options(functional_multiplane PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/UNDEBUG,-UNDEBUG>)
sx_test_program(functional_mask_from_input mask_from_input.cpp)
supportext_add_sources(functional_mask_from_input COMPONENTS MULTIPLANE)
# ofxsInjectProcessor.h needs ofxsProcessing.H; NDEBUG: InjectProcessor's release path (an index past the mask's
# pixel writes 0, where a debug build asserts)
target_include_directories(functional_mask_from_input PRIVATE "${OPENFX_DIR}/Support/Plugins/include")
target_compile_definitions(functional_mask_from_input PRIVATE NDEBUG)
sx_test_program(functional_transform3x3_paths transform3x3_paths.cpp)
supportext_add_sources(functional_transform3x3_paths COMPONENTS TRANSFORM3X3)
sx_test_optimise(functional_transform3x3_paths)
# the slowest test: 793 s with MSVC on a hosted runner (Release, under ctest -j, at cb6f380, before its infinite-sample
# case rendered one filter per code path), close to the CI jobs' ctest --timeout 900
set_tests_properties(functional_transform3x3_paths PROPERTIES TIMEOUT 1800)
# The maintainer tools of ../tools, not built by default (cmake --build <dir> --target <tool>; CI's Linux job
# builds them, build-one.yml): rows_bench, the speed of
# Rows and Rows (compat) and a hash of Rows' renders, to compare two versions of the headers; rows_compat_measure, the
# renders of Rows and Rows (compat) that parity/rows_compat.py compares with the reference host's, for rows_compat.inc
foreach(tool rows_bench rows_compat_measure)
  add_executable(${tool} EXCLUDE_FROM_ALL ../tools/${tool}.cpp)
  target_include_directories(${tool} PRIVATE "${OPENFX_DIR}/Support/Library" "${SX_COMMON_DIR}")
  ofx_target_optflag(${tool})
  sx_test_warnings(${tool})
  supportext_add_sources(${tool} COMPONENTS TRANSFORM3X3)
endforeach()
# sector_star_bench, the speed of ofxsSectorStar.h on an SD frame at 144 to 100000 cycles and a dump of its pixels,
# to compare two versions of the header (header-only)
add_executable(sector_star_bench EXCLUDE_FROM_ALL ../tools/sector_star_bench.cpp)
target_include_directories(sector_star_bench PRIVATE "${SX_SUPPORTEXT_DIR}")
ofx_target_optflag(sector_star_bench)
sx_test_warnings(sector_star_bench)
sx_test_program(functional_unconnected_clips unconnected_clips.cpp)
supportext_add_sources(functional_unconnected_clips COMPONENTS TRACKING TRANSFORM3X3)
target_compile_options(functional_unconnected_clips PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/UNDEBUG,-UNDEBUG>)
sx_test_program(functional_grain_fit grain_fit.cpp)
supportext_add_sources(functional_grain_fit COMPONENTS GRAINFIT)
sx_test_optimise(functional_grain_fit)
sx_test_program(functional_grain_measure grain_measure.cpp grain_measure_alloc.cpp)
supportext_add_sources(functional_grain_measure COMPONENTS GRAINFIT)
sx_test_optimise(functional_grain_measure)
sx_test_program(functional_grain_analyze grain_analyze.cpp)
supportext_add_sources(functional_grain_analyze COMPONENTS GRAINFIT)
sx_test_optimise(functional_grain_analyze)
sx_test_program(functional_grain_analyze_helpers grain_analyze_helpers.cpp)
supportext_add_sources(functional_grain_analyze_helpers COMPONENTS GRAINFIT)
# the public target property SUPPORTEXT_POCKETFFT_THREADS (cmake/SupportExt.cmake) tells which targets use
# pocketfft: GRAINFIT's, OFF (NO_MULTITHREADING); a target without pocketfft doesn't have it
get_property(_sx_threads TARGET functional_grain_fit PROPERTY SUPPORTEXT_POCKETFFT_THREADS)
get_property(_sx_other TARGET functional_unconnected_clips PROPERTY SUPPORTEXT_POCKETFFT_THREADS SET)
if(NOT _sx_threads STREQUAL "OFF" OR _sx_other)
  message(FATAL_ERROR "SUPPORTEXT_POCKETFFT_THREADS: '${_sx_threads}' on GRAINFIT's target (expected OFF), "
                      "set ${_sx_other} on a target without pocketfft (expected 0)")
endif()
# functional_grain_fit_twin: the numpy twin (parity/grainfit.py) gives the C++ results on the samples that
# functional_grain_fit --dump writes (parity/test_grainfit.py runs it), with a Python 3 that has numpy (every CI job
# but the CUDA one installs it, and sets SX_REQUIRE_TWINS); without one, the test is not defined
if(Python3_Interpreter_FOUND)
  execute_process(COMMAND "${Python3_EXECUTABLE}" -c "import numpy" RESULT_VARIABLE _sx_numpy OUTPUT_QUIET ERROR_QUIET)
endif()
if(Python3_Interpreter_FOUND AND _sx_numpy EQUAL 0)
  # -X faulthandler: a native crash of the Python, in numpy (which ctest reports as SegFault, with no traceback), then
  # prints the Python traceback
  add_test(NAME functional_grain_fit_twin COMMAND "${Python3_EXECUTABLE}" -I -X faulthandler "${SX_SUPPORTEXT_DIR}/parity/test_grainfit.py" -v)
  set_tests_properties(functional_grain_fit_twin PROPERTIES FIXTURES_REQUIRED functional_grain_fit
                       ENVIRONMENT "GRAINFIT_CPP=$<TARGET_FILE:functional_grain_fit>")
elseif(SX_REQUIRE_TWINS)
  message(FATAL_ERROR "SX_REQUIRE_TWINS is set, but the Python 3 (Python3_EXECUTABLE) has no numpy: functional_grain_fit_twin can't be defined")
else()
  message(STATUS "functional_grain_fit_twin: no Python 3 with numpy, not defined")
endif()
# functional_gpu_decision: OFX::GPUInstanceDecision (GPU_DECISION, doc/gpu-filters.md Section 9) on the fake host: the
# instance's GPU "supported" properties follow a choice param that is constant on an option needing the CPU, a param
# that varies keeps them, and the render's check refuses a GPU render at such a time or of an undeclared API; and where
# the GPU is worth it (placeWith()), on a host that takes kNatronOfxImageEffectPropGPUPreference and one that refuses it
sx_test_program(functional_gpu_decision gpu_decision.cpp)
supportext_add_sources(functional_gpu_decision COMPONENTS GPU_DECISION)
target_compile_definitions(functional_gpu_decision PRIVATE OFXS_GPU_PROVISIONAL_APIS=1) # (the HIP and SYCL case)
# functional_gpu_resample: the C++ reference build of the GPU resampling kernel ofxsGPUTransformNone against the CPU's
# Downscale Filtering None, for the 13 filters, Deringing, Black Outside and Clamp, on noisy,
# mixed-sign and special-float plates (gpu_resample.cpp); built with -O2, its cases on 4 threads under ctest, which
# counts them (PROCESSORS), so that ctest -j doesn't run n tests of n threads each (every core when run by hand)
sx_test_program(functional_gpu_resample gpu_resample.cpp)
supportext_add_sources(functional_gpu_resample COMPONENTS GPU_REFERENCE)
target_include_directories(functional_gpu_resample PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
find_package(Threads REQUIRED)
target_link_libraries(functional_gpu_resample PRIVATE Threads::Threads)
sx_test_optimise(functional_gpu_resample)
set_tests_properties(functional_gpu_resample PROPERTIES PROCESSORS 4 ENVIRONMENT "SX_GPU_RESAMPLE_THREADS=4")
# functional_gpu_kernel_headers: each header of gpu/ defines no kernel or one named after it, but ofxsGPUBasics.h,
# and none includes a header that defines a kernel (gpu_kernel_headers.cmake, doc/gpu-layer.md Section 5), so that a
# program builds only the kernels whose headers it lists. The same scan stops on planted copies:
# functional_gpu_kernel_headers_planted on a header of two kernels (the second written with a blank before its
# parenthesis), _planted_include on a header of functions that includes a kernel header (as "./header"),
# _planted_basics on an ofxsGPUBasics.h with a fifth kernel, _planted_empty on a directory without headers and
# _planted_missing on one that doesn't exist
add_test(NAME functional_gpu_kernel_headers
         COMMAND "${CMAKE_COMMAND}" "-DDIR=${SX_SUPPORTEXT_DIR}/gpu" -P "${CMAKE_CURRENT_SOURCE_DIR}/gpu_kernel_headers.cmake")
set(_planted "${CMAKE_CURRENT_BINARY_DIR}/gpu_kernel_headers_planted")
file(WRITE "${_planted}/two/ofxsGPUTransformNone.h"
     "OFXS_GPU_KERNEL(ofxsGPUTransformNone)(int a)\n{\n}\nOFXS_GPU_KERNEL (ofxsGPUTransformRows)(int a)\n{\n}\n")
file(WRITE "${_planted}/include/ofxsGPUTransformNone.h" "OFXS_GPU_KERNEL(ofxsGPUTransformNone)(int a)\n{\n}\n")
file(WRITE "${_planted}/include/ofxsGPUResample.h" "#include \"./ofxsGPUTransformNone.h\"\n")
file(WRITE "${_planted}/basics/ofxsGPUBasics.h"
     "OFXS_GPU_KERNEL(ofxsGPUCopyMaskMix)(int a)\n{\n}\nOFXS_GPU_KERNEL(ofxsGPUFilter1D)(int a)\n{\n}\n"
     "OFXS_GPU_KERNEL(ofxsGPUGather2D)(int a)\n{\n}\nOFXS_GPU_KERNEL(ofxsGPUProbeSubnormals)(int a)\n{\n}\n"
     "OFXS_GPU_KERNEL(ofxsGPUTransformFeline)(int a)\n{\n}\n")
file(MAKE_DIRECTORY "${_planted}/empty")
foreach(_case two include basics empty missing)
  set(_name functional_gpu_kernel_headers_planted)
  if(NOT _case STREQUAL "two")
    string(APPEND _name "_${_case}")
  endif()
  add_test(NAME ${_name}
           COMMAND "${CMAKE_COMMAND}" "-DDIR=${_planted}/${_case}" -P "${CMAKE_CURRENT_SOURCE_DIR}/gpu_kernel_headers.cmake")
endforeach()
set_tests_properties(functional_gpu_kernel_headers_planted PROPERTIES
                     PASS_REGULAR_EXPRESSION "ofxsGPUTransformNone.h: ofxsGPUTransformNone;ofxsGPUTransformRows\n")
set_tests_properties(functional_gpu_kernel_headers_planted_include PROPERTIES
                     PASS_REGULAR_EXPRESSION "ofxsGPUResample.h: includes ofxsGPUTransformNone.h\n")
set_tests_properties(functional_gpu_kernel_headers_planted_basics PROPERTIES
                     PASS_REGULAR_EXPRESSION "ofxsGPUBasics.h:[ \n]+ofxsGPUCopyMaskMix;[^\n]*ofxsGPUTransformFeline")
set_tests_properties(functional_gpu_kernel_headers_planted_empty PROPERTIES PASS_REGULAR_EXPRESSION "/empty:[ \n]+no[ \n]+header")
set_tests_properties(functional_gpu_kernel_headers_planted_missing PROPERTIES
                     PASS_REGULAR_EXPRESSION "/missing:[ \n]+no[ \n]+header")

# functional_gpu_one_writer: no SupportExt source writes or names the GPU "supported" properties outside
# ofxsGPUDescribe and GPUInstanceDecision (gpu_one_writer.cmake, doc/gpu-filters.md Section 9.4);
# functional_gpu_one_writer_planted: the same scan stops on a copy of a source with one use planted, and
# functional_gpu_one_writer_planted_layer on an instance's write planted in ofxsGPU.cpp
add_test(NAME functional_gpu_one_writer
         COMMAND "${CMAKE_COMMAND}" "-DROOT=${SX_SUPPORTEXT_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/gpu_one_writer.cmake")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/gpu_one_writer_planted/ofxsPlanted.cpp"
     "void f(OFX::ImageEffect& e) { e.setSupportsMetalRender(false); }\n")
add_test(NAME functional_gpu_one_writer_planted
         COMMAND "${CMAKE_COMMAND}" "-DROOT=${CMAKE_CURRENT_BINARY_DIR}/gpu_one_writer_planted"
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/gpu_one_writer.cmake")
set_tests_properties(functional_gpu_one_writer_planted PROPERTIES
                     PASS_REGULAR_EXPRESSION "ofxsPlanted.cpp: void f.*setSupportsMetalRender.*outside the GPU layer")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/gpu_one_writer_planted_layer/ofxsGPU.cpp"
     "// setSupportsMetalRender: a comment\n"
     "void d(OFX::ImageEffectDescriptor& desc)\n{\n    desc.setSupportsMetalRender(true);\n}\n"
     "bool c(OFX::ImageEffectDescriptor& desc)\n{\n    return a && desc.setGPUPreference(OFX::eGPUPreferenceInChain);\n}\n"
     "void f(OFX::ImageEffect& effect)\n{\n    effect.setSupportsMetalRender(false);\n    effect.setGPUPreference(desc.x);\n}\n")
add_test(NAME functional_gpu_one_writer_planted_layer
         COMMAND "${CMAKE_COMMAND}" "-DROOT=${CMAKE_CURRENT_BINARY_DIR}/gpu_one_writer_planted_layer"
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/gpu_one_writer.cmake")
set_tests_properties(functional_gpu_one_writer_planted_layer PROPERTIES
                     PASS_REGULAR_EXPRESSION "ofxsGPU.cpp: effect.setSupportsMetalRender.*effect.setGPUPreference.*outside the GPU layer"
                     FAIL_REGULAR_EXPRESSION "desc\\.set|a comment")
# functional_gpu_reference: the C++ reference build of the GPU kernels (GPU_REFERENCE, doc/gpu-layer.md) against
# SupportExt's CPU functions (see gpu_reference.cpp): ofxsGPUCopyMaskMix against PixelCopierPremultMaskMix, the pixel
# functions against ofxsUnPremult, ofxsPremultMaskMixPix and ofxsMaskMixPix, the mask weight helpers against
# ofxsMaskClampedWeight and the Fringe functions, the 1D pass, the two-pass filter and the 2D
# gather against the CPU filters' 1D rule and its limit arithmetic, the parameter blocks, the IEEE semantics and the
# subnormal probe; header-only, built with -O2. functional_gpu_dialect_opencl and functional_gpu_dialect_metal: the same
# kernels compile as OpenCL C 1.2 and (on macOS only) MSL 3.0, warnings as errors (gpu_dialect.cmake); each is defined
# only where its compiler is found (a test that always skips would only be noise: on Windows, the MSYS2 job has
# MSYS2's clang, and the MSVC job the runner's), and skips where that compiler can't compile a trivial kernel
sx_test_program(functional_gpu_reference gpu_reference.cpp)
supportext_add_sources(functional_gpu_reference COMPONENTS GPU_REFERENCE)
sx_test_optimise(functional_gpu_reference)
# functional_gpu_pow: the power of a float-float number in the kernels (gpu/ofxsGPUPow.h), built as C++, against the
# double power (gpu_pow.cpp); functional_gpu_runtime runs the same cases on a device
sx_test_program(functional_gpu_pow gpu_pow.cpp)
supportext_add_sources(functional_gpu_pow COMPONENTS GPU_REFERENCE)
sx_test_optimise(functional_gpu_pow)
find_program(SX_OPENCL_CLANG NAMES clang clang-22 clang-21 clang-20 clang-19 clang-18 DOC "a clang that compiles OpenCL C, for functional_gpu_dialect_opencl")
set(_sx_gpu_dialects opencl)
if(APPLE) # (no Metal compiler elsewhere)
  find_program(SX_XCRUN NAMES xcrun DOC "xcrun, for functional_gpu_dialect_metal")
  list(APPEND _sx_gpu_dialects metal)
endif()
foreach(_backend IN LISTS _sx_gpu_dialects)
  if(_backend STREQUAL "opencl")
    set(_compiler "${SX_OPENCL_CLANG}")
  else()
    set(_compiler "${SX_XCRUN}")
  endif()
  if(NOT _compiler)
    message(STATUS "functional_gpu_dialect_${_backend}: no compiler, not defined")
    continue()
  endif()
  add_test(NAME functional_gpu_dialect_${_backend}
           COMMAND "${CMAKE_COMMAND}" -DBACKEND=${_backend} "-DCOMPILER=${_compiler}" "-DSUPPORTEXT=${SX_SUPPORTEXT_DIR}"
                   "-DTESTS=${CMAKE_CURRENT_SOURCE_DIR}" "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/gpu_dialect"
                   -P "${CMAKE_CURRENT_SOURCE_DIR}/gpu_dialect.cmake")
  set_tests_properties(functional_gpu_dialect_${_backend} PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: ")
endforeach()
# functional_gpu_embedding: the script that embeds the kernels, compressed (cmake/SupportExtGPUKernels.cmake), run on
# files made here, and their decompression (ofxsGPUKernelSource.cpp): whole, damaged, and by several threads at once
# (gpu_embedding.cpp); needs no device
set(_embed "${CMAKE_CURRENT_BINARY_DIR}/gpu_embedding")
file(MAKE_DIRECTORY "${_embed}")
set(_i 0)
foreach(_size 1 7 8 9 65535 65536 1000000) # words of 8 bytes, stored blocks of at most 65535, repeats past 32 kB
  math(EXPR _n "${_i} / 2")
  math(EXPR _odd "${_i} % 2")
  string(REPEAT "the same PTX line, again and again;\n" 30000 _text)
  string(SUBSTRING "${_text}" 0 ${_size} _text)
  if(_odd)
    file(WRITE "${_embed}/hip${_n}" "${_text}")
  else()
    file(WRITE "${_embed}/cuda${_n}" "${_text}")
  endif()
  math(EXPR _i "${_i} + 1")
endforeach()
# (data that deflate can't compress: compressed data, of which CMake can write no other)
string(RANDOM LENGTH 200000 RANDOM_SEED 532 _text)
file(WRITE "${_embed}/random" "${_text}")
file(ARCHIVE_CREATE OUTPUT "${_embed}/hip3" PATHS "${_embed}/random" FORMAT raw COMPRESSION GZip)
file(WRITE "${_embed}/text.h" "// @ @_sx_at@ @ONLY@ \${x} \\ \\n ; ;; [ ]] \"\n\n\tint a[2]; // the last line\n")
sx_test_program(functional_gpu_embedding gpu_embedding.cpp "${SX_SUPPORTEXT_DIR}/ofxsGPUKernelSource.cpp")
foreach(_n 0 1 2 3)
  add_custom_command(OUTPUT "${_embed}/embed${_n}.cpp"
    COMMAND "${CMAKE_COMMAND}" "-DOUTPUT=${_embed}/embed${_n}.cpp" "-DDEPFILE=${_embed}/embed${_n}.d" "-DNAME=sxEmbed${_n}"
            "-DSOURCES=${_embed}/text.h" "-DINCLUDE_DIRECTORIES=${_embed}" "-DGPU_DIR=${SX_SUPPORTEXT_DIR}/gpu"
            "-DCUDA_BINARY=${_embed}/cuda${_n}" "-DHIP_BINARY=${_embed}/hip${_n}"
            -P "${SX_SUPPORTEXT_DIR}/cmake/SupportExtGPUKernels.cmake"
    DEPENDS "${SX_SUPPORTEXT_DIR}/cmake/SupportExtGPUKernels.cmake" "${_embed}/text.h" "${_embed}/cuda${_n}" "${_embed}/hip${_n}"
    VERBATIM)
  target_sources(functional_gpu_embedding PRIVATE "${_embed}/embed${_n}.cpp")
endforeach()
target_include_directories(functional_gpu_embedding PRIVATE "${SX_SUPPORTEXT_DIR}")
target_compile_definitions(functional_gpu_embedding PRIVATE "SX_EMBED_DIR=\"${_embed}\"")
target_link_libraries(functional_gpu_embedding PRIVATE Threads::Threads)
# functional_gpu_runtime: the component GPU and supportext_gpu_kernels() on a real device, Metal on Apple's platforms
# and OpenCL elsewhere (see gpu_runtime.cpp): the embedded kernels, the API of a render and the "supported"
# properties, ofxsGPUCopyMaskMix, the two passes of a separable filter, the 2D gather and the pixel functions against
# the C++ reference build, the parameter blocks, IEEE semantics, the subnormal probe, determinism and the errors;
# "SKIPPED: " without a device (a failure with SX_GPU_REQUIRE_DEVICE=1, which the Linux x86-64 and Windows MSYS2 CI
# jobs set).
# functional_gpu_runtime_disabled and _disabled_list: the same program with OFXS_GPU_DISABLE=1 and with a list of
# names, which declares and accepts no API.
if(APPLE)
  # the test's stand-in for the host's device, Objective-C++ under automatic reference counting (the project enables
  # OBJCXX for it; the component GPU itself is C++ and sets no Objective-C option)
  set(_sx_gpu_device gpu_runtime_metal.mm)
  set_source_files_properties(gpu_runtime_metal.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
else()
  set(_sx_gpu_device gpu_runtime_opencl.cpp)
endif()
sx_test_program(functional_gpu_runtime gpu_runtime.cpp ${_sx_gpu_device})
supportext_add_sources(functional_gpu_runtime COMPONENTS GPU GPU_REFERENCE)
supportext_gpu_kernels(functional_gpu_runtime sxGPUTestKernels SOURCES gpu_test_kernels.h
                       INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(functional_gpu_runtime PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(functional_gpu_runtime PRIVATE Threads::Threads) # (GateWatchdog, gpu_runtime_device.h)
sx_test_optimise(functional_gpu_runtime)
# TIMEOUT: Metal compiles the kernels at run time, which can take minutes on the macOS runners' paravirtual device
set_tests_properties(functional_gpu_runtime PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: " TIMEOUT 900)
add_test(NAME functional_gpu_runtime_disabled COMMAND functional_gpu_runtime --disabled)
set_tests_properties(functional_gpu_runtime_disabled PROPERTIES ENVIRONMENT "OFXS_GPU_DISABLE=1"
                     FIXTURES_REQUIRED functional_gpu_runtime)
# the list form, with the APIs' names as they are written, in any case
add_test(NAME functional_gpu_runtime_disabled_list COMMAND functional_gpu_runtime --disabled)
set_tests_properties(functional_gpu_runtime_disabled_list PROPERTIES ENVIRONMENT "OFXS_GPU_DISABLE= Metal, OpenCL "
                     FIXTURES_REQUIRED functional_gpu_runtime)
# functional_gpu_runtime_pools: on Apple's platforms, the same program with OBJC_DEBUG_MISSING_POOLS=YES: the layer
# leaves no object autoreleased on its render thread, which has no autorelease pool, as a host's may not
# (missing_pools.cmake)
if(APPLE)
  add_test(NAME functional_gpu_runtime_pools
           COMMAND "${CMAKE_COMMAND}" "-DPROGRAM=$<TARGET_FILE:functional_gpu_runtime>" -P "${CMAKE_CURRENT_SOURCE_DIR}/missing_pools.cmake")
  set_tests_properties(functional_gpu_runtime_pools PROPERTIES FIXTURES_REQUIRED functional_gpu_runtime
                       SKIP_REGULAR_EXPRESSION "SKIPPED: " TIMEOUT 900)
endif()
# functional_gpu_unload: the GPU layer runs no code of a plug-in's binary after the host unloads it (see gpu_unload.cpp):
# the binary renders on a held queue and unloads the layer, and the test unloads the binary before the queue runs; then
# it loads the binary again, renders and unloads it again, as a host's plug-in rescan does. Not on Windows (no dlclose);
# "SKIPPED: " without a device or on one that the layer refuses (a failure with SX_GPU_REQUIRE_DEVICE=1), and on a
# system that keeps the binary loaded after dlclose (Linux unloads it); on macOS, whose dyld unloads a plug-in bundle,
# a binary kept loaded fails.
# The module is exported as a plug-in is (sx_test_unload), with its own entry points.
if(NOT WIN32)
  sx_test_module(functional_gpu_unload_module gpu_unload_module.cpp)
  supportext_add_sources(functional_gpu_unload_module COMPONENTS GPU)
  supportext_gpu_kernels(functional_gpu_unload_module sxGPUTestKernels SOURCES gpu_test_kernels.h
                         INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}")
  set_target_properties(functional_gpu_unload_module PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
  if(CMAKE_SYSTEM_NAME MATCHES "Linux|FreeBSD")
    set(_sx_gpu_unload_exports "${CMAKE_CURRENT_BINARY_DIR}/gpu_unload.exports")
    file(WRITE "${_sx_gpu_unload_exports}.new" "{\n  global:\n    sxGPUUnloadPrepare;\n    sxGPUUnloadRender;\n    sxGPUUnloadFinish;\n    sxGPUUnloadPrepared;\n  local:\n    *;\n};\n")
    configure_file("${_sx_gpu_unload_exports}.new" "${_sx_gpu_unload_exports}" COPYONLY)
    target_link_options(functional_gpu_unload_module PRIVATE "LINKER:--version-script=${_sx_gpu_unload_exports}")
    set_property(TARGET functional_gpu_unload_module APPEND PROPERTY LINK_DEPENDS "${_sx_gpu_unload_exports}")
  endif()
  sx_test_program(functional_gpu_unload gpu_unload.cpp ${_sx_gpu_device})
  supportext_add_sources(functional_gpu_unload COMPONENTS GPU)
  target_include_directories(functional_gpu_unload PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
  target_compile_definitions(functional_gpu_unload PRIVATE "SX_GPU_UNLOAD_MODULE=\"$<TARGET_FILE:functional_gpu_unload_module>\"")
  target_link_libraries(functional_gpu_unload PRIVATE ${CMAKE_DL_LIBS})
  add_dependencies(functional_gpu_unload functional_gpu_unload_module)
  target_link_libraries(functional_gpu_unload PRIVATE Threads::Threads) # (GateWatchdog, gpu_runtime_device.h)
  set_tests_properties(functional_gpu_unload PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: " TIMEOUT 900) # (as functional_gpu_runtime: the program builds)
endif()
# functional_gpu_runtime_cuda and functional_gpu_unload_cuda: the same programs with the component GPU_CUDA, on a
# CUDA device (gpu_runtime_cuda.cpp: the primary context of device 0, or of SX_CUDA_DEVICE, and a stream standing in
# for the host's), the kernels compiled as the component compiles them (clang to PTX, or nvcc with
# SUPPORTEXT_USE_NVCC) and checked against the C++ reference build as on the other devices, LLVM libc's float math
# included; defined with -DSX_GPU_CUDA=ON (an error without that compiler: cmake/SupportExt.cmake, GPU_CUDA), never
# on Apple's platforms, and the unload test not on Windows; "SKIPPED: " without a CUDA driver or device (a failure with
# SX_GPU_REQUIRE_DEVICE=1, which the Linux x86-64 and MSYS2 CI jobs set; the cuda CI job sets SX_GPU_CUDA but not
# SX_GPU_REQUIRE_DEVICE, so these tests skip there, and it checks that they skip for want of a driver)
option(SX_GPU_CUDA "the CUDA tests (functional_gpu_runtime_cuda, functional_gpu_unload_cuda)" OFF)
if(SX_GPU_CUDA AND NOT APPLE)
  sx_test_program(functional_gpu_runtime_cuda gpu_runtime.cpp gpu_runtime_cuda.cpp)
  supportext_add_sources(functional_gpu_runtime_cuda COMPONENTS GPU GPU_CUDA GPU_REFERENCE)
  supportext_gpu_kernels(functional_gpu_runtime_cuda sxGPUTestKernels SOURCES gpu_test_kernels.h
                         INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}")
  target_include_directories(functional_gpu_runtime_cuda PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
  target_link_libraries(functional_gpu_runtime_cuda PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
  sx_test_optimise(functional_gpu_runtime_cuda)
  set_tests_properties(functional_gpu_runtime_cuda PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: " TIMEOUT 900
                       ENVIRONMENT "SX_GPU_DEVICE_REPORT=gpu_device_report_cuda.json")
  add_test(NAME functional_gpu_runtime_cuda_disabled COMMAND functional_gpu_runtime_cuda --disabled)
  set_tests_properties(functional_gpu_runtime_cuda_disabled PROPERTIES ENVIRONMENT "OFXS_GPU_DISABLE=OpenCL, CUDA"
                       FIXTURES_REQUIRED functional_gpu_runtime_cuda)
  # the PTX compile is up to date once built: its depfile names the command's output (with Ninja, the only generator
  # that reads depfiles here); a dry run of the target then has no work
  if(CMAKE_GENERATOR MATCHES "Ninja")
    add_test(NAME functional_gpu_runtime_cuda_ptx_uptodate
             COMMAND "${CMAKE_COMMAND}" --build "${CMAKE_BINARY_DIR}" --target functional_gpu_runtime_cuda -- -n -d explain)
    set_tests_properties(functional_gpu_runtime_cuda_ptx_uptodate PROPERTIES PASS_REGULAR_EXPRESSION "no work to do"
                         FAIL_REGULAR_EXPRESSION "ptx" RESOURCE_LOCK sx_build_tree
                         FIXTURES_REQUIRED functional_gpu_runtime_cuda)
  endif()
  # functional_gpu_ptx: what the PTX that the plug-ins ship is made of, that it is what they embed, decompressed, and
  # that it is the same whatever the build machine, Windows included (../ptx/check.cmake); needs no device (Ninja: the depfiles)
  if(CMAKE_GENERATOR MATCHES "Ninja" AND NOT SUPPORTEXT_USE_NVCC)
    add_test(NAME functional_gpu_ptx
             COMMAND "${CMAKE_COMMAND}" "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/gpu_ptx" "-DCXX=${CMAKE_CXX_COMPILER}"
                     "-DCLANG=${SUPPORTEXT_CUDA_CLANG}" -P "${CMAKE_CURRENT_SOURCE_DIR}/../ptx/check.cmake")
  endif()
endif()
if(SX_GPU_CUDA AND NOT APPLE AND NOT WIN32) # (the unload test is a POSIX one: dlclose)
  sx_test_module(functional_gpu_unload_cuda_module gpu_unload_module.cpp)
  supportext_add_sources(functional_gpu_unload_cuda_module COMPONENTS GPU GPU_CUDA)
  supportext_gpu_kernels(functional_gpu_unload_cuda_module sxGPUTestKernels SOURCES gpu_test_kernels.h
                         INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}")
  set_target_properties(functional_gpu_unload_cuda_module PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
  target_link_options(functional_gpu_unload_cuda_module PRIVATE "LINKER:--version-script=${_sx_gpu_unload_exports}")
  set_property(TARGET functional_gpu_unload_cuda_module APPEND PROPERTY LINK_DEPENDS "${_sx_gpu_unload_exports}")
  sx_test_program(functional_gpu_unload_cuda gpu_unload.cpp gpu_runtime_cuda.cpp)
  supportext_add_sources(functional_gpu_unload_cuda COMPONENTS GPU GPU_CUDA)
  target_include_directories(functional_gpu_unload_cuda PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
  target_compile_definitions(functional_gpu_unload_cuda PRIVATE "SX_GPU_UNLOAD_MODULE=\"$<TARGET_FILE:functional_gpu_unload_cuda_module>\"")
  target_link_libraries(functional_gpu_unload_cuda PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
  add_dependencies(functional_gpu_unload_cuda functional_gpu_unload_cuda_module)
  set_tests_properties(functional_gpu_unload_cuda PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: " TIMEOUT 900)
endif()
if(SX_GPU_CUDA AND NOT APPLE AND NOT WIN32) # (LD_LIBRARY_PATH)
  # functional_gpu_runtime_cuda_driver, _old, _lacks and _nodevice: a CUDA render where the driver doesn't load says why
  # (gpu_cuda_driver.cpp), with a stand-in libcuda.so.1: a file that is no library, a driver of CUDA 11.8, one of
  # CUDA 12.4 that lacks a function, and one without a device; needs no driver
  sx_test_program(functional_gpu_runtime_cuda_driver gpu_cuda_driver.cpp)
  supportext_add_sources(functional_gpu_runtime_cuda_driver COMPONENTS GPU GPU_CUDA)
  target_link_libraries(functional_gpu_runtime_cuda_driver PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
  set(_sx_standin "${CMAKE_CURRENT_BINARY_DIR}/cuda_standin")
  file(WRITE "${_sx_standin}/none/libcuda.so.1" "not a library\n")
  foreach(_d old lacks nodevice)
    add_library(sx_cuda_standin_${_d} SHARED gpu_cuda_driver_standin.cpp)
    set_target_properties(sx_cuda_standin_${_d} PROPERTIES OUTPUT_NAME cuda SOVERSION 1 LIBRARY_OUTPUT_DIRECTORY "${_sx_standin}/${_d}")
    target_compile_definitions(sx_cuda_standin_${_d} PRIVATE SX_CUDA_VERSION=$<IF:$<STREQUAL:${_d},old>,11080,12040>)
    add_dependencies(functional_gpu_runtime_cuda_driver sx_cuda_standin_${_d})
  endforeach()
  target_compile_definitions(sx_cuda_standin_nodevice PRIVATE SX_ALL_FUNCTIONS)
  set_property(TEST functional_gpu_runtime_cuda_driver PROPERTY ENVIRONMENT "LD_LIBRARY_PATH=${_sx_standin}/none")
  add_test(NAME functional_gpu_runtime_cuda_driver_old
           COMMAND functional_gpu_runtime_cuda_driver "too old: it supports CUDA 11.8, and CUDA 12.0")
  add_test(NAME functional_gpu_runtime_cuda_driver_lacks
           COMMAND functional_gpu_runtime_cuda_driver "which supports CUDA 12.4, lacks the function cuInit")
  add_test(NAME functional_gpu_runtime_cuda_driver_nodevice
           COMMAND functional_gpu_runtime_cuda_driver "cuInit error 100")
  foreach(_d old lacks nodevice)
    set_tests_properties(functional_gpu_runtime_cuda_driver_${_d} PROPERTIES FIXTURES_REQUIRED functional_gpu_runtime_cuda_driver
                         ENVIRONMENT "LD_LIBRARY_PATH=${_sx_standin}/${_d}")
  endforeach()
endif()
if(SX_GPU_CUDA AND NOT APPLE)
  # functional_objects_gpu_cuda: functional_objects_gpu (4c above) with GPU_CUDA, on the same shared objects; no device
  sx_test_program(functional_objects_gpu_cuda objects_gpu.cpp)
  supportext_add_sources(functional_objects_gpu_cuda OBJECTS functional_objects
                         COMPONENTS THREADS TRANSFORM3X3 TRANSFORM3X3_GPU GPU_CUDA)
  target_compile_definitions(functional_objects_gpu_cuda PRIVATE SX_OBJECTS_GPU=1 SX_OBJECTS_CUDA=1)
endif()
# functional_gpu_runtime_hip and functional_gpu_unload_hip: the same programs with the component GPU_HIP, on a HIP
# device (gpu_runtime_hip.cpp), with the provisional HIP properties (OFXS_GPU_PROVISIONAL_APIS, which only tests
# define); defined with -DSX_GPU_HIP=ON. With SUPPORTEXT_HIP_PLATFORM nvidia, HIP's NVIDIA platform has no runtime
# library: the tests load sx_hip_nvidia_shim, a libamdhip64.so.7 made of HIP's NVIDIA headers over the CUDA runtime
# and driver (gpu_hip_nvidia_shim_*.cpp), which they find through LD_LIBRARY_PATH; on AMD, ROCm's runtime.
# "SKIPPED: " without a HIP runtime or device
option(SX_GPU_HIP "the HIP tests (functional_gpu_runtime_hip, functional_gpu_unload_hip)" OFF)
if(SX_GPU_HIP AND NOT APPLE AND NOT WIN32)
  set(_sx_hip_env "")
  if(SUPPORTEXT_HIP_PLATFORM STREQUAL "nvidia")
    if(NOT SUPPORTEXT_USE_NVCC OR NOT SUPPORTEXT_NVCC OR NOT SUPPORTEXT_HIP_INCLUDE_DIR)
      message(FATAL_ERROR "SX_GPU_HIP on NVIDIA needs SUPPORTEXT_USE_NVCC, SUPPORTEXT_NVCC and SUPPORTEXT_HIP_INCLUDE_DIR")
    endif()
    get_filename_component(_sx_cuda "${SUPPORTEXT_NVCC}" DIRECTORY)
    get_filename_component(_sx_cuda "${_sx_cuda}" DIRECTORY)
    find_library(SX_CUDART_STATIC cudart_static HINTS "${_sx_cuda}/lib64" "${_sx_cuda}/lib" NO_DEFAULT_PATH REQUIRED)
    find_library(SX_CUDA_DRIVER cuda HINTS "${_sx_cuda}/lib64/stubs" "${_sx_cuda}/lib/stubs" REQUIRED)
    add_library(sx_hip_nvidia_shim SHARED gpu_hip_nvidia_shim_impl.cpp gpu_hip_nvidia_shim_exports.cpp)
    set_target_properties(sx_hip_nvidia_shim PROPERTIES OUTPUT_NAME amdhip64 SOVERSION 7
                          LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/hip_nvidia_shim"
                          CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
    set_source_files_properties(gpu_hip_nvidia_shim_impl.cpp PROPERTIES COMPILE_OPTIONS "-w") # (HIP's headers)
    target_compile_definitions(sx_hip_nvidia_shim PRIVATE __HIP_PLATFORM_NVCC__= __HIP_PLATFORM_NVIDIA__=)
    target_include_directories(sx_hip_nvidia_shim SYSTEM PRIVATE "${SUPPORTEXT_HIP_INCLUDE_DIR}" "${_sx_cuda}/include")
    target_link_libraries(sx_hip_nvidia_shim PRIVATE "${SX_CUDART_STATIC}" "${SX_CUDA_DRIVER}" Threads::Threads
                          ${CMAKE_DL_LIBS} rt)
    set(_sx_hip_env "LD_LIBRARY_PATH=${CMAKE_CURRENT_BINARY_DIR}/hip_nvidia_shim")
  endif()
  sx_test_program(functional_gpu_runtime_hip gpu_runtime.cpp gpu_runtime_hip.cpp)
  supportext_add_sources(functional_gpu_runtime_hip COMPONENTS GPU GPU_HIP GPU_REFERENCE)
  supportext_gpu_kernels(functional_gpu_runtime_hip sxGPUTestKernels SOURCES gpu_test_kernels.h
                         INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}")
  target_compile_definitions(functional_gpu_runtime_hip PRIVATE OFXS_GPU_PROVISIONAL_APIS=1)
  target_include_directories(functional_gpu_runtime_hip PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
  target_link_libraries(functional_gpu_runtime_hip PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
  sx_test_optimise(functional_gpu_runtime_hip)
  set_tests_properties(functional_gpu_runtime_hip PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: " TIMEOUT 900
                       ENVIRONMENT "SX_GPU_DEVICE_REPORT=gpu_device_report_hip.json;${_sx_hip_env}")
  add_test(NAME functional_gpu_runtime_hip_disabled COMMAND functional_gpu_runtime_hip --disabled)
  set_tests_properties(functional_gpu_runtime_hip_disabled PROPERTIES ENVIRONMENT "OFXS_GPU_DISABLE=OpenCL, HIP;${_sx_hip_env}"
                       FIXTURES_REQUIRED functional_gpu_runtime_hip)
  sx_test_module(functional_gpu_unload_hip_module gpu_unload_module.cpp)
  supportext_add_sources(functional_gpu_unload_hip_module COMPONENTS GPU GPU_HIP)
  supportext_gpu_kernels(functional_gpu_unload_hip_module sxGPUTestKernels SOURCES gpu_test_kernels.h
                         INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}")
  target_compile_definitions(functional_gpu_unload_hip_module PRIVATE OFXS_GPU_PROVISIONAL_APIS=1)
  set_target_properties(functional_gpu_unload_hip_module PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
  target_link_options(functional_gpu_unload_hip_module PRIVATE "LINKER:--version-script=${_sx_gpu_unload_exports}")
  set_property(TARGET functional_gpu_unload_hip_module APPEND PROPERTY LINK_DEPENDS "${_sx_gpu_unload_exports}")
  sx_test_program(functional_gpu_unload_hip gpu_unload.cpp gpu_runtime_hip.cpp)
  supportext_add_sources(functional_gpu_unload_hip COMPONENTS GPU GPU_HIP)
  target_compile_definitions(functional_gpu_unload_hip PRIVATE OFXS_GPU_PROVISIONAL_APIS=1
                             "SX_GPU_UNLOAD_MODULE=\"$<TARGET_FILE:functional_gpu_unload_hip_module>\"")
  target_include_directories(functional_gpu_unload_hip PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
  target_link_libraries(functional_gpu_unload_hip PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
  add_dependencies(functional_gpu_unload_hip functional_gpu_unload_hip_module)
  set_tests_properties(functional_gpu_unload_hip PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: " TIMEOUT 900
                       ENVIRONMENT "${_sx_hip_env}")
  if(TARGET sx_hip_nvidia_shim)
    add_dependencies(functional_gpu_runtime_hip sx_hip_nvidia_shim)
    add_dependencies(functional_gpu_unload_hip sx_hip_nvidia_shim)
  endif()
endif()
# functional_gpu_runtime_sycl and functional_gpu_unload_sycl: the same programs with the component GPU_SYCL, on a
# SYCL GPU (gpu_runtime_sycl.cpp), and functional_gpu_runtime_sycl_cpu on a SYCL CPU device (SX_SYCL_DEVICE=cpu),
# with the provisional SYCL properties (OFXS_GPU_PROVISIONAL_APIS, which only tests define); defined with
# -DSX_GPU_SYCL=ON, in a build whose C++ compiler is the clang that AdaptiveCpp was built with (acpp compiles every
# source of these targets). "SKIPPED: " without a SYCL device
option(SX_GPU_SYCL "the SYCL tests (functional_gpu_runtime_sycl, functional_gpu_unload_sycl)" OFF)
if(SX_GPU_SYCL AND NOT APPLE AND NOT WIN32)
  sx_test_program(functional_gpu_runtime_sycl gpu_runtime.cpp gpu_runtime_sycl.cpp)
  supportext_add_sources(functional_gpu_runtime_sycl COMPONENTS GPU GPU_SYCL GPU_REFERENCE)
  supportext_gpu_kernels(functional_gpu_runtime_sycl sxGPUTestKernels SOURCES gpu_test_kernels.h
                         INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}")
  target_compile_definitions(functional_gpu_runtime_sycl PRIVATE OFXS_GPU_PROVISIONAL_APIS=1)
  target_include_directories(functional_gpu_runtime_sycl PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
  target_link_libraries(functional_gpu_runtime_sycl PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
  sx_test_optimise(functional_gpu_runtime_sycl)
  set_tests_properties(functional_gpu_runtime_sycl PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: " TIMEOUT 900
                       ENVIRONMENT "SX_GPU_DEVICE_REPORT=gpu_device_report_sycl.json")
  add_test(NAME functional_gpu_runtime_sycl_cpu COMMAND functional_gpu_runtime_sycl)
  set_tests_properties(functional_gpu_runtime_sycl_cpu PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: " TIMEOUT 900
                       ENVIRONMENT "SX_SYCL_DEVICE=cpu;SX_GPU_DEVICE_REPORT=gpu_device_report_sycl_cpu.json")
  add_test(NAME functional_gpu_runtime_sycl_disabled COMMAND functional_gpu_runtime_sycl --disabled)
  set_tests_properties(functional_gpu_runtime_sycl_disabled PROPERTIES ENVIRONMENT "OFXS_GPU_DISABLE=OpenCL, SYCL"
                       FIXTURES_REQUIRED functional_gpu_runtime_sycl)
  sx_test_module(functional_gpu_unload_sycl_module gpu_unload_module.cpp)
  supportext_add_sources(functional_gpu_unload_sycl_module COMPONENTS GPU GPU_SYCL)
  supportext_gpu_kernels(functional_gpu_unload_sycl_module sxGPUTestKernels SOURCES gpu_test_kernels.h
                         INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}")
  target_compile_definitions(functional_gpu_unload_sycl_module PRIVATE OFXS_GPU_PROVISIONAL_APIS=1)
  set_target_properties(functional_gpu_unload_sycl_module PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
  target_link_options(functional_gpu_unload_sycl_module PRIVATE "LINKER:--version-script=${_sx_gpu_unload_exports}")
  set_property(TARGET functional_gpu_unload_sycl_module APPEND PROPERTY LINK_DEPENDS "${_sx_gpu_unload_exports}")
  sx_test_program(functional_gpu_unload_sycl gpu_unload.cpp gpu_runtime_sycl.cpp)
  supportext_add_sources(functional_gpu_unload_sycl COMPONENTS GPU GPU_SYCL)
  target_compile_definitions(functional_gpu_unload_sycl PRIVATE OFXS_GPU_PROVISIONAL_APIS=1
                             "SX_GPU_UNLOAD_MODULE=\"$<TARGET_FILE:functional_gpu_unload_sycl_module>\"")
  target_include_directories(functional_gpu_unload_sycl PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
  target_link_libraries(functional_gpu_unload_sycl PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
  add_dependencies(functional_gpu_unload_sycl functional_gpu_unload_sycl_module)
  set_tests_properties(functional_gpu_unload_sycl PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: " TIMEOUT 900)
  add_test(NAME functional_gpu_unload_sycl_cpu COMMAND functional_gpu_unload_sycl)
  set_tests_properties(functional_gpu_unload_sycl_cpu PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: " TIMEOUT 900
                       ENVIRONMENT "SX_SYCL_DEVICE=cpu")
endif()
# functional_gpu_no_objc: on macOS, the binaries that link the component GPU have no Objective-C metadata (no __objc_*
# section in otool -l), which can keep an image loaded (dyld never unloads a dylib that has it, and plugin-unload-test
# then reports "unload not checked"): the Metal backend is C++ over the Objective-C runtime's C API
if(APPLE)
  find_program(SX_OTOOL NAMES otool DOC "otool, for functional_gpu_no_objc")
  if(SX_OTOOL)
    add_test(NAME functional_gpu_no_objc
             COMMAND "${CMAKE_COMMAND}" "-DOTOOL=${SX_OTOOL}"
                     "-DBINARIES=$<TARGET_FILE:functional_gpu_unload_module>;$<TARGET_FILE:functional_gpu_plugin>"
                     -P "${CMAKE_CURRENT_SOURCE_DIR}/no_objc.cmake")
    set_tests_properties(functional_gpu_no_objc PROPERTIES FIXTURES_REQUIRED "functional_gpu_unload_module;functional_gpu_plugin")
    add_test(NAME functional_ogl_render_no_objc
             COMMAND "${CMAKE_COMMAND}" "-DOTOOL=${SX_OTOOL}" "-DBINARIES=$<TARGET_FILE:functional_ogl_render_plugin>"
                     -P "${CMAKE_CURRENT_SOURCE_DIR}/no_objc.cmake")
    set_tests_properties(functional_ogl_render_no_objc PROPERTIES FIXTURES_REQUIRED functional_ogl_render_plugin)
  else()
    message(STATUS "functional_gpu_no_objc, functional_ogl_render_no_objc: no otool, not defined")
  endif()
endif()
# functional_gpu_resample_device: the same checks with the kernel on the device (Metal on Apple's platforms, OpenCL
# elsewhere, as functional_gpu_runtime), the launches one at a time and the comparisons on 4 threads, as
# functional_gpu_resample's; "SKIPPED: "
# without a device (a failure with SX_GPU_REQUIRE_DEVICE=1). Its --study mode adds the kernel's time per launch.
# functional_gpu_resample_device_cuda, _hip and _sycl: the same program with the components GPU_CUDA, GPU_HIP and
# GPU_SYCL, on the devices of functional_gpu_runtime_cuda, _hip and _sycl, defined with SX_GPU_CUDA, SX_GPU_HIP and
# SX_GPU_SYCL as they are; each writes its own report (gpu_resample_device_report_<backend>.json)
set(_sx_resample_devices "|${_sx_gpu_device}|")
if(SX_GPU_CUDA AND NOT APPLE)
  list(APPEND _sx_resample_devices "_cuda|gpu_runtime_cuda.cpp|GPU_CUDA")
endif()
if(NOT APPLE AND NOT WIN32)
  if(SX_GPU_HIP)
    list(APPEND _sx_resample_devices "_hip|gpu_runtime_hip.cpp|GPU_HIP")
  endif()
  if(SX_GPU_SYCL)
    list(APPEND _sx_resample_devices "_sycl|gpu_runtime_sycl.cpp|GPU_SYCL")
  endif()
endif()
foreach(_d IN LISTS _sx_resample_devices)
  string(REPLACE "|" ";" _d "${_d}")
  list(GET _d 0 _suffix)
  list(GET _d 1 _file)
  list(LENGTH _d _n)
  set(_component "")
  if(_n GREATER 2)
    list(GET _d 2 _component)
  endif()
  set(_t functional_gpu_resample_device${_suffix})
  sx_test_program(${_t} gpu_resample.cpp ${_file})
  supportext_add_sources(${_t} COMPONENTS GPU ${_component} GPU_REFERENCE)
  set(_k "${SX_SUPPORTEXT_DIR}/gpu/ofxsGPUTransform")
  supportext_gpu_kernels(${_t} sxGPUResampleKernels
                         SOURCES "${_k}None.h" "${_k}Super.h" "${_k}Exact.h" "${_k}Feline.h" "${_k}Rows.h")
  target_compile_definitions(${_t} PRIVATE SX_RESAMPLE_DEVICE=1)
  if(_component MATCHES "GPU_HIP|GPU_SYCL")
    target_compile_definitions(${_t} PRIVATE OFXS_GPU_PROVISIONAL_APIS=1)
  endif()
  target_include_directories(${_t} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
  target_link_libraries(${_t} PRIVATE Threads::Threads ${CMAKE_DL_LIBS}) # (GateWatchdog, gpu_runtime_device.h)
  sx_test_optimise(${_t})
  set(_env "SX_GPU_RESAMPLE_REPORT=gpu_resample_device_report${_suffix}.json;SX_GPU_RESAMPLE_THREADS=4")
  if(_component STREQUAL "GPU_HIP")
    string(APPEND _env ";${_sx_hip_env}")
    if(TARGET sx_hip_nvidia_shim)
      add_dependencies(${_t} sx_hip_nvidia_shim)
    endif()
  endif()
  set_tests_properties(${_t} PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: " TIMEOUT 900 PROCESSORS 4 ENVIRONMENT "${_env}")
  # functional_gpu_transform3x3_device${_suffix}, on the same device (below)
  set(_t3 functional_gpu_transform3x3_device${_suffix})
  sx_test_program(${_t3} gpu_transform3x3.cpp ${_file})
  supportext_add_sources(${_t3} COMPONENTS GPU ${_component} TRANSFORM3X3 TRANSFORM3X3_GPU GPU_REFERENCE)
  target_compile_definitions(${_t3} PRIVATE SX_TRANSFORM3X3_DEVICE=1)
  if(_component STREQUAL "GPU_CUDA")
    target_compile_definitions(${_t3} PRIVATE SX_TRANSFORM3X3_CUDA=1 $<$<NOT:$<BOOL:${SUPPORTEXT_USE_NVCC}>>:SX_TRANSFORM3X3_PTX="${CMAKE_CURRENT_BINARY_DIR}/supportext_gpu_kernels/${_t3}_ofxsTransform3x3Kernels">)
  endif()
  if(_component MATCHES "GPU_HIP|GPU_SYCL")
    target_compile_definitions(${_t3} PRIVATE OFXS_GPU_PROVISIONAL_APIS=1)
  endif()
  target_include_directories(${_t3} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
  target_link_libraries(${_t3} PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
  sx_test_optimise(${_t3})
  if(TARGET sx_hip_nvidia_shim AND _component STREQUAL "GPU_HIP")
    add_dependencies(${_t3} sx_hip_nvidia_shim)
  endif()
  set_tests_properties(${_t3} PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: " TIMEOUT 900 PROCESSORS 4 ENVIRONMENT "${_env}")
endforeach()
# functional_gpu_transform3x3: Transform3x3's GPU render (gpu/ofxsGPUTransform3x3.h) in the C++ reference build against
# its CPU render: the motion blur against renderRowsMotionBlur's loop, its ties at another count of samples bounded
# (doc/gpu-filters.md, Section 8.2), its batches, and the copy of a pixel map (gpu_transform3x3.cpp); built with -O2, on
# 4 threads under ctest. functional_gpu_transform3x3_device (and _cuda, _hip, _sycl, as functional_gpu_resample_device):
# the same on the device, and the entry point transform3x3ProcessGPU (component TRANSFORM3X3_GPU)
sx_test_program(functional_gpu_transform3x3 gpu_transform3x3.cpp)
supportext_add_sources(functional_gpu_transform3x3 COMPONENTS TRANSFORM3X3 GPU_REFERENCE)
target_include_directories(functional_gpu_transform3x3 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(functional_gpu_transform3x3 PRIVATE Threads::Threads)
sx_test_optimise(functional_gpu_transform3x3)
set_tests_properties(functional_gpu_transform3x3 PROPERTIES PROCESSORS 4 ENVIRONMENT "SX_GPU_RESAMPLE_THREADS=4")
sx_test_program(functional_choice_by_id choice_by_id.cpp)
supportext_add_sources(functional_choice_by_id COMPONENTS SHUTTER RAMP TRANSFORM_INTERACT GENERATOR)
# the threads case runs the fake host's std::thread suite (SxMock::setThreads)
find_package(Threads REQUIRED)
target_link_libraries(functional_transform3x3_paths PRIVATE Threads::Threads)

# functional_ogl_render: renders in the host's contexts that this system can make (OpenGL 2.1 or compatibility, and core
# profile), for each kind that a plug-in can ask for (component OGL_RENDER): exact values both ways, the host's OpenGL
# state and current context restored; and the loader, in contexts of several versions (see ogl_render.cpp).
# "SKIPPED: " where the system can't make a context of OpenGL 2.1 or later (Windows without a driver or Mesa), unless the
# environment variable SX_GL_REQUIRE_CONTEXT names the contexts that it is expected to make. In its own directory, where the
# MinGW job puts Mesa's opengl32.dll: the other programs keep the system's.
sx_test_program(functional_ogl_render ogl_render.cpp)
supportext_add_sources(functional_ogl_render COMPONENTS OGL_RENDER)
target_compile_definitions(functional_ogl_render PRIVATE $<$<BOOL:${APPLE}>:GL_SILENCE_DEPRECATION>)
target_link_libraries(functional_ogl_render PRIVATE Threads::Threads)
set_target_properties(functional_ogl_render PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ogl_render")
set_tests_properties(functional_ogl_render PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: ")
# the same with a core-profile context as the first one that the loader sees
add_test(NAME functional_ogl_render_core_first COMMAND functional_ogl_render core_first)
set_tests_properties(functional_ogl_render_core_first PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: "
                     FIXTURES_REQUIRED functional_ogl_render)
# the renders alone: the first core-profile context is then the one that OGL_RENDER makes, and loads the functions of
if(APPLE)
  add_test(NAME functional_ogl_render_no_loader COMMAND functional_ogl_render no_loader)
  set_tests_properties(functional_ogl_render_no_loader PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: "
                       FIXTURES_REQUIRED functional_ogl_render)
endif()
# the same with Mesa's OpenGL 2.1, where a core profile is refused and the functions of OpenGL 3 are null pointers
if(UNIX AND NOT APPLE)
  add_test(NAME functional_ogl_render_2_1 COMMAND functional_ogl_render)
  set_tests_properties(functional_ogl_render_2_1 PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: "
                       FIXTURES_REQUIRED functional_ogl_render ENVIRONMENT "MESA_GL_VERSION_OVERRIDE=2.1")
endif()

# functional_pin_library: OFX::ofxsPinLibraryOf() (component PIN_LIBRARY) keeps a library loaded after the module that
# pinned it is unloaded, while the module itself unloads; without the pin, the library is unloaded with the module (see
# pin_library.cpp). The library is functional_pin_library_target, which only the module uses; the module pins it by
# address, on Windows by DLL name. The module is exported only through its own entry point.
add_library(functional_pin_library_target SHARED pin_library_target.cpp)
ofx_target_optflag(functional_pin_library_target) # the plug-ins' options, as sx_test_module() gives the module
set_target_properties(functional_pin_library_target PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
sx_test_warnings(functional_pin_library_target)
sx_test_module(functional_pin_library_module pin_library_module.cpp)
supportext_add_sources(functional_pin_library_module COMPONENTS PIN_LIBRARY)
sx_expect_components(functional_pin_library_module PIN_LIBRARY)
set_target_properties(functional_pin_library_module PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
target_link_libraries(functional_pin_library_module PRIVATE functional_pin_library_target)
target_compile_definitions(functional_pin_library_module PRIVATE
                           "SX_PIN_TARGET_NAME=\"$<TARGET_FILE_NAME:functional_pin_library_target>\"")
sx_test_program(functional_pin_library pin_library.cpp)
target_compile_definitions(functional_pin_library PRIVATE
                           "SX_PIN_TARGET=\"$<TARGET_FILE:functional_pin_library_target>\""
                           "SX_PIN_TARGET_NAME=\"$<TARGET_FILE_NAME:functional_pin_library_target>\""
                           "SX_PIN_MODULE=\"$<TARGET_FILE:functional_pin_library_module>\""
                           "SX_PIN_MODULE_NAME=\"$<TARGET_FILE_NAME:functional_pin_library_module>\"")
target_link_libraries(functional_pin_library PRIVATE ${CMAKE_DL_LIBS})
add_dependencies(functional_pin_library functional_pin_library_module)

# 8. Every module that is a plug-in (it exports the OFX entry points of the Support library) is
#    unloaded by dlclose() and has no thread-local storage, which macOS never unloads: openfx's
#    plugin-unload-test, through sx_test_unload() (#284). Their components cover every
#    component, so a SupportExt source that brings back a thread_local (as ofxsOverlayDraw.h had,
#    #263) fails. openmp, otherdir, uses_static and sibling_a are not plug-ins (OPENMP or TEXT
#    alone, no OFX::ImageEffect code: no entry points), and are left out.
sx_test_unload(functional_parent functional_position_interact_brings_text functional_transform_interact_brings_text
               functional_all_with_opengl functional_options_inside_components
               functional_option_before_components_two_calls functional_sibling_b functional_gpu_plugin
               functional_ogl_render_plugin)
