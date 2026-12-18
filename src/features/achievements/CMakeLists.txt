# rcheevos 12.5.0 (MIT) is neither vendored nor downloaded. Extract the archive of tag v12.5.0 (SHA-256
# e6df83de4e18f0a19206e711e1e589624dcfcf6bf529c14f6dd2bb2d1ced983f) and pass its path.
set(rcheevos_SOURCE_DIR "${FETCHCONTENT_SOURCE_DIR_RCHEEVOS}")
if(NOT EXISTS "${rcheevos_SOURCE_DIR}/src/rc_client.c")
    message(FATAL_ERROR "BOF3_RETROACHIEVEMENTS needs rcheevos 12.5.0: set "
        "-DFETCHCONTENT_SOURCE_DIR_RCHEEVOS= to its extracted source.")
endif()

# Upstream ships C sources without a CMake project. Match its library source groups
# and leave the Libretro and external-client adapters out of native builds.
file(GLOB _ra_sources
    "${rcheevos_SOURCE_DIR}/src/rapi/*.c"
    "${rcheevos_SOURCE_DIR}/src/rcheevos/*.c"
    "${rcheevos_SOURCE_DIR}/src/rhash/*.c"
)
add_library(bof3_rcheevos STATIC
    ${_ra_sources}
    "${rcheevos_SOURCE_DIR}/src/rc_client.c"
    "${rcheevos_SOURCE_DIR}/src/rc_compat.c"
    "${rcheevos_SOURCE_DIR}/src/rc_util.c"
    "${rcheevos_SOURCE_DIR}/src/rc_version.c"
)
set_target_properties(bof3_rcheevos PROPERTIES UNITY_BUILD OFF POSITION_INDEPENDENT_CODE ON)
target_include_directories(bof3_rcheevos SYSTEM PUBLIC "${rcheevos_SOURCE_DIR}/include")
target_compile_definitions(bof3_rcheevos PUBLIC RC_CLIENT_SUPPORTS_HASH PRIVATE RC_DISABLE_LUA)
find_package(Threads REQUIRED)
target_link_libraries(bof3_rcheevos PRIVATE Threads::Threads)

add_library(bof3_achievements STATIC client.cpp)
target_sources(bof3_achievements PUBLIC FILE_SET HEADERS BASE_DIRS "${PROJECT_SOURCE_DIR}/src" FILES client.h)
target_link_libraries(bof3_achievements PRIVATE bof3_rcheevos bof3_warnings)
target_compile_definitions(bof3_achievements PRIVATE BOF3_RA_VERSION="${PROJECT_VERSION}")
foreach(_edition IN ITEMS enhanced classic)
    install(FILES "${rcheevos_SOURCE_DIR}/LICENSE" DESTINATION licenses/rcheevos COMPONENT ${_edition})
endforeach()

if(BUILD_TESTING)
    add_executable(achievements_test "${PROJECT_SOURCE_DIR}/tests/features/client_test.cpp")
    set_target_properties(achievements_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    target_link_libraries(achievements_test PRIVATE bof3_achievements bof3_warnings)
    add_test(NAME achievements_test COMMAND achievements_test)
    set_tests_properties(achievements_test PROPERTIES LABELS small TIMEOUT 10)
endif()
