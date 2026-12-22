# Toolchain acceleration (ccache/sccache, fast linker, split DWARF, unity build, PCH) and shared compiler warnings.

set(CMAKE_OPTIMIZE_DEPENDENCIES ON)

option(BOF3_CCACHE "Use ccache (or sccache fallback) compiler launcher when available" ON)
option(BOF3_UNITY_BUILD "Enable CMake UNITY_BUILD for faster Release/non-tidy builds" OFF)
option(BOF3_LTO "Enable IPO/LTO for Release builds when supported" ON)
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
    if(NOT _bof3_ccache)
        find_program(_bof3_ccache sccache)
    endif()
    if(_bof3_ccache)
        set(CMAKE_C_COMPILER_LAUNCHER "${_bof3_ccache}")
        set(CMAKE_CXX_COMPILER_LAUNCHER "${_bof3_ccache}")
    endif()
endif()

# BOF3_PCH=ON works with ccache when sloppiness=pch_defines,time_macros is configured.
# In AUTO mode, inspect ccache configuration rather than disabling PCH unconditionally.
if(_bof3_pch_mode STREQUAL "OFF")
    set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
elseif(_bof3_pch_mode STREQUAL "AUTO")
    set(_launcher_exe "")
    if(CMAKE_CXX_COMPILER_LAUNCHER)
        list(GET CMAKE_CXX_COMPILER_LAUNCHER 0 _launcher_exe)
    elseif(CMAKE_C_COMPILER_LAUNCHER)
        list(GET CMAKE_C_COMPILER_LAUNCHER 0 _launcher_exe)
    endif()
    if(_launcher_exe MATCHES "sccache")
        set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
    elseif(_launcher_exe MATCHES "ccache")
        execute_process(
            COMMAND "${_launcher_exe}" --get-config sloppiness
            OUTPUT_VARIABLE _ccache_sloppiness
            ERROR_QUIET
            RESULT_VARIABLE _ccache_sloppiness_rc
            OUTPUT_STRIP_TRAILING_WHITESPACE
        )
        if(
            NOT _ccache_sloppiness_rc EQUAL 0
            OR NOT _ccache_sloppiness MATCHES "pch_defines"
            OR NOT _ccache_sloppiness MATCHES "time_macros"
        )
            set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
        endif()
    endif()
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
    set(_bof3_ld_chosen "")
    foreach(_bof3_ld_candidate IN LISTS _bof3_ld_candidates)
        string(REPLACE ":" ";" _bof3_ld_pair "${_bof3_ld_candidate}")
        list(GET _bof3_ld_pair 0 _bof3_ld_name)
        list(GET _bof3_ld_pair 1 _bof3_ld_bin)
        find_program(_bof3_ld_${_bof3_ld_name} "${_bof3_ld_bin}")
        if(_bof3_ld_${_bof3_ld_name})
            check_linker_flag(CXX "-fuse-ld=${_bof3_ld_name}" _bof3_ld_${_bof3_ld_name}_ok)
            if(_bof3_ld_${_bof3_ld_name}_ok)
                set(_bof3_fast_ld_flag "-fuse-ld=${_bof3_ld_name}")
                set(_bof3_ld_chosen "${_bof3_ld_name} (${_bof3_ld_${_bof3_ld_name}})")
                add_link_options("${_bof3_fast_ld_flag}")
                break()
            endif()
        endif()
    endforeach()
    if(_bof3_ld_chosen)
        message(STATUS "Fast linker: ${_bof3_ld_chosen}")
    else()
        message(STATUS "Fast linker: default (no supported mold/lld found)")
    endif()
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
        message(STATUS "Split DWARF: ${_bof3_split_dwarf_status}")
    else()
        message(STATUS "Split DWARF: unsupported")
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
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wformat=2 -Wnull-dereference -Wimplicit-fallthrough -Wundef -Werror>
            $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti -Wnon-virtual-dtor -Woverloaded-virtual>
    )
    if(NOT EMSCRIPTEN)
        target_compile_options(
            bof3_warnings
            INTERFACE
                $<$<COMPILE_LANGUAGE:C,CXX>:-Wframe-larger-than=65536>
        )
    endif()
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
