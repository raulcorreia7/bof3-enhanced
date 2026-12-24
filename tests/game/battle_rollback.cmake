add_library(battle_rollback_fixture OBJECT game/battle_rollback_fixture.c)
target_include_directories(
    battle_rollback_fixture SYSTEM PRIVATE "${_bof3_decomp_resolved}/include"
                                           "${_bof3_decomp_resolved}/src"
)
target_compile_definitions(battle_rollback_fixture PRIVATE BOF3_PORT=1)
target_link_libraries(battle_rollback_fixture PRIVATE bof3_psyq_compat bof3_warnings)
add_executable(battle_rollback_test game/battle_rollback_test.cpp)
target_link_libraries(
    battle_rollback_test PRIVATE battle_rollback_fixture bof3_game bof3_code bof3_gameplay
                                 bof3_features bof3_machine ${_engine_psx_link} SDL3::SDL3 bof3_warnings
)
foreach(mode IN ITEMS retail fixed)
    add_test(
        NAME battle_rollback_${mode}_test
        COMMAND
            "${Python3_EXECUTABLE}" -c
            "import route, subprocess, sys\nsys.exit(subprocess.call([sys.argv[1], route.load(route.ROUTES_DIR / 'yraall-party-shop-battle.txt').flat, '${mode}']))"
            "$<TARGET_FILE:battle_rollback_test>"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}/tools"
    )
    set_tests_properties(
        battle_rollback_${mode}_test
        PROPERTIES LABELS big SKIP_RETURN_CODE 77 TIMEOUT 900
                   ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy"
    )
endforeach()
