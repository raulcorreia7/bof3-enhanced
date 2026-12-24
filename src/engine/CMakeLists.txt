# Settings layer: options, TOML serialization, and keybindings.
add_library(
    bof3_settings
    STATIC
    input/keybindings.cpp
    settings/options.cpp
    settings/setting_text.cpp
    settings/settings_audio.cpp
    settings/settings_cheats.cpp
    settings/settings_display.cpp
    settings/settings_gameplay.cpp
    settings/settings_io.cpp
    settings/settings_meta.cpp
    settings/settings_registry.cpp
    settings/settings_scene.cpp
    settings/settings_table.cpp
    settings/settings_updates.cpp
)
target_sources(
    bof3_settings
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            feature_flags.h
            input/keybindings.h
            settings/audio_settings.h
            settings/cli_options.h
            settings/debug_settings.h
            settings/gameplay_settings.h
            settings/mod_settings.h
            settings/options.h
            settings/paths.h
            settings/setting_text.h
            settings/settings_detail.h
            settings/settings_meta.h
            settings/settings_registry.h
            settings/settings_table.h
            settings/ui_settings.h
            settings/video_settings.h
)
target_link_libraries(
    bof3_settings
    PUBLIC bof3_core bof3_build_info
    PRIVATE bof3_toml bof3_warnings
)
target_include_directories(bof3_settings PUBLIC "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/api")
if(ENHANCED_HAS_SDL)
    target_compile_definitions(bof3_settings PUBLIC ENGINE_HAS_SDL=1)
endif()
if(BOF3_PK4 AND BOF3_ENHANCED)
    option(BOF3_TEXTURE_PACK "Read GPU-ready RGBA texture overrides from PK4" ON)
    target_compile_definitions(bof3_settings PUBLIC ENHANCED_PK4=1)
    if(ENHANCED_HAS_SDL)
        target_compile_definitions(bof3_settings PUBLIC ENGINE_MOD_MANAGER=1)
        if(BOF3_TEXTURE_PACK)
            target_compile_definitions(bof3_settings PUBLIC ENGINE_TEXTURE_PACK=1)
        endif()
    endif()
endif()
bof3_enable_stl_pch(
    bof3_settings
    <chrono>
    "api/runtime/gameplay.h"
    "base/log.h"
    "engine/settings/options.h"
)

# Engine core layer: VFS/PK4, assets, media, saves, diagnostics, feedback, worker, and l10n.
set(_engine_core_sources
    asset_cache.cpp
    asset_source.cpp
    dev/console_registry.cpp
    dev/hot_reload.cpp
    dev/inspector_model.cpp
    diagnostics/crash.cpp
    diagnostics/crash_symbolize.cpp
    diagnostics/flight_replay.cpp
    feedback/feedback.cpp
    input/input_script.cpp
    media/brightmap_rules.cpp
    media/texture_decode_cache.cpp
    native_mod_loader.cpp
    diagnostics/metrics.cpp
    perf_loading.cpp
    saves/save_cli.cpp
    saves/saves.cpp
    worker.cpp
)

set(_engine_core_headers
    asset_cache.h
    asset_mount.h
    asset_source.h
    dev/console_registry.h
    dev/hot_reload.h
    dev/inspector_model.h
    diagnostics/audio_recorder.h
    diagnostics/crash.h
    diagnostics/flight_replay.h
    diagnostics/format_stack.h
    diagnostics/metrics.h
    diagnostics/observe.h
    diagnostics/spu_log.h
    feedback/feedback.h
    feedback/feedback_sinks.h
    input/actions.h
    input/host_input.h
    localization.h
    lru_cache.h
    media/brightmap_rules.h
    media/opening.h
    media/texture_decode_cache.h
    media/textures.h
    native_mod_loader.h
    pack_archive.h
    perf_loading.h
    saves/save_cli.h
    saves/saves.h
    worker.h
)

if(ENHANCED_HAS_SDL)
    list(
        APPEND _engine_core_sources
        diagnostics/audio_recorder.cpp
        feedback/feedback_sinks.cpp
        feedback/visual_feedback.cpp
        input/actions.cpp
        diagnostics/observe.cpp
        diagnostics/spu_log.cpp
        visuals/mechanic_catalog.cpp
        mod_manifest.cpp
        ../ui/toolkit/hud_layout.cpp
    )
    list(
        APPEND _engine_core_headers
        feedback/visual_feedback.h
        visuals/mechanic_catalog.h
        ../ui/toolkit/hud_layout.h
    )
    # localization.cpp is compiled in bof3_ui_toolkit when SDL is enabled so the
    # launcher can use UI toolkit without linking bof3_psx/bof3_engine_core.
endif()

# Small pure-image decode library shared by bof3_engine_core and bof3_ui_toolkit without pulling bof3_psx.
add_library(bof3_image_decode STATIC media/image_decode.cpp)
target_sources(
    bof3_image_decode
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES media/image_decode.h
)
target_link_libraries(bof3_image_decode PUBLIC bof3_core PRIVATE bof3_warnings)
target_include_directories(bof3_image_decode PUBLIC "${PROJECT_SOURCE_DIR}/src")
if(TARGET bof3_stb_image)
    target_link_libraries(bof3_image_decode PRIVATE bof3_stb_image)
    target_compile_definitions(bof3_image_decode PRIVATE ENGINE_HAS_STB_IMAGE=1)
endif()

add_library(bof3_engine_core STATIC ${_engine_core_sources})
target_sources(
    bof3_engine_core
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES ${_engine_core_headers}
)
target_link_libraries(
    bof3_engine_core
    PUBLIC bof3_settings bof3_machine bof3_psx bof3_core bof3_rewind bof3_build_info bof3_image_decode
    PRIVATE bof3_toml bof3_warnings
)
if(ENHANCED_HAS_PHYSFS)
    if(TARGET PhysFS::PhysFS-static)
        target_link_libraries(bof3_engine_core PRIVATE PhysFS::PhysFS-static)
    elseif(TARGET PhysFS::PhysFS)
        target_link_libraries(bof3_engine_core PRIVATE PhysFS::PhysFS)
    elseif(PHYSFS_LIBRARY)
        target_link_libraries(bof3_engine_core PRIVATE "${PHYSFS_LIBRARY}")
        target_include_directories(bof3_engine_core SYSTEM PRIVATE "${PHYSFS_INCLUDE_DIR}")
    endif()
    target_sources(bof3_engine_core PRIVATE asset_source_physfs.cpp)
    target_compile_definitions(bof3_engine_core PRIVATE ENGINE_HAS_PHYSFS=1)
else()
    target_sources(bof3_engine_core PRIVATE asset_source_fallback.cpp)
endif()
if(TARGET bof3_stb_image)
    target_link_libraries(bof3_engine_core PRIVATE bof3_stb_image)
    target_compile_definitions(bof3_engine_core PRIVATE ENGINE_HAS_STB_IMAGE=1)
endif()
target_include_directories(bof3_engine_core SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party/picosha2")
target_include_directories(bof3_engine_core PUBLIC "${PROJECT_SOURCE_DIR}/src")
if(ENHANCED_HAS_SDL)
    target_link_libraries(
        bof3_engine_core
        PUBLIC bof3_video_sdl bof3_host_io bof3_digest_log
        PRIVATE SDL3::SDL3 bof3_stb bof3_post_filters bof3_tex_upscale
    )
    target_compile_definitions(bof3_engine_core PUBLIC ENGINE_HAS_SDL=1)
endif()
bof3_enable_stl_pch(
    bof3_engine_core
    <chrono>
    "api/runtime/gameplay.h"
    "base/log.h"
    "engine/settings/options.h"
)

if(BOF3_PK4 AND BOF3_ENHANCED)
    target_sources(
        bof3_engine_core
        PRIVATE
            pack_archive.cpp
            asset_mount.cpp
    )
    if(ENHANCED_HAS_SDL)
        target_sources(
            bof3_engine_core
            PRIVATE media/opening.cpp
        )
        option(BOF3_TEXTURE_PACK "Read GPU-ready RGBA texture overrides from PK4" ON)
        if(BOF3_TEXTURE_PACK)
            target_sources(bof3_engine_core PRIVATE media/textures.cpp)
            target_compile_definitions(bof3_engine_core PUBLIC ENGINE_TEXTURE_PACK=1)
        endif()
        target_compile_definitions(bof3_engine_core PUBLIC ENGINE_MOD_MANAGER=1)
    endif()
    target_link_libraries(bof3_engine_core PRIVATE libzip::zip)
    if(TARGET ZLIB::ZLIB)
        target_link_libraries(bof3_engine_core PRIVATE ZLIB::ZLIB)
    endif()
    target_compile_definitions(bof3_engine_core PUBLIC ENHANCED_PK4=1)
    install(FILES "${PROJECT_SOURCE_DIR}/docs/packs.md" "${PROJECT_SOURCE_DIR}/docs/localization.md"
        DESTINATION docs COMPONENT enhanced)
    if(libzip_SOURCE_DIR)
        install(FILES "${libzip_SOURCE_DIR}/LICENSE" DESTINATION licenses RENAME libzip.txt
            COMPONENT enhanced)
    endif()
endif()
