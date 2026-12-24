set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/modules")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

include("${CMAKE_CURRENT_LIST_DIR}/doctest.cmake")

bof3_add_pch_anchor(
    bof3_doctest_pch
    LIBS bof3_doctest
    EXTRA_HEADERS <doctest.h>
)

function(bof3_add_test name)
    cmake_parse_arguments(ARG "DOCTEST;NO_PCH" "LABEL" "SOURCES;LIBS" ${ARGN})
    if(NOT ARG_SOURCES)
        set(ARG_SOURCES ${ARG_UNPARSED_ARGUMENTS})
    endif()
    if(NOT ARG_LABEL)
        set(ARG_LABEL small)
    endif()
    add_executable(${name} ${ARG_SOURCES})
    target_link_libraries(${name} PRIVATE ${ARG_LIBS} bof3_warnings)
    if(ARG_DOCTEST)
        target_link_libraries(${name} PRIVATE bof3_doctest_main)
        if(NOT ARG_NO_PCH)
            bof3_reuse_pch(bof3_doctest_pch ${name})
        endif()
    endif()
    if(EMSCRIPTEN AND COMMAND bof3_configure_wasm_executable)
        bof3_configure_wasm_executable(${name})
    endif()
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(
        ${name}
        PROPERTIES
            LABELS ${ARG_LABEL}
            ENVIRONMENT "SDL_AUDIO_DRIVER=dummy"
    )
endfunction()

# Python unit tests
add_test(
    NAME tools_test
    COMMAND "${Python3_EXECUTABLE}" -m unittest discover -s "${PROJECT_SOURCE_DIR}/tools/tests"
)
set_tests_properties(tools_test PROPERTIES LABELS small)
set_tests_properties(
    tools_test PROPERTIES ENVIRONMENT_MODIFICATION
    "BOF3_DECOMP_DIR=set:${_bof3_decomp_resolved};BOF3_PSYZ_DIR=set:${BOF3_PSYZ_DIR}"
)
if(ENHANCED_HAS_SDL AND EXISTS "${_bof3_sdl_dir}/LICENSE.txt")
    set_property(
        TEST tools_test APPEND PROPERTY ENVIRONMENT_MODIFICATION "BOF3_SDL_DIR=set:${_bof3_sdl_dir}"
    )
elseif(NOT ENHANCED_HAS_SDL AND NOT EXISTS "${BOF3_SDL_DIR}/LICENSE.txt")
    set_tests_properties(tools_test PROPERTIES ENVIRONMENT "TEST_WITHOUT_SDL_SDK=1")
endif()

add_test(
    NAME lockstep_test
    COMMAND "${Python3_EXECUTABLE}" -m unittest discover -s "${PROJECT_SOURCE_DIR}/tools/reference"
)
set_tests_properties(lockstep_test PROPERTIES LABELS small)

# Core, PSX & Engine unit tests (no SDL required)
bof3_add_test(core_test base/core_test.cpp LIBS bof3_core)
bof3_add_test(build_info_test DOCTEST base/build_info_test.cpp LIBS bof3_build_info)
bof3_reuse_pch(bof3_stl_pch core_test)
if(EMSCRIPTEN)
    bof3_add_test(wasm_smoke_test wasm/wasm_smoke_test.cpp LIBS bof3_machine bof3_psx bof3_core)
endif()
bof3_add_test(dev_room_layout_test DOCTEST game/dev_room_layout_test.cpp LIBS bof3_core)
target_include_directories(dev_room_layout_test PRIVATE "${PROJECT_SOURCE_DIR}/src/api")
set(_mod_hook_fixture "${CMAKE_CURRENT_BINARY_DIR}/generated/game/mod_hook_table.h")
add_custom_command(
    OUTPUT "${_mod_hook_fixture}"
    COMMAND
        "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/gen_hook_table.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/game/mod_hooks_fixture.toml" "${_mod_hook_fixture}"
    DEPENDS "${PROJECT_SOURCE_DIR}/tools/gen_hook_table.py" game/mod_hooks_fixture.toml
    VERBATIM
)
bof3_add_test(
    mod_dispatch_test
    game/mod_dispatch_test.cpp
    "${PROJECT_SOURCE_DIR}/src/game/mod_dispatch.cpp"
    "${_mod_hook_fixture}"
    LIBS bof3_core
)
target_include_directories(
    mod_dispatch_test
    PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated" "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/api"
)
bof3_reuse_pch(bof3_stl_pch mod_dispatch_test)
set_tests_properties(core_test PROPERTIES TIMEOUT 60)
set(_engine_host_test_sources
    base/disk_worker_test.cpp
    runtime/save_cli_test.cpp
    features/feedback_test.cpp
    features/flight_recorder_test.cpp
)
if(TARGET bof3_engine_core)
    bof3_add_test(
        engine_host_test
        SOURCES ${_engine_host_test_sources}
        LIBS bof3_features bof3_engine_core bof3_game_save
        DOCTEST
        NO_PCH
    )
    bof3_enable_stl_pch(engine_host_test <chrono> <doctest.h>)
    if(TARGET modding)
        bof3_add_test(mod_script_test features/mods/script_test.cpp LIBS bof3_features modding DOCTEST)
        target_sources(engine_host_test PRIVATE features/mods/vm_test.cpp)
        target_link_libraries(engine_host_test PRIVATE modding)
        target_compile_definitions(engine_host_test PRIVATE MODDING_ENABLED=1)
    endif()
endif()

set(_psx_test_sources
    console/psx_test.cpp
    console/console_test.cpp
    console/arena_test.cpp
    console/snapshot_test.cpp
    console/audio_test.cpp
    console/disc_test.cpp
)
set(_psx_test_libs bof3_psx bof3_rewind)
if(ENHANCED_HAS_SDL OR ENHANCED_BUILD_GAME)
    list(APPEND _psx_test_sources console/audio_cd_vsync_test.cpp console/memcard_test.cpp)
    list(APPEND _psx_test_libs bof3_psx_backend_headers)
endif()
bof3_add_test(psx_test SOURCES ${_psx_test_sources} LIBS ${_psx_test_libs})
set_target_properties(psx_test PROPERTIES UNITY_BUILD OFF)
bof3_enable_stl_pch(psx_test <chrono>)
bof3_add_test(gpu_cpu_conformance_test console/gpu_conformance_test.cpp LIBS bof3_psx)
target_compile_definitions(gpu_cpu_conformance_test PRIVATE TEST_CPU_VIDEO=1)
if(ENHANCED_HAS_SDL OR ENHANCED_BUILD_GAME)
    target_compile_definitions(psx_test PRIVATE TEST_HAS_PSYZ=1)
endif()

# PsyQ C11 / C++20 header compatibility tests
add_executable(psyq_compat_c_test compat/compat_headers_test.c)
set_target_properties(
    psyq_compat_c_test
    PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF
)
target_link_libraries(psyq_compat_c_test PRIVATE bof3_psyq_compat)
if(MSVC)
    target_compile_options(psyq_compat_c_test PRIVATE /W4 /WX)
else()
    target_compile_options(psyq_compat_c_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME psyq_compat_c_test COMMAND psyq_compat_c_test)
set_tests_properties(psyq_compat_c_test PROPERTIES LABELS small)

add_executable(psyq_compat_cpp_test compat/compat_headers_cxx_test.cpp)
target_link_libraries(psyq_compat_cpp_test PRIVATE bof3_psyq_compat)
if(MSVC)
    target_compile_options(psyq_compat_cpp_test PRIVATE /W4 /WX /permissive- /EHs-c- /GR-)
else()
    target_compile_options(
        psyq_compat_cpp_test
        PRIVATE -Wall -Wextra -Wpedantic -Werror -fno-exceptions -fno-rtti
    )
endif()
add_test(NAME psyq_compat_cpp_test COMMAND psyq_compat_cpp_test)
set_tests_properties(psyq_compat_cpp_test PROPERTIES LABELS small)

if(ENHANCED_HAS_SDL AND BOF3_ENHANCED)
    format_rescan_group(_engine_psx_link bof3_psx bof3_psx_backend bof3_video_sdl bof3_host_io)
elseif(ENHANCED_BUILD_GAME)
    format_rescan_group(_engine_psx_link bof3_psx bof3_psx_backend)
endif()
if(TARGET engine_host_test AND _engine_psx_link)
    target_link_libraries(engine_host_test PRIVATE ${_engine_psx_link})
endif()

if(BOF3_PK4 AND BOF3_ENHANCED AND ENHANCED_HAS_SDL)
    bof3_add_test(opening_test runtime/opening_test.cpp LIBS bof3_engine_core ${_engine_psx_link} SDL3::SDL3)
endif()

# SDL-backed unit & conformance tests
if(ENHANCED_HAS_SDL AND BOF3_ENHANCED)
    bof3_add_test(game_test game/game_test.cpp LIBS bof3_game bof3_game_ui_skin)
    if(TARGET bof3_symbol_db)
        add_library(symbol_db_test_fixture OBJECT game/symbol_db_test.c)
        set_target_properties(symbol_db_test_fixture PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
        target_compile_options(
            symbol_db_test_fixture PRIVATE "$<TARGET_PROPERTY:bof3_symbol_db_table,COMPILE_OPTIONS>"
        )
        target_link_libraries(symbol_db_test_fixture PRIVATE bof3_psyq_compat)
        target_compile_definitions(game_test PRIVATE PORT_SYMBOL_DB)
        target_link_libraries(game_test PRIVATE symbol_db_test_fixture bof3_symbol_db)
    endif()
    bof3_add_test(
        game_unit_test
        SOURCES game/text_test.cpp console/ot_abi_test.cpp
        LIBS bof3_game ${_engine_psx_link}
        DOCTEST
    )
    if(TARGET bof3_party_swap)
        target_sources(game_unit_test PRIVATE game/party_swap_test.cpp game/runtime_lifecycle_test.cpp)
        target_link_libraries(game_unit_test PRIVATE bof3_party_swap)
    endif()
    if(BOF3_PK4)
        target_sources(game_unit_test PRIVATE game/field_assets_test.cpp)
        target_link_libraries(game_unit_test PRIVATE bof3_engine_core bof3_ui_toolkit SDL3::SDL3)
        target_include_directories(
            game_unit_test SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party/picosha2"
        )
    endif()
    if(ENHANCED_BUILD_GAME AND EXISTS "${_bof3_decomp_resolved}/include/hooks/text.h")
        bof3_add_test(text_hooks_test game/text_hooks_test.cpp LIBS bof3_game ${_engine_psx_link} SDL3::SDL3)
        target_include_directories(text_hooks_test PRIVATE "${_bof3_decomp_resolved}/include")
        bof3_add_test(hook_order_test game/hook_order_test.cpp LIBS bof3_game ${_engine_psx_link} SDL3::SDL3)
        bof3_add_test(
            hook_unblock_seams_test
            game/hook_unblock_seams_test.cpp
            LIBS bof3_game bof3_code bof3_title_menu bof3_dev_room bof3_party_editor bof3_party_swap bof3_party_lineup_sync bof3_game_cheats modding ${_engine_psx_link} SDL3::SDL3
        )
        target_include_directories(hook_unblock_seams_test PRIVATE "${_bof3_decomp_resolved}/include")
        bof3_add_test(
            field_records_test game/field_records_test.cpp
            LIBS bof3_game bof3_code bof3_title_menu bof3_dev_room bof3_party_editor bof3_party_swap bof3_party_lineup_sync bof3_game_cheats modding bof3_psyq_compat ${_engine_psx_link} SDL3::SDL3
            DOCTEST
            NO_PCH
        )
        target_compile_options(field_records_test PRIVATE "$<TARGET_PROPERTY:bof3_title_menu,COMPILE_OPTIONS>")
    endif()
    if(TARGET bof3_video_sdl)
        bof3_add_test(
            platform_test
            SOURCES
                platform/bundled_packs_test.cpp
                platform/null_backends_test.cpp
                platform/weather_particles_test.cpp
            LIBS bof3_video_sdl bof3_host_io bof3_psx
            DOCTEST
        )
        if(TARGET bof3_psx_backend)
            target_sources(
                platform_test
                PRIVATE
                    features/render_lighting_test.cpp
                    platform/hdr_color_test.cpp
                    platform/renderer_selection_test.cpp
            )
            target_link_libraries(platform_test PRIVATE bof3_psx_backend SDL3::SDL3)
        endif()
    endif()
    if(TARGET bof3_android_disc)
        bof3_add_test(
            android_disc_import_test platform/android_disc_import_test.cpp
            LIBS bof3_android_disc libzip::zip ZLIB::ZLIB DOCTEST
        )
    endif()
    if(TARGET bof3-enhanced)
        bof3_add_test(
            desert_directions_test
            SOURCES game/desert_directions_test.cpp "${PROJECT_SOURCE_DIR}/src/game/qol/desert_directions.cpp"
            LIBS bof3_game ${_engine_psx_link} SDL3::SDL3
        )
    endif()
    if(ENHANCED_BUILD_GAME)
        if(TARGET bof3_auto_battle)
            bof3_add_test(auto_battle_test game/auto_battle_test.c LIBS bof3_auto_battle bof3_psyq_compat)
            target_compile_options(auto_battle_test PRIVATE "$<TARGET_PROPERTY:bof3_auto_battle,COMPILE_OPTIONS>")
        endif()
        bof3_add_test(message_speed_test game/message_speed_test.c LIBS bof3_game_cheats bof3_party_swap bof3_game bof3_psyq_compat)
        target_compile_options(
            message_speed_test PRIVATE "$<TARGET_PROPERTY:bof3_native_bindings,COMPILE_OPTIONS>" "$<$<NOT:$<C_COMPILER_ID:MSVC>>:-Wno-conversion>"
        )
    endif()
    foreach(_fixture IN ITEMS valid_game_module bad_abi_game_module no_entry_game_module)
        add_library(bof3_test_${_fixture} SHARED runtime/fixtures/${_fixture}.cpp)
        target_link_libraries(bof3_test_${_fixture} PRIVATE $<COMPILE_ONLY:bof3_machine> bof3_warnings)
    endforeach()
    add_executable(game_module_test runtime/game_module_test.cpp)
    target_link_libraries(game_module_test PRIVATE bof3_machine ${_engine_psx_link} SDL3::SDL3 bof3_warnings)
    add_test(
        NAME game_module_test
        COMMAND
            game_module_test
            "$<TARGET_FILE:bof3_test_valid_game_module>"
            "$<TARGET_FILE:bof3_test_bad_abi_game_module>"
            "$<TARGET_FILE:bof3_test_no_entry_game_module>"
    )
    set_tests_properties(
        game_module_test
        PROPERTIES LABELS small ENVIRONMENT "SDL_AUDIO_DRIVER=dummy"
    )

    bof3_add_test(
        engine_test
        SOURCES
            runtime/engine_test.cpp
            runtime/engine_test_scaling.cpp
            runtime/engine_test_settings.cpp
            runtime/input_hotplug_test.cpp
        LIBS bof3_app_session ${_engine_psx_link} SDL3::SDL3
    )
    bof3_add_test(
        mechanics_sim_test
        DOCTEST
        runtime/engine_test_mechanics_sim.cpp
        LIBS bof3_core
    )
    target_include_directories(mechanics_sim_test PRIVATE "${PROJECT_SOURCE_DIR}/src/api")
    bof3_enable_stl_pch(engine_test <chrono>)
    # The hotplug test measures an 8 ms wall-clock budget per frame.
    set_tests_properties(engine_test PROPERTIES RUN_SERIAL TRUE)
    if(BOF3_SIM)
        target_compile_definitions(engine_test PRIVATE ENHANCED_WITH_SIM=1)
        target_link_libraries(engine_test PRIVATE bof3_sim)
    endif()
    bof3_add_test(localization_test base/localization_test.cpp LIBS bof3_ui_toolkit ${_engine_psx_link} SDL3::SDL3)
    if(BOF3_PK4 AND BOF3_ENHANCED)
        bof3_add_test(
            updater_test
            SOURCES
                runtime/update_pipeline_test.cpp
                runtime/component_updater_test.cpp
            LIBS
                bof3_app_session
                bof3_updater
                bof3_build_info
                bof3_machine
                bof3_http
                bof3_host_io
                bof3_core
                ${_engine_psx_link}
                SDL3::SDL3
                libzip::zip
                ZLIB::ZLIB
            DOCTEST
            NO_PCH
        )
        target_include_directories(
            updater_test
            SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party/picosha2"
        )
        if(TARGET bof3_test_valid_game_module AND TARGET bof3_test_bad_abi_game_module)
            target_compile_definitions(
                updater_test
                PRIVATE
                    "TEST_VALID_GAME_MODULE_PATH=\"$<TARGET_FILE:bof3_test_valid_game_module>\""
                    "TEST_BAD_ABI_GAME_MODULE_PATH=\"$<TARGET_FILE:bof3_test_bad_abi_game_module>\""
            )
            add_dependencies(
                updater_test
                bof3_test_valid_game_module
                bof3_test_bad_abi_game_module
            )
        endif()
        if(TARGET bof3_launcher_core)
            target_sources(updater_test PRIVATE runtime/launcher_test.cpp)
            target_link_libraries(updater_test PRIVATE bof3_launcher_core)
        endif()
        if(NOT BOF3_ANDROID_APP AND TARGET bof3_updater)
            target_sources(updater_test PRIVATE runtime/session_updater_test.cpp)
            target_compile_definitions(updater_test PRIVATE BOF3_HAS_UPDATER=1)
        endif()
    endif()
    bof3_add_test(
        overlay_ui_test
        SOURCES
            ui/overlay_ui_test.cpp
            ui/overlay_ui_test_menus.cpp
            ui/overlay_ui_test_presets.cpp
            ui/overlay_ui_test_settings.cpp
        LIBS bof3_ui_screens bof3_stb ${_engine_psx_link} SDL3::SDL3
    )
    bof3_enable_stl_pch(
        overlay_ui_test
        <chrono>
        "engine/settings/options.h"
        "ui/screens/overlay.h"
        "ui/screens/views.h"
    )
    bof3_add_test(ui_components_markdown_test ui/ui_components_markdown_test.cpp LIBS bof3_ui_screens bof3_stb ${_engine_psx_link} SDL3::SDL3)
    bof3_add_test(
        gpu_conformance_test
        SOURCES
            console/gpu_conformance_test.cpp
            console/gpu_conformance_test_lighting.cpp
            console/gpu_conformance_test_post.cpp
        LIBS bof3_post_filters bof3_tex_upscale ${_engine_psx_link} SDL3::SDL3
        LABEL medium
    )
    set_tests_properties(
        gpu_conformance_test
        PROPERTIES
            SKIP_RETURN_CODE 77
            ENVIRONMENT_MODIFICATION "ASAN_OPTIONS=set:detect_leaks=0"
    )
endif()

# Game symbol & determinism integration tests

if(ENHANCED_BUILD_GAME)
    bof3_add_test(
        disc_catalog_test
        game/disc_catalog_test.cpp
        LIBS bof3_game bof3_code bof3_machine ${_engine_psx_link}
    )
    target_include_directories(disc_catalog_test SYSTEM PRIVATE "${_bof3_decomp_resolved}/include")
    bof3_add_test(
        data_tables_bind_test
        game/data_tables_bind_test.cpp
        LIBS bof3_game bof3_code bof3_machine ${_engine_psx_link}
    )
    target_include_directories(data_tables_bind_test PRIVATE "${PROJECT_BINARY_DIR}/src/game/generated")
    set_source_files_properties(
        game/data_tables_bind_test.cpp
        PROPERTIES OBJECT_DEPENDS "${PROJECT_BINARY_DIR}/src/game/generated/game/mod_hook_table.h"
    )

    # Exercise the game's C handlers with the same ABI and prelude as the native bindings.
    # Keep C++ include paths out of the C tests.
    foreach(name IN ITEMS character_growth_test data_tables_test dragon_gene_test retail_mechanics_test calc_test)
        bof3_add_test(
            ${name}
            game/${name}.c
            LIBS
                $<LINK_ONLY:bof3_game>
                bof3_code
                $<LINK_ONLY:bof3_machine>
                bof3_psyq_compat
                "$<LINK_ONLY:${_engine_psx_link}>"
        )
        target_include_directories(
            ${name} SYSTEM PRIVATE "${_bof3_decomp_resolved}/include" "${_bof3_decomp_resolved}/src"
        )
        target_compile_options(${name} PRIVATE "$<TARGET_PROPERTY:bof3_native_bindings,COMPILE_OPTIONS>")
    endforeach()

    target_link_libraries(character_growth_test PRIVATE bof3_party_editor bof3_party_swap bof3_party_lineup_sync)
    target_include_directories(character_growth_test PRIVATE "${PROJECT_SOURCE_DIR}/src/game")
    target_link_libraries(calc_test PRIVATE bof3_party_editor bof3_party_swap bof3_party_lineup_sync)
    target_sources(calc_test PRIVATE game/calc_test_hook_fixture.cpp)
    set_target_properties(calc_test PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_include_directories(calc_test PRIVATE "${PROJECT_SOURCE_DIR}/src/game" "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/api")
    target_include_directories(data_tables_test PRIVATE "${PROJECT_SOURCE_DIR}/src/api")

    add_library(menu_help_fixture OBJECT game/menu_help_fixture.c)
    target_include_directories(
        menu_help_fixture SYSTEM PRIVATE "${_bof3_decomp_resolved}/include" "${_bof3_decomp_resolved}/src"
    )
    target_compile_options(
        menu_help_fixture PRIVATE "$<TARGET_PROPERTY:bof3_native_bindings,COMPILE_OPTIONS>"
    )
    target_link_libraries(menu_help_fixture PRIVATE bof3_psyq_compat)
    bof3_add_test(
        menu_help_test
        game/menu_help_test.cpp
        LIBS menu_help_fixture bof3_game bof3_code bof3_machine ${_engine_psx_link}
    )
    set_tests_properties(
        menu_help_test
        PROPERTIES
            SKIP_RETURN_CODE 77
            ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
    )

    if(TARGET bof3_gameplay)
        add_library(master_lesson_fixture OBJECT game/master_lesson_fixture.c)
        target_include_directories(
            master_lesson_fixture SYSTEM PRIVATE "${_bof3_decomp_resolved}/include" "${_bof3_decomp_resolved}/src"
        )
        target_compile_options(
            master_lesson_fixture PRIVATE "$<TARGET_PROPERTY:bof3_native_bindings,COMPILE_OPTIONS>"
        )
        target_link_libraries(master_lesson_fixture PRIVATE bof3_psyq_compat $<COMPILE_ONLY:native_slots>)
        bof3_add_test(
            master_lesson_test
            game/master_lesson_test.cpp
            LIBS
                master_lesson_fixture
                bof3_gameplay
                bof3_game
                bof3_code
                bof3_machine
                ${_engine_psx_link}
                SDL3::SDL3
        )
        target_include_directories(master_lesson_test PRIVATE "${PROJECT_SOURCE_DIR}/src")

        if(TARGET bof3_features)
            add_library(always_sort_fixture OBJECT game/always_sort_fixture.c)
            target_include_directories(
                always_sort_fixture SYSTEM PRIVATE "${_bof3_decomp_resolved}/include" "${_bof3_decomp_resolved}/src"
            )
            target_compile_options(
                always_sort_fixture PRIVATE "$<TARGET_PROPERTY:bof3_native_bindings,COMPILE_OPTIONS>"
            )
            target_link_libraries(always_sort_fixture PRIVATE bof3_psyq_compat $<COMPILE_ONLY:native_slots>)
            bof3_add_test(
                always_sort_test
                game/always_sort_test.cpp
                LIBS
                    always_sort_fixture
                    bof3_gameplay
                    bof3_game
                    bof3_code
                    bof3_features
                    bof3_machine
                    ${_engine_psx_link}
                    SDL3::SDL3
            )
            target_include_directories(always_sort_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
        endif()
    endif()
endif()

if(TARGET bof3-enhanced)
    include(game/shop.cmake)
    if(TARGET bof3_gameplay)
        include(game/battle_rollback.cmake)
    endif()
    if(TARGET bof3_game_module)
        set(_game_module_nm_arg "")
        if(NOT WIN32)
            find_program(_bof3_game_module_nm nm)
            if(_bof3_game_module_nm)
                set(_game_module_nm_arg "${_bof3_game_module_nm}")
            endif()
        endif()
        set(_game_module_extra_args "")
        if(DEFINED _enhanced_engine_map)
            list(APPEND _game_module_extra_args --enhanced-map "${_enhanced_engine_map}")
        endif()
        if(_game_module_nm_arg)
            list(APPEND _game_module_extra_args --nm "${_game_module_nm_arg}")
        endif()
        add_test(
            NAME game_module_runtime_test
            COMMAND
                "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/runtime/game_module_runtime_test.py"
                "$<TARGET_FILE:bof3-enhanced>"
                "$<TARGET_FILE:bof3_game_module>"
                "$<TARGET_FILE:bof3_test_bad_abi_game_module>"
                "$<TARGET_FILE:bof3_test_no_entry_game_module>"
                ${_game_module_extra_args}
        )
        set_tests_properties(
            game_module_runtime_test
            PROPERTIES LABELS small TIMEOUT 45 ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
        )
    endif()
    add_test(
        NAME missing_disc_test
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/runtime/missing_disc_test.py"
            "$<TARGET_FILE:bof3-enhanced>"
    )
    set_tests_properties(
        missing_disc_test
        PROPERTIES LABELS small TIMEOUT 45 ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
    )
    add_test(
        NAME route_timeout_test
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/runtime/route_timeout_test.py"
            "$<TARGET_FILE:bof3-enhanced>"
    )
    set_tests_properties(
        route_timeout_test
        PROPERTIES
            LABELS small
            SKIP_RETURN_CODE 77
            TIMEOUT 120
            ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
    )
    if(BOF3_PK4 AND TARGET modding)
        add_test(
            NAME replay_config_test
            COMMAND
                "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/runtime/replay_config_test.py"
                "$<TARGET_FILE:bof3-enhanced>"
        )
        set_tests_properties(
            replay_config_test
            PROPERTIES
                LABELS small
                SKIP_RETURN_CODE 77
                TIMEOUT 45
                ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
        )
    endif()
    bof3_add_test(
        machine_test
        runtime/machine_test.cpp runtime/replay_test.cpp
        LIBS bof3_game bof3_code bof3_machine ${_engine_psx_link} SDL3::SDL3
        LABEL medium
    )
    target_include_directories(machine_test SYSTEM PRIVATE "$<TARGET_PROPERTY:native_slots,INTERFACE_INCLUDE_DIRECTORIES>")
    add_test(NAME replay_test COMMAND machine_test --replay)
    add_test(NAME machine_emi_test COMMAND machine_test --emi)
    add_test(NAME machine_software_test COMMAND machine_test --software)
    set_tests_properties(
        machine_test replay_test machine_emi_test machine_software_test
        PROPERTIES
            LABELS medium
            SKIP_RETURN_CODE 77
            TIMEOUT 300
            ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
    )
    set_tests_properties(
        machine_software_test
        PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy;SDL_GPU_DRIVER=unavailable;BOF3_RENDERER=auto"
    )

    set(_geometry_ref_log "${CMAKE_CURRENT_BINARY_DIR}/geometry_route_ref.log")
    add_test(
        NAME geometry_route_test_1x_raw
        COMMAND
            "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/check_geometry.py"
            "$<TARGET_FILE:bof3-enhanced>" --case 1x-raw --write-ref "${_geometry_ref_log}"
    )
    set_tests_properties(
        geometry_route_test_1x_raw
        PROPERTIES
            LABELS big
            FIXTURES_SETUP geometry_route_ref
            SKIP_RETURN_CODE 77
            TIMEOUT 1200
            ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
    )
    foreach(_geom_case IN ITEMS 1x_smooth 4x_raw 4x_smooth)
        string(REPLACE "_" "-" _geom_arg "${_geom_case}")
        add_test(
            NAME "geometry_route_test_${_geom_case}"
            COMMAND
                "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/check_geometry.py"
                "$<TARGET_FILE:bof3-enhanced>" --case "${_geom_arg}" --ref "${_geometry_ref_log}"
        )
        set_tests_properties(
            "geometry_route_test_${_geom_case}"
            PROPERTIES
                LABELS big
                FIXTURES_REQUIRED geometry_route_ref
                SKIP_RETURN_CODE 77
                TIMEOUT 1200
                ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
        )
    endforeach()

    add_executable(classic_parity_test app/classic_parity_test.cpp)
    target_link_libraries(
        classic_parity_test
        PRIVATE bof3_digest_log bof3_game bof3_code bof3_machine ${_engine_psx_link}
                SDL3::SDL3 bof3_warnings
    )
    add_test(
        NAME classic_parity_test
        COMMAND classic_parity_test --enhanced "$<TARGET_FILE:bof3-enhanced>"
    )
    add_test(NAME classic_continue_test COMMAND classic_parity_test --continue-camp)
    set_tests_properties(
        classic_parity_test classic_continue_test
        PROPERTIES
            LABELS medium
            SKIP_RETURN_CODE 77
            TIMEOUT 300
            ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
    )

    add_test(
        NAME determinism_test
        COMMAND
            "${Python3_EXECUTABLE}"
            "${PROJECT_SOURCE_DIR}/tools/reference/lockstep.py"
            --mode self
            --skip-without-disc
            --port-bin "$<TARGET_FILE:bof3-enhanced>"
            --frames 2400
            --min-vblanks 2000
    )
    set_tests_properties(
        determinism_test
        PROPERTIES
            LABELS big
            SKIP_RETURN_CODE 77
            TIMEOUT 900
            ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
    )

    add_test(
        NAME save_state_determinism_test
        COMMAND
            "${Python3_EXECUTABLE}"
            "${PROJECT_SOURCE_DIR}/tools/reference/lockstep.py"
            --mode save-state
            --skip-without-disc
            --port-bin "$<TARGET_FILE:bof3-enhanced>"
            --frames 2400
            --snapshot-at 450
            --min-vblanks 1900
    )
    set_tests_properties(
        save_state_determinism_test
        PROPERTIES
            LABELS big
            SKIP_RETURN_CODE 77
            TIMEOUT 900
            ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
    )
endif()

if(TARGET bof3_classic_config AND TARGET bof3_host_classic)
    format_rescan_group(_classic_parity_psx_link bof3_psx bof3_psx_backend bof3_host_classic)
    bof3_add_test(
        classic_vanilla_parity_test
        app/classic_vanilla_parity_test.cpp
        LIBS bof3_classic_config ${_classic_parity_psx_link} SDL3::SDL3
    )
    set_tests_properties(
        classic_vanilla_parity_test
        PROPERTIES
            LABELS small
            ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
    )
endif()

if(TARGET bof3-classic-headless)
    add_test(
        NAME classic_headless_boot
        COMMAND
            "${CMAKE_COMMAND}"
            "-DTEST_HEADLESS_BINARY=$<TARGET_FILE:bof3-classic-headless>"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/headless_boot.cmake"
    )
    set_tests_properties(
        classic_headless_boot
        PROPERTIES
            LABELS medium
            SKIP_REGULAR_EXPRESSION "headless boot skipped: BOF3_DISC is unset"
            TIMEOUT 60
    )

    if(NOT WIN32)
        find_program(_bof3_nm nm)
        if(_bof3_nm)
            add_test(
                NAME classic_headless_symbol_check
                COMMAND
                    "${Python3_EXECUTABLE}"
                    "${PROJECT_SOURCE_DIR}/tools/check_classic_symbols.py"
                    --mode headless
                    --binary "$<TARGET_FILE:bof3-classic-headless>"
                    --nm "${_bof3_nm}"
            )
            set_tests_properties(classic_headless_symbol_check PROPERTIES LABELS medium)
        endif()
    endif()
endif()

if(TARGET bof3_features)
    bof3_add_test(
        features_test
        SOURCES runtime/dev_mode_test.cpp
        LIBS bof3_features bof3_core
        LABEL small
        DOCTEST
    )
    if(ENHANCED_HAS_SDL AND BOF3_ENHANCED)
        target_sources(
            features_test
            PRIVATE
                features/mod_manifest_test.cpp
                features/vfs_native_mods_test.cpp
                features/perf_loading_test.cpp
                features/rewind_fuzz_test.cpp
                ui/hud_layout_test.cpp
        )
        target_link_libraries(features_test PRIVATE bof3_ui_screens ${_engine_psx_link} SDL3::SDL3)
    endif()
    if(BOF3_PK4 AND BOF3_ENHANCED)
        target_sources(features_test PRIVATE features/mod_profile_test.cpp)
        if(ENHANCED_HAS_SDL)
            target_sources(
                features_test
                PRIVATE
                    features/mod_store_test.cpp
                    features/catalog_transport_test.cpp
            )
            target_link_libraries(features_test PRIVATE libzip::zip)
            target_include_directories(
                features_test SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party/picosha2"
            )
        endif()
    endif()
endif()

if(BOF3_PK4 AND BOF3_ENHANCED)
    if(ENHANCED_HAS_SDL)
        add_executable(mod_manager_test features/mod_manager_test.cpp)
        target_link_libraries(mod_manager_test PRIVATE bof3_features ${_engine_psx_link} SDL3::SDL3 bof3_warnings)
        add_test(
            NAME mod_manager_test
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/features/mod_manager_test.py" "$<TARGET_FILE:mod_manager_test>"
        )
        set_tests_properties(mod_manager_test PROPERTIES LABELS small)
    endif()
    add_executable(mod_catalog_test features/mod_catalog_test.cpp)
    target_link_libraries(mod_catalog_test PRIVATE bof3_features bof3_warnings)
    add_test(
        NAME mod_catalog_test
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/features/mod_catalog_test.py" "$<TARGET_FILE:mod_catalog_test>"
    )
    set_tests_properties(mod_catalog_test PROPERTIES LABELS small)
    add_executable(packs_test features/packs_test.cpp)
    target_link_libraries(packs_test PRIVATE bof3_features bof3_warnings)
    if(ENHANCED_HAS_SDL AND BOF3_TEXTURE_PACK)
        target_link_libraries(packs_test PRIVATE ${_engine_psx_link} SDL3::SDL3)
    endif()
    add_test(
        NAME packs_test
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/features/packs_test.py" "$<TARGET_FILE:packs_test>"
    )
    set_tests_properties(packs_test PROPERTIES LABELS small)
endif()


add_executable(achievements_probe_test features/probe_test.cpp)
target_link_libraries(achievements_probe_test PRIVATE bof3_achievements bof3_psx bof3_core bof3_warnings)
if(NOT BOF3_RETROACHIEVEMENTS)
    bof3_reuse_pch(bof3_stl_pch achievements_probe_test)
endif()
add_test(NAME achievements_memory_test COMMAND achievements_probe_test)
set_tests_properties(achievements_memory_test PROPERTIES LABELS small TIMEOUT 15)

if(BOF3_RETROACHIEVEMENTS)
    if(TARGET bof3_rcheevos)
        target_link_libraries(achievements_probe_test PRIVATE bof3_rcheevos)
    endif()
    add_test(NAME achievements_disc_test COMMAND achievements_probe_test --disc)
    set_tests_properties(achievements_disc_test PROPERTIES LABELS medium SKIP_RETURN_CODE 77)

    add_executable(achievements_test features/client_test.cpp)
    set_target_properties(achievements_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    target_link_libraries(achievements_test PRIVATE bof3_achievements bof3_warnings)
    add_test(NAME achievements_test COMMAND achievements_test)
    set_tests_properties(achievements_test PROPERTIES LABELS small TIMEOUT 10)
endif()

get_property(_bof3_test_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
if(TARGET bof3_game AND TARGET bof3_code AND TARGET bof3_machine)
    bof3_add_pch_anchor(
        bof3_test_game_pch
        LIBS bof3_game bof3_code bof3_machine ${_engine_psx_link}
    )
endif()
if(TARGET bof3_app_session AND ENHANCED_HAS_SDL)
    bof3_add_pch_anchor(
        bof3_test_engine_pch
        LIBS bof3_app_session ${_engine_psx_link} SDL3::SDL3
    )
endif()
bof3_reuse_pch(
    bof3_test_game_pch
    classic_parity_test
    data_tables_bind_test
    desert_directions_test
    disc_catalog_test
    hook_order_test
    hook_unblock_seams_test
    machine_test
    master_lesson_test
    menu_help_test
    text_hooks_test
)
bof3_reuse_pch(
    bof3_test_engine_pch
    mod_manager_test
    opening_test
    packs_test
)
bof3_disable_ipo(${_bof3_test_targets})
foreach(_bof3_test_target IN LISTS _bof3_test_targets)
    get_target_property(_bof3_test_type ${_bof3_test_target} TYPE)
    if(_bof3_test_type STREQUAL "EXECUTABLE")
        bof3_limit_link_jobs(${_bof3_test_target})
        bof3_link_ipo_consumer(${_bof3_test_target})
    endif()
endforeach()
