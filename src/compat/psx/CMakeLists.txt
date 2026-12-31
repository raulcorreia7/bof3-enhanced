# Clean-room fixed-width PsyQ compatibility headers (header-only INTERFACE target).
add_library(psyq_compat INTERFACE)
target_include_directories(
    psyq_compat
    SYSTEM
    INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/psyq"
)

set(_psx_sources
    bus/address_space.cpp
    bus/arena.cpp
    bus/console.cpp
    bus/events.cpp
    cdrom/cd.cpp
    cdrom/cd_xa.cpp
    cdrom/disc.cpp
    cdrom/disc_cue.cpp
    cdrom/disc_tree.cpp
    cdrom/xa_decoder.cpp
    gpu/headless_video.cpp
    gpu/video.cpp
    kernel/kernel.cpp
    memcard/memcard.cpp
    memcard/memcard_leaf.cpp
    spu/resampler.cpp
    spu/spu.cpp
    spu/spu_reverb.cpp
    spu/spu_voice.cpp
    state/snapshot.cpp
)

set(_psx_headers
    bus/address_space.h
    bus/arena.h
    bus/console.h
    bus/event_sink.h
    cdrom/bcd.h
    cdrom/cd.h
    cdrom/cd_xa.h
    cdrom/disc.h
    cdrom/disc_catalog.h
    cdrom/xa_decoder.h
    gpu/aura_abi.h
    gpu/scene.h
    gpu/video.h
    kernel/kernel.h
    kernel/vsync.h
    memcard/memcard.h
    pad/pad_bits.h
    spu/resampler.h
    spu/spu.h
    state/snapshot.h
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

bof3_add_library(
    psx
    HOT
    SOURCES ${_psx_sources}
    HEADERS ${_psx_headers}
    PUBLIC_LIBS core
    PRIVATE_LIBS minicoro
    SYSTEM_PRIVATE_INCLUDES "${PROJECT_SOURCE_DIR}/third_party/sha1"
)
if(ENHANCED_HAS_SDL OR ENHANCED_BUILD_GAME)
    target_link_libraries(psx PRIVATE psx_backend_headers)
endif()
if(WIN32 AND NOT MSVC)
    target_compile_options(psx PRIVATE -Wno-array-bounds)
endif()
bof3_enable_stl_pch(psx)
