if(NOT ENHANCED_HAS_SDL OR NOT TARGET engine_core)
    return()
endif()

# Only the procedural faces from tools/modern_font.py ship with the toolkit.
# Embedding the TTFs here keeps packaging independent of host tools and font paths.
function(bof3_embed_font name symbol)
    set(font "${PROJECT_SOURCE_DIR}/third_party/fonts/${name}.ttf")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${font}")
    file(READ "${font}" hex HEX)
    string(REGEX REPLACE "(..)" "0x\\1,\n" bytes "${hex}")
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${name}.inc"
        CONTENT "constexpr std::uint8_t @symbol@[] = {\n@bytes@};\n" @ONLY)
endfunction()
bof3_embed_font(BOF3-Modern kModernRegular)
bof3_embed_font(BOF3-Modern-Bold kModernBold)

# UI toolkit: pure widgets, canvas, fonts, markdown, and theme data (zero psx/ui_screens deps).
bof3_add_library(
    ui_toolkit HOT
    SOURCES
        sfnt_validate.cpp
        toolkit/localization.cpp
        toolkit/backend.cpp
        toolkit/backend_geometry.cpp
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
        toolkit/widgets.cpp
        toolkit/mod_theme.cpp
    HEADERS
        sfnt_validate.h
        toolkit/localization.h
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
        toolkit/theme.h
        toolkit/widgets.h
        toolkit/mod_theme.h
    PUBLIC_LIBS settings host_io core
    PRIVATE_LIBS tomlpp ankerl::unordered_dense
)
target_include_directories(ui_toolkit PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
if(BOF3_MD4C_TARGET)
    target_link_libraries(ui_toolkit PRIVATE "${BOF3_MD4C_TARGET}")
endif()
if(TARGET stb)
    target_link_libraries(ui_toolkit PRIVATE stb)
endif()
bof3_reuse_pch(settings ui_toolkit)

function(bof3_embed_text input_file output_file symbol)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input_file}")
    file(READ "${input_file}" _raw_text)
    file(
        CONFIGURE OUTPUT "${output_file}"
        CONTENT "inline constexpr std::string_view @symbol@ = R\"rml_asset(@_raw_text@)rml_asset\";\n" @ONLY
    )
endfunction()
bof3_embed_text("${CMAKE_CURRENT_SOURCE_DIR}/provider/overlay_skin.rcss" "${CMAKE_CURRENT_BINARY_DIR}/overlay_skin_rcss.inc" kBuiltinOverlaySkinRcss)
bof3_embed_text("${CMAKE_CURRENT_SOURCE_DIR}/provider/confirm_modal.rml" "${CMAKE_CURRENT_BINARY_DIR}/confirm_modal_rml.inc" kBuiltinConfirmModalRml)
bof3_embed_text("${CMAKE_CURRENT_SOURCE_DIR}/provider/settings_overlay.rml" "${CMAKE_CURRENT_BINARY_DIR}/settings_overlay_rml.inc" kBuiltinSettingsOverlayRml)

# Pluggable overlay provider seam: 7-band stack, style/theme/safe-zone binding,
# native canvas fallback, and optional RmlUi declarative backend.
bof3_add_library(
    ui_provider
    SOURCES
        provider/game_ui_texture_bridge.cpp
        provider/overlay_stack.cpp
        provider/overlay_quad_emit.cpp
        provider/overlay_host_rml.cpp
        provider/overlay_rml_render.cpp
        provider/overlay_rml_font.cpp
        provider/overlay_rml_vfs.cpp
    HEADERS
        provider/game_ui_texture_bridge.h
        provider/overlay_stack.h
        provider/overlay_provider.h
    PUBLIC_LIBS ui_toolkit
    PRIVATE_LIBS image_decode ankerl::unordered_dense
)
target_include_directories(ui_provider PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
if(TARGET stb)
    target_link_libraries(ui_provider PRIVATE stb)
endif()
if(UI_HAS_RMLUI AND TARGET RmlUi::Core)
    target_link_libraries(ui_provider PRIVATE RmlUi::Core)
    target_compile_definitions(ui_provider PRIVATE UI_HAS_RMLUI=1)
endif()
set_target_properties(ui_provider PROPERTIES POSITION_INDEPENDENT_CODE ON)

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
    screens/overlay_controller.cpp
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
    screens/settings_pages_system.cpp
    screens/title_menu.cpp
    screens/update_prompt.cpp
    screens/views.cpp
)

add_library(ui_screens_obj OBJECT ${BOF3_UI_SCREEN_SHARED_SOURCES})
target_compile_definitions(ui_screens_obj PRIVATE $<$<BOOL:${BOF3_RETROACHIEVEMENTS}>:ENHANCED_RETROACHIEVEMENTS=1>)
if(NOT BOF3_ANDROID_APP AND TARGET updater)
    target_compile_definitions(ui_screens_obj PRIVATE BOF3_HAS_UPDATER=1)
endif()
set_target_properties(ui_screens_obj PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(ui_screens_obj PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/sdk")
target_link_libraries(ui_screens_obj PRIVATE ui_provider ui_toolkit features engine_core video_sdl tomlpp scaling project_warnings)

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
    PUBLIC_LIBS ui_provider ui_toolkit features engine_core video_sdl
    PRIVATE_LIBS tomlpp
)
target_sources(ui_screens PRIVATE $<TARGET_OBJECTS:ui_screens_obj>)
if(NOT BOF3_ANDROID_APP AND TARGET updater)
    target_link_libraries(ui_screens PRIVATE updater)
endif()
bof3_reuse_pch(features ui_screens)

function(bof3_define_shared_ui_module)
    cmake_parse_arguments(ARG "" "ENGINE" "" ${ARGN})
    add_library(ui_overlay_module SHARED)
    target_sources(ui_overlay_module PRIVATE
        "${PROJECT_SOURCE_DIR}/src/engine/ui/screens/ui_module_entry.cpp"
        $<TARGET_OBJECTS:ui_screens_obj>
        $<TARGET_OBJECTS:ui_provider>
    )
    target_include_directories(ui_overlay_module PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/sdk")
    target_link_libraries(ui_overlay_module PRIVATE $<COMPILE_ONLY:ui_screens> $<COMPILE_ONLY:tomlpp> scaling project_warnings)
    if(UI_HAS_RMLUI AND TARGET RmlUi::Core)
        target_link_libraries(ui_overlay_module PRIVATE RmlUi::Core)
    endif()
    bof3_strip_release(ui_overlay_module)
    bof3_configure_shared_module(ui_overlay_module ALLOW_UNDEFINED ENGINE "${ARG_ENGINE}" OUTPUT_NAME ui_overlay)
endfunction()
