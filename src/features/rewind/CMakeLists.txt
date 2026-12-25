bof3_add_library(
    rewind HOT
    SOURCES
        rewind.cpp
        ../../base/snapshot_codec.cpp
    HEADERS
        rewind.h
        ../../base/snapshot_codec.h
    PUBLIC_LIBS core
    PRIVATE_LIBS lz4_lib
)
