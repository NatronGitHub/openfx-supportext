# functional_gpu_runtime_pools (CMakeLists.txt): runs functional_gpu_runtime with OBJC_DEBUG_MISSING_POOLS=YES, with
# which the Objective-C runtime reports each object autoreleased on a thread with no autorelease pool, as
# "MISSING POOLS: (<thread>) Object ... autoreleased with no pool in place", and fails if one is reported on the
# thread on which the program renders, which it prints as "main thread: <thread>": the layer must not leave objects
# autoreleased on a host's render thread, which may have no pool and then keeps them until the thread exits. Reports on
# the threads that the layer doesn't create are only counted: that debug mode alone leaks them (doc/gpu-layer.md,
# Section 6.4). The program autoreleases one plain NSObject on the render thread at startup (autoreleaseCanary(),
# gpu_runtime_metal.mm), whose report must be seen exactly once: a runtime that printed its reports in another format
# (this follows libobjc's on macOS 27.3) then fails the test instead of passing it. "SKIPPED: " (no device) is passed
# on.
#   cmake -DPROGRAM=<functional_gpu_runtime> -P missing_pools.cmake
execute_process(COMMAND "${CMAKE_COMMAND}" -E env OBJC_DEBUG_MISSING_POOLS=YES OFX_PLUGIN_LOGFILE=/dev/null "${PROGRAM}"
                OUTPUT_VARIABLE _out ERROR_VARIABLE _err RESULT_VARIABLE _status)
string(APPEND _out "\n${_err}")
if(_out MATCHES "SKIPPED: [^\n]*")
  message(STATUS "${CMAKE_MATCH_0}")
  return()
endif()
if(NOT _status EQUAL 0)
  message(FATAL_ERROR "${PROGRAM} failed (${_status}):\n${_out}")
endif()
if(NOT _out MATCHES "main thread: (0x[0-9a-f]+)")
  message(FATAL_ERROR "${PROGRAM} printed no \"main thread: <thread>\" line")
endif()
set(_thread "${CMAKE_MATCH_1}")
string(REGEX MATCHALL "MISSING POOLS: \\(0x[0-9a-f]+\\)[^\n]*" _reports "${_out}")
set(_ours "")
set(_canaries 0)
set(_others 0)
foreach(_r IN LISTS _reports)
  if(_r MATCHES "^MISSING POOLS: \\(${_thread}\\) Object 0x[0-9a-f]+ of class NSObject autoreleased")
    math(EXPR _canaries "${_canaries} + 1")
  elseif(_r MATCHES "^MISSING POOLS: \\(${_thread}\\)")
    list(APPEND _ours "${_r}")
  else()
    math(EXPR _others "${_others} + 1")
  endif()
endforeach()
list(LENGTH _ours _n)
message(STATUS "objects autoreleased with no pool: ${_n} on the render thread ${_thread} besides the canary "
               "(seen ${_canaries} times), ${_others} on other threads")
if(NOT _canaries EQUAL 1)
  message(FATAL_ERROR "canary not seen exactly once (${_canaries} times): the runtime's reports of objects "
                      "autoreleased with no pool were not recognised, so the check would prove nothing")
endif()
if(_n GREATER 0)
  list(SUBLIST _ours 0 10 _first)
  string(REPLACE ";" "\n" _first "${_first}")
  message(FATAL_ERROR "the GPU layer autoreleased ${_n} objects on a thread with no pool, which keeps them until the "
                      "thread exits; the first ones:\n${_first}")
endif()
