# doctest v2.5.3 (MIT); see third_party/vendor.toml and NOTICE.
add_library(bof3_doctest INTERFACE)
if(BOF3_USE_SYSTEM_LIBS)
    find_package(doctest 2.4 CONFIG QUIET)
endif()
if(BOF3_USE_SYSTEM_LIBS AND TARGET doctest::doctest)
    target_link_libraries(bof3_doctest INTERFACE doctest::doctest)
else()
    target_include_directories(
        bof3_doctest SYSTEM INTERFACE "${PROJECT_SOURCE_DIR}/third_party/doctest"
    )
endif()

add_library(bof3_doctest_main STATIC "${CMAKE_CURRENT_LIST_DIR}/doctest_main.cpp")
target_link_libraries(bof3_doctest_main PUBLIC bof3_doctest PRIVATE bof3_warnings)
