# Release optimization helpers: IPO/LTO, link job pooling, stripping, hot-path tuning, and linker maps.

option(BOF3_LINKER_MAP "Emit linker .map files for shipped Linux Release binaries" ON)
set(BOF3_LTO_JOBS "auto" CACHE STRING "Maximum parallel GCC LTO workers for Release links")
set(BOF3_LINK_JOBS "2" CACHE STRING "Maximum concurrent Ninja link jobs for Release builds")
if(NOT BOF3_LINK_JOBS STREQUAL "" AND NOT BOF3_LINK_JOBS MATCHES "^[1-9][0-9]*$")
    message(FATAL_ERROR "Invalid BOF3_LINK_JOBS='${BOF3_LINK_JOBS}'; expected a positive integer or empty")
endif()

set(BOF3_IPO_ENABLED FALSE)
set(_bof3_thinlto_cache_flags "")
if(BOF3_LTO AND NOT MINGW AND CMAKE_BUILD_TYPE STREQUAL "Release")
    include(CheckIPOSupported)
    check_ipo_supported(RESULT _ipo_supported OUTPUT _ipo_error)
    if(_ipo_supported)
        set(BOF3_IPO_ENABLED TRUE)
        if(
            CMAKE_SYSTEM_NAME STREQUAL "Linux"
            AND _bof3_fast_ld_name STREQUAL "lld"
            AND CMAKE_CXX_COMPILER_ID MATCHES "Clang"
        )
            include(CheckLinkerFlag)
            set(_bof3_thinlto_cache_dir "${CMAKE_BINARY_DIR}/.thinlto-cache")
            check_linker_flag(
                CXX
                "${_bof3_probe_ld_prefix}-flto=thin;LINKER:--thinlto-cache-dir=${_bof3_thinlto_cache_dir}"
                _bof3_has_thinlto_cache
            )
            if(_bof3_has_thinlto_cache)
                set(_bof3_thinlto_cache_flags
                    "LINKER:--thinlto-cache-dir=${_bof3_thinlto_cache_dir}"
                )
            endif()
        elseif(APPLE AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            include(CheckLinkerFlag)
            set(_bof3_thinlto_cache_dir "${CMAKE_BINARY_DIR}/.thinlto-cache")
            check_linker_flag(
                CXX
                "-flto=thin;LINKER:-cache_path_lto,${_bof3_thinlto_cache_dir}"
                _bof3_has_thinlto_cache
            )
            if(_bof3_has_thinlto_cache)
                set(_bof3_thinlto_cache_flags
                    "LINKER:-cache_path_lto,${_bof3_thinlto_cache_dir}"
                )
            endif()
        endif()
    endif()
endif()

function(bof3_enable_ipo)
    if(NOT BOF3_IPO_ENABLED)
        return()
    endif()
    foreach(_target IN LISTS ARGN)
        if(NOT TARGET "${_target}")
            continue()
        endif()
        set_target_properties(
            "${_target}"
            PROPERTIES
                INTERPROCEDURAL_OPTIMIZATION OFF
                INTERPROCEDURAL_OPTIMIZATION_RELEASE ON
        )
        if(
            (CMAKE_C_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            AND NOT BOF3_LTO_JOBS STREQUAL ""
        )
            target_link_options("${_target}" PRIVATE $<$<CONFIG:Release>:-flto=${BOF3_LTO_JOBS}>)
        elseif(_bof3_thinlto_cache_flags)
            target_link_options("${_target}" PRIVATE $<$<CONFIG:Release>:${_bof3_thinlto_cache_flags}>)
        endif()
    endforeach()
endfunction()

function(bof3_disable_ipo)
    foreach(_target IN LISTS ARGN)
        if(NOT TARGET "${_target}")
            continue()
        endif()
        set_target_properties(
            "${_target}"
            PROPERTIES
                INTERPROCEDURAL_OPTIMIZATION OFF
                INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF
        )
    endforeach()
endfunction()

function(bof3_link_ipo_consumer target)
    if(NOT BOF3_IPO_ENABLED OR NOT TARGET "${target}")
        return()
    endif()
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" OR CMAKE_C_COMPILER_ID MATCHES "Clang")
        set(_flag "${CMAKE_CXX_COMPILE_OPTIONS_IPO}")
        if(_flag STREQUAL "")
            set(_flag "-flto=thin")
        endif()
        target_link_options("${target}" PRIVATE $<$<CONFIG:Release>:${_flag}>)
        if(_bof3_thinlto_cache_flags)
            target_link_options("${target}" PRIVATE $<$<CONFIG:Release>:${_bof3_thinlto_cache_flags}>)
        endif()
    endif()
endfunction()

function(bof3_strip_release target)
    if(CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT MSVC)
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR MINGW)
            # Shipped executables and modules drop their symbol table; test binaries keep symbols.
            target_link_options(${target} PRIVATE $<$<CONFIG:Release>:-s>)
        elseif(APPLE)
            # macOS release binaries keep only exported symbols, no local or debug symbols.
            target_link_options(${target} PRIVATE $<$<CONFIG:Release>:-Wl,-x>)
        endif()
    endif()
endfunction()

set(BOF3_LINK_POOL "")
if(
    CMAKE_BUILD_TYPE STREQUAL "Release"
    AND CMAKE_GENERATOR MATCHES "Ninja"
    AND NOT BOF3_LINK_JOBS STREQUAL ""
)
    set_property(GLOBAL APPEND PROPERTY JOB_POOLS "link=${BOF3_LINK_JOBS}")
    set(BOF3_LINK_POOL link)
endif()

function(bof3_limit_link_jobs)
    if(BOF3_LINK_POOL STREQUAL "")
        return()
    endif()
    foreach(_target IN LISTS ARGN)
        if(TARGET "${_target}")
            set_property(TARGET "${_target}" PROPERTY JOB_POOL_LINK "${BOF3_LINK_POOL}")
        endif()
    endforeach()
endfunction()

function(bof3_enable_hot_opt target)
    if(NOT TARGET "${target}" OR MSVC)
        return()
    endif()
    get_target_property(_target_type "${target}" TYPE)
    if(_target_type STREQUAL "INTERFACE_LIBRARY")
        return()
    endif()
    set(_hot_flags -O3)
    if(NOT BOF3_PORT_ARCH STREQUAL "")
        list(APPEND _hot_flags "-march=${BOF3_PORT_ARCH}")
    endif()
    if(_bof3_pgo_compile_flags)
        list(APPEND _hot_flags ${_bof3_pgo_compile_flags})
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        list(
            APPEND
            _hot_flags
            -fno-omit-frame-pointer
            -ffunction-sections
            -fdata-sections
            $<IF:$<BOOL:$<TARGET_PROPERTY:ENHANCED_EXPORT_SYMBOLS>>,-fvisibility=default,-fvisibility=hidden>
            -fno-semantic-interposition
        )
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
            list(APPEND _hot_flags -fno-plt)
        endif()
    endif()
    target_compile_options(
        "${target}"
        PRIVATE
            $<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:${_hot_flags}>
    )
endfunction()

function(apply_target_tuning)
    if(
        CMAKE_SYSTEM_NAME STREQUAL "Linux"
        AND BOF3_LINKER_MAP
        AND CMAKE_BUILD_TYPE STREQUAL "Release"
        AND NOT _bof3_fast_ld_name STREQUAL "wild"
    )
        if(TARGET bof3-enhanced)
            set(_enhanced_engine_map "$<TARGET_FILE:bof3-enhanced>.map")
            target_link_options(bof3-enhanced PRIVATE $<$<CONFIG:Release>:LINKER:-Map,${_enhanced_engine_map}>)
            set(_enhanced_engine_map "${_enhanced_engine_map}" PARENT_SCOPE)
        endif()
        if(TARGET bof3_game_module)
            set(_enhanced_game_map "$<TARGET_FILE:bof3_game_module>.map")
            target_link_options(bof3_game_module PRIVATE $<$<CONFIG:Release>:LINKER:-Map,${_enhanced_game_map}>)
            set(_enhanced_game_map "${_enhanced_game_map}" PARENT_SCOPE)
        endif()
    endif()

    foreach(_hot_target IN ITEMS bof3_core bof3_psx bof3_host_io bof3_video_sdl psyz bof3_lz4)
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
endfunction()

function(apply_ipo_targets)
    set(_bof3_ipo_targets
        bof3_build_info
        bof3_core
        bof3_platform
        bof3_psx
        bof3_host_io
        bof3_video_sdl
        bof3_http
        bof3_post_filters
        bof3_tex_upscale
        bof3_updater
        bof3_rewind
        bof3_machine
        bof3_digest_log
        bof3_sim
        bof3_settings
        bof3_engine_core
        bof3_ui_toolkit
        bof3_features
        bof3_ui_screens
        bof3_app_session
        bof3_achievements
        modding
        bof3_game_save
        bof3_game
        bof3_game_ui_skin
        bof3_data_tables
        bof3_title_menu
        bof3_symbol_db_table
        bof3_symbol_db
        bof3_party_editor
        bof3_dev_room
        bof3_gameplay
        bof3_feedback
        bof3_qol_hud
        bof3_auto_battle
        bof3_qol_system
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
endfunction()
