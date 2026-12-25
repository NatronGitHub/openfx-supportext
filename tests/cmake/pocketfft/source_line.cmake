# functional_pocketfft_source: the global property SUPPORTEXT_POCKETFFT_SOURCE, pocketfft's line for
# Natron's tools/license/source-archive.sh collect -f, read in a script that includes
# cmake/pocketfft.cmake (no download).
#     cmake -P source_line.cmake
# The line has three tab-separated fields, for the pin: the name
# pocketfft/<full commit>/pocketfft_hdronly.h, the pin's SHA-256 (the fetch checks the header
# against it) and the URL of the header at that commit (the first one the fetch tries).
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/pocketfft.cmake")
get_property(_line GLOBAL PROPERTY SUPPORTEXT_POCKETFFT_SOURCE)
string(REPLACE "\t" ";" _fields "${_line}")
list(LENGTH _fields _n)
if(NOT _n EQUAL 3)
  message(FATAL_ERROR "SUPPORTEXT_POCKETFFT_SOURCE: not three tab-separated fields: \"${_line}\"")
endif()
list(GET _fields 0 _name)
list(GET _fields 1 _sha256)
list(GET _fields 2 _url)
if(NOT SUPPORTEXT_POCKETFFT_COMMIT MATCHES "^[0-9a-f]+$")
  message(FATAL_ERROR "SUPPORTEXT_POCKETFFT_COMMIT: \"${SUPPORTEXT_POCKETFFT_COMMIT}\" is not a commit")
endif()
string(LENGTH "${SUPPORTEXT_POCKETFFT_COMMIT}" _length)
if(NOT _length EQUAL 40)
  message(FATAL_ERROR "SUPPORTEXT_POCKETFFT_COMMIT: \"${SUPPORTEXT_POCKETFFT_COMMIT}\" is not a full commit")
endif()
if(NOT _name STREQUAL "pocketfft/${SUPPORTEXT_POCKETFFT_COMMIT}/pocketfft_hdronly.h")
  message(FATAL_ERROR "SUPPORTEXT_POCKETFFT_SOURCE: the name is \"${_name}\"")
endif()
if(NOT _sha256 MATCHES "^[0-9a-f]+$" OR NOT _sha256 STREQUAL SUPPORTEXT_POCKETFFT_SHA256)
  message(FATAL_ERROR "SUPPORTEXT_POCKETFFT_SOURCE: sha256 \"${_sha256}\", not the pin's ${SUPPORTEXT_POCKETFFT_SHA256}")
endif()
string(LENGTH "${_sha256}" _length)
if(NOT _length EQUAL 64)
  message(FATAL_ERROR "SUPPORTEXT_POCKETFFT_SOURCE: \"${_sha256}\" is not a SHA-256")
endif()
if(NOT _url STREQUAL "https://raw.githubusercontent.com/mreineck/pocketfft/${SUPPORTEXT_POCKETFFT_COMMIT}/pocketfft_hdronly.h")
  message(FATAL_ERROR "SUPPORTEXT_POCKETFFT_SOURCE: the URL ${_url} is not the header's at the pin")
endif()
message(STATUS "SUPPORTEXT_POCKETFFT_SOURCE: ${_name}, ${_sha256}, ${_url}")
