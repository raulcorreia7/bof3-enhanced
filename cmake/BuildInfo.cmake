# Resolve compiler and target metadata embedded by --version and --build-info. The Git commit is
# generated into a header at build time so new commits do not reconfigure the build.

set(BOF3_BUILD_COMMIT ""
    CACHE STRING "Full Git commit SHA embedded in build info (defaults to HEAD from Git at build time)")

function(bof3_resolve_build_info)
    set(ENHANCED_GIT_EXECUTABLE "" PARENT_SCOPE)
    if(BOF3_BUILD_COMMIT STREQUAL "")
        find_package(Git QUIET)
        if(GIT_FOUND)
            set(ENHANCED_GIT_EXECUTABLE "${GIT_EXECUTABLE}" PARENT_SCOPE)
        endif()
    endif()
    set(ENHANCED_BUILD_TYPE_EXPR
        "$<IF:$<BOOL:${CMAKE_BUILD_TYPE}>,${CMAKE_BUILD_TYPE},$<CONFIG>>"
        PARENT_SCOPE
    )
    set(ENHANCED_COMPILER_STRING "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}" PARENT_SCOPE)
    set(ENHANCED_BUILD_TARGET "${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR}" PARENT_SCOPE)
endfunction()
