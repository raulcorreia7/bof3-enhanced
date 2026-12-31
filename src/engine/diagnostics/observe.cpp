#include "observe.h"

#include "compat/psx/kernel/psyq_ext.h"
#include "engine/core/clock.h"
#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/core/memory/raii.h"
#include "engine/diagnostics/audio_recorder.h"
#include "engine/diagnostics/crash.h"
#include "engine/diagnostics/digest_log.h"
#include "engine/diagnostics/metrics.h"
#include "engine/input/keybindings.h"
#include "engine/platform/os/os.h"
#include "engine/platform/video/video.h"
#include "engine/platform/window/host.h"
#include "engine/settings/cli_options.h"
#include "sdk/runtime/images.h"
#include "sdk/runtime/overlay_registry.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include "engine/core/toml/toml_table.h"
#include <toml++/toml.hpp>

namespace runtime
{
namespace
{
constexpr std::size_t kLogTailLines = 20;
constexpr int kVRAMWidth = 1024;
constexpr int kBytesPerPixel = 3;
constexpr std::string_view kImageEvent = "image:";
constexpr double kP50 = 0.5;
constexpr double kP99 = 0.99;

template <typename Range, typename Fn> toml::array MapToTOMLArray(const Range& range, Fn&& map)
{
    toml::array out;
    for (const auto& item : range)
    {
        out.push_back(map(item));
    }
    return out;
}

bool WritePresentedPNG(const std::filesystem::path& path, ShotPresentSize size)
{
    const auto [width, height] = size;
    const core::memory::UniqueMalloc<unsigned char> rgb(
        platform::gfx::AllocCapturedPresentFrame(width, height));
    if (!rgb || !core::fs::EnsureParentDir(path))
    {
        core::Log::Warn("observe", "cannot capture presented frame at {}x{}", width, height);
        return false;
    }
    const auto bytes =
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * kBytesPerPixel;
    return platform::SaveRgb24PNG(path, {rgb.get(), bytes}, width, 0, 0, width, height);
}

bool WriteVRAMPNG(const std::filesystem::path& path)
{
    int width = 0;
    int height = 0;
    const core::memory::UniqueMalloc<unsigned char> rgb(
        platform::gfx::AllocVRAMDump(width, height));
    if (!rgb)
    {
        return false;
    }
    const int scale = std::max(1, width / kVRAMWidth);
    const std::span<const std::uint8_t> bytes(rgb.get(), static_cast<std::size_t>(width) *
                                                             static_cast<std::size_t>(height) *
                                                             kBytesPerPixel);
    return platform::SaveRgb24PNG(path, bytes, width, 0, 0, kVRAMWidth * scale,
                                  kVRAMWidth / 2 * scale);
}

toml::table PercentileTable(const FrametimeRing& samples)
{
    return toml::table{{"p50", samples.Percentile(kP50)},
                       {"p99", samples.Percentile(kP99)},
                       {"max", samples.Max()}};
}

toml::table FrametimeTable(const FrametimeRing& wall_ms_per_frame,
                           const FrametimeRing& sim_ms_per_vblank,
                           const FrametimeRing& host_present_interval_ms,
                           std::uint64_t host_presents, double host_wall_ms,
                           const std::map<unsigned, std::int64_t>& vblanks_per_tick)
{
    toml::table histogram;
    for (const auto& [vblanks, ticks] : vblanks_per_tick)
    {
        histogram.insert(std::to_string(vblanks), ticks);
    }
    const double host_wall_s = host_wall_ms / 1000.0;
    const double presents_per_second =
        host_wall_s > 0.0 ? static_cast<double>(host_presents) / host_wall_s : 0.0;
    return toml::table{{"wall_ms_per_presented_frame", PercentileTable(wall_ms_per_frame)},
                       {"sim_ms_per_vblank", PercentileTable(sim_ms_per_vblank)},
                       {"host_present_interval_ms", PercentileTable(host_present_interval_ms)},
                       {"host_presents", static_cast<std::int64_t>(host_presents)},
                       {"host_presents_per_second", presents_per_second},
                       {"vblanks_per_tick", std::move(histogram)}};
}

std::string FormatActiveImages(const runtime::OverlayRegistry& registry)
{
    std::string active;
    for (const runtime::ProgramImage& image : registry.All())
    {
        if (!registry.IsInstalled(image))
        {
            continue;
        }
        if (!active.empty())
        {
            active += ", ";
        }
        active += image.name;
    }
    return active;
}

} // namespace

struct FrametimeHistory
{
    double wall_since_present_ms = 0.0;
    FrametimeRing wall_ms_per_frame;
    FrametimeRing sim_ms_per_vblank;
    // Wall time of every VBlank-carrying tick; each such tick is one host present.
    FrametimeRing host_present_interval_ms;
    std::uint64_t host_presents = 0U;
    double host_wall_ms = 0.0;
    std::map<unsigned, std::int64_t> vblanks_per_tick;
    float audio_fill_min_ms = -1.0F;
    float audio_fill_max_ms = 0.0F;
    float audio_target_min_ms = -1.0F;
    float audio_target_max_ms = 0.0F;
    float audio_drc_min = 1.0F;
    float audio_drc_max = 1.0F;
    std::uint32_t audio_underruns = 0U;
    std::uint32_t audio_overflows = 0U;
    std::uint32_t device_sample_rate = 0U;
    std::map<unsigned, std::int64_t> audio_factors_per_tick;
    std::int64_t audio_silent_ticks = 0;

    [[nodiscard]] toml::table AudioReport() const;
};

toml::table FrametimeHistory::AudioReport() const
{
    toml::table factors;
    for (const auto& [factor, ticks] : audio_factors_per_tick)
    {
        factors.insert(std::to_string(factor), ticks);
    }
    return toml::table{
        {"fill_ms_min", audio_fill_min_ms < 0.0F ? 0.0 : audio_fill_min_ms},
        {"fill_ms_max", audio_fill_max_ms},
        {"target_ms_min", audio_target_min_ms < 0.0F ? 0.0 : audio_target_min_ms},
        {"target_ms_max", audio_target_max_ms},
        {"drc_ratio_min", audio_drc_min},
        {"drc_ratio_max", audio_drc_max},
        {"underruns", static_cast<std::int64_t>(audio_underruns)},
        {"overflows", static_cast<std::int64_t>(audio_overflows)},
        {"device_sample_rate", static_cast<std::int64_t>(device_sample_rate)},
        {"silent_ticks", audio_silent_ticks},
        {"factors_per_tick", std::move(factors)},
    };
}

namespace
{
toml::table BuildReportArtifacts(const std::string& log, const std::string& vram,
                                 const toml::array& shots)
{
    return toml::table{{"log", log}, {"vram", vram}, {"shots", shots}};
}

std::filesystem::path FrametimeLogPath(const Options& options)
{
    if (!options.frametime_log.empty())
    {
        return options.frametime_log;
    }
    const char* value = core::os::GetEnv("CORE_FRAMETIME_LOG");
    return value != nullptr ? std::filesystem::path(value) : std::filesystem::path{};
}

void OpenFrametimeLog(core::memory::UniqueFile& stream, const std::filesystem::path& path)
{
    if (path.empty())
    {
        return;
    }
    std::error_code ec;
    if (!path.parent_path().empty())
    {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    stream = core::fs::OpenFile(path, "wb");
    if (!stream)
    {
        core::Log::Warn("observe", "cannot open frametime log {}", path.string());
        return;
    }
    std::fputs("vblank,presented,vblanks,total_ms,present_interval_ms,sim_ms,input_step_ms,"
               "draw_ms,present_ms,pace_ms,audio_fill_ms,audio_underruns,audio_overflows,"
               "batches,triangles,hazards,host_presented\n",
               stream.get());
}

void WriteFrametimeRow(std::FILE* stream, std::int64_t vblank, bool presented,
                       const FrameSample& sample, double present_interval_ms)
{
    if (stream == nullptr)
    {
        return;
    }
    std::fprintf(stream, "%lld,%d,%u,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%u,%u,%u,%u,%u,%d\n",
                 static_cast<long long>(vblank), presented ? 1 : 0, sample.vblanks,
                 static_cast<double>(sample.total_ms), present_interval_ms,
                 static_cast<double>(sample.sim_ms), static_cast<double>(sample.input_step_ms),
                 static_cast<double>(sample.gpu_ms), static_cast<double>(sample.present_ms),
                 static_cast<double>(sample.pace_ms), static_cast<double>(sample.audio_fill_ms),
                 sample.audio_underruns, sample.audio_overflows, sample.gpu_batches,
                 sample.gpu_tris, sample.gpu_hazards, sample.presented ? 1 : 0);
}
} // namespace

struct SessionObserver::Impl
{
    struct LoadedImage
    {
        std::int64_t vblank = 0;
        const char* image = nullptr;
    };

    struct SceneEvent
    {
        std::int64_t vblank = 0;
        std::int32_t scenario = 0;
        std::uint16_t area = 0;
        bool battle = false;
        std::uint8_t phase = 0;
    };

    struct Shot
    {
        std::string at;
        std::int64_t vblank = 0;
        std::string path;
        std::uint64_t audio_frame_start = 0U;
        std::uint64_t audio_frame_end = 0U;
    };

    void RecordLoadedImage(const runtime::ProgramImage& image);
    void WriteShot(const core::clock::VBlankAnchor& anchor, std::int64_t vblank);
    [[nodiscard]] std::vector<std::string> LogTail() const;
    void WriteReportJSON(int status, const char* reason) const;

    const Options* options = nullptr;
    std::span<const runtime::ProgramImage> images;
    const runtime::OverlayRegistry* registry = nullptr;
    AudioRecorder* audio_out = nullptr;
    DigestLogger* digest_log = nullptr;
    std::function<CrashReporter*()> crash_reporter;
    std::vector<bool> installed;
    std::vector<LoadedImage> loaded;
    std::vector<LoadedImage> image_events;
    std::vector<SceneEvent> scene_events;
    bool has_last_scene = false;
    SceneEvent last_scene{};
    std::atomic<std::int64_t> vblank{0};
    core::clock::DisplayEdgeTracker display;
    std::vector<bool> shot_taken;
    std::unique_ptr<FrametimeHistory> frametime;
    core::memory::UniqueFile frametime_stream;
    std::vector<Shot> shots;
    std::filesystem::path log;
    std::string vram;
    std::atomic<bool> finishing{false};
};

SessionObserver::SessionObserver() noexcept = default;

SessionObserver::~SessionObserver() = default;

SessionObserver::Impl& SessionObserver::EnsureImpl()
{
    if (!m_impl)
    {
        m_impl = std::make_unique<Impl>();
    }
    return *m_impl;
}

void SessionObserver::SetDigestLogger(DigestLogger* digest_log) noexcept
{
    if (digest_log == nullptr && !m_impl)
    {
        return;
    }
    EnsureImpl().digest_log = digest_log;
}

void SessionObserver::SetCrashReporter(std::function<CrashReporter*()> provider)
{
    if (!provider && !m_impl)
    {
        return;
    }
    EnsureImpl().crash_reporter = std::move(provider);
}

void SessionObserver::Impl::WriteShot(const core::clock::VBlankAnchor& anchor,
                                      std::int64_t vblank_now)
{
    const auto path = options->out_dir / std::format("shot-{}.png", vblank_now);
    const auto& present = options->shot_present;
    if (present ? WritePresentedPNG(path, *present) : platform::SaveCapturedFramePNG(path, true))
    {
        std::uint64_t audio_start = 0U;
        std::uint64_t audio_end = 0U;
        if (audio_out != nullptr && audio_out->IsOpen())
        {
            audio_end = audio_out->FramesWritten();
            const std::uint64_t last = audio_out->LastWriteFrames();
            audio_start = audio_end >= last ? audio_end - last : 0U;
        }
        shots.push_back({.at = anchor.event.empty()
                                   ? std::to_string(anchor.offset)
                                   : std::format("{}+{}", anchor.event, anchor.offset),
                         .vblank = vblank_now,
                         .path = path.string(),
                         .audio_frame_start = audio_start,
                         .audio_frame_end = audio_end});
    }
}

std::vector<std::string> SessionObserver::Impl::LogTail() const
{
    const auto bytes = core::fs::ReadFileBytes(log);
    if (!bytes)
    {
        return {};
    }
    const std::string text(bytes->begin(), bytes->end());
    std::deque<std::string> tail;
    std::size_t pos = 0;
    while (pos < text.size())
    {
        const std::size_t end = text.find('\n', pos);
        std::string_view line = end == std::string::npos
                                    ? std::string_view(text).substr(pos)
                                    : std::string_view(text).substr(pos, end - pos);
        pos = end == std::string::npos ? text.size() : end + 1;
        if (!line.empty() && line.back() == '\r')
        {
            line.remove_suffix(1);
        }
        tail.emplace_back(line);
        if (tail.size() > kLogTailLines)
        {
            tail.pop_front();
        }
    }
    return {tail.begin(), tail.end()};
}

void SessionObserver::Start(const Options& options, std::span<const runtime::ProgramImage> images,
                            AudioRecorder* audio_out, DigestLogger* digest_log)
{
    Impl& impl = EnsureImpl();
    impl.options = &options;
    impl.images = images;
    impl.audio_out = audio_out;
    impl.digest_log = digest_log;
    impl.installed.assign(images.size(), false);
    const std::filesystem::path frametime_log = FrametimeLogPath(options);
    impl.frametime = !options.report.empty() || !frametime_log.empty()
                         ? std::make_unique<FrametimeHistory>()
                         : nullptr;
    core::os::RecordObservedThread();
    if (options.headless)
    {
        platform::ForceOffscreenVideo();
    }
    OpenFrametimeLog(impl.frametime_stream, frametime_log);
    if (options.out_dir.empty())
    {
        return;
    }

    std::error_code ec;
    std::filesystem::create_directories(options.out_dir, ec);
    impl.log = options.out_dir / "log.txt";
    (void)core::fs::OpenFile(impl.log, "wb");
    const bool ok_out =
        options.dev_ipc || std::freopen(impl.log.string().c_str(), "a", stdout) != nullptr;
    const bool ok_err = std::freopen(impl.log.string().c_str(), "a", stderr) != nullptr;
    if (!ok_out || !ok_err)
    {
        impl.log.clear();
    }
    std::setvbuf(stdout, nullptr, _IOLBF, BUFSIZ);
    std::setvbuf(stderr, nullptr, _IOLBF, BUFSIZ);
}

void SessionObserver::OnVBlank(std::int64_t vblank, bool display_on)
{
    if (!m_impl)
    {
        return;
    }
    m_impl->vblank = vblank;
    m_impl->display.Note(vblank, display_on);

    if (m_impl->options == nullptr)
    {
        return;
    }
    const Options& options = *m_impl->options;
    m_impl->shot_taken.resize(options.shots.size(), false);
    for (std::size_t i = 0; i < options.shots.size(); ++i)
    {
        const core::clock::VBlankAnchor& shot = options.shots[i];
        const std::optional<std::int64_t> base = EventVBlank(shot.event);
        if (!m_impl->shot_taken[i] && base && vblank >= *base + shot.offset)
        {
            m_impl->shot_taken[i] = true;
            m_impl->WriteShot(shot, vblank);
        }
    }
    if (options.frames > 0 && vblank >= options.frames)
    {
        if (options.until_image.empty())
        {
            Finish(kObserveReached, "frames reached");
        }
        Finish(kObserveTimeout, "timeout before the --until image installed");
    }
}

void SessionObserver::RecordSceneTransition(std::int64_t vblank, std::int32_t scenario_id,
                                            std::uint16_t area_id, bool in_battle,
                                            std::uint8_t phase)
{
    if (!m_impl)
    {
        return;
    }
    constexpr std::size_t kMaxSceneEvents = 4096U;
    if (m_impl->has_last_scene && m_impl->last_scene.scenario == scenario_id &&
        m_impl->last_scene.area == area_id && m_impl->last_scene.battle == in_battle &&
        m_impl->last_scene.phase == phase)
    {
        return;
    }
    m_impl->last_scene = {vblank, scenario_id, area_id, in_battle, phase};
    m_impl->has_last_scene = true;
    if (m_impl->scene_events.size() < kMaxSceneEvents)
    {
        m_impl->scene_events.push_back(m_impl->last_scene);
    }
}

void SessionObserver::OnTick(const FrameSample& sample, bool presented)
{
    if (!m_impl || m_impl->frametime == nullptr)
    {
        return;
    }
    double present_interval_ms = 0.0;
    if (sample.presented)
    {
        m_impl->frametime->wall_since_present_ms += sample.total_ms;
        m_impl->frametime->host_present_interval_ms.Push(sample.total_ms);
        ++m_impl->frametime->host_presents;
        m_impl->frametime->host_wall_ms += sample.total_ms;
    }
    // Display-only interpolation contributes wall time but advances no guest counters.
    if (sample.vblanks == 0U)
    {
        if (sample.presented)
        {
            WriteFrametimeRow(m_impl->frametime_stream.get(), m_impl->vblank.load(), false, sample,
                              0.0);
        }
        return;
    }
    ++m_impl->frametime->vblanks_per_tick[sample.vblanks];
    m_impl->frametime->sim_ms_per_vblank.Push(sample.sim_ms / static_cast<double>(sample.vblanks));
    auto& audio = *m_impl->frametime;
    audio.audio_fill_min_ms = audio.audio_fill_min_ms < 0.0F
                                  ? sample.audio_fill_ms
                                  : std::min(audio.audio_fill_min_ms, sample.audio_fill_ms);
    audio.audio_fill_max_ms = std::max(audio.audio_fill_max_ms, sample.audio_fill_ms);
    if (sample.audio_target_ms > 0.0F)
    {
        audio.audio_target_min_ms =
            audio.audio_target_min_ms < 0.0F
                ? sample.audio_target_ms
                : std::min(audio.audio_target_min_ms, sample.audio_target_ms);
        audio.audio_target_max_ms = std::max(audio.audio_target_max_ms, sample.audio_target_ms);
    }
    audio.audio_drc_min = std::min(audio.audio_drc_min, sample.audio_drc_ratio);
    audio.audio_drc_max = std::max(audio.audio_drc_max, sample.audio_drc_ratio);
    audio.audio_underruns = std::max(audio.audio_underruns, sample.audio_underruns);
    audio.audio_overflows = std::max(audio.audio_overflows, sample.audio_overflows);
    audio.device_sample_rate =
        sample.device_sample_rate != 0U ? sample.device_sample_rate : audio.device_sample_rate;
    if (sample.audio_factor == 0U)
    {
        ++audio.audio_silent_ticks;
    }
    else
    {
        ++audio.audio_factors_per_tick[sample.audio_factor];
    }
    if (presented)
    {
        present_interval_ms = m_impl->frametime->wall_since_present_ms;
        m_impl->frametime->wall_ms_per_frame.Push(m_impl->frametime->wall_since_present_ms);
        m_impl->frametime->wall_since_present_ms = 0.0;
    }
    WriteFrametimeRow(m_impl->frametime_stream.get(), m_impl->vblank.load(), presented, sample,
                      present_interval_ms);
}

std::optional<std::int64_t> SessionObserver::EventVBlank(std::string_view event) const
{
    if (!m_impl)
    {
        return std::nullopt;
    }
    if (event.starts_with(kImageEvent))
    {
        const std::string_view name = event.substr(kImageEvent.size());
        const auto hit = std::ranges::find_if(m_impl->loaded, [&](const Impl::LoadedImage& x)
                                              { return name == x.image; });
        return hit == m_impl->loaded.end() ? std::nullopt : std::optional(hit->vblank);
    }
    return m_impl->display.Resolve(event);
}

void SessionObserver::Impl::RecordLoadedImage(const runtime::ProgramImage& image)
{
    constexpr std::size_t kMaxImageEvents = 4096U;
    const std::int64_t vb = vblank.load() + 1;
    if (options != nullptr && !options->report.empty() && image_events.size() < kMaxImageEvents)
    {
        image_events.push_back({vb, image.name});
    }
    // One record per image in legacy `images`: anchors resolve against the first install.
    const bool known = std::ranges::any_of(loaded, [&](const LoadedImage& x)
                                           { return std::string_view(x.image) == image.name; });
    if (!known)
    {
        loaded.push_back({vb, image.name});
    }
}

void SessionObserver::OnImagesChanged(const runtime::OverlayRegistry& registry)
{
    if (!m_impl)
    {
        return;
    }
    m_impl->registry = &registry;
    const auto images = registry.All();
    if (m_impl->installed.size() != images.size())
    {
        m_impl->installed.assign(images.size(), false);
    }
    for (std::size_t i = 0; i < images.size(); ++i)
    {
        const runtime::ProgramImage& image = images[i];
        const bool now = registry.IsInstalled(image);
        if (now && !m_impl->installed[i])
        {
            m_impl->RecordLoadedImage(image);
            if (m_impl->options != nullptr && m_impl->options->until_image == image.name)
            {
                m_impl->installed[i] = now;
                Finish(kObserveReached, "the --until image installed");
            }
        }
        m_impl->installed[i] = now;
    }
    if (CrashReporter* recorder = m_impl->crash_reporter ? m_impl->crash_reporter() : nullptr)
    {
        recorder->SetLoadedImages(FormatActiveImages(registry));
    }
}

void SessionObserver::Impl::WriteReportJSON(int status, const char* reason) const
{
    const Options& opts = *options;
    const auto missing = registry != nullptr ? registry->MissingBodies().size() : 0;
    const std::int64_t low_read_sites = 0;
    toml::array low_reads{};
    const auto id = [](const std::string& s) { return s; };
    toml::table audio_table = frametime != nullptr ? frametime->AudioReport() : toml::table{};
    const toml::table report{
        {"schema", 1},
        {"status", status},
        {"reason", reason},
        {"vblanks", vblank.load()},
        {"seed", static_cast<std::int64_t>(opts.soak_seed)},
        {"images",
         MapToTOMLArray(loaded, [](const LoadedImage& x)
                        { return toml::table{{"vblank", x.vblank}, {"image", x.image}}; })},
        {"image_events",
         MapToTOMLArray(image_events, [](const LoadedImage& x)
                        { return toml::table{{"vblank", x.vblank}, {"image", x.image}}; })},
        {"scene_events", MapToTOMLArray(scene_events,
                                        [](const SceneEvent& x)
                                        {
                                            return toml::table{
                                                {"vblank", x.vblank},
                                                {"scenario", static_cast<std::int64_t>(x.scenario)},
                                                {"area", static_cast<std::int64_t>(x.area)},
                                                {"battle", x.battle},
                                                {"phase", static_cast<std::int64_t>(x.phase)}};
                                        })},
        {"display_on", MapToTOMLArray(display.edges, [](std::int64_t v) { return v; })},
        {"counts", toml::table{{"no_native", static_cast<std::int64_t>(missing)},
                               {"low_read_sites", low_read_sites}}},
        {"low_reads", std::move(low_reads)},
        {"stubs", MapToTOMLArray(psx::StubHits(),
                                 [](const psx::StubHit& s)
                                 {
                                     return toml::table{
                                         {"name", s.name},
                                         {"calls", static_cast<std::int64_t>(s.calls)}};
                                 })},
        {"frametime",
         frametime != nullptr
             ? FrametimeTable(frametime->wall_ms_per_frame, frametime->sim_ms_per_vblank,
                              frametime->host_present_interval_ms, frametime->host_presents,
                              frametime->host_wall_ms, frametime->vblanks_per_tick)
             : toml::table{}},
        {"audio", std::move(audio_table)},
        {"stack", toml::array{}},
        {"log_tail", MapToTOMLArray(LogTail(), id)},
        {"artifacts",
         BuildReportArtifacts(
             log.string(), vram,
             MapToTOMLArray(shots,
                            [](const Shot& s)
                            {
                                toml::table entry{
                                    {"at", s.at}, {"vblank", s.vblank}, {"path", s.path}};
                                if (s.audio_frame_end > 0U)
                                {
                                    entry.insert("audio_frame_start",
                                                 static_cast<std::int64_t>(s.audio_frame_start));
                                    entry.insert("audio_frame_end",
                                                 static_cast<std::int64_t>(s.audio_frame_end));
                                }
                                return entry;
                            }))},
    };
    const std::string json = core::toml::SerializeTableJson(report);
    if (const core::memory::UniqueFile out = core::fs::OpenFile(opts.report, "wb"))
    {
        (void)std::fwrite(json.data(), 1U, json.size(), out.get());
    }
}

void SessionObserver::WriteReport(int status, const char* reason)
{
    if (!m_impl || m_impl->options == nullptr || m_impl->finishing.exchange(true))
    {
        return;
    }
    // The report reads the log from disk, and headless runs exit without joining the writer.
    core::Log::Flush();
    if (!m_impl->options->report.empty())
    {
        if (m_impl->options->vram_dump)
        {
            const auto path = m_impl->options->out_dir / "vram.png";
            if (WriteVRAMPNG(path))
            {
                m_impl->vram = path.string();
            }
        }
        std::fflush(nullptr);
        m_impl->WriteReportJSON(status, reason);
    }
    if (m_impl->frametime_stream)
    {
        std::fflush(m_impl->frametime_stream.get());
    }
}

void SessionObserver::Finish(int status, const char* reason)
{
    const std::int64_t vblanks = m_impl ? m_impl->vblank.load() : 0;
    core::Log::Info("game", "{} after {} VBlanks", reason, vblanks);
    {
        constexpr double kBytesPerMib = 1024.0 * 1024.0;
        const platform::gfx::VideoStats vs = platform::gfx::GetVideoStats();
        core::Log::Debug(
            "video",
            "observe video: gpu_mem={:.2f} MiB tex_scale={}x hits={} misses={} evictions={} "
            "cache={:.2f} MiB upload_us={:.1f} vblanks={}",
            static_cast<double>(vs.vram_used_bytes) / kBytesPerMib,
            platform::gfx::GetTextureScale(), vs.tex_scale_cache_hits, vs.tex_scale_cache_misses,
            vs.tex_scale_evictions, static_cast<double>(vs.tex_scale_cache_bytes) / kBytesPerMib,
            vs.tex_scale_upload_us, vblanks);
    }
    if (m_impl)
    {
        if (CrashReporter* recorder = m_impl->crash_reporter ? m_impl->crash_reporter() : nullptr)
        {
            recorder->Stop();
        }
    }
    psx::ReportStubs();
    WriteReport(status, reason);
    if (m_impl)
    {
        if (m_impl->audio_out != nullptr)
        {
            m_impl->audio_out->Close();
        }
        if (m_impl->digest_log != nullptr)
        {
            m_impl->digest_log->Close();
        }
    }
    std::fflush(nullptr);
    std::_Exit(status);
}

} // namespace runtime
