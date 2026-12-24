add_library(
    balance_sim_lib
    STATIC
    config_loader.cpp
    evaluator.cpp
    sweep_runner.cpp
    report_writer.cpp
)
target_include_directories(
    balance_sim_lib
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${PROJECT_SOURCE_DIR}/src/api"
)
target_link_libraries(balance_sim_lib PUBLIC bof3_toml bof3_scaling_math)
if(TARGET bof3_project_options)
    target_link_libraries(balance_sim_lib PRIVATE bof3_project_options)
endif()
target_compile_features(balance_sim_lib PUBLIC cxx_std_23)
target_compile_options(
    balance_sim_lib
    PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra -Wpedantic>
)

add_executable(balance-sim main.cpp)
target_link_libraries(balance-sim PRIVATE balance_sim_lib)
target_compile_definitions(
    balance-sim
    PRIVATE BALANCE_SIM_CONFIG="${CMAKE_CURRENT_SOURCE_DIR}/config.toml"
)
