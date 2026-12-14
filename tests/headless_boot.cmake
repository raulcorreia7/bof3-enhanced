if("$ENV{BOF3_DISC}" STREQUAL "")
    message("headless boot skipped: BOF3_DISC is unset")
    return()
endif()

execute_process(
    COMMAND "${BOF3_HEADLESS_BINARY}" "$ENV{BOF3_DISC}"
    COMMAND_ERROR_IS_FATAL ANY
)
