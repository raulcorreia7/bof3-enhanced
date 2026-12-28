bof3_add_library(
    build_info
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
        fs/file_watcher.cpp
        fs/fs.cpp
        jobs/task_pool.cpp
        json/json.cpp
        log/log.cpp
        log/metrics.cpp
        log/sys_stats.cpp
        log/trace.cpp
        math/sha256.cpp
        memory/arena.cpp
        memory/memory.cpp
        memory/scratch_arena.cpp
        text/strings.cpp
        text/utf8.cpp
        toml/toml.cpp
    HEADERS
        clock.h
        feature_flags.h
        fs/file_watcher.h
        fs/fs.h
        jobs/task_pool.h
        json/json.h
        log/log.h
        log/log_core.h
        log/metrics.h
        log/profile.h
        log/sys_stats.h
        log/trace.h
        math/bits.h
        math/endian.h
        math/geometry.h
        math/hash.h
        math/math.h
        math/rng.h
        math/sha256.h
        memory/arena.h
        memory/cache_pool.h
        memory/memory.h
        memory/memory_view.h
        memory/raii.h
        memory/scratch_arena.h
        memory/string_map.h
        os/cpu.h
        state_machine.h
        text/strings.h
        text/utf8.h
        toml/toml.h
        toml/toml_table.h
    PUBLIC_LIBS platform ankerl::unordered_dense
    PRIVATE_LIBS yyjson::yyjson wuffs::wuffs
)
bof3_add_pch_anchor(stl_pch)
bof3_enable_stl_pch(core <chrono>)

set(_platform_sources
    os/cpu.cpp
    os/file_watcher_os.cpp
    os/os.cpp
)
if(EMSCRIPTEN)
    list(APPEND _platform_sources
        os/wasm/os.cpp
        os/stub/symbolize.cpp
        os/posix/file_watcher_scan.cpp
        os/stub/file_watcher_poll.cpp
    )
elseif(WIN32)
    list(APPEND _platform_sources
        os/win32/os.cpp
        os/stub/symbolize.cpp
        os/win32/file_watcher.cpp
    )
elseif(APPLE)
    list(APPEND _platform_sources
        os/posix/os.cpp
        os/macos/os.cpp
        os/stub/symbolize.cpp
        os/posix/file_watcher_scan.cpp
        os/macos/file_watcher.cpp
    )
elseif(LINUX OR ANDROID)
    list(APPEND _platform_sources
        os/posix/os.cpp
        os/linux/os.cpp
        os/linux/symbolize.cpp
        os/posix/file_watcher_scan.cpp
    )
    if(ANDROID)
        list(APPEND _platform_sources os/stub/file_watcher_poll.cpp)
    else()
        list(APPEND _platform_sources os/linux/file_watcher.cpp)
    endif()
else()
    list(APPEND _platform_sources
        os/posix/os.cpp
        os/posix/os_stub.cpp
        os/stub/symbolize.cpp
        os/posix/file_watcher_scan.cpp
        os/stub/file_watcher_poll.cpp
    )
endif()
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)
bof3_add_library(
    platform
    SOURCES ${_platform_sources}
    HEADERS os/os.h
    PUBLIC_LIBS Threads::Threads
)
if(WIN32)
    target_link_libraries(platform PRIVATE psapi)
elseif(LINUX OR ANDROID)
    target_link_libraries(platform PRIVATE ${CMAKE_DL_LIBS})
endif()
