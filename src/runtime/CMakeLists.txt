set(_machine_sources
    dynamic_module.cpp
    encounter_tier_overrides.cpp
    game_module_loader.cpp
    overlay_registry.cpp
    saves/save_store.cpp
)

set(_machine_headers
    ../api/hooks/bof3_hook_abi.h
    ../api/runtime/dev_room.h
    ../api/runtime/feedback.h
    ../api/runtime/game.h
    ../api/runtime/game_module.h
    ../api/runtime/module_abi.h
    dynamic_module.h
    ../api/runtime/encounter_tier_overrides.h
    game_module_loader.h
    ../api/runtime/gameplay.h
    ../api/runtime/sim_setup_iface.h
    ../api/runtime/images.h
    ../api/runtime/overlay_registry.h
    ../api/runtime/save_codec.h
    saves/save_store.h
    ../api/runtime/text_output.h
    ../api/runtime/ui_skin.h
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
    PUBLIC_INCLUDES "${PROJECT_SOURCE_DIR}/src/api"
)
bof3_enable_stl_pch(machine)
bof3_reuse_pch(machine platform)
bof3_reuse_pch(stl_pch rewind)
foreach(_verify_target IN ITEMS core platform build_info rewind machine)
    if(TARGET ${_verify_target})
        set_target_properties(${_verify_target} PROPERTIES VERIFY_INTERFACE_HEADER_SETS ON)
    endif()
endforeach()

if(ENHANCED_HAS_SDL)
    bof3_add_library(
        digest_log
        SOURCES diagnostics/digest_log.cpp
        HEADERS diagnostics/digest_log.h
        PUBLIC_LIBS video_sdl host_io psx core
    )
    bof3_reuse_pch(stl_pch digest_log)
endif()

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
