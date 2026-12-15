# Minimal faithful Breath of Fire III port (bof3-classic).
# Links only platform -> core -> psx -> machine -> frontend (presentation) -> game -> code.
# Never links bof3_engine, bof3_game_cheats, bof3_game_save, bof3_sim, bof3_imgui, bof3_stb, or bof3_toml.

if(NOT BOF3_HAS_SDL)
    return()
endif()

if(
    CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED
    OR (NOT DEFINED CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED AND CMAKE_LINK_GROUP_USING_RESCAN_SUPPORTED)
)
    set(_classic_psx_link "$<LINK_GROUP:RESCAN,bof3_psx,bof3_psx_backend,bof3_frontend>")
else()
    set(_classic_psx_link bof3_psx bof3_psx_backend bof3_frontend)
endif()

add_library(bof3_classic_config STATIC config.cpp)
target_sources(
    bof3_classic_config PUBLIC FILE_SET HEADERS BASE_DIRS "${PROJECT_SOURCE_DIR}/src" FILES config.h
)
target_compile_definitions(bof3_classic_config PRIVATE BOF3_VERSION="${PROJECT_VERSION}")
target_link_libraries(bof3_classic_config PUBLIC bof3_core PRIVATE ${_classic_psx_link} bof3_warnings)

if(NOT BOF3_BUILD_GAME)
    return()
endif()

if(BOF3_ANDROID_APP)
    add_library(bof3-classic SHARED main.cpp)
    target_compile_definitions(bof3-classic PRIVATE BOF3_ANDROID_APP=1)
    target_link_libraries(bof3-classic PRIVATE bof3_classic_config bof3_game bof3_code bof3_machine bof3_frontend ${_classic_psx_link} bof3_warnings)
elseif(BOF3_SHARED_GAME_MODULE)
    set(_classic_out_dir "${CMAKE_BINARY_DIR}/classic")
    add_executable(bof3-classic main.cpp)
    bof3_configure_shared_engine(bof3-classic OUTPUT_DIR "${_classic_out_dir}")
    if(WIN32)
        bof3_export_runtime(bof3-classic bof3_machine bof3_psx psyz bof3_core bof3_platform)
    else()
        bof3_export_runtime(bof3-classic bof3_machine bof3_psx psyz bof3_platform)
    endif()
    target_link_libraries(bof3-classic PRIVATE bof3_classic_config bof3_machine bof3_frontend bof3_core SDL3::SDL3 bof3_warnings)
    add_library(bof3_classic_game_module SHARED ../../game/classic_module_entry.cpp)
    target_link_libraries(bof3_classic_game_module PRIVATE $<COMPILE_ONLY:bof3_game> $<TARGET_FILE:bof3_game> bof3_code bof3_warnings)
    add_dependencies(bof3_classic_game_module bof3_game)
    bof3_configure_shared_game_module(bof3_classic_game_module ENGINE bof3-classic OUTPUT_DIR "${_classic_out_dir}")
else()
    message(FATAL_ERROR "Desktop bof3-classic requires BOF3_SHARED_GAME_MODULE")
endif()
