# Options, version/build metadata, decomp discovery, and Emscripten helpers.
# Invoked with -P during builds to refresh build_commit.h without reconfiguring.

if(CMAKE_SCRIPT_MODE_FILE)
    function(_bof3_read_git out_var dir explicit_val)
        set(_val "${explicit_val}")
        if(_val STREQUAL "" AND NOT dir STREQUAL "" AND EXISTS "${dir}")
            set(_git "${GIT_EXECUTABLE}")
            if(_git STREQUAL "")
                find_program(_git git)
            endif()
            if(_git)
                execute_process(COMMAND "${_git}" -C "${dir}" rev-parse --verify HEAD
                    OUTPUT_VARIABLE _val OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE _rc)
                if(NOT _rc EQUAL 0)
                    set(_val "")
                endif()
            endif()
        endif()
        if(_val STREQUAL "")
            set(_val "unknown")
        endif()
        set(${out_var} "${_val}" PARENT_SCOPE)
    endfunction()
    _bof3_read_git(_commit "${SOURCE_DIR}" "${BUILD_COMMIT}")
    _bof3_read_git(_decomp "${DECOMP_DIR}" "${DECOMP_COMMIT}")
    string(SUBSTRING "${_commit}" 0 7 _short)
    string(SUBSTRING "${_decomp}" 0 7 _decomp_short)
    set(_content "#pragma once\n#define ENHANCED_GIT_COMMIT \"${_short}\"\n#define ENHANCED_GIT_COMMIT_FULL \"${_commit}\"\n#define DECOMP_GIT_COMMIT \"${_decomp_short}\"\n#define DECOMP_GIT_COMMIT_FULL \"${_decomp}\"\n")
    set(_prev "")
    if(EXISTS "${HEADER}")
        file(READ "${HEADER}" _prev)
    endif()
    if(NOT _prev STREQUAL _content)
        get_filename_component(_dir "${HEADER}" DIRECTORY)
        file(MAKE_DIRECTORY "${_dir}")
        file(WRITE "${HEADER}" "${_content}")
    endif()
    return()
endif()

set(BOF3_PACKAGE_VERSION "" CACHE STRING "Optional release version (including prerelease suffixes)")
set(ENHANCED_DISPLAY_VERSION "${PROJECT_VERSION}")
if(NOT BOF3_PACKAGE_VERSION STREQUAL "")
    if(NOT BOF3_PACKAGE_VERSION MATCHES "^[0-9]+(\\.[0-9]+)+(-[A-Za-z0-9]+([.-][A-Za-z0-9]+)*)?$")
        message(FATAL_ERROR "Invalid BOF3_PACKAGE_VERSION: ${BOF3_PACKAGE_VERSION}")
    endif()
    set(ENHANCED_DISPLAY_VERSION "${BOF3_PACKAGE_VERSION}")
endif()

set(BOF3_BUILD_COMMIT "" CACHE STRING "Full Git commit SHA embedded in build info (defaults to HEAD)")
function(bof3_resolve_build_info)
    set(ENHANCED_GIT_EXECUTABLE "" PARENT_SCOPE)
    if(BOF3_BUILD_COMMIT STREQUAL "")
        find_package(Git QUIET)
        if(GIT_FOUND)
            set(ENHANCED_GIT_EXECUTABLE "${GIT_EXECUTABLE}" PARENT_SCOPE)
        endif()
    endif()
    set(ENHANCED_BUILD_TYPE_EXPR "$<IF:$<BOOL:${CMAKE_BUILD_TYPE}>,${CMAKE_BUILD_TYPE},$<CONFIG>>" PARENT_SCOPE)
    set(ENHANCED_COMPILER_STRING "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}" PARENT_SCOPE)
    set(ENHANCED_BUILD_TARGET "${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR}" PARENT_SCOPE)
endfunction()

# Decomp checkout discovery and configure-depends wiring.
set(BOF3_GAME "AUTO" CACHE STRING "Build game from decomp: AUTO, ON, or OFF")
set_property(CACHE BOF3_GAME PROPERTY STRINGS AUTO ON OFF)
set(BOF3_DECOMP_DIR "" CACHE PATH "Path to bof3-decomp checkout (default: third_party/bof3-decomp)")
string(TOUPPER "${BOF3_GAME}" _bof3_game_mode)
if(_bof3_game_mode MATCHES "^(ON|TRUE|1)$")
    set(_bof3_game_mode "ON")
elseif(_bof3_game_mode MATCHES "^(OFF|FALSE|0)$")
    set(_bof3_game_mode "OFF")
elseif(NOT _bof3_game_mode STREQUAL "AUTO")
    message(FATAL_ERROR "Invalid BOF3_GAME='${BOF3_GAME}'; expected AUTO, ON, or OFF")
endif()

if(BOF3_DECOMP_DIR STREQUAL "")
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/bof3-decomp/cmake/native.cmake")
        get_filename_component(_bof3_decomp_resolved "${CMAKE_CURRENT_SOURCE_DIR}/third_party/bof3-decomp" ABSOLUTE)
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../decomp/cmake/native.cmake")
        get_filename_component(_bof3_decomp_resolved "${CMAKE_CURRENT_SOURCE_DIR}/../decomp" ABSOLUTE)
    else()
        get_filename_component(_bof3_decomp_resolved "${CMAKE_CURRENT_SOURCE_DIR}/third_party/bof3-decomp" ABSOLUTE)
    endif()
else()
    get_filename_component(_bof3_decomp_resolved "${BOF3_DECOMP_DIR}" ABSOLUTE)
endif()

set(_bof3_native_cmake "${_bof3_decomp_resolved}/cmake/native.cmake")
set(HAS_DECOMP FALSE)
if(EXISTS "${_bof3_native_cmake}")
    set(HAS_DECOMP TRUE)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_bof3_native_cmake}")
endif()
if(EXISTS "${_bof3_decomp_resolved}/.git")
    set(_gd "${_bof3_decomp_resolved}/.git")
    if(NOT IS_DIRECTORY "${_gd}")
        file(READ "${_gd}" _gf)
        if(_gf MATCHES "gitdir:[ \t]*([^\r\n]+)")
            get_filename_component(_gd "${CMAKE_MATCH_1}" ABSOLUTE BASE_DIR "${_bof3_decomp_resolved}")
        endif()
    endif()
    if(EXISTS "${_gd}/HEAD")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_gd}/HEAD")
    endif()
endif()

if(NOT _bof3_game_mode STREQUAL "OFF" AND NOT HAS_DECOMP)
    file(GLOB _de "${_bof3_decomp_resolved}/*")
    if(_bof3_game_mode STREQUAL "ON")
        message(FATAL_ERROR "No decomp at ${_bof3_decomp_resolved}: set -DBOF3_DECOMP_DIR to a checkout holding cmake/native.cmake")
    elseif(_de)
        message(FATAL_ERROR "Decomp directory ${_bof3_decomp_resolved} exists but lacks cmake/native.cmake. Run 'make sync' or pass -DBOF3_GAME=OFF.")
    endif()
endif()

set(ENHANCED_BUILD_GAME FALSE)
if(NOT _bof3_game_mode STREQUAL "OFF" AND HAS_DECOMP)
    set(ENHANCED_BUILD_GAME TRUE)
endif()
message(STATUS "bof3 game target: ${ENHANCED_BUILD_GAME} (BOF3_GAME=${_bof3_game_mode}, decomp=${_bof3_decomp_resolved})")

# Feature options and platform defaults.
option(BOF3_ANDROID_APP "Build shared libraries for the Android SDL activity" OFF)
if(BOF3_ANDROID_APP AND NOT ANDROID)
    message(FATAL_ERROR "BOF3_ANDROID_APP requires the Android NDK toolchain")
endif()
option(BOF3_SDL "Build SDL3 desktop providers and applications" ON)
option(BOF3_ENHANCED "Build the Enhanced desktop application" ON)
option(BOF3_RETROACHIEVEMENTS "Build RetroAchievements integration with rcheevos" OFF)
option(BOF3_SIM "Build optional simulation harness library (src/engine/runtime)" ON)
option(BOF3_USE_PHYSFS "Use PhysFS for AssetSource VFS (falls back to built-in VFS)" ON)
option(BOF3_TRACY "Enable Tracy profiler instrumentation when installed" OFF)
option(BOF3_SAVE_STATES "Build rewind, save-state slots, suspend, crash backup and area autosave" OFF)
set(BOF3_DEPS_CACHE "" CACHE PATH "Optional shared offline dependency cache directory")
set(BOF3_LINK_POLICY "PORTABLE" CACHE STRING "Dependency linking policy: PORTABLE or SYSTEM")
set_property(CACHE BOF3_LINK_POLICY PROPERTY STRINGS PORTABLE SYSTEM)
string(TOUPPER "${BOF3_LINK_POLICY}" _bof3_link_policy)
if(NOT _bof3_link_policy MATCHES "^(PORTABLE|SYSTEM)$")
    message(FATAL_ERROR "Invalid BOF3_LINK_POLICY='${BOF3_LINK_POLICY}'; expected PORTABLE or SYSTEM")
endif()
set(BOF3_USE_SYSTEM_LIBS OFF)
if(_bof3_link_policy STREQUAL "SYSTEM")
    set(BOF3_USE_SYSTEM_LIBS ON)
endif()

set(_desktop_mods OFF)
if(ENHANCED_BUILD_GAME AND BOF3_ENHANCED AND BOF3_SDL AND CMAKE_SYSTEM_NAME MATCHES "^(Windows|Darwin|Linux)$")
    set(_desktop_mods ON)
endif()
option(BOF3_PK4 "Enable read-only PK4 mounts in Enhanced" ${_desktop_mods})
option(BOF3_TEXTURE_PACK "Read texture, material, lighting and spell overrides from packs" ON)

set(ENHANCED_SHARED_GAME_MODULE OFF)
if(ENHANCED_BUILD_GAME AND BOF3_SDL AND NOT IOS AND NOT EMSCRIPTEN
   AND (BOF3_ANDROID_APP OR CMAKE_SYSTEM_NAME MATCHES "^(Windows|Darwin|Linux)$"))
    set(ENHANCED_SHARED_GAME_MODULE ON)
endif()

option(BOF3_HOT_RELOAD_MODULES "Build hot-reloadable engine subsystem shared modules (ui_overlay, tex_upscale)" OFF)
set(ENHANCED_HOT_RELOAD_MODULES OFF)
if(BOF3_HOT_RELOAD_MODULES AND ENHANCED_SHARED_GAME_MODULE AND NOT ANDROID)
    set(ENHANCED_HOT_RELOAD_MODULES ON)
endif()

# Emscripten / WebAssembly defaults and helper.
if(EMSCRIPTEN)
    option(BOF3_WASM_OPT "Optimize Release WebAssembly outputs with wasm-opt" ON)
    option(BOF3_WASM_THREADS "Enable WebAssembly threads" ON)
    set(BOF3_USE_LIBCURL OFF CACHE BOOL "Disabled on WebAssembly" FORCE)
    set(BOF3_RETROACHIEVEMENTS OFF CACHE BOOL "Disabled on WebAssembly" FORCE)
    set(BOF3_USE_PHYSFS OFF CACHE BOOL "Disabled on WebAssembly" FORCE)
    set(BOF3_FAST_LINKER OFF CACHE BOOL "Not applicable to wasm-ld" FORCE)
    set(BOF3_SPLIT_DWARF OFF CACHE BOOL "Not applicable to WebAssembly" FORCE)
    set(BOF3_LTO OFF CACHE BOOL "Managed by Emscripten flags" FORCE)
    set(ENHANCED_SHARED_GAME_MODULE OFF)
    if(BOF3_WASM_THREADS)
        # Threads change the wasm ABI (atomics, shared memory), so every object must agree.
        string(APPEND CMAKE_C_FLAGS " -pthread")
        string(APPEND CMAKE_CXX_FLAGS " -pthread")
        add_link_options(-pthread)
    endif()
    if(NOT CMAKE_CROSSCOMPILING_EMULATOR)
        find_program(_bof3_node node HINTS "$ENV{EMSDK_NODE}")
        if(_bof3_node)
            set(CMAKE_CROSSCOMPILING_EMULATOR "${_bof3_node}" CACHE FILEPATH "Node.js runner for WebAssembly tests")
        endif()
    endif()
    find_program(BOF3_WASM_OPT_EXECUTABLE wasm-opt)
endif()

# Flags for first-party code only. Every first-party target links project_warnings, which carries this
# target, so third_party/ targets never inherit them.
add_library(project_options INTERFACE)
target_compile_definitions(project_options INTERFACE ENHANCED_SAVE_STATES=$<BOOL:${BOF3_SAVE_STATES}>)

function(bof3_configure_wasm_executable target)
    if(NOT EMSCRIPTEN)
        return()
    endif()
    cmake_parse_arguments(ARG "BROWSER" "" "" ${ARGN})
    set(_opts -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=2097152 -Wl,--fatal-warnings)
    if(BOF3_WASM_THREADS)
        list(APPEND _opts -sPTHREAD_POOL_SIZE=8 -sGROWABLE_ARRAYBUFFERS=1)
    endif()
    if(ARG_BROWSER)
        # Browser builds require the Asyncify streaming filesystem adapter (bof3Streaming)
        # for local File.slice() and Studio byte-range streaming without 700 MiB MEMFS copies.
        if(NOT CMAKE_EXE_LINKER_FLAGS MATCHES "wasm_fs[.]js")
            find_program(BOF3_ESBUILD esbuild
                HINTS "${PROJECT_SOURCE_DIR}/web/node_modules/.bin"
                NO_CMAKE_FIND_ROOT_PATH)
            find_program(BOF3_TSC tsc
                HINTS "${PROJECT_SOURCE_DIR}/web/node_modules/.bin"
                NO_CMAKE_FIND_ROOT_PATH)
            set(_web "${PROJECT_SOURCE_DIR}/web")
            set(_adapter "${CMAKE_CURRENT_BINARY_DIR}/web/wasm_fs.js")
            if(BOF3_ESBUILD)
                add_custom_command(OUTPUT "${_adapter}"
                    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/web"
                    COMMAND "${BOF3_ESBUILD}" "${_web}/wasm_fs.ts" --target=es2022 "--outfile=${_adapter}"
                    DEPENDS "${_web}/wasm_fs.ts" VERBATIM)
            elseif(BOF3_TSC)
                add_custom_command(OUTPUT "${_adapter}"
                    COMMAND "${BOF3_TSC}" -p "${_web}/tsconfig.json" --outDir "${CMAKE_CURRENT_BINARY_DIR}/web"
                    DEPENDS "${_web}/tsconfig.json" "${_web}/wasm_fs.ts" VERBATIM)
            else()
                message(FATAL_ERROR
                    "Browser WebAssembly builds require esbuild or tsc to compile web/wasm_fs.ts "
                    "into --js-library=wasm_fs.js (run 'npm --prefix web ci' or install esbuild).")
            endif()
            target_sources(${target} PRIVATE "${_adapter}")
            set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${_adapter}")
            list(APPEND _opts "--js-library=${_adapter}")
        endif()
        set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${PROJECT_SOURCE_DIR}/web/index.html")
        # Proven non-yielding hot render, audio DSP, UI, codec, and math paths excluded from
        # Asyncify unwind/rewind instrumentation (yield points live only in psx::YieldAtVSync,
        # minicoro fibers, and platform::net HTTP fetch).
        set(_asyncify_remove
            "psx::SPU::*"
            "psx::XaDecoder::*"
            "psx::AudioRingResampler::*"
            "psx::PullStudioSamples*"
            "platform::gfx::*"
            "platform::audio::*"
            "platform::input::*"
            "ui::*"
            "core::math::*"
            "core::hash::*"
            "core::memory::*"
            "core::string::*"
            "core::i18n::*"
            "scaling::*"
            "bof3::DecodeEmiLz77*"
            "stbtt_*"
            "stbi_*"
            "LZ4_*"
            "md_*")
        string(JOIN "," _asyncify_remove_csv ${_asyncify_remove})
        list(APPEND _opts -sFETCH=1 -sFETCH_STREAMING=1 -sASYNCIFY=1 -sASYNCIFY_STACK_SIZE=65536
            "-sASYNCIFY_REMOVE=[${_asyncify_remove_csv}]"
            -sINITIAL_MEMORY=134217728 -sINVOKE_RUN=0 -sEXIT_RUNTIME=0 -sUSE_WEBGL2=1
            -sFULL_ES3=1 -lidbfs.js -sFORCE_FILESYSTEM=1 "-sDEFAULT_LIBRARY_FUNCS_TO_INCLUDE=$Browser"
            "--shell-file=${PROJECT_SOURCE_DIR}/web/index.html"
            "-sEXPORTED_RUNTIME_METHODS=[\"FS\",\"IDBFS\",\"HEAPU8\",\"HEAPF32\",\"ccall\",\"cwrap\",\"callMain\",\"addRunDependency\",\"removeRunDependency\",\"UTF8ToString\"]")
        set_target_properties(${target} PROPERTIES SUFFIX ".html")
    else()
        list(APPEND _opts -sINITIAL_MEMORY=67108864 -sEXIT_RUNTIME=1 -sNODERAWFS=1 -sENVIRONMENT=node)
        set_target_properties(${target} PROPERTIES SUFFIX ".js")
    endif()
    target_compile_options(${target} PRIVATE -msimd128)
    target_link_options(${target} PRIVATE ${_opts} $<$<CONFIG:Debug>:-O0>)
    if(BOF3_WASM_OPT AND BOF3_WASM_OPT_EXECUTABLE AND CMAKE_BUILD_TYPE STREQUAL "Release")
        set(_wf -O3 --enable-bulk-memory --enable-sign-ext --enable-mutable-globals --enable-nontrapping-float-to-int --enable-simd)
        if(BOF3_WASM_THREADS)
            list(APPEND _wf --enable-threads)
        endif()
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND "${BOF3_WASM_OPT_EXECUTABLE}" ${_wf} "$<TARGET_FILE_DIR:${target}>/$<TARGET_FILE_BASE_NAME:${target}>.wasm"
                -o "$<TARGET_FILE_DIR:${target}>/$<TARGET_FILE_BASE_NAME:${target}>.wasm"
            COMMENT "Optimizing ${target}.wasm with wasm-opt" VERBATIM)
    endif()
endfunction()
