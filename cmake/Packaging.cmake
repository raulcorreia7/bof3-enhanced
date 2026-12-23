# Install rules and CPack packaging configuration.

if(TARGET bof3-enhanced)
    add_dependencies(bof3-enhanced bof3_notice)
    install(TARGETS bof3-enhanced RUNTIME DESTINATION . COMPONENT enhanced)
    if(TARGET bof3-launcher)
        add_dependencies(bof3-launcher bof3_notice)
        install(TARGETS bof3-launcher RUNTIME DESTINATION . COMPONENT enhanced)
    endif()
    if(TARGET bof3_game_module)
        install(
            TARGETS bof3_game_module
            RUNTIME DESTINATION . COMPONENT enhanced
            LIBRARY DESTINATION . COMPONENT enhanced
        )
    endif()
    install(FILES docs/play.md DESTINATION . RENAME README.md COMPONENT enhanced)
    install(FILES CHANGELOG.md DESTINATION . COMPONENT enhanced)
    install(FILES "${_generated_notice}" "${_generated_game_notice}" DESTINATION . COMPONENT enhanced)
    install(FILES docs/settings.md DESTINATION docs COMPONENT enhanced)
    install(
        DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/steam/"
        DESTINATION steam
        COMPONENT enhanced
        FILES_MATCHING
            PATTERN "*.png"
            PATTERN "*.jpg"
            PATTERN "*.ico"
            PATTERN "*.icns"
            PATTERN "*.desktop"
    )
    set(BOF3_LOCALES_DIR "" CACHE PATH "Optional release directory of language PK4s")
    set(BOF3_LANGUAGES_PACK "" CACHE FILEPATH "Optional path to bundled languages.pk4")
    if(BOF3_LOCALES_DIR)
        if(EXISTS "${BOF3_LOCALES_DIR}/languages.pk4")
            set(_language_packs "${BOF3_LOCALES_DIR}/languages.pk4")
        else()
            file(GLOB _language_packs CONFIGURE_DEPENDS LIST_DIRECTORIES false
                "${BOF3_LOCALES_DIR}/bof3-locale-*.pk4")
        endif()
        if(NOT _language_packs OR NOT BOF3_PK4)
            message(FATAL_ERROR "Bundled languages require language PK4s and the Enhanced pack reader")
        endif()
        install(FILES ${_language_packs} DESTINATION languages COMPONENT enhanced)
    else()
        set(_resolved_languages_pack "")
        if(BOF3_LANGUAGES_PACK)
            if(NOT EXISTS "${BOF3_LANGUAGES_PACK}" OR NOT BOF3_PK4)
                message(FATAL_ERROR "BOF3_LANGUAGES_PACK requires an existing languages.pk4 and the Enhanced pack reader")
            endif()
            set(_resolved_languages_pack "${BOF3_LANGUAGES_PACK}")
        elseif(BOF3_PK4)
            if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/languages/languages.pk4")
                set(_resolved_languages_pack "${CMAKE_CURRENT_SOURCE_DIR}/languages/languages.pk4")
            elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../bof3-modpacks/dist/languages.pk4")
                set(_resolved_languages_pack "${CMAKE_CURRENT_SOURCE_DIR}/../bof3-modpacks/dist/languages.pk4")
            endif()
        endif()
        if(_resolved_languages_pack)
            install(
                FILES "${_resolved_languages_pack}"
                DESTINATION languages
                RENAME languages.pk4
                COMPONENT enhanced
            )
        endif()
    endif()
    set(BOF3_MODS_DIR "" CACHE PATH "Optional desktop release directory of selectable mod PK4s")
    if(BOF3_MODS_DIR AND NOT ANDROID)
        file(GLOB _mod_packs CONFIGURE_DEPENDS LIST_DIRECTORIES false
            "${BOF3_MODS_DIR}/*.pk4")
        list(FILTER _mod_packs EXCLUDE REGEX "/(languages|bof3-locale-.*)\\.pk4$")
        if(NOT _mod_packs OR NOT BOF3_PK4)
            message(FATAL_ERROR "Bundled mods require mod PK4s and the Enhanced pack reader")
        endif()
        set(_validate_mod_bundle "${CMAKE_CURRENT_SOURCE_DIR}/tools/mods/validate_bundle.py")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
            "${_validate_mod_bundle}" ${_mod_packs})
        execute_process(
            COMMAND "${Python3_EXECUTABLE}" "${_validate_mod_bundle}" ${_mod_packs}
            COMMAND_ERROR_IS_FATAL ANY
        )
        install(FILES ${_mod_packs} DESTINATION mods COMPONENT enhanced)
    endif()
    install(FILES LICENSE DESTINATION . OPTIONAL COMPONENT enhanced)
endif()

if(WIN32)
    set(_cpack_os "windows")
elseif(APPLE)
    set(_cpack_os "macos")
else()
    set(_cpack_os "linux")
endif()
set(_target_arch "${CMAKE_SYSTEM_PROCESSOR}")
if(APPLE AND CMAKE_OSX_ARCHITECTURES)
    set(_target_arch "${CMAKE_OSX_ARCHITECTURES}")
endif()
if(APPLE AND _target_arch MATCHES ";")
    set(_cpack_arch "universal")
elseif(_target_arch MATCHES "^(AMD64|x86_64|X64)$")
    set(_cpack_arch "x64")
elseif(_target_arch MATCHES "^(ARM64|aarch64|arm64)$")
    set(_cpack_arch "arm64")
else()
    string(TOLOWER "${_target_arch}" _cpack_arch)
endif()

set(CPACK_PACKAGE_VERSION "${ENHANCED_DISPLAY_VERSION}")
set(_cpack_suffix "${CPACK_PACKAGE_VERSION}-${_cpack_os}-${_cpack_arch}")
set(_cpack_edition enhanced)
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Breath of Fire III Enhanced")
set(CPACK_INSTALL_CMAKE_PROJECTS "${CMAKE_BINARY_DIR};${PROJECT_NAME};${_cpack_edition};/")
set(CPACK_PACKAGE_NAME "bof3-${_cpack_edition}")
set(CPACK_PACKAGE_FILE_NAME "${CPACK_PACKAGE_NAME}-${_cpack_suffix}")
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)
if(WIN32)
    set(CPACK_GENERATOR "ZIP")
else()
    set(CPACK_GENERATOR "TGZ")
endif()
# Release archives use the strongest archive compression where CMake can select it; Release links
# strip symbols in the toolchain (debug builds keep them for crash symbolization).
if(CMAKE_VERSION VERSION_GREATER_EQUAL 4.3)
    set(CPACK_COMPRESSION_LEVEL 9)
endif()
include(CPack)
