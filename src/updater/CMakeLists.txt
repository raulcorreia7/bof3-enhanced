bof3_add_library(
    updater
    SOURCES
        component_updater.cpp
        content.cpp
        pending_update.cpp
        update.cpp
        update_archive.cpp
        update_apply.cpp
    HEADERS
        component_updater.h
        content.h
        update.h
    PUBLIC_LIBS core machine
    PRIVATE_LIBS build_info net_http tomlpp libzip::zip ZLIB::ZLIB SDL3::SDL3
    SYSTEM_PRIVATE_INCLUDES "${PROJECT_SOURCE_DIR}/third_party/picosha2"
)
bof3_enable_stl_pch(updater <chrono>)
