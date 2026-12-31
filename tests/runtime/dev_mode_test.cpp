#include "../test_util.h"
#include "engine/core/fs/fs.h"
#include "engine/core/log/metrics.h"
#include "engine/dev/console_registry.h"
#include "engine/dev/dev_command_dispatch.h"
#include "engine/dev/hot_reload.h"
#include "engine/dev/inspector_model.h"
#include "engine/diagnostics/audio_recorder.h"
#include "engine/diagnostics/metrics.h"
#include "engine/settings/options.h"
#include "engine/settings/setting_text.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace runtime::test
{
namespace
{

namespace fs = std::filesystem;

void WriteText(const fs::path& path, std::string_view content)
{
    const std::vector<std::uint8_t> bytes(content.begin(), content.end());
    CHECK(core::fs::WriteFileAtomic(path, bytes));
}

[[nodiscard]] bool ContainsView(const std::vector<std::string_view>& values,
                                std::string_view target)
{
    return std::ranges::find(values, target) != values.end();
}

TEST_CASE("hot reload parses category aliases and names")
{
    CHECK(ReloadCategoryName(ReloadCategory::Mods) == "mods");
    CHECK(ReloadCategoryName(ReloadCategory::Locales) == "locales");
    CHECK(ReloadCategoryName(ReloadCategory::Shaders) == "shaders");
    CHECK(ReloadCategoryName(ReloadCategory::Textures) == "textures");
    CHECK(ReloadCategoryName(ReloadCategory::GameModule) == "game");

    CHECK(ParseReloadCategory("mods") == ReloadCategory::Mods);
    CHECK(ParseReloadCategory("L10N") == ReloadCategory::Locales);
    CHECK(ParseReloadCategory("locales") == ReloadCategory::Locales);
    CHECK(ParseReloadCategory("shaders") == ReloadCategory::Shaders);
    CHECK(ParseReloadCategory("render") == ReloadCategory::Textures);
    CHECK(ParseReloadCategory("textures") == ReloadCategory::Textures);
    CHECK(ParseReloadCategory("game") == ReloadCategory::GameModule);
    CHECK(ParseReloadCategory("module") == ReloadCategory::GameModule);
    CHECK(ParseReloadCategory("game_module") == ReloadCategory::GameModule);
    CHECK(!ParseReloadCategory("unknown").has_value());
}

TEST_CASE("hot reload debounces file changes and preserves failure status")
{
    const fs::path dir = test_util::MakeTempDir("bof3-hot-reload-test");
    const fs::path mod_file = dir / "mod.lua";
    WriteText(mod_file, "return 1");
    auto manager = CreateHotReloadManager();
    int calls = 0;
    bool should_fail = false;
    manager->RegisterHandler(ReloadCategory::Mods,
                             [&]() -> ReloadOutcome
                             {
                                 ++calls;
                                 return should_fail
                                            ? ReloadOutcome{.ok = false, .message = "syntax error"}
                                            : ReloadOutcome{.ok = true, .message = "reloaded"};
                             });
    constexpr std::uint32_t kDebounceMs = 150U;
    (void)manager->WatchFile(ReloadCategory::Mods, "mod", mod_file, kDebounceMs);
    CHECK(manager->Poll(100U).empty());
    WriteText(mod_file, "return 123");
    CHECK(manager->Poll(200U).empty());
    const auto events = manager->Poll(350U);
    CHECK(events.size() == 1U);
    if (events.empty())
    {
        return;
    }
    CHECK(calls == 1);
    CHECK(events[0].ok);
    CHECK(events[0].category == ReloadCategory::Mods);
    should_fail = true;
    const ReloadEvent failed = manager->Reload(ReloadCategory::Mods, 400U);
    CHECK(!failed.ok);
    CHECK(failed.message == "syntax error");
    const auto statuses = manager->Status();
    const auto& mod_status = statuses[static_cast<std::size_t>(ReloadCategory::Mods)];
    CHECK(mod_status.watched);
    CHECK(mod_status.watch_count == 1U);
    CHECK(mod_status.reload_count == 2U);
    CHECK(!mod_status.last_ok);
    CHECK(mod_status.last_message == "syntax error");
    manager->ClearWatches(ReloadCategory::Mods);
    CHECK(!manager->Status()[static_cast<std::size_t>(ReloadCategory::Mods)].watched);
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST_CASE("hot reload caps event history and supports ReloadAll")
{
    auto manager = CreateHotReloadManager();
    manager->RegisterHandler(ReloadCategory::Mods,
                             [] { return ReloadOutcome{.ok = true, .message = "mods ok"}; });
    manager->RegisterHandler(ReloadCategory::Shaders,
                             [] { return ReloadOutcome{.ok = true, .message = "shaders ok"}; });
    manager->SetCategoryEnabled(ReloadCategory::Shaders, false);

    const auto only_mods = manager->ReloadAll(10U);
    CHECK(only_mods.size() == 1U);
    if (only_mods.empty())
    {
        return;
    }
    CHECK(only_mods[0].category == ReloadCategory::Mods);

    constexpr std::uint64_t kTotalReloads = 40U;
    for (std::uint64_t i = 0U; i < kTotalReloads; ++i)
    {
        const ReloadEvent ev = manager->Reload(ReloadCategory::Mods, 100U + i);
        CHECK(ev.ok);
    }
    const auto recent = manager->RecentEvents();
    CHECK(recent.size() == kMaxReloadEvents);
    CHECK(recent.back().timestamp_ms == 100U + kTotalReloads - 1U);
}

TEST_CASE("console registry tokenizes quotes and escapes")
{
    const auto tokens =
        ConsoleRegistry::Tokenize(R"(say "hello \"world\"" 'literal\path' two\ words "")");
    CHECK(tokens.size() == 5U);
    if (tokens.size() < 5U)
    {
        return;
    }
    CHECK(tokens[0] == "say");
    CHECK(tokens[1] == "hello \"world\"");
    CHECK(tokens[2] == "literal\\path");
    CHECK(tokens[3] == "two words");
    CHECK(tokens[4].empty());
}

ConsoleRegistry MakeSampleRegistry(int& run_count)
{
    ConsoleRegistry registry;
    registry.Register(ConsoleCommand{
        .name = "reload",
        .usage = "reload <target>",
        .summary = "Reload assets",
        .category = "dev",
        .dev_only = true,
        .vanilla_blocked = true,
        .complete =
            [](std::string_view prefix)
        {
            std::vector<std::string> out;
            for (const std::string_view item : {"shaders", "shader_cache", "mods"})
            {
                if (item.starts_with(prefix))
                {
                    out.emplace_back(item);
                }
            }
            return out;
        },
        .run =
            [&](ConsoleCommandContext& ctx)
        {
            ++run_count;
            CHECK(ctx.out != nullptr);
            if (ctx.out == nullptr)
            {
                return;
            }
            ctx.out->push_back(ConsoleLine{.severity = ConsoleSeverity::Success,
                                           .text = std::string(ctx.raw_args)});
        },
    });
    registry.Register(ConsoleCommand{
        .name = "reset",
        .usage = "reset",
        .summary = "Reset state",
        .category = "core",
        .dev_only = false,
        .vanilla_blocked = false,
        .complete = {},
        .run = {},
    });
    return registry;
}

TEST_CASE("console registry enforces dev and vanilla gating")
{
    int run_count = 0;
    const ConsoleRegistry registry = MakeSampleRegistry(run_count);
    std::vector<ConsoleLine> out;
    ConsoleCommandContext ctx{
        .args = {},
        .raw_args = {},
        .out = &out,
        .developer_mode = false,
        .vanilla = false,
        .hardcore = false,
    };
    CHECK(!registry.Execute("reload shaders", ctx));
    CHECK(run_count == 0);
    CHECK(!out.empty());
    if (out.empty())
    {
        return;
    }
    CHECK(out.back().severity == ConsoleSeverity::Error);

    ctx.developer_mode = true;
    ctx.vanilla = true;
    CHECK(!registry.Execute("reload shaders", ctx));
    CHECK(run_count == 0);

    ctx.vanilla = false;
    CHECK(registry.Execute("reload   shaders now", ctx));
    CHECK(run_count == 1);
    CHECK(out.back().text == "shaders now");
}

TEST_CASE("console registry completes prefixes and formats help")
{
    int run_count = 0;
    const ConsoleRegistry registry = MakeSampleRegistry(run_count);

    const auto cmd_comp = registry.Complete("re", true, false);
    CHECK(cmd_comp.completed == "re");
    CHECK(cmd_comp.candidates.size() == 2U);

    const auto arg_comp = registry.Complete("reload sh", true, false);
    CHECK(arg_comp.completed == "reload shader");
    CHECK(arg_comp.candidates.size() == 2U);

    const auto hidden_comp = registry.Complete("re", false, false);
    CHECK(hidden_comp.completed == "reset");
    CHECK(hidden_comp.candidates.size() == 1U);

    const auto help = registry.FormatHelp("", false, false);
    CHECK(help.size() == 1U);
    const auto dev_help = registry.FormatHelp("reload", true, false);
    CHECK(!dev_help.empty());
}

TEST_CASE("setting text formats applies matches and searches schema settings")
{
    Settings settings{};
    std::string error;

    CHECK(ApplySettingText(settings, "video.fullscreen", "true", error));
    CHECK(settings.fullscreen);
    CHECK(FormatSettingValue(settings, "video.fullscreen") == "true");

    CHECK(ApplySettingText(settings, "audio.volume", "0.50", error));
    CHECK(FormatSettingValue(settings, "audio.volume") == "0.50");

    CHECK(ApplySettingText(settings, "video.present_shader", "bilinear", error));
    CHECK(FormatSettingValue(settings, "video.present_shader") == "bilinear");

    CHECK(!ApplySettingText(settings, "does.not.exist", "1", error));
    CHECK(!error.empty());

    const auto video_ids = MatchingSettingIds("video.");
    CHECK(ContainsView(video_ids, "video.fullscreen"));
    CHECK(ContainsView(video_ids, "video.present_shader"));

    const auto search_ids = SearchSettingIds("volume");
    CHECK(ContainsView(search_ids, "audio.volume"));
}

TEST_CASE("inspector model populates core profiler and tracker metrics")
{
    auto& core_metrics = core::Metrics::Instance();
    core_metrics.Reset();
    core_metrics.BeginFrame();
    constexpr std::uint64_t kGPUActiveNs = 1'500'000ULL;
    constexpr std::uint64_t kGPUOps = 12ULL;
    constexpr std::uint64_t kGPUBytes = 4096ULL;
    core_metrics.AddActiveNs(core::Subsystem::GPU, kGPUActiveNs);
    core_metrics.AddOps(core::Subsystem::GPU, kGPUOps);
    core_metrics.AddBytes(core::Subsystem::GPU, kGPUBytes);
    core_metrics.EndFrame();

    MetricsTracker tracker;
    constexpr float kSampleTotalMs = 16.0F;
    constexpr std::uint32_t kBatches = 42U;
    constexpr std::uint32_t kTris = 3100U;
    constexpr std::uint32_t kHazards = 2U;
    tracker.PushSample(FrameSample{
        .total_ms = kSampleTotalMs,
        .vblanks = 1U,
        .gpu_batches = kBatches,
        .gpu_tris = kTris,
        .gpu_hazards = kHazards,
    });

    InspectorSnapshot snapshot;
    PopulateCoreProfilerMetrics(snapshot, &tracker);
    CHECK(snapshot.frame_index == 1U);
    CHECK(snapshot.gpu_batches == kBatches);
    CHECK(snapshot.gpu_tris == kTris);
    CHECK(snapshot.gpu_hazards == kHazards);
    CHECK(snapshot.frametime_samples_ms.size() == 1U);
    CHECK(snapshot.frametime_samples_ms[0] == doctest::Approx(kSampleTotalMs));
    CHECK(snapshot.subsystems.size() == core::kSubsystemCount);

    const auto gpu_row = snapshot.subsystems[static_cast<std::size_t>(core::Subsystem::GPU)];
    const auto expected_gpu =
        core_metrics.ComputeSummary().subsystems[static_cast<std::size_t>(core::Subsystem::GPU)];
    CHECK(gpu_row.name == "gpu");
    CHECK(gpu_row.max_ms >= 1.4F);
    CHECK(gpu_row.ops >= kGPUOps);
    CHECK(gpu_row.bytes >= kGPUBytes);
    CHECK(gpu_row.ops == expected_gpu.ops);
    CHECK(gpu_row.bytes == expected_gpu.bytes);
    core_metrics.Reset();
}

TEST_CASE("dev_command_dispatch executes unified commands and parses dev scripts")
{
    bool paused = false;
    int turbo = 1;
    std::string preset;
    int staged_area = -1;
    std::string shot_tag;

    const runtime::ConsoleRegistry reg = runtime::BuildDevCommandRegistry({
        .status = []() { return std::string("area=24 mode=2"); },
        .set_paused = [&](bool p) { paused = p; },
        .set_turbo =
            [&](int f)
        {
            turbo = f;
            return f;
        },
        .set_preset =
            [&](std::string_view p)
        {
            preset = std::string(p);
            return true;
        },
        .stage_area =
            [&](int a)
        {
            staged_area = a;
            return a >= 0;
        },
        .take_shot =
            [&](std::string_view t)
        {
            shot_tag = std::string(t);
            return true;
        },
    });

    std::vector<runtime::ConsoleLine> out;
    runtime::ConsoleCommandContext ctx{.out = &out, .developer_mode = true};
    CHECK(reg.Execute("pause", ctx));
    CHECK(paused);
    CHECK(reg.Execute("turbo 4", ctx));
    CHECK(turbo == 4);
    CHECK(reg.Execute("preset diorama", ctx));
    CHECK(preset == "diorama");
    CHECK(reg.Execute("stage area 199", ctx));
    CHECK(staged_area == 199);
    CHECK(reg.Execute("shot peak", ctx));
    CHECK(shot_tag == "peak");

    std::vector<runtime::DevScriptStep> steps;
    std::string error;
    CHECK(runtime::ParseDevScriptText("# comment\nwait 120\npreset diorama\nwait 30\nshot a\n",
                                      steps, error));
    CHECK(steps.size() == 2U);
    if (steps.size() == 2U)
    {
        CHECK(steps[0].wait_vblanks == 120U);
        CHECK(steps[0].command == "preset diorama");
        CHECK(steps[1].wait_vblanks == 30U);
        CHECK(steps[1].command == "shot a");
    }
    CHECK_FALSE(runtime::ParseDevScriptText("wait nope\n", steps, error));

    std::string id;
    std::string cmd;
    CHECK(runtime::ParseDevIpcLine(R"({"id":"req-1","cmd":"preset diorama"})", id, cmd, error));
    CHECK(id == "req-1");
    CHECK(cmd == "preset diorama");
    CHECK(runtime::ParseDevIpcLine("status", id, cmd, error));
    CHECK(id.empty());
    CHECK(cmd == "status");
    CHECK_FALSE(runtime::ParseDevIpcLine(R"({"id":"bad"})", id, cmd, error));

    const std::vector<runtime::ConsoleLine> reply_lines{
        {runtime::ConsoleSeverity::Success, "preset: diorama"}};
    const std::string reply = runtime::FormatDevIpcReply("req-1", true, reply_lines);
    CHECK(reply.find(R"("id":"req-1")") != std::string::npos);
    CHECK(reply.find(R"("ok":true)") != std::string::npos);
    CHECK(reply.find(R"("text":"preset: diorama")") != std::string::npos);

    const std::vector<runtime::DevCommandRecord> records{{
        .vblank = 120,
        .id = "req-1",
        .command = "preset diorama",
        .ok = true,
        .lines = reply_lines,
    }};
    const std::string report = runtime::FormatDevReportJson(240, records);
    CHECK(report.find(R"("schema":1)") != std::string::npos);
    CHECK(report.find(R"("final_vblank":240)") != std::string::npos);
    CHECK(report.find(R"("total":1)") != std::string::npos);
    CHECK(report.find(R"("errors":0)") != std::string::npos);

    const char* argv[] = {"bof3-enhanced", "--dev-ipc", "--dev-report", "dev-report.json"};
    const runtime::Options opts = runtime::ParseOptions(4, const_cast<char**>(argv));
    CHECK(opts.parse_error.empty());
    CHECK(opts.dev_ipc);
    CHECK(opts.dev_report == "dev-report.json");

    const fs::path dir = test_util::MakeTempDir("bof3-audio-cursor-test");
    const fs::path wav = dir / "clip.wav";
    runtime::AudioRecorder rec;
    CHECK(rec.Open(wav));
    CHECK(rec.FramesWritten() == 0U);
    CHECK(rec.LastWriteFrames() == 0U);
    const std::vector<std::int16_t> block1(1474U, 100);
    rec.Write(block1);
    CHECK(rec.FramesWritten() == 737U);
    CHECK(rec.LastWriteFrames() == 737U);
    const std::vector<std::int16_t> block2(1476U, 200);
    rec.Write(block2);
    CHECK(rec.FramesWritten() == 1475U);
    CHECK(rec.LastWriteFrames() == 738U);
    rec.Close();
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST_CASE("ExpandPresetOverrides maps canonical CLI and DevRoom preset aliases")
{
    std::vector<std::string> out;
    std::string err;

    CHECK(runtime::ExpandPresetOverrides("diorama", out, err));
    CHECK(err.empty());
    CHECK(out.size() == 5U);
    CHECK(out[0] == "video.look_preset=modern_hd");
    CHECK(out[1] == "video.diorama_details=true");
    CHECK(out[2] == "video.modern_lighting=true");
    CHECK(out[3] == "video.modern_shadows=true");
    CHECK(out[4] == "video.status_aura_fx=2");

    out.clear();
    CHECK(runtime::ExpandPresetOverrides("modern-hd", out, err));
    CHECK(out == std::vector<std::string>{"video.look_preset=modern_hd"});

    out.clear();
    CHECK(runtime::ExpandPresetOverrides("steam-deck", out, err));
    CHECK(out == std::vector<std::string>{"video.look_preset=steam_deck"});

    out.clear();
    CHECK(runtime::ExpandPresetOverrides("vanilla", out, err));
    CHECK(out == std::vector<std::string>{"video.look_preset=vanilla"});

    out.clear();
    CHECK_FALSE(runtime::ExpandPresetOverrides("not-a-preset", out, err));
    CHECK_FALSE(err.empty());
    CHECK(out.empty());
}

} // namespace
} // namespace engine::test
