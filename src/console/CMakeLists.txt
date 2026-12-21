# Clean-room fixed-width PsyQ compatibility headers (header-only INTERFACE target).
add_library(bof3_psyq_compat INTERFACE)
target_include_directories(
    bof3_psyq_compat
    SYSTEM
    INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/psyq"
)

set(_psx_sources
    bus/address_space.cpp
    bus/arena.cpp
    spu/resampler.cpp
    cdrom/cd.cpp
    cdrom/cd_xa.cpp
    cdrom/xa_decoder.cpp
    bus/console.cpp
    cdrom/disc.cpp
    cdrom/disc_cue.cpp
    cdrom/disc_tree.cpp
    bus/events.cpp
    gpu/headless_video.cpp
    kernel/kernel.cpp
    memcard.cpp
    memcard_leaf.cpp
    snapshot.cpp
    spu/spu.cpp
    gpu/video.cpp
)

set(_psx_headers
    bus/address_space.h
    bus/arena.h
    cdrom/bcd.h
    spu/resampler.h
    cdrom/cd.h
    cdrom/cd_xa.h
    cdrom/xa_decoder.h
    bus/console.h
    cdrom/disc.h
    kernel/kernel.h
    memcard.h
    pad_bits.h
    snapshot.h
    spu/spu.h
    gpu/scene.h
    gpu/video.h
    kernel/vsync.h
)

if(ENHANCED_HAS_SDL OR ENHANCED_BUILD_GAME)
    list(
        APPEND _psx_sources
        spu/audio.cpp
        gpu/precision.cpp
        gpu/gpu.cpp
        gpu/gpu_primitives.cpp
        cdrom/movie.cpp
        kernel/psyq_ext.cpp
        kernel/vsync.cpp
    )
    list(
        APPEND _psx_headers
        gpu/precision.h
        spu/audio.h
        cdrom/movie.h
        kernel/psyq_ext.h
        spu/snd_snapshot.h
    )
endif()

add_library(bof3_psx STATIC ${_psx_sources})
target_include_directories(bof3_psx SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party/sha1")
target_sources(
    bof3_psx
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES ${_psx_headers}
)
target_link_libraries(
    bof3_psx
    PUBLIC bof3_core
    PRIVATE bof3_warnings bof3_minicoro
)
target_link_libraries(bof3_psx PRIVATE formats::memcard)
if(ENHANCED_HAS_SDL OR ENHANCED_BUILD_GAME)
    target_link_libraries(bof3_psx PRIVATE bof3_psx_backend_headers)
endif()
if(WIN32 AND NOT MSVC)
    target_compile_options(bof3_psx PRIVATE -Wno-array-bounds)
endif()
