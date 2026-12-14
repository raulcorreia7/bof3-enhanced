#pragma once

#include "_abi.h"

typedef struct
{
    float x;
    float y;
    float depth;
    uint32_t packed;
    uint64_t source;
} PreciseVertex;

PSYQ_EXTERN_C_BEGIN
void CaptureProjection(unsigned count);
void StoreProjection(const void* first);
PSYQ_EXTERN_C_END
