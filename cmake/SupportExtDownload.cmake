# supportext_download(): downloads a file of known SHA-256 from one of several URLs, retrying
# transient failures. For SupportExt's own downloads (cmake/pocketfft.cmake) and for consumers,
# which include this file through their SupportExt submodule:
#
#   include(<SupportExt dir>/cmake/SupportExtDownload.cmake)   # also included by SupportExt.cmake
#   supportext_download(URLS <url>... FILE <file> SHA256 <sha256>
#                       [NAME <what>] [BYPASS <how to do without the download>])
#
# Each attempt tries the URLs in their order, and the first file whose SHA-256 is <sha256> is
# renamed to <file>; a URL that fails (a curl error, an HTTP error, or a file with another SHA-256,
# such as an error page or a truncated download) is logged with the server's HTTP status (the
# response's status lines, or with an older CMake, whose log has none, curl's "The requested URL
# returned error: <code>" line), and the next one is tried. After an attempt where every URL failed,
# the next attempt starts after a wait: 10, 20, 40 then 60 s by default (5 attempts, 130 s of
# waits), since a server that refuses a CI runner often does so for a minute or more. The variable
# SUPPORTEXT_DOWNLOAD_DELAYS, a list of waits in seconds (one attempt more than the waits), replaces
# them, e.g. 0;0 for tests. Downloads verify TLS and stop after 60 s without data or 120 s in total
# (connecting included, which curl alone would let last 300 s for a host that drops packets): with
# <n> URLs, a download that fails gives up after at most 5 x <n> x 120 s + 130 s of waits, 22 min
# for 2 URLs, and after a few seconds per attempt when the servers answer with errors. <file> is
# written only once it has been checked: it is never left partial or wrong (the download goes to
# <file>.part, which is removed). When every attempt has failed, it stops with a FATAL_ERROR that
# names <what> (default: <file>'s name), each URL with its last error, and <how to do without the
# download> (e.g. "download it and configure with -DMY_FILE=<path>").
#
# Needs CMake 3.16 (SupportExt's minimum); usable in cmake -P scripts too.

include_guard(GLOBAL)

# the policies of CMake 3.16 for the function below, whatever the includer's (if() quoting)
cmake_policy(PUSH)
cmake_policy(VERSION 3.16...3.31)

function(supportext_download)
  cmake_parse_arguments(PARSE_ARGV 0 _arg "" "FILE;SHA256;NAME;BYPASS" "URLS")
  # (strings are compared with "", never tested as booleans: a NAME such as "OFF" stays)
  list(LENGTH _arg_URLS _nurls)
  if(DEFINED _arg_UNPARSED_ARGUMENTS OR _nurls EQUAL 0 OR "${_arg_FILE}" STREQUAL "")
    message(FATAL_ERROR "usage: supportext_download(URLS <url>... FILE <file> SHA256 <sha256> "
      "[NAME <what>] [BYPASS <how to do without the download>])")
  endif()
  string(TOLOWER "${_arg_SHA256}" _sha256)
  # (a wrong sum would fail every attempt, after minutes of retries: stop at once)
  string(LENGTH "${_sha256}" _length)
  if(NOT _sha256 MATCHES "^[0-9a-f]+$" OR NOT _length EQUAL 64)
    message(FATAL_ERROR "supportext_download: SHA256 \"${_arg_SHA256}\" is not 64 hexadecimal digits")
  endif()
  set(_what "${_arg_NAME}")
  if("${_what}" STREQUAL "")
    get_filename_component(_what "${_arg_FILE}" NAME)
  endif()
  if(DEFINED SUPPORTEXT_DOWNLOAD_DELAYS)
    set(_delays ${SUPPORTEXT_DOWNLOAD_DELAYS})
  else()
    set(_delays 10 20 40 60)
  endif()
  list(LENGTH _delays _attempts)
  math(EXPR _attempts "${_attempts} + 1")
  set(_part "${_arg_FILE}.part")
  foreach(_attempt RANGE 1 ${_attempts})
    set(_index 0)
    foreach(_url IN LISTS _arg_URLS)
      message(STATUS "Fetching ${_what} from ${_url} (attempt ${_attempt} of ${_attempts})")
      file(REMOVE "${_part}")
      file(DOWNLOAD "${_url}" "${_part}" STATUS _status LOG _log TLS_VERIFY ON
        INACTIVITY_TIMEOUT 60 TIMEOUT 120)
      list(GET _status 0 _code)
      # STATUS has curl's error only: the server's answer is in the log's status lines, or, with an
      # older CMake (3.16's log has no response line), in curl's "returned error" line
      string(REGEX MATCHALL "HTTP/[0-9.]+ [0-9][0-9][0-9][^\r\n]*" _http "${_log}")
      if("${_http}" STREQUAL "")
        string(REGEX MATCHALL "The requested URL returned error: [0-9][0-9][0-9][^\r\n]*" _http "${_log}")
      endif()
      list(REMOVE_DUPLICATES _http)
      string(REPLACE ";" ", " _http "${_http}")
      string(REGEX REPLACE " +(,|$)" "\\1" _http "${_http}")
      if(NOT "${_http}" STREQUAL "")
        set(_http " [${_http}]")
      endif()
      set(_error "")
      if(NOT _code EQUAL 0)
        list(GET _status 1 _message)
        set(_error "curl error ${_code}: ${_message}${_http}")
      else()
        file(SHA256 "${_part}" _sum)
        if(NOT _sum STREQUAL _sha256)
          file(SIZE "${_part}" _size)
          set(_error "wrong file: sha256 ${_sum} (${_size} bytes), expected ${_sha256}${_http}")
        endif()
      endif()
      if("${_error}" STREQUAL "")
        file(RENAME "${_part}" "${_arg_FILE}")
        return()
      endif()
      file(REMOVE "${_part}") # (a partial or wrong file)
      message(STATUS "${_url}: ${_error}")
      set(_last_${_index} "${_error}")
      math(EXPR _index "${_index} + 1")
    endforeach()
    if(_attempt LESS _attempts)
      math(EXPR _i "${_attempt} - 1")
      list(GET _delays ${_i} _delay)
      if(_delay GREATER 0)
        message(STATUS "Could not fetch ${_what}: retrying in ${_delay} s")
        execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep ${_delay})
      endif()
    endif()
  endforeach()
  set(_report "")
  set(_index 0)
  foreach(_url IN LISTS _arg_URLS)
    string(APPEND _report "\n  ${_url}: ${_last_${_index}}")
    math(EXPR _index "${_index} + 1")
  endforeach()
  set(_bypass "")
  if(NOT "${_arg_BYPASS}" STREQUAL "")
    set(_bypass "\n${_arg_BYPASS}")
  endif()
  message(FATAL_ERROR "Could not download ${_what} after ${_attempts} attempts from each of its "
    "${_nurls} URL(s); the last errors:${_report}${_bypass}")
endfunction()

cmake_policy(POP)
