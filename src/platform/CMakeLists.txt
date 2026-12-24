add_library(platform_api INTERFACE)
target_sources(
    platform_api
    INTERFACE
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            api/events.h
            api/factories.h
            api/handles.h
            api/host_os.h
            api/host_video.h
            api/ui2d_renderer.h
            api/video_types.h
            api/window_host.h
)
target_include_directories(platform_api INTERFACE "${PROJECT_SOURCE_DIR}/src")

if(NOT ENHANCED_HAS_SDL OR NOT BOF3_ENHANCED)
    return()
endif()

add_library(
    bof3_host_io
    STATIC
    audio/audio_out.cpp
    window/bundled_packs.cpp
    window/host_os.cpp
    window/launcher_window.cpp
    window/sdl_convert.cpp
    input/touch_pad.cpp
    window/shared_library.cpp
    window/update_process.cpp
    video/sdl/ui2d.cpp
    video/sdl/vulkan_device.cpp
)
if((BOF3_PK4 OR BOF3_RETROACHIEVEMENTS) AND BOF3_ENHANCED)
    option(BOF3_USE_LIBCURL "Use libcurl for network transports when available" ON)
    add_library(
        bof3_http
        STATIC
        net/curl_process.cpp
        net/http_client.cpp
        net/http_client_os.cpp
        net/transport.cpp
    )
    target_link_libraries(
        bof3_http
        PUBLIC bof3_core
        PRIVATE SDL3::SDL3 bof3_warnings
    )
    target_include_directories(bof3_http PUBLIC "${PROJECT_SOURCE_DIR}/src")
    if(WIN32)
        target_link_libraries(bof3_http PRIVATE winhttp)
    endif()
    if(BOF3_USE_LIBCURL AND NOT ANDROID AND NOT WIN32 AND NOT EMSCRIPTEN)
        find_package(CURL QUIET)
        if(CURL_FOUND)
            target_sources(bof3_http PRIVATE net/transport_curl.cpp)
            target_link_libraries(bof3_http PRIVATE CURL::libcurl)
            target_compile_definitions(bof3_http PRIVATE BOF3_HAVE_LIBCURL=1)
        endif()
    endif()
endif()

find_program(ENHANCED_GLSLANG_VALIDATOR glslangValidator)
if(ENHANCED_GLSLANG_VALIDATOR)
    file(GLOB ENHANCED_SHADER_GLSL_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/video/shaders/*.glsl")
    set(ENHANCED_GENERATED_SPV_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated_shaders")
    set(ENHANCED_GENERATED_SPV_HEADER "${ENHANCED_GENERATED_SPV_DIR}/platform/video/shaders/psx_spv.h")
    set(ENHANCED_GENERATED_SPV_SOURCE "${ENHANCED_GENERATED_SPV_DIR}/platform/video/shaders/psx_spv.c")
    set(ENHANCED_GENERATED_SPV_STAMP "${ENHANCED_GENERATED_SPV_DIR}/platform/video/shaders/psx_spv.stamp")
    add_custom_command(
        OUTPUT "${ENHANCED_GENERATED_SPV_HEADER}" "${ENHANCED_GENERATED_SPV_SOURCE}"
               "${ENHANCED_GENERATED_SPV_STAMP}"
        COMMAND
            "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/build_shaders.py"
            --glslang "${ENHANCED_GLSLANG_VALIDATOR}"
            --out "${ENHANCED_GENERATED_SPV_HEADER}"
            --stamp "${ENHANCED_GENERATED_SPV_STAMP}"
        DEPENDS "${PROJECT_SOURCE_DIR}/tools/build_shaders.py" ${ENHANCED_SHADER_GLSL_SOURCES}
        COMMENT "Compiling GLSL shaders to SPIR-V data"
        VERBATIM
    )
    add_library(bof3_psx_spv STATIC "${ENHANCED_GENERATED_SPV_HEADER}" "${ENHANCED_GENERATED_SPV_SOURCE}")
    target_include_directories(bof3_psx_spv BEFORE PUBLIC "${ENHANCED_GENERATED_SPV_DIR}")
else()
    add_library(bof3_psx_spv STATIC "${CMAKE_CURRENT_SOURCE_DIR}/video/shaders/psx_spv.c")
    target_include_directories(bof3_psx_spv PUBLIC "${PROJECT_SOURCE_DIR}/src")
endif()
if(ENHANCED_SHARED_GAME_MODULE)
    set_target_properties(bof3_psx_spv PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()
set_target_properties(bof3_psx_spv PROPERTIES UNITY_BUILD OFF)
target_link_libraries(bof3_host_io PRIVATE bof3_psx_spv)

target_sources(
    bof3_host_io
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            audio/audio_out.h
            audio/null_audio.h
            window/bundled_packs.h
            window/host.h
            window/host_events.h
            input/input_sdl.h
            input/null_input.h
            input/pad_input.h
            input/touch_pad.h
            window/shared_library.h
            window/update_process.h
            video/ui2d_sdl3.h
            video/sdl/vulkan_device.h
)
target_link_libraries(
    bof3_host_io
    PUBLIC bof3_core platform_api
    PRIVATE
        bof3_psx_backend_headers
        SDL3::SDL3
        bof3_warnings
)
target_include_directories(bof3_host_io PUBLIC "${PROJECT_SOURCE_DIR}/src")
if(TARGET bof3_http)
    target_link_libraries(bof3_host_io PUBLIC bof3_http)
    target_compile_definitions(bof3_host_io PUBLIC BOF3_HAS_HTTP=1)
endif()
if(WIN32 AND NOT MSVC)
    target_compile_options(bof3_host_io PRIVATE -Wno-array-bounds)
endif()
bof3_enable_stl_pch(bof3_host_io <chrono> <cmath>)

add_library(
    bof3_video_sdl
    STATIC
    api_factories.cpp
    input/input_sdl.cpp
    input/pad_input.cpp
    window/host.cpp
    video/gpu_frame_replay.cpp
    video/sdl/busy.cpp
    video/sdl/device.cpp
    video/sdl/draw.cpp
    video/sdl/motion.cpp
    video/sdl/packets.cpp
    video/sdl/present.cpp
    video/sdl/texcache.cpp
    video/sdl/touch_overlay.cpp
    video/sdl/vram.cpp
    video/render_overrides.cpp
    video/shader_hot_reload.cpp
    video/visual_fx_system.cpp
    video/weather_particles.cpp
    video/software_video.cpp
    video/widescreen.cpp
)
target_sources(
    bof3_video_sdl
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            video/hdr_color.h
            video/null_video.h
            video/quad_geometry.h
            video/render_overrides.h
            video/shader_hot_reload.h
            video/texture_source.h
            video/touch_overlay.h
            video/video.h
            video/visual_fx_system.h
            video/weather_particles.h
            video/widescreen.h
)
target_link_libraries(
    bof3_video_sdl
    PUBLIC bof3_host_io bof3_psx
    PRIVATE
        bof3_psx_backend_headers
        bof3_toml
        SDL3::SDL3
        bof3_warnings
)
target_include_directories(bof3_video_sdl PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(bof3_video_sdl PRIVATE bof3_psx_spv)
if(BOF3_PK4 AND BOF3_ENHANCED)
    target_sources(bof3_video_sdl PRIVATE video/mpeg1.cpp)
    target_compile_definitions(bof3_video_sdl PUBLIC ENGINE_MOD_STORE_HTTP=1)
    target_include_directories(bof3_video_sdl SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party/pl_mpeg")
    install(
        FILES "${PROJECT_SOURCE_DIR}/third_party/pl_mpeg/LICENSE"
        DESTINATION licenses
        RENAME pl_mpeg.txt
        COMPONENT enhanced
    )
endif()
if(WIN32 AND NOT MSVC)
    target_compile_options(bof3_video_sdl PRIVATE -Wno-array-bounds)
endif()
bof3_reuse_pch(bof3_host_io bof3_video_sdl)

add_library(bof3_post_filters STATIC video/sdl/filters.cpp)
target_link_libraries(
    bof3_post_filters
    PUBLIC bof3_video_sdl
    PRIVATE
        bof3_psx_backend_headers
        bof3_psx_spv
        SDL3::SDL3
        bof3_warnings
)
target_include_directories(bof3_post_filters PUBLIC "${PROJECT_SOURCE_DIR}/src")

add_library(bof3_tex_upscale STATIC video/tex_upscale.cpp)
target_link_libraries(bof3_tex_upscale PUBLIC bof3_video_sdl PRIVATE bof3_warnings)
target_include_directories(bof3_tex_upscale PUBLIC "${PROJECT_SOURCE_DIR}/src")
bof3_reuse_pch(bof3_stl_pch bof3_post_filters bof3_tex_upscale)

if(BOF3_ENHANCED AND ((BOF3_PK4 AND TARGET libzip::zip) OR BOF3_ANDROID_APP))
    if(NOT TARGET libzip::zip)
        find_package(ZLIB REQUIRED)
        block()
            foreach(feature COMMONCRYPTO GNUTLS MBEDTLS OPENSSL WINDOWS_CRYPTO BZIP2 LZMA ZSTD)
                set(ENABLE_${feature} OFF)
            endforeach()
            foreach(part TOOLS REGRESS OSSFUZZ EXAMPLES DOC)
                set(BUILD_${part} OFF)
            endforeach()
            set(BUILD_SHARED_LIBS OFF)
            set(LIBZIP_DO_INSTALL OFF)
            set(CMAKE_POSITION_INDEPENDENT_CODE ON)
            add_subdirectory(
                "${PROJECT_SOURCE_DIR}/third_party/libzip"
                "${PROJECT_BINARY_DIR}/libzip"
                SYSTEM
                EXCLUDE_FROM_ALL
            )
            if(NOT CMAKE_C_CLANG_TIDY AND NOT CMAKE_CXX_CLANG_TIDY)
                set_source_files_properties(
                    "${PROJECT_SOURCE_DIR}/third_party/libzip/lib/zip_progress.c"
                    "${PROJECT_SOURCE_DIR}/third_party/libzip/lib/zip_source_pkware_decode.c"
                    "${PROJECT_SOURCE_DIR}/third_party/libzip/lib/zip_source_pkware_encode.c"
                    TARGET_DIRECTORY zip
                    PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON
                )
                set_target_properties(zip PROPERTIES UNITY_BUILD ON UNITY_BUILD_BATCH_SIZE 24)
            endif()
            bof3_disable_ipo(zip)
        endblock()
    endif()
    add_library(bof3_android_disc STATIC android/disc_import.cpp)
    set_target_properties(bof3_android_disc PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_sources(
        bof3_android_disc
        PUBLIC
            FILE_SET HEADERS
            BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
            FILES android/disc_import_abi.h android/disc_import_internal.h
    )
    target_include_directories(bof3_android_disc PUBLIC "${PROJECT_SOURCE_DIR}/src")
    target_include_directories(
        bof3_android_disc
        SYSTEM
        PRIVATE "${PROJECT_SOURCE_DIR}/third_party/sha1"
    )
    target_link_libraries(bof3_android_disc PRIVATE bof3_core libzip::zip ZLIB::ZLIB bof3_warnings)
endif()
