cmake_minimum_required(VERSION 3.28)
project(bof3-port VERSION 0.6.4 LANGUAGES C CXX ASM)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(BOF3_PACKAGE_VERSION "" CACHE STRING "Optional release version for binaries and package names, including prerelease suffixes")
set(ENHANCED_DISPLAY_VERSION "${PROJECT_VERSION}")
if(NOT BOF3_PACKAGE_VERSION STREQUAL "")
    if(NOT BOF3_PACKAGE_VERSION MATCHES "^[0-9]+(\\.[0-9]+)+(-[A-Za-z0-9]+([.-][A-Za-z0-9]+)*)?$")
        message(FATAL_ERROR "Invalid BOF3_PACKAGE_VERSION: ${BOF3_PACKAGE_VERSION}")
    endif()
    set(ENHANCED_DISPLAY_VERSION "${BOF3_PACKAGE_VERSION}")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

option(BOF3_ANDROID_APP "Build shared libraries for the Android SDL activity" OFF)
if(BOF3_ANDROID_APP AND NOT ANDROID)
    message(FATAL_ERROR "BOF3_ANDROID_APP requires the Android NDK toolchain")
endif()
option(BOF3_SDL "Build SDL3 desktop providers and applications" ON)
option(BOF3_ENHANCED "Build the Enhanced desktop application" ON)
option(BOF3_CLASSIC "Build the minimal portable Classic desktop application" ON)
option(BOF3_RETROACHIEVEMENTS "Build the offline RetroAchievements probe" OFF)
option(BOF3_SIM "Build optional simulation harness library (src/runtime)" ON)
option(BOF3_PREFER_SYSTEM_LIBS "Prefer installed SDL3, toml++ and libzip for local builds" OFF)
option(BOF3_USE_SPDLOG "Use installed spdlog for log sinks (falls back to built-in logger when absent)" ON)
option(BOF3_USE_PHYSFS "Use installed PhysFS for AssetSource VFS (falls back to built-in VFS when absent)" ON)
option(BOF3_TRACY "Enable Tracy profiler instrumentation when Tracy is installed" OFF)
option(BOF3_ENABLE_WUFFS "Enable Wuffs-first image decoding when Wuffs is available" OFF)
option(BOF3_SAVE_STATES "Build rewind, save-state slots, suspend, crash backup and area autosave" OFF)
add_compile_definitions(ENHANCED_SAVE_STATES=$<BOOL:${BOF3_SAVE_STATES}>)
option(BOF3_EXTRA_SCENE_PRESETS "Build extra Atmosphere scene presets (Cinematic GI, Christmas, Night, Golden Hour, Rainy Evening)" OFF)
add_compile_definitions(ENHANCED_EXTRA_SCENE_PRESETS=$<BOOL:${BOF3_EXTRA_SCENE_PRESETS}>)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(BuildInfo)
bof3_resolve_build_info()
include(Toolchain)
include(Decomp)
include(CTest)

set(_desktop_mods OFF)
if(ENHANCED_BUILD_GAME AND BOF3_ENHANCED AND BOF3_SDL
   AND CMAKE_SYSTEM_NAME MATCHES "^(Windows|Darwin|Linux)$")
    set(_desktop_mods ON)
endif()
option(BOF3_PK4 "Enable read-only PK4 mounts in Enhanced" ${_desktop_mods})

# Desktop and Android engines always load the game layer as a separate shared library (no static
# fallback). iOS keeps static linking because its app bundle packages a single native binary.
set(ENHANCED_SHARED_GAME_MODULE OFF)
if(ENHANCED_BUILD_GAME AND BOF3_SDL AND NOT IOS
   AND (BOF3_ANDROID_APP OR CMAKE_SYSTEM_NAME MATCHES "^(Windows|Darwin|Linux)$"))
    set(ENHANCED_SHARED_GAME_MODULE ON)
endif()
include(cmake/GameModule.cmake)

# ==============================================================================
# Third-Party Dependencies
# ==============================================================================
set(_bof3_saved_verify_headers "${CMAKE_VERIFY_INTERFACE_HEADER_SETS}")
set(CMAKE_VERIFY_INTERFACE_HEADER_SETS OFF)

set(CORE_SPDLOG_TARGET "")
if(BOF3_USE_SPDLOG)
    find_package(spdlog CONFIG QUIET)
    if(TARGET spdlog::spdlog_header_only)
        set(CORE_SPDLOG_TARGET spdlog::spdlog_header_only)
    elseif(TARGET spdlog::spdlog)
        set(CORE_SPDLOG_TARGET spdlog::spdlog)
    else()
        message(STATUS "spdlog not found; using built-in zero-dependency logger")
    endif()
endif()

set(ENHANCED_HAS_PHYSFS FALSE)
if(BOF3_ENHANCED OR BUILD_TESTING)
    if(BOF3_USE_PHYSFS)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/physfs/CMakeLists.txt")
            # Static vendored build so the released binary needs no system libphysfs.
            add_subdirectory(
                "${CMAKE_CURRENT_SOURCE_DIR}/third_party/physfs"
                "${CMAKE_CURRENT_BINARY_DIR}/physfs"
                SYSTEM
                EXCLUDE_FROM_ALL
            )
            bof3_disable_ipo(physfs-static)
        else()
            find_package(PhysFS CONFIG QUIET)
            if(NOT PhysFS_FOUND AND NOT TARGET PhysFS::PhysFS AND NOT TARGET PhysFS::PhysFS-static)
                find_package(PhysFS QUIET)
            endif()
        endif()
        if(TARGET PhysFS::PhysFS OR TARGET PhysFS::PhysFS-static OR PHYSFS_LIBRARY)
            set(ENHANCED_HAS_PHYSFS TRUE)
        else()
            message(STATUS "PhysFS not found; using built-in AssetSource VFS fallback")
        endif()
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb/stb_image.h")
        set(ENHANCED_STB_IMAGE_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb")
    endif()
    if(BOF3_ENABLE_WUFFS)
        find_path(
            ENHANCED_WUFFS_INCLUDE_DIR
            NAMES wuffs-v0.4.c
            PATHS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/wuffs"
            PATH_SUFFIXES wuffs
        )
        if(NOT ENHANCED_WUFFS_INCLUDE_DIR)
            message(
                FATAL_ERROR
                "BOF3_ENABLE_WUFFS=ON requires wuffs-v0.4.c (place in third_party/wuffs or pass -DENHANCED_WUFFS_INCLUDE_DIR=...)"
            )
        endif()
    endif()
endif()

# libzip 1.12.1 (BSD-3-Clause) reads PK4 packs. third_party/vendor.toml records the vendored sources.
if(BOF3_PK4 AND BOF3_ENHANCED)
    if(WIN32)
        set(ZLIB_USE_STATIC_LIBS ON)
    endif()
    find_package(ZLIB REQUIRED)
    if(BOF3_PREFER_SYSTEM_LIBS)
        find_package(libzip 1.12.1 CONFIG QUIET)
    endif()
    if(NOT TARGET libzip::zip)
        set(libzip_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libzip")
        if(FETCHCONTENT_SOURCE_DIR_LIBZIP)
            set(libzip_SOURCE_DIR "${FETCHCONTENT_SOURCE_DIR_LIBZIP}")
        endif()
        block()
            # Store and Deflate only: no encryption backends or extra codecs, tools, tests or install.
            foreach(feature COMMONCRYPTO GNUTLS MBEDTLS OPENSSL WINDOWS_CRYPTO BZIP2 LZMA ZSTD)
                set(ENABLE_${feature} OFF)
            endforeach()
            foreach(part TOOLS REGRESS OSSFUZZ EXAMPLES DOC)
                set(BUILD_${part} OFF)
            endforeach()
            set(BUILD_SHARED_LIBS OFF)
            set(LIBZIP_DO_INSTALL OFF)
            set(CMAKE_POSITION_INDEPENDENT_CODE ON)
            add_subdirectory("${libzip_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/libzip" SYSTEM EXCLUDE_FROM_ALL)
            bof3_disable_ipo(zip)
        endblock()
        if(MINGW)
            # Older MinGW headers only provide MAXDWORD.
            include(CheckCXXSymbolExists)
            check_cxx_symbol_exists(DWORD_MAX "windows.h" ENHANCED_HAVE_DWORD_MAX)
            if(NOT ENHANCED_HAVE_DWORD_MAX)
                target_compile_definitions(zip PRIVATE DWORD_MAX=MAXDWORD)
            endif()
        endif()
    endif()
endif()

if(BOF3_PREFER_SYSTEM_LIBS)
    find_package(tomlplusplus 3.4 CONFIG QUIET)
    if(BOF3_SDL)
        find_package(SDL3 3.4.20 CONFIG QUIET)
    endif()
endif()

add_library(bof3_toml INTERFACE)
if(BOF3_PREFER_SYSTEM_LIBS AND TARGET tomlplusplus::tomlplusplus)
    target_link_libraries(bof3_toml INTERFACE tomlplusplus::tomlplusplus)
else()
    target_include_directories(
        bof3_toml
        SYSTEM
        INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/tomlplusplus/include"
    )
endif()

add_library(bof3_minicoro INTERFACE)
target_include_directories(
    bof3_minicoro
    SYSTEM
    INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/minicoro"
)

set(BOF3_SDL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/SDL" CACHE PATH "SDL3 source tree")
set(BOF3_PSYZ_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/psyz" CACHE PATH "PsyZ source tree")
set(_bof3_sdl_dir "")
if(EXISTS "${BOF3_SDL_DIR}/CMakeLists.txt")
    set(_bof3_sdl_dir "${BOF3_SDL_DIR}")
endif()

set(ENHANCED_HAS_SDL FALSE)
if(BOF3_SDL AND BOF3_PREFER_SYSTEM_LIBS AND TARGET SDL3::SDL3)
    set(ENHANCED_HAS_SDL TRUE)
elseif(BOF3_SDL AND _bof3_sdl_dir)
    set(ENHANCED_HAS_SDL TRUE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    foreach(
        _sdl_off
        IN
        ITEMS
            SDL_SHARED
            SDL_TEST_LIBRARY
            SDL_TESTS
            SDL_EXAMPLES
            SDL_INSTALL
            SDL_CAMERA
            SDL_SENSOR
            SDL_TRAY
            SDL_POWER
            SDL_HAPTIC
            SDL_OPENGL
            SDL_OPENGLES
            SDL_KMSDRM
            SDL_RENDER_GPU
            SDL_RENDER_VULKAN
            SDL_DISKAUDIO
            SDL_FRIBIDI
            SDL_LIBTHAI
    )
        set(${_sdl_off} OFF CACHE BOOL "" FORCE)
    endforeach()
    if(BOF3_ANDROID_APP)
        set(SDL_SHARED ON CACHE BOOL "" FORCE)
        set(SDL_STATIC OFF CACHE BOOL "" FORCE)
    endif()
    add_subdirectory("${_bof3_sdl_dir}" "${CMAKE_CURRENT_BINARY_DIR}/third_party/SDL" SYSTEM EXCLUDE_FROM_ALL)
    get_property(
        _bof3_sdl_targets
        DIRECTORY "${_bof3_sdl_dir}"
        PROPERTY BUILDSYSTEM_TARGETS
    )
    bof3_disable_ipo(${_bof3_sdl_targets})
endif()
add_subdirectory(third_party)
bof3_disable_ipo(psyz bof3_lz4 bof3_stb bof3_stb_image)

set(CMAKE_VERIFY_INTERFACE_HEADER_SETS "${_bof3_saved_verify_headers}")

if(ENHANCED_BUILD_GAME AND NOT TARGET bof3_psx_backend)
    message(FATAL_ERROR "BOF3_GAME requires third_party/psyz; run make setup (or git submodule update --init third_party/psyz third_party/SDL third_party/bof3-decomp)")
endif()
if(ENHANCED_BUILD_GAME AND BOF3_SDL AND NOT ENHANCED_HAS_SDL)
    message(FATAL_ERROR "Desktop game build requires third_party/SDL; run make setup or use BOF3_SDL=OFF")
endif()

# ==============================================================================
# Targets (api -> base -> formats -> console -> platform -> runtime -> engine -> features -> ui -> game -> app)
# ==============================================================================
add_subdirectory(src/base)
if(BOF3_TRACY)
    find_package(Tracy REQUIRED)
    target_compile_definitions(bof3_core PUBLIC CORE_ENABLE_TRACY=1)
    target_link_libraries(bof3_core PUBLIC Tracy::TracyClient)
endif()
add_subdirectory(src/console)
add_subdirectory(src/platform)
add_subdirectory(src/platform/classic)
if(BOF3_PK4 AND BOF3_ENHANCED AND ENHANCED_HAS_SDL)
    add_subdirectory(src/updater)
endif()
add_subdirectory(src/features/rewind)
add_subdirectory(src/runtime)
if(BOF3_ENHANCED)
    add_subdirectory(src/engine)
    add_subdirectory(src/features)
    add_subdirectory(src/ui)
endif()
if(BOF3_RETROACHIEVEMENTS)
    add_subdirectory(src/features/achievements)
    target_sources(bof3_achievements PRIVATE src/features/achievements/probe.cpp)
    target_link_libraries(bof3_achievements PRIVATE bof3_psx bof3_core)
    target_compile_definitions(bof3_achievements PUBLIC ENHANCED_RETROACHIEVEMENTS=1)
endif()
if(BOF3_PK4 AND BOF3_ENHANCED)
    add_subdirectory(src/features/mods)
endif()
add_subdirectory(src/game)
add_subdirectory(src/app/enhanced)
add_subdirectory(src/app/classic)

# Unified PSX runtime bridge target for downstream hosts (e.g. OpenBOF transition).
if(TARGET bof3_machine AND TARGET bof3_psx AND TARGET bof3_core AND TARGET bof3_platform)
    add_library(bof3_psx_runtime INTERFACE)
    add_library(bof3::psx_runtime ALIAS bof3_psx_runtime)
    target_link_libraries(
        bof3_psx_runtime
        INTERFACE
            bof3_machine
            bof3_psx
            bof3_core
            bof3_platform
    )
    if(TARGET bof3_psx_backend)
        target_link_libraries(bof3_psx_runtime INTERFACE bof3_psx_backend)
    endif()
endif()
if(BOF3_RETROACHIEVEMENTS)
    if(TARGET bof3_engine)
        target_link_libraries(bof3_engine PUBLIC bof3_achievements)
    endif()
    if(TARGET bof3_native_bindings)
        target_compile_definitions(bof3_native_bindings PRIVATE ENHANCED_RETROACHIEVEMENTS=1)
        target_compile_definitions(bof3_game PRIVATE ENHANCED_RETROACHIEVEMENTS=1)
    endif()
endif()

if(EXISTS "${_bof3_decomp_resolved}/Makefile")
    find_program(_bof3_make_exe make)
    if(_bof3_make_exe)
        add_custom_target(
            bof3-classic-psx
            COMMAND "${_bof3_make_exe}" -C "${_bof3_decomp_resolved}" check
            COMMENT "Build byte-matching PS1 binary and verify 428-image match in third_party/bof3-decomp"
        )
    endif()
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    if(TARGET bof3-enhanced)
        set(_enhanced_engine_map "$<TARGET_FILE:bof3-enhanced>.map")
        target_link_options(bof3-enhanced PRIVATE "LINKER:-Map,${_enhanced_engine_map}")
    endif()
    if(TARGET bof3_game_module)
        set(_enhanced_game_map "$<TARGET_FILE:bof3_game_module>.map")
        target_link_options(bof3_game_module PRIVATE "LINKER:-Map,${_enhanced_game_map}")
    endif()
endif()

foreach(_hot_target IN ITEMS bof3_core bof3_psx bof3_frontend psyz bof3_lz4)
    bof3_enable_hot_opt(${_hot_target})
endforeach()

if(ENHANCED_SHARED_GAME_MODULE AND NOT MSVC)
    foreach(_runtime_export_target IN ITEMS bof3_platform bof3_core bof3_psx psyz bof3_machine bof3_sim)
        if(TARGET ${_runtime_export_target})
            target_compile_options(
                ${_runtime_export_target}
                PRIVATE $<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:-fvisibility=default>
            )
        endif()
    endforeach()
endif()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

if(NOT ENHANCED_BUILD_GAME AND NOT _bof3_game_mode STREQUAL "OFF")
    message(
        STATUS
        "No decomp at ${_bof3_decomp_resolved} (or 64-bit target): building port layers and tests only"
    )
endif()

set(_bof3_ipo_targets
    bof3_build_info
    bof3_core
    bof3_platform
    bof3_psx
    bof3_frontend
    bof3_http
    bof3_post_filters
    bof3_tex_upscale
    bof3_updater
    bof3_rewind
    bof3_machine
    bof3_digest_log
    bof3_sim
    bof3_engine
    bof3_achievements
    modding
    bof3_game_save
    bof3_game
    bof3_game_ui_skin
    bof3_data_tables
    bof3_title_menu
    bof3_symbol_db_table
    bof3_symbol_db
    bof3_game_cheats
    bof3_party_editor
    bof3_dev_room
    bof3_gameplay
    bof3_feedback
    bof3_qol_hud
    bof3_auto_battle
    bof3_auto_sort
    bof3_sim_glue
    bof3_game_sim
    bof3_native_bindings
    bof3_native_runtime
    bof3-classic-headless
    bof3-enhanced
    bof3_launcher_core
    bof3-launcher
    bof3_game_module
)
bof3_enable_ipo(${_bof3_ipo_targets})
bof3_limit_link_jobs(bof3-enhanced bof3_game_module bof3-launcher bof3-classic-headless)

# Strict Classic verification uses a separate matching checkout and never builds the native game.
set(BOF3_SPEEDRUN_DECOMP_DIR "" CACHE PATH "Clean Decomp checkout for Classic media verification")
add_custom_target(
    bof3-classic-verify
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/speedrun.py" --decomp "${BOF3_SPEEDRUN_DECOMP_DIR}"
    VERBATIM
)
# ==============================================================================
# Packaging (CPack)
# ==============================================================================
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
