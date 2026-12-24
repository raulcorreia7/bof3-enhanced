# Shared build/link setup for a desktop engine executable and its loadable game module.

function(bof3_configure_shared_engine target)
    cmake_parse_arguments(ARG "" "OUTPUT_DIR" "" ${ARGN})
    foreach(_export_target bof3_core bof3_platform bof3_machine bof3_psx psyz bof3_host_io bof3_video_sdl)
        if(TARGET ${_export_target})
            set_target_properties(${_export_target} PROPERTIES ENHANCED_EXPORT_SYMBOLS ON)
        endif()
    endforeach()
    target_compile_definitions(${target} PRIVATE ENHANCED_SHARED_GAME_MODULE=1)
    set_target_properties(
        ${target}
        PROPERTIES
            ENABLE_EXPORTS ON
            WINDOWS_EXPORT_ALL_SYMBOLS ON
    )
    if(ARG_OUTPUT_DIR)
        set_target_properties(${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${ARG_OUTPUT_DIR}")
    endif()
    set(_link_args "")
    if(NOT MSVC AND NOT APPLE AND NOT ANDROID)
        list(APPEND _link_args -static-libstdc++ -static-libgcc)
        if(MINGW)
            # Keep winpthread static regardless of link order and omit GCC runtime archives from the import lib.
            list(
                APPEND _link_args
                -Wl,--exclude-libs,libwinpthread.a:libpthread.a:libstdc++.a:libgcc.a:libgcc_eh.a
                "SHELL:-Wl,--push-state,-Bstatic,--whole-archive -lwinpthread -Wl,--no-whole-archive,--pop-state"
                -Wl,--export-all-symbols
            )
        endif()
    endif()
    target_link_options(${target} PRIVATE ${_link_args})
endfunction()

function(bof3_export_runtime target)
    if(MSVC)
        # Automatic exports scan object files, not members of linked archives.
        # The sequencer callback table is a common data symbol in the host.
        target_link_options(${target} PRIVATE "/EXPORT:SsFCALL,DATA")
        foreach(runtime IN LISTS ARGN)
            if(TARGET ${runtime})
                target_sources(${target} PRIVATE "$<TARGET_OBJECTS:${runtime}>")
            endif()
        endforeach()
    elseif(APPLE)
        target_link_options(${target} PRIVATE -Wl,-export_dynamic)
        foreach(runtime IN LISTS ARGN)
            if(TARGET ${runtime})
                target_link_options(${target} PRIVATE "SHELL:-Wl,-force_load,$<TARGET_FILE:${runtime}>")
            endif()
        endforeach()
    else()
        list(JOIN ARGN "," libraries)
        set_property(TARGET ${target} PROPERTY LINK_LIBRARY_OVERRIDE "WHOLE_ARCHIVE,${libraries}")
    endif()
endfunction()

function(bof3_configure_shared_game_module target)
    cmake_parse_arguments(ARG "" "ENGINE;OUTPUT_DIR;OUTPUT_NAME;VERSION_DEFINE;VERSION" "" ${ARGN})
    set(_version "${ARG_VERSION}")
    if(NOT _version)
        set(_version "${ENHANCED_DISPLAY_VERSION}")
    endif()
    if(NOT _version)
        set(_version "${PROJECT_VERSION}")
    endif()
    set(_version_define "${ARG_VERSION_DEFINE}")
    if(NOT _version_define)
        set(_version_define "ENHANCED_VERSION")
    endif()
    target_compile_definitions(${target} PRIVATE ${_version_define}="${_version}")
    set(_output_name "${ARG_OUTPUT_NAME}")
    if(NOT _output_name)
        set(_output_name "game")
    endif()
    set(_out_dir "${CMAKE_BINARY_DIR}/bin")
    if(ARG_OUTPUT_DIR)
        set(_out_dir "${ARG_OUTPUT_DIR}")
    elseif(ANDROID)
        set(_out_dir "${CMAKE_BINARY_DIR}/lib")
    endif()
    set(_mod_prefix "")
    if(ANDROID)
        set(_mod_prefix "lib")
    endif()
    set_target_properties(
        ${target}
        PROPERTIES
            OUTPUT_NAME "${_output_name}"
            PREFIX "${_mod_prefix}"
            RUNTIME_OUTPUT_DIRECTORY "${_out_dir}"
            LIBRARY_OUTPUT_DIRECTORY "${_out_dir}"
            ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    )
    if(APPLE)
        target_link_options(${target} PRIVATE -Wl,-undefined,dynamic_lookup)
        add_dependencies(${ARG_ENGINE} ${target})
    elseif(WIN32 OR ANDROID)
        target_link_libraries(${target} PRIVATE ${ARG_ENGINE})
    else()
        add_dependencies(${ARG_ENGINE} ${target})
    endif()
    set(_link_args "")
    if(NOT MSVC AND NOT APPLE AND NOT ANDROID)
        list(APPEND _link_args -static-libstdc++ -static-libgcc)
        if(MINGW)
            list(
                APPEND _link_args
                -Wl,--exclude-libs,libwinpthread.a:libpthread.a:libstdc++.a:libgcc.a:libgcc_eh.a
                "SHELL:-Wl,--push-state,-Bstatic,--whole-archive -lwinpthread -Wl,--no-whole-archive,--pop-state"
            )
        endif()
    endif()
    target_link_options(${target} PRIVATE ${_link_args})
endfunction()
