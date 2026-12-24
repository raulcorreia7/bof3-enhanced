#include "engine+sys+boot+boot.c"

void (*BootDrawSyncCallback(void))(void)
{
    return SYS_CaptureDrawTime;
}

int32_t (*BootExceptionHandler(void))(void)
{
    return (int32_t (*)(void))(void (*)(void))SYS_ShowException;
}
