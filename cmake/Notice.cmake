# Third-party license notice generation for the engine and loadable game module.

set(_generated_notice "${CMAKE_CURRENT_BINARY_DIR}/NOTICE")
set(_generated_game_notice "${CMAKE_CURRENT_BINARY_DIR}/NOTICE-game")
set(_notice_args --psyz "${BOF3_PSYZ_DIR}")
if(NOT ENHANCED_HAS_SDL)
    list(APPEND _notice_args --no-sdl)
elseif(EXISTS "${_bof3_sdl_dir}/LICENSE.txt")
    list(APPEND _notice_args --sdl "${_bof3_sdl_dir}")
endif()
# Separate engine and game-module notices so each binary's third-party terms stay clear.
set(_notice_engine_deps
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/notices.py"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/vendor.toml"
    "${BOF3_PSYZ_DIR}/LICENSE"
    "${BOF3_PSYZ_DIR}/decomp/LICENSE"
    "${BOF3_PSYZ_DIR}/psyz/src/psyz/LICENSE"
    "${BOF3_PSYZ_DIR}/psyz/src/platform/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/tomlplusplus/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/minicoro/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lz4/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/pl_mpeg/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libzip/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/physfs/LICENSE.txt"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/picosha2/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/luau/LICENSE.txt"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/luau/lua_LICENSE.txt"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/doctest/LICENSE.txt"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fonts/OFL-1.1.txt"
)
if(ENHANCED_HAS_SDL)
    list(
        APPEND
        _notice_engine_deps
        "${_bof3_sdl_dir}/LICENSE.txt"
        "${_bof3_sdl_dir}/src/hidapi/LICENSE.txt"
        "${_bof3_sdl_dir}/src/hidapi/LICENSE-bsd.txt"
        "${_bof3_sdl_dir}/src/hidapi/LICENSE-gpl3.txt"
        "${_bof3_sdl_dir}/src/hidapi/LICENSE-orig.txt"
        "${_bof3_sdl_dir}/src/video/yuv2rgb/LICENSE"
    )
endif()
set(_notice_game_deps
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/notices.py"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/vendor.toml"
    "${_bof3_decomp_resolved}/LICENSE"
    "${_bof3_decomp_resolved}/NOTICE"
)
add_custom_command(
    OUTPUT "${_generated_notice}"
    COMMAND
        "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/notices.py"
        --repo "${CMAKE_CURRENT_SOURCE_DIR}"
        --decomp "${_bof3_decomp_resolved}"
        --scope engine
        ${_notice_args}
        --output "${_generated_notice}"
    DEPENDS ${_notice_engine_deps}
    COMMENT "Generating engine NOTICE"
    VERBATIM
)
add_custom_command(
    OUTPUT "${_generated_game_notice}"
    COMMAND
        "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/notices.py"
        --repo "${CMAKE_CURRENT_SOURCE_DIR}"
        --decomp "${_bof3_decomp_resolved}"
        --scope game
        --output "${_generated_game_notice}"
    DEPENDS ${_notice_game_deps}
    COMMENT "Generating game-module NOTICE"
    VERBATIM
)
add_custom_target(
    bof3_notice ALL
    DEPENDS "${_generated_notice}" "${_generated_game_notice}"
)
