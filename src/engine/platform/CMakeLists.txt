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
set_target_properties(platform_api PROPERTIES VERIFY_INTERFACE_HEADER_SETS ON)

if(NOT ENHANCED_HAS_SDL OR NOT BOF3_ENHANCED)
    return()
endif()

bof3_add_library(
    host_io
    HOT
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
        audio/audio_platform_hooks.h
        audio/null_audio.h
        window/bundled_packs.h
        window/frame_pacer.h
        window/host.h
        input/null_input.h
        input/touch_pad.h
        window/shared_library.h
        window/update_process.h
        video/gpu_adapter.h
        video/ui2d_sdl3.h
    PUBLIC_LIBS core platform_api
    PRIVATE_LIBS SDL3::SDL3
)
if(ANDROID)
    target_link_libraries(host_io PRIVATE android)
    target_sources(
        host_io
        PRIVATE
            android/audio_focus.cpp
            android/bundled_packs.cpp
            android/host_os.cpp
            android/shared_library.cpp
    )
elseif(EMSCRIPTEN)
    target_sources(
        host_io
        PRIVATE
            desktop/bundled_packs.cpp
            desktop/host_os.cpp
            desktop/shared_library.cpp
            wasm/web_audio_bridge.cpp
    )
else()
    target_sources(
        host_io
        PRIVATE
            desktop/audio_hooks.cpp
            desktop/bundled_packs.cpp
            desktop/host_os.cpp
            desktop/shared_library.cpp
    )
endif()
if(BOF3_ENHANCED)
    option(BOF3_USE_LIBCURL "Use libcurl for network transports when available" ON)
    bof3_add_library(
        net_http
        SOURCES
            net/http_client.cpp
            net/transport.cpp
        HEADERS
            net/http_client.h
            net/transport.h
        PUBLIC_LIBS core
        PRIVATE_LIBS SDL3::SDL3
    )
    if(WIN32)
        target_sources(net_http PRIVATE win32/http.cpp)
        target_link_libraries(net_http PRIVATE winhttp)
    elseif(EMSCRIPTEN)
        target_sources(net_http PRIVATE wasm/http_fetch.cpp)
    elseif(ANDROID)
        target_sources(net_http PRIVATE android/http_stream.cpp)
    else()
        target_sources(net_http PRIVATE posix/curl_process.cpp posix/http_curl_cli.cpp)
        set(_bof3_use_libcurl FALSE)
        if(BOF3_USE_LIBCURL)
            find_package(CURL QUIET)
            if(CURL_FOUND)
                set(_bof3_use_libcurl TRUE)
                target_sources(net_http PRIVATE net/transport_curl.cpp)
                target_link_libraries(net_http PRIVATE CURL::libcurl)
            endif()
        endif()
        if(NOT _bof3_use_libcurl)
            target_compile_definitions(net_http PRIVATE ENGINE_STREAM_CURL_CLI=1)
            target_sources(net_http PRIVATE posix/http_post_curl_cli.cpp)
        endif()
    endif()
endif()

find_program(ENHANCED_SLANGC slangc)
if(ENHANCED_SLANGC)
    file(GLOB ENHANCED_SHADER_SLANG_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/video/shaders/*.slang")
    if(ENHANCED_HOT_RELOAD_MODULES AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # Keep partially built stages outside the watched directory.
        find_program(ENHANCED_SPIRV_VAL spirv-val)
        if(ENHANCED_SPIRV_VAL)
            set(_stage_vert vertex)
            set(_stage_frag fragment)
            set(_stage_comp compute)
            set(_hot_dir "${CMAKE_BINARY_DIR}/hot-shaders")
            foreach(_source IN LISTS ENHANCED_SHADER_SLANG_SOURCES)
                if(NOT _source MATCHES "[.](vert|frag|comp)[.]slang$")
                    continue()
                endif()
                set(_stage "${_stage_${CMAKE_MATCH_1}}")
                get_filename_component(_stem "${_source}" NAME_WLE)
                set(_spv "${CMAKE_CURRENT_BINARY_DIR}/stages/${_stem}.spv")
                add_custom_command(
                    OUTPUT "${_spv}"
                    COMMAND
                        "${ENHANCED_SLANGC}" -std 2026 -O1 -target spirv -profile spirv_1_3
                        -emit-spirv-directly -separate-debug-info -fvk-use-entrypoint-name
                        -entry main -stage "${_stage}" -depfile "${_spv}.d" "${_source}" -o "${_spv}"
                    COMMAND "${ENHANCED_SPIRV_VAL}" --target-env vulkan1.1 "${_spv}"
                    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_spv}" "${_hot_dir}/${_stem}.spv"
                    DEPENDS "${_source}"
                    DEPFILE "${_spv}.d"
                    BYPRODUCTS "${_hot_dir}/${_stem}.spv"
                    VERBATIM
                )
                list(APPEND _hot_stages "${_spv}")
            endforeach()
            add_custom_target(hot_shaders DEPENDS ${_hot_stages})
        endif()
    endif()
    set(ENHANCED_GENERATED_SPV_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated_shaders")
    set(ENHANCED_GENERATED_SPV_HEADER "${ENHANCED_GENERATED_SPV_DIR}/engine/platform/video/shaders/psx_spv.h")
    set(ENHANCED_GENERATED_SPV_SOURCE "${ENHANCED_GENERATED_SPV_DIR}/engine/platform/video/shaders/psx_spv.c")
    set(ENHANCED_GENERATED_SPV_STAMP "${ENHANCED_GENERATED_SPV_DIR}/engine/platform/video/shaders/psx_spv.stamp")
    add_custom_command(
        OUTPUT "${ENHANCED_GENERATED_SPV_HEADER}" "${ENHANCED_GENERATED_SPV_SOURCE}"
               "${ENHANCED_GENERATED_SPV_STAMP}"
        COMMAND
            "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/build_shaders.py"
            --slangc "${ENHANCED_SLANGC}"
            --out "${ENHANCED_GENERATED_SPV_HEADER}"
            --stamp "${ENHANCED_GENERATED_SPV_STAMP}"
        DEPENDS "${PROJECT_SOURCE_DIR}/tools/build_shaders.py" ${ENHANCED_SHADER_SLANG_SOURCES}
        COMMENT "Compiling Slang shaders to SPIR-V data"
        VERBATIM
    )
    add_library(psx_spv STATIC "${ENHANCED_GENERATED_SPV_HEADER}" "${ENHANCED_GENERATED_SPV_SOURCE}")
    target_include_directories(psx_spv BEFORE PUBLIC "${ENHANCED_GENERATED_SPV_DIR}")
else()
    add_library(psx_spv STATIC "${CMAKE_CURRENT_SOURCE_DIR}/video/shaders/psx_spv.c")
    target_include_directories(psx_spv PUBLIC "${PROJECT_SOURCE_DIR}/src")
endif()
if(ENHANCED_SHARED_GAME_MODULE)
    set_target_properties(psx_spv PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()
set_target_properties(psx_spv PROPERTIES UNITY_BUILD OFF)
bof3_disable_ipo(psx_spv)
target_link_libraries(host_io PRIVATE psx_spv)
if(TARGET net_http)
    target_link_libraries(host_io PUBLIC net_http)
    target_compile_definitions(host_io PUBLIC BOF3_HAS_HTTP=1)
endif()
if(WIN32 AND NOT MSVC)
    target_compile_options(host_io PRIVATE -Wno-array-bounds)
endif()
bof3_enable_stl_pch(host_io <chrono> <cmath> <SDL3/SDL.h>)

bof3_add_library(
    video_sdl
    HOT
    SOURCES
        api_factories.cpp
        input/input_sdl.cpp
        input/pad_input.cpp
        window/frame_pacer.cpp
        window/host.cpp
        video/gpu_frame_replay.cpp
        video/sdl/busy.cpp
        video/sdl/device.cpp
        video/sdl/draw.cpp
        video/sdl/gpu_caps.cpp
        video/sdl/motion.cpp
        video/sdl/packets.cpp
        video/sdl/fixtures.cpp
        video/sdl/present.cpp
        video/sdl/scene_lights.cpp
        video/sdl/scene_snapshot.cpp
        video/sdl/shader_context.cpp
        video/sdl/software_video.cpp
        video/sdl/texcache.cpp
        video/sdl/texture_upload.cpp
        video/sdl/video_api.cpp
        video/sdl/vram.cpp
        video/render_documents.cpp
        video/render_overrides.cpp
        video/shader_hot_reload.cpp
        video/visual_fx_system.cpp
        video/weather_particles.cpp
        video/widescreen.cpp
    HEADERS
        input/input_sdl.h
        input/pad_input.h
        video/gpu_frame_replay.h
        video/hdr_color.h
        video/mpeg1.h
        video/null_video.h
        video/quad_geometry.h
        video/render_overrides.h
        video/shader_hot_reload.h
        video/texture_source.h
        video/video.h
        video/visual_fx_system.h
        video/weather_particles.h
        video/widescreen.h
        video/sdl/scene_lights.h
    PUBLIC_LIBS host_io psx
    PRIVATE_LIBS psx_spv tomlpp lz4_lib SDL3::SDL3
)
if(ANDROID OR IOS OR EMSCRIPTEN)
    target_sources(video_sdl PRIVATE stub/shader_compiler.cpp)
else()
    target_sources(video_sdl PRIVATE desktop/shader_compiler.cpp)
endif()
if(WIN32)
    target_sources(video_sdl PRIVATE win32/gpu_busy.cpp)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID)
    target_sources(video_sdl PRIVATE linux/gpu_busy.cpp)
else()
    target_sources(video_sdl PRIVATE stub/gpu_busy.cpp)
endif()
if(BOF3_PK4 AND BOF3_ENHANCED)
    target_sources(video_sdl PRIVATE video/mpeg1.cpp)
    target_compile_definitions(video_sdl PUBLIC BOF3_HAS_MPEG1=1)
    target_include_directories(video_sdl SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party/pl_mpeg")
    install(
        FILES "${PROJECT_SOURCE_DIR}/third_party/pl_mpeg/LICENSE"
        DESTINATION licenses
        RENAME pl_mpeg.txt
        COMPONENT enhanced
    )
endif()
if(WIN32 AND NOT MSVC)
    target_compile_options(video_sdl PRIVATE -Wno-array-bounds)
endif()
bof3_reuse_pch(host_io video_sdl)

bof3_add_library(
    post_filters
    HOT
    SOURCES video/sdl/filters.cpp
    PUBLIC_LIBS video_sdl
    PRIVATE_LIBS psx_spv SDL3::SDL3
)
if(WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(post_filters PRIVATE -Wno-maybe-uninitialized)
endif()

bof3_add_library(
    tex_upscale
    HOT
    SOURCES video/tex_upscale.cpp video/upscaler_module_entry.cpp
    HEADERS video/tex_upscale.h video/upscaler_module_abi.h
    PUBLIC_LIBS video_sdl
)
bof3_reuse_pch(stl_pch post_filters tex_upscale)

function(bof3_define_shared_upscaler_module)
    cmake_parse_arguments(ARG "" "ENGINE" "" ${ARGN})
    add_library(tex_upscale_module SHARED
        "${PROJECT_SOURCE_DIR}/src/engine/platform/video/upscaler_module_entry.cpp"
        "${PROJECT_SOURCE_DIR}/src/engine/platform/video/tex_upscale.cpp"
    )
    target_include_directories(tex_upscale_module PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/sdk")
    target_link_libraries(tex_upscale_module PRIVATE $<COMPILE_ONLY:video_sdl> project_warnings)
    bof3_strip_release(tex_upscale_module)
    bof3_configure_shared_module(tex_upscale_module ALLOW_UNDEFINED ENGINE "${ARG_ENGINE}" OUTPUT_NAME tex_upscale)
endfunction()

if(BOF3_ENHANCED AND ((BOF3_PK4 AND TARGET libzip::zip) OR BOF3_ANDROID_APP))
    bof3_ensure_libzip()
    bof3_add_library(
        android_disc
        PIC
        SOURCES android/disc_import.cpp android/disc_import_archive.cpp
        HEADERS android/disc_import_abi.h
        PRIVATE_LIBS core libzip::zip ZLIB::ZLIB
        SYSTEM_PRIVATE_INCLUDES "${PROJECT_SOURCE_DIR}/third_party/sha1"
    )
endif()
