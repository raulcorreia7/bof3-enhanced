#include "../test_util.h"
#include "engine/core/build_info.h"
#include "engine/core/math/sha256.h"
#include "engine/platform/os/os.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/theme.h"
#include "engine/updater/content.h"
#include "engine/updater/update.h"
#include "hosts/launcher/config.h"
#include "hosts/launcher/flow.h"
#include "hosts/launcher/state.h"
#include "hosts/launcher/ui/card.h"
#include <SDL3/SDL_process.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <doctest.h>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <iterator>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace
{

std::filesystem::path MakeTempDir(std::string_view name)
{
    return test_util::MakeTempDir("bof3_launcher_test_" + std::string(name));
}

void WriteText(const std::filesystem::path& path, std::string_view text)
{
    CHECK(test_util::WriteText(path, text));
}

#if !CORE_PLATFORM_WINDOWS
std::string ReadText(const std::filesystem::path& path)
{
    return test_util::ReadText(path);
}

std::string SHA256File(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                                    std::istreambuf_iterator<char>());
    return core::hash::Sha256::Hex(bytes);
}
#endif

template <typename Predicate> bool WaitFor(runtime::UpdateSession& session, Predicate predicate)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline)
    {
        if (predicate(session.Snapshot()))
        {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return predicate(session.Snapshot());
}

ui::Rect ProbeRect(const ui::Probe& probe, std::string_view name)
{
    for (const ui::ProbeItem& item : probe.items)
    {
        if (item.name == name)
        {
            return item.rect;
        }
    }
    return {};
}

void CheckCardLayout(const std::string& tag, ui::Vec2 size, const runtime::CardModel& model,
                     const runtime::Strings& strings = {})
{
    ui::Backend backend;
    backend.InitHeadless();
    backend.BeginFrame(size);
    const ui::UIFrame frame = ui::MakeFrame(size, 1.0F, {});
    ui::Probe probe;
    const ui::Canvas canvas(&backend, frame, &probe);
    const ui::UITheme ui_theme = ui::MakeNeutralTheme();
    runtime::DrawCard(canvas, frame, model, strings, 1, {10.0F, 10.0F}, ui_theme);
    backend.EndFrame();

    INFO(tag);
    const ui::Rect card = ProbeRect(probe, "update-card");
    CHECK_FALSE(card.Empty());
    CHECK(card.Inside(frame.Window()));

    const runtime::CardLayout layout = runtime::LayoutCard(canvas, frame, model, strings, ui_theme);
    CHECK(layout.actions.size() == model.actions.size());
    for (std::size_t i = 0U; i < layout.actions.size(); ++i)
    {
        CAPTURE(i);
        const ui::Rect& rect = layout.actions[i];
        CHECK(rect.H() >= 43.5F);
        CHECK(rect.W() >= 111.5F);
        CHECK(rect.Inside(card));
        const ui::Rect probed = ProbeRect(probe, "update-action-" + std::to_string(i));
        CHECK_FALSE(probed.Empty());
        const ui::Vec2 center{(rect.x0 + rect.x1) * 0.5F, (rect.y0 + rect.y1) * 0.5F};
        CHECK(runtime::ActionAt(layout, center) == static_cast<int>(i));
        for (std::size_t j = i + 1U; j < layout.actions.size(); ++j)
        {
            CHECK_FALSE(rect.Overlaps(layout.actions[j]));
        }
    }
    for (const std::string_view probe_name : {"update-heading", "update-message"})
    {
        const ui::Rect area = ProbeRect(probe, probe_name);
        CHECK_FALSE(area.Empty());
        CHECK(area.Inside(card));
    }
    backend.Shutdown();
}

#if !CORE_PLATFORM_WINDOWS
bool CreateTarArchive(const std::filesystem::path& archive,
                      const std::filesystem::path& payload_root)
{
    const std::string archive_text = archive.string();
    const std::string payload_text = payload_root.string();
    const std::array<const char*, 7> args{
        "tar", "-czf", archive_text.c_str(), "-C", payload_text.c_str(), "pkg", nullptr};
    SDL_Process* process = SDL_CreateProcess(args.data(), false);
    if (process == nullptr)
    {
        return false;
    }
    int exit_code = -1;
    const bool exited = SDL_WaitProcess(process, true, &exit_code);
    SDL_DestroyProcess(process);
    return exited && exit_code == 0;
}
#endif

} // namespace

TEST_CASE("launcher: explicit phase and window state machine")
{
    using runtime::Phase;
    CHECK(runtime::PageForPhase(Phase::Checking) == runtime::Page::Checking);
    CHECK(runtime::PageForPhase(Phase::UpdateAvailable) == runtime::Page::Available);
    CHECK(runtime::PageForPhase(Phase::Downloading) == runtime::Page::Progress);
    CHECK(runtime::PageForPhase(Phase::Failed) == runtime::Page::Failed);
    CHECK(runtime::PageForPhase(Phase::UpToDate) == runtime::Page::None);

    Phase phase = Phase::Checking;
    CHECK(runtime::EnterPhase(phase, Phase::UpdateAvailable));
    CHECK_FALSE(runtime::EnterPhase(phase, Phase::UpToDate));
    CHECK(phase == Phase::UpdateAvailable);
    CHECK(runtime::EnterPhase(phase, Phase::Downloading));
    CHECK(runtime::EnterPhase(phase, Phase::Verifying));
    CHECK(runtime::EnterPhase(phase, Phase::Extracting));
    CHECK(runtime::EnterPhase(phase, Phase::Preparing));
    CHECK(runtime::EnterPhase(phase, Phase::Applying));
    CHECK(runtime::EnterPhase(phase, Phase::Launching));
    CHECK_FALSE(runtime::EnterPhase(phase, Phase::Failed));

    CHECK(runtime::NextWindowAction(Phase::Checking, false, false, false) ==
          runtime::WindowAction::Wait);
    CHECK(runtime::NextWindowAction(Phase::Checking, false, false, true) ==
          runtime::WindowAction::Open);
    CHECK(runtime::NextWindowAction(Phase::UpdateAvailable, false, false, false) ==
          runtime::WindowAction::Open);
    CHECK(runtime::NextWindowAction(Phase::UpdateAvailable, false, true, true) ==
          runtime::WindowAction::FallbackPlay);
    CHECK(runtime::NextWindowAction(Phase::UpdateAvailable, true, true, true) ==
          runtime::WindowAction::Wait);
}

TEST_CASE("launcher: settings are data driven and custom sources require opt-in")
{
    const std::filesystem::path root = MakeTempDir("settings");
    const std::filesystem::path file = root / "bof3.toml";
    const runtime::LauncherSettings defaults = runtime::LoadSettings(file, {});
    CHECK(defaults.check_automatically);
    CHECK(defaults.repository == runtime::kDefaultUpdateRepository);
    CHECK(defaults.channel == "stable");
    CHECK(defaults.target == "auto");
    CHECK_FALSE(defaults.allow_custom_source);

    WriteText(file, R"(
[system.updates]
check_automatically = false
channel = "prerelease"
repository = "someone/mirror"
feed_url = "https://updates.example.org/feed.json"
download_base = "https://downloads.example.org/bof3"
allow_custom_source = true
skip_version = "0.5.0"
)");
    const runtime::LauncherSettings custom = runtime::LoadSettings(file, {});
    CHECK_FALSE(custom.check_automatically);
    CHECK(custom.channel == "prerelease");
    CHECK(custom.repository == "someone/mirror");
    CHECK(custom.feed_url == "https://updates.example.org/feed.json");
    CHECK(custom.download_base == "https://downloads.example.org/bof3");
    CHECK(custom.allow_custom_source);
    CHECK(custom.skip_version == "0.5.0");
    runtime::ResolvedUpdateSource resolved;
    std::string error;
    CHECK(runtime::ResolveUpdateSource(custom.SourceConfig(), resolved, error));
    CHECK(resolved.custom);
    CHECK(resolved.download_base == "https://downloads.example.org/bof3/");
    CHECK(resolved.feed_url == "https://updates.example.org/feed.json");

    const runtime::LauncherSettings overridden = runtime::LoadSettings(
        file, {"--set", "updates.channel=stable", "--set", "updates.skip_version=0.6.0"});
    CHECK(overridden.channel == "stable");
    CHECK(overridden.skip_version == "0.6.0");

    const runtime::LauncherSettings malicious = runtime::LoadSettings(
        file, {"--set", "updates.feed_url=http://updates.example.org/feed.json"});
    CHECK_FALSE(runtime::ResolveUpdateSource(malicious.SourceConfig(), resolved, error));
    for (const std::string_view bad :
         {"updates.repository=../evil", "updates.channel=nightly",
          "updates.download_base=https://downloads.example.org/bof3?token=1"})
    {
        const runtime::LauncherSettings rejected =
            runtime::LoadSettings(file, {"--set", std::string(bad)});
        CHECK_FALSE(runtime::ResolveUpdateSource(rejected.SourceConfig(), resolved, error));
    }
    const runtime::LauncherSettings no_opt_in =
        runtime::LoadSettings(file, {"--set", "updates.allow_custom_source=false"});
    CHECK_FALSE(runtime::ResolveUpdateSource(no_opt_in.SourceConfig(), resolved, error));
    std::filesystem::remove_all(root);
}

TEST_CASE("launcher: bypasses update check only for informational and non-interactive CLI flags")
{
    for (const std::string_view flag :
         {"--version", "-V", "--help", "-h", "--help-all", "--build-info", "--doctor", "--headless",
          "--offscreen", "--load-only"})
    {
        CAPTURE(flag);
        runtime::Invocation inv;
        inv.game_args = {std::string(flag)};
        CHECK(runtime::ShouldBypassUpdateCheck(inv));
    }

    runtime::Invocation normal;
    normal.game_args = {"game.cue", "--fullscreen"};
    CHECK_FALSE(runtime::ShouldBypassUpdateCheck(normal));

    runtime::Invocation after_sep;
    after_sep.game_args = {"--", "--version"};
    CHECK_FALSE(runtime::ShouldBypassUpdateCheck(after_sep));

    for (const auto member :
         {&runtime::Invocation::check_update_cli, &runtime::Invocation::download_update_cli,
          &runtime::Invocation::update_on_next_launch_cli, &runtime::Invocation::force_update_cli})
    {
        runtime::Invocation inv;
        inv.game_args = {"--version"};
        inv.*member = true;
        CHECK_FALSE(runtime::ShouldBypassUpdateCheck(inv));
    }

    runtime::Invocation force_cfg;
    force_cfg.game_args = {"--headless"};
    force_cfg.settings.force_update = true;
    CHECK_FALSE(runtime::ShouldBypassUpdateCheck(force_cfg));
}

TEST_CASE("launcher: update card layout is contained with generous hit targets")
{
    runtime::CardModel available;
    available.page = runtime::Page::Available;
    available.badge = "Update available";
    available.heading = "A new version is ready";
    available.versions = "0.4.1  ->  0.5.0";
    available.title = "Enhanced 0.5.0";
    available.message = "Download and install it now, or keep playing and update later.";
    available.notes =
        "Improves settings layout, adds faster loading, updates the launcher, and includes "
        "accessibility adjustments for small handheld screens.";
    available.actions = {runtime::CardAction::UpdateNow, runtime::CardAction::Later};

    runtime::CardModel failed = available;
    failed.page = runtime::Page::Failed;
    failed.badge = "Update failed";
    failed.heading = "The update did not finish";
    failed.message =
        "The downloaded update did not pass verification and was discarded. Try again.";
    failed.notes = "Details: Downloaded archive failed SHA-256 verification";
    failed.actions = {runtime::CardAction::TryAgain, runtime::CardAction::Later};

    runtime::Strings localized;
    localized.update_now = "Jetzt aktualisieren";
    localized.later = "Später";
    localized.try_again = "Erneut versuchen";

    const std::array<std::pair<const char*, ui::Vec2>, 7> sizes = {{
        {"640x360", {640.0F, 360.0F}},
        {"1024x768", {1024.0F, 768.0F}},
        {"1280x720", {1280.0F, 720.0F}},
        {"1280x800", {1280.0F, 800.0F}},
        {"1920x1080", {1920.0F, 1080.0F}},
        {"2560x1080", {2560.0F, 1080.0F}},
        {"3840x1080", {3840.0F, 1080.0F}},
    }};
    float card_w_1080 = 0.0F;
    for (const auto& [name, size] : sizes)
    {
        CheckCardLayout(std::string(name) + " available", size, available);
        CheckCardLayout(std::string(name) + " failed", size, failed);
        CheckCardLayout(std::string(name) + " localized", size, available, localized);

        ui::Backend backend;
        backend.InitHeadless();
        backend.BeginFrame(size);
        const ui::UITheme ui_theme = ui::MakeNeutralTheme();
        const ui::UIFrame f_lo = ui::MakeFrame(size, 1.0F, {0.0F, 0.0F, 320.0F, 240.0F});
        const ui::Canvas c_lo(&backend, f_lo);
        const runtime::CardLayout l_lo = runtime::LayoutCard(c_lo, f_lo, available, {}, ui_theme);
        if (size.x == 1280.0F && size.y == 800.0F)
        {
            CHECK(l_lo.handheld);
            CHECK(l_lo.heading_font >= 26.0F);
            CHECK(l_lo.body_font >= 18.0F);
            CHECK(l_lo.action_font >= 16.0F);
            CHECK(l_lo.button_height >= 48.0F);
            const ui::UIFrame f_hi = ui::MakeFrame(size, 1.0F, {0.0F, 0.0F, 2560.0F, 1920.0F});
            const ui::Canvas c_hi(&backend, f_hi);
            const runtime::CardLayout l_hi =
                runtime::LayoutCard(c_hi, f_hi, available, {}, ui_theme);
            CHECK(l_lo.card.x0 == doctest::Approx(l_hi.card.x0));
            CHECK(l_lo.card.y0 == doctest::Approx(l_hi.card.y0));
            CHECK(l_lo.card.x1 == doctest::Approx(l_hi.card.x1));
            CHECK(l_lo.card.y1 == doctest::Approx(l_hi.card.y1));
            CHECK(l_lo.body_font == doctest::Approx(l_hi.body_font));
        }
        if (size.x == 1920.0F && size.y == 1080.0F)
        {
            card_w_1080 = l_lo.card.W();
        }
        if (size.x >= 2560.0F)
        {
            CHECK(l_lo.card.W() == doctest::Approx(card_w_1080));
        }
        backend.EndFrame();
        backend.Shutdown();
    }
}

#if !CORE_PLATFORM_WINDOWS
TEST_CASE("launcher: end-to-end check, download, verify, stage and apply")
{
    const std::filesystem::path root = MakeTempDir("flow");
    const std::filesystem::path install = root / "game";
    const std::filesystem::path config_dir = root / "config";
    const std::string exe = std::string(runtime::ReleaseExecutableName());
    WriteText(install / exe, "old-binary");
    WriteText(install / "saves/keep.sav", "keep-save");
    WriteText(install / "bof3.toml", "keep=config");
    WriteText(install / "README.md", "old-readme");

    const std::filesystem::path payload_root = root / "payload";
    WriteText(payload_root / "pkg" / exe, "new-binary");
    WriteText(payload_root / "pkg" / "README.md", "new-readme");
    const std::string target = runtime::UpdateTargetTriple();
    const std::string asset = runtime::ReleaseAssetName("9.9.9", target);
    const std::filesystem::path archive = root / asset;
    CHECK(CreateTarArchive(archive, payload_root));
    const std::string digest = SHA256File(archive);
    const std::uintmax_t archive_size = std::filesystem::file_size(archive);

    const std::filesystem::path fake = root / "fake-curl.sh";
    WriteText(fake,
              std::format("#!/bin/sh\n"
                          "url=\"\"\n"
                          "for arg in \"$@\"; do url=\"$arg\"; done\n"
                          "emit() {{ printf 'HTTP/1.1 200 OK\\r\\nContent-Length: %s\\r\\n\\r\\n' "
                          "\"$(wc -c < \"$1\")\"; cat \"$1\"; }}\n"
                          "case \"$url\" in\n"
                          "  */releases/latest) emit '{}' ;;\n"
                          "  */SHA256SUMS.txt) emit '{}' ;;\n"
                          "  *) emit '{}' ;;\n"
                          "esac\n",
                          (root / "release.json").string(), (root / "sums.txt").string(),
                          archive.string()));
    std::filesystem::permissions(fake, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace);
    WriteText(
        root / "release.json",
        std::format(
            R"({{"tag_name":"v9.9.9","name":"Enhanced 9.9.9","body":"Ready for Steam Deck.","assets":[{{"name":"{}","size":{}}}]}})",
            asset, archive_size));
    WriteText(root / "sums.txt", std::format("{}  {}\n", digest, asset));

    const char* previous_curl = std::getenv("BOF3_CURL");
    const std::string saved_curl = previous_curl != nullptr ? previous_curl : "";
    const bool had_curl = previous_curl != nullptr;
    CHECK(SDL_setenv_unsafe("BOF3_CURL", fake.c_str(), 1) == 0);

    runtime::Invocation invocation;
    invocation.install_dir = install;
    invocation.game_executable = install / exe;
    invocation.launcher_executable = fake;
    invocation.settings_file = config_dir / "bof3.toml";
    invocation.game_args = {"--example"};
    invocation.settings.config_file = invocation.settings_file;
    invocation.settings.check_automatically = true;

    runtime::UpdateSession session(invocation);
    session.StartCheck();
    CHECK(WaitFor(session, [](const runtime::SessionSnapshot& observed)
                  { return observed.phase != runtime::Phase::Checking; }));
    runtime::SessionSnapshot snapshot = session.Snapshot();
    CHECK(snapshot.phase == runtime::Phase::UpdateAvailable);
    CHECK(snapshot.check.latest_version == "9.9.9");
    CHECK(snapshot.check.release_notes == "Ready for Steam Deck.");

    session.StartUpdate();
    CHECK(WaitFor(session,
                  [](const runtime::SessionSnapshot& observed)
                  {
                      return observed.phase == runtime::Phase::Launching ||
                             observed.phase == runtime::Phase::Failed;
                  }));
    snapshot = session.Snapshot();
    CHECK(snapshot.phase == runtime::Phase::Launching);
    CHECK(ReadText(install / exe) == "new-binary");
    CHECK(ReadText(install / "README.md") == "new-readme");
    CHECK(ReadText(install / "saves/keep.sav") == "keep-save");
    CHECK(ReadText(install / "bof3.toml") == "keep=config");
    CHECK(ReadText(root / "game.previous" / exe) == "old-binary");
    CHECK_FALSE(std::filesystem::exists(root / "game.update-staging"));
    CHECK_FALSE(std::filesystem::exists(install / ".update-new"));

    const std::filesystem::path offline_fake = root / "offline-curl.sh";
    WriteText(offline_fake, "#!/bin/sh\nexit 1\n");
    std::filesystem::permissions(offline_fake, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace);
    CHECK(SDL_setenv_unsafe("BOF3_CURL", offline_fake.c_str(), 1) == 0);
    runtime::Invocation offline_invocation = invocation;
    offline_invocation.settings_file = root / "offline" / "bof3.toml";
    offline_invocation.settings.config_file = offline_invocation.settings_file;
    runtime::UpdateSession offline(offline_invocation);
    offline.StartCheck();
    CHECK(WaitFor(offline, [](const runtime::SessionSnapshot& observed)
                  { return observed.phase != runtime::Phase::Checking; }));
    CHECK(offline.Snapshot().phase == runtime::Phase::UpToDate);

    if (had_curl)
    {
        (void)SDL_setenv_unsafe("BOF3_CURL", saved_curl.c_str(), 1);
    }
    else
    {
        (void)SDL_unsetenv_unsafe("BOF3_CURL");
    }
    std::filesystem::remove_all(root);
}

TEST_CASE("launcher: registered content update session with local manifest and HTTP fixture")
{
    const std::filesystem::path root = MakeTempDir("content_session");
    const std::filesystem::path install = root / "game";
    const std::filesystem::path config_dir = root / "config";
    const std::string exe = std::string(runtime::ReleaseExecutableName());
    WriteText(install / exe, "old-binary");
    WriteText(install / "saves/keep.sav", "keep-save");
    WriteText(install / "mods/user.pk4", "user-mod");
    const std::string content_body = "registered-content-v1";
    const std::filesystem::path content_file = root / "content.pk4";
    WriteText(content_file, content_body);
    const std::string content_sha = SHA256File(content_file);
    const std::filesystem::path manifest = root / "content.toml";
    WriteText(manifest, std::format(R"(version = 1
[[entries]]
id = "content"
type = "file"
revision = "1"
url = "https://content.example.test/content.pk4"
size = {}
sha256 = "{}"
target = "mods/content.pk4"
)",
                                    content_body.size(), content_sha));
    const std::filesystem::path fake = root / "content-curl.sh";
    WriteText(fake,
              std::format("#!/bin/sh\n"
                          "url=\"\"\n"
                          "for arg in \"$@\"; do url=\"$arg\"; done\n"
                          "case \"$url\" in\n"
                          "  *content.example.test*) printf 'HTTP/1.1 200 OK\\r\\nContent-Length: "
                          "%s\\r\\n\\r\\n' \"$(wc -c < '{}')\"; cat '{}' ;;\n"
                          "  *) exit 1 ;;\n"
                          "esac\n",
                          content_file.string(), content_file.string()));
    std::filesystem::permissions(fake, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace);
    const char* previous_curl = std::getenv("BOF3_CURL");
    const std::string saved_curl = previous_curl != nullptr ? previous_curl : "";
    const bool had_curl = previous_curl != nullptr;
    CHECK(SDL_setenv_unsafe("BOF3_CURL", fake.c_str(), 1) == 0);

    runtime::Invocation invocation;
    invocation.install_dir = install;
    invocation.game_executable = install / exe;
    invocation.launcher_executable = fake;
    invocation.settings_file = config_dir / "bof3.toml";
    invocation.settings.config_file = invocation.settings_file;
    invocation.settings.content.enabled = true;
    invocation.settings.content.allow_custom_source = true;
    invocation.settings.content.manifest_file = manifest.string();

    runtime::UpdateSession session(invocation);
    session.StartCheck();
    CHECK(WaitFor(session, [](const runtime::SessionSnapshot& observed)
                  { return observed.phase != runtime::Phase::Checking; }));
    runtime::SessionSnapshot snapshot = session.Snapshot();
    CHECK(snapshot.phase == runtime::Phase::UpdateAvailable);
    CHECK_FALSE(snapshot.self_update_available);
    CHECK(snapshot.content_update_available);
    CHECK(snapshot.content_update_count == 1U);
    CHECK(snapshot.content_summary == "content 1");

    session.StartUpdate();
    CHECK(WaitFor(session,
                  [](const runtime::SessionSnapshot& observed)
                  {
                      return observed.phase == runtime::Phase::Launching ||
                             observed.phase == runtime::Phase::Failed;
                  }));
    CHECK(session.Snapshot().phase == runtime::Phase::Launching);
    CHECK(ReadText(install / "mods/content.pk4") == content_body);
    CHECK(ReadText(install / "mods/user.pk4") == "user-mod");
    CHECK(ReadText(install / "saves/keep.sav") == "keep-save");
    CHECK(ReadText(install / exe) == "old-binary");
    CHECK(std::filesystem::exists(config_dir / std::string(runtime::kContentStateFileName)));

    runtime::UpdateSession repeat(invocation);
    repeat.StartCheck();
    CHECK(WaitFor(repeat, [](const runtime::SessionSnapshot& observed)
                  { return observed.phase != runtime::Phase::Checking; }));
    CHECK(repeat.Snapshot().phase == runtime::Phase::UpToDate);

    // A verification failure leaves the previously installed content intact.
    WriteText(manifest, std::format(R"(version = 1
[[entries]]
id = "content"
type = "file"
revision = "2"
url = "https://content.example.test/content.pk4"
size = {}
sha256 = "{}"
target = "mods/content.pk4"
)",
                                    content_body.size(), std::string(64U, '0')));
    runtime::UpdateSession bad(invocation);
    bad.StartCheck();
    CHECK(WaitFor(bad, [](const runtime::SessionSnapshot& observed)
                  { return observed.phase != runtime::Phase::Checking; }));
    CHECK(bad.Snapshot().phase == runtime::Phase::UpdateAvailable);
    bad.StartUpdate();
    CHECK(WaitFor(bad,
                  [](const runtime::SessionSnapshot& observed)
                  {
                      return observed.phase == runtime::Phase::Launching ||
                             observed.phase == runtime::Phase::Failed;
                  }));
    CHECK(bad.Snapshot().phase == runtime::Phase::Failed);
    CHECK(bad.Snapshot().error.find("verification") != std::string::npos);
    CHECK(bad.Snapshot().technical_detail.find("SHA-256") != std::string::npos);
    bad.Later();
    CHECK(bad.Snapshot().phase == runtime::Phase::Launching);
    CHECK(ReadText(install / "mods/content.pk4") == content_body);

    if (had_curl)
    {
        (void)SDL_setenv_unsafe("BOF3_CURL", saved_curl.c_str(), 1);
    }
    else
    {
        (void)SDL_unsetenv_unsafe("BOF3_CURL");
    }
    std::filesystem::remove_all(root);
}

#endif

TEST_CASE("launcher: prompt, timeout, frequency and content settings are data driven")
{
    const std::filesystem::path root = MakeTempDir("prompt_settings");
    const std::filesystem::path file = root / "bof3.toml";
    const runtime::LauncherSettings defaults = runtime::LoadSettings(file, {});
    CHECK(defaults.prompt_enabled);
    CHECK_FALSE(defaults.auto_apply);
    CHECK(defaults.show_changelog);
    CHECK(defaults.prompt_timeout_seconds == 10);
    CHECK(defaults.check_frequency_hours == 0);
    CHECK(defaults.content.enabled);
    CHECK_FALSE(defaults.content.auto_update);
    CHECK_FALSE(defaults.content.allow_custom_source);

    WriteText(file, R"(
[system.updates]
prompt_enabled = false
auto_apply = true
show_changelog = false
prompt_timeout_seconds = 0
check_frequency_hours = 12
[system.content]
enabled = false
auto_update = true
allow_custom_source = true
manifest_url = "https://updates.example.org/content.toml"
manifest_file = "content.toml"
)");
    const runtime::LauncherSettings custom = runtime::LoadSettings(file, {});
    CHECK_FALSE(custom.prompt_enabled);
    CHECK(custom.auto_apply);
    CHECK_FALSE(custom.show_changelog);
    CHECK(custom.prompt_timeout_seconds == 0);
    CHECK(custom.check_frequency_hours == 12);
    CHECK_FALSE(custom.content.enabled);
    CHECK(custom.content.auto_update);
    CHECK(custom.content.allow_custom_source);
    CHECK(custom.content.manifest_url == "https://updates.example.org/content.toml");
    CHECK(custom.content.manifest_file == "content.toml");

    const runtime::LauncherSettings overridden = runtime::LoadSettings(
        file, {"--set", "updates.prompt_timeout_seconds=30", "--set", "updates.prompt_enabled=true",
               "--set", "content.auto_update=false"});
    CHECK(overridden.prompt_timeout_seconds == 30);
    CHECK(overridden.prompt_enabled);
    CHECK_FALSE(overridden.content.auto_update);

    using runtime::StartupDecision;
    CHECK(runtime::DecideStartupUpdate(true, false, false, true, false) == StartupDecision::Prompt);
    CHECK(runtime::DecideStartupUpdate(true, false, false, false, true) == StartupDecision::Prompt);
    CHECK(runtime::DecideStartupUpdate(true, true, false, true, false) ==
          StartupDecision::AutoUpdate);
    CHECK(runtime::DecideStartupUpdate(true, true, false, false, true) ==
          StartupDecision::AutoUpdate);
    CHECK(runtime::DecideStartupUpdate(true, false, true, false, true) ==
          StartupDecision::AutoUpdate);
    CHECK(runtime::DecideStartupUpdate(true, false, true, true, true) == StartupDecision::Prompt);
    CHECK(runtime::DecideStartupUpdate(false, false, false, true, true) == StartupDecision::Skip);
    CHECK(runtime::DecideStartupUpdate(false, false, true, false, true) ==
          StartupDecision::AutoUpdate);

    CHECK_FALSE(runtime::AutoContinueElapsed(0, 999999));
    CHECK(runtime::CountdownSeconds(0, 0) == 0);
    CHECK_FALSE(runtime::AutoContinueElapsed(10, 9999));
    CHECK(runtime::AutoContinueElapsed(10, 10000));
    CHECK(runtime::CountdownSeconds(10, 0) == 10);
    CHECK(runtime::CountdownSeconds(10, 1001) == 9);
    CHECK(runtime::CountdownSeconds(10, 10000) == 0);

    const std::filesystem::path data = root / "data";
    CHECK(runtime::AutomaticCheckDue(data, 0, 100000));
    CHECK(runtime::AutomaticCheckDue(data, 24, 100000));
    runtime::RecordAutomaticCheck(data, 100000);
    CHECK_FALSE(runtime::AutomaticCheckDue(data, 24, 100000 + 3600));
    CHECK_FALSE(runtime::AutomaticCheckDue(data, 24, 100000 + 86399));
    CHECK(runtime::AutomaticCheckDue(data, 24, 100000 + 86400));
    CHECK(runtime::AutomaticCheckDue(data, 24, 99999));
    std::filesystem::remove_all(root);
}

TEST_CASE("launcher: card decision, changelog, countdown and content presentation")
{
    runtime::SessionSnapshot snapshot;
    snapshot.phase = runtime::Phase::UpdateAvailable;
    snapshot.self_update_available = true;
    snapshot.check.current_version = "0.5.0";
    snapshot.check.latest_version = "0.6.0";
    snapshot.check.release_title = "Enhanced 0.6.0";
    snapshot.check.release_notes = "Changelog details for 0.6.0";
    snapshot.content_update_available = true;
    snapshot.content_summary = "content 1";
    const runtime::Strings strings;

    runtime::CardModel card = runtime::BuildCard(snapshot, strings, true, 7);
    CHECK(card.page == runtime::Page::Available);
    CHECK(card.actions.size() == 3U);
    CHECK(card.actions[0] == runtime::CardAction::UpdateNow);
    CHECK(card.actions[1] == runtime::CardAction::Later);
    CHECK(card.actions[2] == runtime::CardAction::SkipVersion);
    CHECK(card.title == "Enhanced 0.6.0");
    CHECK(card.versions == "v0.5.0 -> v0.6.0");
    CHECK(card.verified_badge == strings.verified_badge);
    CHECK(card.notes.find("Changelog details for 0.6.0") != std::string::npos);
    CHECK(card.notes.find("Registered content: content 1") != std::string::npos);
    CHECK(card.message.find("7s") != std::string::npos);

    card = runtime::BuildCard(snapshot, strings, false, 0);
    CHECK(card.notes.find("Changelog details") == std::string::npos);
    CHECK(card.notes.find("Registered content: content 1") != std::string::npos);
    CHECK(card.message.find("7s") == std::string::npos);

    runtime::SessionSnapshot content_only;
    content_only.phase = runtime::Phase::UpdateAvailable;
    content_only.content_update_available = true;
    content_only.content_summary = "content 1";
    card = runtime::BuildCard(content_only, strings, true, 0);
    CHECK(card.badge == strings.content_available_badge);
    CHECK(card.heading == strings.content_available_title);
    CHECK(card.title == "content 1");
    CHECK(card.actions.size() == 2U);

    runtime::SessionSnapshot failed;
    failed.phase = runtime::Phase::Failed;
    failed.error = "The update did not finish";
    failed.technical_detail = "download failed";
    card = runtime::BuildCard(failed, strings, true, 3);
    CHECK(card.actions.size() == 2U);
    CHECK(card.actions[0] == runtime::CardAction::TryAgain);
    CHECK(card.actions[1] == runtime::CardAction::Later);
    CHECK(card.notes == strings.failed_fallback);
    CHECK(card.message.find("3s") != std::string::npos);
}

TEST_CASE("launcher: channel selection, CLI flags and setting aliases")
{
    const std::filesystem::path root = MakeTempDir("channel_cli");
    const std::filesystem::path file = root / "bof3.toml";
    WriteText(file, R"(
[system.updates]
auto_check = false
channel = "beta"
skipped_version = "0.8.0"
)");
    const runtime::LauncherSettings loaded = runtime::LoadSettings(file, {});
    CHECK_FALSE(loaded.check_automatically);
    CHECK(loaded.channel == "beta");
    CHECK(loaded.skip_version == "0.8.0");

    for (const std::string_view ch : {"stable", "beta", "dev"})
    {
        runtime::LauncherSettings cfg;
        cfg.channel = std::string(ch);
        runtime::ResolvedUpdateSource resolved;
        std::string error;
        CHECK(runtime::ResolveUpdateSource(cfg.SourceConfig(), resolved, error));
        CHECK_FALSE(resolved.custom);
        CHECK(resolved.channel == ch);
    }

    std::array<std::string, 5> args = {"bof3-launcher", "--check-update", "--update-on-next-launch",
                                       "--force-update", "--update-channel=dev"};
    std::array<char*, 5> argv = {args[0].data(), args[1].data(), args[2].data(), args[3].data(),
                                 args[4].data()};
    const runtime::Invocation parsed =
        runtime::ParseInvocation(static_cast<int>(argv.size()), argv.data());
    CHECK(parsed.cli_error.empty());
    CHECK(parsed.check_update_cli);
    CHECK(parsed.update_on_next_launch_cli);
    CHECK(parsed.force_update_cli);
    CHECK(parsed.settings.force_update);
    CHECK(parsed.settings.channel == "dev");

    std::array<std::string, 2> bad_args = {"bof3-launcher", "--update-channel=bogus"};
    std::array<char*, 2> bad_argv = {bad_args[0].data(), bad_args[1].data()};
    const runtime::Invocation rejected =
        runtime::ParseInvocation(static_cast<int>(bad_argv.size()), bad_argv.data());
    CHECK_FALSE(rejected.cli_error.empty());

    // Beta/dev feed selection skips draft releases and prefers prerelease for beta.
    const std::string array_json =
        R"([{"tag_name":"v2.0.0-draft","draft":true,"prerelease":true},)"
        R"({"tag_name":"v1.9.0","draft":false,"prerelease":false},)"
        R"({"tag_name":"v2.0.0-beta.1","draft":false,"prerelease":true}])";
    const auto array_fetch = [&array_json](std::string_view, std::size_t)
    {
        const auto* ptr = reinterpret_cast<const std::byte*>(array_json.data());
        return runtime::UpdateFetchResult{
            .ok = true, .body = {ptr, ptr + array_json.size()}, .error = {}};
    };
    runtime::UpdateSourceConfig beta_cfg;
    beta_cfg.channel = "beta";
    const runtime::UpdateCheck beta_check =
        runtime::CheckForUpdateWithSourceAndFetcher(beta_cfg, array_fetch, "1.0.0");
    CHECK(beta_check.ok);
    CHECK(beta_check.latest_version == "2.0.0-beta.1");

    runtime::UpdateSourceConfig dev_cfg;
    dev_cfg.channel = "dev";
    const runtime::UpdateCheck dev_check =
        runtime::CheckForUpdateWithSourceAndFetcher(dev_cfg, array_fetch, "1.0.0");
    CHECK(dev_check.ok);
    CHECK(dev_check.latest_version == "2.0.0-beta.1");

    std::filesystem::remove_all(root);
}

TEST_CASE("updater: pending update manifest roundtrip, validation and rollback cleanup")
{
    const std::filesystem::path root = MakeTempDir("pending_manifest");
    const std::filesystem::path install = root / "game";
    const std::filesystem::path staging = root / "game.update-staging";
    const std::filesystem::path backup = root / "game.previous";
    const std::filesystem::path data = root / "data";
    const std::string exe = std::string(runtime::ReleaseExecutableName());
    const std::string valid_sha(64U, 'a');

    WriteText(install / exe, "v1-binary");
    WriteText(install / "saves/slot1.sav", "save-data");
    WriteText(staging / exe, "v2-binary");
    WriteText(staging / "notes.txt", "v2-notes");

    runtime::PendingUpdateManifest manifest;
    manifest.version = "2.0.0";
    manifest.tag = "v2.0.0";
    manifest.staging_dir = staging;
    manifest.backup_dir = backup;
    manifest.archive_sha256 = valid_sha;
    manifest.apply_on_next_launch = true;
    manifest.forced = true;
    manifest.channel = "beta";

    std::string error;
    CHECK(runtime::WritePendingUpdate(data, manifest, error));
    CHECK(std::filesystem::exists(runtime::PendingUpdatePath(data)));

    runtime::PendingUpdateManifest loaded;
    CHECK(runtime::ReadPendingUpdate(data, loaded, error));
    CHECK(loaded.version == "2.0.0");
    CHECK(loaded.tag == "v2.0.0");
    CHECK(loaded.staging_dir == staging);
    CHECK(loaded.backup_dir == backup);
    CHECK(loaded.archive_sha256 == valid_sha);
    CHECK(loaded.apply_on_next_launch);
    CHECK(loaded.forced);
    CHECK(loaded.channel == "beta");
    CHECK(runtime::ValidatePendingUpdate(loaded, install, error));

    const runtime::PendingApplyResult applied = runtime::ApplyPendingUpdateIfPresent(data, install);
    CHECK(applied.status == runtime::PendingApplyStatus::Applied);
    CHECK(applied.version == "2.0.0");
    CHECK_FALSE(std::filesystem::exists(runtime::PendingUpdatePath(data)));
    CHECK(test_util::ReadText(install / exe) == "v2-binary");
    CHECK(test_util::ReadText(backup / exe) == "v1-binary");

    // Corrupted staging (empty executable) must clean staging, restore backup if install broken,
    // and clear marker.
    const std::filesystem::path bad_staging = root / "bad.update-staging";
    WriteText(bad_staging / exe, "");
    manifest.staging_dir = bad_staging;
    manifest.version = "2.1.0";
    CHECK(runtime::WritePendingUpdate(data, manifest, error));
    CHECK_FALSE(runtime::ValidatePendingUpdate(manifest, install, error));

    std::filesystem::remove(install / exe);
    const runtime::PendingApplyResult cleaned = runtime::ApplyPendingUpdateIfPresent(data, install);
    CHECK(cleaned.status == runtime::PendingApplyStatus::InvalidCleaned);
    CHECK_FALSE(std::filesystem::exists(runtime::PendingUpdatePath(data)));
    CHECK_FALSE(std::filesystem::exists(bad_staging));
    CHECK(test_util::ReadText(install / exe) == "v1-binary");

    // Invalid SHA-256 digest is rejected.
    manifest.staging_dir = staging;
    manifest.archive_sha256 = "not-a-sha";
    CHECK_FALSE(runtime::WritePendingUpdate(data, manifest, error));

    // Malformed marker is cleaned on startup.
    WriteText(runtime::PendingUpdatePath(data), "not = [valid toml");
    const runtime::PendingApplyResult malformed =
        runtime::ApplyPendingUpdateIfPresent(data, install);
    CHECK(malformed.status == runtime::PendingApplyStatus::InvalidCleaned);
    CHECK_FALSE(std::filesystem::exists(runtime::PendingUpdatePath(data)));

    std::filesystem::remove_all(root);
}

#if !CORE_PLATFORM_WINDOWS
TEST_CASE("launcher: stage for next launch, skip version, force update on current version")
{
    const std::filesystem::path root = MakeTempDir("next_launch_force");
    const std::filesystem::path install = root / "game";
    const std::filesystem::path config_dir = root / "config";
    const std::filesystem::path settings_file = config_dir / "bof3.toml";
    const std::string exe = std::string(runtime::ReleaseExecutableName());
    const std::string current_ver(core::GetBuildInfo().version);
    WriteText(install / exe, "current-binary");
    WriteText(install / "saves/keep.sav", "keep-save");

    const std::filesystem::path payload_root = root / "payload";
    WriteText(payload_root / "pkg" / exe, "staged-binary");
    const std::string target = runtime::UpdateTargetTriple();
    const std::string next_ver = "9.8.7";
    const std::string next_asset = runtime::ReleaseAssetName(next_ver, target);
    const std::filesystem::path next_archive = root / next_asset;
    CHECK(CreateTarArchive(next_archive, payload_root));
    const std::string next_sha = SHA256File(next_archive);

    const std::string cur_asset = runtime::ReleaseAssetName(current_ver, target);
    const std::filesystem::path cur_archive = root / cur_asset;
    CHECK(CreateTarArchive(cur_archive, payload_root));
    const std::string cur_sha = SHA256File(cur_archive);

    const std::filesystem::path fake = root / "fake-curl.sh";
    WriteText(fake,
              std::format("#!/bin/sh\n"
                          "url=\"\"\n"
                          "for arg in \"$@\"; do url=\"$arg\"; done\n"
                          "emit() {{ printf 'HTTP/1.1 200 OK\\r\\nContent-Length: %s\\r\\n\\r\\n' "
                          "\"$(wc -c < \"$1\")\"; cat \"$1\"; }}\n"
                          "case \"$url\" in\n"
                          "  */releases/latest) emit '{}' ;;\n"
                          "  */SHA256SUMS.txt) emit '{}' ;;\n"
                          "  *{}*) emit '{}' ;;\n"
                          "  *) emit '{}' ;;\n"
                          "esac\n",
                          (root / "release.json").string(), (root / "sums.txt").string(), cur_asset,
                          cur_archive.string(), next_archive.string()));
    std::filesystem::permissions(fake, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace);
    WriteText(
        root / "release.json",
        std::format(
            R"({{"tag_name":"v{}","name":"Enhanced {}","body":"Next launch build.","assets":[{{"name":"{}","size":{}}}]}})",
            next_ver, next_ver, next_asset, std::filesystem::file_size(next_archive)));
    WriteText(root / "sums.txt",
              std::format("{}  {}\n{}  {}\n", next_sha, next_asset, cur_sha, cur_asset));

    const char* previous_curl = std::getenv("BOF3_CURL");
    const std::string saved_curl = previous_curl != nullptr ? previous_curl : "";
    const bool had_curl = previous_curl != nullptr;
    CHECK(SDL_setenv_unsafe("BOF3_CURL", fake.c_str(), 1) == 0);

    runtime::Invocation inv;
    inv.install_dir = install;
    inv.game_executable = install / exe;
    inv.launcher_executable = fake;
    inv.settings_file = settings_file;
    inv.settings.config_file = settings_file;
    inv.settings.check_automatically = true;

    // 1. Check -> Stage for next launch (does NOT modify install yet).
    runtime::UpdateSession stage_session(inv);
    stage_session.StartCheck();
    CHECK(WaitFor(stage_session, [](const runtime::SessionSnapshot& s)
                  { return s.phase != runtime::Phase::Checking; }));
    CHECK(stage_session.Snapshot().phase == runtime::Phase::UpdateAvailable);
    stage_session.ApplyOnNextLaunch();
    CHECK(WaitFor(
        stage_session, [](const runtime::SessionSnapshot& s)
        { return s.phase == runtime::Phase::Launching || s.phase == runtime::Phase::Failed; }));
    CHECK(stage_session.Snapshot().phase == runtime::Phase::Launching);
    CHECK(stage_session.Snapshot().staged_for_next_launch);
    CHECK(ReadText(install / exe) == "current-binary");
    CHECK(std::filesystem::exists(runtime::PendingUpdatePath(config_dir)));

    // 2. Next launch validates & applies atomically.
    const runtime::PendingApplyResult applied =
        runtime::ApplyPendingUpdateIfPresent(config_dir, install);
    CHECK(applied.status == runtime::PendingApplyStatus::Applied);
    CHECK(ReadText(install / exe) == "staged-binary");
    CHECK(ReadText(install / "saves/keep.sav") == "keep-save");
    CHECK_FALSE(std::filesystem::exists(runtime::PendingUpdatePath(config_dir)));

    // 3. Skip version persists and suppresses subsequent checks.
    runtime::UpdateSession skip_session(inv);
    skip_session.StartCheck();
    CHECK(WaitFor(skip_session, [](const runtime::SessionSnapshot& s)
                  { return s.phase != runtime::Phase::Checking; }));
    CHECK(skip_session.Snapshot().phase == runtime::Phase::UpdateAvailable);
    skip_session.SkipVersion();
    const runtime::LauncherSettings after_skip = runtime::LoadSettings(settings_file, {});
    CHECK(after_skip.skip_version == next_ver);
    inv.settings.skip_version = after_skip.skip_version;

    runtime::UpdateSession suppressed(inv);
    suppressed.StartCheck();
    CHECK(WaitFor(suppressed, [](const runtime::SessionSnapshot& s)
                  { return s.phase != runtime::Phase::Checking; }));
    CHECK(suppressed.Snapshot().phase == runtime::Phase::UpToDate);

    // 4. Force update on current version (latest == current) still downloads and verifies.
    WriteText(
        root / "release.json",
        std::format(
            R"({{"tag_name":"v{}","name":"Current {}","body":"Repair.","assets":[{{"name":"{}","size":{}}}]}})",
            current_ver, current_ver, cur_asset, std::filesystem::file_size(cur_archive)));
    WriteText(install / exe, "corrupted-binary");
    runtime::Invocation force_inv = inv;
    force_inv.settings.force_update = true;
    runtime::UpdateSession force_session(force_inv);
    force_session.StartCheck();
    CHECK(WaitFor(force_session, [](const runtime::SessionSnapshot& s)
                  { return s.phase != runtime::Phase::Checking; }));
    CHECK(force_session.Snapshot().phase == runtime::Phase::UpdateAvailable);
    CHECK(force_session.Snapshot().forced);
    force_session.StartUpdate();
    CHECK(WaitFor(
        force_session, [](const runtime::SessionSnapshot& s)
        { return s.phase == runtime::Phase::Launching || s.phase == runtime::Phase::Failed; }));
    CHECK(force_session.Snapshot().phase == runtime::Phase::Launching);
    CHECK(ReadText(install / exe) == "staged-binary");

    if (had_curl)
    {
        (void)SDL_setenv_unsafe("BOF3_CURL", saved_curl.c_str(), 1);
    }
    else
    {
        (void)SDL_unsetenv_unsafe("BOF3_CURL");
    }
    std::filesystem::remove_all(root);
}
#endif
