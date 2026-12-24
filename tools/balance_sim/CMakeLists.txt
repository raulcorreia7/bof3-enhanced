add_library(
    bof3_balance_sim_lib
    STATIC
    config_loader.cpp
    evaluator.cpp
    sweep_runner.cpp
    report_writer.cpp
)
target_include_directories(
    bof3_balance_sim_lib
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${PROJECT_SOURCE_DIR}/src/api"
)
target_link_libraries(bof3_balance_sim_lib PUBLIC bof3_toml)
target_compile_features(bof3_balance_sim_lib PUBLIC cxx_std_23)
target_compile_options(
    bof3_balance_sim_lib
    PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/W4> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra -Wpedantic>
)

add_executable(bof3-balance-sim main.cpp)
target_link_libraries(bof3-balance-sim PRIVATE bof3_balance_sim_lib)

if(BUILD_TESTING AND TARGET bof3_doctest_main)
    add_executable(balance_sim_test balance_sim_test.cpp)
    target_link_libraries(balance_sim_test PRIVATE bof3_balance_sim_lib bof3_doctest_main)
    target_compile_options(
        balance_sim_test
        PRIVATE $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-fno-rtti>
    )
    target_compile_definitions(
        balance_sim_test
        PRIVATE BOF3_BALANCE_SIM_CONFIG="${CMAKE_CURRENT_SOURCE_DIR}/config.toml"
    )
    add_test(NAME balance_sim_test COMMAND balance_sim_test)
    set_tests_properties(balance_sim_test PROPERTIES LABELS "small")
endif()
