if(NOT TARGET engine_core)
    return()
endif()

bof3_add_library(
    features
    SOURCES
        cheats/cheats.cpp
        registry.cpp
    HEADERS
        cheats/cheats.h
        feature_registry.h
        registry.h
    PUBLIC_LIBS engine_core settings machine psx core rewind
    PRIVATE_LIBS tomlpp
)
if(ENHANCED_HAS_SDL)
    target_link_libraries(features PUBLIC ui_toolkit)
    target_compile_definitions(features PUBLIC ENGINE_HAS_SDL=1)
endif()
if(BOF3_PK4 AND BOF3_ENHANCED)
    target_sources(
        features
        PRIVATE
            mods/packs.cpp
            mods/mod_catalog.cpp
            mods/mod_profile.cpp
    )
    if(ENHANCED_HAS_SDL)
        target_sources(
            features
            PRIVATE
                mods/catalog_provider.cpp
                mods/mod_manager.cpp
                mods/mod_store.cpp
                mods/languages.cpp
        )
        target_link_libraries(features PRIVATE libzip::zip SDL3::SDL3)
    endif()
    target_include_directories(features SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party/picosha2")
endif()
bof3_enable_stl_pch(
    features
    <chrono>
    "api/runtime/gameplay.h"
    "base/log/log.h"
    "engine/settings/options.h"
)
