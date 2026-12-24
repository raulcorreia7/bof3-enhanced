# Optional out-of-tree content checkout keeps standalone Port builds offline.
set(BOF3_CONTENT_DIR "" CACHE PATH "Content checkout for retail SHOP integration tests")
if(NOT TARGET content::retail AND BOF3_CONTENT_DIR)
    function(add_shop_content)
        set(BUILD_TESTING OFF)
        set(ENHANCED_CONTENT_DATA OFF)
        add_subdirectory("${BOF3_CONTENT_DIR}" "${CMAKE_BINARY_DIR}/shop-content" EXCLUDE_FROM_ALL)
    endfunction()
    add_shop_content()
endif()
if(TARGET content::retail AND TARGET bof3_gameplay)
    add_library(shop_purchase_fixture OBJECT game/shop_purchase_fixture.c)
    target_include_directories(
        shop_purchase_fixture SYSTEM PRIVATE "${_bof3_decomp_resolved}/include"
                                             "${_bof3_decomp_resolved}/src"
    )
    target_compile_definitions(shop_purchase_fixture PRIVATE BOF3_PORT=1)
    target_link_libraries(shop_purchase_fixture PRIVATE bof3_psyq_compat bof3_warnings)
    add_executable(shop_stock_test game/shop_stock_test.cpp)
    target_include_directories(shop_stock_test SYSTEM PRIVATE "${_bof3_decomp_resolved}/include")
    target_link_libraries(
        shop_stock_test PRIVATE shop_purchase_fixture content::retail bof3_game bof3_game_save bof3_code
                                bof3_gameplay bof3_features bof3_machine ${_engine_psx_link}
                                SDL3::SDL3 bof3_warnings
    )
    add_test(
        NAME shop_stock_test
        COMMAND
            "${Python3_EXECUTABLE}" -c
            "import route, subprocess, sys\nsys.exit(subprocess.call([sys.argv[1], route.load(route.ROUTES_DIR / 'mcneil-shop.txt').flat]))"
            "$<TARGET_FILE:shop_stock_test>"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/tools"
    )
    set_tests_properties(
        shop_stock_test
        PROPERTIES
            LABELS big
            SKIP_RETURN_CODE 77
            TIMEOUT 900
            ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
    )
endif()
