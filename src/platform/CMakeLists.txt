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

bof3_add_library(
    bof3_host_io
    SOURCES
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
    HEADERS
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
    PUBLIC_LIBS bof3_core platform_api
    PRIVATE_LIBS bof3_psx_backend_headers SDL3::SDL3
)
if((BOF3_PK4 OR BOF3_RETROACHIEVEMENTS) AND BOF3_ENHANCED)
    option(BOF3_USE_LIBCURL "Use libcurl for network transports when available" ON)
bof3_add_library(
    bof3_http
    SOURCES
        net/curl_process.cpp
        net/http_client.cpp
        net/http_client_os.cpp
        net/transport.cpp
    PUBLIC_LIBS bof3_core
    PRIVATE_LIBS SDL3::SDL3
)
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
if(TARGET bof3_http)
    target_link_libraries(bof3_host_io PUBLIC bof3_http)
    target_compile_definitions(bof3_host_io PUBLIC BOF3_HAS_HTTP=1)
endif()
if(WIN32 AND NOT MSVC)
    target_compile_options(bof3_host_io PRIVATE -Wno-array-bounds)
endif()
bof3_enable_stl_pch(bof3_host_io <chrono> <cmath> <SDL3/SDL.h>)

bof3_add_library(
    bof3_video_sdl
    SOURCES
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
    HEADERS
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
    PUBLIC_LIBS bof3_host_io bof3_psx
    PRIVATE_LIBS bof3_psx_backend_headers bof3_psx_spv bof3_toml SDL3::SDL3
)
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

bof3_add_library(
    bof3_post_filters
    SOURCES video/sdl/filters.cpp
    PUBLIC_LIBS bof3_video_sdl
    PRIVATE_LIBS bof3_psx_backend_headers bof3_psx_spv SDL3::SDL3
)

bof3_add_library(
    bof3_tex_upscale
    SOURCES video/tex_upscale.cpp
    PUBLIC_LIBS bof3_video_sdl
)
bof3_reuse_pch(bof3_stl_pch bof3_post_filters bof3_tex_upscale)

if(BOF3_ENHANCED AND ((BOF3_PK4 AND TARGET libzip::zip) OR BOF3_ANDROID_APP))
    bof3_ensure_libzip()
    bof3_add_library(
        bof3_android_disc
        PIC
        SOURCES android/disc_import.cpp
        HEADERS android/disc_import_abi.h android/disc_import_internal.h
        PRIVATE_LIBS bof3_core libzip::zip ZLIB::ZLIB
        SYSTEM_PRIVATE_INCLUDES "${PROJECT_SOURCE_DIR}/third_party/sha1"
    )
endif()
