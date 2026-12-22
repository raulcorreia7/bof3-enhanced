add_library(bof3_build_info STATIC build_info.cpp)
target_sources(
    bof3_build_info
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES build_info.h
)
target_include_directories(bof3_build_info PUBLIC "${PROJECT_SOURCE_DIR}/src")
set(_build_commit_header "${CMAKE_CURRENT_BINARY_DIR}/generated/build_commit.h")
set(ENGINE_BUILD_COMMIT_INCLUDE_DIR
    "${CMAKE_CURRENT_BINARY_DIR}/generated"
    CACHE INTERNAL "Directory containing generated build_commit.h"
)
set(_decomp_commit_dir "${BOF3_DECOMP_DIR}")
if(NOT _decomp_commit_dir)
    set(_decomp_commit_dir "${PROJECT_SOURCE_DIR}/third_party/bof3-decomp")
endif()
target_include_directories(bof3_build_info PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
add_custom_target(
    bof3_build_commit
    COMMAND
        "${CMAKE_COMMAND}"
        "-DHEADER=${_build_commit_header}"
        "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
        "-DDECOMP_DIR=${_decomp_commit_dir}"
        "-DGIT_EXECUTABLE=${ENHANCED_GIT_EXECUTABLE}"
        "-DBUILD_COMMIT=${BOF3_BUILD_COMMIT}"
        -P "${PROJECT_SOURCE_DIR}/cmake/BuildCommit.cmake"
    BYPRODUCTS "${_build_commit_header}"
    COMMENT "Updating build commit metadata"
    VERBATIM
)
add_dependencies(bof3_build_info bof3_build_commit)
set_source_files_properties(
    build_info.cpp
    PROPERTIES
        COMPILE_DEFINITIONS
            "ENHANCED_VERSION=\"${ENHANCED_DISPLAY_VERSION}\";ENHANCED_BUILD_TYPE=\"${ENHANCED_BUILD_TYPE_EXPR}\";ENHANCED_COMPILER=\"${ENHANCED_COMPILER_STRING}\";ENHANCED_BUILD_TARGET=\"${ENHANCED_BUILD_TARGET}\""
        OBJECT_DEPENDS "${_build_commit_header}"
)

add_library(
    bof3_core
    STATIC
    arena.cpp
    clock.cpp
    file_watcher.cpp
    fs.cpp
    log.cpp
    memory.cpp
    strings.cpp
    sys_stats.cpp
    task_pool.cpp
    metrics.cpp
    scratch_arena.cpp
)
target_sources(
    bof3_core
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            arena.h
            bits.h
            clock.h
            cpu.h
            endian.h
            file_watcher.h
            fs.h
            geometry.h
            hash.h
            log.h
            math.h
            memory.h
            profile.h
            raii.h
            scratch_arena.h
            state_machine.h
            strings.h
            sys_stats.h
            task_pool.h
            metrics.h
            trace.h
)
target_link_libraries(
    bof3_core
    PUBLIC bof3_platform
    PRIVATE bof3_warnings
)
if(CORE_SPDLOG_TARGET)
    target_link_libraries(bof3_core PRIVATE "${CORE_SPDLOG_TARGET}")
    target_compile_definitions(bof3_core PRIVATE CORE_ENABLE_SPDLOG=1)
endif()
if(NOT CMAKE_DISABLE_PRECOMPILE_HEADERS AND NOT CMAKE_CXX_CLANG_TIDY)
    target_precompile_headers(
        bof3_core
        PRIVATE
            "$<$<COMPILE_LANGUAGE:CXX>:<cstddef>>"
            "$<$<COMPILE_LANGUAGE:CXX>:<cstdint>>"
            "$<$<COMPILE_LANGUAGE:CXX>:<filesystem>>"
            "$<$<COMPILE_LANGUAGE:CXX>:<string>>"
            "$<$<COMPILE_LANGUAGE:CXX>:<string_view>>"
            "$<$<COMPILE_LANGUAGE:CXX>:<vector>>"
    )
endif()

add_library(bof3_platform STATIC os.cpp os_symbolize.cpp)
if(EMSCRIPTEN)
    target_sources(bof3_platform PRIVATE os_wasm.cpp)
elseif(WIN32)
    target_sources(bof3_platform PRIVATE os_win32.cpp)
else()
    target_sources(bof3_platform PRIVATE os_posix.cpp)
endif()
target_sources(
    bof3_platform
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES os.h
)
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)
target_link_libraries(bof3_platform PUBLIC Threads::Threads PRIVATE bof3_warnings)
if(WIN32)
    target_link_libraries(bof3_platform PRIVATE psapi)
endif()
