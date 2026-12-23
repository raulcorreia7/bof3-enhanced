if(TARGET bof3_engine)
    target_sources(
        bof3_engine
        PUBLIC
            FILE_SET HEADERS
            BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
            FILES game_main.h
    )
    if(ENHANCED_HAS_SDL)
        target_sources(
            bof3_engine
            PRIVATE
                doctor.cpp
                game_main.cpp
                session_boot.cpp
                session_loop.cpp
                session_updater.cpp
        )
        if(BOF3_PK4 AND BOF3_ENHANCED)
            target_sources(bof3_engine PRIVATE session_mods.cpp)
        else()
            target_sources(bof3_engine PRIVATE session_mods_stub.cpp)
        endif()
        if(NOT BOF3_ANDROID_APP AND TARGET bof3_updater)
            target_link_libraries(bof3_engine PRIVATE bof3_updater)
            target_compile_definitions(bof3_engine PRIVATE BOF3_HAS_UPDATER=1)
        endif()
    endif()
endif()

if(NOT ENHANCED_BUILD_GAME)
    return()
endif()

if(NOT ENHANCED_HAS_SDL)
    add_executable(bof3-classic-headless ../headless.cpp)
    format_rescan_group(_headless_psx_link bof3_psx bof3_psx_backend)
    target_link_libraries(
        bof3-classic-headless
        PRIVATE bof3_game bof3_code bof3_machine ${_headless_psx_link} bof3_warnings
    )
    return()
endif()

if(NOT BOF3_ENHANCED)
    return()
endif()

if(BOF3_ANDROID_APP)
    add_library(bof3-enhanced SHARED main.cpp)
    target_compile_definitions(bof3-enhanced PRIVATE ENHANCED_ANDROID_APP=1)
    if(TARGET bof3_android_disc)
        target_sources(
            bof3-enhanced
            PRIVATE "${PROJECT_SOURCE_DIR}/src/platform/android/jni_disc_bridge.cpp"
        )
        target_link_libraries(bof3-enhanced PRIVATE bof3_android_disc)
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

format_rescan_group(_bof3_psx_link bof3_psx bof3_psx_backend bof3_frontend)

if(NOT BOF3_ANDROID_APP AND TARGET bof3_updater)
    target_link_libraries(bof3-enhanced PRIVATE bof3_updater)
    target_compile_definitions(bof3-enhanced PRIVATE BOF3_HAS_UPDATER=1)
    add_library(
        bof3_launcher_core
        STATIC
        ../../launcher/config.cpp
        ../../launcher/state.cpp
        ../../launcher/flow.cpp
        ../../launcher/ui/update_card.cpp
    )
    target_link_libraries(
        bof3_launcher_core
        PUBLIC bof3_updater bof3_engine bof3_toml
        PRIVATE SDL3::SDL3 bof3_warnings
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
            bof3_launcher_core
            bof3_engine
            ${_bof3_psx_link}
            SDL3::SDL3
            bof3_warnings
    )
endif()

if(ENHANCED_SHARED_GAME_MODULE)
    bof3_configure_shared_engine(bof3-enhanced)
    bof3_export_runtime(bof3-enhanced bof3_machine bof3_psx psyz bof3_core bof3_platform bof3_sim)
    target_link_libraries(
        bof3-enhanced
        PRIVATE bof3_engine bof3_frontend bof3_psx_backend SDL3::SDL3 bof3_warnings
    )
    if(BOF3_SIM)
        target_link_libraries(bof3-enhanced PRIVATE bof3_sim)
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
            bof3_warnings
    )
    # The game archives reference each other (bof3_code calls the Port_* bridge in bof3_game), so
    # GNU ld needs them rescanned as one group. Other linkers resolve archives order-independently.
    set(_bof3_module_archives
        $<TARGET_FILE:bof3_game>
        $<TARGET_FILE:bof3_game_save>
        $<TARGET_FILE:bof3_game_ui_skin>
        bof3_code
    )
    add_dependencies(bof3_game_module bof3_game bof3_game_save bof3_game_ui_skin bof3_build_commit)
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
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        list(JOIN _bof3_module_archives "," _bof3_module_archive_list)
        target_link_libraries(
            bof3_game_module
            PRIVATE "$<LINK_GROUP:RESCAN,${_bof3_module_archive_list}>"
        )
    else()
        target_link_libraries(bof3_game_module PRIVATE ${_bof3_module_archives})
    endif()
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
            bof3_engine bof3_machine bof3_frontend ${_bof3_psx_link} SDL3::SDL3 bof3_warnings
    )
    if(EMSCRIPTEN)
        bof3_configure_wasm_executable(bof3-enhanced BROWSER)
    endif()
else()
    message(FATAL_ERROR "Desktop bof3-enhanced requires ENHANCED_SHARED_GAME_MODULE")
endif()
