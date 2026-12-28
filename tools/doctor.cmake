# Cross-platform build prerequisite check invoked via:
#   cmake -DBOF3_DECOMP_DIR=<path> -P tools/doctor.cmake

if(NOT DEFINED BOF3_DECOMP_DIR OR BOF3_DECOMP_DIR STREQUAL "")
    set(BOF3_DECOMP_DIR "third_party/bof3-decomp")
endif()

set(_status 0)

function(_doctor_ok label)
    message("  ok       ${label}")
endfunction()

function(_doctor_missing label hint)
    message("  MISSING  ${label}: ${hint}")
    set(_status 1 PARENT_SCOPE)
endfunction()

message("Host tools:")
set(_required_tools cmake ninja python3 git)
if(CMAKE_HOST_UNIX AND NOT CMAKE_HOST_APPLE)
    list(APPEND _required_tools objcopy ar)
endif()
foreach(_tool IN LISTS _required_tools)
    find_program(_found_${_tool} NAMES "${_tool}")
    if(_found_${_tool})
        _doctor_ok("${_tool}")
    else()
        _doctor_missing("${_tool}" "install it with your package manager")
    endif()
endforeach()

find_program(_cargo NAMES cargo)
if(_cargo)
    _doctor_ok("cargo (reference interpreter)")
else()
    message("  optional cargo: reference interpreter comparisons run only when installed")
endif()

message("Sources:")
if(EXISTS "third_party/psyz/psyz/CMakeLists.txt" AND EXISTS "third_party/SDL/CMakeLists.txt")
    _doctor_ok("submodules")
else()
    _doctor_missing("submodules" "run make setup")
endif()

if(EXISTS "${BOF3_DECOMP_DIR}/cmake/native.cmake")
    _doctor_ok("decomp at ${BOF3_DECOMP_DIR}")
else()
    _doctor_missing(
        "decomp"
        "set BOF3_DECOMP_DIR to a bof3-decomp checkout holding cmake/native.cmake (core and tests build without it)"
    )
endif()

message("Disc:")
if(DEFINED ENV{BOF3_DISC} AND NOT "$ENV{BOF3_DISC}" STREQUAL "" AND EXISTS "$ENV{BOF3_DISC}")
    _doctor_ok("BOF3_DISC=$ENV{BOF3_DISC}")
else()
    message("  not set  BOF3_DISC: disc-gated tests and slice routes need your Breath of Fire III (USA) .cue")
endif()

if(NOT _status EQUAL 0)
    message(FATAL_ERROR "One or more required prerequisites are missing.")
endif()
