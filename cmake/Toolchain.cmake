# Toolchain acceleration (ccache, fast linker, split dwarf, unity build, LTO) and shared compiler warnings.

set(CMAKE_OPTIMIZE_DEPENDENCIES ON)

option(BOF3_CCACHE "Use ccache compiler launcher when available" ON)
option(BOF3_UNITY_BUILD "Enable CMake UNITY_BUILD for faster Release/non-tidy builds" OFF)
option(BOF3_LTO "Enable IPO/LTO for Release builds when supported" ON)
set(BOF3_LTO_JOBS "auto" CACHE STRING "Maximum parallel GCC LTO workers for Release links")
set(BOF3_LINK_JOBS "2" CACHE STRING "Maximum concurrent Ninja link jobs for Release builds")
option(BOF3_FAST_LINKER "Use mold or lld linker on Linux when available" ON)
option(BOF3_SPLIT_DWARF "Enable -gsplit-dwarf (and zstd debug compression when supported) for faster Debug links" OFF)
set(BOF3_PORT_ARCH "" CACHE STRING "Optional -march=<arch> applied to port targets only (e.g. x86-64-v3)")
set(BOF3_PGO "OFF" CACHE STRING "Profile-guided optimization mode for Release builds (OFF, GENERATE, USE)")
set_property(CACHE BOF3_PGO PROPERTY STRINGS OFF GENERATE USE)
set(BOF3_PGO_DIR "${CMAKE_BINARY_DIR}/pgo-data" CACHE PATH "Directory for PGO profile data")
string(TOUPPER "${BOF3_PGO}" _bof3_pgo_mode)
if(NOT _bof3_pgo_mode MATCHES "^(OFF|GENERATE|USE)$")
    message(FATAL_ERROR "Invalid BOF3_PGO='${BOF3_PGO}'; expected OFF, GENERATE, or USE")
endif()
if(NOT BOF3_LINK_JOBS STREQUAL "" AND NOT BOF3_LINK_JOBS MATCHES "^[1-9][0-9]*$")
    message(FATAL_ERROR "Invalid BOF3_LINK_JOBS='${BOF3_LINK_JOBS}'; expected a positive integer or empty")
endif()

set(BOF3_PCH "AUTO" CACHE STRING "Precompiled headers: AUTO, ON, OFF")
set_property(CACHE BOF3_PCH PROPERTY STRINGS AUTO ON OFF)
string(TOUPPER "${BOF3_PCH}" _bof3_pch_mode)
if(NOT _bof3_pch_mode MATCHES "^(AUTO|ON|OFF)$")
    message(FATAL_ERROR "Invalid BOF3_PCH='${BOF3_PCH}'; expected AUTO, ON, or OFF")
endif()

if(
    BOF3_CCACHE
    AND NOT DEFINED CMAKE_C_COMPILER_LAUNCHER
    AND NOT DEFINED CMAKE_CXX_COMPILER_LAUNCHER
)
    find_program(_bof3_ccache ccache HINTS "$ENV{MSYSTEM_PREFIX}/../mingw64/bin" "C:/msys64/mingw64/bin")
    if(_bof3_ccache)
        set(CMAKE_C_COMPILER_LAUNCHER "${_bof3_ccache}")
        set(CMAKE_CXX_COMPILER_LAUNCHER "${_bof3_ccache}")
    endif()
endif()
# BOF3_PCH=ON works with ccache when sloppiness=pch_defines,time_macros is configured.
if(
    _bof3_pch_mode STREQUAL "OFF"
    OR (
        _bof3_pch_mode STREQUAL "AUTO"
        AND (
            CMAKE_C_COMPILER_LAUNCHER MATCHES "ccache"
            OR CMAKE_CXX_COMPILER_LAUNCHER MATCHES "ccache"
        )
    )
)
    set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
endif()

set(_bof3_fast_ld_flag "")
if(
    BOF3_FAST_LINKER
    AND CMAKE_SYSTEM_NAME STREQUAL "Linux"
    AND (CMAKE_C_COMPILER_ID STREQUAL "GNU" OR CMAKE_C_COMPILER_ID MATCHES "Clang")
    AND NOT CMAKE_EXE_LINKER_FLAGS MATCHES "-fuse-ld="
    AND NOT CMAKE_SHARED_LINKER_FLAGS MATCHES "-fuse-ld="
    AND NOT CMAKE_MODULE_LINKER_FLAGS MATCHES "-fuse-ld="
)
    include(CheckLinkerFlag)
    set(_bof3_ld_candidates "mold:mold")
    if(NOT (BOF3_LTO AND CMAKE_BUILD_TYPE STREQUAL "Release" AND (CMAKE_C_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID STREQUAL "GNU")))
        list(APPEND _bof3_ld_candidates "lld:ld.lld")
    endif()
    foreach(_bof3_ld_candidate IN LISTS _bof3_ld_candidates)
        string(REPLACE ":" ";" _bof3_ld_pair "${_bof3_ld_candidate}")
        list(GET _bof3_ld_pair 0 _bof3_ld_name)
        list(GET _bof3_ld_pair 1 _bof3_ld_bin)
        find_program(_bof3_ld_${_bof3_ld_name} "${_bof3_ld_bin}")
        if(_bof3_ld_${_bof3_ld_name})
            check_linker_flag(CXX "-fuse-ld=${_bof3_ld_name}" _bof3_ld_${_bof3_ld_name}_ok)
            if(_bof3_ld_${_bof3_ld_name}_ok)
                set(_bof3_fast_ld_flag "-fuse-ld=${_bof3_ld_name}")
                add_link_options("${_bof3_fast_ld_flag}")
                message(STATUS "bof3 fast linker: ${_bof3_ld_name}")
                break()
            endif()
        endif()
    endforeach()
endif()

if(
    BOF3_SPLIT_DWARF
    AND CMAKE_SYSTEM_NAME STREQUAL "Linux"
    AND NOT CMAKE_CROSSCOMPILING
    AND (CMAKE_C_COMPILER_ID STREQUAL "GNU" OR CMAKE_C_COMPILER_ID MATCHES "Clang")
)
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag("-gsplit-dwarf" _bof3_has_split_dwarf)
    if(_bof3_has_split_dwarf)
        add_compile_options($<$<CONFIG:Debug,RelWithDebInfo>:-gsplit-dwarf>)
        set(_bof3_split_dwarf_status "-gsplit-dwarf")
        check_cxx_compiler_flag("-gz=zstd" _bof3_has_gz_zstd)
        if(_bof3_has_gz_zstd)
            add_compile_options($<$<CONFIG:Debug,RelWithDebInfo>:-gz=zstd>)
            set(_bof3_split_dwarf_status "-gsplit-dwarf -gz=zstd")
        endif()
        message(STATUS "bof3 split dwarf: ${_bof3_split_dwarf_status}")
    else()
        message(STATUS "bof3 split dwarf: unsupported")
    endif()
endif()

if(
    BOF3_UNITY_BUILD
    AND NOT CMAKE_CXX_CLANG_TIDY
    AND NOT CMAKE_C_CLANG_TIDY
    AND CMAKE_BUILD_TYPE STREQUAL "Release"
)
    set(CMAKE_UNITY_BUILD ON)
endif()

set(BOF3_IPO_ENABLED FALSE)
if(BOF3_LTO AND NOT MINGW AND CMAKE_BUILD_TYPE STREQUAL "Release")
    include(CheckIPOSupported)
    check_ipo_supported(RESULT _bof3_ipo_supported OUTPUT _bof3_ipo_error)
    if(_bof3_ipo_supported)
        set(BOF3_IPO_ENABLED TRUE)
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

add_library(bof3_warnings INTERFACE)
target_compile_features(bof3_warnings INTERFACE cxx_std_23)
if(MSVC)
    target_compile_options(
        bof3_warnings
        INTERFACE
            $<$<COMPILE_LANGUAGE:C,CXX>:/W4 /WX /permissive->
            $<$<COMPILE_LANGUAGE:CXX>:/utf-8 /EHs-c- /GR->
    )
    target_compile_definitions(
        bof3_warnings
        INTERFACE
            _HAS_EXCEPTIONS=0
            _CRT_SECURE_NO_WARNINGS
            NOMINMAX
            WIN32_LEAN_AND_MEAN
    )
else()
    target_compile_options(
        bof3_warnings
        INTERFACE
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wformat=2 -Wnull-dereference -Wimplicit-fallthrough -Wundef -Wframe-larger-than=65536 -Werror>
            $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti -Wnon-virtual-dtor -Woverloaded-virtual>
    )
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(bof3_warnings INTERFACE $<$<COMPILE_LANGUAGE:C,CXX>:-Wsign-conversion -Wno-nullability-extension>)
    endif()
    set(_bof3_port_rel_flags
        -fno-omit-frame-pointer
        -ffunction-sections
        -fdata-sections
        $<IF:$<BOOL:$<TARGET_PROPERTY:ENHANCED_EXPORT_SYMBOLS>>,-fvisibility=default,-fvisibility=hidden>
    )
    if(NOT BOF3_PORT_ARCH STREQUAL "")
        list(APPEND _bof3_port_rel_flags "-march=${BOF3_PORT_ARCH}")
    endif()
    set(_bof3_pgo_compile_flags "")
    set(_bof3_pgo_link_flags "")
    if(_bof3_pgo_mode STREQUAL "GENERATE")
        set(_bof3_pgo_compile_flags "-fprofile-generate=${BOF3_PGO_DIR}")
        set(_bof3_pgo_link_flags "-fprofile-generate=${BOF3_PGO_DIR}")
    elseif(_bof3_pgo_mode STREQUAL "USE")
        set(
            _bof3_pgo_compile_flags
            "-fprofile-use=${BOF3_PGO_DIR}"
            -fprofile-correction
            -Wno-missing-profile
        )
        set(_bof3_pgo_link_flags "-fprofile-use=${BOF3_PGO_DIR}")
    endif()
    if(_bof3_pgo_compile_flags)
        list(APPEND _bof3_port_rel_flags ${_bof3_pgo_compile_flags})
        foreach(_bof3_pgo_flag IN LISTS _bof3_pgo_link_flags)
            add_link_options($<$<CONFIG:Release>:${_bof3_pgo_flag}>)
        endforeach()
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        list(APPEND _bof3_port_rel_flags -fno-semantic-interposition)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
            list(APPEND _bof3_port_rel_flags -fno-plt)
        endif()
    endif()
    target_compile_options(
        bof3_warnings
        INTERFACE
            $<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:${_bof3_port_rel_flags}>
            $<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:CXX>>:-fvisibility-inlines-hidden>
    )
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        include(CheckLinkerFlag)
        check_linker_flag(CXX "${_bof3_fast_ld_flag};-Wl,--gc-sections" _bof3_ld_gc_ok)
        if(_bof3_ld_gc_ok)
            add_link_options($<$<CONFIG:Release>:-Wl,--gc-sections>)
        endif()
        check_linker_flag(CXX "${_bof3_fast_ld_flag};-Wl,--icf=safe" _bof3_ld_icf_ok)
        if(_bof3_ld_icf_ok)
            add_link_options($<$<CONFIG:Release>:-Wl,--icf=safe>)
        endif()
    endif()
endif()

function(bof3_enable_hot_opt target)
    if(NOT TARGET "${target}" OR MSVC)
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
