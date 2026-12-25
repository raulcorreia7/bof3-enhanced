bof3_add_library(
    rewind
    SOURCES
        rewind.cpp
        ../../runtime/saves/codec.cpp
    HEADERS
        rewind.h
        ../../runtime/saves/codec.h
    PUBLIC_LIBS core
    PRIVATE_LIBS lz4_lib
)
