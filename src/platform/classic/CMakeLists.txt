if(NOT ENHANCED_HAS_SDL OR NOT BOF3_CLASSIC)
    return()
endif()

add_library(
    bof3_host_classic
    STATIC
    window/host.cpp
    window/shared_library.cpp
    audio/audio_out.cpp
    input/pad_input.cpp
    video/software_video.cpp
    video/gpu_sdl3_device.cpp
    video/gpu_sdl3_draw.cpp
    video/gpu_sdl3_present.cpp
    video/gpu_sdl3_vram.cpp
)
target_sources(
    bof3_host_classic
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            window/host.h
            window/host_events.h
            window/shared_library.h
            audio/audio_out.h
            input/pad_input.h
            video/video.h
)
target_link_libraries(
    bof3_host_classic
    PUBLIC bof3_psx bof3_core
    PRIVATE
        bof3_psx_backend_headers
        SDL3::SDL3
        bof3_warnings
)
target_include_directories(bof3_host_classic PUBLIC "${PROJECT_SOURCE_DIR}/src")

# Compile the 6 minimal Classic GLSL shaders to SPIR-V when glslangValidator is present.
find_program(BOF3_CLASSIC_GLSLANG_VALIDATOR glslangValidator)
set(_classic_shader_sources "")
foreach(_name IN ITEMS Psx Clear Present)
    foreach(_stage IN ITEMS Vert Frag)
        string(TOLOWER "${_name}.${_stage}" _shader)
        list(APPEND _classic_shader_sources "${CMAKE_CURRENT_SOURCE_DIR}/video/shaders/${_shader}.glsl")
    endforeach()
endforeach()
set(_classic_shader_script "${PROJECT_SOURCE_DIR}/tools/build_shaders.py")

if(BOF3_CLASSIC_GLSLANG_VALIDATOR)
    set(_classic_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
    set(_classic_spv_header "${_classic_gen_dir}/platform/classic/video/psx_spv.h")
    set(_classic_spv_stamp "${_classic_gen_dir}/platform/classic/video/psx_spv.stamp")
    add_custom_command(
        OUTPUT "${_classic_spv_header}" "${_classic_spv_stamp}"
        COMMAND
            "${Python3_EXECUTABLE}" "${_classic_shader_script}"
            --target classic
            --glslang "${BOF3_CLASSIC_GLSLANG_VALIDATOR}"
            --output "${_classic_spv_header}"
            --stamp "${_classic_spv_stamp}"
        DEPENDS "${_classic_shader_script}" ${_classic_shader_sources}
        COMMENT "Compiling Classic GLSL shaders to SPIR-V"
        VERBATIM
    )
    add_custom_target(bof3_classic_shaders DEPENDS "${_classic_spv_header}" "${_classic_spv_stamp}")
    add_dependencies(bof3_host_classic bof3_classic_shaders)
    target_sources(bof3_host_classic PRIVATE "${_classic_spv_header}")
    target_include_directories(bof3_host_classic BEFORE PRIVATE "${_classic_gen_dir}")
else()
    target_sources(bof3_host_classic PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/video/psx_spv.h")
endif()

if(WIN32 AND NOT MSVC)
    target_compile_options(bof3_host_classic PRIVATE -Wno-array-bounds)
endif()
