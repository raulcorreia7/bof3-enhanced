#include "compat/psx/state/snapshot.h"
#include "engine/core/feature_flags.h"
#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/diagnostics/metrics.h"
#include "engine/platform/os/os.h"
#include "engine/platform/video/video.h"
#include "engine/platform/window/host.h"
#include "engine/runtime/machine.h"
#include "engine/settings/settings_table.h"
#include "sdk/runtime/dev_room.h"
#include "sdk/runtime/game.h"
#include "session.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{

struct WebControlState
{
    Session* session = nullptr;
    platform::gfx::IHostVideo* video = nullptr;
    bool paused = false;
    bool reset_requested = false;
    int turbo_factor = 1;
    std::uint16_t virtual_pad = 0U;
    float smoothed_frame_ms = 16.67F;
    std::uint64_t presented_frames = 0U;
    std::vector<std::uint8_t> capture_rgba;
    int capture_w = 0;
    int capture_h = 0;
    std::string telemetry_json;
    std::string dev_exec_json;
};

WebControlState s_web_ctrl{};

std::string EscapeJsonString(std::string_view input)
{
    std::string out;
    out.reserve(input.size() + 4U);
    for (const char ch : input)
    {
        if (ch == '"' || ch == '\\')
        {
            out.push_back('\\');
            out.push_back(ch);
        }
        else if (static_cast<unsigned char>(ch) >= 0x20U)
        {
            out.push_back(ch);
        }
    }
    return out;
}

void WebSetPaused(int paused)
{
    s_web_ctrl.paused = (paused != 0);
}

int WebIsPaused()
{
    return s_web_ctrl.paused ? 1 : 0;
}

void WebReset()
{
    s_web_ctrl.paused = false;
    s_web_ctrl.reset_requested = true;
}

void WebSetTurbo(int factor)
{
    s_web_ctrl.turbo_factor = std::clamp(factor, 1, 4);
}

void WebSetMuted(int muted)
{
    auto* app = s_web_ctrl.session;
    if (app == nullptr)
    {
        return;
    }
    app->settings.muted = (muted != 0);
    app->settings.mute_output = (muted != 0);
    ApplyRuntimeSettings(*app, SessionAssistsLocked(*app), &app->Audio());
}

void WebSetVolume(float volume)
{
    auto* app = s_web_ctrl.session;
    if (app == nullptr)
    {
        return;
    }
    app->settings.volume = std::clamp(volume, 0.0F, 1.0F);
    ApplyRuntimeSettings(*app, SessionAssistsLocked(*app), &app->Audio());
}

int WebQuickSave(int slot)
{
    auto* app = s_web_ctrl.session;
    if (app == nullptr || !app->machine || slot < 0 || slot > 3)
    {
        return -1;
    }
    std::vector<std::uint8_t> bytes;
    const psx::SnapshotError err = app->machine->Snapshot(bytes);
    if (err != psx::SnapshotError::Ok || bytes.empty())
    {
        core::Log::Warn("web", "quick_save slot {} failed: err={} can_snap={} bytes={}", slot,
                        static_cast<int>(err), app->machine->CanSnapshot(), bytes.size());
        return err == psx::SnapshotError::NotAtBoundary ? 0 : -1;
    }
    const std::filesystem::path dir =
        app->save_dir.empty() ? std::filesystem::path("/saves") : app->save_dir;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path file = dir / std::format("quick_slot_{}.b3s", slot);
    std::string write_err;
    if (!core::fs::WriteFileAtomic(file, bytes, &write_err))
    {
        core::Log::Warn("web", "quick_save slot {} write failed: {}", slot, write_err);
        return -1;
    }
    core::os::FlushPersistentSavesPlatform();
    return 1;
}

int WebQuickLoad(int slot)
{
    auto* app = s_web_ctrl.session;
    if (app == nullptr || !app->machine || slot < 0 || slot > 3)
    {
        return -1;
    }
    const std::filesystem::path dir =
        app->save_dir.empty() ? std::filesystem::path("/saves") : app->save_dir;
    const std::filesystem::path file = dir / std::format("quick_slot_{}.b3s", slot);
    std::error_code exists_ec;
    if (!std::filesystem::exists(file, exists_ec))
    {
        return 0;
    }
    std::string read_err;
    const auto bytes = core::fs::ReadFileBytes(file, &read_err);
    if (!bytes.has_value() || bytes->empty())
    {
        core::Log::Warn("web", "quick_load slot {} read failed: {}", slot, read_err);
        return -1;
    }
    const psx::SnapshotError err = app->machine->Restore(*bytes, /*preserve_memcards=*/true);
    if (err != psx::SnapshotError::Ok)
    {
        core::Log::Warn("web", "quick_load slot {} restore failed: err={}", slot,
                        static_cast<int>(err));
        return -1;
    }
    app->vsyncs = static_cast<std::int64_t>(app->machine->VSync());
    app->frame = app->machine->FrameCount();
    return 1;
}

void WebSetPreset(const char* preset_cstr)
{
    auto* app = s_web_ctrl.session;
    if (app == nullptr || preset_cstr == nullptr)
    {
        return;
    }
    const std::string_view preset(preset_cstr);
    if (preset == "vanilla")
    {
        ApplyLookPreset(app->settings, 0);
    }
    else if (preset == "enhanced")
    {
        ApplyLookPreset(app->settings, 1);
    }
    else if (preset == "smooth")
    {
        ApplyLookPreset(app->settings, 2);
    }
    else if (preset == "modern-hd")
    {
        ApplyLookPreset(app->settings, 3);
    }
    else
    {
        return;
    }
    ApplyRuntimeSettings(*app, SessionAssistsLocked(*app), &app->Audio());
}

void WebSetAspect(const char* aspect_cstr)
{
    auto* app = s_web_ctrl.session;
    if (app == nullptr || aspect_cstr == nullptr)
    {
        return;
    }
    const std::string_view aspect(aspect_cstr);
    if (aspect == "4:3" || aspect == "off")
    {
        app->settings.aspect_mode = static_cast<int>(platform::gfx::AspectMode::Fit);
        app->settings.widescreen_mode = 0;
    }
    else if (aspect == "16:9")
    {
        app->settings.aspect_mode = static_cast<int>(platform::gfx::AspectMode::Fit);
        app->settings.widescreen_mode = 2;
    }
    else if (aspect == "16:10")
    {
        app->settings.aspect_mode = static_cast<int>(platform::gfx::AspectMode::Fit);
        app->settings.widescreen_mode = 3;
    }
    else if (aspect == "21:9")
    {
        app->settings.aspect_mode = static_cast<int>(platform::gfx::AspectMode::Fit);
        app->settings.widescreen_mode = 4;
    }
    else if (aspect == "auto")
    {
        app->settings.aspect_mode = static_cast<int>(platform::gfx::AspectMode::Fit);
        app->settings.widescreen_mode = 1;
    }
    else
    {
        return;
    }
    ApplyRuntimeSettings(*app, SessionAssistsLocked(*app), &app->Audio());
}

void WebSetVirtualPad(std::uint32_t buttons)
{
    s_web_ctrl.virtual_pad = static_cast<std::uint16_t>(buttons & 0xFFFFU);
}

const std::uint8_t* WebCaptureRgba()
{
    s_web_ctrl.capture_w = 0;
    s_web_ctrl.capture_h = 0;
    psx::IVideo* video = s_web_ctrl.video != nullptr ? static_cast<psx::IVideo*>(s_web_ctrl.video)
                                                     : psx::ActiveVideo();
    if (video == nullptr)
    {
        return nullptr;
    }
    const psx::FrameInfo fi = video->GetFrameInfo();
    if (!fi.display_on || fi.display_w <= 0 || fi.display_h <= 0 || fi.display_w > 1024 ||
        fi.display_h > 512)
    {
        return nullptr;
    }
    const int w = fi.display_w;
    const int h = fi.display_h;
    auto& rgba = s_web_ctrl.capture_rgba;
    rgba.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U);
    if (fi.color_24bit)
    {
        const int vram_w = ((w * 3) + 1) / 2;
        std::vector<std::uint32_t> raw(
            (static_cast<std::size_t>(vram_w) * static_cast<std::size_t>(h) + 1U) / 2U);
        video->StoreImage(psx::VideoRect{static_cast<std::int16_t>(fi.display_x),
                                         static_cast<std::int16_t>(fi.display_y),
                                         static_cast<std::int16_t>(vram_w),
                                         static_cast<std::int16_t>(h)},
                          raw.data());
        const auto* src = reinterpret_cast<const std::uint8_t*>(raw.data());
        const std::size_t row_bytes = static_cast<std::size_t>(vram_w) * 2U;
        for (int y = 0; y < h; ++y)
        {
            const std::uint8_t* row = src + (static_cast<std::size_t>(y) * row_bytes);
            for (int x = 0; x < w; ++x)
            {
                const std::size_t dst_i =
                    (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                     static_cast<std::size_t>(x)) *
                    4U;
                const std::size_t src_i = static_cast<std::size_t>(x) * 3U;
                rgba[dst_i + 0U] = row[src_i + 0U];
                rgba[dst_i + 1U] = row[src_i + 1U];
                rgba[dst_i + 2U] = row[src_i + 2U];
                rgba[dst_i + 3U] = 0xFFU;
            }
        }
    }
    else
    {
        std::vector<std::uint32_t> raw(
            (static_cast<std::size_t>(w) * static_cast<std::size_t>(h) + 1U) / 2U);
        video->StoreImage(psx::VideoRect{static_cast<std::int16_t>(fi.display_x),
                                         static_cast<std::int16_t>(fi.display_y),
                                         static_cast<std::int16_t>(w),
                                         static_cast<std::int16_t>(h)},
                          raw.data());
        const auto* src = reinterpret_cast<const std::uint16_t*>(raw.data());
        const std::size_t count = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
        for (std::size_t i = 0U; i < count; ++i)
        {
            const std::uint16_t px = src[i];
            const auto r5 = static_cast<std::uint8_t>(px & 0x1FU);
            const auto g5 = static_cast<std::uint8_t>((px >> 5U) & 0x1FU);
            const auto b5 = static_cast<std::uint8_t>((px >> 10U) & 0x1FU);
            rgba[i * 4U + 0U] = static_cast<std::uint8_t>((r5 << 3U) | (r5 >> 2U));
            rgba[i * 4U + 1U] = static_cast<std::uint8_t>((g5 << 3U) | (g5 >> 2U));
            rgba[i * 4U + 2U] = static_cast<std::uint8_t>((b5 << 3U) | (b5 >> 2U));
            rgba[i * 4U + 3U] = 0xFFU;
        }
    }
    s_web_ctrl.capture_w = w;
    s_web_ctrl.capture_h = h;
    return rgba.data();
}

int WebCaptureWidth()
{
    return s_web_ctrl.capture_w;
}

int WebCaptureHeight()
{
    return s_web_ctrl.capture_h;
}

const char* WebGetTelemetry()
{
    auto* app = s_web_ctrl.session;
    const float frame_ms = s_web_ctrl.smoothed_frame_ms;
    const float fps = frame_ms > 0.01F ? (1000.0F / frame_ms) : 0.0F;
    const std::string_view renderer_sv = platform::ActiveRendererName();
    const std::string renderer = EscapeJsonString(renderer_sv.empty() ? "software" : renderer_sv);
    const std::int64_t vsyncs = app != nullptr ? app->vsyncs : 0;
    const bool muted = app != nullptr && (app->settings.muted || app->settings.mute_output);
    const float volume = app != nullptr ? app->settings.volume : 1.0F;
    int area = -1;
    int mode = -1;
    int scenario = -1;
    bool field = false;
    if (app != nullptr && app->game != nullptr && app->game->dev_room.diagnostics != nullptr)
    {
        runtime::DevRoomDiagnostics diag{};
        if (app->game->dev_room.diagnostics(diag))
        {
            area = diag.area;
            mode = diag.mode;
            scenario = diag.scenario;
            field = diag.field;
        }
    }
    s_web_ctrl.telemetry_json = std::format(
        "{{\"fps\":{:.1f},\"frameMs\":{:.2f},\"gpuName\":\"{}\",\"renderer\":\"{}\","
        "\"vsyncs\":{},\"frames\":{},\"paused\":{},\"turbo\":{},\"muted\":{},\"volume\":{:.2f},"
        "\"area\":{},\"mode\":{},\"scenario\":{},\"field\":{}}}",
        fps, frame_ms, renderer, renderer, vsyncs, s_web_ctrl.presented_frames,
        s_web_ctrl.paused ? "true" : "false", s_web_ctrl.turbo_factor, muted ? "true" : "false",
        volume, area, mode, scenario, field ? "true" : "false");
    return s_web_ctrl.telemetry_json.c_str();
}

std::string FormatWebDevReply(bool ok,
                              std::span<const std::pair<std::string_view, std::string>> lines)
{
    std::string json = ok ? "{\"ok\":true,\"lines\":[" : "{\"ok\":false,\"lines\":[";
    for (std::size_t i = 0U; i < lines.size(); ++i)
    {
        if (i > 0U)
        {
            json.push_back(',');
        }
        json += std::format("{{\"severity\":\"{}\",\"text\":\"{}\"}}", lines[i].first,
                            EscapeJsonString(lines[i].second));
    }
    json += "]}";
    return json;
}

const char* WebDevExec(const char* cmd_cstr)
{
    auto* app = s_web_ctrl.session;
    if (app == nullptr)
    {
        s_web_ctrl.dev_exec_json =
            R"json({"ok":false,"lines":[{"severity":"error","text":"engine session not active"}]})json";
        return s_web_ctrl.dev_exec_json.c_str();
    }
    std::string_view raw = cmd_cstr != nullptr ? std::string_view(cmd_cstr) : std::string_view{};
    while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t' || raw.front() == '\r' ||
                            raw.front() == '\n'))
    {
        raw.remove_prefix(1U);
    }
    while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t' || raw.back() == '\r' ||
                            raw.back() == '\n'))
    {
        raw.remove_suffix(1U);
    }
    if (raw.empty())
    {
        s_web_ctrl.dev_exec_json =
            R"json({"ok":true,"lines":[{"severity":"info","text":"enter a command (try: help)"}]})json";
        return s_web_ctrl.dev_exec_json.c_str();
    }

    const std::size_t sp = raw.find_first_of(" \t");
    const std::string_view verb = sp == std::string_view::npos ? raw : raw.substr(0U, sp);
    std::string_view arg = sp == std::string_view::npos ? std::string_view{} : raw.substr(sp + 1U);
    while (!arg.empty() && (arg.front() == ' ' || arg.front() == '\t'))
    {
        arg.remove_prefix(1U);
    }

    std::vector<std::pair<std::string_view, std::string>> out;
    if (verb == "help")
    {
        out.emplace_back("info", "Web Dev Console commands:");
        out.emplace_back("info", "  help | status | telemetry | area");
        out.emplace_back("info", "  pause | resume | reset | turbo <1|2|4>");
        out.emplace_back("info", "  mute | unmute | volume <0..100>");
        out.emplace_back("info", "  preset <vanilla|enhanced|smooth|modern-hd>");
        out.emplace_back("info", "  aspect <4:3|16:9|16:10|21:9|auto>");
        out.emplace_back("info", "  qsave <0..3> | qload <0..3>");
        s_web_ctrl.dev_exec_json = FormatWebDevReply(true, out);
        return s_web_ctrl.dev_exec_json.c_str();
    }
    if (verb == "telemetry")
    {
        out.emplace_back("info", WebGetTelemetry());
        s_web_ctrl.dev_exec_json = FormatWebDevReply(true, out);
        return s_web_ctrl.dev_exec_json.c_str();
    }
    if (verb == "status" || verb == "area")
    {
        int area = -1;
        int mode = -1;
        int scenario = -1;
        bool field = false;
        if (app->game != nullptr && app->game->dev_room.diagnostics != nullptr)
        {
            runtime::DevRoomDiagnostics diag{};
            if (app->game->dev_room.diagnostics(diag))
            {
                area = diag.area;
                mode = diag.mode;
                scenario = diag.scenario;
                field = diag.field;
            }
        }
        out.emplace_back(
            "info",
            std::format("vsync={} frames={} renderer={} area={} mode={} scenario={} field={}",
                        app->vsyncs, s_web_ctrl.presented_frames,
                        platform::ActiveRendererName().empty() ? "software"
                                                               : platform::ActiveRendererName(),
                        area, mode, scenario, field ? "true" : "false"));
        s_web_ctrl.dev_exec_json = FormatWebDevReply(true, out);
        return s_web_ctrl.dev_exec_json.c_str();
    }
    if (verb == "pause")
    {
        WebSetPaused(1);
        out.emplace_back("success", "paused");
        s_web_ctrl.dev_exec_json = FormatWebDevReply(true, out);
        return s_web_ctrl.dev_exec_json.c_str();
    }
    if (verb == "resume")
    {
        WebSetPaused(0);
        out.emplace_back("success", "resumed");
        s_web_ctrl.dev_exec_json = FormatWebDevReply(true, out);
        return s_web_ctrl.dev_exec_json.c_str();
    }
    if (verb == "reset")
    {
        WebReset();
        out.emplace_back("success", "reset requested");
        s_web_ctrl.dev_exec_json = FormatWebDevReply(true, out);
        return s_web_ctrl.dev_exec_json.c_str();
    }
    if (verb == "turbo")
    {
        const int factor = std::atoi(std::string(arg).c_str());
        if (factor < 1 || factor > 4)
        {
            out.emplace_back("error", "usage: turbo <1|2|4>");
            s_web_ctrl.dev_exec_json = FormatWebDevReply(false, out);
            return s_web_ctrl.dev_exec_json.c_str();
        }
        WebSetTurbo(factor);
        out.emplace_back("success", std::format("turbo set to {}x", s_web_ctrl.turbo_factor));
        s_web_ctrl.dev_exec_json = FormatWebDevReply(true, out);
        return s_web_ctrl.dev_exec_json.c_str();
    }
    if (verb == "mute" || verb == "unmute")
    {
        WebSetMuted(verb == "mute" ? 1 : 0);
        out.emplace_back("success", verb == "mute" ? "muted" : "unmuted");
        s_web_ctrl.dev_exec_json = FormatWebDevReply(true, out);
        return s_web_ctrl.dev_exec_json.c_str();
    }
    if (verb == "volume")
    {
        const int pct = std::clamp(std::atoi(std::string(arg).c_str()), 0, 100);
        WebSetVolume(static_cast<float>(pct) / 100.0F);
        out.emplace_back("success", std::format("volume set to {}%", pct));
        s_web_ctrl.dev_exec_json = FormatWebDevReply(true, out);
        return s_web_ctrl.dev_exec_json.c_str();
    }
    if (verb == "preset")
    {
        const std::string p(arg);
        WebSetPreset(p.c_str());
        out.emplace_back("success", "preset: " + p);
        s_web_ctrl.dev_exec_json = FormatWebDevReply(true, out);
        return s_web_ctrl.dev_exec_json.c_str();
    }
    if (verb == "aspect")
    {
        const std::string a(arg);
        WebSetAspect(a.c_str());
        out.emplace_back("success", "aspect: " + a);
        s_web_ctrl.dev_exec_json = FormatWebDevReply(true, out);
        return s_web_ctrl.dev_exec_json.c_str();
    }
    if (verb == "qsave" || verb == "qload")
    {
        const int slot = std::atoi(std::string(arg).c_str());
        const int rc = verb == "qsave" ? WebQuickSave(slot) : WebQuickLoad(slot);
        out.emplace_back(rc == 1 ? "success" : "warn",
                         std::format("{} slot {} -> {}", verb, slot, rc));
        s_web_ctrl.dev_exec_json = FormatWebDevReply(rc == 1, out);
        return s_web_ctrl.dev_exec_json.c_str();
    }
    out.emplace_back("error", std::format("unknown command: {} (try: help)", verb));
    s_web_ctrl.dev_exec_json = FormatWebDevReply(false, out);
    return s_web_ctrl.dev_exec_json.c_str();
}

constexpr core::os::WebBridgeHooks kWebBridgeHooks{
    .set_paused = &WebSetPaused,
    .is_paused = &WebIsPaused,
    .reset = &WebReset,
    .set_turbo = &WebSetTurbo,
    .set_muted = &WebSetMuted,
    .set_volume = &WebSetVolume,
    .quick_save = &WebQuickSave,
    .quick_load = &WebQuickLoad,
    .set_preset = &WebSetPreset,
    .set_aspect = &WebSetAspect,
    .set_virtual_pad = &WebSetVirtualPad,
    .capture_rgba = &WebCaptureRgba,
    .capture_width = &WebCaptureWidth,
    .capture_height = &WebCaptureHeight,
    .get_telemetry = &WebGetTelemetry,
    .dev_exec = &WebDevExec,
};

} // namespace

bool WebPaused() noexcept
{
    if constexpr (!core::kPlatformWasm)
    {
        return false;
    }
    return s_web_ctrl.paused;
}

bool ConsumeWebResetRequested() noexcept
{
    if constexpr (!core::kPlatformWasm)
    {
        return false;
    }
    return std::exchange(s_web_ctrl.reset_requested, false);
}

int WebTurboFactor() noexcept
{
    if constexpr (!core::kPlatformWasm)
    {
        return 1;
    }
    return s_web_ctrl.turbo_factor;
}

std::uint16_t WebVirtualPad() noexcept
{
    if constexpr (!core::kPlatformWasm)
    {
        return 0U;
    }
    return s_web_ctrl.virtual_pad;
}

void RecordWebFrameSample(const FrameSample& sample) noexcept
{
    if constexpr (!core::kPlatformWasm)
    {
        return;
    }
    if (!sample.presented)
    {
        return;
    }
    ++s_web_ctrl.presented_frames;
    if (sample.total_ms > 0.01F && sample.total_ms < 5000.0F)
    {
        s_web_ctrl.smoothed_frame_ms =
            (s_web_ctrl.smoothed_frame_ms * 0.85F) + (sample.total_ms * 0.15F);
    }
}

void AttachWebSession(Session& app, platform::gfx::IHostVideo& video) noexcept
{
    if constexpr (core::kPlatformWasm)
    {
        s_web_ctrl.session = &app;
        s_web_ctrl.video = &video;
        s_web_ctrl.paused = false;
        s_web_ctrl.reset_requested = false;
        s_web_ctrl.turbo_factor = 1;
        s_web_ctrl.virtual_pad = 0U;
        s_web_ctrl.presented_frames = 0U;
        core::os::RegisterWebBridgeHooks(&kWebBridgeHooks);
    }
}

void DetachWebSession() noexcept
{
    if constexpr (core::kPlatformWasm)
    {
        core::os::RegisterWebBridgeHooks(nullptr);
        s_web_ctrl.session = nullptr;
        s_web_ctrl.video = nullptr;
    }
}

} // namespace runtime
