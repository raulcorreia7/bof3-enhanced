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
)
target_link_libraries(
    bof3_core
    PUBLIC bof3_platform
    PRIVATE bof3_warnings
)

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

if(BOF3_ENHANCED OR BUILD_TESTING)
    set(_base_extras_sources worker.cpp)
    if(BOF3_HAS_SDL)
        list(APPEND _base_extras_sources localization.cpp utf8.cpp)
    endif()
    add_library(bof3_base_extras STATIC ${_base_extras_sources})
    target_sources(
        bof3_base_extras
        PUBLIC
            FILE_SET HEADERS
            BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
            FILES
                localization.h
                utf8.h
                worker.h
    )
    target_link_libraries(
        bof3_base_extras
        PUBLIC bof3_core
        PRIVATE bof3_toml bof3_warnings
    )
    if(BOF3_HAS_SDL)
        target_link_libraries(bof3_base_extras PRIVATE SDL3::SDL3)
    endif()
endif()
