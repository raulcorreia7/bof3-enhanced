if(NOT TARGET bof3_engine_core)
    return()
endif()

# Manifest parsing is needed by engine_core's native_mod_loader without pulling in bof3_features.
target_sources(bof3_engine_core PRIVATE mods/script/manifest.cpp)

add_library(
    bof3_features
    STATIC
    cheats/cheats.cpp
    registry.cpp
)
target_sources(
    bof3_features
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            cheats/cheat_settings.h
            cheats/cheats.h
            feature_registry.h
            registry.h
)
target_link_libraries(
    bof3_features
    PUBLIC bof3_engine_core bof3_settings bof3_machine bof3_psx bof3_core bof3_rewind
    PRIVATE bof3_toml bof3_warnings
)
target_include_directories(bof3_features PUBLIC "${PROJECT_SOURCE_DIR}/src")
if(ENHANCED_HAS_SDL)
    target_link_libraries(bof3_features PUBLIC bof3_ui_toolkit)
    target_compile_definitions(bof3_features PUBLIC ENGINE_HAS_SDL=1)
endif()
if(BOF3_PK4 AND BOF3_ENHANCED)
    target_sources(
        bof3_features
        PRIVATE
            mods/packs.cpp
            mods/mod_catalog.cpp
            mods/mod_profile.cpp
    )
    if(ENHANCED_HAS_SDL)
        target_sources(
            bof3_features
            PRIVATE
                mods/catalog_provider.cpp
                mods/mod_manager.cpp
                mods/mod_store.cpp
                mods/languages.cpp
        )
        target_link_libraries(bof3_features PRIVATE libzip::zip SDL3::SDL3)
    endif()
    target_include_directories(bof3_features SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party/picosha2")
endif()
bof3_enable_stl_pch(
    bof3_features
    <chrono>
    "api/runtime/gameplay.h"
    "base/log.h"
    "engine/settings/options.h"
)
