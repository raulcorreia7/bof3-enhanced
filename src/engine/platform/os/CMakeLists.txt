set(_platform_sources
    cpu.cpp
    file_watcher_os.cpp
    os.cpp
)
if(EMSCRIPTEN)
    list(APPEND _platform_sources
        ../wasm/os.cpp
        ../stub/symbolize.cpp
        ../posix/file_watcher_scan.cpp
        ../stub/file_watcher_poll.cpp
    )
elseif(WIN32)
    list(APPEND _platform_sources
        ../win32/os.cpp
        ../stub/symbolize.cpp
        ../win32/file_watcher.cpp
    )
elseif(APPLE)
    list(APPEND _platform_sources
        ../posix/os.cpp
        ../macos/os.cpp
        ../stub/symbolize.cpp
        ../posix/file_watcher_scan.cpp
        ../macos/file_watcher.cpp
    )
elseif(LINUX OR ANDROID)
    list(APPEND _platform_sources
        ../posix/os.cpp
        ../linux/os.cpp
        ../linux/symbolize.cpp
        ../posix/file_watcher_scan.cpp
    )
    if(ANDROID)
        list(APPEND _platform_sources ../stub/file_watcher_poll.cpp)
    else()
        list(APPEND _platform_sources ../linux/file_watcher.cpp)
    endif()
else()
    list(APPEND _platform_sources
        ../posix/os.cpp
        ../posix/os_stub.cpp
        ../stub/symbolize.cpp
        ../posix/file_watcher_scan.cpp
        ../stub/file_watcher_poll.cpp
    )
endif()
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)
bof3_add_library(
    platform
    SOURCES ${_platform_sources}
    HEADERS os.h
    PUBLIC_LIBS Threads::Threads
)
if(WIN32)
    target_link_libraries(platform PRIVATE psapi)
elseif(LINUX OR ANDROID)
    target_link_libraries(platform PRIVATE ${CMAKE_DL_LIBS})
endif()
