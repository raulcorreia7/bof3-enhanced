bof3_add_library(
    bof3_rewind
    SOURCES
        rewind.cpp
        ../../runtime/saves/codec.cpp
    HEADERS
        rewind.h
        ../../runtime/saves/codec.h
    PUBLIC_LIBS bof3_core
    PRIVATE_LIBS bof3_lz4
)
