bof3_add_library(
    updater
    SOURCES
        component_updater.cpp
        content.cpp
        content_download.cpp
        pending_update.cpp
        update.cpp
        update_archive.cpp
        update_apply.cpp
    HEADERS
        component_updater.h
        content.h
        update.h
    PUBLIC_LIBS core machine net_http
    PRIVATE_LIBS build_info tomlpp libzip::zip ZLIB::ZLIB
)
set_target_properties(updater PROPERTIES VERIFY_INTERFACE_HEADER_SETS ON)
bof3_enable_stl_pch(updater <chrono>)
