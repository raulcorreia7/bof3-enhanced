#include "console/cdrom/disc.h"

#include "base/build_info.h"
#include "base/fs.h"
#include "platform/net/transport.h"
#include "platform/window/shared_library.h"
#include "runtime/game.h"
#include "runtime/game_module.h"
#include "runtime/game_module_loader.h"
#include "runtime/overlay_registry.h"
#include "updater/component_updater.h"
#include "updater/update.h"
#include <picosha2.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest.h>
#include <expected>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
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

std::string SHA256Hex(std::span<const std::uint8_t> bytes)
{
    return picosha2::hash256_hex_string(bytes.begin(), bytes.end());
}

std::string SHA256HexString(std::string_view text)
{
    const auto* ptr = reinterpret_cast<const std::uint8_t*>(text.data());
    return SHA256Hex({ptr, text.size()});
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
    return {reinterpret_cast<const char*>(bytes->data()), bytes->size()};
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
    const runtime::BuildInfo& build = runtime::GetBuildInfo();
    CHECK(build.version != nullptr);
    CHECK(build.git_commit != nullptr);
    CHECK(build.decomp_git_commit != nullptr);
    CHECK(build.decomp_git_commit_full != nullptr);

    const runtime::RuntimeModuleInfo saved = runtime::GetActiveGameModuleInfo();
    runtime::SetActiveGameModuleInfo(runtime::RuntimeModuleInfo{
        .id = "bof3-test-game",
        .version = "9.8.7",
        .git_commit = "abc1234",
        .git_commit_full = "abc1234567890",
        .decomp_git_commit = "def5678",
        .decomp_git_commit_full = "def5678901234",
        .abi_version = runtime::kGameModuleABIVersion,
        .edition = "enhanced",
        .path = "/tmp/game.so",
    });

    const std::string ver = runtime::VersionText("bof3-enhanced");
    CHECK(ver.starts_with("bof3-enhanced "));
    CHECK(ver.find("bof3-test-game 9.8.7 (abc1234, ABI 1)") != std::string::npos);
    CHECK(ver.find("Decomp: def5678") != std::string::npos);

    const std::string info = runtime::BuildInfoText("bof3-enhanced");
    CHECK(info.find("abc1234567890") != std::string::npos);
    CHECK(info.find("def5678901234") != std::string::npos);
    CHECK(info.find("Game module path: /tmp/game.so") != std::string::npos);

    runtime::SetActiveGameModuleInfo(saved);
}

TEST_CASE("component updater: schema validation, path guards, and forbidden movie rejection")
{
    runtime::ComponentManifest manifest;
    std::string error;

    // Reject schema = 2.
    CHECK_FALSE(runtime::ParseComponentManifest("schema = 2\ncomponents = []\n",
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
                                                  SHA256HexString("x"));
    CHECK_FALSE(runtime::ParseComponentManifest(bad_protected, "file:///tmp/manifest.toml",
                                                manifest, error));

    // Reject forbidden bundled 60fps opening movie.
    CHECK(runtime::IsForbiddenBundledMoviePath("opening-60fps-1080p.pk4"));
    CHECK(runtime::IsForbiddenBundledMoviePath("mods/bof3-opening-60fps-720p.pk4"));
    CHECK(runtime::IsForbiddenBundledMoviePath("media/movies/opening-1080.mpg"));
    CHECK_FALSE(runtime::IsForbiddenBundledMoviePath("shaders/light_scene.frag.spv"));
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
                                              SHA256HexString("x"));
    CHECK_FALSE(
        runtime::ParseComponentManifest(bad_movie, "file:///tmp/manifest.toml", manifest, error));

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
                                               SHA256HexString("shader-bytes"));
    CHECK(runtime::ParseComponentManifest(valid_toml, "sftp://mirror.example/bof3/manifest.toml",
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
                    SHA256HexString("new-engine"), SHA256HexString("new-shader"),
                    SHA256HexString("new-mod-pk4"));

    runtime::ComponentManifest manifest;
    std::string error;
    CHECK(runtime::ParseComponentManifest(manifest_toml, "", manifest, error));

    runtime::ComponentState state;
    const std::array<runtime::ComponentKind, 1> only_assets{runtime::ComponentKind::Assets};
    const auto asset_plan = runtime::PlanComponentUpdates(manifest, state, "", {}, only_assets);
    CHECK(asset_plan.ok);
    CHECK(asset_plan.updates.size() == 1U);
    CHECK(asset_plan.updates[0].id == "shaders");

    const runtime::ComponentApplyRoots roots{
        .install_dir = install_dir,
        .data_dir = data_dir,
        .mods_dir = mods_dir,
        .state_file = state_file,
        .backup_dir = backup_dir,
    };
    const auto asset_staged = runtime::StageComponentUpdates(
        asset_plan, work_dir, transport, platform::net::TransferPolicy::UserConfigured);
    CHECK(asset_staged.ok);
    const auto asset_applied = runtime::ApplyComponentUpdates(asset_staged, roots);
    CHECK(asset_applied.ok);
    CHECK(ReadTextFile(install_dir / "shaders/ui.spv") == "new-shader");
    CHECK(ReadTextFile(install_dir / "bof3-enhanced") == "old-engine");

    // Atomic full update of remaining components.
    CHECK(runtime::LoadComponentState(state_file, state, error));
    const auto full_plan = runtime::PlanComponentUpdates(manifest, state, "");
    CHECK(full_plan.ok);
    CHECK(full_plan.updates.size() == 2U);
    const auto full_staged = runtime::StageComponentUpdates(
        full_plan, work_dir, transport, platform::net::TransferPolicy::UserConfigured);
    CHECK(full_staged.ok);
    const auto full_applied = runtime::ApplyComponentUpdates(full_staged, roots);
    CHECK(full_applied.ok);

    CHECK(ReadTextFile(install_dir / "bof3-enhanced") == "new-engine");
    CHECK(ReadTextFile(mods_dir / "cool-mod.pk4") == "new-mod-pk4");
    CHECK_FALSE(fs::exists(mods_dir / "bof3-cool-mod.pk4"));
    // User data preserved.
    CHECK(ReadTextFile(install_dir / "saves/slot0.mcr") == "keep-save");
    CHECK(ReadTextFile(install_dir / "bof3.toml") == "keep-config = true\n");
    CHECK(ReadTextFile(mods_dir / "mod-storage/state.dat") == "keep-storage");

    // Explicit rollback restores prior engine, stale mod, and state.
    CHECK(runtime::RollbackComponentUpdate(full_applied, roots, error));
    CHECK(ReadTextFile(install_dir / "bof3-enhanced") == "old-engine");
    CHECK_FALSE(fs::exists(mods_dir / "cool-mod.pk4"));
    CHECK(ReadTextFile(mods_dir / "bof3-cool-mod.pk4") == "stale-mod");
    CHECK(ReadTextFile(install_dir / "shaders/ui.spv") == "new-shader");

    // Tampered SHA-256 must fail staging.
    transport.files["sftp://mirror.example/bof3/ui.spv"] = ToBytes("tampered");
    const auto tampered = runtime::StageComponentUpdates(
        asset_plan, work_dir, transport, platform::net::TransferPolicy::UserConfigured);
    CHECK_FALSE(tampered.ok);
}

#ifdef TEST_VALID_GAME_MODULE_PATH
TEST_CASE("component updater: real game module probe validates ABI and rejects bad ABI")
{
    ScopedTempDir tmp("probe");
    const fs::path valid_path = TEST_VALID_GAME_MODULE_PATH;
    const fs::path bad_abi_path = TEST_BAD_ABI_GAME_MODULE_PATH;
    const runtime::SharedLibraryOps ops{
        .open = &platform::OpenSharedLibrary,
        .find_function = &platform::FindSharedLibraryFunction,
        .close = &platform::CloseSharedLibrary,
    };
    const runtime::GameModuleHost host{.edition = runtime::GameModuleEdition::kEnhanced};
    std::string error;
    const auto probed = runtime::LoadedGameModule::Probe(valid_path, host, ops, error);
    CHECK(probed.has_value());
    if (probed)
    {
        CHECK(probed->module_id == "bof3-fixture-game");
        CHECK(probed->module_git_commit == "testmod");
        CHECK(probed->decomp_git_commit == "testdec");
        CHECK(probed->abi_version == runtime::kGameModuleABIVersion);
    }

    const auto bad_bytes = core::ReadFileBytes(bad_abi_path);
    CHECK(bad_bytes.has_value());
    if (!bad_bytes)
    {
        return;
    }
    const std::string bad_sha = SHA256Hex(*bad_bytes);
    const std::string bad_toml =
        std::format(R"(
schema = 1
[[components]]
id = "game-mod"
kind = "game_module"
version = "1.0.0"
abi_version = 1
url = "{}"
destination = "{}"
sha256 = "{}"
)",
                    platform::net::NormalizeSourceUri(bad_abi_path.string()),
                    bad_abi_path.filename().string(), bad_sha);
    runtime::ComponentManifest manifest;
    CHECK(runtime::ParseComponentManifest(bad_toml, "", manifest, error));
    const auto plan = runtime::PlanComponentUpdates(manifest, {}, "");
    const auto file_transport = platform::net::MakeFileTransport();
    const auto staged = runtime::StageComponentUpdates(
        plan, tmp.path / "work", *file_transport, platform::net::TransferPolicy::UserConfigured,
        &ops, runtime::GameModuleEdition::kEnhanced);
    CHECK_FALSE(staged.ok);
}
#endif

struct MockGameModuleState
{
    bool fail_open = false;
    bool missing_symbol = false;
    bool fail_init = false;
    runtime::GameModuleDescriptor descriptor{};
    int token = 0;
};

MockGameModuleState g_mock_game_module;

bool MockGameBoot(psx::IDiscSource& /*disc*/, runtime::OverlayRegistry& /*overlays*/)
{
    return true;
}

void MockGameMain() {}

bool MockGameModuleInit(const runtime::GameModuleHost* /*host*/, runtime::GameModuleDescriptor* out)
{
    if (g_mock_game_module.fail_init)
    {
        return false;
    }
    *out = g_mock_game_module.descriptor;
    return true;
}

void* MockLibOpen(const fs::path& /*path*/, std::string& error_out)
{
    if (g_mock_game_module.fail_open)
    {
        error_out = "open denied";
        return nullptr;
    }
    return &g_mock_game_module.token;
}

runtime::SharedLibraryOps::FunctionPtr MockLibFind(void* /*handle*/, const char* symbol_name,
                                                   std::string& error_out)
{
    if (g_mock_game_module.missing_symbol ||
        std::strcmp(symbol_name, runtime::kGameModuleEntrySymbol) != 0)
    {
        error_out = "symbol missing";
        return nullptr;
    }
    return reinterpret_cast<runtime::SharedLibraryOps::FunctionPtr>(&MockGameModuleInit);
}

void MockLibClose(void* /*handle*/) noexcept {}

runtime::GameModuleDescriptor MakeValidMockDescriptor()
{
    return runtime::GameModuleDescriptor{
        .magic = runtime::kGameModuleMagic,
        .abi_version = runtime::kGameModuleABIVersion,
        .edition = runtime::GameModuleEdition::kEnhanced,
        .struct_size = sizeof(runtime::GameModuleDescriptor),
        .game_struct_size = sizeof(runtime::Game),
        .module_id = "mock-game",
        .module_version = "1.2.3",
        .game = {.title = "Mock", .on_boot = &MockGameBoot, .main = &MockGameMain},
        .module_git_commit = "abc",
        .decomp_git_commit = "def",
    };
}

TEST_CASE(
    "component updater: rejects missing, zero, negative, non-int, and overflowing abi_version")
{
    const std::string dummy_sha = SHA256HexString("game-so");
    auto parse_with_abi = [&](std::string_view abi_line)
    {
        const std::string toml = std::format(R"(
schema = 1
[[components]]
id = "game-mod"
kind = "game_module"
version = "1.0.0"
{}
url = "https://example.com/game.so"
destination = "game.so"
sha256 = "{}"
)",
                                             abi_line, dummy_sha);
        runtime::ComponentManifest manifest;
        std::string error;
        return runtime::ParseComponentManifest(toml, "", manifest, error);
    };

    CHECK_FALSE(parse_with_abi(""));
    CHECK_FALSE(parse_with_abi("abi_version = 0"));
    CHECK_FALSE(parse_with_abi("abi_version = -1"));
    CHECK_FALSE(parse_with_abi("abi_version = 4294967297"));
    CHECK_FALSE(parse_with_abi(R"(abi_version = "1")"));
    CHECK_FALSE(parse_with_abi("abi_version = 1\nsize = -1"));
    CHECK(parse_with_abi("abi_version = 1"));

    ScopedTempDir tmp("abi_bypass");
    MemoryTransport transport;
    transport.files["https://example.com/game.so"] = ToBytes("game-so");
    const auto check_prog_entry = [&](std::optional<std::uint32_t> abi)
    {
        runtime::ComponentPlan plan;
        plan.ok = true;
        plan.updates.push_back(runtime::ComponentEntry{
            .id = "game-mod",
            .kind = runtime::ComponentKind::GameModule,
            .version = "1.0.0",
            .target = {},
            .abi_version = abi,
            .url = "https://example.com/game.so",
            .sha256 = dummy_sha,
            .size = 0U,
            .destination = "game.so",
            .is_archive = false,
        });
        return runtime::StageComponentUpdates(plan, tmp.path / "work", transport,
                                              platform::net::TransferPolicy::UserConfigured);
    };
    CHECK_FALSE(check_prog_entry(std::nullopt).ok);
    CHECK_FALSE(check_prog_entry(0U).ok);
    CHECK(check_prog_entry(runtime::kGameModuleABIVersion).ok);
}

TEST_CASE("game module loader: expected overloads return typed GameModuleError codes")
{
    const runtime::GameModuleHost host{.edition = runtime::GameModuleEdition::kEnhanced};
    const runtime::SharedLibraryOps ops{
        .open = &MockLibOpen,
        .find_function = &MockLibFind,
        .close = &MockLibClose,
    };

    g_mock_game_module = {.descriptor = MakeValidMockDescriptor()};
    CHECK(runtime::LoadedGameModule::Load("", host, ops).error().code ==
          runtime::GameModuleErrorCode::InvalidArgument);
    CHECK(runtime::LoadedGameModule::Load("mock.so", host, {}).error().code ==
          runtime::GameModuleErrorCode::InvalidArgument);

    g_mock_game_module = {.fail_open = true, .descriptor = MakeValidMockDescriptor()};
    CHECK(runtime::LoadedGameModule::Load("mock.so", host, ops).error().code ==
          runtime::GameModuleErrorCode::OpenFailed);

    g_mock_game_module = {.missing_symbol = true, .descriptor = MakeValidMockDescriptor()};
    CHECK(runtime::LoadedGameModule::Load("mock.so", host, ops).error().code ==
          runtime::GameModuleErrorCode::MissingEntrySymbol);

    g_mock_game_module = {.fail_init = true, .descriptor = MakeValidMockDescriptor()};
    CHECK(runtime::LoadedGameModule::Load("mock.so", host, ops).error().code ==
          runtime::GameModuleErrorCode::HostABIRejected);

    g_mock_game_module = {.descriptor = MakeValidMockDescriptor()};
    g_mock_game_module.descriptor.magic = 0U;
    CHECK(runtime::LoadedGameModule::Load("mock.so", host, ops).error().code ==
          runtime::GameModuleErrorCode::MagicMismatch);

    g_mock_game_module = {.descriptor = MakeValidMockDescriptor()};
    g_mock_game_module.descriptor.abi_version = runtime::kGameModuleABIVersion + 1U;
    CHECK(runtime::LoadedGameModule::Load("mock.so", host, ops).error().code ==
          runtime::GameModuleErrorCode::ABIVersionMismatch);

    g_mock_game_module = {.descriptor = MakeValidMockDescriptor()};
    g_mock_game_module.descriptor.edition = runtime::GameModuleEdition::kClassic;
    CHECK(runtime::LoadedGameModule::Load("mock.so", host, ops).error().code ==
          runtime::GameModuleErrorCode::EditionMismatch);

    g_mock_game_module = {.descriptor = MakeValidMockDescriptor()};
    g_mock_game_module.descriptor.struct_size = 0U;
    CHECK(runtime::LoadedGameModule::Load("mock.so", host, ops).error().code ==
          runtime::GameModuleErrorCode::StructSizeMismatch);

    g_mock_game_module = {.descriptor = MakeValidMockDescriptor()};
    g_mock_game_module.descriptor.module_id = "";
    CHECK(runtime::LoadedGameModule::Load("mock.so", host, ops).error().code ==
          runtime::GameModuleErrorCode::InvalidDescriptor);

    g_mock_game_module = {.descriptor = MakeValidMockDescriptor()};
    const auto probed = runtime::LoadedGameModule::Probe("mock.so", host, ops);
    CHECK(probed.has_value());
    CHECK(probed->module_id == "mock-game");
    CHECK(probed->abi_version == runtime::kGameModuleABIVersion);
    CHECK(runtime::GameModuleErrorCodeName(runtime::GameModuleErrorCode::MagicMismatch) ==
          "magic_mismatch");
}

} // namespace
