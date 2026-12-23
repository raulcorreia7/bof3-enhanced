if(NOT TARGET bof3_engine)
    return()
endif()

target_sources(
    bof3_engine
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            cheats/cheat_settings.h
            cheats/cheats.h
    PRIVATE
        cheats/cheats.cpp
        mods/script/manifest.cpp
        registry.cpp
)

if(BOF3_PK4 AND BOF3_ENHANCED)
    target_sources(
        bof3_engine
        PRIVATE
            mods/packs.cpp
            mods/mod_catalog.cpp
            mods/mod_profile.cpp
    )
    if(ENHANCED_HAS_SDL)
        target_sources(
            bof3_engine
            PRIVATE
                mods/catalog_provider.cpp
                mods/mod_manager.cpp
                mods/mod_store.cpp
                mods/languages.cpp
        )
    endif()
endif()
