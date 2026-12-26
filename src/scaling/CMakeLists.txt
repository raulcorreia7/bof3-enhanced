bof3_add_library(
    scaling
    SOURCES
        src/formulas.cpp
        src/difficulty.cpp
        src/director.cpp
    PUBLIC_INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_sources(
    scaling
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/include"
        FILES
            include/scaling/constants.h
            include/scaling/plan.h
            include/scaling/config.h
            include/scaling/director.h
            include/scaling/formulas.h
)
target_compile_features(scaling PUBLIC cxx_std_23)
if(ENHANCED_SHARED_GAME_MODULE)
    set_target_properties(scaling PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

bof3_add_library(
    scaling_toml
    SOURCES src/toml_codec.cpp
    PUBLIC_LIBS scaling
    PRIVATE_LIBS tomlpp
    PUBLIC_INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_sources(
    scaling_toml
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/include"
        FILES include/scaling/toml_codec.h
)
target_compile_features(scaling_toml PUBLIC cxx_std_23)
if(ENHANCED_SHARED_GAME_MODULE)
    set_target_properties(scaling_toml PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

if(NOT CMAKE_CROSSCOMPILING)
    set_target_properties(scaling scaling_toml PROPERTIES VERIFY_INTERFACE_HEADER_SETS ON)
endif()
