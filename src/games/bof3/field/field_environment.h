#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    typedef struct FieldViewState
    {
        uint32_t last_frame;
        uint32_t clock_tick;
        uint16_t last_area;
        uint8_t had_camera;
        uint8_t valid;
        int32_t scroll_x;
        int32_t scroll_y;
        int32_t cam_x;
        uint32_t cam_y;
        int32_t cam_height;
        int16_t off_x;
        int16_t off_y;
        int16_t yaw;
        int16_t pitch;
        double accum_x;
        double accum_y;
        double accum_yaw;
        int32_t host_cols;
        int32_t visible_cols;
    } FieldViewState;

    // Viewport history and camera-relative weather belong to the saved frame.
    FieldViewState CaptureFieldView(void);
    int ValidateFieldView(const FieldViewState* state);
    void RestoreFieldView(const FieldViewState* state);
    void ResetFieldEnvironmentCache(void);
    int FieldViewportChanged(void);

#ifdef __cplusplus
}
#endif
