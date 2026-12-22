if(NOT BOF3_CLASSIC OR NOT ENHANCED_HAS_SDL OR NOT ENHANCED_BUILD_GAME)
    return()
endif()

if(
    CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED
    OR (NOT DEFINED CMAKE_CXX_LINK_GROUP_USING_RESCAN_SUPPORTED AND CMAKE_LINK_GROUP_USING_RESCAN_SUPPORTED)
)
    set(_classic_psx_link "$<LINK_GROUP:RESCAN,bof3_psx,bof3_psx_backend,bof3_host_classic>")
else()
    set(_classic_psx_link bof3_psx bof3_psx_backend bof3_host_classic)
endif()

add_library(bof3_classic_config STATIC config.cpp build_info.cpp)
set_source_files_properties(
    build_info.cpp
    PROPERTIES
        COMPILE_DEFINITIONS
            "BOF3_CLASSIC_VERSION=\"${PROJECT_VERSION}\";BOF3_CLASSIC_BUILD_TYPE=\"${ENHANCED_BUILD_TYPE_EXPR}\";BOF3_CLASSIC_COMPILER=\"${ENHANCED_COMPILER_STRING}\";BOF3_CLASSIC_BUILD_TARGET=\"${ENHANCED_BUILD_TARGET}\""
)
target_include_directories(bof3_classic_config PRIVATE "${PROJECT_BINARY_DIR}/src/base/generated")
add_dependencies(bof3_classic_config bof3_build_commit)
target_sources(
    bof3_classic_config
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES config.h build_info.h
)
target_link_libraries(
    bof3_classic_config
    PUBLIC bof3_core
    PRIVATE ${_classic_psx_link} bof3_warnings
)
target_include_directories(bof3_classic_config PUBLIC "${PROJECT_SOURCE_DIR}/src")

add_executable(bof3-classic main.cpp)
bof3_configure_shared_engine(bof3-classic)
bof3_export_runtime(bof3-classic bof3_machine bof3_psx psyz bof3_core bof3_platform)
target_link_libraries(
    bof3-classic
    PRIVATE
        bof3_classic_config
        bof3_machine
        bof3_host_classic
        bof3_psx_backend
        SDL3::SDL3
        bof3_warnings
)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(_classic_engine_map "$<TARGET_FILE:bof3-classic>.map")
    target_link_options(bof3-classic PRIVATE "LINKER:-Map,${_classic_engine_map}")
endif()

add_library(bof3_classic_game_module SHARED ../../game/classic_module_entry.cpp)
set_target_properties(
    bof3_classic_game_module
    PROPERTIES
        OUTPUT_NAME "game-classic"
        PREFIX ""
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
)
target_compile_definitions(bof3_classic_game_module PRIVATE BOF3_CLASSIC_VERSION="${PROJECT_VERSION}")
target_link_libraries(
    bof3_classic_game_module
    PRIVATE
        $<COMPILE_ONLY:bof3_game>
        $<TARGET_FILE:bof3_game>
        bof3_code_classic
        bof3_warnings
)
add_dependencies(bof3_classic_game_module bof3_game bof3_build_commit)
target_include_directories(bof3_classic_game_module PRIVATE "${ENGINE_BUILD_COMMIT_INCLUDE_DIR}")
if(APPLE)
    target_link_options(bof3_classic_game_module PRIVATE -Wl,-undefined,dynamic_lookup)
    add_dependencies(bof3-classic bof3_classic_game_module)
elseif(WIN32)
    target_link_libraries(bof3_classic_game_module PRIVATE bof3-classic)
else()
    add_dependencies(bof3-classic bof3_classic_game_module)
endif()

set(_classic_mod_link_args "")
if(NOT MSVC AND NOT APPLE)
    list(APPEND _classic_mod_link_args -static-libstdc++ -static-libgcc)
    if(MINGW)
        list(
            APPEND _classic_mod_link_args
            -Wl,--exclude-libs,libwinpthread.a:libpthread.a:libstdc++.a:libgcc.a:libgcc_eh.a
            "SHELL:-Wl,--push-state,-Bstatic,--whole-archive -lwinpthread -Wl,--no-whole-archive,--pop-state"
        )
    endif()
endif()
target_link_options(bof3_classic_game_module PRIVATE ${_classic_mod_link_args})
bof3_limit_link_jobs(bof3-classic bof3_classic_game_module)

if(BUILD_TESTING)
    add_executable(classic_test "${PROJECT_SOURCE_DIR}/tests/app/classic_test.cpp")
    bof3_disable_ipo(classic_test)
    set_target_properties(classic_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    target_link_libraries(classic_test PRIVATE bof3_classic_config ${_classic_psx_link} SDL3::SDL3 bof3_warnings)
    add_test(NAME classic_test COMMAND classic_test)
    add_test(NAME classic_software COMMAND classic_test --software)
    add_test(NAME classic_fallback COMMAND classic_test --software)
    set_tests_properties(
        classic_test
        PROPERTIES LABELS small ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
    )
    set_tests_properties(
        classic_software
        PROPERTIES LABELS small ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy;BOF3_RENDERER=software"
    )
    set_tests_properties(
        classic_fallback
        PROPERTIES LABELS small ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy;SDL_GPU_DRIVER=unavailable;BOF3_RENDERER=auto"
    )

    if(NOT WIN32)
        find_program(_classic_nm nm)
        if(_classic_nm)
            set(_classic_sym_args
                --mode classic
                --binary "$<TARGET_FILE:bof3-classic>"
                --game-module "$<TARGET_FILE:bof3_classic_game_module>"
                --nm "${_classic_nm}"
            )
            if(DEFINED _classic_engine_map)
                list(APPEND _classic_sym_args --engine-map "${_classic_engine_map}")
            endif()
            add_test(
                NAME classic_symbol_check
                COMMAND
                    "${Python3_EXECUTABLE}"
                    "${PROJECT_SOURCE_DIR}/tools/check_classic_symbols.py"
                    ${_classic_sym_args}
            )
            set_tests_properties(classic_symbol_check PROPERTIES LABELS medium)
        endif()
    endif()
endif()
