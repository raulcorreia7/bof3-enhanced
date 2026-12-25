bof3_add_library(
    bof3_updater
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
    PUBLIC_LIBS bof3_core bof3_machine
    PRIVATE_LIBS bof3_build_info bof3_http bof3_toml libzip::zip ZLIB::ZLIB SDL3::SDL3
    SYSTEM_PRIVATE_INCLUDES "${PROJECT_SOURCE_DIR}/third_party/picosha2"
)
bof3_enable_stl_pch(bof3_updater <chrono>)
