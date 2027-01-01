# Consumer tests of cmake/SupportExt.cmake (supportext_add_sources), run by the CI
# (.github/workflows/build-one.yml, the "CMake helper" steps) through ctest:
#   cmake -S tests/cmake -B build -G Ninja -DOPENFX_DIR=<openfx checkout>
#   ctest --test-dir build -R functional_ --output-on-failure
#   ctest --test-dir build -R regression_ --output-on-failure
# The functional test targets are MODULEs linked with undefined symbols forbidden, so that a
# missing SupportExt component or library (OpenGL, dl, threads, TEXT...) fails their build
# (sx_test_module), and test programs that run SupportExt code on a fake host (sx_test_program).
#
#   common/      shared code: sx_test_module(), sx_test_program() and sx_expect_components()
#                (SxTest.cmake), the fake host of the test programs (MockHost.h), and the
#                sources used by several tests. Other repositories' tests may include
#                MockHost.h and SxCheck.h by path, through their SupportExt submodule: a rename
#                or an API change of either needs those updated at the next SupportExt bump
#   functional/  this build: the helper's contracts that the plug-in repositories rely
#                on, and compile and link checks of SupportExt's header APIs. Each
#                target is a test functional_<name> that builds it; the checks of the
#                recorded components run when this project is configured. The test
#                programs that run SupportExt code on a fake host are a test
#                functional_<name>_build that builds them and a test functional_<name>.
#   pocketfft/   supportext_pocketfft()'s threading modes, a separate project configured offline
#                with the unpatched header that this build fetched (functional_pocketfft_modes),
#                and with one target in both modes, which must fail (functional_pocketfft_mixed)
#                pocketfft/thread_local.cmake: the fetch's thread_local check (functional_pocketfft_thread_local)
#                pocketfft/source_line.cmake: the SUPPORTEXT_POCKETFFT_SOURCE line (functional_pocketfft_source)
#   objects/     the errors of supportext_object_library() and supportext_add_sources(OBJECTS), one configure
#                per case (functional_objects_twice, _refused, _static, _noname, _notobjects, _gpustatic, _cudalate)
#   ptx/         the PTX of the CUDA kernels (functional_gpu_ptx, with SX_GPU_CUDA): what it is made of, and that it
#                doesn't depend on the build machine
#   download/    retry.cmake: cmake/SupportExtDownload.cmake's retries and fallback URLs, on file://
#                URLs (functional_download)
#   regression/  contrived layouts that reproduced a specific failure of a past version
#                of the helper (each names the commit it failed with): separate projects,
#                each a test regression_<name> that configures and generates it.
#
# The regression tests also cover contracts that cmake/SupportExt.cmake promises
# (the helper works whatever the consumer's policies, and when called from another directory
# with imported targets the consumer created): never remove one as a bug that can't come back.
#
# The compile check of every SupportExt source is the top-level CMakeLists.txt.
cmake_minimum_required(VERSION 3.16)
# macOS 14.0 deployment target, as the plug-in repositories (VFX Reference Platform CY2027,
# openfx#160); a toolchain file, a cross build or MACOSX_DEPLOYMENT_TARGET take precedence
if(CMAKE_HOST_APPLE AND NOT CMAKE_TOOLCHAIN_FILE AND (NOT CMAKE_SYSTEM_NAME OR CMAKE_SYSTEM_NAME STREQUAL "Darwin") AND NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET AND "$ENV{MACOSX_DEPLOYMENT_TARGET}" STREQUAL "")
  set(CMAKE_OSX_DEPLOYMENT_TARGET 14.0 CACHE STRING "Minimum macOS version")
endif()
project(SupportExtConsumerTests CXX)
if(APPLE)
  enable_language(OBJCXX) # the GPU tests' Metal device (functional/gpu_runtime_metal.mm); the component GPU needs none
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(OPENFX_DIR "" CACHE PATH "openfx checkout (NatronGitHub/openfx)")
if(NOT OPENFX_DIR)
  message(FATAL_ERROR "set -DOPENFX_DIR=<openfx checkout>")
endif()

# openfx first, so that supportext_add_sources() links openfx::Support
add_subdirectory("${OPENFX_DIR}" openfx EXCLUDE_FROM_ALL)

include("${CMAKE_CURRENT_SOURCE_DIR}/common/SxTest.cmake")

enable_testing()

# The functional modules' unload tests (sx_test_unload) need openfx's plugin-unload-test target,
# which openfx doesn't build on Windows: they are then not defined there. The CI sets
# SX_REQUIRE_UNLOAD_TEST on Linux and macOS, so that a missing target fails the configure instead of
# leaving the jobs green with no unload check (#287).
option(SX_REQUIRE_UNLOAD_TEST "make a missing plugin-unload-test target (openfx) a configure error, instead of not defining the unload tests" OFF)
# The twin tests (functional_sector_star_twin, functional_grain_fit_twin) need a Python 3, with numpy for the grain
# fit's: without one they are not defined. Every CI job but the CUDA one (which runs only the CUDA tests) sets
# SX_REQUIRE_TWINS, so that a Python or numpy that its setup failed to install fails the configure instead of leaving
# the job green without the twins.
option(SX_REQUIRE_TWINS "make a missing Python 3 (with numpy) of the twin tests a configure error, instead of not defining them" OFF)

add_subdirectory(functional)

# pocketfft/: supportext_pocketfft()'s modes, configured with the unpatched header that the functional
# tree's GRAINFIT fetched (kept in <build>/pocketfft/original), so that it needs no network
get_property(_sx_pocketfft_include GLOBAL PROPERTY SUPPORTEXT_POCKETFFT_INCLUDE_DIR)
if(NOT _sx_pocketfft_include)
  message(FATAL_ERROR "tests/cmake: the pocketfft tests need the header that the functional tree's GRAINFIT "
                      "fetches, but SUPPORTEXT_POCKETFFT_INCLUDE_DIR is empty: add_subdirectory(functional) "
                      "must come first and use GRAINFIT")
endif()
get_filename_component(_sx_pocketfft_dir "${_sx_pocketfft_include}" DIRECTORY)
foreach(_mode modes mixed)
  set(_mixed OFF)
  if(_mode STREQUAL "mixed")
    set(_mixed ON)
  endif()
  add_test(NAME functional_pocketfft_${_mode}
           COMMAND "${CMAKE_COMMAND}" -S "${CMAKE_CURRENT_SOURCE_DIR}/pocketfft"
                   -B "${CMAKE_CURRENT_BINARY_DIR}/pocketfft_test/${_mode}" -G "${CMAKE_GENERATOR}"
                   "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
                   "-DSUPPORTEXT_POCKETFFT=${_sx_pocketfft_dir}/original/pocketfft_hdronly.h"
                   "-DSX_POCKETFFT_MIXED=${_mixed}")
endforeach()
set_tests_properties(functional_pocketfft_mixed PROPERTIES
                     PASS_REGULAR_EXPRESSION "MULTITHREADING OFF, not ON")
add_test(NAME functional_pocketfft_thread_local
         COMMAND "${CMAKE_COMMAND}" "-DHEADER=${_sx_pocketfft_dir}/original/pocketfft_hdronly.h"
                 "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/pocketfft_test/thread_local"
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/pocketfft/thread_local.cmake")
set_tests_properties(functional_pocketfft_thread_local PROPERTIES
                     PASS_REGULAR_EXPRESSION "pocketfft_hdronly.h with one added has thread_local")
# objects/: the errors of supportext_object_library() and supportext_add_sources(OBJECTS), one configure per case,
# each passing on its message, whose words CMake may wrap onto several lines
set(_objects_twice "already has the component SHUTTER")
set(_objects_refused "the component GRAINFIT can't be shared")
# (a ';' would split the list of regexes in two: "." stands for it)
set(_objects_static "is a STATIC_LIBRARY. OBJECTS needs a MODULE")
set(_objects_noname "OBJECTS needs the name of an object library")
set(_objects_notobjects "is not an object library")
set(_objects_gpustatic "is a STATIC_LIBRARY, whose link would leave out the object that registers the GPU render")
if(APPLE)
  set(_objects_cudalate "CUDA is not built on Apple's platforms")
else()
  set(_objects_cudalate "call it before supportext_gpu_kernels..")
endif()
foreach(_case twice refused static noname notobjects gpustatic cudalate)
  add_test(NAME functional_objects_${_case}
           COMMAND "${CMAKE_COMMAND}" -S "${CMAKE_CURRENT_SOURCE_DIR}/objects"
                   -B "${CMAKE_CURRENT_BINARY_DIR}/objects_test/${_case}" -G "${CMAKE_GENERATOR}"
                   "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}" "-DCASE=${_case}")
  string(REPLACE " " "[ \t\r\n]+" _re "${_objects_${_case}}")
  set_tests_properties(functional_objects_${_case} PROPERTIES PASS_REGULAR_EXPRESSION "${_re}")
endforeach()
# GRAINFIT is refused before its setup: objects/ replaces supportext_pocketfft() with this error
set_tests_properties(functional_objects_refused PROPERTIES FAIL_REGULAR_EXPRESSION "supportext_pocketfft ran")
add_test(NAME functional_pocketfft_source
         COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_SOURCE_DIR}/pocketfft/source_line.cmake")
add_test(NAME functional_download
         COMMAND "${CMAKE_COMMAND}" "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/download_test"
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/download/retry.cmake")

# regression/<name>: configured and generated with this CMake (oldpolicy: with a CMake 3, see
# below), generator and compiler, in a build directory of its own. A test whose layout needs a
# later CMake prints "SKIPPED: <why>", only right before its return(): ctest reports a test that
# prints it as skipped, even if it fails afterwards.
# oldpolicy declares cmake_minimum_required(VERSION 3.1), which CMake 4 rejects (policy versions
# below 3.5 were removed): it runs with SX_CMAKE3 if it is set (and fails if SX_CMAKE3 is not a
# CMake 3.x), else with this CMake if it is 3.x. Every CI job (Linux, macOS, MSVC and the weekly
# MSYS2) installs CMake 3.31 from PyPI for it, passes it as SX_CMAKE3 and sets SX_REQUIRE_CMAKE3,
# so that it runs with that CMake, or fails, whatever the runner's CMake (#275); elsewhere,
# without a CMake 3, it is disabled.
set(SX_CMAKE3 "" CACHE FILEPATH "a CMake 3.x executable for regression_oldpolicy (else this CMake, if it is 3.x)")
option(SX_REQUIRE_CMAKE3 "make regression_oldpolicy fail, instead of disabling it, without a CMake 3.x" OFF)
# SX_REQUIRE_VECTOR_KERNEL (CI's GCC and clang jobs): functional_vector_identity fails if its vector build has
# the float RGBA vector type off (OFXS_FILTER_HAS_D4, ofxsFilter.h), so that the job really compares it
option(SX_REQUIRE_VECTOR_KERNEL "make functional_vector_identity fail if the vector type is off in its vector build" OFF)
set(_sx_cmake3 "")
if(SX_CMAKE3)
  # used even if it is not a CMake 3.x (a failed install in CI): the test then fails
  set(_sx_cmake3 "${SX_CMAKE3}")
  execute_process(COMMAND "${SX_CMAKE3}" --version OUTPUT_VARIABLE _sx_cmake3_version RESULT_VARIABLE _sx_cmake3_result)
  if(NOT (_sx_cmake3_result EQUAL 0 AND _sx_cmake3_version MATCHES "^cmake version 3[.]"))
    message(WARNING "SX_CMAKE3 (${SX_CMAKE3}) is not a CMake 3.x: regression_oldpolicy will fail")
  endif()
elseif(CMAKE_VERSION VERSION_LESS 4)
  set(_sx_cmake3 "${CMAKE_COMMAND}")
endif()
foreach(_name visibility visibility_late visibility_twice oldpolicy)
  set(_cmake "${CMAKE_COMMAND}")
  if(_name STREQUAL "oldpolicy" AND _sx_cmake3)
    set(_cmake "${_sx_cmake3}")
  endif()
  add_test(NAME regression_${_name}
           COMMAND "${_cmake}" -S "${CMAKE_CURRENT_SOURCE_DIR}/regression/${_name}"
                   -B "${CMAKE_CURRENT_BINARY_DIR}/regression/${_name}"
                   -G "${CMAKE_GENERATOR}" "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}")
  set_tests_properties(regression_${_name} PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: ")
endforeach()
if(_sx_cmake3)
  message(STATUS "regression_oldpolicy runs with ${_sx_cmake3}")
elseif(SX_REQUIRE_CMAKE3)
  # run by this CMake, which rejects the 3.1 policies: the test fails, with CMake's error
  message(STATUS "regression_oldpolicy will fail: SX_REQUIRE_CMAKE3 is set, but there is no CMake 3.x (SX_CMAKE3)")
else()
  message(STATUS "regression_oldpolicy is disabled: CMake 4 rejects its 3.1 policies, and SX_CMAKE3 (a CMake 3.x) is not set")
  set_tests_properties(regression_oldpolicy PROPERTIES DISABLED TRUE)
endif()
