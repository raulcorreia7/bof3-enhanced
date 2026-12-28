#pragma once

#include "console/spu/audio.h"

#include "engine/diagnostics/metrics.h"
#include "engine/hud_layout.h"
#include "engine/input/keybindings.h"
#include "engine/saves/saves.h"
#include "platform/api/video_types.h"
#include "ui/toolkit/prompts.h"
#include "ui/toolkit/theme.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace platform::input
{
class TouchPadController;
} // namespace platform::input

namespace runtime
{
struct DevRoomHUDSnapshot;
struct InfoPanel;
} // namespace runtime

namespace ui
{
class Canvas;

inline constexpr float kNtscVBlankHz = 59.94F;
inline constexpr float kPalVBlankHz = 50.0F;
inline constexpr float kFrameSpikeFactor = 1.5F;

struct RuntimeMetrics
{
    const runtime::MetricsTracker* tracker = nullptr;
    runtime::MetricsSummary summary{};

    psx::AudioStats audio{};
    std::uint32_t internal_res = 1U;
    std::uint32_t display_w = 320U;
    std::uint32_t display_h = 240U;
    std::uint32_t gpu_batches = 0U;
    std::uint32_t gpu_triangles = 0U;
    std::uint32_t gpu_hazard_flushes = 0U;
    bool driver_vsync = false;
    bool is_pal = false;
    float cd_cache_hit_pct = 0.0F;
    float ram_used_mb = 0.0F;
    float vram_used_mb = 0.0F;
    float process_cpu_pct = 0.0F;
    bool cpu_valid = false;
    std::optional<platform::gfx::GPUBusy> gpu_busy;
    bool input_gamepad = false;
    int connected_gamepads = 0;
    float gamepad_poll_us = 0.0F;

    float rewind_used_mb = 0.0F;
    float rewind_budget_mb = 0.0F;
    float rewind_seconds = 0.0F;
    std::size_t rewind_frames = 0U;
    bool warn_audio = false;
    bool warn_frames = false;
    bool warn_rewind = false;

    [[nodiscard]] float VBlankHz() const noexcept { return is_pal ? kPalVBlankHz : kNtscVBlankHz; }

    /// One emulated vblank in ms: the frame-time target for the current video region.
    [[nodiscard]] float TargetFrameMs() const noexcept { return 1000.0F / VBlankHz(); }
};

enum class RebindKind : std::uint8_t
{
    Ignore,
    Cancel,
    Clear,
    Bind,
};

struct RebindKey
{
    RebindKind kind = RebindKind::Ignore;
    std::string chord{};
};

struct RebindState
{
    bool active = false;
    bool for_pad = false;
    runtime::InputAction action = runtime::InputAction::Count;
    bool waiting_release = false;
    std::vector<runtime::PadToken> peak_pad_chord;

    void Begin(runtime::InputAction target, bool pad_mode);
    void Cancel();
    [[nodiscard]] bool HandleKeyDown(const RebindKey& key, runtime::Keybindings& bindings);
    [[nodiscard]] bool PollGamepadCapture(const runtime::PadDeviceState& pad,
                                          runtime::Keybindings& bindings);
};

struct SaveSlotCard
{
    runtime::SaveSlotSummary summary;
    TextureHandle texture = kInvalidTexture;
};

struct RadialMenuState
{
    bool open = false;
    bool origin_set = false;
    bool message_speed_adjusted = false;
    bool fast_run_speed_adjusted = false;
    int hovered = -1;
    Vec2 mouse_origin{0.0F, 0.0F};
};

struct RadialLatch
{
    bool armed = true;
    int held_vblanks = 0;
};

struct RewindBarViewData
{
    std::size_t frame_count = 0;
    std::size_t cursor = 0;
    float buffered_seconds = 0.0F;
    float offset_seconds = 0.0F;
    bool confirm = false;
    bool cancel = false;
    bool changed = false;
    bool accept_input = true;
};

struct OsdToast
{
    std::string text;
    Color4 accent = kAccent;
    float remaining_sec = 0.0F;
    float total_sec = 0.0F;
};

struct HUDScene
{
    const RuntimeMetrics* metrics = nullptr;
    int level = 0;
    int opacity = 60;
    int corner = 0;
    bool fast_forward = false;
    unsigned ff_speed = 0;
    bool banner = false;
    bool input_display = false;
    std::uint16_t pad_mask = 0;
    std::span<const OsdToast> toasts;
    RewindBarViewData* rewind = nullptr;
    Device device = Device::Keyboard;
    const runtime::Keybindings* bindings = nullptr;
    const UITheme* ui_theme = nullptr;
    const runtime::InfoPanel* info_panel = nullptr;
    std::string_view card_save_status;
    const platform::input::TouchPadController* touch_pad = nullptr;
    const runtime::DevRoomHUDSnapshot* dev_room_hud = nullptr;
    std::string_view dev_room_interact_label;
    int dragon_tier = 0;
    int dragon_tier_base = -1;
    float dragon_tier_pulse = 0.0F;
    void* cache = nullptr;
};

[[nodiscard]] runtime::ResolvedHUDLayout ResolveActiveHUDLayout(float aspect) noexcept;
[[nodiscard]] Rect
ComputeTouchSafePlayRect(const Rect& safe, const platform::input::TouchPadController& pad) noexcept;
[[nodiscard]] std::shared_ptr<void> MakeHUDDrawCache();
void DrawHUDScene(const Canvas& c, const HUDScene& scene);

} // namespace ui
