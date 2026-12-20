# Resolve Git and compiler metadata embedded by --version and --build-info.

set(BOF3_BUILD_COMMIT ""
    CACHE STRING "Full Git commit SHA embedded in build info (defaults to HEAD from Git)")

function(bof3_resolve_build_info)
    set(_full "${BOF3_BUILD_COMMIT}")
    if(_full STREQUAL "")
        find_package(Git QUIET)
        if(GIT_FOUND)
            execute_process(
                COMMAND "${GIT_EXECUTABLE}" --git-dir=.git rev-parse --path-format=relative
                        --git-dir --git-common-dir HEAD
                WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
                OUTPUT_VARIABLE _git_info
                OUTPUT_STRIP_TRAILING_WHITESPACE
                ERROR_QUIET
                RESULT_VARIABLE _git_rc
            )
            if(_git_rc EQUAL 0 AND NOT _git_info STREQUAL "")
                string(REPLACE "\n" ";" _git_info "${_git_info}")
                list(POP_FRONT _git_info _git_dir _git_common _full)
                # MSYS Git and native Windows CMake use different absolute path formats.
                cmake_path(ABSOLUTE_PATH _git_dir BASE_DIRECTORY "${PROJECT_SOURCE_DIR}" NORMALIZE)
                # A linked worktree owns HEAD but shares branch refs with the main checkout.
                set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_git_dir}/HEAD")
                file(STRINGS "${_git_dir}/HEAD" _head LIMIT_COUNT 1)
                if(_head MATCHES "^ref: (.+)")
                    cmake_path(ABSOLUTE_PATH _git_common BASE_DIRECTORY "${PROJECT_SOURCE_DIR}" NORMALIZE)
                    # A commit can create a loose ref for a previously packed branch.
                    file(
                        GLOB _refs
                        CONFIGURE_DEPENDS
                        "${_git_common}/${CMAKE_MATCH_1}"
                        "${_git_common}/packed-refs"
                    )
                    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_refs})
                endif()
            endif()
        endif()
    endif()
    if(_full STREQUAL "")
        set(_full "unknown")
    endif()
    string(LENGTH "${_full}" _full_len)
    if(_full_len GREATER 7)
        string(SUBSTRING "${_full}" 0 7 _short)
    else()
        set(_short "${_full}")
    endif()
    set(ENHANCED_GIT_COMMIT "${_short}" PARENT_SCOPE)
    set(ENHANCED_GIT_COMMIT_FULL "${_full}" PARENT_SCOPE)
    set(ENHANCED_BUILD_TYPE_EXPR
        "$<IF:$<BOOL:${CMAKE_BUILD_TYPE}>,${CMAKE_BUILD_TYPE},$<CONFIG>>"
        PARENT_SCOPE
    )
    set(ENHANCED_COMPILER_STRING "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}" PARENT_SCOPE)
    set(ENHANCED_BUILD_TARGET "${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR}" PARENT_SCOPE)
endfunction()
