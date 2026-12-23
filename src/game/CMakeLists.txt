# Breath of Fire III game layer: game descriptor, EMI loader, and decomp native target integration.
if(ENHANCED_SHARED_GAME_MODULE)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

add_library(
    bof3_game_save
    STATIC
    save_codec.cpp
)
target_sources(
    bof3_game_save
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            save_codec.h
)
target_link_libraries(
    bof3_game_save
    PUBLIC bof3_machine
    PRIVATE bof3_toml bof3_warnings
)

if(ENHANCED_HAS_SDL OR ENHANCED_BUILD_GAME)
    add_library(
        bof3_game
        STATIC
        emi.cpp
        emi_archive.cpp
        extended_state.cpp
        field_animation.cpp
        field_assets.cpp
        field_setup.cpp
        runtime_lifecycle.cpp
        text/text_aliases.cpp
        text/text_codec.cpp
        text/text_export.cpp
        text/text_inventory.cpp
        text/text_provider.cpp
        text/text_table.cpp
    )
    target_sources(
        bof3_game
        PUBLIC
            FILE_SET HEADERS
            BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
            FILES
                descriptor.h
                emi.h
                extended_state.h
                field_assets.h
                runtime_lifecycle.h
                text/text_aliases.h
                text/text_codec.h
                text/text_export.h
                text/text_inventory.h
                text/text_provider.h
                text/text_table.h
                native_runtime.h
    )
    target_link_libraries(
        bof3_game
        PUBLIC bof3_machine
        PRIVATE bof3_warnings
    )
    bof3_enable_stl_pch(bof3_game)
    bof3_add_pch_anchor(bof3_game_pic_pch)
    bof3_reuse_pch(bof3_game_pic_pch bof3_game_save)

    # Direct CD builds remain standalone. A content checkout enables validated EMI views.
    set(BOF3_CONTENT_DIR "" CACHE PATH "Path to a bof3-content checkout")
    if(BOF3_CONTENT_DIR)
        block()
            set(BUILD_TESTING OFF)
            set(ENHANCED_CONTENT_DATA OFF)
            add_subdirectory("${BOF3_CONTENT_DIR}" content SYSTEM EXCLUDE_FROM_ALL)
        endblock()
        target_link_libraries(bof3_game PRIVATE content::retail)
        target_compile_definitions(bof3_game PRIVATE PORT_HAS_EMI_CODEC=1)
        # Catch the codec's parse exceptions inside the adapter only.
        if(MSVC)
            set_source_files_properties(emi_archive.cpp PROPERTIES COMPILE_OPTIONS "/EHsc;/U_HAS_EXCEPTIONS")
        else()
            set_source_files_properties(emi_archive.cpp PROPERTIES COMPILE_OPTIONS -fexceptions)
        endif()
    endif()
endif()

if(ENHANCED_HAS_SDL)
    add_library(bof3_game_ui_skin STATIC ui_skin.cpp)
    target_sources(
        bof3_game_ui_skin
        PUBLIC
            FILE_SET HEADERS
            BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
            FILES
                ui_skin.h
    )
    target_link_libraries(bof3_game_ui_skin PUBLIC bof3_machine PRIVATE bof3_game bof3_warnings)
    if(NOT TARGET modding)
        bof3_reuse_pch(bof3_game_pic_pch bof3_game_ui_skin)
    endif()
endif()

if(NOT ENHANCED_BUILD_GAME)
    return()
endif()

set(_prelude "${CMAKE_CURRENT_SOURCE_DIR}/port.h")

if(MSVC)
    set(_native_game_opts "")
else()
    set(_native_game_opts
        -fwrapv
    )
endif()

set(BOF3_DECOMP_NATIVE_PSYQ_TARGET "bof3_psyq_compat" CACHE STRING "" FORCE)
set(BOF3_DECOMP_NATIVE_PRELUDE "${_prelude}" CACHE FILEPATH "" FORCE)
set(BOF3_DECOMP_NATIVE_COMPILE_DEFS "BOF3_PORT=1" CACHE STRING "" FORCE)
set(BOF3_DECOMP_NATIVE_COMPILE_OPTIONS "${_native_game_opts}" CACHE STRING "" FORCE)
set(BOF3_DECOMP_NATIVE_WIDESCREEN ON CACHE BOOL "" FORCE)

set(ENHANCED_DECOMP_PYTHON "" CACHE FILEPATH "Python interpreter with PyYAML for bof3-decomp")
if(NOT ENHANCED_DECOMP_PYTHON)
    set(_bof3_py_candidates "")
    if(Python3_EXECUTABLE)
        list(APPEND _bof3_py_candidates "${Python3_EXECUTABLE}")
    endif()
    find_program(_bof3_sys_python3 NAMES python3 PATHS /usr/bin /usr/local/bin NO_DEFAULT_PATH)
    if(_bof3_sys_python3)
        list(APPEND _bof3_py_candidates "${_bof3_sys_python3}")
    endif()
    foreach(_py IN LISTS _bof3_py_candidates)
        execute_process(
            COMMAND "${_py}" -c "import yaml"
            RESULT_VARIABLE _yaml_rc
            OUTPUT_QUIET
            ERROR_QUIET
        )
        if(_yaml_rc EQUAL 0)
            set(ENHANCED_DECOMP_PYTHON "${_py}" CACHE FILEPATH "Python interpreter with PyYAML for bof3-decomp" FORCE)
            break()
        endif()
    endforeach()
endif()

target_sources(
    bof3_game
    PRIVATE
        game.cpp
        hooks/hook_camera.cpp
        hooks/hook_port_bridge.cpp
        hooks/hook_registry.cpp
)
set(_mod_hook_table "${_bof3_decomp_resolved}/config/hooks.toml")
set(_mod_hook_header "${CMAKE_CURRENT_BINARY_DIR}/generated/game/mod_hook_table.h")
if(EXISTS "${_mod_hook_table}")
    add_custom_command(
        OUTPUT "${_mod_hook_header}"
        COMMAND
            "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/gen_hook_table.py" "${_mod_hook_table}"
            "${_mod_hook_header}"
        DEPENDS "${PROJECT_SOURCE_DIR}/tools/gen_hook_table.py" "${_mod_hook_table}"
        COMMENT "Generating the mod hook descriptor table"
        VERBATIM
    )
elseif(BOF3_ENHANCED)
    message(
        FATAL_ERROR
            "Enhanced build requires ${_mod_hook_table} (point BOF3_DECOMP_DIR at decomp enhanced)"
    )
else()
    add_custom_command(
        OUTPUT "${_mod_hook_header}"
        COMMAND
            "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/gen_hook_table.py" --empty
            "${_mod_hook_header}"
        DEPENDS "${PROJECT_SOURCE_DIR}/tools/gen_hook_table.py"
        COMMENT "Generating empty mod hook descriptor table for Decomp main"
        VERBATIM
    )
endif()
target_sources(bof3_game PRIVATE mod_dispatch.cpp "${_mod_hook_header}")
target_include_directories(bof3_game PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
if(TARGET modding)
    target_sources(bof3_game PRIVATE mod_host_adapter.cpp)
    target_compile_definitions(bof3_game PUBLIC GAME_SCRIPT_BRIDGE=1)
endif()
if(EXISTS "${_bof3_decomp_resolved}/include/hooks/text.h")
    target_sources(bof3_game PRIVATE text/text_runtime.cpp text/text_service.cpp)
    set_source_files_properties(
        hooks/hook_camera.cpp hooks/hook_port_bridge.cpp hooks/hook_registry.cpp
        text/text_runtime.cpp text/text_service.cpp
        PROPERTIES
            INCLUDE_DIRECTORIES "${PROJECT_SOURCE_DIR}/src;${_bof3_decomp_resolved}/include"
    )
else()
    target_sources(bof3_game PRIVATE text/text_service_stub.cpp)
endif()
set(_catalog_python "${ENHANCED_DECOMP_PYTHON}")
if(NOT _catalog_python)
    set(_catalog_python "${Python3_EXECUTABLE}")
endif()
set(_disc_manifest "${_bof3_decomp_resolved}/config/disc.toml")
set(_catalog_generator "${PROJECT_SOURCE_DIR}/tools/disc_catalog.py")
set(_disc_catalog "${CMAKE_CURRENT_BINARY_DIR}/generated/game/disc_catalog.h")
add_custom_command(
    OUTPUT "${_disc_catalog}"
    COMMAND
        "${_catalog_python}" "${_catalog_generator}"
        --manifest "${_disc_manifest}" --output "${_disc_catalog}"
    DEPENDS "${_catalog_generator}" "${_disc_manifest}"
    COMMENT "Generating NTSC-U disc catalog"
    VERBATIM
)
target_sources(
    bof3_game
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${CMAKE_CURRENT_BINARY_DIR}/generated"
        FILES "${_disc_catalog}"
)

set(BOF3_NATIVE_EMIT_CACHE
    "${PROJECT_SOURCE_DIR}/build/.cache/native-emit"
    CACHE PATH
    "Folder that keeps decomp generator output by input key; empty runs generators on every configure"
)
if(ENHANCED_DECOMP_PYTHON AND BOF3_NATIVE_EMIT_CACHE)
    set(_bof3_launcher_args
        "\"${ENHANCED_DECOMP_PYTHON}\" \"${PROJECT_SOURCE_DIR}/tools/decomp_python.py\" --cache \"${BOF3_NATIVE_EMIT_CACHE}\""
    )
    if(CMAKE_HOST_WIN32)
        set(_bof3_launcher "${CMAKE_CURRENT_BINARY_DIR}/decomp-python.cmd")
        file(CONFIGURE OUTPUT "${_bof3_launcher}" CONTENT "@${_bof3_launcher_args} %*\r\n" @ONLY)
    else()
        set(_bof3_launcher "${CMAKE_CURRENT_BINARY_DIR}/decomp-python")
        file(CONFIGURE OUTPUT "${_bof3_launcher}" CONTENT "#!/bin/sh\nexec ${_bof3_launcher_args} \"$@\"\n" @ONLY)
        file(CHMOD "${_bof3_launcher}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
    endif()
    set(BOF3_DECOMP_GENERATOR_PYTHON "${_bof3_launcher}" CACHE FILEPATH "" FORCE)
else()
    set(BOF3_DECOMP_GENERATOR_PYTHON "${ENHANCED_DECOMP_PYTHON}" CACHE FILEPATH "" FORCE)
endif()

set(_bof3_decomp_override_sources
    "emi+etc+game+00/engine+area+map+area_setup_script.c"
    "emi+etc+game+00/engine+state+mode+game_frame.c"
    "emi+etc+game+00/engine+ui+text+ui_list_draw.c"
    "emi+etc+shop+00/overlays+menu+shop+00+shop_panels.c"
    "emi+battle+batl_end+00/overlays+battle+batl_end+00+battle_levelup.c"
    "emi+etc+game+00/engine+area+map+area_walk.c"
    "exe+slus_004_22/engine+sys+boot+boot.c"
    "exe+slus_004_22/engine+sound+xa+xa.c"
)
set(BOF3_DECOMP_NATIVE_UNBUNDLED_SOURCES "${_bof3_decomp_override_sources}" CACHE STRING "" FORCE)
set(BOF3_DECOMP_NATIVE_WIDESCREEN_EXTRA_SOURCES "${_bof3_decomp_override_sources}" CACHE STRING "" FORCE)
set(BOF3_DECOMP_NATIVE_WIDESCREEN_SPLIT ON CACHE BOOL "" FORCE)

add_subdirectory("${_bof3_decomp_resolved}" "${CMAKE_CURRENT_BINARY_DIR}/decomp" EXCLUDE_FROM_ALL)

if(TARGET native_game_widescreen)
    set(_bof3_native_game_target native_game_widescreen)
elseif(TARGET native_game)
    set(_bof3_native_game_target native_game)
else()
    message(FATAL_ERROR "Decomp did not define native_game or native_game_widescreen")
endif()

if(TARGET native_game_classic_delta)
    set(_bof3_native_classic_target native_game_classic_delta)
else()
    set(_bof3_native_classic_target native_game)
endif()

# Decompiled overlay code intentionally copies past a five-byte name row and trips
# GCC 13's array-bounds diagnostic in Release builds; keep the warning, not -Werror.
if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    foreach(_native_target IN ITEMS native_game native_game_classic_delta native_game_widescreen)
        if(TARGET ${_native_target})
            target_compile_options(${_native_target} PRIVATE -Wno-error=array-bounds)
        endif()
    endforeach()
endif()

set(_bof3_adapter_targets "${_bof3_native_game_target}")
if(TARGET native_game_classic_delta AND NOT _bof3_native_game_target STREQUAL "native_game_classic_delta")
    list(APPEND _bof3_adapter_targets native_game_classic_delta)
endif()

foreach(_adapter_target IN LISTS _bof3_adapter_targets)
    # Keep the original interpreter behind the port's contiguous stream adapter.
    set_property(
        SOURCE "${CMAKE_CURRENT_BINARY_DIR}/decomp/native/emi+etc+game+00/engine+area+map+area_setup_script.c"
        TARGET_DIRECTORY ${_adapter_target}
        APPEND PROPERTY COMPILE_DEFINITIONS Area_RunSetupStream=RunContiguousSetup
    )

    # The START menu submits its wallpaper before sliding the task panels into view.
    set_property(
        SOURCE "${CMAKE_CURRENT_BINARY_DIR}/decomp/native/emi+etc+game+00/engine+state+mode+game_frame.c"
        TARGET_DIRECTORY ${_adapter_target}
        APPEND PROPERTY COMPILE_DEFINITIONS UI_PanelUpdateTasks=UpdatePanelTasks
    )

    # Item labels retain the record pointer after their shared category sprite is queued.
    set_property(
        SOURCE
            "${CMAKE_CURRENT_BINARY_DIR}/decomp/native/emi+etc+game+00/engine+ui+text+ui_list_draw.c"
            "${CMAKE_CURRENT_BINARY_DIR}/decomp/native/emi+etc+shop+00/overlays+menu+shop+00+shop_panels.c"
            "${CMAKE_CURRENT_BINARY_DIR}/decomp/native/emi+battle+batl_end+00/overlays+battle+batl_end+00+battle_levelup.c"
        TARGET_DIRECTORY ${_adapter_target}
        APPEND PROPERTY COMPILE_DEFINITIONS
            Item_GetRecord=ItemLabelRecord
            UI_TextDraw=DrawItemLabel
    )

    # Route field running steps through the port wrapper so fast-run can select g_RouteSpeedScale[5].
    set_property(
        SOURCE "${CMAKE_CURRENT_BINARY_DIR}/decomp/native/emi+etc+game+00/engine+area+map+area_walk.c"
        TARGET_DIRECTORY ${_adapter_target}
        APPEND PROPERTY COMPILE_DEFINITIONS
            Area_RunWalk=RetailAreaRunWalk
            Area_SetWalkVelocity=RetailAreaSetWalkVelocity
    )
endforeach()

# Expose the three static decomp callbacks to the snapshot allowlist without editing decomp.
set(_boot_unit "${CMAKE_CURRENT_BINARY_DIR}/decomp/native/exe+slus_004_22/engine+sys+boot+boot.c")
set(_xa_unit "${CMAKE_CURRENT_BINARY_DIR}/decomp/native/exe+slus_004_22/engine+sound+xa+xa.c")
set(_boot_wrapper "${CMAKE_CURRENT_BINARY_DIR}/decomp/native/exe+slus_004_22/port_boot_callbacks.c")
set(_xa_wrapper "${CMAKE_CURRENT_BINARY_DIR}/decomp/native/exe+slus_004_22/port_xa_callbacks.c")
file(
    CONFIGURE
    OUTPUT "${_boot_wrapper}"
    CONTENT
        "#include \"engine+sys+boot+boot.c\"\nvoid (*BootDrawSyncCallback(void))(void) { return SYS_CaptureDrawTime; }\nint32_t (*BootExceptionHandler(void))(void) { return (int32_t (*)(void))(void (*)(void))SYS_ShowException; }\n"
)
file(
    CONFIGURE
    OUTPUT "${_xa_wrapper}"
    CONTENT
        "#include \"engine+sound+xa+xa.c\"\nvoid (*XaSyncCallback(void))(unsigned char, unsigned char*) { return (void (*)(unsigned char, unsigned char*))(void (*)(void))SND_XASetSyncResult; }\n"
)
set(_bof3_callback_targets "")
if(TARGET ${_bof3_native_classic_target})
    list(APPEND _bof3_callback_targets ${_bof3_native_classic_target})
endif()
if(TARGET native_game_widescreen)
    list(APPEND _bof3_callback_targets native_game_widescreen)
endif()
foreach(_native_target IN LISTS _bof3_callback_targets)
    set_property(
        SOURCE "${_boot_unit}" "${_xa_unit}"
        TARGET_DIRECTORY ${_native_target}
        PROPERTY HEADER_FILE_ONLY TRUE
    )
    target_sources(${_native_target} PRIVATE "${_boot_wrapper}" "${_xa_wrapper}")
endforeach()

# Older checkouts silently select the standalone SDK when they ignore the port's settings.
get_target_property(_native_links ${_bof3_native_game_target} LINK_LIBRARIES)
if(NOT BOF3_DECOMP_NATIVE_PSYQ_TARGET IN_LIST _native_links)
    message(FATAL_ERROR
        "Decomp at ${_bof3_decomp_resolved} did not select ${BOF3_DECOMP_NATIVE_PSYQ_TARGET}. "
        "Run 'git submodule update --init third_party/bof3-decomp' or update BOF3_DECOMP_DIR."
    )
endif()

# Decomp units have cross-TU prototype mismatches (e.g. Actor_RequestRoute) that GCC LTO flags.
foreach(_native_target IN ITEMS native_game native_game_classic_delta native_game_widescreen)
    if(TARGET ${_native_target})
        set_target_properties(
            ${_native_target}
            PROPERTIES
                INTERPROCEDURAL_OPTIMIZATION OFF
                INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF
                UNITY_BUILD OFF
        )
        if(ENHANCED_SHARED_GAME_MODULE)
            set_target_properties(${_native_target} PROPERTIES POSITION_INDEPENDENT_CODE ON)
        endif()
    endif()
endforeach()
set_target_properties(
    native_slots
    PROPERTIES
        INTERPROCEDURAL_OPTIMIZATION OFF
        INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF
        UNITY_BUILD OFF
)

if(MSVC)
    set(_port_game_c_args
        /J
        ${_native_game_opts}
        -DTARGET_PSX=0
        -DBOF3_PORT=1
        "/FI${_prelude}"
        "-I${_bof3_decomp_resolved}/src"
        "-I${_bof3_decomp_resolved}/include"
    )
else()
    set(_port_game_c_args
        -funsigned-char
        ${_native_game_opts}
        -DTARGET_PSX=0
        -DBOF3_PORT=1
        "SHELL:-include \"${_prelude}\""
        "SHELL:-isystem \"${_bof3_decomp_resolved}/src\""
        "SHELL:-isystem \"${_bof3_decomp_resolved}/include\""
    )
endif()

function(add_game_object_library target)
    cmake_parse_arguments(
        ARG
        "EXCLUDE_FROM_ALL;C_ONLY"
        ""
        "SOURCES;INCLUDE_DIRS;PUBLIC_INCLUDE_DIRS;EXTRA_COMPILE_OPTIONS"
        ${ARGN}
    )
    set(_obj_args OBJECT)
    if(ARG_EXCLUDE_FROM_ALL)
        list(APPEND _obj_args EXCLUDE_FROM_ALL)
    endif()
    add_library(${target} ${_obj_args} ${ARG_SOURCES})
    if(ARG_C_ONLY)
        set_target_properties(
            ${target}
            PROPERTIES
                C_STANDARD 17
                C_STANDARD_REQUIRED ON
                C_EXTENSIONS OFF
                UNITY_BUILD OFF
        )
    else()
        set_target_properties(
            ${target}
            PROPERTIES
                CXX_STANDARD 23
                CXX_STANDARD_REQUIRED ON
                CXX_EXTENSIONS OFF
                UNITY_BUILD OFF
        )
    endif()
    if(ARG_PUBLIC_INCLUDE_DIRS)
        target_include_directories(${target} PUBLIC ${ARG_PUBLIC_INCLUDE_DIRS})
    endif()
    if(ARG_INCLUDE_DIRS)
        target_include_directories(${target} PRIVATE ${ARG_INCLUDE_DIRS})
    endif()
    target_link_libraries(${target} PRIVATE bof3_psyq_compat)
    target_compile_options(${target} PRIVATE ${_port_game_c_args} ${ARG_EXTRA_COMPILE_OPTIONS})
    if(NOT ARG_C_ONLY)
        bof3_reuse_pch(bof3_game_port_pch ${target})
    endif()
endfunction()

bof3_add_pch_anchor(
    bof3_game_port_pch
    NO_WARNINGS
    LIBS bof3_psyq_compat
    COMPILE_OPTIONS ${_port_game_c_args}
)

add_game_object_library(
    bof3_data_tables
    SOURCES data_tables.cpp
    INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src/api"
)

if(ENHANCED_HAS_SDL AND BOF3_ENHANCED)
    add_game_object_library(
        bof3_title_menu
        SOURCES title/title_menu.cpp inventory_edit.cpp
        INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/api"
    )
    if(TARGET modding)
        target_sources(bof3_title_menu PRIVATE mod_records.cpp)
    endif()
endif()

if(BOF3_ENHANCED)
    set(_symbol_db_generator "${PROJECT_SOURCE_DIR}/tools/gen_symbol_db.py")
    set(_symbol_db_table "${CMAKE_CURRENT_BINARY_DIR}/generated/game/symbol_db_table.c")
    file(
        GLOB_RECURSE _symbol_db_inputs
        CONFIGURE_DEPENDS
        "${_bof3_decomp_resolved}/config/symbols/*.toml"
        "${_bof3_decomp_resolved}/include/*.h"
        "${_bof3_decomp_resolved}/src/*.c"
    )
    add_custom_command(
        OUTPUT "${_symbol_db_table}"
        COMMAND "${_catalog_python}" "${_symbol_db_generator}" --decomp "${_bof3_decomp_resolved}" --output "${_symbol_db_table}"
        DEPENDS "${_symbol_db_generator}" "${_bof3_decomp_resolved}/tools/harness/cparse.py" ${_symbol_db_inputs}
        COMMENT "Generating the raw symbol and type registry"
        VERBATIM
    )
    add_game_object_library(
        bof3_symbol_db_table
        C_ONLY
        SOURCES "${_symbol_db_table}"
        EXTRA_COMPILE_OPTIONS "-I${PROJECT_SOURCE_DIR}/src"
    )
    add_library(bof3_symbol_db STATIC symbol_db.cpp $<TARGET_OBJECTS:bof3_symbol_db_table>)
    target_sources(
        bof3_symbol_db
        PUBLIC
            FILE_SET HEADERS
            BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
            FILES symbol_db.h
    )
    target_link_libraries(bof3_symbol_db PRIVATE bof3_warnings)
    bof3_reuse_pch(bof3_game_pic_pch bof3_symbol_db)
endif()

add_game_object_library(
    bof3_game_cheats
    EXCLUDE_FROM_ALL
    SOURCES
        cheats/cheats.cpp
        cheats/rewards.cpp
        cheats/combat_scaling_system.cpp
        cheats/recovery_system.cpp
        cheats/encounter_spawn_system.cpp
        cheats/economy_loot_system.cpp
    INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src/api"
)

add_game_object_library(bof3_party_swap SOURCES qol/party_swap.cpp)
add_game_object_library(
    bof3_party_lineup_sync
    SOURCES party_lineup_sync.cpp
    PUBLIC_INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src"
    INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src"
)

add_game_object_library(
    bof3_party_editor
    SOURCES
        party_editor.cpp
        formulas/calc.cpp
        formulas/calc_rules.cpp
        formulas/calc_level.cpp
        formulas/calc_abilities.cpp
        formulas/game_canonical.cpp
        formulas/game_limits.cpp
    PUBLIC_INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src/game"
    INCLUDE_DIRS "${CMAKE_CURRENT_BINARY_DIR}/generated" "${PROJECT_SOURCE_DIR}/src/api"
)
target_sources(bof3_party_editor PRIVATE "${_mod_hook_header}")

if(ENHANCED_HAS_SDL AND BOF3_ENHANCED)
    add_game_object_library(
        bof3_dev_room
        SOURCES dev_room.cpp
        PUBLIC_INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src/game"
        INCLUDE_DIRS "${CMAKE_CURRENT_BINARY_DIR}/generated" "${PROJECT_SOURCE_DIR}/src/api" "${PROJECT_SOURCE_DIR}/src"
    )
endif()

if(ENHANCED_HAS_SDL)
    add_library(bof3_gameplay STATIC cheats/gameplay.cpp feedback/feedback_observer.cpp)
    add_game_object_library(
        bof3_feedback
        SOURCES
            feedback/feedback_queue.cpp
            feedback/feedback_battle.cpp
            feedback/feedback_field.cpp
            feedback/feedback_minigames.cpp
            feedback/feedback_ui.cpp
        INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src/api"
    )
    add_game_object_library(
        bof3_qol_hud
        SOURCES qol/hud.cpp
        INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src"
    )
    add_game_object_library(
        bof3_auto_battle
        SOURCES qol/auto_battle.cpp
        INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src"
    )
    add_game_object_library(
        bof3_qol_system
        SOURCES qol/qol_system.cpp
        INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src"
    )
    add_game_object_library(bof3_auto_sort SOURCES auto_sort.cpp)
    target_link_libraries(
        bof3_gameplay
        PUBLIC bof3_machine
        PRIVATE bof3_qol_hud bof3_auto_battle bof3_qol_system bof3_party_swap bof3_party_lineup_sync bof3_auto_sort bof3_feedback bof3_party_editor bof3_game_cheats bof3_warnings
    )
    bof3_reuse_pch(bof3_game_pic_pch bof3_gameplay)
endif()

if(BOF3_SIM)
    add_game_object_library(bof3_sim_glue SOURCES sim_save.cpp)

    add_library(bof3_game_sim STATIC sim_setup.cpp)
    target_sources(
        bof3_game_sim
        PUBLIC
            FILE_SET HEADERS
            BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
            FILES sim_setup.h
    )
    target_link_libraries(
        bof3_game_sim
        PUBLIC bof3_machine
        PRIVATE bof3_sim bof3_warnings
    )
    bof3_reuse_pch(bof3_game_pic_pch bof3_game_sim)
endif()

add_game_object_library(
    bof3_native_bindings
    SOURCES native_bindings.cpp field_runtime.cpp
    INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/api"
)

add_library(bof3_native_runtime OBJECT native_runtime.cpp)
target_link_libraries(
    bof3_native_runtime
    PRIVATE
        bof3_game
        native_slots
        bof3_warnings
)
if(TARGET modding)
    bof3_reuse_pch(bof3_game bof3_game_ui_skin bof3_native_runtime)
else()
    bof3_reuse_pch(bof3_game_pic_pch bof3_native_runtime)
endif()

# Archive the ~1,800 native decomp objects once instead of re-opening them on every consumer link.
set(_bof3_code_native_objects $<TARGET_OBJECTS:${_bof3_native_game_target}>)
if(TARGET native_game_classic_delta)
    set(_bof3_code_native_objects
        $<TARGET_OBJECTS:native_game>
        $<TARGET_OBJECTS:native_game_widescreen>
    )
endif()
add_library(
    bof3_code
    STATIC
    $<TARGET_OBJECTS:bof3_native_bindings>
    $<TARGET_OBJECTS:bof3_native_runtime>
    $<TARGET_OBJECTS:bof3_data_tables>
    ${_bof3_code_native_objects}
    $<TARGET_OBJECTS:native_slots>
)
set_target_properties(
    bof3_code
    PROPERTIES
        LINKER_LANGUAGE CXX
        INTERPROCEDURAL_OPTIMIZATION OFF
        INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF
        UNITY_BUILD OFF
)
if(ENHANCED_SHARED_GAME_MODULE)
    set_target_properties(bof3_code PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()
# The native objects call the Port_* hook bridge that bof3_game defines. Declaring the
# dependency for executables makes CMake place bof3_game after bof3_code, which GNU ld needs
# for static archives. The shared game module keeps linking bof3_game itself (PIC only).
if(TARGET bof3_game)
    target_link_libraries(
        bof3_code
        INTERFACE "$<$<STREQUAL:$<TARGET_PROPERTY:TYPE>,EXECUTABLE>:bof3_game>"
    )
endif()

add_library(bof3_code_enhanced INTERFACE)
target_link_libraries(bof3_code_enhanced INTERFACE bof3_code)

if(BOF3_CLASSIC)
    set(_bof3_classic_native_objects $<TARGET_OBJECTS:native_game>)
    if(TARGET native_game_classic_delta)
        set(_bof3_classic_native_objects
            $<TARGET_OBJECTS:native_game>
            $<TARGET_OBJECTS:native_game_classic_delta>
        )
    endif()
    add_library(
        bof3_code_classic
        STATIC
        $<TARGET_OBJECTS:bof3_native_bindings>
        $<TARGET_OBJECTS:bof3_native_runtime>
        $<TARGET_OBJECTS:bof3_data_tables>
        ${_bof3_classic_native_objects}
        $<TARGET_OBJECTS:native_slots>
    )
    set_target_properties(
        bof3_code_classic
        PROPERTIES
            LINKER_LANGUAGE CXX
            INTERPROCEDURAL_OPTIMIZATION OFF
            INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF
            UNITY_BUILD OFF
    )
    if(ENHANCED_SHARED_GAME_MODULE)
        set_target_properties(bof3_code_classic PROPERTIES POSITION_INDEPENDENT_CODE ON)
    endif()
endif()
