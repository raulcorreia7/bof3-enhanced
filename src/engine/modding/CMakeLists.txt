# Luau 0.750 (MIT), vendored in third_party/luau.
set(luau_SOURCE_DIR "${PROJECT_SOURCE_DIR}/third_party/luau")
if(FETCHCONTENT_SOURCE_DIR_LUAU)
    set(luau_SOURCE_DIR "${FETCHCONTENT_SOURCE_DIR_LUAU}")
endif()
block()
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    set(LUAU_BUILD_CLI OFF)
    set(LUAU_BUILD_TESTS OFF)
    set(LUAU_EXTERN_C ON)
    set(CMAKE_UNITY_BUILD OFF)
    add_subdirectory("${luau_SOURCE_DIR}" "${PROJECT_BINARY_DIR}/luau" SYSTEM EXCLUDE_FROM_ALL)
    bof3_disable_ipo(Luau.Common Luau.Ast Luau.Bytecode Luau.Compiler Luau.VM)
endblock()

bof3_add_library(
    modding
    SOURCES
        script/prototype_graph.cpp
        script/rule_pipeline.cpp
        script/vm.cpp
        script/vm_api_game.cpp
        script/vm_api_hooks.cpp
        script/vm_api_live.cpp
        script/vm_api_render.cpp
        script/vm_codec.cpp
        script/runtime.cpp
    PUBLIC_LIBS ankerl::unordered_dense
    PRIVATE_LIBS Luau.VM Luau.Compiler
)
bof3_enable_stl_pch(modding <expected> <functional> <map> <set> <variant>)

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS script/api.luau)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/script/api.luau" MOD_LIBRARY)
configure_file(script/api.h.in generated/mod_library.h @ONLY)

foreach(_sdk_mod scaling rules rng haptics state events ui constants color codec canvas dev)
    string(TOUPPER "${_sdk_mod}" _sdk_var)
    set(_sdk_path "${PROJECT_SOURCE_DIR}/sdk/luau/bof3/${_sdk_mod}.luau")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_sdk_path}")
    file(READ "${_sdk_path}" "SDK_${_sdk_var}")
endforeach()
configure_file(script/sdk_modules.h.in generated/sdk_modules.h @ONLY)
target_include_directories(modding PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
if(ENHANCED_HAS_SDL)
    target_sources(features PRIVATE script_session.cpp)
    target_link_libraries(features PRIVATE modding)
endif()
