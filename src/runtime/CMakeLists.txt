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

add_library(bof3_scaling_math STATIC scaling_math.cpp)
target_sources(
    bof3_scaling_math
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES ../api/runtime/scaling_math.h
)
target_include_directories(bof3_scaling_math PUBLIC "${PROJECT_SOURCE_DIR}/src/api")
target_link_libraries(bof3_scaling_math PRIVATE bof3_warnings)
target_compile_features(bof3_scaling_math PUBLIC cxx_std_23)
if(ENHANCED_SHARED_GAME_MODULE)
    set_target_properties(bof3_scaling_math PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

add_library(bof3_machine STATIC ${_machine_sources})
target_sources(
    bof3_machine
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES ${_machine_headers}
)
target_link_libraries(
    bof3_machine
    PUBLIC bof3_psx bof3_core bof3_scaling_math
    PRIVATE bof3_warnings
)
target_include_directories(bof3_machine PUBLIC "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/api")
target_include_directories(bof3_machine SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party/picosha2")
bof3_enable_stl_pch(bof3_machine)
bof3_reuse_pch(bof3_machine bof3_platform)
bof3_reuse_pch(bof3_stl_pch bof3_rewind)

if(ENHANCED_HAS_SDL)
    add_library(bof3_digest_log STATIC diagnostics/digest_log.cpp)
    target_sources(
        bof3_digest_log
        PUBLIC
            FILE_SET HEADERS
            BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
            FILES diagnostics/digest_log.h
    )
    target_link_libraries(
        bof3_digest_log
        PUBLIC bof3_video_sdl bof3_host_io bof3_psx bof3_core
        PRIVATE bof3_warnings
    )
    bof3_reuse_pch(bof3_stl_pch bof3_digest_log)
endif()

if(BOF3_SIM)
    add_library(bof3_sim STATIC sim_setup.cpp)
    target_link_libraries(
        bof3_sim
        PUBLIC bof3_machine
        PRIVATE bof3_toml bof3_warnings
    )
    bof3_reuse_pch(bof3_machine bof3_sim)
endif()
