add_library(
    bof3_updater
    STATIC
    component_updater.cpp
    content.cpp
    pending_update.cpp
    update.cpp
    update_archive.cpp
    update_apply.cpp
)
target_sources(
    bof3_updater
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES component_updater.h content.h update.h
)
target_link_libraries(
    bof3_updater
    PUBLIC bof3_core bof3_machine
    PRIVATE
        bof3_build_info
        bof3_http
        bof3_toml
        libzip::zip
        ZLIB::ZLIB
        SDL3::SDL3
        bof3_warnings
)
target_include_directories(bof3_updater PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_include_directories(
    bof3_updater SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party/picosha2"
)
bof3_enable_stl_pch(bof3_updater <chrono>)
