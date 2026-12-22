cmake_minimum_required(VERSION 3.28)
project(bof3-port VERSION 0.6.4 LANGUAGES C CXX ASM)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(Version)
include(BuildInfo)
bof3_resolve_build_info()
include(Toolchain)
include(Optimization)
include(Decomp)
include(CTest)
include(Options)
include(GameModule)
include(LinkRescan)
include(Dependencies)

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

apply_target_tuning()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

if(NOT ENHANCED_BUILD_GAME AND NOT _bof3_game_mode STREQUAL "OFF")
    message(
        STATUS
        "No decomp at ${_bof3_decomp_resolved} (or 64-bit target): building port layers and tests only"
    )
endif()

apply_ipo_targets()

# Strict Classic verification uses a separate matching checkout and never builds the native game.
set(BOF3_SPEEDRUN_DECOMP_DIR "" CACHE PATH "Clean Decomp checkout for Classic media verification")
add_custom_target(
    bof3-classic-verify
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/speedrun.py" --decomp "${BOF3_SPEEDRUN_DECOMP_DIR}"
    VERBATIM
)

include(Notice)
include(Packaging)
