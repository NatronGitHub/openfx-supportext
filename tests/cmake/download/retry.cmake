# functional_download: cmake/SupportExtDownload.cmake's supportext_download(), on file:// URLs
# (no network), with no waits between attempts (SUPPORTEXT_DOWNLOAD_DELAYS 0;0: 3 attempts).
#     cmake -DWORK=<empty dir> -P retry.cmake
# - a missing file, then the good one: the good one is fetched;
# - a file with other content (an error page), then the good one: the good one is fetched;
# - only failing URLs (run as a child cmake -P, with -DCASE=fail; NAME "OFF", a string that is false
#   as a boolean, must stay): a FATAL_ERROR that names every URL with its last error, the number of
#   attempts and the BYPASS text, and leaves no file;
# - a SHA256 that is not 64 hexadecimal digits (-DCASE=badsum): a FATAL_ERROR before any download.
# No case may leave <file>.part.
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/SupportExtDownload.cmake")
if(NOT WORK)
  message(FATAL_ERROR "usage: cmake -DWORK=<dir> -P ${CMAKE_CURRENT_LIST_FILE}")
endif()
set(SUPPORTEXT_DOWNLOAD_DELAYS 0 0)

# file:// URL of <path> (file:///C:/... on Windows)
function(_sx_file_url VAR PATH)
  if(PATH MATCHES "^/")
    set(${VAR} "file://${PATH}" PARENT_SCOPE)
  else()
    set(${VAR} "file:///${PATH}" PARENT_SCOPE)
  endif()
endfunction()

set(_good "${WORK}/good.txt")
set(_wrong "${WORK}/wrong.txt")
set(_missing "${WORK}/missing.txt")
_sx_file_url(_good_url "${_good}")
_sx_file_url(_wrong_url "${_wrong}")
_sx_file_url(_missing_url "${_missing}")
set(_out "${WORK}/out/fetched.txt")

if(CASE STREQUAL "fail")
  supportext_download(URLS "${_missing_url}" "${_wrong_url}" FILE "${_out}"
    SHA256 "${SHA256}" NAME "OFF" BYPASS "Configure with -DSX_TEST_FILE=<path>.")
  message(FATAL_ERROR "supportext_download() returned with no good URL")
elseif(CASE STREQUAL "badsum")
  # (63 digits)
  supportext_download(URLS "${_good_url}" FILE "${_out}"
    SHA256 "84e358b7378d6f9355a2c400430878da0c3f6f8e545814fcaf6c75c9c90eb5c")
  message(FATAL_ERROR "supportext_download() returned with a 63-digit SHA256")
endif()

file(REMOVE_RECURSE "${WORK}")
file(WRITE "${_good}" "the good content\n")
file(WRITE "${_wrong}" "<html>503 Service Unavailable</html>\n")
file(SHA256 "${_good}" _sha256)

function(_sx_expect_good WHAT)
  if(NOT EXISTS "${_out}")
    message(FATAL_ERROR "${WHAT}: ${_out} was not written")
  endif()
  file(SHA256 "${_out}" _sum)
  if(NOT _sum STREQUAL _sha256)
    message(FATAL_ERROR "${WHAT}: ${_out} is not the good file")
  endif()
  if(EXISTS "${_out}.part")
    message(FATAL_ERROR "${WHAT}: ${_out}.part was left")
  endif()
  file(REMOVE "${_out}")
endfunction()

supportext_download(URLS "${_missing_url}" "${_good_url}" FILE "${_out}" SHA256 "${_sha256}")
_sx_expect_good("a missing file then the good one")
# (an upper-case SHA-256 is accepted)
string(TOUPPER "${_sha256}" _upper)
supportext_download(URLS "${_wrong_url}" "${_good_url}" FILE "${_out}" SHA256 "${_upper}")
_sx_expect_good("a wrong file then the good one")

execute_process(COMMAND "${CMAKE_COMMAND}" -DCASE=fail "-DWORK=${WORK}" "-DSHA256=${_sha256}"
                        -P "${CMAKE_CURRENT_LIST_FILE}"
                RESULT_VARIABLE _result OUTPUT_VARIABLE _output ERROR_VARIABLE _output)
if(_result EQUAL 0)
  message(FATAL_ERROR "only failing URLs: no error:\n${_output}")
endif()
string(REGEX REPLACE "[ \t\r\n]+" " " _flat "${_output}") # (CMake wraps the error's lines)
foreach(_expected
    "Could not download OFF after 3 attempts from each of its 2 URL(s)"
    "${_missing_url}: curl error"
    "${_wrong_url}: wrong file: sha256"
    "expected ${_sha256}"
    "Configure with -DSX_TEST_FILE=<path>."
    "(attempt 3 of 3)")
  string(FIND "${_flat}" "${_expected}" _at)
  if(_at EQUAL -1)
    message(FATAL_ERROR "only failing URLs: no \"${_expected}\" in the output:\n${_output}")
  endif()
endforeach()
if(_flat MATCHES "returned with no good URL")
  message(FATAL_ERROR "only failing URLs: supportext_download() returned:\n${_output}")
endif()
if(EXISTS "${_out}" OR EXISTS "${_out}.part")
  message(FATAL_ERROR "only failing URLs: ${_out} or its .part was left")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -DCASE=badsum "-DWORK=${WORK}" -P "${CMAKE_CURRENT_LIST_FILE}"
                RESULT_VARIABLE _result OUTPUT_VARIABLE _output ERROR_VARIABLE _output)
string(REGEX REPLACE "[ \t\r\n]+" " " _flat "${_output}")
if(_result EQUAL 0 OR NOT _flat MATCHES "is not 64 hexadecimal digits" OR _flat MATCHES "Fetching")
  message(FATAL_ERROR "a 63-digit SHA256: no error before downloading:\n${_output}")
endif()
message(STATUS "supportext_download(): retries, fallbacks and the final error as expected")
