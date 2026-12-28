if(NOT ENHANCED_HAS_SDL OR NOT TARGET engine_core)
    return()
endif()

# UI toolkit: pure widgets, canvas, fonts, markdown, and theme data (zero psx/ui_screens deps).
bof3_add_library(
    ui_toolkit HOT
    SOURCES
        ../engine/localization.cpp
        toolkit/backend.cpp
        toolkit/canvas.cpp
        toolkit/components.cpp
        toolkit/font_atlas.cpp
        toolkit/fonts.cpp
        toolkit/data_fonts.cpp
        toolkit/game_font.cpp
        toolkit/markdown.cpp
        toolkit/nav_input.cpp
        toolkit/prompts.cpp
        toolkit/skin_atlas.cpp
        toolkit/texture_bank.cpp
        toolkit/ui_document.cpp
        toolkit/ui_node.cpp
        toolkit/ui_state.cpp
        toolkit/widgets.cpp
        toolkit/mod_theme.cpp
    HEADERS
        toolkit/backend.h
        toolkit/canvas.h
        toolkit/components.h
        toolkit/draw_backend.h
        toolkit/font_atlas.h
        toolkit/fonts.h
        toolkit/game_font.h
        toolkit/markdown.h
        toolkit/nav_input.h
        toolkit/prompts.h
        toolkit/skin_atlas.h
        toolkit/texture_bank.h
        toolkit/theme.h
        toolkit/ui_document.h
        toolkit/ui_node.h
        toolkit/ui_state.h
        toolkit/widgets.h
        toolkit/mod_theme.h
    PUBLIC_LIBS settings host_io core image_decode
    PRIVATE_LIBS tomlpp ankerl::unordered_dense
)
if(BOF3_MD4C_TARGET)
    target_link_libraries(ui_toolkit PRIVATE "${BOF3_MD4C_TARGET}")
endif()
if(TARGET stb)
    target_link_libraries(ui_toolkit PRIVATE stb)
elseif(TARGET stb_image)
    target_link_libraries(ui_toolkit PRIVATE stb_image)
endif()
bof3_reuse_pch(settings ui_toolkit)

# UI screens: overlay, settings pages, views, pocket guide, and screen-bound text layer.
set(BOF3_UI_SCREEN_SHARED_SOURCES
    screens/text_layer.cpp
    screens/bindings_view.cpp
    screens/boot.cpp
    screens/console.cpp
    screens/dev_hud.cpp
    screens/dev_room.cpp
    screens/dev_room_combat_tabs.cpp
    screens/dev_room_world_tabs.cpp
    screens/disc_picker.cpp
    screens/hud.cpp
    screens/memcard_view.cpp
    screens/menu.cpp
    screens/menu_tabs.cpp
    screens/mods_view.cpp
    screens/overlay.cpp
    screens/party_editor_view.cpp
    screens/pocket_guide.cpp
    screens/radial.cpp
    screens/save_overlay.cpp
    menu/mod_menu_contributor.cpp
    menu/setting_row.cpp
    menu/ui_registry.cpp
    screens/search_view.cpp
    screens/setting_rows.cpp
    screens/settings.cpp
    screens/settings_pages.cpp
    screens/title_menu.cpp
    screens/update_prompt.cpp
    screens/views.cpp
)

add_library(ui_screens_obj OBJECT ${BOF3_UI_SCREEN_SHARED_SOURCES})
set_target_properties(ui_screens_obj PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(ui_screens_obj PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/api")
target_link_libraries(ui_screens_obj PRIVATE ui_toolkit features engine_core video_sdl tomlpp scaling project_warnings)

bof3_add_library(
    ui_screens
    SOURCES
        screens/ui_module_entry.cpp
    HEADERS
        screens/text_layer.h
        menu/menu_contracts.h
        menu/setting_row.h
        menu/ui_registry.h
        screens/console.h
        screens/dev_hud.h
        screens/dev_room.h
        screens/menu.h
        screens/overlay.h
        screens/pocket_guide.h
        screens/ui_module_abi.h
        screens/update_prompt.h
        screens/views.h
    PUBLIC_LIBS ui_toolkit features engine_core video_sdl
    PRIVATE_LIBS tomlpp
)
target_sources(ui_screens PRIVATE $<TARGET_OBJECTS:ui_screens_obj>)
bof3_reuse_pch(features ui_screens)

function(bof3_define_shared_ui_module)
    cmake_parse_arguments(ARG "" "ENGINE" "" ${ARGN})
    add_library(ui_overlay_module SHARED)
    target_sources(ui_overlay_module PRIVATE
        "${PROJECT_SOURCE_DIR}/src/ui/screens/ui_module_entry.cpp"
        $<TARGET_OBJECTS:ui_screens_obj>
    )
    target_include_directories(ui_overlay_module PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/api")
    target_link_libraries(ui_overlay_module PRIVATE $<COMPILE_ONLY:ui_screens> $<COMPILE_ONLY:tomlpp> scaling project_warnings)
    bof3_strip_release(ui_overlay_module)
    bof3_configure_shared_module(ui_overlay_module ALLOW_UNDEFINED ENGINE "${ARG_ENGINE}" OUTPUT_NAME ui_overlay)
endfunction()
