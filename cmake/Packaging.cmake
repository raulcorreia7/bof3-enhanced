# Third-party license notice generation, install rules, and CPack packaging.

set(_generated_notice "${CMAKE_CURRENT_BINARY_DIR}/NOTICE")
set(_generated_game_notice "${CMAKE_CURRENT_BINARY_DIR}/NOTICE-game")
set(_notice_args --psyz "${BOF3_PSYZ_DIR}")
set(_notice_engine_deps
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/notices.py" "${CMAKE_CURRENT_SOURCE_DIR}/third_party/vendor.toml"
    "${BOF3_PSYZ_DIR}/LICENSE" "${BOF3_PSYZ_DIR}/decomp/LICENSE"
    "${BOF3_PSYZ_DIR}/psyz/src/psyz/LICENSE" "${BOF3_PSYZ_DIR}/psyz/src/platform/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/tomlplusplus/LICENSE" "${CMAKE_CURRENT_SOURCE_DIR}/third_party/minicoro/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lz4/LICENSE" "${CMAKE_CURRENT_SOURCE_DIR}/third_party/pl_mpeg/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libzip/LICENSE" "${CMAKE_CURRENT_SOURCE_DIR}/third_party/physfs/LICENSE.txt"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/luau/LICENSE.txt" "${CMAKE_CURRENT_SOURCE_DIR}/third_party/luau/lua_LICENSE.txt"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/doctest/LICENSE.txt" "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/unordered_dense/LICENSE" "${CMAKE_CURRENT_SOURCE_DIR}/third_party/yyjson/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/mimalloc/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/wuffs/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fonts/OFL-1.1.txt")
if(NOT ENHANCED_HAS_SDL)
    list(APPEND _notice_args --no-sdl)
elseif(EXISTS "${_bof3_sdl_dir}/LICENSE.txt")
    list(APPEND _notice_args --sdl "${_bof3_sdl_dir}")
    list(APPEND _notice_engine_deps "${_bof3_sdl_dir}/LICENSE.txt" "${_bof3_sdl_dir}/src/hidapi/LICENSE.txt"
        "${_bof3_sdl_dir}/src/hidapi/LICENSE-bsd.txt" "${_bof3_sdl_dir}/src/hidapi/LICENSE-gpl3.txt"
        "${_bof3_sdl_dir}/src/hidapi/LICENSE-orig.txt" "${_bof3_sdl_dir}/src/video/yuv2rgb/LICENSE")
endif()
add_custom_command(OUTPUT "${_generated_notice}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/notices.py"
        --repo "${CMAKE_CURRENT_SOURCE_DIR}" --decomp "${_bof3_decomp_resolved}"
        --scope engine ${_notice_args} --output "${_generated_notice}"
    DEPENDS ${_notice_engine_deps} COMMENT "Generating engine NOTICE" VERBATIM)
add_custom_command(OUTPUT "${_generated_game_notice}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/notices.py"
        --repo "${CMAKE_CURRENT_SOURCE_DIR}" --decomp "${_bof3_decomp_resolved}"
        --scope game --output "${_generated_game_notice}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/notices.py" "${CMAKE_CURRENT_SOURCE_DIR}/third_party/vendor.toml"
        "${_bof3_decomp_resolved}/LICENSE" "${_bof3_decomp_resolved}/NOTICE"
    COMMENT "Generating game-module NOTICE" VERBATIM)
add_custom_target(bof3_game_notice DEPENDS "${_generated_game_notice}")
add_custom_target(bof3_notice ALL DEPENDS "${_generated_notice}" bof3_game_notice)

if(TARGET bof3-enhanced)
    add_dependencies(bof3-enhanced bof3_notice)
    install(TARGETS bof3-enhanced RUNTIME DESTINATION . COMPONENT enhanced)
    if(TARGET bof3-launcher)
        add_dependencies(bof3-launcher bof3_notice)
        install(TARGETS bof3-launcher RUNTIME DESTINATION . COMPONENT enhanced)
    endif()
    if(TARGET bof3_game_module)
        install(TARGETS bof3_game_module RUNTIME DESTINATION . COMPONENT enhanced LIBRARY DESTINATION . COMPONENT enhanced)
    endif()
    install(FILES docs/play.md DESTINATION . RENAME README.md COMPONENT enhanced)
    install(FILES CHANGELOG.md "${_generated_notice}" "${_generated_game_notice}" DESTINATION . COMPONENT enhanced)
    install(FILES LICENSE DESTINATION . OPTIONAL COMPONENT enhanced)
    install(FILES docs/settings.md DESTINATION docs COMPONENT enhanced)
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/data/" DESTINATION data COMPONENT enhanced
        FILES_MATCHING PATTERN "data_*.toml")
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/steam/" DESTINATION steam COMPONENT enhanced
        FILES_MATCHING PATTERN "*.png" PATTERN "*.jpg" PATTERN "*.ico" PATTERN "*.icns" PATTERN "*.desktop")
    set(BOF3_LOCALES_DIR "" CACHE PATH "Optional release directory of language PK4s")
    set(BOF3_LANGUAGES_PACK "" CACHE FILEPATH "Optional path to bundled languages.pk4")
    if(BOF3_LOCALES_DIR)
        if(EXISTS "${BOF3_LOCALES_DIR}/languages.pk4")
            set(_lp "${BOF3_LOCALES_DIR}/languages.pk4")
        else()
            file(GLOB _lp CONFIGURE_DEPENDS LIST_DIRECTORIES false "${BOF3_LOCALES_DIR}/bof3-locale-*.pk4")
        endif()
        if(NOT _lp OR NOT BOF3_PK4)
            message(FATAL_ERROR "Bundled languages require language PK4s and the Enhanced pack reader")
        endif()
        install(FILES ${_lp} DESTINATION languages COMPONENT enhanced)
    elseif(BOF3_PK4)
        set(_rlp "")
        if(BOF3_LANGUAGES_PACK)
            if(NOT EXISTS "${BOF3_LANGUAGES_PACK}")
                message(FATAL_ERROR "BOF3_LANGUAGES_PACK does not exist: ${BOF3_LANGUAGES_PACK}")
            endif()
            set(_rlp "${BOF3_LANGUAGES_PACK}")
        elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/languages/languages.pk4")
            set(_rlp "${CMAKE_CURRENT_SOURCE_DIR}/languages/languages.pk4")
        elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../bof3-modpacks/dist/languages.pk4")
            set(_rlp "${CMAKE_CURRENT_SOURCE_DIR}/../bof3-modpacks/dist/languages.pk4")
        endif()
        if(_rlp)
            install(FILES "${_rlp}" DESTINATION languages RENAME languages.pk4 COMPONENT enhanced)
        endif()
    endif()
    set(BOF3_MODS_DIR "" CACHE PATH "Optional desktop release directory of selectable mod PK4s")
    if(BOF3_MODS_DIR AND NOT ANDROID)
        file(GLOB _mp CONFIGURE_DEPENDS LIST_DIRECTORIES false "${BOF3_MODS_DIR}/*.pk4")
        list(FILTER _mp EXCLUDE REGEX "/(languages|bof3-locale-.*)\\.pk4$")
        if(NOT _mp OR NOT BOF3_PK4)
            message(FATAL_ERROR "Bundled mods require mod PK4s and the Enhanced pack reader")
        endif()
        set(_vm "${CMAKE_CURRENT_SOURCE_DIR}/tools/mods/validate_bundle.py")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_vm}" ${_mp})
        execute_process(COMMAND "${Python3_EXECUTABLE}" "${_vm}" ${_mp} COMMAND_ERROR_IS_FATAL ANY)
        install(FILES ${_mp} DESTINATION mods COMPONENT enhanced)
    endif()
endif()

if(WIN32)
    set(_cpack_os "windows")
    set(CPACK_GENERATOR "ZIP")
elseif(APPLE)
    set(_cpack_os "macos")
    set(CPACK_GENERATOR "TGZ")
else()
    set(_cpack_os "linux")
    set(CPACK_GENERATOR "TGZ")
endif()
set(_tarch "${CMAKE_SYSTEM_PROCESSOR}")
if(APPLE AND CMAKE_OSX_ARCHITECTURES)
    set(_tarch "${CMAKE_OSX_ARCHITECTURES}")
endif()
if(APPLE AND _tarch MATCHES ";")
    set(_cpack_arch "universal")
elseif(_tarch MATCHES "^(AMD64|x86_64|X64)$")
    set(_cpack_arch "x64")
elseif(_tarch MATCHES "^(ARM64|aarch64|arm64)$")
    set(_cpack_arch "arm64")
else()
    string(TOLOWER "${_tarch}" _cpack_arch)
endif()

set(CPACK_PACKAGE_VERSION "${ENHANCED_DISPLAY_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Breath of Fire III Enhanced")
set(CPACK_INSTALL_CMAKE_PROJECTS "${CMAKE_BINARY_DIR};${PROJECT_NAME};enhanced;/")
set(CPACK_PACKAGE_NAME "bof3-enhanced")
set(CPACK_PACKAGE_FILE_NAME "bof3-enhanced-${CPACK_PACKAGE_VERSION}-${_cpack_os}-${_cpack_arch}")
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)
if(CMAKE_VERSION VERSION_GREATER_EQUAL 4.3)
    set(CPACK_COMPRESSION_LEVEL 9)
endif()
include(CPack)
