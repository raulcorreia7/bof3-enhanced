#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    // A copy of the camera immediately before RotMatrix. No pointers into guest memory.
    typedef struct Bof3FieldCamera
    {
        uint32_t frame;
        int32_t area;
        int32_t scene;
        int32_t x;
        uint32_t y;
        int32_t height;
        int16_t pitch;
        int16_t roll;
        int16_t yaw;
        int16_t offset_x;
        int16_t offset_y;
        int16_t offset_z;
    } Bof3FieldCamera;

    void Port_OnFieldCamera(Bof3FieldCamera pose);
    void Port_ResetFieldCamera(void);
    int Port_HasRecentFieldCameraFrame(uint32_t frame);
    void Port_ClearFieldCameraFrame(void);

#ifdef __cplusplus
}
#endif
