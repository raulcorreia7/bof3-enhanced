# PhysicsFS 3.2.0 (BSD-2-Clause): the static library backing the Enhanced AssetSource VFS.
# Target names and flags follow upstream's CMakeLists.txt; only the static library is built.
set(physfs_sources
    src/physfs.c
    src/physfs_byteorder.c
    src/physfs_unicode.c
    src/physfs_platform_posix.c
    src/physfs_platform_unix.c
    src/physfs_platform_windows.c
    src/physfs_platform_os2.c
    src/physfs_platform_qnx.c
    src/physfs_platform_android.c
    src/physfs_archiver_dir.c
    src/physfs_archiver_unpacked.c
    src/physfs_archiver_grp.c
    src/physfs_archiver_hog.c
    src/physfs_archiver_7z.c
    src/physfs_archiver_mvl.c
    src/physfs_archiver_qpak.c
    src/physfs_archiver_wad.c
    src/physfs_archiver_zip.c
    src/physfs_archiver_slb.c
    src/physfs_archiver_iso9660.c
    src/physfs_archiver_vdf.c
)
set(physfs_cpp_sources)
set(physfs_objc_sources)
if(APPLE)
    list(APPEND physfs_objc_sources src/physfs_platform_apple.m)
    enable_language(OBJC)
endif()
if(HAIKU)
    list(APPEND physfs_cpp_sources src/physfs_platform_haiku.cpp)
    enable_language(CXX)
endif()
if(WINRT)
    list(APPEND physfs_cpp_sources src/physfs_platform_winrt.cpp)
    enable_language(CXX)
endif()

add_library(physfs-static STATIC ${physfs_sources} ${physfs_cpp_sources} ${physfs_objc_sources})
add_library(PhysFS::PhysFS-static ALIAS physfs-static)
set_target_properties(physfs-static PROPERTIES OUTPUT_NAME "physfs" C_STANDARD 11 C_STANDARD_REQUIRED ON)
target_include_directories(physfs-static SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_options(physfs-static PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/W0,-w>)
target_compile_definitions(physfs-static PRIVATE PHYSFS_STATIC)
# physfs_platform_apple.m reads mounted volumes through IOKit/Foundation.
if(APPLE)
    target_link_libraries(physfs-static PRIVATE "-framework IOKit" "-framework Foundation")
endif()
if(HAIKU)
    find_library(physfs_be be)
    find_library(physfs_root root)
    foreach(lib physfs_be physfs_root)
        if(${lib})
            target_link_libraries(physfs-static PRIVATE "${${lib}}")
        endif()
    endforeach()
endif()
if(UNIX AND NOT WIN32 AND NOT APPLE)
    find_library(physfs_pthread pthread)
    if(physfs_pthread)
        target_link_libraries(physfs-static PRIVATE "${physfs_pthread}")
    endif()
endif()