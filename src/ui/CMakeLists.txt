if(NOT ENHANCED_HAS_SDL OR NOT TARGET bof3_engine_core)
    return()
endif()

# UI toolkit: pure widgets, canvas, fonts, markdown, and theme data (zero bof3_psx/bof3_ui_screens deps).
bof3_add_library(
    bof3_ui_toolkit
    SOURCES
        ../engine/localization.cpp
        toolkit/backend.cpp
        toolkit/canvas.cpp
        toolkit/components.cpp
        toolkit/font_atlas.cpp
        toolkit/fonts.cpp
        toolkit/fonts_data.cpp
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
        toolkit/hud_layout.cpp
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
        toolkit/hud_layout.h
        toolkit/mod_theme.h
    PUBLIC_LIBS bof3_settings bof3_host_io bof3_core bof3_image_decode
    PRIVATE_LIBS bof3_toml
)
if(BOF3_MD4C_TARGET)
    target_link_libraries(bof3_ui_toolkit PRIVATE "${BOF3_MD4C_TARGET}")
endif()
if(TARGET bof3_stb)
    target_link_libraries(bof3_ui_toolkit PRIVATE bof3_stb)
elseif(TARGET bof3_stb_image)
    target_link_libraries(bof3_ui_toolkit PRIVATE bof3_stb_image)
endif()
bof3_reuse_pch(bof3_settings bof3_ui_toolkit)

# UI screens: overlay, settings pages, views, pocket guide, and screen-bound text layer.
bof3_add_library(
    bof3_ui_screens
    SOURCES
        screens/text_layer.cpp
        screens/bindings_view.cpp
        screens/boot.cpp
        screens/console.cpp
        screens/dev_hud.cpp
        screens/dev_room.cpp
        screens/disc_picker.cpp
        screens/hud.cpp
        screens/memcard_view.cpp
        screens/menu.cpp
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
        screens/widescreen_gap.cpp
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
        screens/update_prompt.h
        screens/views.h
        screens/widescreen_gap.h
    PUBLIC_LIBS bof3_ui_toolkit bof3_features bof3_engine_core bof3_video_sdl
    PRIVATE_LIBS bof3_toml
)
bof3_reuse_pch(bof3_features bof3_ui_screens)
