set(_machine_sources
    game_module_loader.cpp
    overlay_registry.cpp
    saves/save_store.cpp
)

set(_machine_headers
    ../api/hooks/bof3_hook_abi.h
    ../api/runtime/feedback.h
    ../api/runtime/game.h
    ../api/runtime/game_module.h
    game_module_loader.h
    ../api/runtime/gameplay.h
    ../api/runtime/scaling_constants.h
    ../api/runtime/scaling_system.h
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
    bof3_scaling_math
    SOURCES scaling_math.cpp
    HEADERS ../api/runtime/scaling_math.h
    PUBLIC_INCLUDES "${PROJECT_SOURCE_DIR}/src/api"
)
target_compile_features(bof3_scaling_math PUBLIC cxx_std_23)
if(ENHANCED_SHARED_GAME_MODULE)
    set_target_properties(bof3_scaling_math PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

bof3_add_library(
    bof3_machine
    SOURCES ${_machine_sources}
    HEADERS ${_machine_headers}
    PUBLIC_LIBS bof3_psx bof3_core bof3_scaling_math
    PUBLIC_INCLUDES "${PROJECT_SOURCE_DIR}/src/api"
    SYSTEM_PRIVATE_INCLUDES "${PROJECT_SOURCE_DIR}/third_party/picosha2"
)
bof3_enable_stl_pch(bof3_machine)
bof3_reuse_pch(bof3_machine bof3_platform)
bof3_reuse_pch(bof3_stl_pch bof3_rewind)

if(ENHANCED_HAS_SDL)
    bof3_add_library(
        bof3_digest_log
        SOURCES diagnostics/digest_log.cpp
        HEADERS diagnostics/digest_log.h
        PUBLIC_LIBS bof3_video_sdl bof3_host_io bof3_psx bof3_core
    )
    bof3_reuse_pch(bof3_stl_pch bof3_digest_log)
endif()

if(BOF3_SIM)
    bof3_add_library(
        bof3_sim
        SOURCES sim_setup.cpp
        PUBLIC_LIBS bof3_machine
        PRIVATE_LIBS bof3_toml
    )
    bof3_reuse_pch(bof3_machine bof3_sim)
endif()
