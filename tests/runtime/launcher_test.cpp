#include "base/os.h"
#include "launcher/config.h"
#include "launcher/flow.h"
#include "launcher/state.h"
#include "launcher/ui/card.h"
#include "ui/toolkit/backend.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/theme.h"
#include "updater/content.h"
#include "updater/update.h"
#include <SDL3/SDL_process.h>
#include <picosha2.h>

#include <array>
#include <atomic>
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
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace
{
namespace ui = engine::ui;
namespace theme = engine::theme;

std::filesystem::path MakeTempDir(std::string_view name)
{
    static std::atomic<unsigned> s_counter{0U};
    const auto path = std::filesystem::temp_directory_path() /
                      std::format("bof3_launcher_test_{}_{}", name,
                                  s_counter.fetch_add(1U, std::memory_order_relaxed));
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
    std::filesystem::create_directories(path);
    return path;
}

void WriteText(const std::filesystem::path& path, std::string_view text)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    CHECK(out.good());
    out << text;
}

#if !CORE_PLATFORM_WINDOWS
std::string ReadText(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

std::string Sha256File(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)),
                                     std::istreambuf_iterator<char>());
    return picosha2::hash256_hex_string(bytes);
}
#endif

template <typename Predicate> bool WaitFor(launcher::UpdateSession& session, Predicate predicate)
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

void CheckCardLayout(const std::string& tag, ui::Vec2 size, const launcher::CardModel& model,
                     const launcher::Strings& strings = {})
{
    ui::Backend backend;
    backend.InitHeadless();
    backend.BeginFrame(size);
    const ui::UIFrame frame = ui::MakeFrame(size, 1.0F, {});
    ui::Probe probe;
    const ui::Canvas canvas(&backend, frame, &probe);
    const theme::UITheme ui_theme = theme::MakeNeutralTheme();
    launcher::DrawCard(canvas, frame, model, strings, 1, {10.0F, 10.0F}, ui_theme);
    backend.EndFrame();

    INFO(tag);
    const ui::Rect card = ProbeRect(probe, "update-card");
    CHECK_FALSE(card.Empty());
    CHECK(card.Inside(frame.Window()));

    const launcher::CardLayout layout =
        launcher::LayoutCard(canvas, frame, model, strings, ui_theme);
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
        CHECK(launcher::ActionAt(layout, center) == static_cast<int>(i));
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
    using launcher::Phase;
    CHECK(launcher::PageForPhase(Phase::Checking) == launcher::Page::Checking);
    CHECK(launcher::PageForPhase(Phase::UpdateAvailable) == launcher::Page::Available);
    CHECK(launcher::PageForPhase(Phase::Downloading) == launcher::Page::Progress);
    CHECK(launcher::PageForPhase(Phase::Failed) == launcher::Page::Failed);
    CHECK(launcher::PageForPhase(Phase::UpToDate) == launcher::Page::None);

    Phase phase = Phase::Checking;
    CHECK(launcher::EnterPhase(phase, Phase::UpdateAvailable));
    CHECK_FALSE(launcher::EnterPhase(phase, Phase::UpToDate));
    CHECK(phase == Phase::UpdateAvailable);
    CHECK(launcher::EnterPhase(phase, Phase::Downloading));
    CHECK(launcher::EnterPhase(phase, Phase::Verifying));
    CHECK(launcher::EnterPhase(phase, Phase::Extracting));
    CHECK(launcher::EnterPhase(phase, Phase::Preparing));
    CHECK(launcher::EnterPhase(phase, Phase::Applying));
    CHECK(launcher::EnterPhase(phase, Phase::Launching));
    CHECK_FALSE(launcher::EnterPhase(phase, Phase::Failed));

    CHECK(launcher::NextWindowAction(Phase::Checking, false, false, false) ==
          launcher::WindowAction::Wait);
    CHECK(launcher::NextWindowAction(Phase::Checking, false, false, true) ==
          launcher::WindowAction::Open);
    CHECK(launcher::NextWindowAction(Phase::UpdateAvailable, false, false, false) ==
          launcher::WindowAction::Open);
    CHECK(launcher::NextWindowAction(Phase::UpdateAvailable, false, true, true) ==
          launcher::WindowAction::FallbackPlay);
    CHECK(launcher::NextWindowAction(Phase::UpdateAvailable, true, true, true) ==
          launcher::WindowAction::Wait);
}

TEST_CASE("launcher: settings are data driven and custom sources require opt-in")
{
    const std::filesystem::path root = MakeTempDir("settings");
    const std::filesystem::path file = root / "bof3.toml";
    const launcher::Settings defaults = launcher::LoadSettings(file, {});
    CHECK(defaults.check_automatically);
    CHECK(defaults.repository == engine::kDefaultUpdateRepository);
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
    const launcher::Settings custom = launcher::LoadSettings(file, {});
    CHECK_FALSE(custom.check_automatically);
    CHECK(custom.channel == "prerelease");
    CHECK(custom.repository == "someone/mirror");
    CHECK(custom.feed_url == "https://updates.example.org/feed.json");
    CHECK(custom.download_base == "https://downloads.example.org/bof3");
    CHECK(custom.allow_custom_source);
    CHECK(custom.skip_version == "0.5.0");
    engine::ResolvedUpdateSource resolved;
    std::string error;
    CHECK(engine::ResolveUpdateSource(custom.SourceConfig(), resolved, error));
    CHECK(resolved.custom);
    CHECK(resolved.download_base == "https://downloads.example.org/bof3/");
    CHECK(resolved.feed_url == "https://updates.example.org/feed.json");

    const launcher::Settings overridden = launcher::LoadSettings(
        file, {"--set", "updates.channel=stable", "--set", "updates.skip_version=0.6.0"});
    CHECK(overridden.channel == "stable");
    CHECK(overridden.skip_version == "0.6.0");

    const launcher::Settings malicious = launcher::LoadSettings(
        file, {"--set", "updates.feed_url=http://updates.example.org/feed.json"});
    CHECK_FALSE(engine::ResolveUpdateSource(malicious.SourceConfig(), resolved, error));
    for (const std::string_view bad :
         {"updates.repository=../evil", "updates.channel=nightly",
          "updates.download_base=https://downloads.example.org/bof3?token=1"})
    {
        const launcher::Settings rejected =
            launcher::LoadSettings(file, {"--set", std::string(bad)});
        CHECK_FALSE(engine::ResolveUpdateSource(rejected.SourceConfig(), resolved, error));
    }
    const launcher::Settings no_opt_in =
        launcher::LoadSettings(file, {"--set", "updates.allow_custom_source=false"});
    CHECK_FALSE(engine::ResolveUpdateSource(no_opt_in.SourceConfig(), resolved, error));
    std::filesystem::remove_all(root);
}

TEST_CASE("launcher: update card layout is contained with generous hit targets")
{
    launcher::CardModel available;
    available.page = launcher::Page::Available;
    available.badge = "Update available";
    available.heading = "A new version is ready";
    available.versions = "0.4.1  ->  0.5.0";
    available.title = "Enhanced 0.5.0";
    available.message = "Download and install it now, or keep playing and update later.";
    available.notes =
        "Improves settings layout, adds faster loading, updates the launcher, and includes "
        "accessibility adjustments for small handheld screens.";
    available.actions = {launcher::CardAction::UpdateNow, launcher::CardAction::Later};

    launcher::CardModel failed = available;
    failed.page = launcher::Page::Failed;
    failed.badge = "Update failed";
    failed.heading = "The update did not finish";
    failed.message =
        "The downloaded update did not pass verification and was discarded. Try again.";
    failed.notes = "Details: Downloaded archive failed SHA-256 verification";
    failed.actions = {launcher::CardAction::TryAgain, launcher::CardAction::Later};

    launcher::Strings localized;
    localized.update_now = "Jetzt aktualisieren";
    localized.later = "Später";
    localized.try_again = "Erneut versuchen";

    const std::array<std::pair<const char*, ui::Vec2>, 4> sizes = {{
        {"640x360", {640.0F, 360.0F}},
        {"1280x720", {1280.0F, 720.0F}},
        {"1280x800", {1280.0F, 800.0F}},
        {"1920x1080", {1920.0F, 1080.0F}},
    }};
    for (const auto& [name, size] : sizes)
    {
        CheckCardLayout(std::string(name) + " available", size, available);
        CheckCardLayout(std::string(name) + " failed", size, failed);
        CheckCardLayout(std::string(name) + " localized", size, available, localized);
    }
}

#if !CORE_PLATFORM_WINDOWS
TEST_CASE("launcher: end-to-end check, download, verify, stage and apply")
{
    const std::filesystem::path root = MakeTempDir("flow");
    const std::filesystem::path install = root / "game";
    const std::filesystem::path config_dir = root / "config";
    const std::string exe = std::string(engine::ReleaseExecutableName());
    WriteText(install / exe, "old-binary");
    WriteText(install / "saves/keep.sav", "keep-save");
    WriteText(install / "bof3.toml", "keep=config");
    WriteText(install / "README.md", "old-readme");

    const std::filesystem::path payload_root = root / "payload";
    WriteText(payload_root / "pkg" / exe, "new-binary");
    WriteText(payload_root / "pkg" / "README.md", "new-readme");
    const std::string target = engine::UpdateTargetTriple();
    const std::string asset = engine::ReleaseAssetName("9.9.9", target);
    const std::filesystem::path archive = root / asset;
    CHECK(CreateTarArchive(archive, payload_root));
    const std::string digest = Sha256File(archive);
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

    launcher::Invocation invocation;
    invocation.install_dir = install;
    invocation.game_executable = install / exe;
    invocation.launcher_executable = fake;
    invocation.settings_file = config_dir / "bof3.toml";
    invocation.game_args = {"--example"};
    invocation.settings.config_file = invocation.settings_file;
    invocation.settings.check_automatically = true;

    launcher::UpdateSession session(invocation);
    session.StartCheck();
    CHECK(WaitFor(session, [](const launcher::SessionSnapshot& observed)
                  { return observed.phase != launcher::Phase::Checking; }));
    launcher::SessionSnapshot snapshot = session.Snapshot();
    CHECK(snapshot.phase == launcher::Phase::UpdateAvailable);
    CHECK(snapshot.check.latest_version == "9.9.9");
    CHECK(snapshot.check.release_notes == "Ready for Steam Deck.");

    session.StartUpdate();
    CHECK(WaitFor(session,
                  [](const launcher::SessionSnapshot& observed)
                  {
                      return observed.phase == launcher::Phase::Launching ||
                             observed.phase == launcher::Phase::Failed;
                  }));
    snapshot = session.Snapshot();
    CHECK(snapshot.phase == launcher::Phase::Launching);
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
    launcher::Invocation offline_invocation = invocation;
    offline_invocation.settings_file = root / "offline" / "bof3.toml";
    offline_invocation.settings.config_file = offline_invocation.settings_file;
    launcher::UpdateSession offline(offline_invocation);
    offline.StartCheck();
    CHECK(WaitFor(offline, [](const launcher::SessionSnapshot& observed)
                  { return observed.phase != launcher::Phase::Checking; }));
    CHECK(offline.Snapshot().phase == launcher::Phase::UpToDate);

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
    const std::string exe = std::string(engine::ReleaseExecutableName());
    WriteText(install / exe, "old-binary");
    WriteText(install / "saves/keep.sav", "keep-save");
    WriteText(install / "mods/user.pk4", "user-mod");
    const std::string content_body = "registered-content-v1";
    const std::filesystem::path content_file = root / "content.pk4";
    WriteText(content_file, content_body);
    const std::string content_sha = Sha256File(content_file);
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

    launcher::Invocation invocation;
    invocation.install_dir = install;
    invocation.game_executable = install / exe;
    invocation.launcher_executable = fake;
    invocation.settings_file = config_dir / "bof3.toml";
    invocation.settings.config_file = invocation.settings_file;
    invocation.settings.content.enabled = true;
    invocation.settings.content.allow_custom_source = true;
    invocation.settings.content.manifest_file = manifest.string();

    launcher::UpdateSession session(invocation);
    session.StartCheck();
    CHECK(WaitFor(session, [](const launcher::SessionSnapshot& observed)
                  { return observed.phase != launcher::Phase::Checking; }));
    launcher::SessionSnapshot snapshot = session.Snapshot();
    CHECK(snapshot.phase == launcher::Phase::UpdateAvailable);
    CHECK_FALSE(snapshot.self_update_available);
    CHECK(snapshot.content_update_available);
    CHECK(snapshot.content_update_count == 1U);
    CHECK(snapshot.content_summary == "content 1");

    session.StartUpdate();
    CHECK(WaitFor(session,
                  [](const launcher::SessionSnapshot& observed)
                  {
                      return observed.phase == launcher::Phase::Launching ||
                             observed.phase == launcher::Phase::Failed;
                  }));
    CHECK(session.Snapshot().phase == launcher::Phase::Launching);
    CHECK(ReadText(install / "mods/content.pk4") == content_body);
    CHECK(ReadText(install / "mods/user.pk4") == "user-mod");
    CHECK(ReadText(install / "saves/keep.sav") == "keep-save");
    CHECK(ReadText(install / exe) == "old-binary");
    CHECK(std::filesystem::exists(config_dir / std::string(engine::kContentStateFileName)));

    launcher::UpdateSession repeat(invocation);
    repeat.StartCheck();
    CHECK(WaitFor(repeat, [](const launcher::SessionSnapshot& observed)
                  { return observed.phase != launcher::Phase::Checking; }));
    CHECK(repeat.Snapshot().phase == launcher::Phase::UpToDate);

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
    launcher::UpdateSession bad(invocation);
    bad.StartCheck();
    CHECK(WaitFor(bad, [](const launcher::SessionSnapshot& observed)
                  { return observed.phase != launcher::Phase::Checking; }));
    CHECK(bad.Snapshot().phase == launcher::Phase::UpdateAvailable);
    bad.StartUpdate();
    CHECK(WaitFor(bad,
                  [](const launcher::SessionSnapshot& observed)
                  {
                      return observed.phase == launcher::Phase::Launching ||
                             observed.phase == launcher::Phase::Failed;
                  }));
    CHECK(bad.Snapshot().phase == launcher::Phase::Failed);
    CHECK(bad.Snapshot().error.find("verification") != std::string::npos);
    CHECK(bad.Snapshot().technical_detail.find("SHA-256") != std::string::npos);
    bad.Later();
    CHECK(bad.Snapshot().phase == launcher::Phase::Launching);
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
    const launcher::Settings defaults = launcher::LoadSettings(file, {});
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
    const launcher::Settings custom = launcher::LoadSettings(file, {});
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

    const launcher::Settings overridden = launcher::LoadSettings(
        file, {"--set", "updates.prompt_timeout_seconds=30", "--set", "updates.prompt_enabled=true",
               "--set", "content.auto_update=false"});
    CHECK(overridden.prompt_timeout_seconds == 30);
    CHECK(overridden.prompt_enabled);
    CHECK_FALSE(overridden.content.auto_update);

    using launcher::StartupDecision;
    CHECK(launcher::DecideStartupUpdate(true, false, false, true, false) ==
          StartupDecision::Prompt);
    CHECK(launcher::DecideStartupUpdate(true, false, false, false, true) ==
          StartupDecision::Prompt);
    CHECK(launcher::DecideStartupUpdate(true, true, false, true, false) ==
          StartupDecision::AutoUpdate);
    CHECK(launcher::DecideStartupUpdate(true, true, false, false, true) ==
          StartupDecision::AutoUpdate);
    CHECK(launcher::DecideStartupUpdate(true, false, true, false, true) ==
          StartupDecision::AutoUpdate);
    CHECK(launcher::DecideStartupUpdate(true, false, true, true, true) == StartupDecision::Prompt);
    CHECK(launcher::DecideStartupUpdate(false, false, false, true, true) == StartupDecision::Skip);
    CHECK(launcher::DecideStartupUpdate(false, false, true, false, true) ==
          StartupDecision::AutoUpdate);

    CHECK_FALSE(launcher::AutoContinueElapsed(0, 999999));
    CHECK(launcher::CountdownSeconds(0, 0) == 0);
    CHECK_FALSE(launcher::AutoContinueElapsed(10, 9999));
    CHECK(launcher::AutoContinueElapsed(10, 10000));
    CHECK(launcher::CountdownSeconds(10, 0) == 10);
    CHECK(launcher::CountdownSeconds(10, 1001) == 9);
    CHECK(launcher::CountdownSeconds(10, 10000) == 0);

    const std::filesystem::path data = root / "data";
    CHECK(launcher::AutomaticCheckDue(data, 0, 100000));
    CHECK(launcher::AutomaticCheckDue(data, 24, 100000));
    launcher::RecordAutomaticCheck(data, 100000);
    CHECK_FALSE(launcher::AutomaticCheckDue(data, 24, 100000 + 3600));
    CHECK_FALSE(launcher::AutomaticCheckDue(data, 24, 100000 + 86399));
    CHECK(launcher::AutomaticCheckDue(data, 24, 100000 + 86400));
    CHECK(launcher::AutomaticCheckDue(data, 24, 99999));
    std::filesystem::remove_all(root);
}

TEST_CASE("launcher: card decision, changelog, countdown and content presentation")
{
    launcher::SessionSnapshot snapshot;
    snapshot.phase = launcher::Phase::UpdateAvailable;
    snapshot.self_update_available = true;
    snapshot.check.current_version = "0.5.0";
    snapshot.check.latest_version = "0.6.0";
    snapshot.check.release_title = "Enhanced 0.6.0";
    snapshot.check.release_notes = "Changelog details for 0.6.0";
    snapshot.content_update_available = true;
    snapshot.content_summary = "content 1";
    const launcher::Strings strings;

    launcher::CardModel card = launcher::BuildCard(snapshot, strings, true, 7);
    CHECK(card.page == launcher::Page::Available);
    CHECK(card.actions.size() == 2U);
    CHECK(card.actions[0] == launcher::CardAction::UpdateNow);
    CHECK(card.actions[1] == launcher::CardAction::Later);
    CHECK(card.title == "Enhanced 0.6.0");
    CHECK(card.versions == "0.5.0  ->  0.6.0");
    CHECK(card.notes.find("Changelog details for 0.6.0") != std::string::npos);
    CHECK(card.notes.find("Registered content: content 1") != std::string::npos);
    CHECK(card.message.find("7s") != std::string::npos);

    card = launcher::BuildCard(snapshot, strings, false, 0);
    CHECK(card.notes.find("Changelog details") == std::string::npos);
    CHECK(card.notes.find("Registered content: content 1") != std::string::npos);
    CHECK(card.message.find("7s") == std::string::npos);

    launcher::SessionSnapshot content_only;
    content_only.phase = launcher::Phase::UpdateAvailable;
    content_only.content_update_available = true;
    content_only.content_summary = "content 1";
    card = launcher::BuildCard(content_only, strings, true, 0);
    CHECK(card.badge == strings.content_available_badge);
    CHECK(card.heading == strings.content_available_title);
    CHECK(card.title == "content 1");
    CHECK(card.actions.size() == 2U);

    launcher::SessionSnapshot failed;
    failed.phase = launcher::Phase::Failed;
    failed.error = "The update did not finish";
    failed.technical_detail = "download failed";
    card = launcher::BuildCard(failed, strings, true, 3);
    CHECK(card.actions.size() == 2U);
    CHECK(card.actions[0] == launcher::CardAction::TryAgain);
    CHECK(card.actions[1] == launcher::CardAction::Later);
    CHECK(card.notes == "Details: download failed");
    CHECK(card.message.find("3s") != std::string::npos);
}
