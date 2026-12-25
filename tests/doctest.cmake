# doctest v2.5.3 (MIT); see third_party/vendor.toml and NOTICE.
add_library(doctest_headers INTERFACE)
if(BOF3_USE_SYSTEM_LIBS)
    find_package(doctest 2.4 CONFIG QUIET)
endif()
if(BOF3_USE_SYSTEM_LIBS AND TARGET doctest::doctest)
    target_link_libraries(doctest_headers INTERFACE doctest::doctest)
else()
    target_include_directories(
        doctest_headers SYSTEM INTERFACE "${PROJECT_SOURCE_DIR}/third_party/doctest"
    )
endif()

# Shared `main` for every suite executable: `<suite> <entry> [args]` runs a registered
# test_suite::Entry, anything else (including doctest flags) runs the doctest cases.
add_library(test_main STATIC "${CMAKE_CURRENT_LIST_DIR}/suite_main.cpp")
target_link_libraries(test_main PUBLIC doctest_headers PRIVATE project_warnings)
