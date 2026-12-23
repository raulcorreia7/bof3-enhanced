# Emscripten / WebAssembly toolchain defaults and target helper.

if(NOT EMSCRIPTEN)
    return()
endif()

option(BOF3_WASM_OPT "Optimize Release WebAssembly outputs with wasm-opt when available" ON)
option(BOF3_WASM_THREADS "Enable WebAssembly threads (pthreads / Node worker_threads)" ON)

set(BOF3_USE_LIBCURL OFF CACHE BOOL "Disabled on WebAssembly (use browser fetch or offline mode)" FORCE)
set(BOF3_RETROACHIEVEMENTS OFF CACHE BOOL "Disabled on WebAssembly" FORCE)
set(BOF3_CLASSIC OFF CACHE BOOL "Disabled on WebAssembly" FORCE)
set(BOF3_USE_SPDLOG OFF CACHE BOOL "Disabled on WebAssembly (built-in logger used)" FORCE)
set(BOF3_USE_PHYSFS OFF CACHE BOOL "Disabled on WebAssembly (built-in VFS used)" FORCE)
set(BOF3_FAST_LINKER OFF CACHE BOOL "Not applicable to wasm-ld" FORCE)
set(BOF3_SPLIT_DWARF OFF CACHE BOOL "Not applicable to WebAssembly" FORCE)
set(BOF3_LTO OFF CACHE BOOL "Managed by Emscripten optimization flags" FORCE)
set(ENHANCED_SHARED_GAME_MODULE OFF)

if(BOF3_WASM_THREADS)
    add_compile_options(-pthread)
    add_link_options(-pthread)
endif()

if(NOT CMAKE_CROSSCOMPILING_EMULATOR)
    find_program(_bof3_node_exe node HINTS "$ENV{EMSDK_NODE}")
    if(_bof3_node_exe)
        set(CMAKE_CROSSCOMPILING_EMULATOR "${_bof3_node_exe}" CACHE FILEPATH "Node.js runner for WebAssembly tests")
    endif()
endif()

find_program(BOF3_WASM_OPT_EXECUTABLE wasm-opt)

function(bof3_configure_wasm_executable target)
    if(NOT EMSCRIPTEN)
        return()
    endif()
    cmake_parse_arguments(ARG "BROWSER" "" "" ${ARGN})

    set(_wasm_link_options
        -sALLOW_MEMORY_GROWTH=1
        -sSTACK_SIZE=2097152
    )

    if(BOF3_WASM_THREADS)
        list(APPEND _wasm_link_options -sPTHREAD_POOL_SIZE=4 -sGROWABLE_ARRAYBUFFERS=2)
    endif()

    if(ARG_BROWSER)
        list(
            APPEND _wasm_link_options
            -sINITIAL_MEMORY=134217728
            -sINVOKE_RUN=0
            -sEXIT_RUNTIME=0
            -sUSE_WEBGL2=1
            -sFULL_ES3=1
            -lidbfs.js
            -sFORCE_FILESYSTEM=1
            "--shell-file=${PROJECT_SOURCE_DIR}/web/index.html"
            "-sEXPORTED_RUNTIME_METHODS=[\"FS\",\"IDBFS\",\"ccall\",\"cwrap\",\"callMain\"]"
        )
        set_target_properties(${target} PROPERTIES SUFFIX ".html")
    else()
        list(
            APPEND _wasm_link_options
            -sINITIAL_MEMORY=67108864
            -sEXIT_RUNTIME=1
            -sNODERAWFS=1
            -sENVIRONMENT=node
        )
        set_target_properties(${target} PROPERTIES SUFFIX ".js")
    endif()

    target_link_options(${target} PRIVATE ${_wasm_link_options})

    if(BOF3_WASM_OPT AND BOF3_WASM_OPT_EXECUTABLE AND CMAKE_BUILD_TYPE STREQUAL "Release")
        set(_wasm_opt_flags
            -O3
            --enable-bulk-memory
            --enable-sign-ext
            --enable-mutable-globals
            --enable-nontrapping-float-to-int
            --enable-simd
        )
        if(BOF3_WASM_THREADS)
            list(APPEND _wasm_opt_flags --enable-threads)
        endif()
        add_custom_command(
            TARGET ${target}
            POST_BUILD
            COMMAND
                "${BOF3_WASM_OPT_EXECUTABLE}"
                ${_wasm_opt_flags}
                "$<TARGET_FILE_DIR:${target}>/$<TARGET_FILE_BASE_NAME:${target}>.wasm"
                -o
                "$<TARGET_FILE_DIR:${target}>/$<TARGET_FILE_BASE_NAME:${target}>.wasm"
            COMMENT "Optimizing ${target}.wasm with wasm-opt"
            VERBATIM
        )
    endif()
endfunction()
