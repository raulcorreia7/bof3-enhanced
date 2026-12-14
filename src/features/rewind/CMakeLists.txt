add_library(
    bof3_rewind
    STATIC
    rewind.cpp
    ../../runtime/saves/codec.cpp
)
target_sources(
    bof3_rewind
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS "${PROJECT_SOURCE_DIR}/src"
        FILES
            rewind.h
            ../../runtime/saves/codec.h
)
target_link_libraries(
    bof3_rewind
    PUBLIC bof3_core
    PRIVATE bof3_lz4 bof3_warnings
)
