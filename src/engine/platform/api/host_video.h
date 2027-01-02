#pragma once

#include "engine/platform/api/handles.h"

#include <cstdint>

namespace platform::gfx
{

struct OverlayPass
{
    CommandBufferHandle commands;
    TextureFormat format;
    std::uint64_t game_frame = 0;
};

class IOverlayHooks
{
public:
    virtual ~IOverlayHooks() = default;

    virtual void OnInit(WindowHandle window, GpuDeviceHandle device) = 0;
    // Prepare for this pass's color attachment. Return false to skip the pass.
    [[nodiscard]] virtual bool OnPrepare(OverlayPass pass) = 0;

    virtual void OnRender(CommandBufferHandle cmd, RenderPassHandle pass) = 0;
    virtual void OnFrame() = 0;
    virtual void OnDestroy() = 0;
};

} // namespace platform::gfx
