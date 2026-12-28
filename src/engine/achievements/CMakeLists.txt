# RetroAchievements adapter library.
# When BOF3_RETROACHIEVEMENTS=OFF, probe.cpp compiles a clean null adapter without rcheevos.
# When BOF3_RETROACHIEVEMENTS=ON, rcheevos 12.5.0 (MIT) is resolved in order:
#   1. find_package(rcheevos CONFIG QUIET)
#   2. FETCHCONTENT_SOURCE_DIR_RCHEEVOS or BOF3_DEPS_CACHE/rcheevos[-12.5.0]
#   3. FetchContent download pinned to tag v12.5.0 and its SHA-256 hash.

bof3_add_library(
    achievements
    SOURCES probe.cpp
    HEADERS client.h probe.h
    PUBLIC_LIBS core
    PRIVATE_LIBS psx
)
set_target_properties(achievements PROPERTIES VERIFY_INTERFACE_HEADER_SETS ON)

if(NOT BOF3_RETROACHIEVEMENTS)
    bof3_reuse_pch(stl_pch achievements)
    return()
endif()

set(_ra_expected_sha256 "e6df83de4e18f0a19206e711e1e589624dcfcf6bf529c14f6dd2bb2d1ced983f")
set(_ra_target "")
set(_ra_source_dir "")

find_package(rcheevos CONFIG QUIET)
if(TARGET rcheevos::rcheevos)
    set(_ra_target rcheevos::rcheevos)
endif()

if(NOT _ra_target)
    set(_ra_candidates "")
    if(FETCHCONTENT_SOURCE_DIR_RCHEEVOS)
        list(APPEND _ra_candidates "${FETCHCONTENT_SOURCE_DIR_RCHEEVOS}")
    endif()
    if(BOF3_DEPS_CACHE)
        list(APPEND _ra_candidates
            "${BOF3_DEPS_CACHE}/rcheevos-12.5.0"
            "${BOF3_DEPS_CACHE}/rcheevos"
        )
    endif()
    foreach(_dir IN LISTS _ra_candidates)
        if(EXISTS "${_dir}/src/rc_client.c")
            set(_ra_source_dir "${_dir}")
            break()
        endif()
    endforeach()

    if(NOT _ra_source_dir)
        include(FetchContent)
        FetchContent_Declare(
            rcheevos
            URL "https://github.com/RetroAchievements/rcheevos/archive/refs/tags/v12.5.0.tar.gz"
            URL_HASH "SHA256=${_ra_expected_sha256}"
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        )
        if(POLICY CMP0169)
            cmake_policy(PUSH)
            cmake_policy(SET CMP0169 OLD)
        endif()
        FetchContent_GetProperties(rcheevos)
        if(NOT rcheevos_POPULATED)
            FetchContent_Populate(rcheevos)
        endif()
        if(POLICY CMP0169)
            cmake_policy(POP)
        endif()
        set(_ra_source_dir "${rcheevos_SOURCE_DIR}")
    endif()

    if(NOT EXISTS "${_ra_source_dir}/src/rc_client.c")
        message(FATAL_ERROR
            "BOF3_RETROACHIEVEMENTS needs rcheevos 12.5.0: provide a config package, "
            "set -DFETCHCONTENT_SOURCE_DIR_RCHEEVOS=..., or set -DBOF3_DEPS_CACHE=....")
    endif()

    # Upstream ships C sources without a CMake project. Match its library source groups
    # and leave the Libretro and external-client adapters out of native builds.
    file(GLOB _ra_sources CONFIGURE_DEPENDS
        "${_ra_source_dir}/src/rapi/*.c"
        "${_ra_source_dir}/src/rcheevos/*.c"
        "${_ra_source_dir}/src/rhash/*.c"
    )
    add_library(rcheevos_lib STATIC
        ${_ra_sources}
        "${_ra_source_dir}/src/rc_client.c"
        "${_ra_source_dir}/src/rc_compat.c"
        "${_ra_source_dir}/src/rc_util.c"
        "${_ra_source_dir}/src/rc_version.c"
    )
    set_target_properties(rcheevos_lib PROPERTIES UNITY_BUILD OFF POSITION_INDEPENDENT_CODE ON)
    bof3_disable_ipo(rcheevos_lib)
    target_include_directories(rcheevos_lib SYSTEM PUBLIC "${_ra_source_dir}/include")
    target_compile_definitions(rcheevos_lib PUBLIC RC_CLIENT_SUPPORTS_HASH PRIVATE RC_DISABLE_LUA)
    find_package(Threads REQUIRED)
    target_link_libraries(rcheevos_lib PRIVATE Threads::Threads)
    set(_ra_target rcheevos_lib)
    if(EXISTS "${_ra_source_dir}/LICENSE")
        foreach(_edition IN ITEMS enhanced classic)
            install(FILES "${_ra_source_dir}/LICENSE" DESTINATION licenses/rcheevos COMPONENT ${_edition})
        endforeach()
    endif()
endif()

target_sources(achievements PRIVATE client.cpp)
target_link_libraries(achievements PRIVATE ${_ra_target})
target_compile_definitions(achievements PUBLIC ENHANCED_RETROACHIEVEMENTS=1)
target_compile_definitions(achievements PRIVATE ACHIEVEMENTS_RA_VERSION="${PROJECT_VERSION}")
