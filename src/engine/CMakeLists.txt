set(_engine_sources
    asset_cache.cpp
    asset_source.cpp
    diagnostics/build_info.cpp
    diagnostics/crash.cpp
    diagnostics/crash_symbolize.cpp
    ../features/cheats/cheats.cpp
    ../features/mods/v1/manifest.cpp
    ../features/registry.cpp
    input/input_script.cpp
    input/keybindings.cpp
    media/image_decode.cpp
    media/texture_decode_cache.cpp
    native_mod_loader.cpp
    diagnostics/metrics.cpp
    perf_loading.cpp
    settings/options.cpp
    saves/save_cli.cpp
    saves/saves.cpp
    settings/settings_audio.cpp
    settings/settings_cheats.cpp
    settings/settings_display.cpp
    settings/settings_gameplay.cpp
    settings/settings_io.cpp
    settings/settings_scene.cpp
    settings/settings_table.cpp
    worker.cpp
)

set(_engine_headers
    asset_cache.h
    asset_source.h
    ../app/enhanced/game_main.h
    localization.h
    media/image_decode.h
    media/texture_decode_cache.h
    native_mod_loader.h
    perf_loading.h
    utf8.h
    worker.h
)

if(BOF3_HAS_SDL)
    list(
        APPEND _engine_sources
        localization.cpp
        utf8.cpp
        diagnostics/audio_recorder.cpp
        ../app/enhanced/doctor.cpp
        ../app/enhanced/game_main.cpp
        input/actions.cpp
        diagnostics/observe.cpp
        ../app/enhanced/session_boot.cpp
        ../app/enhanced/session_loop.cpp
        diagnostics/spu_log.cpp
        ../ui/toolkit/backend.cpp
        ../ui/screens/bindings_view.cpp
        ../ui/screens/boot.cpp
        ../ui/toolkit/canvas.cpp
        ../ui/toolkit/components.cpp
        ../ui/screens/console.cpp
        ../ui/toolkit/font_atlas.cpp
        ../ui/toolkit/fonts.cpp
        ../ui/toolkit/fonts_data.cpp
        ../ui/screens/hud.cpp
        ../ui/screens/memcard_view.cpp
        ../ui/screens/menu.cpp
        ../ui/screens/mod_theme.cpp
        ../ui/screens/mods_view.cpp
        ../ui/screens/overlay.cpp
        ../ui/screens/party_editor_view.cpp
        ../ui/screens/pocket_guide.cpp
        ../ui/toolkit/prompts.cpp
        ../ui/screens/radial.cpp
        ../ui/screens/save_overlay.cpp
        ../ui/screens/search_view.cpp
        ../ui/screens/setting_rows.cpp
        ../ui/screens/settings.cpp
        ../ui/screens/settings_categories.cpp
        ../ui/screens/settings_tabs.cpp
        ../ui/toolkit/skin_atlas.cpp
        ../ui/toolkit/text_layer.cpp
        ../ui/screens/title_menu.cpp
        ../ui/screens/views.cpp
        ../ui/toolkit/widgets.cpp
    )
endif()

add_library(bof3_engine STATIC ${_engine_sources})
target_sources(
    bof3_engine
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES ${_engine_headers}
)
target_link_libraries(
    bof3_engine
    PUBLIC bof3_machine bof3_psx bof3_core bof3_rewind
    PRIVATE bof3_toml bof3_warnings
)
if(BOF3_PHYSFS_FOUND)
    if(TARGET PhysFS::PhysFS-static)
        target_link_libraries(bof3_engine PRIVATE PhysFS::PhysFS-static)
    elseif(TARGET PhysFS::PhysFS)
        target_link_libraries(bof3_engine PRIVATE PhysFS::PhysFS)
    elseif(PHYSFS_LIBRARY)
        target_link_libraries(bof3_engine PRIVATE "${PHYSFS_LIBRARY}")
        target_include_directories(bof3_engine SYSTEM PRIVATE "${PHYSFS_INCLUDE_DIR}")
    endif()
    target_compile_definitions(bof3_engine PRIVATE BOF3_HAS_PHYSFS=1)
endif()
if(BOF3_STB_IMAGE_INCLUDE_DIR)
    add_library(bof3_stb_image STATIC media/stb_image_impl.c)
    set_target_properties(
        bof3_stb_image
        PROPERTIES
            C_STANDARD 11
            C_STANDARD_REQUIRED ON
    )
    if(MSVC)
        target_compile_options(bof3_stb_image PRIVATE /W0)
    else()
        target_compile_options(bof3_stb_image PRIVATE -w)
    endif()
    target_include_directories(bof3_stb_image SYSTEM PRIVATE "${BOF3_STB_IMAGE_INCLUDE_DIR}")
    target_link_libraries(bof3_engine PRIVATE bof3_stb_image)
    target_compile_definitions(bof3_engine PRIVATE BOF3_HAS_STB_IMAGE=1)
endif()
if(BOF3_ENABLE_WUFFS)
    target_include_directories(bof3_engine SYSTEM PRIVATE "${BOF3_WUFFS_INCLUDE_DIR}")
    target_compile_definitions(bof3_engine PRIVATE BOF3_ENABLE_WUFFS=1)
endif()
target_include_directories(bof3_engine SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party/picosha2")
target_include_directories(bof3_engine PUBLIC "${PROJECT_SOURCE_DIR}/src")
find_package(Git QUIET)
set(BOF3_GIT_COMMIT "unknown")
if(GIT_FOUND)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" --git-dir=.git rev-parse --path-format=relative --git-dir --git-common-dir --short HEAD
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
        OUTPUT_VARIABLE _bof3_git_info
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE _bof3_git_rc
    )
    if(_bof3_git_rc EQUAL 0 AND NOT _bof3_git_info STREQUAL "")
        string(REPLACE "\n" ";" _bof3_git_info "${_bof3_git_info}")
        list(POP_FRONT _bof3_git_info _git_dir _git_common BOF3_GIT_COMMIT)

        # MSYS Git and native Windows CMake use different absolute path formats.
        cmake_path(ABSOLUTE_PATH _git_dir BASE_DIRECTORY "${PROJECT_SOURCE_DIR}" NORMALIZE)
        # A linked worktree owns HEAD but shares branch refs with the main checkout.
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_git_dir}/HEAD")
        file(STRINGS "${_git_dir}/HEAD" _head LIMIT_COUNT 1)
        if(_head MATCHES "^ref: (.+)")
            cmake_path(ABSOLUTE_PATH _git_common BASE_DIRECTORY "${PROJECT_SOURCE_DIR}" NORMALIZE)
            # A commit can create a loose ref for a previously packed branch.
            file(GLOB _refs CONFIGURE_DEPENDS "${_git_common}/${CMAKE_MATCH_1}" "${_git_common}/packed-refs")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_refs})
        endif()
    endif()
endif()
set(BOF3_BUILD_TYPE_EXPR "$<IF:$<BOOL:${CMAKE_BUILD_TYPE}>,${CMAKE_BUILD_TYPE},$<CONFIG>>")
set(BOF3_COMPILER_STRING "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
set_source_files_properties(
    diagnostics/build_info.cpp
    PROPERTIES
        COMPILE_DEFINITIONS
            "BOF3_VERSION=\"${BOF3_DISPLAY_VERSION}\";BOF3_GIT_COMMIT=\"${BOF3_GIT_COMMIT}\";BOF3_BUILD_TYPE=\"${BOF3_BUILD_TYPE_EXPR}\";BOF3_COMPILER=\"${BOF3_COMPILER_STRING}\""
)
if(BOF3_HAS_SDL)
    target_link_libraries(
        bof3_engine
        PUBLIC bof3_frontend bof3_digest_log
        PRIVATE SDL3::SDL3 bof3_stb bof3_post_filters bof3_tex_upscale
    )
endif()
if(NOT CMAKE_DISABLE_PRECOMPILE_HEADERS AND NOT CMAKE_CXX_CLANG_TIDY)
    target_precompile_headers(
        bof3_engine
        PRIVATE
            <algorithm>
            <cstdint>
            <memory>
            <string>
            <string_view>
            <vector>
    )
endif()

if(BOF3_PK4 AND BOF3_ENHANCED)
    target_sources(
        bof3_engine
        PRIVATE
            pack_archive.cpp
            ../features/mods/packs.cpp
            ../features/mods/mod_catalog.cpp
            ../features/mods/mod_profile.cpp
            asset_mount.cpp
    )
    target_include_directories(bof3_engine SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party/picosha2")
    if(BOF3_HAS_SDL)
        target_sources(
            bof3_engine
            PRIVATE ../features/mods/mod_manager.cpp ../features/mods/mod_store.cpp
                    ../features/mods/languages.cpp media/opening.cpp
        )
        target_sources(bof3_platform PRIVATE ../platform/net/http_client.cpp ../platform/net/http_client_os.cpp)
        target_compile_definitions(bof3_platform PRIVATE BOF3_MOD_STORE_HTTP=1)
        if(WIN32)
            target_link_libraries(bof3_platform PRIVATE winhttp)
        endif()
        option(BOF3_TEXTURE_PACK "Read GPU-ready RGBA texture overrides from PK4" ON)
        if(BOF3_TEXTURE_PACK)
            target_sources(bof3_engine PRIVATE media/textures.cpp)
            target_compile_definitions(bof3_engine PRIVATE BOF3_TEXTURE_PACK=1)
        endif()
        target_compile_definitions(bof3_engine PUBLIC BOF3_MOD_MANAGER=1)
    endif()
    target_link_libraries(bof3_engine PRIVATE libzip::zip)
    target_compile_definitions(bof3_engine PUBLIC BOF3_PK4=1)
    install(FILES "${PROJECT_SOURCE_DIR}/docs/packs.md" "${PROJECT_SOURCE_DIR}/docs/localization.md"
        DESTINATION docs COMPONENT enhanced)
    if(libzip_SOURCE_DIR)
        install(FILES "${libzip_SOURCE_DIR}/LICENSE" DESTINATION licenses RENAME libzip.txt
            COMPONENT enhanced)
    endif()
endif()
