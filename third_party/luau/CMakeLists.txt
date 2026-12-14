# Luau 0.750 (MIT): the compiler and VM only. Target names and flags follow upstream's CMakeLists.txt with
# LUAU_EXTERN_C=ON.
foreach(part Common Ast Bytecode Compiler VM)
    file(GLOB sources CONFIGURE_DEPENDS "${part}/src/*.cpp")
    add_library(Luau.${part} STATIC ${sources})
    target_include_directories(Luau.${part} SYSTEM PUBLIC ${part}/include)
    target_compile_features(Luau.${part} PUBLIC cxx_std_17)
    target_compile_options(Luau.${part} PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/W0,-w>)
endforeach()
target_link_libraries(Luau.Ast PUBLIC Luau.Common)
target_link_libraries(Luau.Bytecode PUBLIC Luau.Common)
target_link_libraries(Luau.Compiler PUBLIC Luau.Ast Luau.Bytecode)
target_link_libraries(Luau.VM PUBLIC Luau.Common)
# longjmp errors: an extern "C" function may not throw.
target_compile_definitions(Luau.VM PUBLIC LUA_USE_LONGJMP=1 "LUA_API=extern \"C\"")
target_compile_definitions(Luau.Compiler PUBLIC "LUACODE_API=extern \"C\"")
if(NOT MSVC)
    target_compile_options(Luau.VM PRIVATE -fno-math-errno)
endif()
# Partial redundancy elimination slows the interpreter loop on Visual Studio 2019 16.4 and later.
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND MSVC_VERSION GREATER_EQUAL 1924)
    set_source_files_properties(VM/src/lvmexecute.cpp PROPERTIES COMPILE_FLAGS /d2ssa-pre-)
endif()
