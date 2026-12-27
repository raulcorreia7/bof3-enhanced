set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/modules")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

# doctest v2.5.3 (MIT); see third_party/vendor.toml and NOTICE.
add_library(doctest_headers INTERFACE)
if(BOF3_USE_SYSTEM_LIBS)
    find_package(doctest 2.4 CONFIG QUIET)
endif()
if(BOF3_USE_SYSTEM_LIBS AND TARGET doctest::doctest)
    target_link_libraries(doctest_headers INTERFACE doctest::doctest)
else()
    target_include_directories(doctest_headers SYSTEM INTERFACE "${PROJECT_SOURCE_DIR}/third_party/doctest")
endif()
add_library(test_main STATIC "${CMAKE_CURRENT_LIST_DIR}/suite_main.cpp")
target_link_libraries(test_main PUBLIC doctest_headers PRIVATE project_warnings)

include("${CMAKE_CURRENT_LIST_DIR}/helpers.cmake")

option(BOF3_BUILD_DISC_TESTS "Build and register disc-gated integration tests" ON)

set(_py "${Python3_EXECUTABLE}")
set(_decomp_include "${_bof3_decomp_resolved}/include")
set(_native_opts "$<TARGET_PROPERTY:bof3_native_bindings,COMPILE_OPTIONS>")
set(_sdl OFF)
if(ENHANCED_HAS_SDL AND BOF3_ENHANCED)
    set(_sdl ON)
    format_rescan_group(_engine_psx_link psx psx_backend video_sdl host_io)
elseif(ENHANCED_BUILD_GAME)
    format_rescan_group(_engine_psx_link psx psx_backend)
endif()

bof3_ctest(lockstep_test COMMAND ${_py} -m unittest discover -s "${PROJECT_SOURCE_DIR}/tools/reference")

# Suite: base (no SDL)
set(_hook_table "${CMAKE_CURRENT_BINARY_DIR}/generated/game/mod_hook_table.h")
add_custom_command(
    OUTPUT "${_hook_table}"
    COMMAND ${_py} "${PROJECT_SOURCE_DIR}/tools/gen_hook_table.py" "${CMAKE_CURRENT_SOURCE_DIR}/game/mod_hooks_fixture.toml" "${_hook_table}"
    DEPENDS "${PROJECT_SOURCE_DIR}/tools/gen_hook_table.py" game/mod_hooks_fixture.toml
    VERBATIM
)
bof3_add_suite(base_suite)
target_link_libraries(base_suite PRIVATE core build_info scaling_toml)
target_include_directories(
    base_suite PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated" "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/api"
)
target_include_directories(base_suite SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party/picosha2")
bof3_reuse_pch(stl_pch base_suite)
bof3_suite_add(base_suite core_test DOCTEST SOURCES base/core_test.cpp TIMEOUT 60)
bof3_suite_add(base_suite build_info_test DOCTEST SOURCES base/build_info_test.cpp)
bof3_suite_add(
    base_suite dev_room_layout_test DOCTEST SOURCES game/dev_room_layout_test.cpp "${PROJECT_SOURCE_DIR}/src/game/dev/dev_room_layout.cpp"
)
bof3_suite_add(base_suite scaling_test DOCTEST SOURCES scaling/scaling_test.cpp)
bof3_suite_add(
    base_suite mod_dispatch_test DOCTEST SOURCES game/mod_dispatch_test.cpp "${PROJECT_SOURCE_DIR}/src/game/mods/mod_dispatch.cpp" "${_hook_table}"
)
if(EMSCRIPTEN)
    bof3_suite_add(base_suite wasm_smoke_test DOCTEST SOURCES wasm/wasm_smoke_test.cpp LIBS machine psx)
endif()

# Suite: psx (console, rewind, CPU video conformance, achievements probe)
add_library(gpu_cpu_conformance_obj OBJECT console/gpu_conformance_test.cpp) # same source, built with TEST_CPU_VIDEO
target_compile_definitions(gpu_cpu_conformance_obj PRIVATE TEST_CPU_VIDEO=1)
target_link_libraries(gpu_cpu_conformance_obj PRIVATE psx doctest_headers project_warnings)
bof3_add_suite(psx_suite)
target_link_libraries(psx_suite PRIVATE gpu_cpu_conformance_obj psx rewind achievements core)
set_target_properties(psx_suite PROPERTIES UNITY_BUILD OFF)
bof3_enable_stl_pch(psx_suite <chrono>)
bof3_suite_add(
    psx_suite psx_test DOCTEST
    SOURCES console/psx_test.cpp console/console_test.cpp console/arena_test.cpp console/snapshot_test.cpp console/audio_test.cpp console/disc_test.cpp
)
if(ENHANCED_HAS_SDL OR ENHANCED_BUILD_GAME)
    target_sources(psx_suite PRIVATE console/audio_cd_vsync_test.cpp console/memcard_test.cpp)
    target_link_libraries(psx_suite PRIVATE psx_backend_headers)
    target_compile_definitions(psx_suite PRIVATE TEST_HAS_PSYZ=1)
endif()
bof3_suite_add(psx_suite gpu_cpu_conformance_test DOCTEST CASES console/gpu_conformance_test.cpp)
bof3_suite_add(psx_suite achievements_memory_test DOCTEST SOURCES features/probe_test.cpp TIMEOUT 15)
if(BOF3_RETROACHIEVEMENTS)
    bof3_suite_add(psx_suite achievements_disc_test ENTRY achievements_disc_test LABEL medium SKIP)
    if(TARGET rcheevos_lib)
        target_link_libraries(psx_suite PRIVATE rcheevos_lib)
    endif()
    bof3_add_standalone(achievements_test SOURCES features/client_test.cpp LIBS achievements doctest_headers)
    set_tests_properties(achievements_test PROPERTIES TIMEOUT 10)
endif()

# PsyQ header compatibility checks build with their own strict flags (not project_warnings), so they stay standalone.
add_executable(psyq_compat_c_test compat/compat_headers_test.c)
add_executable(psyq_compat_cpp_test compat/compat_headers_cxx_test.cpp)
foreach(_compat IN ITEMS psyq_compat_c_test psyq_compat_cpp_test)
    target_link_libraries(${_compat} PRIVATE psyq_compat)
    bof3_ctest(${_compat} COMMAND ${_compat})
endforeach()
set_target_properties(psyq_compat_c_test PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
if(MSVC)
    target_compile_options(psyq_compat_c_test PRIVATE /W4 /WX)
    target_compile_options(psyq_compat_cpp_test PRIVATE /W4 /WX /permissive- /EHs-c- /GR-)
else()
    target_compile_options(psyq_compat_c_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
    target_compile_options(psyq_compat_cpp_test PRIVATE -Wall -Wextra -Wpedantic -Werror -fno-exceptions -fno-rtti)
endif()

# Suite: platform (video, packs, Android disc import, GPU conformance)
if(_sdl)
    bof3_add_suite(platform_suite)
    target_link_libraries(platform_suite PRIVATE ${_engine_psx_link} SDL3::SDL3)
    bof3_suite_add(
        platform_suite gpu_conformance_core_test LABEL medium SKIP PROPS ENVIRONMENT_MODIFICATION "ASAN_OPTIONS=set:detect_leaks=0"
        SOURCES console/gpu_conformance_test.cpp console/gpu_conformance_test_lighting.cpp console/gpu_conformance_test_post.cpp
        LIBS post_filters tex_upscale
    )
    bof3_suite_add(
        platform_suite gpu_conformance_lighting_test LABEL medium SKIP PROPS ENVIRONMENT_MODIFICATION "ASAN_OPTIONS=set:detect_leaks=0"
    )
    bof3_suite_add(
        platform_suite gpu_conformance_post_test LABEL medium SKIP PROPS ENVIRONMENT_MODIFICATION "ASAN_OPTIONS=set:detect_leaks=0"
    )
    if(TARGET video_sdl)
        set(_platform_cases platform/bundled_packs_test.cpp platform/weather_particles_test.cpp)
        if(TARGET psx_backend)
            list(APPEND _platform_cases features/render_lighting_test.cpp platform/hdr_color_test.cpp platform/renderer_selection_test.cpp)
            target_link_libraries(platform_suite PRIVATE psx_backend)
        endif()
        bof3_suite_add(platform_suite platform_test DOCTEST SOURCES ${_platform_cases} LIBS video_sdl host_io psx)
    endif()
    if(TARGET android_disc AND NOT WIN32)
        bof3_suite_add(
            platform_suite android_disc_import_test DOCTEST SOURCES platform/android_disc_import_test.cpp
            LIBS android_disc libzip::zip ZLIB::ZLIB
        )
    endif()

    # Suite: ui (overlay, markdown, localization rendering)
    bof3_add_suite(ui_suite)
    target_link_libraries(ui_suite PRIVATE ui_screens ui_toolkit stb ${_engine_psx_link} SDL3::SDL3)
    bof3_enable_stl_pch(ui_suite <chrono> "engine/settings/options.h" "ui/screens/overlay.h" "ui/screens/views.h")
    bof3_suite_add(
        ui_suite overlay_ui_test DOCTEST
        SOURCES ui/overlay_ui_test.cpp ui/overlay_ui_test_menus.cpp ui/overlay_ui_test_presets.cpp ui/overlay_ui_test_settings.cpp
    )
    bof3_suite_add(ui_suite ui_components_markdown_test DOCTEST SOURCES ui/ui_components_markdown_test.cpp)
    bof3_suite_add(ui_suite localization_test DOCTEST SOURCES base/localization_test.cpp)
endif()

# Suite: engine (settings, session, features, mods, updater, game modules)
if(BOF3_ENHANCED AND TARGET engine_core)
    bof3_add_suite(engine_suite)
    target_link_libraries(engine_suite PRIVATE features engine_core bof3_game_save core ${_engine_psx_link})
    target_include_directories(engine_suite SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party/picosha2")
    bof3_enable_stl_pch(engine_suite <chrono>)
    set(_host_cases base/disk_worker_test.cpp runtime/save_cli_test.cpp features/feedback_test.cpp features/flight_recorder_test.cpp)
    set(_feature_cases runtime/dev_mode_test.cpp)
    if(TARGET modding)
        target_link_libraries(engine_suite PRIVATE modding)
        target_compile_definitions(engine_suite PRIVATE MODDING_ENABLED=1)
        list(APPEND _host_cases features/mods/vm_test.cpp)
        bof3_suite_add(engine_suite mod_script_test DOCTEST SOURCES features/mods/script_test.cpp)
    endif()
    if(BOF3_PK4)
        list(APPEND _feature_cases features/mod_profile_test.cpp)
        bof3_suite_add(engine_suite mod_catalog_test PY features/mod_catalog_test.py SOURCES features/mod_catalog_test.cpp)
        bof3_suite_add(engine_suite packs_test PY features/packs_test.py SOURCES features/packs_test.cpp)
    endif()
    if(ENHANCED_HAS_SDL)
        target_link_libraries(engine_suite PRIVATE app_session ui_screens machine SDL3::SDL3)
        if(TARGET sim)
            target_link_libraries(engine_suite PRIVATE sim)
            target_compile_definitions(engine_suite PRIVATE ENHANCED_WITH_SIM=1)
        endif()
        list(
            APPEND _feature_cases features/mod_manifest_test.cpp features/vfs_native_mods_test.cpp features/perf_loading_test.cpp
            features/rewind_fuzz_test.cpp ui/hud_layout_test.cpp
        )
        foreach(_fixture IN ITEMS valid_game_module bad_abi_game_module no_entry_game_module)
            add_library(bof3_test_${_fixture} SHARED runtime/fixtures/${_fixture}.cpp)
            target_link_libraries(bof3_test_${_fixture} PRIVATE $<COMPILE_ONLY:machine> project_warnings)
        endforeach()
        foreach(_fixture IN ITEMS valid_engine_module bad_abi_engine_module)
            add_library(bof3_test_${_fixture} SHARED runtime/fixtures/${_fixture}.cpp)
            target_link_libraries(bof3_test_${_fixture} PRIVATE $<COMPILE_ONLY:core> project_warnings)
        endforeach()
        target_compile_definitions(
            engine_suite PRIVATE "TEST_VALID_ENGINE_MODULE_PATH=\"$<TARGET_FILE:bof3_test_valid_engine_module>\""
                                 "TEST_BAD_ABI_ENGINE_MODULE_PATH=\"$<TARGET_FILE:bof3_test_bad_abi_engine_module>\""
        )
        add_dependencies(engine_suite bof3_test_valid_engine_module bof3_test_bad_abi_engine_module)
        bof3_suite_add(engine_suite engine_module_test DOCTEST SOURCES runtime/engine_module_test.cpp)
        bof3_suite_add(
            engine_suite engine_test DOCTEST
            SOURCES runtime/engine_test.cpp runtime/engine_test_scaling.cpp runtime/engine_test_settings.cpp
        )
        bof3_suite_add(
            engine_suite game_module_test SOURCES runtime/game_module_test.cpp
            ARGS "$<TARGET_FILE:bof3_test_valid_game_module>" "$<TARGET_FILE:bof3_test_bad_abi_game_module>" "$<TARGET_FILE:bof3_test_no_entry_game_module>"
        )
        if(BOF3_PK4)
            list(APPEND _feature_cases features/mod_store_test.cpp features/catalog_transport_test.cpp)
            set(_updater_cases runtime/update_pipeline_test.cpp runtime/component_updater_test.cpp)
            target_link_libraries(engine_suite PRIVATE updater build_info net_http libzip::zip ZLIB::ZLIB)
            target_compile_definitions(
                engine_suite PRIVATE "TEST_VALID_GAME_MODULE_PATH=\"$<TARGET_FILE:bof3_test_valid_game_module>\""
                                          "TEST_BAD_ABI_GAME_MODULE_PATH=\"$<TARGET_FILE:bof3_test_bad_abi_game_module>\""
            )
            add_dependencies(engine_suite bof3_test_valid_game_module bof3_test_bad_abi_game_module)
            if(TARGET launcher_core)
                list(APPEND _updater_cases runtime/launcher_test.cpp)
                target_link_libraries(engine_suite PRIVATE launcher_core)
            endif()
            if(NOT BOF3_ANDROID_APP)
                list(APPEND _updater_cases runtime/session_updater_test.cpp)
                target_compile_definitions(engine_suite PRIVATE BOF3_HAS_UPDATER=1)
            endif()
            bof3_suite_add(engine_suite updater_test DOCTEST SOURCES ${_updater_cases})
            bof3_suite_add(engine_suite opening_test DOCTEST SOURCES runtime/opening_test.cpp)
            bof3_suite_add(engine_suite mod_manager_test PY features/mod_manager_test.py SOURCES features/mod_manager_test.cpp)
        endif()
    endif()
    bof3_suite_add(engine_suite engine_host_test DOCTEST SOURCES ${_host_cases})
    bof3_suite_add(engine_suite features_test DOCTEST SOURCES ${_feature_cases})
endif()

# Suite: game_light (game layer without the decomp code)
set(_text_hooks OFF)
if(ENHANCED_BUILD_GAME AND EXISTS "${_decomp_include}/hooks/text.h")
    set(_text_hooks ON)
endif()
if(_sdl AND TARGET bof3_game)
    bof3_add_suite(game_light_suite)
    target_link_libraries(game_light_suite PRIVATE bof3_game bof3_game_ui_skin ${_engine_psx_link} SDL3::SDL3)
    target_include_directories(
        game_light_suite SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party/picosha2" "${_decomp_include}"
    )
    set(_light_cases game/text_test.cpp console/ot_abi_test.cpp)
    if(TARGET bof3_party_swap)
        list(APPEND _light_cases game/party_swap_test.cpp game/runtime_lifecycle_test.cpp)
        target_link_libraries(game_light_suite PRIVATE bof3_party_swap)
    endif()
    if(BOF3_PK4)
        list(APPEND _light_cases game/field_assets_test.cpp)
        target_link_libraries(game_light_suite PRIVATE engine_core ui_toolkit)
    endif()
    bof3_suite_add(game_light_suite game_unit_test DOCTEST SOURCES ${_light_cases})
    bof3_suite_add(game_light_suite game_test DOCTEST SOURCES game/game_test.cpp)
    if(TARGET bof3_symbol_db)
        add_library(symbol_db_test_fixture OBJECT game/symbol_db_test.c)
        set_target_properties(symbol_db_test_fixture PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
        target_compile_options(symbol_db_test_fixture PRIVATE "$<TARGET_PROPERTY:bof3_symbol_db_table,COMPILE_OPTIONS>")
        target_link_libraries(symbol_db_test_fixture PRIVATE psyq_compat)
        target_compile_definitions(game_light_suite PRIVATE PORT_SYMBOL_DB)
        target_link_libraries(game_light_suite PRIVATE symbol_db_test_fixture bof3_symbol_db)
    endif()
    if(TARGET bof3-enhanced)
        bof3_suite_add(
            game_light_suite desert_directions_test DOCTEST
            SOURCES game/desert_directions_test.cpp "${PROJECT_SOURCE_DIR}/src/game/qol/desert_directions.cpp"
        )
    endif()
    if(_text_hooks)
        bof3_suite_add(game_light_suite text_hooks_test DOCTEST SOURCES game/text_hooks_test.cpp)
        bof3_suite_add(game_light_suite hook_order_test DOCTEST SOURCES game/hook_order_test.cpp)
    endif()
endif()

# Suite: game_code (decomp game code, machine and gameplay layers)
if(ENHANCED_BUILD_GAME)
    # The C handler tests use the native bindings ABI and prelude; game/c_tests_entry.cpp registers them.
    add_library(
        c_handler_tests_obj OBJECT game/character_growth_test.c game/data_tables_test.c game/dragon_gene_test.c
        game/retail_mechanics_test.c game/calc_test.c
    )
    target_include_directories(c_handler_tests_obj SYSTEM PRIVATE "${_decomp_include}" "${_bof3_decomp_resolved}/src")
    target_include_directories(
        c_handler_tests_obj PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/game"
                                    "${PROJECT_SOURCE_DIR}/src/api"
    )
    target_compile_options(c_handler_tests_obj PRIVATE "${_native_opts}")
    target_link_libraries(c_handler_tests_obj PRIVATE bof3_code psyq_compat project_warnings)
    bof3_add_suite(game_code_suite)
    set(_code_libs bof3_game bof3_code machine ${_engine_psx_link})
    foreach(_lib IN ITEMS bof3_title_menu bof3_dev_room bof3_party_editor bof3_party_swap bof3_party_lineup_sync bof3_game_cheats
                          bof3_gameplay features modding digest_log SDL3::SDL3)
        if(TARGET ${_lib})
            list(APPEND _code_libs ${_lib})
        endif()
    endforeach()
    target_link_libraries(game_code_suite PRIVATE c_handler_tests_obj ${_code_libs})
    # Usage requirements only, for object libraries that compile code against the same headers.
    add_library(game_code_headers INTERFACE)
    target_link_libraries(game_code_headers INTERFACE "$<COMPILE_ONLY:${_code_libs}>")
    set(_code_includes "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/api" "${PROJECT_SOURCE_DIR}/src/game"
                       "${PROJECT_BINARY_DIR}/src/game/generated")
    set(_code_system_includes "${_decomp_include}" "$<TARGET_PROPERTY:native_slots,INTERFACE_INCLUDE_DIRECTORIES>")
    target_include_directories(game_code_suite PRIVATE ${_code_includes})
    target_include_directories(game_code_suite SYSTEM PRIVATE ${_code_system_includes})
    target_include_directories(game_code_headers INTERFACE ${_code_includes})
    target_include_directories(game_code_headers SYSTEM INTERFACE ${_code_system_includes})
    set_source_files_properties(
        game/data_tables_bind_test.cpp PROPERTIES OBJECT_DEPENDS "${PROJECT_BINARY_DIR}/src/game/generated/game/mod_hook_table.h"
    )
    bof3_suite_add(game_code_suite disc_catalog_test DOCTEST SOURCES game/disc_catalog_test.cpp)
    bof3_suite_add(game_code_suite data_tables_bind_test DOCTEST SOURCES game/data_tables_bind_test.cpp)
    foreach(_name IN ITEMS character_growth_test data_tables_test dragon_gene_test retail_mechanics_test calc_test)
        bof3_suite_add(game_code_suite ${_name})
    endforeach()
    target_sources(game_code_suite PRIVATE game/c_tests_entry.cpp game/calc_test_hook_fixture.cpp)
    # Fixtures are C objects compiled with the native bindings flags.
    set(_fixtures menu_help)
    if(TARGET bof3_gameplay)
        list(APPEND _fixtures master_lesson)
        if(TARGET features)
            list(APPEND _fixtures always_sort)
        endif()
    endif()
    foreach(_name IN LISTS _fixtures)
        add_library(${_name}_fixture OBJECT game/${_name}_fixture.c)
        target_include_directories(${_name}_fixture SYSTEM PRIVATE "${_decomp_include}" "${_bof3_decomp_resolved}/src")
        target_compile_options(${_name}_fixture PRIVATE "${_native_opts}")
        target_link_libraries(${_name}_fixture PRIVATE psyq_compat project_options)
        if(NOT _name STREQUAL "menu_help")
            target_link_libraries(${_name}_fixture PRIVATE $<COMPILE_ONLY:native_slots>)
        endif()
        set(_skip "")
        if(_name STREQUAL "menu_help")
            set(_skip SKIP OFFSCREEN)
        else()
            set(_skip DOCTEST)
        endif()
        bof3_suite_add(game_code_suite ${_name}_test SOURCES game/${_name}_test.cpp LIBS ${_name}_fixture ${_skip})
    endforeach()
    if(_sdl AND _text_hooks)
        bof3_suite_add(game_code_suite hook_unblock_seams_test DOCTEST SOURCES game/hook_unblock_seams_test.cpp)
        # Built with the title menu's port prelude flags, so it gets its own objects.
        add_library(field_records_test_obj OBJECT game/field_records_test.cpp)
        target_compile_options(field_records_test_obj PRIVATE "$<TARGET_PROPERTY:bof3_title_menu,COMPILE_OPTIONS>")
        target_link_libraries(field_records_test_obj PRIVATE doctest_headers psyq_compat game_code_headers project_options)
        bof3_suite_add(game_code_suite field_records_test DOCTEST CASES game/field_records_test.cpp LIBS field_records_test_obj scaling)
    endif()
endif()

# Integration tests: standalone executables (own symbols or flags) and scripts that drive the built game.
if(_sdl AND ENHANCED_BUILD_GAME)
    if(TARGET bof3_auto_battle)
        bof3_add_standalone(auto_battle_test SOURCES game/auto_battle_test.c LIBS bof3_auto_battle psyq_compat)
        target_compile_options(auto_battle_test PRIVATE "$<TARGET_PROPERTY:bof3_auto_battle,COMPILE_OPTIONS>")
    endif()
    bof3_add_standalone(
        message_speed_test SOURCES game/message_speed_test.c LIBS bof3_game_cheats bof3_party_swap bof3_game psyq_compat
    )
    target_compile_options(message_speed_test PRIVATE "${_native_opts}" "$<$<NOT:$<C_COMPILER_ID:MSVC>>:-Wno-conversion>")
endif()
if(TARGET bof3-enhanced)
    set(_game "$<TARGET_FILE:bof3-enhanced>")
    set(_py_driver "${CMAKE_CURRENT_SOURCE_DIR}/runtime")
    # Retail route tests need fixtures built with BOF3_PORT=1, so they stay standalone executables.
    set(BOF3_CONTENT_DIR "" CACHE PATH "Content checkout for retail SHOP integration tests")
    if(NOT TARGET content::retail AND BOF3_CONTENT_DIR)
        set(BUILD_TESTING OFF)
        set(ENHANCED_CONTENT_DATA OFF)
        add_subdirectory("${BOF3_CONTENT_DIR}" "${CMAKE_BINARY_DIR}/shop-content" EXCLUDE_FROM_ALL)
    endif()
    set(_route_runner "import route, subprocess, sys; sys.exit(subprocess.call([sys.argv[1], route.load(route.ROUTES_DIR / sys.argv[2]).flat, *sys.argv[3:]]))")
    if(TARGET bof3_gameplay)
        bof3_add_route_test(
            battle_rollback_test game/battle_rollback_fixture.c game/battle_rollback_test.cpp yraall-party-shop-battle.txt MODES retail fixed
        )
        if(TARGET content::retail)
            bof3_add_route_test(
                shop_stock_test game/shop_purchase_fixture.c game/shop_stock_test.cpp mcneil-shop.txt LIBS content::retail bof3_game_save
            )
        endif()
    endif()
    if(TARGET bof3_game_module AND TARGET bof3_test_bad_abi_game_module)
        set(_module_args "")
        find_program(_bof3_nm nm)
        if(DEFINED _enhanced_engine_map)
            list(APPEND _module_args --enhanced-map "${_enhanced_engine_map}")
        endif()
        if(_bof3_nm AND NOT WIN32)
            list(APPEND _module_args --nm "${_bof3_nm}")
        endif()
        bof3_ctest(
            game_module_runtime_test
            COMMAND ${_py} "${_py_driver}/game_module_runtime_test.py" ${_game} $<TARGET_FILE:bof3_game_module>
                    $<TARGET_FILE:bof3_test_bad_abi_game_module> $<TARGET_FILE:bof3_test_no_entry_game_module> ${_module_args}
            TIMEOUT 45 OFFSCREEN
        )
    endif()
    bof3_ctest(missing_disc_test COMMAND ${_py} "${_py_driver}/missing_disc_test.py" ${_game} TIMEOUT 45 OFFSCREEN)
    if(BOF3_BUILD_DISC_TESTS)
        if(BOF3_PK4 AND TARGET modding)
            bof3_ctest(replay_config_test COMMAND ${_py} "${_py_driver}/replay_config_test.py" ${_game} TIMEOUT 45 SKIP OFFSCREEN)
        endif()
        if(TARGET game_code_suite)
            set(_slow LABEL medium TIMEOUT 300 SKIP OFFSCREEN)
            bof3_suite_add(game_code_suite machine_test SOURCES runtime/machine_test.cpp runtime/replay_test.cpp ${_slow})
            bof3_suite_add(game_code_suite replay_test ENTRY machine_test ARGS --replay ${_slow})
            bof3_suite_add(game_code_suite machine_emi_test ENTRY machine_test ARGS --emi ${_slow})
            bof3_suite_add(
                game_code_suite machine_software_test ENTRY machine_test ARGS --software ${_slow}
                ENV SDL_GPU_DRIVER=unavailable BOF3_RENDERER=auto
            )
            bof3_suite_add(
                game_code_suite classic_parity_test SOURCES app/classic_parity_test.cpp ARGS --enhanced ${_game} ${_slow}
            )
            bof3_suite_add(game_code_suite classic_continue_test ENTRY classic_parity_test ARGS --continue-camp ${_slow})
        endif()
        set(_geometry ${_py} "${PROJECT_SOURCE_DIR}/tools/check_geometry.py" ${_game})
        set(_geometry_ref "${CMAKE_CURRENT_BINARY_DIR}/geometry_route_ref.log")
        bof3_ctest(
            geometry_route_test_1x_raw COMMAND ${_geometry} --case 1x-raw --write-ref "${_geometry_ref}"
            LABEL big TIMEOUT 1200 SKIP OFFSCREEN PROPS FIXTURES_SETUP geometry_route_ref
        )
        foreach(_case IN ITEMS 1x-smooth 4x-raw 4x-smooth)
            string(REPLACE "-" "_" _test "${_case}")
            bof3_ctest(
                geometry_route_test_${_test} COMMAND ${_geometry} --case ${_case} --ref "${_geometry_ref}"
                LABEL big TIMEOUT 1200 SKIP OFFSCREEN PROPS FIXTURES_REQUIRED geometry_route_ref
            )
        endforeach()
        set(_lockstep ${_py} "${PROJECT_SOURCE_DIR}/tools/reference/lockstep.py" --skip-without-disc --port-bin ${_game} --frames 2400)
        bof3_ctest(determinism_test COMMAND ${_lockstep} --mode self --min-vblanks 2000 LABEL big TIMEOUT 900 SKIP OFFSCREEN)
        bof3_ctest(
            save_state_determinism_test COMMAND ${_lockstep} --mode save-state --snapshot-at 450 --min-vblanks 1900
            LABEL big TIMEOUT 900 SKIP OFFSCREEN
        )
    endif()
endif()
if(TARGET bof3-classic-headless)
    bof3_ctest(
        classic_headless_boot
        COMMAND ${_py} -c "import os,subprocess,sys; d=os.environ.get('BOF3_DISC',''); sys.exit(77) if not d else sys.exit(subprocess.call([sys.argv[1], d]))"
                "$<TARGET_FILE:bof3-classic-headless>"
        LABEL medium TIMEOUT 60 SKIP
    )
    find_program(_bof3_nm nm)
    if(_bof3_nm AND NOT WIN32)
        bof3_ctest(
            classic_headless_symbol_check
            COMMAND ${_py} "${PROJECT_SOURCE_DIR}/tools/check_classic_symbols.py" --mode headless
                    --binary "$<TARGET_FILE:bof3-classic-headless>" --nm "${_bof3_nm}"
            LABEL medium
        )
    endif()
endif()

if(TARGET bof3_game AND TARGET bof3_code AND TARGET machine)
    bof3_add_pch_anchor(test_game_pch LIBS bof3_game bof3_code machine ${_engine_psx_link})
    bof3_reuse_pch(test_game_pch game_code_suite game_light_suite)
endif()
