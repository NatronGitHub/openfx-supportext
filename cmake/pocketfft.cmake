# pocketfft, the header-only C++ FFT pocketfft_hdronly.h of https://github.com/mreineck/pocketfft
# (BSD-3-Clause), at one pinned commit for every openfx* repository. This file holds the pin, the
# commit and the SHA-256 of its pocketfft_hdronly.h (on the two lines below), the header's source
# line (the global property SUPPORTEXT_POCKETFFT_SOURCE, see SupportExt.cmake; also readable in a
# cmake -P script that includes this file), and the fetch that SupportExt.cmake's
# supportext_pocketfft() runs. It is also a script, for builds without CMake:
#     cmake -DPOCKETFFT_DIR=<dir> [-DSUPPORTEXT_POCKETFFT=<path>] -P cmake/pocketfft.cmake
# writes <dir>/include/pocketfft_hdronly.h and <dir>/LICENSE_pocketfft.txt, and keeps the checked,
# unpatched header as <dir>/original/pocketfft_hdronly.h (a valid SUPPORTEXT_POCKETFFT).
#
# The fetch downloads the header at the pinned commit (TLS verified, in up to 3 attempts), or
# copies the file named by SUPPORTEXT_POCKETFFT (offline builds), and checks its SHA-256; then it
# applies the patches of cmake/pocketfft-patches/*.patch, in the order of their names (with git
# apply), and writes the patched header and its licence notice (the header's first comment), once
# it has checked that the patched header has no thread_local. It runs again when the pin or the
# patches change, from the kept original when it matches the pin. cmake/pocketfft-patches/README.md
# says how to upgrade pocketfft and add a patch.

set(SUPPORTEXT_POCKETFFT_COMMIT 2b80f5e8f323e5c5f5aa8f4f579265d9c364728d)
set(SUPPORTEXT_POCKETFFT_SHA256 c24d4e4ad1bc3a4b58fe658b90f3675588d5cb73787fb728e439fa1135c1fe5d)
# the header's URL at the pin, which the fetch downloads
set(_supportext_pocketfft_url "https://raw.githubusercontent.com/mreineck/pocketfft/${SUPPORTEXT_POCKETFFT_COMMIT}/pocketfft_hdronly.h")
# as a global property too: the fetch runs from any directory
set_property(GLOBAL PROPERTY _SUPPORTEXT_POCKETFFT_PIN
  "${SUPPORTEXT_POCKETFFT_COMMIT};${SUPPORTEXT_POCKETFFT_SHA256};${_supportext_pocketfft_url}")
# the unpatched header as an upstream source of the bundles that include it, documented in
# SupportExt.cmake: a "<name><TAB><sha256><TAB><url>" line of Natron's
# tools/license/source-archive.sh collect -f
set_property(GLOBAL PROPERTY SUPPORTEXT_POCKETFFT_SOURCE
  "pocketfft/${SUPPORTEXT_POCKETFFT_COMMIT}/pocketfft_hdronly.h\t${SUPPORTEXT_POCKETFFT_SHA256}\t${_supportext_pocketfft_url}")
unset(_supportext_pocketfft_url)

# Stops, after removing the directory <work> (if not empty), if the header text <text> (<what>: the
# pin and the patches) has a thread_local, in either threading mode: macOS never unloads a binary
# with a thread_local variable (https://github.com/NatronGitHub/openfx-misc/issues/449), so a plug-in
# bundle would stay loaded. The pin, 2b80f5e8, has none; this keeps an upgrade or a patch from adding
# one.
function(_supportext_pocketfft_check_thread_local TEXT WHAT WORK)
  string(FIND "${TEXT}" "thread_local" _at)
  if(NOT _at EQUAL -1)
    if(WORK)
      file(REMOVE_RECURSE "${WORK}")
    endif()
    message(FATAL_ERROR "pocketfft_hdronly.h ${WHAT} has thread_local, so macOS would never unload a "
      "plug-in that includes it (https://github.com/NatronGitHub/openfx-misc/issues/449): pin a commit "
      "without it, such as 2b80f5e8, or remove it with a patch in cmake/pocketfft-patches/")
  endif()
endfunction()

# Fetches pocketfft into <dir> (include/pocketfft_hdronly.h, LICENSE_pocketfft.txt), from the file
# <source> if it is not empty, with the patches of the directory <patches>.
function(_supportext_pocketfft_fetch DIR SOURCE PATCHES)
  get_property(_pin GLOBAL PROPERTY _SUPPORTEXT_POCKETFFT_PIN)
  list(GET _pin 0 _commit)
  list(GET _pin 1 _sha256)
  list(GET _pin 2 _url)
  set(_header "${DIR}/include/pocketfft_hdronly.h")
  set(_licence "${DIR}/LICENSE_pocketfft.txt")
  set(_stamp "${DIR}/stamp.txt")
  # the stamp: the pin and the patches' SHA-256, in order
  file(GLOB _patches "${PATCHES}/*.patch")
  list(SORT _patches)
  set(_key "${_commit} ${_sha256}")
  foreach(_patch IN LISTS _patches)
    file(SHA256 "${_patch}" _sum)
    get_filename_component(_name "${_patch}" NAME)
    string(APPEND _key "\n${_name} ${_sum}")
  endforeach()
  set(_original "${DIR}/original/pocketfft_hdronly.h")
  if(EXISTS "${_header}" AND EXISTS "${_licence}" AND EXISTS "${_original}" AND EXISTS "${_stamp}")
    file(READ "${_stamp}" _old)
    if(_old STREQUAL _key)
      return()
    endif()
  endif()
  file(REMOVE "${_stamp}")
  set(_work "${DIR}/work")
  file(REMOVE_RECURSE "${_work}")
  file(MAKE_DIRECTORY "${_work}")
  set(_copy "${_work}/pocketfft_hdronly.h")
  if(NOT SOURCE AND EXISTS "${_original}")
    file(SHA256 "${_original}" _sum)
    if(_sum STREQUAL _sha256)
      set(SOURCE "${_original}")
    endif()
  endif()
  if(SOURCE)
    if(NOT EXISTS "${SOURCE}")
      message(FATAL_ERROR "SUPPORTEXT_POCKETFFT: ${SOURCE} does not exist")
    endif()
    configure_file("${SOURCE}" "${_copy}" COPYONLY)
    set(_from "${SOURCE}")
  else()
    set(_from "${_url}")
    # up to 3 attempts, 5 s then 15 s apart: a transient HTTP error of the server fails a CI build
    # otherwise (https://github.com/NatronGitHub/openfx-misc/actions/runs/51660310452); a download of
    # the wrong content (an error page, a truncated file) is retried too
    set(_attempts 3)
    set(_delays 5 15)
    foreach(_attempt RANGE 1 ${_attempts})
      message(STATUS "Fetching ${_from} (attempt ${_attempt} of ${_attempts})")
      file(DOWNLOAD "${_from}" "${_copy}" STATUS _status TLS_VERIFY ON INACTIVITY_TIMEOUT 60)
      list(GET _status 0 _code)
      set(_error "")
      if(NOT _code EQUAL 0)
        set(_error "could not download it (${_status})")
      else()
        file(SHA256 "${_copy}" _sum)
        if(NOT _sum STREQUAL _sha256)
          set(_error "not pocketfft_hdronly.h at ${_commit} (sha256 ${_sum}, expected ${_sha256})")
        endif()
      endif()
      if(NOT _error)
        break()
      endif()
      file(REMOVE "${_copy}") # (a partial or wrong file)
      if(_attempt LESS _attempts)
        math(EXPR _index "${_attempt} - 1")
        list(GET _delays ${_index} _delay)
        message(STATUS "${_from}: ${_error}: retrying in ${_delay} s")
        execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep ${_delay})
      endif()
    endforeach()
    if(_error)
      file(REMOVE_RECURSE "${_work}")
      message(FATAL_ERROR "${_from}: ${_error}, after ${_attempts} attempts: download it and configure "
        "with -DSUPPORTEXT_POCKETFFT=<path>")
    endif()
  endif()
  file(SHA256 "${_copy}" _sum) # (a download is checked above: this checks SUPPORTEXT_POCKETFFT's file)
  if(NOT _sum STREQUAL _sha256)
    file(REMOVE_RECURSE "${_work}")
    message(FATAL_ERROR "${_from}: not pocketfft_hdronly.h at ${_commit} (sha256 ${_sum}, expected ${_sha256})")
  endif()
  # the checked, unpatched header: a patch change starts from it
  if(NOT _from STREQUAL _original)
    configure_file("${_copy}" "${_original}" COPYONLY)
  endif()
  if(_patches)
    find_package(Git QUIET)
    if(NOT GIT_EXECUTABLE)
      message(FATAL_ERROR "git is needed to apply the patches of ${PATCHES}")
    endif()
    foreach(_patch IN LISTS _patches)
      execute_process(COMMAND "${GIT_EXECUTABLE}" apply --whitespace=nowarn "${_patch}"
        WORKING_DIRECTORY "${_work}" RESULT_VARIABLE _result ERROR_VARIABLE _error)
      if(NOT _result EQUAL 0)
        file(REMOVE_RECURSE "${_work}")
        message(FATAL_ERROR "Could not apply ${_patch} to pocketfft_hdronly.h at ${_commit}: ${_error}")
      endif()
    endforeach()
  endif()
  file(READ "${_copy}" _text)
  _supportext_pocketfft_check_thread_local("${_text}" "at ${_commit}, once patched with ${PATCHES}" "${_work}")
  # the licence notice: the text between the "/*" and the "*/" of the header's first comment
  string(FIND "${_text}" "/*\n" _begin)
  string(FIND "${_text}" "\n*/\n" _end)
  if(NOT _begin EQUAL 0 OR _end LESS 3)
    file(REMOVE_RECURSE "${_work}")
    message(FATAL_ERROR "pocketfft_hdronly.h at ${_commit}: no licence comment at its start (\"/*\" ... \"*/\")")
  endif()
  math(EXPR _length "${_end} - 2")
  string(SUBSTRING "${_text}" 3 ${_length} _notice)
  file(WRITE "${_licence}" "${_notice}")
  configure_file("${_copy}" "${_header}" COPYONLY)
  file(REMOVE_RECURSE "${_work}")
  file(WRITE "${_stamp}" "${_key}")
endfunction()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
  if(NOT POCKETFFT_DIR)
    message(FATAL_ERROR "usage: cmake -DPOCKETFFT_DIR=<dir> [-DSUPPORTEXT_POCKETFFT=<path>] -P ${CMAKE_CURRENT_LIST_FILE}")
  endif()
  get_filename_component(_dir "${POCKETFFT_DIR}" ABSOLUTE)
  _supportext_pocketfft_fetch("${_dir}" "${SUPPORTEXT_POCKETFFT}" "${CMAKE_CURRENT_LIST_DIR}/pocketfft-patches")
endif()
