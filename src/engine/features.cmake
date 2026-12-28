if(NOT TARGET engine_core)
    return()
endif()

bof3_add_library(
    features
    SOURCES
        cheats/cheats.cpp
        modding/native_mod_loader.cpp
        registry.cpp
    HEADERS
        cheats/cheats.h
        feature_registry.h
        modding/catalog_provider.h
        modding/mod_catalog.h
        modding/mod_manager.h
        modding/mod_profile.h
        modding/mod_store.h
        modding/native_mod_loader.h
        modding/script_session.h
        registry.h
    PUBLIC_LIBS engine_core settings machine psx core rewind
    PRIVATE_LIBS tomlpp
)
if(ENHANCED_HAS_SDL)
    target_sources(features PRIVATE modding/mod_manifest.cpp)
    target_link_libraries(features PUBLIC ui_toolkit)
    target_compile_definitions(features PUBLIC ENGINE_HAS_SDL=1)
endif()
if(BOF3_PK4 AND BOF3_ENHANCED)
    target_sources(
        features
        PRIVATE
            modding/packs.cpp
            modding/mod_catalog.cpp
            modding/mod_profile.cpp
    )
    if(ENHANCED_HAS_SDL)
        target_sources(
            features
            PRIVATE
                modding/catalog_provider.cpp
                modding/mod_manager.cpp
                modding/mod_store.cpp
                modding/languages.cpp
        )
        target_link_libraries(features PRIVATE libzip::zip)
    endif()
endif()
bof3_enable_stl_pch(
    features
    <chrono>
    "sdk/runtime/gameplay.h"
    "engine/core/log/log.h"
    "engine/settings/options.h"
)
