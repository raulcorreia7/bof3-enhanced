set(_machine_sources
    dynamic_module.cpp
    encounter_tier_overrides.cpp
    game_module_loader.cpp
    overlay_registry.cpp
    saves/save_store.cpp
)

set(_machine_headers
    ../../sdk/hooks/bof3_hook_abi.h
    ../../sdk/runtime/dev_room.h
    ../../sdk/runtime/feedback.h
    ../../sdk/runtime/game.h
    ../../sdk/runtime/game_module.h
    ../../sdk/runtime/i18n.h
    ../../sdk/runtime/mod_ui.h
    ../../sdk/runtime/module_abi.h
    dynamic_module.h
    ../../sdk/runtime/encounter_tier_overrides.h
    game_module_loader.h
    ../../sdk/runtime/gameplay.h
    ../../sdk/runtime/sim_setup_iface.h
    ../../sdk/runtime/images.h
    ../../sdk/runtime/overlay_registry.h
    ../../sdk/runtime/save_codec.h
    saves/save_store.h
    ../../sdk/runtime/text_output.h
    ../../sdk/runtime/ui_skin.h
)

if(ENHANCED_HAS_SDL OR ENHANCED_BUILD_GAME)
    list(APPEND _machine_sources machine.cpp)
    list(APPEND _machine_headers machine.h)
endif()

bof3_add_library(
    machine
    SOURCES ${_machine_sources}
    HEADERS ${_machine_headers}
    PUBLIC_LIBS psx core scaling
    PUBLIC_INCLUDES "${PROJECT_SOURCE_DIR}/src/sdk"
)
bof3_enable_stl_pch(machine)
bof3_reuse_pch(machine platform)
bof3_reuse_pch(stl_pch rewind)
foreach(_verify_target IN ITEMS core platform build_info rewind machine)
    if(TARGET ${_verify_target})
        set_target_properties(${_verify_target} PROPERTIES VERIFY_INTERFACE_HEADER_SETS ON)
    endif()
endforeach()

if(BOF3_SIM)
    bof3_add_library(
        sim
        SOURCES sim_setup.cpp
        HEADERS sim_setup.h
        PUBLIC_LIBS machine
        PRIVATE_LIBS tomlpp
    )
    bof3_reuse_pch(machine sim)
endif()
