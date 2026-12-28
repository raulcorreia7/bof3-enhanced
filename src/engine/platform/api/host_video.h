#pragma once

#include "engine/platform/api/handles.h"

namespace platform::gfx
{

class IOverlayHooks
{
public:
    virtual ~IOverlayHooks() = default;

    virtual void OnInit(WindowHandle window, GpuDeviceHandle device) = 0;
    virtual void OnPrepare(CommandBufferHandle cmd) = 0;

    [[nodiscard]] virtual bool HasRenderWork() const noexcept { return true; }

    virtual void OnRender(CommandBufferHandle cmd, RenderPassHandle pass) = 0;
    virtual void OnFrame() = 0;
    virtual void OnDestroy() = 0;
};

} // namespace platform::gfx
