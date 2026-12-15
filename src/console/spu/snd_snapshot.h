#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

    void Psx_SndRegisterEventCallbacks(void);
    size_t Psx_SndSnapshotSize(void);
    int Psx_SndCaptureSnapshot(void* dst, size_t size);
    int Psx_SndValidateSnapshot(const void* src, size_t size);
    int Psx_SndRestoreSnapshot(const void* src, size_t size);

#ifdef __cplusplus
}
#endif
