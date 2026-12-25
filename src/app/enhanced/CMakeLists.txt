if(TARGET ui_screens AND ENHANCED_HAS_SDL)
    bof3_add_library(
        app_session
        SOURCES
            doctor.cpp
            game_main.cpp
            session_boot.cpp
            session_loop.cpp
            session_updater.cpp
        HEADERS game_main.h
        PUBLIC_LIBS ui_screens features engine_core ui_toolkit settings achievements
        PRIVATE_LIBS SDL3::SDL3 tomlpp
    )
    if(BOF3_PK4 AND BOF3_ENHANCED)
        target_sources(app_session PRIVATE session_mods.cpp)
    else()
        target_sources(app_session PRIVATE session_mods_stub.cpp)
    endif()
    if(NOT BOF3_ANDROID_APP AND TARGET updater)
        target_link_libraries(app_session PRIVATE updater)
        target_compile_definitions(app_session PRIVATE BOF3_HAS_UPDATER=1)
    endif()
    bof3_reuse_pch(features app_session)
endif()

if(NOT ENHANCED_BUILD_GAME)
    return()
endif()

if(NOT ENHANCED_HAS_SDL)
    add_executable(bof3-classic-headless ../headless.cpp)
    format_rescan_group(_headless_psx_link psx psx_backend)
    target_link_libraries(
        bof3-classic-headless
        PRIVATE bof3_game bof3_code machine ${_headless_psx_link} project_warnings
    )
    return()
endif()

if(NOT BOF3_ENHANCED)
    return()
endif()

if(BOF3_ANDROID_APP)
    add_library(bof3-enhanced SHARED main.cpp)
    target_compile_definitions(bof3-enhanced PRIVATE ENHANCED_ANDROID_APP=1)
    if(TARGET android_disc)
        target_sources(
            bof3-enhanced
            PRIVATE "${PROJECT_SOURCE_DIR}/src/platform/android/jni_disc_bridge.cpp"
        )
        target_link_libraries(bof3-enhanced PRIVATE android_disc)
    endif()
else()
    add_executable(bof3-enhanced main.cpp)
    if(WIN32)
        enable_language(RC)
        set(_bof3_icon_rc "${CMAKE_CURRENT_BINARY_DIR}/bof3-enhanced.rc")
        file(GENERATE
            OUTPUT "${_bof3_icon_rc}"
            CONTENT "1 ICON \"${PROJECT_SOURCE_DIR}/steam/bof3.ico\"\n"
        )
        target_sources(bof3-enhanced PRIVATE "${_bof3_icon_rc}")
        set_source_files_properties(
            "${_bof3_icon_rc}"
            PROPERTIES OBJECT_DEPENDS "${PROJECT_SOURCE_DIR}/steam/bof3.ico"
        )
    endif()
endif()
bof3_strip_release(bof3-enhanced)

format_rescan_group(_bof3_psx_link psx psx_backend video_sdl host_io)

if(NOT BOF3_ANDROID_APP AND TARGET updater)
    target_link_libraries(bof3-enhanced PRIVATE updater)
    target_compile_definitions(bof3-enhanced PRIVATE BOF3_HAS_UPDATER=1)
    add_library(
        launcher_core
        STATIC
        ../../launcher/config.cpp
        ../../launcher/state.cpp
        ../../launcher/flow.cpp
        ../../launcher/ui/update_card.cpp
    )
    target_link_libraries(
        launcher_core
        PUBLIC updater ui_toolkit settings host_io core tomlpp
        PRIVATE SDL3::SDL3 project_warnings
    )
    add_executable(
        bof3-launcher
        ../../launcher/main.cpp
        ../../launcher/ui/window.cpp
    )
    bof3_strip_release(bof3-launcher)
    target_link_libraries(
        bof3-launcher
        PRIVATE
            launcher_core
            core
            host_io
            settings
            ui_toolkit
            updater
            SDL3::SDL3
            project_warnings
    )
endif()

if(ENHANCED_SHARED_GAME_MODULE)
    bof3_configure_shared_engine(bof3-enhanced)
    bof3_export_runtime(bof3-enhanced machine psx psyz core platform sim)
    target_link_libraries(
        bof3-enhanced
        PRIVATE app_session video_sdl host_io psx_backend SDL3::SDL3 project_warnings
    )
    if(BOF3_SIM)
        target_link_libraries(bof3-enhanced PRIVATE sim)
    endif()

    add_library(
        bof3_game_module
        SHARED
        ../../game/qol/desert_directions.cpp
        ../../game/title/enhanced.cpp
        ../../game/module_entry.cpp
    )
    bof3_strip_release(bof3_game_module)
    target_link_libraries(
        bof3_game_module
        PRIVATE
            $<COMPILE_ONLY:bof3_game>
            $<COMPILE_ONLY:bof3_game_save>
            $<COMPILE_ONLY:bof3_game_ui_skin>
            bof3_title_menu
            bof3_dev_room
            project_warnings
    )
    # The game archives reference each other (bof3_code calls the Port_* bridge in bof3_game), so
    # GNU ld needs them rescanned as one group. Other linkers resolve archives order-independently.
    set(_bof3_module_archives
        $<TARGET_FILE:bof3_game>
        $<TARGET_FILE:bof3_game_save>
        $<TARGET_FILE:bof3_game_ui_skin>
        $<TARGET_FILE:scaling_math>
        bof3_code
    )
    add_dependencies(bof3_game_module bof3_game bof3_game_save bof3_game_ui_skin scaling_math build_commit)
    target_include_directories(bof3_game_module PRIVATE "${ENGINE_BUILD_COMMIT_INCLUDE_DIR}")
    if(BOF3_SIM)
        target_compile_definitions(bof3_game_module PRIVATE ENHANCED_WITH_SIM=1)
        target_link_libraries(bof3_game_module PRIVATE $<COMPILE_ONLY:bof3_game_sim> bof3_sim_glue)
        list(APPEND _bof3_module_archives $<TARGET_FILE:bof3_game_sim>)
        add_dependencies(bof3_game_module bof3_game_sim)
    endif()
    if(TARGET bof3_gameplay)
        target_link_libraries(bof3_game_module PRIVATE $<COMPILE_ONLY:bof3_gameplay>)
        list(APPEND _bof3_module_archives $<TARGET_FILE:bof3_gameplay>)
        add_dependencies(bof3_game_module bof3_gameplay)
    endif()
    format_rescan_group(_bof3_module_link ${_bof3_module_archives})
    target_link_libraries(bof3_game_module PRIVATE ${_bof3_module_link})
    if(TARGET content::retail)
        target_link_libraries(bof3_game_module PRIVATE content::retail)
    endif()
    bof3_configure_shared_game_module(bof3_game_module ENGINE bof3-enhanced)
elseif(IOS OR EMSCRIPTEN)
    target_sources(bof3-enhanced PRIVATE ../../game/qol/desert_directions.cpp ../../game/title/enhanced.cpp)
    if(BOF3_SIM)
        target_compile_definitions(bof3-enhanced PRIVATE ENHANCED_WITH_SIM=1)
        target_link_libraries(bof3-enhanced PRIVATE bof3_game_sim bof3_sim_glue)
    endif()
    if(TARGET bof3_gameplay)
        target_link_libraries(bof3-enhanced PRIVATE bof3_gameplay)
    endif()
    target_link_libraries(
        bof3-enhanced
        PRIVATE
            bof3_game bof3_title_menu bof3_dev_room bof3_game_save bof3_game_ui_skin bof3_code_enhanced
            app_session machine video_sdl host_io ${_bof3_psx_link} SDL3::SDL3 project_warnings
    )
    if(EMSCRIPTEN)
        bof3_configure_wasm_executable(bof3-enhanced BROWSER)
    endif()
else()
    message(FATAL_ERROR "Desktop bof3-enhanced requires ENHANCED_SHARED_GAME_MODULE")
endif()
