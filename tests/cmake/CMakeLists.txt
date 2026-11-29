# Consumer tests of cmake/SupportExt.cmake (supportext_add_sources), run by the CI
# (.github/workflows/build-one.yml, the "CMake helper" steps) through ctest:
#   cmake -S tests/cmake -B build -DOPENFX_DIR=<openfx checkout>
#   ctest --test-dir build -R functional_ --output-on-failure
#   ctest --test-dir build -R regression_ --output-on-failure
# Each functional test target is a MODULE linked with undefined symbols forbidden, so that a
# missing SupportExt component or library (OpenGL, dl, threads, TEXT...) fails its build.
#
#   common/      shared code: sx_test_module(), sx_test_program() and sx_expect_components()
#                (SxTest.cmake), the fake host of the test programs (MockHost.h), and the
#                sources used by several tests
#   functional/  this build: the helper's contracts that the plug-in repositories rely
#                on, and compile and link checks of SupportExt's header APIs. Each
#                target is a test functional_<name> that builds it; the checks of the
#                recorded components run when this project is configured. The test
#                programs that run SupportExt code on a fake host are a test
#                functional_<name>_build that builds them and a test functional_<name>.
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

add_subdirectory(functional)

# regression/<name>: configured and generated with this CMake, generator and compiler, in a
# build directory of its own. A test whose layout needs a later CMake prints "SKIPPED: <why>",
# only right before its return(): ctest reports a test that prints it as skipped, even if it
# fails afterwards.
foreach(_name visibility visibility_late visibility_twice oldpolicy)
  add_test(NAME regression_${_name}
           COMMAND "${CMAKE_COMMAND}" -S "${CMAKE_CURRENT_SOURCE_DIR}/regression/${_name}"
                   -B "${CMAKE_CURRENT_BINARY_DIR}/regression/${_name}"
                   -G "${CMAKE_GENERATOR}" "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}")
  set_tests_properties(regression_${_name} PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: ")
endforeach()
if(NOT CMAKE_VERSION VERSION_LESS 4)
  # oldpolicy declares cmake_minimum_required(VERSION 3.1), which CMake 4 rejects (policy
  # versions below 3.5 were removed): it can only run with CMake 3. In CI, the Linux job
  # (Ubuntu 24.04's runner CMake is 3.x) still runs it; the macOS job (CMake 4) doesn't.
  message(STATUS "regression_oldpolicy is disabled: CMake 4 rejects its 3.1 policies")
  set_tests_properties(regression_oldpolicy PROPERTIES DISABLED TRUE)
endif()
