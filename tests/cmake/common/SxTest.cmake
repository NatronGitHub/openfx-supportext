# Shared code of the consumer tests (included by tests/cmake/CMakeLists.txt).

# the SupportExt checkout and these shared sources (text.cpp, opengl.cpp, MockHost.h, MockInteract.h, SxCheck.h)
get_filename_component(SX_SUPPORTEXT_DIR "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(SX_COMMON_DIR "${CMAKE_CURRENT_LIST_DIR}")

# sx_test_warnings(<target>): on a test target, warnings as errors (CMake 3.24 or later): ctest
# shows a passing test's output (its build) only on failure, so a warning that isn't an error would
# never be seen. GCC and clang: the compile check's warnings (the top-level CMakeLists.txt), but for
# unused parameters. MSVC: /W3, the level of ci.yml's compile check, without the deprecations of
# the C library functions that have no standard replacement (fopen, sscanf: C4996).
function(sx_test_warnings TARGET)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(${TARGET} PRIVATE -Wall -Wextra -Wno-unused-parameter)
    set_target_properties(${TARGET} PROPERTIES COMPILE_WARNING_AS_ERROR ON)
  elseif(MSVC)
    target_compile_options(${TARGET} PRIVATE /W3)
    target_compile_definitions(${TARGET} PRIVATE _CRT_SECURE_NO_WARNINGS)
    set_target_properties(${TARGET} PROPERTIES COMPILE_WARNING_AS_ERROR ON)
  endif()
endfunction()

# forbid undefined symbols in the modules
if(APPLE)
  set(SX_NO_UNDEFINED "") # undefined symbols are an error in macOS bundles
elseif(UNIX)
  set(SX_NO_UNDEFINED "-Wl,--no-undefined")
else()
  set(SX_NO_UNDEFINED "") # Windows DLLs cannot have undefined symbols
endif()

# sx_test_module(<name> <sources>...): a MODULE that must link without undefined symbols, and
# the test <name> that builds it (the tests share one build tree: they run one at a time)
function(sx_test_module NAME)
  add_library(${NAME} MODULE ${ARGN})
  # Support/Plugins/include (ofxsProcessing.H...) is not in openfx::Support's usage requirements
  target_include_directories(${NAME} PRIVATE "${OPENFX_DIR}/Support/Plugins/include")
  target_link_options(${NAME} PRIVATE ${SX_NO_UNDEFINED})
  # the plug-ins' options (openfx's ofx_target_optflag: OFX_OPTFLAG, and with OFX_X86_64_V2 on, the
  # x86-64-v2 flag), so that the SupportExt sources in the test targets are built as in the plug-ins
  ofx_target_optflag(${NAME})
  sx_test_warnings(${NAME})
  add_test(NAME ${NAME} COMMAND "${CMAKE_COMMAND}" --build "${CMAKE_BINARY_DIR}" --target ${NAME})
  # (a fixture: sx_test_unload's test of the module runs after it)
  set_tests_properties(${NAME} PROPERTIES RESOURCE_LOCK sx_build_tree FIXTURES_SETUP ${NAME})
endfunction()

# sx_test_unload(<module>...): the test <module>_unload of each sx_test_module() module, run after
# the test that builds it: openfx's plugin-unload-test (Support/CMakeLists.txt, openfx 6f5e9747,
# openfx#411) loads the module twice and checks that dlclose() unloads it, and that it has no
# thread-local storage, which macOS never unloads (#284). The modules must be plug-ins (export
# OfxGetPlugin, from the Support library's ofxsImageEffect.cpp). An older openfx, or Windows, has
# no plugin-unload-test: the tests are then not defined, unless SX_REQUIRE_UNLOAD_TEST is set, which
# makes it a configure error (#287).
function(sx_test_unload)
  if(NOT TARGET plugin-unload-test)
    if(SX_REQUIRE_UNLOAD_TEST)
      message(FATAL_ERROR "SX_REQUIRE_UNLOAD_TEST is set, but this openfx has no plugin-unload-test target (before 6f5e9747, or Windows): the functional_*_unload tests can't be defined")
    endif()
    message(STATUS "the functional_*_unload tests are not defined: this openfx has no plugin-unload-test (before 6f5e9747, or Windows)")
    return()
  endif()
  set(_exports "${CMAKE_BINARY_DIR}/sx_test_unload.exports")
  file(WRITE "${_exports}.new" "OFX_1.0 {\n  global:\n    OfxGetPlugin;\n    OfxGetNumberOfPlugins;\n  local:\n    *;\n};\n")
  configure_file("${_exports}.new" "${_exports}" COPYONLY) # (rewritten only if it changed: no relink)
  foreach(_m ${ARGN})
    # exported as the plug-ins are (openfx's add_ofx_plugin, cmake/OpenFX.cmake): hidden
    # visibility, and on Linux and FreeBSD a version script that exports only the OFX entry
    # points, also over the Support library's objects, so that GCC's STB_GNU_UNIQUE symbols (the
    # static locals of inline functions) don't keep the module loaded
    set_target_properties(${_m} PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
    if(CMAKE_SYSTEM_NAME MATCHES "Linux|FreeBSD")
      target_link_options(${_m} PRIVATE "LINKER:--version-script=${_exports}")
      set_property(TARGET ${_m} APPEND PROPERTY LINK_DEPENDS "${_exports}")
    endif()
    add_dependencies(${_m} plugin-unload-test)
    add_test(NAME ${_m}_unload COMMAND plugin-unload-test $<TARGET_FILE:${_m}> $<TARGET_FILE:${_m}>)
    # a binary whose unload can't be checked fails too
    set_tests_properties(${_m}_unload PROPERTIES FAIL_REGULAR_EXPRESSION "unload not checked:" FIXTURES_REQUIRED ${_m})
  endforeach()
endfunction()

# sx_test_program(<name> <sources>...): a program that runs SupportExt code on the fake host of
# MockHost.h, the test <name>_build that builds it (as sx_test_module's tests), and the test
# <name> that runs it (it exits with 0 if all its checks passed); ctest runs the build first
# (a fixture), also when only <name> is selected
function(sx_test_program NAME)
  add_executable(${NAME} ${ARGN})
  target_include_directories(${NAME} PRIVATE "${OPENFX_DIR}/Support/Library" "${SX_COMMON_DIR}")
  ofx_target_optflag(${NAME})
  sx_test_warnings(${NAME})
  add_test(NAME ${NAME}_build COMMAND "${CMAKE_COMMAND}" --build "${CMAKE_BINARY_DIR}" --target ${NAME})
  set_tests_properties(${NAME}_build PROPERTIES RESOURCE_LOCK sx_build_tree FIXTURES_SETUP ${NAME})
  add_test(NAME ${NAME} COMMAND ${NAME})
  set_tests_properties(${NAME} PROPERTIES FIXTURES_REQUIRED ${NAME})
endfunction()

# sx_expect_components(<target> <component>...): fail unless supportext_add_sources()
# recorded each component in the target's SUPPORTEXT_COMPONENTS
function(sx_expect_components TARGET)
  get_property(_got TARGET ${TARGET} PROPERTY SUPPORTEXT_COMPONENTS)
  foreach(_c ${ARGN})
    if(NOT _c IN_LIST _got)
      message(FATAL_ERROR "${TARGET}: component ${_c} missing (got ${_got})")
    endif()
  endforeach()
endfunction()
