# Breath of Fire III game layer: descriptor, EMI loader, and decomp native target integration.
if(ENHANCED_SHARED_GAME_MODULE)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

bof3_add_library(
    bof3_game_save
    SOURCES save_codec.cpp
    HEADERS save_codec.h
    PUBLIC_LIBS machine
    PRIVATE_LIBS tomlpp
)

if(ENHANCED_HAS_SDL OR ENHANCED_BUILD_GAME)
    bof3_add_library(
        bof3_game
        SOURCES
            emi.cpp emi_archive.cpp extended_state.cpp field_animation.cpp field_assets.cpp
            field_setup.cpp runtime_lifecycle.cpp
            text/text_aliases.cpp text/text_codec.cpp text/text_export.cpp
            text/text_inventory.cpp text/text_provider.cpp text/text_table.cpp
        HEADERS
            descriptor.h emi.h extended_state.h field_assets.h runtime_lifecycle.h native_runtime.h
            text/text_aliases.h text/text_codec.h text/text_export.h
            text/text_inventory.h text/text_provider.h text/text_table.h
        PUBLIC_LIBS machine
    )
    bof3_enable_stl_pch(bof3_game)
    bof3_add_pch_anchor(bof3_game_pic_pch)
    bof3_reuse_pch(bof3_game_pic_pch bof3_game_save)

    set(BOF3_CONTENT_DIR "" CACHE PATH "Path to a bof3-content checkout")
    if(BOF3_CONTENT_DIR)
        block()
            set(BUILD_TESTING OFF)
            set(ENHANCED_CONTENT_DATA OFF)
            add_subdirectory("${BOF3_CONTENT_DIR}" content SYSTEM EXCLUDE_FROM_ALL)
        endblock()
        target_link_libraries(bof3_game PRIVATE content::retail)
        target_compile_definitions(bof3_game PRIVATE PORT_HAS_EMI_CODEC=1)
        if(MSVC)
            set_source_files_properties(emi_archive.cpp PROPERTIES COMPILE_OPTIONS "/EHsc;/U_HAS_EXCEPTIONS")
        else()
            set_source_files_properties(emi_archive.cpp PROPERTIES COMPILE_OPTIONS -fexceptions)
        endif()
    endif()
endif()

if(ENHANCED_HAS_SDL)
    bof3_add_library(
        bof3_game_ui_skin
        SOURCES ui_skin.cpp
        HEADERS ui_skin.h
        PUBLIC_LIBS machine
        PRIVATE_LIBS bof3_game
    )
    if(NOT TARGET modding)
        bof3_reuse_pch(bof3_game_pic_pch bof3_game_ui_skin)
    endif()
endif()

if(NOT ENHANCED_BUILD_GAME)
    return()
endif()

set(_prelude "${CMAKE_CURRENT_SOURCE_DIR}/port.h")
set(_native_opts "")
if(NOT MSVC)
    set(_native_opts -fwrapv)
endif()
set(BOF3_DECOMP_NATIVE_PSYQ_TARGET "psyq_compat" CACHE STRING "" FORCE)
set(BOF3_DECOMP_NATIVE_PRELUDE "${_prelude}" CACHE FILEPATH "" FORCE)
set(BOF3_DECOMP_NATIVE_COMPILE_DEFS "BOF3_PORT=1" CACHE STRING "" FORCE)
set(BOF3_DECOMP_NATIVE_COMPILE_OPTIONS "${_native_opts}" CACHE STRING "" FORCE)
set(BOF3_DECOMP_NATIVE_WIDESCREEN ON CACHE BOOL "" FORCE)

set(ENHANCED_DECOMP_PYTHON "" CACHE FILEPATH "Python interpreter with PyYAML for bof3-decomp")
if(NOT ENHANCED_DECOMP_PYTHON)
    find_program(_sys_py3 NAMES python3 PATHS /usr/bin /usr/local/bin NO_DEFAULT_PATH)
    foreach(_py IN ITEMS "${Python3_EXECUTABLE}" "${_sys_py3}")
        if(_py)
            execute_process(COMMAND "${_py}" -c "import yaml" RESULT_VARIABLE _yr OUTPUT_QUIET ERROR_QUIET)
            if(_yr EQUAL 0)
                set(ENHANCED_DECOMP_PYTHON "${_py}" CACHE FILEPATH "Python interpreter with PyYAML for bof3-decomp" FORCE)
                break()
            endif()
        endif()
    endforeach()
endif()
set(_catalog_py "${ENHANCED_DECOMP_PYTHON}")
if(NOT _catalog_py)
    set(_catalog_py "${Python3_EXECUTABLE}")
endif()

target_sources(bof3_game PRIVATE game.cpp hooks/hook_camera.cpp hooks/hook_port_bridge.cpp hooks/hook_registry.cpp)
set(_hook_table "${_bof3_decomp_resolved}/config/hooks.toml")
set(_hook_hdr "${CMAKE_CURRENT_BINARY_DIR}/generated/game/mod_hook_table.h")
if(EXISTS "${_hook_table}")
    add_custom_command(OUTPUT "${_hook_hdr}"
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/gen_hook_table.py" "${_hook_table}" "${_hook_hdr}"
        DEPENDS "${PROJECT_SOURCE_DIR}/tools/gen_hook_table.py" "${_hook_table}"
        COMMENT "Generating mod hook descriptor table" VERBATIM)
elseif(BOF3_ENHANCED)
    message(FATAL_ERROR "Enhanced build requires ${_hook_table} (point BOF3_DECOMP_DIR at decomp enhanced)")
else()
    add_custom_command(OUTPUT "${_hook_hdr}"
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/gen_hook_table.py" --empty "${_hook_hdr}"
        DEPENDS "${PROJECT_SOURCE_DIR}/tools/gen_hook_table.py"
        COMMENT "Generating empty mod hook descriptor table" VERBATIM)
endif()
target_sources(bof3_game PRIVATE mod_dispatch.cpp "${_hook_hdr}")
target_include_directories(bof3_game PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
if(TARGET modding)
    target_sources(bof3_game PRIVATE mod_host_adapter.cpp)
    target_compile_definitions(bof3_game PUBLIC GAME_SCRIPT_BRIDGE=1)
endif()
if(EXISTS "${_bof3_decomp_resolved}/include/hooks/text.h")
    target_sources(bof3_game PRIVATE text/text_runtime.cpp text/text_service.cpp)
    set_source_files_properties(hooks/hook_camera.cpp hooks/hook_port_bridge.cpp hooks/hook_registry.cpp
        text/text_runtime.cpp text/text_service.cpp
        PROPERTIES INCLUDE_DIRECTORIES "${PROJECT_SOURCE_DIR}/src;${_bof3_decomp_resolved}/include")
else()
    target_sources(bof3_game PRIVATE text/text_service_stub.cpp)
endif()

set(_disc_catalog "${CMAKE_CURRENT_BINARY_DIR}/generated/game/disc_catalog.h")
add_custom_command(OUTPUT "${_disc_catalog}"
    COMMAND "${_catalog_py}" "${PROJECT_SOURCE_DIR}/tools/disc_catalog.py"
        --manifest "${_bof3_decomp_resolved}/config/disc.toml" --output "${_disc_catalog}"
    DEPENDS "${PROJECT_SOURCE_DIR}/tools/disc_catalog.py" "${_bof3_decomp_resolved}/config/disc.toml"
    COMMENT "Generating NTSC-U disc catalog" VERBATIM)
target_sources(bof3_game PUBLIC FILE_SET HEADERS BASE_DIRS "${CMAKE_CURRENT_BINARY_DIR}/generated" FILES "${_disc_catalog}")

if(NOT DEFINED BOF3_DECOMP_NATIVE_CACHE AND DEFINED ENV{BOF3_DECOMP_NATIVE_CACHE} AND NOT "$ENV{BOF3_DECOMP_NATIVE_CACHE}" STREQUAL "")
    set(BOF3_DECOMP_NATIVE_CACHE "$ENV{BOF3_DECOMP_NATIVE_CACHE}" CACHE PATH "Cache dir for native.py emit output")
else()
    set(BOF3_DECOMP_NATIVE_CACHE "${PROJECT_SOURCE_DIR}/build/.cache/native-emit" CACHE PATH "Cache dir for native.py emit output")
endif()
set(BOF3_DECOMP_GENERATOR_PYTHON "${ENHANCED_DECOMP_PYTHON}" CACHE FILEPATH "" FORCE)
# Bundle decomp TUs into per-domain archives now that native_preamble.h and area030 prototypes are aligned.
set(BOF3_DECOMP_NATIVE_BUNDLE "ARCHIVE" CACHE STRING "" FORCE)

set(_override_sources
    "emi+etc+game+00/engine+area+map+area_setup_script.c"
    "emi+etc+game+00/engine+state+mode+game_frame.c"
    "emi+etc+game+00/engine+ui+text+ui_list_draw.c"
    "emi+etc+shop+00/overlays+menu+shop+00+shop_panels.c"
    "emi+battle+batl_end+00/overlays+battle+batl_end+00+battle_levelup.c"
    "emi+etc+game+00/engine+area+map+area_walk.c"
    "exe+slus_004_22/engine+sys+boot+boot.c"
    "exe+slus_004_22/engine+sound+xa+xa.c")
set(BOF3_DECOMP_NATIVE_UNBUNDLED_SOURCES "${_override_sources}" CACHE STRING "" FORCE)
set(BOF3_DECOMP_NATIVE_WIDESCREEN_EXTRA_SOURCES "${_override_sources}" CACHE STRING "" FORCE)
set(BOF3_DECOMP_NATIVE_WIDESCREEN_SPLIT ON CACHE BOOL "" FORCE)
add_subdirectory("${_bof3_decomp_resolved}" "${CMAKE_CURRENT_BINARY_DIR}/decomp" EXCLUDE_FROM_ALL)

set(_native_target native_game)
if(TARGET native_game_widescreen)
    set(_native_target native_game_widescreen)
elseif(NOT TARGET native_game)
    message(FATAL_ERROR "Decomp did not define native_game or native_game_widescreen")
endif()
if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    foreach(_nt IN ITEMS native_game native_game_widescreen)
        if(TARGET ${_nt})
            target_compile_options(${_nt} PRIVATE -Wno-error=array-bounds)
        endif()
    endforeach()
endif()

set(_nat_dir "${CMAKE_CURRENT_BINARY_DIR}/decomp/native")
set_property(SOURCE "${_nat_dir}/emi+etc+game+00/engine+area+map+area_setup_script.c"
    TARGET_DIRECTORY ${_native_target} APPEND PROPERTY COMPILE_DEFINITIONS Area_RunSetupStream=RunContiguousSetup)
set_property(SOURCE "${_nat_dir}/emi+etc+game+00/engine+state+mode+game_frame.c"
    TARGET_DIRECTORY ${_native_target} APPEND PROPERTY COMPILE_DEFINITIONS UI_PanelUpdateTasks=UpdatePanelTasks)
set_property(SOURCE
    "${_nat_dir}/emi+etc+game+00/engine+ui+text+ui_list_draw.c"
    "${_nat_dir}/emi+etc+shop+00/overlays+menu+shop+00+shop_panels.c"
    "${_nat_dir}/emi+battle+batl_end+00/overlays+battle+batl_end+00+battle_levelup.c"
    TARGET_DIRECTORY ${_native_target} APPEND PROPERTY COMPILE_DEFINITIONS Item_GetRecord=ItemLabelRecord UI_TextDraw=DrawItemLabel)
set_property(SOURCE "${_nat_dir}/emi+etc+game+00/engine+area+map+area_walk.c"
    TARGET_DIRECTORY ${_native_target} APPEND PROPERTY COMPILE_DEFINITIONS
    Area_RunWalk=RetailAreaRunWalk Area_SetWalkVelocity=RetailAreaSetWalkVelocity)

set(_exe_dir "${_nat_dir}/exe+slus_004_22")
set(_cb_sources "${CMAKE_CURRENT_SOURCE_DIR}/port_boot_callbacks.c" "${CMAKE_CURRENT_SOURCE_DIR}/port_xa_callbacks.c")
set_source_files_properties(${_cb_sources} TARGET_DIRECTORY ${_native_target}
    PROPERTIES INCLUDE_DIRECTORIES "${_exe_dir}")
set_property(SOURCE "${_exe_dir}/engine+sys+boot+boot.c" "${_exe_dir}/engine+sound+xa+xa.c"
    TARGET_DIRECTORY ${_native_target} PROPERTY HEADER_FILE_ONLY TRUE)
target_sources(${_native_target} PRIVATE ${_cb_sources})

get_target_property(_native_links ${_native_target} LINK_LIBRARIES)
if(NOT BOF3_DECOMP_NATIVE_PSYQ_TARGET IN_LIST _native_links)
    message(FATAL_ERROR "Decomp at ${_bof3_decomp_resolved} did not select ${BOF3_DECOMP_NATIVE_PSYQ_TARGET}.")
endif()
foreach(_nt IN ITEMS native_game native_game_classic_delta native_game_widescreen native_slots)
    if(TARGET ${_nt})
        set_target_properties(${_nt} PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF UNITY_BUILD OFF)
        if(ENHANCED_SHARED_GAME_MODULE AND NOT _nt STREQUAL "native_slots")
            set_target_properties(${_nt} PROPERTIES POSITION_INDEPENDENT_CODE ON)
        endif()
    endif()
endforeach()

if(MSVC)
    set(_port_c_args /J ${_native_opts} -DTARGET_PSX=0 -DBOF3_PORT=1 "/FI${_prelude}" "-I${_bof3_decomp_resolved}/src" "-I${_bof3_decomp_resolved}/include"
        $<$<COMPILE_LANGUAGE:CXX>:/EHs-c-> $<$<COMPILE_LANGUAGE:CXX>:/GR->)
else()
    set(_port_c_args -funsigned-char ${_native_opts} -DTARGET_PSX=0 -DBOF3_PORT=1 "SHELL:-include \"${_prelude}\""
        "SHELL:-isystem \"${_bof3_decomp_resolved}/src\"" "SHELL:-isystem \"${_bof3_decomp_resolved}/include\""
        $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions> $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>)
endif()

function(add_game_object_library target)
    cmake_parse_arguments(ARG "EXCLUDE_FROM_ALL;C_ONLY" "" "SOURCES;INCLUDE_DIRS;PUBLIC_INCLUDE_DIRS;EXTRA_COMPILE_OPTIONS" ${ARGN})
    set(_kind OBJECT)
    if(ARG_EXCLUDE_FROM_ALL)
        list(APPEND _kind EXCLUDE_FROM_ALL)
    endif()
    add_library(${target} ${_kind} ${ARG_SOURCES})
    if(ARG_C_ONLY)
        set_target_properties(${target} PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF UNITY_BUILD OFF)
    else()
        set_target_properties(${target} PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF UNITY_BUILD OFF)
    endif()
    if(ARG_PUBLIC_INCLUDE_DIRS)
        target_include_directories(${target} PUBLIC ${ARG_PUBLIC_INCLUDE_DIRS})
    endif()
    if(ARG_INCLUDE_DIRS)
        target_include_directories(${target} PRIVATE ${ARG_INCLUDE_DIRS})
    endif()
    target_link_libraries(${target} PRIVATE psyq_compat)
    target_compile_options(${target} PRIVATE ${_port_c_args} ${ARG_EXTRA_COMPILE_OPTIONS})
    if(NOT ARG_C_ONLY)
        bof3_reuse_pch(bof3_game_port_pch ${target})
    endif()
endfunction()

bof3_add_pch_anchor(bof3_game_port_pch NO_WARNINGS LIBS psyq_compat COMPILE_OPTIONS ${_port_c_args})
add_game_object_library(bof3_data_tables SOURCES data_tables.cpp INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src/api")
if(ENHANCED_HAS_SDL AND BOF3_ENHANCED)
    add_game_object_library(bof3_title_menu SOURCES title/title_menu.cpp inventory_edit.cpp
        INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/api")
    if(TARGET modding)
        target_sources(bof3_title_menu PRIVATE mod_records.cpp)
    endif()
endif()
if(BOF3_ENHANCED)
    set(_sym_tbl "${CMAKE_CURRENT_BINARY_DIR}/generated/game/symbol_db_table.c")
    file(GLOB_RECURSE _sym_in CONFIGURE_DEPENDS
        "${_bof3_decomp_resolved}/config/symbols/*.toml" "${_bof3_decomp_resolved}/include/*.h" "${_bof3_decomp_resolved}/src/*.c")
    add_custom_command(OUTPUT "${_sym_tbl}"
        COMMAND "${_catalog_py}" "${PROJECT_SOURCE_DIR}/tools/gen_symbol_db.py" --decomp "${_bof3_decomp_resolved}" --output "${_sym_tbl}"
        DEPENDS "${PROJECT_SOURCE_DIR}/tools/gen_symbol_db.py" "${_bof3_decomp_resolved}/tools/harness/cparse.py" ${_sym_in}
        COMMENT "Generating symbol and type registry" VERBATIM)
    add_game_object_library(bof3_symbol_db_table C_ONLY SOURCES "${_sym_tbl}" EXTRA_COMPILE_OPTIONS "-I${PROJECT_SOURCE_DIR}/src")
    add_library(bof3_symbol_db STATIC symbol_db.cpp $<TARGET_OBJECTS:bof3_symbol_db_table>)
    target_sources(bof3_symbol_db PUBLIC FILE_SET HEADERS BASE_DIRS "${PROJECT_SOURCE_DIR}/src" FILES symbol_db.h)
    target_link_libraries(bof3_symbol_db PRIVATE project_warnings)
    bof3_reuse_pch(bof3_game_pic_pch bof3_symbol_db)
endif()

add_game_object_library(bof3_game_cheats EXCLUDE_FROM_ALL
    SOURCES cheats/cheats.cpp cheats/rewards.cpp cheats/combat_scaling_system.cpp
        cheats/recovery_system.cpp cheats/encounter_spawn_system.cpp cheats/economy_loot_system.cpp
    INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src/api")
add_game_object_library(bof3_party_swap SOURCES qol/party_swap.cpp)
add_game_object_library(bof3_party_lineup_sync SOURCES party_lineup_sync.cpp
    PUBLIC_INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src" INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src")
add_game_object_library(bof3_party_editor
    SOURCES party_editor.cpp formulas/calc.cpp formulas/calc_rules.cpp formulas/calc_level.cpp
        formulas/calc_abilities.cpp formulas/game_canonical.cpp formulas/game_limits.cpp
    PUBLIC_INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src/game"
    INCLUDE_DIRS "${CMAKE_CURRENT_BINARY_DIR}/generated" "${PROJECT_SOURCE_DIR}/src/api")
target_sources(bof3_party_editor PRIVATE "${_hook_hdr}")
if(ENHANCED_HAS_SDL AND BOF3_ENHANCED)
    add_game_object_library(bof3_dev_room SOURCES dev_room.cpp
        PUBLIC_INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src/game"
        INCLUDE_DIRS "${CMAKE_CURRENT_BINARY_DIR}/generated" "${PROJECT_SOURCE_DIR}/src/api" "${PROJECT_SOURCE_DIR}/src")
endif()
if(ENHANCED_HAS_SDL)
    add_library(bof3_gameplay STATIC cheats/gameplay.cpp feedback/feedback_observer.cpp)
    add_game_object_library(bof3_feedback INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src/api"
        SOURCES feedback/feedback_queue.cpp feedback/feedback_battle.cpp feedback/feedback_field.cpp
            feedback/feedback_minigames.cpp feedback/feedback_ui.cpp)
    add_game_object_library(bof3_qol_hud SOURCES qol/hud.cpp INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src")
    add_game_object_library(bof3_auto_battle SOURCES qol/auto_battle.cpp INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src")
    add_game_object_library(bof3_qol_system SOURCES qol/qol_system.cpp INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src")
    add_game_object_library(bof3_auto_sort SOURCES auto_sort.cpp)
    target_link_libraries(bof3_gameplay PUBLIC machine PRIVATE bof3_qol_hud bof3_auto_battle
        bof3_qol_system bof3_party_swap bof3_party_lineup_sync bof3_auto_sort bof3_feedback
        bof3_party_editor bof3_game_cheats project_warnings)
    bof3_reuse_pch(bof3_game_pic_pch bof3_gameplay)
endif()
if(BOF3_SIM)
    add_game_object_library(bof3_sim_glue SOURCES sim_save.cpp)
    add_library(bof3_game_sim STATIC sim_setup.cpp)
    target_sources(bof3_game_sim PUBLIC FILE_SET HEADERS BASE_DIRS "${PROJECT_SOURCE_DIR}/src" FILES sim_setup.h)
    target_link_libraries(bof3_game_sim PUBLIC machine PRIVATE sim project_warnings)
    bof3_reuse_pch(bof3_game_pic_pch bof3_game_sim)
endif()

add_game_object_library(bof3_native_bindings
    SOURCES native_bindings.cpp field_runtime.cpp emi_fast_load.cpp
    INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/api")
add_library(bof3_native_runtime OBJECT native_runtime.cpp)
target_link_libraries(bof3_native_runtime PRIVATE bof3_game native_slots project_warnings)
if(TARGET modding)
    bof3_reuse_pch(bof3_game bof3_game_ui_skin bof3_native_runtime)
else()
    bof3_reuse_pch(bof3_game_pic_pch bof3_native_runtime)
endif()

set(_code_native_objs $<TARGET_OBJECTS:${_native_target}>)
if(TARGET native_game_classic_delta)
    set(_code_native_objs $<TARGET_OBJECTS:native_game> $<TARGET_OBJECTS:native_game_widescreen>)
endif()
add_library(bof3_code STATIC $<TARGET_OBJECTS:bof3_native_bindings> $<TARGET_OBJECTS:bof3_native_runtime>
    $<TARGET_OBJECTS:bof3_data_tables> ${_code_native_objs} $<TARGET_OBJECTS:native_slots>)
set_target_properties(bof3_code PROPERTIES LINKER_LANGUAGE CXX INTERPROCEDURAL_OPTIMIZATION OFF
    INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF UNITY_BUILD OFF)
if(ENHANCED_SHARED_GAME_MODULE)
    set_target_properties(bof3_code PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()
if(TARGET bof3_game)
    target_link_libraries(bof3_code INTERFACE "$<$<STREQUAL:$<TARGET_PROPERTY:TYPE>,EXECUTABLE>:bof3_game>")
endif()
add_library(bof3_code_enhanced INTERFACE)
target_link_libraries(bof3_code_enhanced INTERFACE bof3_code)

function(bof3_define_shared_game_module)
    cmake_parse_arguments(ARG "" "ENGINE" "" ${ARGN})
    add_library(bof3_game_module SHARED "${PROJECT_SOURCE_DIR}/src/game/module_entry.cpp"
        "${PROJECT_SOURCE_DIR}/src/game/qol/desert_directions.cpp" "${PROJECT_SOURCE_DIR}/src/game/title/enhanced.cpp")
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
    bof3_configure_shared_game_module(bof3_game_module ENGINE "${ARG_ENGINE}")
endfunction()
