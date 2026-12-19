add_library(
    bof3_core
    STATIC
    arena.cpp
    clock.cpp
    fs.cpp
    log.cpp
    memory.cpp
    strings.cpp
    sys_stats.cpp
    task_pool.cpp
    telemetry.cpp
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
            endian.h
            fs.h
            geometry.h
            hash.h
            log.h
            math.h
            memory.h
            profile.h
            raii.h
            strings.h
            sys_stats.h
            task_pool.h
            telemetry.h
            trace.h
)
target_link_libraries(
    bof3_core
    PUBLIC bof3_platform
    PRIVATE bof3_warnings
)
if(BOF3_SPDLOG_TARGET)
    target_link_libraries(bof3_core PRIVATE "${BOF3_SPDLOG_TARGET}")
    target_compile_definitions(bof3_core PRIVATE BOF3_ENABLE_SPDLOG=1)
endif()

add_library(bof3_platform STATIC os.cpp os_symbolize.cpp)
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
