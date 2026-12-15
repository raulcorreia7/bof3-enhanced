find_package(Python3 REQUIRED COMPONENTS Interpreter)

# doctest is never downloaded: use an installed 2.5.3 or point at a checkout of
# 2d0a9359a60c51affe2a9bebb1be1dca47868151.
option(BOF3_DOCTEST "Build doctest-based C++ unit tests" OFF)
if(BOF3_DOCTEST)
    if(FETCHCONTENT_SOURCE_DIR_DOCTEST)
        add_subdirectory("${FETCHCONTENT_SOURCE_DIR_DOCTEST}" "${CMAKE_BINARY_DIR}/doctest" SYSTEM
            EXCLUDE_FROM_ALL)
    else()
        find_package(doctest 2.5.3 CONFIG QUIET)
    endif()
    if(NOT TARGET doctest::doctest)
        message(FATAL_ERROR "BOF3_DOCTEST needs doctest 2.5.3: install it or set "
            "-DFETCHCONTENT_SOURCE_DIR_DOCTEST= to a checkout of its pinned commit.")
    endif()
    add_executable(core_doctest base/clock_doctest.cpp)
    target_link_libraries(core_doctest PRIVATE bof3_core bof3_warnings)
    if(TARGET doctest::doctest_with_main)
        target_link_libraries(core_doctest PRIVATE doctest::doctest_with_main)
    else()
        # Installed header-only packages do not export the compiled runner.
        target_link_libraries(core_doctest PRIVATE doctest::doctest)
        target_sources(core_doctest PRIVATE base/doctest_main.cpp)
    endif()
    add_test(NAME core_doctest COMMAND core_doctest)
    set_tests_properties(core_doctest PROPERTIES LABELS small)
endif()

function(bof3_add_test name)
    cmake_parse_arguments(ARG "" "LABEL" "SOURCES;LIBS" ${ARGN})
    if(NOT ARG_SOURCES)
        set(ARG_SOURCES ${ARG_UNPARSED_ARGUMENTS})
    endif()
    if(NOT ARG_LABEL)
        set(ARG_LABEL small)
    endif()
    add_executable(${name} ${ARG_SOURCES})
    target_link_libraries(${name} PRIVATE ${ARG_LIBS} bof3_warnings)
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
    tools_test PROPERTIES ENVIRONMENT_MODIFICATION "BOF3_DECOMP_DIR=set:${_bof3_decomp_resolved}"
)
if(NOT BOF3_HAS_SDL AND NOT EXISTS "${PROJECT_SOURCE_DIR}/third_party/psyz/external/SDL/LICENSE.txt")
    set_tests_properties(tools_test PROPERTIES ENVIRONMENT "BOF3_TEST_WITHOUT_SDL_SDK=1")
endif()

add_test(
    NAME lockstep_test
    COMMAND "${Python3_EXECUTABLE}" -m unittest discover -s "${PROJECT_SOURCE_DIR}/tools/reference"
)
set_tests_properties(lockstep_test PROPERTIES LABELS small)

# Core, PSX & Engine unit tests (no SDL required)
bof3_add_test(core_test base/core_test.cpp LIBS bof3_core)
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
)
target_include_directories(
    mod_dispatch_test
    PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated" "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/api"
)
set_tests_properties(core_test PROPERTIES TIMEOUT 60)
set(_engine_host_test_sources
    platform/engine_host_test.cpp
    base/disk_worker_test.cpp
    runtime/save_cli_test.cpp
)
if(BOF3_FEATURE_CRASH_RECORDER)
    list(APPEND _engine_host_test_sources features/flight_recorder_test.cpp)
endif()
bof3_add_test(
    engine_host_test
    SOURCES ${_engine_host_test_sources}
    LIBS bof3_engine bof3_game_save
)
if(TARGET modding)
    bof3_add_test(mod_script_test features/mods/script_test.cpp LIBS bof3_engine modding)
    target_sources(engine_host_test PRIVATE features/mods/vm_test.cpp)
    target_link_libraries(engine_host_test PRIVATE modding)
    target_compile_definitions(engine_host_test PRIVATE MODDING_ENABLED=1)
endif()

set(_psx_test_sources
    console/psx_test.cpp
    console/console_test.cpp
    console/arena_test.cpp
    console/snapshot_test.cpp
    console/audio_test.cpp
    console/disc_test.cpp
)
set(_psx_test_libs bof3_psx bof3_feature_flags)
if(TARGET bof3_rewind)
    list(APPEND _psx_test_libs bof3_rewind)
endif()
if(BOF3_HAS_SDL OR BOF3_BUILD_GAME)
    list(APPEND _psx_test_sources console/audio_cd_vsync_test.cpp console/memcard_test.cpp)
    list(APPEND _psx_test_libs bof3_psx_backend_headers)
endif()
bof3_add_test(psx_test SOURCES ${_psx_test_sources} LIBS ${_psx_test_libs})
bof3_add_test(gpu_cpu_conformance_test console/gpu_conformance_test.cpp LIBS bof3_psx)
target_compile_definitions(gpu_cpu_conformance_test PRIVATE BOF3_TEST_CPU_VIDEO=1)
if(BOF3_HAS_SDL OR BOF3_BUILD_GAME)
    target_compile_definitions(psx_test PRIVATE BOF3_TEST_HAS_PSYZ=1)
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

if(BOF3_HAS_SDL OR BOF3_BUILD_GAME)
    set(_psx_provider_libs bof3_psx bof3_psx_backend)
    if(BOF3_HAS_SDL)
        list(APPEND _psx_provider_libs bof3_frontend)
    endif()
    if(
        CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED
        OR (NOT DEFINED CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED
            AND CMAKE_LINK_GROUP_USING_RESCAN_SUPPORTED)
    )
        list(JOIN _psx_provider_libs "," _psx_provider_group)
        set(_engine_psx_link "$<LINK_GROUP:RESCAN,${_psx_provider_group}>")
    else()
        set(_engine_psx_link ${_psx_provider_libs})
    endif()
endif()

if(BOF3_PK4 AND BOF3_ENHANCED AND BOF3_HAS_SDL)
    bof3_add_test(opening_test runtime/opening_test.cpp LIBS bof3_engine ${_engine_psx_link} SDL3::SDL3)
endif()

# SDL-backed unit & conformance tests
if(BOF3_HAS_SDL)
    bof3_add_test(classic_test app/classic_test.cpp LIBS bof3_classic_config ${_engine_psx_link})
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
    bof3_add_test(text_export_test game/text_export_test.cpp LIBS bof3_game)
    bof3_add_test(text_provider_test game/text_provider_test.cpp LIBS bof3_game)
    if(BOF3_BUILD_GAME AND EXISTS "${_bof3_decomp_resolved}/include/hooks/text.h")
        bof3_add_test(text_hooks_test game/text_hooks_test.cpp LIBS bof3_game ${_engine_psx_link} SDL3::SDL3)
        target_include_directories(text_hooks_test PRIVATE "${_bof3_decomp_resolved}/include")
        bof3_add_test(hook_order_test game/hook_order_test.cpp LIBS bof3_game ${_engine_psx_link} SDL3::SDL3)
    endif()
    bof3_add_test(text_table_test game/text_table_test.cpp LIBS bof3_game)
    if(TARGET bof3-enhanced)
        bof3_add_test(
            desert_directions_test
            SOURCES game/desert_directions_test.cpp "${PROJECT_SOURCE_DIR}/src/game/qol/desert_directions.cpp"
            LIBS bof3_game ${_engine_psx_link} SDL3::SDL3
        )
    endif()
    if(BOF3_BUILD_GAME)
        if(TARGET bof3_auto_battle)
            bof3_add_test(auto_battle_test game/auto_battle_test.c LIBS bof3_auto_battle bof3_psyq_compat)
            target_compile_options(auto_battle_test PRIVATE "$<TARGET_PROPERTY:bof3_auto_battle,COMPILE_OPTIONS>")
        endif()
        bof3_add_test(message_speed_test game/message_speed_test.c LIBS bof3_game_cheats bof3_psyq_compat)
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
        SOURCES runtime/engine_test.cpp runtime/input_hotplug_test.cpp
        LIBS bof3_engine ${_engine_psx_link} SDL3::SDL3
    )
    set_tests_properties(engine_test PROPERTIES RUN_SERIAL TRUE)
    if(BOF3_SIM)
        target_compile_definitions(engine_test PRIVATE BOF3_WITH_SIM=1)
        target_link_libraries(engine_test PRIVATE bof3_sim)
    endif()
    if(BOF3_FEATURES STREQUAL "all")
        bof3_add_test(localization_test base/localization_test.cpp LIBS bof3_engine ${_engine_psx_link} SDL3::SDL3)
        bof3_add_test(mod_manifest_test features/mod_manifest_test.cpp LIBS bof3_engine ${_engine_psx_link} SDL3::SDL3)
        bof3_add_test(overlay_ui_test ui/overlay_ui_test.cpp LIBS bof3_engine ${_engine_psx_link} SDL3::SDL3)
    endif()
    bof3_add_test(ot_abi_test console/ot_abi_test.cpp LIBS ${_engine_psx_link})
    bof3_add_test(
        gpu_conformance_test
        console/gpu_conformance_test.cpp
        LIBS bof3_post_filters bof3_tex_upscale ${_engine_psx_link} SDL3::SDL3
        LABEL medium
    )
    set_tests_properties(gpu_conformance_test PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
endif()

# Game symbol & determinism integration tests
if(TARGET bof3-classic AND NOT WIN32)
    set(_classic_module_args "")
    if(TARGET bof3_classic_game_module)
        list(APPEND _classic_module_args --game-module "$<TARGET_FILE:bof3_classic_game_module>")
    endif()
    if(DEFINED _classic_map)
        find_program(_bof3_nm nm REQUIRED)
        set(_game_objects "${CMAKE_CURRENT_BINARY_DIR}/native-game-$<CONFIG>.rsp")
        file(
            GENERATE OUTPUT "${_game_objects}"
            CONTENT "\"$<JOIN:$<TARGET_OBJECTS:native_game>,\"\n\">\"\n"
        )
        set(_classic_map_args --link-map "${_classic_map}" --game-objects "${_game_objects}")
        if(TARGET bof3_classic_game_module AND DEFINED _classic_engine_map)
            list(APPEND _classic_map_args --engine-map "${_classic_engine_map}")
        endif()
    else()
        find_program(_bof3_nm nm)
    endif()
    if(_bof3_nm)
        add_test(
            NAME classic_symbol_check
            COMMAND
                "${Python3_EXECUTABLE}"
                "${PROJECT_SOURCE_DIR}/tools/check_classic_symbols.py"
                --binary "$<TARGET_FILE:bof3-classic>"
                ${_classic_module_args}
                ${_classic_map_args}
                --nm "${_bof3_nm}"
                --source-dir "${PROJECT_SOURCE_DIR}/src/app/classic"
                --max-lines 500
        )
        set_tests_properties(classic_symbol_check PROPERTIES LABELS medium)

        if(TARGET bof3-enhanced AND BOF3_FEATURES STREQUAL "none")
            add_test(
                NAME none_features_symbol_check
                COMMAND
                    "${Python3_EXECUTABLE}"
                    "${PROJECT_SOURCE_DIR}/tools/check_classic_symbols.py"
                    --mode none
                    --binary "$<TARGET_FILE:bof3-enhanced>"
                    --nm "${_bof3_nm}"
            )
            set_tests_properties(none_features_symbol_check PROPERTIES LABELS medium)
        endif()
    endif()
endif()

if(BOF3_BUILD_GAME)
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

    # Exercise the game's C handlers with the same ABI and prelude as the native bindings.
    # Keep C++ include paths out of the C tests.
    foreach(name IN ITEMS character_growth_test data_tables_test dragon_gene_test retail_mechanics_test)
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

    target_link_libraries(character_growth_test PRIVATE bof3_party_editor)
    target_include_directories(character_growth_test PRIVATE "${PROJECT_SOURCE_DIR}/src/game")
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

    if(TARGET bof3_gameplay AND BOF3_FEATURE_CHEATS)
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
                bof3_engine
                bof3_machine
                ${_engine_psx_link}
                SDL3::SDL3
        )
        target_include_directories(always_sort_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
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
        if(TARGET bof3-classic AND TARGET bof3_classic_game_module)
            list(
                APPEND _game_module_extra_args
                --classic-bin "$<TARGET_FILE:bof3-classic>"
                --classic-module "$<TARGET_FILE:bof3_classic_game_module>"
            )
        endif()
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

    if(BOF3_FEATURE_WIDESCREEN)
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
    endif()

    add_executable(classic_parity_test app/classic_parity_test.cpp)
    target_link_libraries(
        classic_parity_test
        PRIVATE bof3_classic_config bof3_digest_log bof3_game bof3_code bof3_machine ${_engine_psx_link}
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

if(TARGET bof3-classic-headless)
    add_test(
        NAME classic_headless_boot
        COMMAND
            "${CMAKE_COMMAND}"
            "-DBOF3_HEADLESS_BINARY=$<TARGET_FILE:bof3-classic-headless>"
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

if(BOF3_PK4 AND BOF3_ENHANCED)
    bof3_add_test(mod_profile_test features/mod_profile_test.cpp LIBS bof3_engine)
    if(BOF3_HAS_SDL)
        bof3_add_test(mod_store_test features/mod_store_test.cpp LIBS bof3_engine libzip::zip)
        target_include_directories(mod_store_test SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party/picosha2")
        add_executable(mod_manager_test features/mod_manager_test.cpp)
        target_link_libraries(mod_manager_test PRIVATE bof3_engine ${_engine_psx_link} SDL3::SDL3 bof3_warnings)
        add_test(
            NAME mod_manager_test
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/features/mod_manager_test.py" "$<TARGET_FILE:mod_manager_test>"
        )
        set_tests_properties(mod_manager_test PROPERTIES LABELS small)
    endif()
    add_executable(mod_catalog_test features/mod_catalog_test.cpp)
    target_link_libraries(mod_catalog_test PRIVATE bof3_engine bof3_warnings)
    add_test(
        NAME mod_catalog_test
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/features/mod_catalog_test.py" "$<TARGET_FILE:mod_catalog_test>"
    )
    set_tests_properties(mod_catalog_test PROPERTIES LABELS small)
    add_executable(packs_test features/packs_test.cpp)
    target_link_libraries(packs_test PRIVATE bof3_engine bof3_warnings)
    add_test(
        NAME packs_test
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/features/packs_test.py" "$<TARGET_FILE:packs_test>"
    )
    set_tests_properties(packs_test PROPERTIES LABELS small)
endif()


if(BOF3_RETROACHIEVEMENTS)
    add_executable(achievements_probe_test features/probe_test.cpp)
    target_link_libraries(achievements_probe_test PRIVATE bof3_achievements bof3_rcheevos bof3_psx bof3_core bof3_warnings)
    add_test(NAME achievements_memory_test COMMAND achievements_probe_test)
    add_test(NAME achievements_disc_test COMMAND achievements_probe_test --disc)
    set_tests_properties(achievements_memory_test PROPERTIES LABELS small)
    set_tests_properties(achievements_disc_test PROPERTIES LABELS medium SKIP_RETURN_CODE 77)
endif()
