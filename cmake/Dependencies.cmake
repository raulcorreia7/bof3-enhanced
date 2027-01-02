# Third-party dependency resolution with interface header verification suspended.

set(_saved_verify_headers "${CMAKE_VERIFY_INTERFACE_HEADER_SETS}")
set(CMAKE_VERIFY_INTERFACE_HEADER_SETS OFF)

function(_bof3_find_system_dep pkg ver pc_spec pc_prefix alias_target)
    if(NOT BOF3_USE_SYSTEM_LIBS)
        return()
    endif()
    find_package("${pkg}" ${ver} CONFIG QUIET)
    if(NOT TARGET "${alias_target}" AND NOT "${pc_spec}" STREQUAL "")
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules("${pc_prefix}" IMPORTED_TARGET QUIET "${pc_spec}")
            if(TARGET "PkgConfig::${pc_prefix}")
                add_library("${alias_target}" ALIAS "PkgConfig::${pc_prefix}")
            endif()
        endif()
    endif()
endfunction()

# Resolves libzip (system package/pkg-config when BOF3_USE_SYSTEM_LIBS=ON, else vendored static build).
function(bof3_ensure_libzip)
    if(TARGET libzip::zip)
        return()
    endif()
    if(WIN32 AND NOT BOF3_USE_SYSTEM_LIBS)
        set(ZLIB_USE_STATIC_LIBS ON)
    endif()
    find_package(ZLIB REQUIRED)
    _bof3_find_system_dep(libzip 1.10 "libzip>=1.10" LIBZIP libzip::zip)
    if(TARGET libzip::zip)
        set(BOF3_DEP_SOURCE_LIBZIP "system" CACHE INTERNAL "")
        return()
    endif()
    set(libzip_SOURCE_DIR "${PROJECT_SOURCE_DIR}/third_party/libzip")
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
        add_subdirectory("${libzip_SOURCE_DIR}" "${PROJECT_BINARY_DIR}/libzip" SYSTEM EXCLUDE_FROM_ALL)
        if(NOT WIN32)
            set_source_files_properties(
                "${libzip_SOURCE_DIR}/lib/zip_progress.c"
                "${libzip_SOURCE_DIR}/lib/zip_source_pkware_decode.c"
                "${libzip_SOURCE_DIR}/lib/zip_source_pkware_encode.c"
                TARGET_DIRECTORY zip
                PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON
            )
            set_target_properties(zip PROPERTIES UNITY_BUILD ON UNITY_BUILD_BATCH_SIZE 24)
        endif()
    endblock()
    if(MINGW)
        # Older MinGW headers only provide MAXDWORD.
        include(CheckCXXSymbolExists)
        check_cxx_symbol_exists(DWORD_MAX "windows.h" ENHANCED_HAVE_DWORD_MAX)
        if(NOT ENHANCED_HAVE_DWORD_MAX)
            target_compile_definitions(zip PRIVATE DWORD_MAX=MAXDWORD)
        endif()
    endif()
    set(BOF3_DEP_SOURCE_LIBZIP "vendored" CACHE INTERNAL "")
endfunction()

set(BOF3_DEP_SOURCE_PHYSFS "off" CACHE INTERNAL "")
set(BOF3_DEP_SOURCE_LIBZIP "off" CACHE INTERNAL "")
set(BOF3_DEP_SOURCE_TOML "vendored" CACHE INTERNAL "")
set(BOF3_DEP_SOURCE_MD4C "off" CACHE INTERNAL "")
set(BOF3_DEP_SOURCE_SDL3 "off" CACHE INTERNAL "")
set(BOF3_DEP_SOURCE_LZ4 "off" CACHE INTERNAL "")
set(BOF3_DEP_SOURCE_MIMALLOC "off" CACHE INTERNAL "")

set(ENHANCED_HAS_PHYSFS FALSE)
if(BOF3_ENHANCED OR BUILD_TESTING)
    if(BOF3_USE_PHYSFS)
        if(BOF3_USE_SYSTEM_LIBS)
            _bof3_find_system_dep(PhysFS 3.2 "physfs>=3.2" PHYSFS_PC PhysFS::PhysFS)
            if(NOT TARGET PhysFS::PhysFS AND NOT TARGET PhysFS::PhysFS-static)
                find_package(PhysFS 3.2 QUIET)
            endif()
            if(TARGET PhysFS::PhysFS OR TARGET PhysFS::PhysFS-static OR PHYSFS_LIBRARY)
                set(BOF3_DEP_SOURCE_PHYSFS "system" CACHE INTERNAL "")
            endif()
        endif()
        if(NOT TARGET PhysFS::PhysFS AND NOT TARGET PhysFS::PhysFS-static AND NOT PHYSFS_LIBRARY)
            if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/physfs/CMakeLists.txt")
                # Static vendored build so portable releases need no system libphysfs.
                add_subdirectory(
                    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/physfs"
                    "${CMAKE_CURRENT_BINARY_DIR}/physfs"
                    SYSTEM
                    EXCLUDE_FROM_ALL
                )
                if(TARGET physfs-static)
                    set_target_properties(physfs-static PROPERTIES UNITY_BUILD OFF)
                endif()
                set(BOF3_DEP_SOURCE_PHYSFS "vendored" CACHE INTERNAL "")
            else()
                find_package(PhysFS CONFIG QUIET)
                if(NOT PhysFS_FOUND AND NOT TARGET PhysFS::PhysFS AND NOT TARGET PhysFS::PhysFS-static)
                    find_package(PhysFS QUIET)
                endif()
                if(TARGET PhysFS::PhysFS OR TARGET PhysFS::PhysFS-static OR PHYSFS_LIBRARY)
                    set(BOF3_DEP_SOURCE_PHYSFS "system" CACHE INTERNAL "")
                endif()
            endif()
        endif()
        if(TARGET PhysFS::PhysFS OR TARGET PhysFS::PhysFS-static OR PHYSFS_LIBRARY)
            set(ENHANCED_HAS_PHYSFS TRUE)
        else()
            message(STATUS "PhysFS not found; using built-in AssetSource VFS fallback")
        endif()
    endif()
endif()

# libzip 1.12.1 (BSD-3-Clause) reads PK4 packs. third_party/vendor.toml records the vendored sources.
if(BOF3_PK4 AND BOF3_ENHANCED)
    bof3_ensure_libzip()
endif()

_bof3_find_system_dep(tomlplusplus 3.4 "" "" tomlplusplus::tomlplusplus)
if(BOF3_SDL)
    _bof3_find_system_dep(SDL3 3.4.20 "sdl3>=3.4.20" SDL3_PC SDL3::SDL3)
endif()

add_library(tomlpp INTERFACE)
if(BOF3_USE_SYSTEM_LIBS AND TARGET tomlplusplus::tomlplusplus)
    target_link_libraries(tomlpp INTERFACE tomlplusplus::tomlplusplus)
    set(BOF3_DEP_SOURCE_TOML "system" CACHE INTERNAL "")
else()
    target_include_directories(
        tomlpp
        SYSTEM
        INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/tomlplusplus/include"
    )
    set(BOF3_DEP_SOURCE_TOML "vendored" CACHE INTERNAL "")
endif()

add_library(minicoro INTERFACE)
target_include_directories(
    minicoro
    SYSTEM
    INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/minicoro"
)

add_library(ankerl_unordered_dense INTERFACE)
target_include_directories(
    ankerl_unordered_dense
    SYSTEM
    INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/unordered_dense/include"
)
if(EMSCRIPTEN)
    # Vendored unordered_dense.h calls unqualified abort() under -fno-exceptions without including <stdlib.h>.
    target_compile_options(ankerl_unordered_dense INTERFACE "SHELL:-include stdlib.h")
endif()
add_library(ankerl::unordered_dense ALIAS ankerl_unordered_dense)

add_library(wuffs_headers INTERFACE)
target_include_directories(
    wuffs_headers
    SYSTEM
    INTERFACE "${PROJECT_SOURCE_DIR}/third_party/wuffs"
)
add_library(wuffs::wuffs ALIAS wuffs_headers)

add_library(yyjson STATIC "${CMAKE_CURRENT_SOURCE_DIR}/third_party/yyjson/yyjson.c")
set_target_properties(
    yyjson
    PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        POSITION_INDEPENDENT_CODE ON
        UNITY_BUILD OFF
)
target_include_directories(yyjson SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/third_party/yyjson")
if(MSVC)
    target_compile_options(yyjson PRIVATE /W0)
else()
    target_compile_options(yyjson PRIVATE -w)
endif()
target_link_libraries(yyjson PRIVATE project_hot_opt)
add_library(yyjson::yyjson ALIAS yyjson)

set(BOF3_ALLOCATOR "auto" CACHE STRING "Memory allocator for top-level executable: auto, mimalloc, or system")
set_property(CACHE BOF3_ALLOCATOR PROPERTY STRINGS auto mimalloc system)
string(TOLOWER "${BOF3_ALLOCATOR}" _bof3_allocator)
if(NOT _bof3_allocator MATCHES "^(auto|mimalloc|system)$")
    message(FATAL_ERROR "Invalid BOF3_ALLOCATOR='${BOF3_ALLOCATOR}'; expected auto, mimalloc, or system")
endif()
set(_bof3_has_sanitizer FALSE)
if("${CMAKE_C_FLAGS} ${CMAKE_CXX_FLAGS}" MATCHES "-fsanitize=")
    set(_bof3_has_sanitizer TRUE)
endif()
set(_bof3_use_mimalloc FALSE)
if(NOT _bof3_has_sanitizer AND NOT MINGW AND NOT WIN32 AND NOT ANDROID AND NOT EMSCRIPTEN AND NOT IOS
   AND CMAKE_SYSTEM_NAME MATCHES "^(Linux|Darwin)$")
    if(_bof3_allocator STREQUAL "mimalloc" OR (_bof3_allocator STREQUAL "auto" AND CMAKE_BUILD_TYPE STREQUAL "Release"))
        set(_bof3_use_mimalloc TRUE)
    endif()
endif()
if(_bof3_use_mimalloc AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/mimalloc/CMakeLists.txt")
    block()
        set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
        set(MI_BUILD_SHARED OFF)
        set(MI_BUILD_STATIC ON)
        set(MI_BUILD_OBJECT OFF)
        set(MI_BUILD_TESTS OFF)
        set(MI_INSTALL_TOPLEVEL OFF)
        set(MI_OVERRIDE ON)
        set(CMAKE_UNITY_BUILD OFF)
        add_subdirectory(
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/mimalloc"
            "${CMAKE_CURRENT_BINARY_DIR}/mimalloc"
            SYSTEM
            EXCLUDE_FROM_ALL
        )
    endblock()
    if(TARGET mimalloc-static)
        if(MSVC)
            target_compile_options(mimalloc-static PRIVATE /W0)
        else()
            target_compile_options(mimalloc-static PRIVATE -w)
        endif()
        bof3_disable_ipo(mimalloc-static)
        set(BOF3_DEP_SOURCE_MIMALLOC "vendored" CACHE INTERNAL "")
    endif()
endif()

# Always link the single resolved md4c target (never mix system headers with a fetched library;
# MD_SPAN_INS shifts MD_SPAN_DEL between md4c 0.5.x and 0.6.x).
set(BOF3_MD4C_TARGET "")
if(BOF3_ENHANCED AND BOF3_SDL)
    _bof3_find_system_dep(md4c "" md4c MD4C md4c::md4c)
    if(TARGET md4c::md4c)
        set(BOF3_MD4C_TARGET md4c::md4c)
        set(BOF3_DEP_SOURCE_MD4C "system" CACHE INTERNAL "")
    endif()
    if(NOT BOF3_MD4C_TARGET)
        include(FetchContent)
        set(_md4c_local "")
        if(FETCHCONTENT_SOURCE_DIR_MD4C)
            set(_md4c_local "${FETCHCONTENT_SOURCE_DIR_MD4C}")
        elseif(BOF3_DEPS_CACHE AND EXISTS "${BOF3_DEPS_CACHE}/md4c/CMakeLists.txt")
            set(_md4c_local "${BOF3_DEPS_CACHE}/md4c")
        endif()
        block()
            set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
            set(BUILD_MD2HTML_EXECUTABLE OFF)
            set(BUILD_SHARED_LIBS OFF)
            set(CMAKE_POSITION_INDEPENDENT_CODE ON)
            if(_md4c_local)
                FetchContent_Declare(md4c SOURCE_DIR "${_md4c_local}" SYSTEM)
            else()
                FetchContent_Declare(
                    md4c
                    URL "https://github.com/mity/md4c/archive/refs/tags/release-0.5.2.tar.gz"
                    URL_HASH SHA256=55d0111d48fb11883aaee91465e642b8b640775a4d6993c2d0e7a8092758ef21
                    SYSTEM
                )
            endif()
            FetchContent_MakeAvailable(md4c)
            if(TARGET md4c)
                target_include_directories(
                    md4c SYSTEM PUBLIC "$<BUILD_INTERFACE:${md4c_SOURCE_DIR}/src>"
                )
            endif()
        endblock()
        if(TARGET md4c)
            if(MSVC)
                target_compile_options(md4c PRIVATE /W0)
            else()
                target_compile_options(md4c PRIVATE -w)
            endif()
            set(BOF3_MD4C_TARGET md4c)
            set(BOF3_DEP_SOURCE_MD4C "fetched" CACHE INTERNAL "")
        endif()
    endif()
    if(NOT BOF3_MD4C_TARGET)
        message(FATAL_ERROR "md4c target could not be resolved for overlay Markdown rendering")
    endif()
endif()

option(BOF3_ENABLE_RMLUI "Enable RmlUi declarative UI overlay provider when available" ON)
set(BOF3_RMLUI_SOURCE_DIR "" CACHE PATH "Optional local RmlUi 6.x source tree")
set(UI_HAS_RMLUI FALSE)
set(BOF3_DEP_SOURCE_RMLUI "disabled" CACHE INTERNAL "")
if(BOF3_ENABLE_RMLUI AND BOF3_ENHANCED AND BOF3_SDL)
    set(_rmlui_dir "")
    if(BOF3_RMLUI_SOURCE_DIR AND EXISTS "${BOF3_RMLUI_SOURCE_DIR}/Include/RmlUi/Core.h")
        set(_rmlui_dir "${BOF3_RMLUI_SOURCE_DIR}")
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/rmlui/Include/RmlUi/Core.h")
        set(_rmlui_dir "${CMAKE_CURRENT_SOURCE_DIR}/third_party/rmlui")
    elseif(BOF3_DEPS_CACHE AND EXISTS "${BOF3_DEPS_CACHE}/rmlui/Include/RmlUi/Core.h")
        set(_rmlui_dir "${BOF3_DEPS_CACHE}/rmlui")
    endif()
    if(_rmlui_dir)
        file(
            GLOB _rmlui_core_srcs CONFIGURE_DEPENDS
            "${_rmlui_dir}/Source/Core/*.cpp"
            "${_rmlui_dir}/Source/Core/Elements/*.cpp"
            "${_rmlui_dir}/Source/Core/Layout/*.cpp"
        )
        add_library(rmlui_core STATIC ${_rmlui_core_srcs})
        add_library(RmlUi::Core ALIAS rmlui_core)
        set_target_properties(rmlui_core PROPERTIES POSITION_INDEPENDENT_CODE ON UNITY_BUILD OFF)
        target_compile_features(rmlui_core PUBLIC cxx_std_17)
        target_include_directories(
            rmlui_core
            SYSTEM PUBLIC "${_rmlui_dir}/Include"
            PRIVATE "${_rmlui_dir}/Source/Core"
        )
        target_compile_definitions(rmlui_core PUBLIC RMLUI_STATIC_LIB RMLUI_NO_THIRDPARTY_CONTAINERS)
        if(MSVC)
            target_compile_options(rmlui_core PRIVATE /W0 /EHs-c- /GR-)
        else()
            target_compile_options(rmlui_core PRIVATE -w -fno-exceptions -fno-rtti)
        endif()
        set(UI_HAS_RMLUI TRUE)
        set(BOF3_DEP_SOURCE_RMLUI "local" CACHE INTERNAL "")
    else()
        find_package(RmlUi CONFIG QUIET)
        if(TARGET RmlUi::Core)
            set(UI_HAS_RMLUI TRUE)
            set(BOF3_DEP_SOURCE_RMLUI "system" CACHE INTERNAL "")
        else()
            set(BOF3_DEP_SOURCE_RMLUI "fallback" CACHE INTERNAL "")
            message(STATUS "RmlUi not found; using native canvas overlay provider fallback")
        endif()
    endif()
endif()

set(BOF3_SDL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/SDL" CACHE PATH "SDL3 source tree")
set(BOF3_PSYZ_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/psyz" CACHE PATH "PsyZ source tree")
set(_bof3_sdl_dir "")
if(EXISTS "${BOF3_SDL_DIR}/CMakeLists.txt")
    set(_bof3_sdl_dir "${BOF3_SDL_DIR}")
endif()

set(ENHANCED_HAS_SDL FALSE)
if(BOF3_SDL AND BOF3_USE_SYSTEM_LIBS AND TARGET SDL3::SDL3)
    set(ENHANCED_HAS_SDL TRUE)
    set(BOF3_DEP_SOURCE_SDL3 "system" CACHE INTERNAL "")
elseif(BOF3_SDL AND _bof3_sdl_dir)
    set(ENHANCED_HAS_SDL TRUE)
    set(BOF3_DEP_SOURCE_SDL3 "vendored" CACHE INTERNAL "")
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
        set(SDL_OPENGLES ON CACHE BOOL "" FORCE)
    endif()
    if(EMSCRIPTEN)
        set(SDL_OPENGLES ON CACHE BOOL "" FORCE)
    endif()
    block()
        set(CMAKE_UNITY_BUILD OFF)
        add_subdirectory("${_bof3_sdl_dir}" "${CMAKE_CURRENT_BINARY_DIR}/third_party/SDL" SYSTEM EXCLUDE_FROM_ALL)
    endblock()
endif()
if(BOF3_PK4 AND BOF3_ENHANCED AND ENHANCED_HAS_SDL AND BOF3_TEXTURE_PACK AND NOT TARGET sdk::modern_abi)
    include(FetchContent)
    block()
        set(BOF3_SDK_BUILD_FACADE OFF)
        set(BUILD_TESTING OFF)
        if(BOF3_DEPS_CACHE AND EXISTS "${BOF3_DEPS_CACHE}/bof3-sdk/CMakeLists.txt" AND NOT FETCHCONTENT_SOURCE_DIR_BOF3_SDK)
            set(FETCHCONTENT_SOURCE_DIR_BOF3_SDK "${BOF3_DEPS_CACHE}/bof3-sdk")
        endif()
        FetchContent_Declare(
            bof3_sdk
            URL "https://github.com/raulcorreia7/bof3-sdk/archive/2f07c5e04ca4ed10c85d0859c30642e4168b2961.tar.gz"
            URL_HASH SHA256=3a5d9c20aeb6231a0290917372a7feebede6c55c6431df0def79aaa26d54018f
            SYSTEM EXCLUDE_FROM_ALL
        )
        FetchContent_MakeAvailable(bof3_sdk)
    endblock()
endif()

add_subdirectory(third_party)
foreach(_dep_hot IN ITEMS psyz lz4_lib)
    if(TARGET "${_dep_hot}")
        get_target_property(_dep_type "${_dep_hot}" TYPE)
        if(NOT _dep_type STREQUAL "INTERFACE_LIBRARY")
            target_link_libraries("${_dep_hot}" PRIVATE project_hot_opt)
        endif()
    endif()
endforeach()

set(CMAKE_VERIFY_INTERFACE_HEADER_SETS "${_saved_verify_headers}")

message(STATUS "Dependencies (${_bof3_link_policy}): SDL3=${BOF3_DEP_SOURCE_SDL3} libzip=${BOF3_DEP_SOURCE_LIBZIP} PhysFS=${BOF3_DEP_SOURCE_PHYSFS} md4c=${BOF3_DEP_SOURCE_MD4C} rmlui=${BOF3_DEP_SOURCE_RMLUI} toml++=${BOF3_DEP_SOURCE_TOML} lz4=${BOF3_DEP_SOURCE_LZ4} mimalloc=${BOF3_DEP_SOURCE_MIMALLOC}")

if(ENHANCED_BUILD_GAME AND NOT TARGET psx_backend)
    message(FATAL_ERROR "BOF3_GAME requires third_party/psyz; run make setup (or git submodule update --init third_party/psyz third_party/SDL third_party/bof3-decomp)")
endif()
if(ENHANCED_BUILD_GAME AND BOF3_SDL AND NOT ENHANCED_HAS_SDL)
    message(FATAL_ERROR "Desktop game build requires third_party/SDL; run make setup or use BOF3_SDL=OFF")
endif()

function(bof3_link_save_codecs target)
    if(NOT TARGET ZLIB::ZLIB)
        find_package(ZLIB REQUIRED)
    endif()
    _bof3_find_system_dep(zstd 1.5 "libzstd>=1.5" ZSTD zstd::libzstd_shared)
    if(TARGET zstd::libzstd_shared)
        target_link_libraries(${target} PRIVATE zstd::libzstd_shared ZLIB::ZLIB)
        return()
    endif()
    include(FetchContent)
    set(ZSTD_BUILD_PROGRAMS OFF)
    set(ZSTD_BUILD_TESTS OFF)
    set(ZSTD_BUILD_SHARED OFF)
    set(ZSTD_MULTITHREAD_SUPPORT OFF)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    FetchContent_Declare(
        zstd
        URL https://codeload.github.com/facebook/zstd/tar.gz/refs/tags/v1.5.7
        URL_HASH SHA256=37d7284556b20954e56e1ca85b80226768902e2edabd3b649e9e72c0c9012ee3
        SOURCE_SUBDIR build/cmake
        SYSTEM
    )
    FetchContent_MakeAvailable(zstd)
    target_link_libraries(${target} PRIVATE libzstd_static ZLIB::ZLIB)
endfunction()
