bof3_add_library(
    build_info
    NO_WARNINGS
    SOURCES build_info.cpp
    HEADERS build_info.h
    PRIVATE_INCLUDES "${CMAKE_CURRENT_BINARY_DIR}/generated"
)
set(_build_commit_header "${CMAKE_CURRENT_BINARY_DIR}/generated/build_commit.h")
set(ENGINE_BUILD_COMMIT_INCLUDE_DIR
    "${CMAKE_CURRENT_BINARY_DIR}/generated"
    CACHE INTERNAL "Directory containing generated build_commit.h"
)
set(_decomp_commit_dir "${BOF3_DECOMP_DIR}")
if(NOT _decomp_commit_dir)
    set(_decomp_commit_dir "${PROJECT_SOURCE_DIR}/third_party/bof3-decomp")
endif()
add_custom_target(
    build_commit
    COMMAND
        "${CMAKE_COMMAND}"
        "-DHEADER=${_build_commit_header}"
        "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
        "-DDECOMP_DIR=${_decomp_commit_dir}"
        "-DGIT_EXECUTABLE=${ENHANCED_GIT_EXECUTABLE}"
        "-DBUILD_COMMIT=${BOF3_BUILD_COMMIT}"
        -P "${PROJECT_SOURCE_DIR}/cmake/Options.cmake"
    BYPRODUCTS "${_build_commit_header}"
    COMMENT "Updating build commit metadata"
    VERBATIM
)
add_dependencies(build_info build_commit)
set_source_files_properties(
    build_info.cpp
    PROPERTIES
        COMPILE_DEFINITIONS
            "ENHANCED_VERSION=\"${ENHANCED_DISPLAY_VERSION}\";ENHANCED_BUILD_TYPE=\"${ENHANCED_BUILD_TYPE_EXPR}\";ENHANCED_COMPILER=\"${ENHANCED_COMPILER_STRING}\";ENHANCED_BUILD_TARGET=\"${ENHANCED_BUILD_TARGET}\""
        OBJECT_DEPENDS "${_build_commit_header}"
)

bof3_add_library(
    core
    HOT
    SOURCES
        clock.cpp
        file_watcher.cpp
        fs.cpp
        json.cpp
        log.cpp
        memory.cpp
        strings.cpp
        sys_stats.cpp
        task_pool.cpp
        metrics.cpp
        scratch_arena.cpp
        utf8.cpp
    HEADERS
        arena.h
        bits.h
        clock.h
        cpu.h
        endian.h
        event_bus.h
        feature_flags.h
        file_watcher.h
        fs.h
        geometry.h
        hash.h
        json.h
        log.h
        log_core.h
        cache_pool.h
        math.h
        memory.h
        memory_view.h
        profile.h
        raii.h
        scratch_arena.h
        state_machine.h
        string_map.h
        strings.h
        sys_stats.h
        task_pool.h
        metrics.h
        trace.h
        utf8.h
    PUBLIC_LIBS platform ankerl::unordered_dense
    PRIVATE_LIBS yyjson::yyjson
)
bof3_add_pch_anchor(stl_pch)
bof3_enable_stl_pch(core <chrono>)

set(_platform_src os_posix.cpp)
if(EMSCRIPTEN)
    set(_platform_src os_wasm.cpp)
elseif(WIN32)
    set(_platform_src os_win32.cpp)
endif()
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)
bof3_add_library(
    platform
    SOURCES os.cpp os_symbolize.cpp "${_platform_src}"
    HEADERS os.h
    PUBLIC_LIBS Threads::Threads
)
if(WIN32)
    target_link_libraries(platform PRIVATE psapi)
endif()
