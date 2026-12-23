# Third-party dependency resolution with interface header verification suspended.

set(_saved_verify_headers "${CMAKE_VERIFY_INTERFACE_HEADER_SETS}")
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
            if(TARGET physfs-static)
                set_target_properties(physfs-static PROPERTIES UNITY_BUILD OFF)
            endif()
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

# Always link the single resolved md4c target (never mix system headers with a fetched library;
# MD_SPAN_INS shifts MD_SPAN_DEL between md4c 0.5.x and 0.6.x).
set(BOF3_MD4C_TARGET "")
if(BOF3_ENHANCED AND BOF3_SDL)
    if(BOF3_PREFER_SYSTEM_LIBS)
        find_package(md4c CONFIG QUIET)
        if(TARGET md4c::md4c)
            set(BOF3_MD4C_TARGET md4c::md4c)
        else()
            find_package(PkgConfig QUIET)
            if(PkgConfig_FOUND)
                pkg_check_modules(MD4C IMPORTED_TARGET QUIET md4c)
            endif()
            if(TARGET PkgConfig::MD4C)
                set(BOF3_MD4C_TARGET PkgConfig::MD4C)
            endif()
        endif()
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
            bof3_disable_ipo(md4c)
            if(MSVC)
                target_compile_options(md4c PRIVATE /W0)
            else()
                target_compile_options(md4c PRIVATE -w)
            endif()
            set(BOF3_MD4C_TARGET md4c)
        endif()
    endif()
    if(NOT BOF3_MD4C_TARGET)
        message(FATAL_ERROR "md4c target could not be resolved for overlay Markdown rendering")
    endif()
endif()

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
        set(SDL_OPENGLES ON CACHE BOOL "" FORCE)
    endif()
    if(EMSCRIPTEN)
        set(SDL_OPENGLES ON CACHE BOOL "" FORCE)
    endif()
    block()
        set(CMAKE_UNITY_BUILD OFF)
        add_subdirectory("${_bof3_sdl_dir}" "${CMAKE_CURRENT_BINARY_DIR}/third_party/SDL" SYSTEM EXCLUDE_FROM_ALL)
    endblock()
    get_property(
        _bof3_sdl_targets
        DIRECTORY "${_bof3_sdl_dir}"
        PROPERTY BUILDSYSTEM_TARGETS
    )
    bof3_disable_ipo(${_bof3_sdl_targets})
endif()
add_subdirectory(third_party)
bof3_disable_ipo(psyz bof3_lz4 bof3_stb bof3_stb_image)

set(CMAKE_VERIFY_INTERFACE_HEADER_SETS "${_saved_verify_headers}")

if(ENHANCED_BUILD_GAME AND NOT TARGET bof3_psx_backend)
    message(FATAL_ERROR "BOF3_GAME requires third_party/psyz; run make setup (or git submodule update --init third_party/psyz third_party/SDL third_party/bof3-decomp)")
endif()
if(ENHANCED_BUILD_GAME AND BOF3_SDL AND NOT ENHANCED_HAS_SDL)
    message(FATAL_ERROR "Desktop game build requires third_party/SDL; run make setup or use BOF3_SDL=OFF")
endif()
