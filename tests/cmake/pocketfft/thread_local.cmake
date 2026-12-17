# functional_pocketfft_thread_local: cmake/pocketfft.cmake's thread_local check, the function that
# the fetch calls on the patched header, run as a script (the fetch itself isn't run here).
#     cmake -DHEADER=<pocketfft_hdronly.h> -DWORK=<dir> -P thread_local.cmake
# The pinned header passes the check; the same text with a thread_local added stops it, with its
# message (the test's PASS_REGULAR_EXPRESSION), after removing <dir>.
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/pocketfft.cmake")
file(READ "${HEADER}" _text)
_supportext_pocketfft_check_thread_local("${_text}" "pinned" "")
file(MAKE_DIRECTORY "${WORK}")
_supportext_pocketfft_check_thread_local("${_text}\nstatic thread_local int added;\n" "with one added" "${WORK}")
message(FATAL_ERROR "the check let a thread_local through")
