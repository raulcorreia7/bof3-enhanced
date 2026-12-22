#include "base/build_info.h"
#include "base/fs.h"
#include "platform/net/transport.h"
#include "platform/window/shared_library.h"
#include "runtime/game_module.h"
#include "runtime/game_module_loader.h"
#include "updater/component_updater.h"
#include "updater/update.h"
#include <picosha2.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <filesystem>
#include <format>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{
namespace fs = std::filesystem;

struct ScopedTempDir
{
    fs::path path;

    explicit ScopedTempDir(std::string_view tag)
    {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() / std::format("bof3_comp_upd_{}_{}", tag, stamp);
        fs::create_directories(path);
    }

    ~ScopedTempDir()
    {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

std::string Sha256Hex(std::span<const std::uint8_t> bytes)
{
    return picosha2::hash256_hex_string(bytes.begin(), bytes.end());
}

std::string Sha256HexString(std::string_view text)
{
    const auto* ptr = reinterpret_cast<const std::uint8_t*>(text.data());
    return Sha256Hex({ptr, text.size()});
}

void WriteTextFile(const fs::path& path, std::string_view content)
{
    fs::create_directories(path.parent_path());
    std::string error;
    const auto* ptr = reinterpret_cast<const std::uint8_t*>(content.data());
    CHECK(core::WriteFileAtomic(path, {ptr, content.size()}, &error));
}

std::string ReadTextFile(const fs::path& path)
{
    const auto bytes = core::ReadFileBytes(path);
    if (!bytes)
    {
        return {};
    }
    return std::string(reinterpret_cast<const char*>(bytes->data()), bytes->size());
}

class MemoryTransport final : public platform::net::ITransport
{
public:
    std::map<std::string, std::vector<std::byte>, std::less<>> files;

    [[nodiscard]] bool Supports(platform::net::TransportScheme scheme) const noexcept override
    {
        return scheme == platform::net::TransportScheme::Https ||
               scheme == platform::net::TransportScheme::Sftp ||
               scheme == platform::net::TransportScheme::File;
    }

    [[nodiscard]] platform::net::TransferResult
    Fetch(std::string_view uri, std::size_t max_bytes,
          platform::net::TransferPolicy /*policy*/) const override
    {
        const auto it = files.find(uri);
        if (it == files.end())
        {
            return {.ok = false, .body = {}, .error = "not found"};
        }
        if (it->second.size() > max_bytes)
        {
            return {.ok = false, .body = {}, .error = "too large"};
        }
        return {.ok = true, .body = it->second, .error = {}};
    }
};

std::vector<std::byte> ToBytes(std::string_view text)
{
    std::vector<std::byte> out(text.size());
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        out[i] = static_cast<std::byte>(text[i]);
    }
    return out;
}

TEST_CASE("build info: embeds decomp commit and surfaces active game module metadata")
{
    const engine::BuildInfo& build = engine::GetBuildInfo();
    CHECK(build.version != nullptr);
    CHECK(build.git_commit != nullptr);
    CHECK(build.decomp_git_commit != nullptr);
    CHECK(build.decomp_git_commit_full != nullptr);

    const engine::RuntimeModuleInfo saved = engine::GetActiveGameModuleInfo();
    engine::SetActiveGameModuleInfo(engine::RuntimeModuleInfo{
        .id = "bof3-test-game",
        .version = "9.8.7",
        .git_commit = "abc1234",
        .git_commit_full = "abc1234567890",
        .decomp_git_commit = "def5678",
        .decomp_git_commit_full = "def5678901234",
        .abi_version = machine::kGameModuleAbiVersion,
        .edition = "enhanced",
        .path = "/tmp/game.so",
    });

    const std::string ver = engine::VersionText("bof3-enhanced");
    CHECK(ver.starts_with("bof3-enhanced "));
    CHECK(ver.find("bof3-test-game 9.8.7 (abc1234, ABI 1)") != std::string::npos);
    CHECK(ver.find("Decomp: def5678") != std::string::npos);

    const std::string info = engine::BuildInfoText("bof3-enhanced");
    CHECK(info.find("abc1234567890") != std::string::npos);
    CHECK(info.find("def5678901234") != std::string::npos);
    CHECK(info.find("Game module path: /tmp/game.so") != std::string::npos);

    engine::SetActiveGameModuleInfo(saved);
}

TEST_CASE("component updater: schema validation, path guards, and forbidden movie rejection")
{
    engine::ComponentManifest manifest;
    std::string error;

    // Reject schema = 2.
    CHECK_FALSE(engine::ParseComponentManifest("schema = 2\ncomponents = []\n",
                                               "file:///tmp/manifest.toml", manifest, error));

    // Reject protected user path in engine/assets.
    const std::string bad_protected = std::format(R"(
schema = 1
[[components]]
id = "bad-save"
kind = "assets"
version = "1.0.0"
url = "save.dat"
destination = "saves/slot0.mcr"
sha256 = "{}"
)",
                                                  Sha256HexString("x"));
    CHECK_FALSE(engine::ParseComponentManifest(bad_protected, "file:///tmp/manifest.toml", manifest,
                                               error));

    // Reject forbidden bundled 60fps opening movie.
    CHECK(engine::IsForbiddenBundledMoviePath("opening-60fps-1080p.pk4"));
    CHECK(engine::IsForbiddenBundledMoviePath("mods/bof3-opening-60fps-720p.pk4"));
    CHECK(engine::IsForbiddenBundledMoviePath("media/movies/opening-1080.mpg"));
    CHECK_FALSE(engine::IsForbiddenBundledMoviePath("shaders/light_scene.frag.spv"));
    const std::string bad_movie = std::format(R"(
schema = 1
[[components]]
id = "bad-movie"
kind = "assets"
version = "1.0.0"
url = "opening-1080.mpg"
destination = "media/movies/opening-1080.mpg"
sha256 = "{}"
)",
                                              Sha256HexString("x"));
    CHECK_FALSE(
        engine::ParseComponentManifest(bad_movie, "file:///tmp/manifest.toml", manifest, error));

    // Resolve relative URLs against SFTP catalog URI.
    const std::string valid_toml = std::format(R"(
schema = 1
channel = "stable"
[[components]]
id = "shaders"
kind = "assets"
version = "1.2.0"
url = "assets/shaders.bin"
destination = "shaders/bundle.bin"
sha256 = "{}"
)",
                                               Sha256HexString("shader-bytes"));
    CHECK(engine::ParseComponentManifest(valid_toml, "sftp://mirror.example/bof3/manifest.toml",
                                         manifest, error));
    CHECK(manifest.components.size() == 1U);
    CHECK(manifest.components[0].url == "sftp://mirror.example/bof3/assets/shaders.bin");
}

TEST_CASE("component updater: independent, atomic, preserved user data, and rollback")
{
    ScopedTempDir tmp("atomic");
    const fs::path install_dir = tmp.path / "install";
    const fs::path data_dir = tmp.path / "data";
    const fs::path mods_dir = tmp.path / "mods";
    const fs::path state_file = tmp.path / "components-state.toml";
    const fs::path backup_dir = tmp.path / "backup";
    const fs::path work_dir = tmp.path / "work";

    WriteTextFile(install_dir / "bof3-enhanced", "old-engine");
    WriteTextFile(install_dir / "shaders/ui.spv", "old-shader");
    WriteTextFile(install_dir / "saves/slot0.mcr", "keep-save");
    WriteTextFile(install_dir / "bof3.toml", "keep-config = true\n");
    WriteTextFile(mods_dir / "bof3-cool-mod.pk4", "stale-mod");
    WriteTextFile(mods_dir / "mod-storage/state.dat", "keep-storage");

    MemoryTransport transport;
    transport.files["https://example.org/bof3/bof3-enhanced"] = ToBytes("new-engine");
    transport.files["sftp://mirror.example/bof3/ui.spv"] = ToBytes("new-shader");
    transport.files["https://example.org/bof3/cool-mod.pk4"] = ToBytes("new-mod-pk4");

    const std::string manifest_toml =
        std::format(R"(
schema = 1
channel = "stable"

[[components]]
id = "engine"
kind = "engine"
version = "2.0.0"
url = "https://example.org/bof3/bof3-enhanced"
destination = "bof3-enhanced"
sha256 = "{}"

[[components]]
id = "shaders"
kind = "assets"
version = "2.0.0"
url = "sftp://mirror.example/bof3/ui.spv"
destination = "shaders/ui.spv"
sha256 = "{}"

[[components]]
id = "cool-mod"
kind = "mod"
version = "2.0.0"
url = "https://example.org/bof3/cool-mod.pk4"
destination = "cool-mod.pk4"
sha256 = "{}"
)",
                    Sha256HexString("new-engine"), Sha256HexString("new-shader"),
                    Sha256HexString("new-mod-pk4"));

    engine::ComponentManifest manifest;
    std::string error;
    CHECK(engine::ParseComponentManifest(manifest_toml, "", manifest, error));

    engine::ComponentState state;
    const std::array<engine::ComponentKind, 1> only_assets{engine::ComponentKind::Assets};
    const auto asset_plan = engine::PlanComponentUpdates(manifest, state, "", {}, only_assets);
    CHECK(asset_plan.ok);
    CHECK(asset_plan.updates.size() == 1U);
    CHECK(asset_plan.updates[0].id == "shaders");

    const engine::ComponentApplyRoots roots{
        .install_dir = install_dir,
        .data_dir = data_dir,
        .mods_dir = mods_dir,
        .state_file = state_file,
        .backup_dir = backup_dir,
    };
    const auto asset_staged = engine::StageComponentUpdates(
        asset_plan, work_dir, transport, platform::net::TransferPolicy::UserConfigured);
    CHECK(asset_staged.ok);
    const auto asset_applied = engine::ApplyComponentUpdates(asset_staged, roots);
    CHECK(asset_applied.ok);
    CHECK(ReadTextFile(install_dir / "shaders/ui.spv") == "new-shader");
    CHECK(ReadTextFile(install_dir / "bof3-enhanced") == "old-engine");

    // Atomic full update of remaining components.
    CHECK(engine::LoadComponentState(state_file, state, error));
    const auto full_plan = engine::PlanComponentUpdates(manifest, state, "");
    CHECK(full_plan.ok);
    CHECK(full_plan.updates.size() == 2U);
    const auto full_staged = engine::StageComponentUpdates(
        full_plan, work_dir, transport, platform::net::TransferPolicy::UserConfigured);
    CHECK(full_staged.ok);
    const auto full_applied = engine::ApplyComponentUpdates(full_staged, roots);
    CHECK(full_applied.ok);

    CHECK(ReadTextFile(install_dir / "bof3-enhanced") == "new-engine");
    CHECK(ReadTextFile(mods_dir / "cool-mod.pk4") == "new-mod-pk4");
    CHECK_FALSE(fs::exists(mods_dir / "bof3-cool-mod.pk4"));
    // User data preserved.
    CHECK(ReadTextFile(install_dir / "saves/slot0.mcr") == "keep-save");
    CHECK(ReadTextFile(install_dir / "bof3.toml") == "keep-config = true\n");
    CHECK(ReadTextFile(mods_dir / "mod-storage/state.dat") == "keep-storage");

    // Explicit rollback restores prior engine, stale mod, and state.
    CHECK(engine::RollbackComponentUpdate(full_applied, roots, error));
    CHECK(ReadTextFile(install_dir / "bof3-enhanced") == "old-engine");
    CHECK_FALSE(fs::exists(mods_dir / "cool-mod.pk4"));
    CHECK(ReadTextFile(mods_dir / "bof3-cool-mod.pk4") == "stale-mod");
    CHECK(ReadTextFile(install_dir / "shaders/ui.spv") == "new-shader");

    // Tampered SHA-256 must fail staging.
    transport.files["sftp://mirror.example/bof3/ui.spv"] = ToBytes("tampered");
    const auto tampered = engine::StageComponentUpdates(
        asset_plan, work_dir, transport, platform::net::TransferPolicy::UserConfigured);
    CHECK_FALSE(tampered.ok);
}

#ifdef TEST_VALID_GAME_MODULE_PATH
TEST_CASE("component updater: real game module probe validates ABI and rejects bad ABI")
{
    ScopedTempDir tmp("probe");
    const fs::path valid_path = TEST_VALID_GAME_MODULE_PATH;
    const fs::path bad_abi_path = TEST_BAD_ABI_GAME_MODULE_PATH;
    const machine::SharedLibraryOps ops{
        .open = &frontend::OpenSharedLibrary,
        .find_function = &frontend::FindSharedLibraryFunction,
        .close = &frontend::CloseSharedLibrary,
    };
    const machine::GameModuleHost host{.edition = machine::GameModuleEdition::kEnhanced};
    std::string error;
    const auto probed = machine::LoadedGameModule::Probe(valid_path, host, ops, error);
    CHECK(probed.has_value());
    CHECK(probed->module_id == "bof3-fixture-game");
    CHECK(probed->module_git_commit == "testmod");
    CHECK(probed->decomp_git_commit == "testdec");
    CHECK(probed->abi_version == machine::kGameModuleAbiVersion);

    const auto bad_bytes = core::ReadFileBytes(bad_abi_path);
    CHECK(bad_bytes.has_value());
    const std::string bad_sha = Sha256Hex(*bad_bytes);
    const std::string bad_toml =
        std::format(R"(
schema = 1
[[components]]
id = "game-mod"
kind = "game_module"
version = "1.0.0"
url = "{}"
destination = "{}"
sha256 = "{}"
)",
                    platform::net::NormalizeSourceUri(bad_abi_path.string()),
                    bad_abi_path.filename().string(), bad_sha);
    engine::ComponentManifest manifest;
    CHECK(engine::ParseComponentManifest(bad_toml, "", manifest, error));
    const auto plan = engine::PlanComponentUpdates(manifest, {}, "");
    const auto file_transport = platform::net::MakeFileTransport();
    const auto staged = engine::StageComponentUpdates(plan, tmp.path / "work", *file_transport,
                                                      platform::net::TransferPolicy::UserConfigured,
                                                      &ops, machine::GameModuleEdition::kEnhanced);
    CHECK_FALSE(staged.ok);
}
#endif

} // namespace
