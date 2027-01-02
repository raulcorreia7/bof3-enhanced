# Settings layer: options, TOML serialization, and keybindings.
bof3_add_library(
    settings
    SOURCES
        input/keybindings.cpp
        settings/options.cpp
        settings/setting_text.cpp
        settings/settings_audio.cpp
        settings/settings_cheats.cpp
        settings/settings_display.cpp
        settings/settings_gameplay.cpp
        settings/settings_io.cpp
        settings/settings_meta.cpp
        settings/settings_scene.cpp
        settings/settings_table.cpp
        settings/settings_updates.cpp
    HEADERS
        input/keybindings.h
        settings/audio_settings.h
        settings/cheat_settings.h
        settings/cli_options.h
        settings/debug_settings.h
        settings/gameplay_settings.h
        settings/mod_settings.h
        settings/options.h
        settings/paths.h
        settings/setting_text.h
        settings/settings_meta.h
        settings/settings_table.h
        settings/ui_settings.h
        settings/video_settings.h
    PUBLIC_LIBS core build_info scaling platform_api
    PRIVATE_LIBS tomlpp psx
    PUBLIC_INCLUDES "${PROJECT_SOURCE_DIR}/src/sdk"
)
set_target_properties(settings PROPERTIES VERIFY_INTERFACE_HEADER_SETS ON)
if(ENHANCED_HAS_SDL)
    target_compile_definitions(settings PUBLIC ENGINE_HAS_SDL=1)
endif()
if(BOF3_PK4 AND BOF3_ENHANCED)
    target_compile_definitions(settings PUBLIC ENHANCED_PK4=1)
    if(ENHANCED_HAS_SDL)
        target_compile_definitions(settings PUBLIC ENGINE_MOD_MANAGER=1)
        if(BOF3_TEXTURE_PACK)
            target_compile_definitions(settings PUBLIC ENGINE_TEXTURE_PACK=1)
        endif()
    endif()
endif()
bof3_enable_stl_pch(
    settings
    <chrono>
    "sdk/runtime/gameplay.h"
    "engine/core/log/log.h"
    "engine/settings/options.h"
)

# Engine core layer: VFS/PK4, assets, media, saves, diagnostics, feedback, worker, and l10n.
set(_engine_core_sources
    assets/asset_cache.cpp
    assets/asset_source.cpp
    assets/perf_loading.cpp
    data/data_loaders.cpp
    dev/console_registry.cpp
    dev/dev_command_dispatch.cpp
    dev/hot_reload.cpp
    dev/inspector_model.cpp
    diagnostics/crash.cpp
    diagnostics/crash_symbolize.cpp
    feedback/feedback.cpp
    layout/hud_layout.cpp
    input/input_script.cpp
    media/brightmap_rules.cpp
    media/texture_decode_cache.cpp
    diagnostics/metrics.cpp
    runtime/saves/save_share.cpp
    saves/save_transfer.cpp
    saves/save_cli.cpp
    saves/saves.cpp
    io/worker.cpp
)

set(_engine_core_headers
    assets/asset_cache.h
    assets/asset_mount.h
    assets/asset_source.h
    assets/lru_cache.h
    assets/pack_archive.h
    assets/perf_loading.h
    data/data_loaders.h
    dev/console_registry.h
    dev/dev_command_dispatch.h
    dev/hot_reload.h
    dev/inspector_model.h
    diagnostics/audio_recorder.h
    diagnostics/crash.h
    diagnostics/metrics.h
    diagnostics/observe.h
    diagnostics/spu_log.h
    feedback/feedback.h
    feedback/feedback_sinks.h
    layout/hud_layout.h
    input/actions.h
    input/host_input.h
    media/brightmap_rules.h
    media/opening.h
    media/texture_decode_cache.h
    media/textures.h
    runtime/saves/save_share.h
    saves/save_transfer.h
    saves/save_cli.h
    saves/saves.h
    io/worker.h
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
        feedback/data_mechanic_catalog.cpp
    )
    list(
        APPEND _engine_core_headers
        feedback/visual_feedback.h
        feedback/mechanic_catalog.h
    )
    # localization.cpp is compiled in ui_toolkit when SDL is enabled so the
    # launcher can use UI toolkit without linking psx/engine_core.
endif()

# Small pure-image decode library shared by engine_core and ui_toolkit without pulling psx.
bof3_add_library(
    image_decode HOT
    SOURCES media/image_decode.cpp
    HEADERS media/image_decode.h
    PUBLIC_LIBS core
)
if(TARGET wuffs::wuffs)
    target_link_libraries(image_decode PRIVATE wuffs::wuffs)
    target_compile_definitions(image_decode PRIVATE ENGINE_HAS_WUFFS=1)
endif()

bof3_add_library(
    engine_core
    SOURCES ${_engine_core_sources}
    HEADERS ${_engine_core_headers}
    PUBLIC_LIBS settings machine psx core rewind build_info image_decode scaling_toml
    PRIVATE_LIBS tomlpp
)
bof3_link_save_codecs(engine_core)
if(TARGET net_http)
    target_sources(
        engine_core
        PRIVATE assets/http_vfs_backend.cpp cdrom/http_disc_source.cpp
        PUBLIC FILE_SET HEADERS BASE_DIRS "${PROJECT_SOURCE_DIR}/src" FILES assets/http_vfs_backend.h cdrom/http_disc_source.h
    )
    target_link_libraries(engine_core PRIVATE net_http)
    target_compile_definitions(engine_core PRIVATE ENGINE_SAVE_HTTP=1)
endif()
if(ENHANCED_HAS_PHYSFS)
    if(TARGET PhysFS::PhysFS-static)
        target_link_libraries(engine_core PRIVATE PhysFS::PhysFS-static)
    elseif(TARGET PhysFS::PhysFS)
        target_link_libraries(engine_core PRIVATE PhysFS::PhysFS)
    elseif(PHYSFS_LIBRARY)
        target_link_libraries(engine_core PRIVATE "${PHYSFS_LIBRARY}")
        target_include_directories(engine_core SYSTEM PRIVATE "${PHYSFS_INCLUDE_DIR}")
    endif()
    target_sources(engine_core PRIVATE assets/asset_source_physfs.cpp)
    if(ANDROID)
        target_sources(engine_core PRIVATE assets/asset_source_physfs_android.cpp)
    else()
        target_sources(engine_core PRIVATE assets/asset_source_physfs_default.cpp)
    endif()
    target_compile_definitions(engine_core PRIVATE ENGINE_HAS_PHYSFS=1)
else()
    target_sources(engine_core PRIVATE assets/asset_source_fallback.cpp)
endif()
if(ENHANCED_HAS_SDL)
    target_sources(
        engine_core
        PRIVATE diagnostics/digest_log.cpp
        PUBLIC FILE_SET HEADERS BASE_DIRS "${PROJECT_SOURCE_DIR}/src" FILES diagnostics/digest_log.h
    )
    target_link_libraries(
        engine_core
        PUBLIC video_sdl host_io
        PRIVATE stb post_filters tex_upscale
    )
    target_compile_definitions(engine_core PUBLIC ENGINE_HAS_SDL=1)
endif()
bof3_enable_stl_pch(
    engine_core
    <chrono>
    "sdk/runtime/gameplay.h"
    "engine/core/log/log.h"
)

if(ENHANCED_HAS_SDL OR BOF3_PK4)
    target_sources(engine_core PRIVATE assets/asset_mount.cpp)
endif()

if(BOF3_PK4 AND BOF3_ENHANCED)
    target_sources(
        engine_core
        PRIVATE
            assets/pack_archive.cpp
    )
    if(ENHANCED_HAS_SDL)
        target_sources(
            engine_core
            PRIVATE media/opening.cpp
        )
        if(BOF3_TEXTURE_PACK)
            target_sources(
                engine_core PRIVATE
                    feedback/spell_playback.cpp
                    media/presentation_assets.cpp
                    media/spell_recipe.cpp
                    media/sprite_extensions.cpp
                    media/textures.cpp
            )
            target_link_libraries(engine_core PRIVATE sdk::modern_abi)
            target_compile_definitions(engine_core PUBLIC ENGINE_TEXTURE_PACK=1)
        endif()
        target_compile_definitions(engine_core PUBLIC ENGINE_MOD_MANAGER=1)
    endif()
    target_link_libraries(engine_core PRIVATE libzip::zip)
    if(TARGET ZLIB::ZLIB)
        target_link_libraries(engine_core PRIVATE ZLIB::ZLIB)
    endif()
    target_compile_definitions(engine_core PUBLIC ENHANCED_PK4=1)
    install(FILES "${PROJECT_SOURCE_DIR}/docs/packs.md" "${PROJECT_SOURCE_DIR}/docs/localization.md"
        DESTINATION docs COMPONENT enhanced)
    if(libzip_SOURCE_DIR)
        install(FILES "${libzip_SOURCE_DIR}/LICENSE" DESTINATION licenses RENAME libzip.txt
            COMPONENT enhanced)
    endif()
endif()

include(features.cmake)
