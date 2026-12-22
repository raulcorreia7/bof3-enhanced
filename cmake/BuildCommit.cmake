# Refresh the generated commit header only when its content changes so build_info.cpp is the
# only translation unit that recompiles after a new commit.

set(_commit "${BUILD_COMMIT}")
if(_commit STREQUAL "")
    set(_git "${GIT_EXECUTABLE}")
    if(_git STREQUAL "")
        find_program(_git git)
    endif()
    if(_git)
        execute_process(
            COMMAND "${_git}" -C "${SOURCE_DIR}" rev-parse --verify HEAD
            OUTPUT_VARIABLE _commit
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
            RESULT_VARIABLE _git_rc
        )
        if(NOT _git_rc EQUAL 0)
            set(_commit "")
        endif()
    endif()
endif()
if(_commit STREQUAL "")
    set(_commit "unknown")
endif()
string(LENGTH "${_commit}" _commit_len)
if(_commit_len GREATER 7)
    string(SUBSTRING "${_commit}" 0 7 _short)
else()
    set(_short "${_commit}")
endif()
string(REPLACE "\\" "\\\\" _commit_c "${_commit}")
string(REPLACE "\"" "\\\"" _commit_c "${_commit_c}")
string(REPLACE "\\" "\\\\" _short_c "${_short}")
string(REPLACE "\"" "\\\"" _short_c "${_short_c}")

set(_decomp_commit "${DECOMP_COMMIT}")
if(_decomp_commit STREQUAL "" AND NOT DECOMP_DIR STREQUAL "" AND EXISTS "${DECOMP_DIR}")
    set(_git "${GIT_EXECUTABLE}")
    if(_git STREQUAL "")
        find_program(_git git)
    endif()
    if(_git)
        execute_process(
            COMMAND "${_git}" -C "${DECOMP_DIR}" rev-parse --verify HEAD
            OUTPUT_VARIABLE _decomp_commit
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
            RESULT_VARIABLE _decomp_rc
        )
        if(NOT _decomp_rc EQUAL 0)
            set(_decomp_commit "")
        endif()
    endif()
endif()
if(_decomp_commit STREQUAL "")
    set(_decomp_commit "unknown")
endif()
string(LENGTH "${_decomp_commit}" _decomp_len)
if(_decomp_len GREATER 7)
    string(SUBSTRING "${_decomp_commit}" 0 7 _decomp_short)
else()
    set(_decomp_short "${_decomp_commit}")
endif()
string(REPLACE "\\" "\\\\" _decomp_commit_c "${_decomp_commit}")
string(REPLACE "\"" "\\\"" _decomp_commit_c "${_decomp_commit_c}")
string(REPLACE "\\" "\\\\" _decomp_short_c "${_decomp_short}")
string(REPLACE "\"" "\\\"" _decomp_short_c "${_decomp_short_c}")

set(_content
    "#pragma once\n"
    "#define ENHANCED_GIT_COMMIT \"${_short_c}\"\n"
    "#define ENHANCED_GIT_COMMIT_FULL \"${_commit_c}\"\n"
    "#define DECOMP_GIT_COMMIT \"${_decomp_short_c}\"\n"
    "#define DECOMP_GIT_COMMIT_FULL \"${_decomp_commit_c}\"\n"
)
string(CONCAT _content ${_content})
set(_previous "")
if(EXISTS "${HEADER}")
    file(READ "${HEADER}" _previous)
endif()
if(NOT _previous STREQUAL _content)
    get_filename_component(_header_dir "${HEADER}" DIRECTORY)
    file(MAKE_DIRECTORY "${_header_dir}")
    file(WRITE "${HEADER}" "${_content}")
endif()
