#include "../suite.h"
#include "compat/psx/cdrom/disc.h"
#include "engine/platform/window/shared_library.h"
#include "engine/runtime/game_module_loader.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/game_module.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <ios>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace
{
int s_reset_calls = 0;

void OnResetFieldMotion()
{
    ++s_reset_calls;
}

bool ExpectLoadFailure(const std::filesystem::path& path, const runtime::GameModuleHost& host,
                       const runtime::SharedLibraryOps& ops, const char* expected_substring,
                       const char* label)
{
    std::string error;
    if (runtime::LoadedGameModule::Load(path, host, ops, error).has_value())
    {
        std::fprintf(stderr, "FAIL [%s]: expected load failure\n", label);
        return false;
    }
    if (error.find(expected_substring) == std::string::npos)
    {
        std::fprintf(stderr, "FAIL [%s]: expected \"%s\" in \"%s\"\n", label, expected_substring,
                     error.c_str());
        return false;
    }
    return true;
}

bool TestCorruptModule(const std::filesystem::path& dir, const runtime::GameModuleHost& host,
                       const runtime::SharedLibraryOps& ops)
{
    const std::filesystem::path corrupt_path = dir / "corrupt_game_module_fixture.tmp";
    {
        std::ofstream out(corrupt_path, std::ios::binary | std::ios::trunc);
        out << "not a shared library";
    }
    const bool ok =
        ExpectLoadFailure(corrupt_path, host, ops, "failed to load game module", "corrupt");
    std::error_code remove_ec;
    std::filesystem::remove(corrupt_path, remove_ec);
    return ok;
}

bool TestValidModule(const std::filesystem::path& valid_path, const runtime::GameModuleHost& host,
                     const runtime::SharedLibraryOps& ops)
{
    std::string error;
    s_reset_calls = 0;
    auto loaded = runtime::LoadedGameModule::Load(valid_path, host, ops, error);
    if (!loaded.has_value() || s_reset_calls != 1)
    {
        std::fprintf(stderr, "FAIL [valid]: load failed (%s) or reset_calls=%d\n", error.c_str(),
                     s_reset_calls);
        return false;
    }
    const runtime::Game& desc = loaded->GameDescriptor();
    if (std::string_view(desc.title) != "Fixture Game" || desc.main == nullptr ||
        desc.on_boot == nullptr)
    {
        std::fprintf(stderr, "FAIL [valid]: unexpected descriptor fields\n");
        return false;
    }
    const runtime::LoadedGameModule moved = std::move(*loaded);
    return std::string_view(moved.GameDescriptor().title) == "Fixture Game" &&
           moved.Path() == valid_path && moved.SourcePath() == valid_path;
}

bool TestShadowCopyLoad(const std::filesystem::path& valid_path,
                        const runtime::GameModuleHost& host, const runtime::SharedLibraryOps& ops)
{
    std::string error;
    std::filesystem::path shadow_path;
    {
        auto loaded = runtime::LoadedGameModule::LoadShadowCopy(valid_path, host, ops, error, 1U);
        if (!loaded.has_value())
        {
            std::fprintf(stderr, "FAIL [shadow]: load failed (%s)\n", error.c_str());
            return false;
        }
        shadow_path = loaded->Path();
        std::error_code ec;
        if (loaded->SourcePath() != valid_path || shadow_path == valid_path ||
            !std::filesystem::exists(shadow_path, ec))
        {
            std::fprintf(stderr, "FAIL [shadow]: unexpected shadow path state\n");
            return false;
        }
    }
    std::error_code ec;
    if (std::filesystem::exists(shadow_path, ec))
    {
        std::fprintf(stderr, "FAIL [shadow]: shadow copy was not removed on destroy\n");
        return false;
    }
    return true;
}

bool TestSlotReloadFailures(runtime::GameModuleSlot& slot,
                            const std::filesystem::path& staging_path,
                            const std::filesystem::path& bad_abi_path)
{
    std::error_code ec;
    std::filesystem::copy_file(bad_abi_path, staging_path,
                               std::filesystem::copy_options::overwrite_existing, ec);
    if (ec)
    {
        std::fprintf(stderr, "FAIL [slot-bad-abi]: copy failed (%s)\n", ec.message().c_str());
        return false;
    }
    std::string error;
    if (slot.TryReload(error) || error.find("ABI version mismatch") == std::string::npos ||
        slot.Generation() != 1U || std::string_view(slot.GameDescriptor().title) != "Fixture Game")
    {
        std::fprintf(stderr, "FAIL [slot-bad-abi]: expected preserved active module (%s)\n",
                     error.c_str());
        return false;
    }
    std::filesystem::remove(staging_path, ec);
    error.clear();
    if (slot.TryReload(error) || slot.Generation() != 1U ||
        std::string_view(slot.GameDescriptor().title) != "Fixture Game")
    {
        std::fprintf(stderr, "FAIL [slot-missing]: expected preserved active module\n");
        return false;
    }
    return true;
}

bool TestSlotReloadLifecycle(const std::filesystem::path& valid_path,
                             const std::filesystem::path& bad_abi_path,
                             const runtime::GameModuleHost& host,
                             const runtime::SharedLibraryOps& ops)
{
    const std::filesystem::path staging_path =
        valid_path.parent_path() / "slot_reload_staging_fixture.tmp";
    std::error_code ec;
    std::filesystem::copy_file(valid_path, staging_path,
                               std::filesystem::copy_options::overwrite_existing, ec);
    std::string error;
    auto slot = runtime::GameModuleSlot::Create(staging_path, host, ops, error, true);
    if (!slot || slot->Generation() != 1U || slot->SourcePath() != staging_path)
    {
        std::fprintf(stderr, "FAIL [slot-create]: %s\n", error.c_str());
        std::filesystem::remove(staging_path, ec);
        return false;
    }
    const std::filesystem::path first_shadow = slot->Active()->Path();
    bool ok = TestSlotReloadFailures(*slot, staging_path, bad_abi_path);
    std::filesystem::copy_file(valid_path, staging_path,
                               std::filesystem::copy_options::overwrite_existing, ec);
    if (ok &&
        (!slot->TryReload(error) || slot->Generation() != 2U ||
         slot->Active()->SourcePath() != staging_path || slot->Active()->Path() == first_shadow))
    {
        std::fprintf(stderr, "FAIL [slot-reload]: %s\n", error.c_str());
        ok = false;
    }
    const std::filesystem::path second_shadow = slot->Active()->Path();
    if (ok && std::filesystem::exists(first_shadow, ec))
    {
        std::fprintf(stderr, "FAIL [slot-reload]: old shadow copy was not removed\n");
        ok = false;
    }
    slot.reset();
    std::filesystem::remove(staging_path, ec);
    if (ok && std::filesystem::exists(second_shadow, ec))
    {
        std::fprintf(stderr, "FAIL [slot-destroy]: shadow copy was not removed\n");
        ok = false;
    }
    return ok;
}

struct MockModuleState
{
    bool fail_init = false;
    std::string events;
    int token = 0;
    std::string image_name = "field";
    runtime::ProgramImage image{};
    std::uint32_t abi_version = runtime::kGameModuleABIVersion;
    std::uint32_t min_engine_abi = runtime::kGameModuleMinABIVersion;
    std::uint32_t max_engine_abi = runtime::kGameModuleABIVersion;
    std::size_t struct_size = sizeof(runtime::GameModuleDescriptor);
    std::size_t game_struct_size = sizeof(runtime::Game);
    const char* module_version = "1.0.0";
};

MockModuleState s_mock_state;

bool MockBoot([[maybe_unused]] psx::IDiscSource& disc,
              [[maybe_unused]] runtime::OverlayRegistry& overlays)
{
    return true;
}

void MockMain() {}

void MockShutdown()
{
    s_mock_state.events.push_back('S');
}

bool MockInit([[maybe_unused]] const runtime::GameModuleHost* host,
              runtime::GameModuleDescriptor* out)
{
    s_mock_state.events.push_back('I');
    if (s_mock_state.fail_init)
    {
        return false;
    }
    s_mock_state.image.name = s_mock_state.image_name.c_str();
    *out = runtime::GameModuleDescriptor{
        .magic = runtime::kGameModuleMagic,
        .abi_version = s_mock_state.abi_version,
        .min_engine_abi = s_mock_state.min_engine_abi,
        .max_engine_abi = s_mock_state.max_engine_abi,
        .edition = runtime::GameModuleEdition::kEnhanced,
        .struct_size = s_mock_state.struct_size,
        .game_struct_size = s_mock_state.game_struct_size,
        .module_id = "mock-game",
        .module_version = s_mock_state.module_version,
        .game = {.title = "Mock Game",
                 .overlays = {&s_mock_state.image, 1U},
                 .on_boot = &MockBoot,
                 .main = &MockMain},
        .on_shutdown = &MockShutdown,
    };
    return true;
}

void* MockOpen([[maybe_unused]] const std::filesystem::path& path,
               [[maybe_unused]] std::string& error_out)
{
    s_mock_state.events.push_back('O');
    return &s_mock_state.token;
}

runtime::SharedLibraryOps::FunctionPtr MockFindFunction([[maybe_unused]] void* handle,
                                                        const char* symbol_name,
                                                        [[maybe_unused]] std::string& error_out)
{
    if (std::strcmp(symbol_name, runtime::kGameModuleEntrySymbol) == 0)
    {
        return reinterpret_cast<runtime::SharedLibraryOps::FunctionPtr>(&MockInit);
    }
    return nullptr;
}

void MockClose([[maybe_unused]] void* handle) noexcept
{
    s_mock_state.events.push_back('C');
}

bool TestSlotShutdownOrder(const std::filesystem::path& dir, const runtime::GameModuleHost& host)
{
    s_mock_state = {};
    const std::filesystem::path dummy = dir / "mock_slot_module.tmp";
    {
        std::ofstream out(dummy, std::ios::binary | std::ios::trunc);
        out << "mock";
    }
    const runtime::SharedLibraryOps mock_ops{
        .open = &MockOpen,
        .find_function = &MockFindFunction,
        .close = &MockClose,
    };
    std::string error;
    auto slot = runtime::GameModuleSlot::Create(dummy, host, mock_ops, error, true);
    s_mock_state.fail_init = true;
    const bool fail_ok = slot && !slot->TryReload(error) && s_mock_state.events == "OIOIC";
    s_mock_state.fail_init = false;
    const char* first_name = fail_ok ? slot->GameDescriptor().overlays.front().name : nullptr;
    s_mock_state.image_name[0] = 'F';
    const bool reload_ok =
        fail_ok && slot->TryReload(error) && slot->Generation() == 2U &&
        std::string_view(first_name) == "field" &&
        std::string_view(slot->GameDescriptor().overlays.front().name) == "Field" &&
        s_mock_state.events == "OIOICOISC";
    slot.reset();
    std::error_code ec;
    std::filesystem::remove(dummy, ec);
    return reload_ok && s_mock_state.events == "OIOICOISCSC";
}

bool TestDefaultModuleFilename()
{
    const std::string resolved_name =
        runtime::LoadedGameModule::ResolvePath("/tmp/bof3-enhanced").filename().string();
    if (resolved_name != "game.so" && resolved_name != "game.dylib" && resolved_name != "game.dll")
    {
        std::fprintf(stderr, "FAIL [resolve-name]: unexpected default module filename \"%s\"\n",
                     resolved_name.c_str());
        return false;
    }
    const std::string android_name = runtime::DefaultGameModuleFilename(true);
    const std::string host_name = runtime::DefaultGameModuleFilename(false);
    if (android_name != "lib" + host_name)
    {
        std::fprintf(stderr, "FAIL [android-name]: expected lib%s, got %s\n", host_name.c_str(),
                     android_name.c_str());
        return false;
    }
#if !defined(_WIN32) && !defined(__APPLE__)
    if (android_name != "libgame.so")
    {
        std::fprintf(stderr, "FAIL [android-name]: expected libgame.so, got %s\n",
                     android_name.c_str());
        return false;
    }
#endif
    return true;
}

bool TestAbiRangeNegotiation(const std::filesystem::path& dir)
{
    const std::filesystem::path dummy = dir / "mock_abi_range_module.tmp";
    {
        std::ofstream out(dummy, std::ios::binary | std::ios::trunc);
        out << "mock";
    }
    const runtime::SharedLibraryOps mock_ops{
        .open = &MockOpen,
        .find_function = &MockFindFunction,
        .close = &MockClose,
    };

    // Newer engine (min=5, abi=6) loads an ABI 5 module declaring range [5, 6].
    s_mock_state = {};
    s_mock_state.abi_version = runtime::kGameModuleABIVersion;
    s_mock_state.min_engine_abi = runtime::kGameModuleABIVersion;
    s_mock_state.max_engine_abi = runtime::kGameModuleABIVersion + 1U;
    runtime::GameModuleHost newer_host{
        .abi_version = runtime::kGameModuleABIVersion + 1U,
        .min_abi_version = runtime::kGameModuleABIVersion,
        .edition = runtime::GameModuleEdition::kEnhanced,
    };
    const auto probed_compat = runtime::LoadedGameModule::Probe(dummy, newer_host, mock_ops);
    if (!probed_compat || probed_compat->abi_version != runtime::kGameModuleABIVersion ||
        probed_compat->min_engine_abi != runtime::kGameModuleABIVersion ||
        probed_compat->max_engine_abi != runtime::kGameModuleABIVersion + 1U)
    {
        std::fprintf(stderr, "FAIL [abi-range]: compatible ABI range was rejected\n");
        std::error_code ec;
        std::filesystem::remove(dummy, ec);
        return false;
    }

    // Module requiring min_engine_abi > host.abi_version is rejected.
    s_mock_state = {};
    s_mock_state.abi_version = runtime::kGameModuleABIVersion;
    s_mock_state.min_engine_abi = runtime::kGameModuleABIVersion + 1U;
    s_mock_state.max_engine_abi = runtime::kGameModuleABIVersion + 2U;
    const runtime::GameModuleHost base_host{
        .edition = runtime::GameModuleEdition::kEnhanced,
    };
    const auto too_new = runtime::LoadedGameModule::Probe(dummy, base_host, mock_ops);
    if (too_new.has_value() ||
        too_new.error().code != runtime::GameModuleErrorCode::ABIVersionMismatch)
    {
        std::fprintf(stderr,
                     "FAIL [abi-range]: expected ABIVersionMismatch for min_engine_abi > host\n");
        std::error_code ec;
        std::filesystem::remove(dummy, ec);
        return false;
    }

    // Module with inverted or zero ABI range is rejected.
    s_mock_state = {};
    s_mock_state.min_engine_abi = runtime::kGameModuleABIVersion + 1U;
    s_mock_state.max_engine_abi = runtime::kGameModuleABIVersion;
    const auto inverted = runtime::LoadedGameModule::Probe(dummy, base_host, mock_ops);
    if (inverted.has_value() ||
        inverted.error().code != runtime::GameModuleErrorCode::ABIVersionMismatch)
    {
        std::fprintf(stderr, "FAIL [abi-range]: expected ABIVersionMismatch for inverted range\n");
        std::error_code ec;
        std::filesystem::remove(dummy, ec);
        return false;
    }

    // Module whose abi_version is below host.min_abi_version is rejected.
    s_mock_state = {};
    s_mock_state.abi_version = runtime::kGameModuleABIVersion - 1U;
    s_mock_state.min_engine_abi = runtime::kGameModuleABIVersion - 1U;
    s_mock_state.max_engine_abi = runtime::kGameModuleABIVersion;
    const auto too_old = runtime::LoadedGameModule::Probe(dummy, base_host, mock_ops);
    if (too_old.has_value() ||
        too_old.error().code != runtime::GameModuleErrorCode::ABIVersionMismatch)
    {
        std::fprintf(stderr, "FAIL [abi-range]: expected ABIVersionMismatch for old module ABI\n");
        std::error_code ec;
        std::filesystem::remove(dummy, ec);
        return false;
    }

    // Struct size mismatch is rejected.
    s_mock_state = {};
    s_mock_state.struct_size = sizeof(runtime::GameModuleDescriptor) - 8U;
    const auto bad_size = runtime::LoadedGameModule::Probe(dummy, base_host, mock_ops);
    if (bad_size.has_value() ||
        bad_size.error().code != runtime::GameModuleErrorCode::StructSizeMismatch)
    {
        std::fprintf(stderr,
                     "FAIL [abi-range]: expected StructSizeMismatch for bad descriptor size\n");
        std::error_code ec;
        std::filesystem::remove(dummy, ec);
        return false;
    }

    std::error_code ec;
    std::filesystem::remove(dummy, ec);
    return true;
}

bool TestHotfixValidationAndStartupRollback(const std::filesystem::path& valid_path,
                                            const std::filesystem::path& bad_abi_path,
                                            const runtime::GameModuleHost& host,
                                            const runtime::SharedLibraryOps& ops)
{
    // Candidate validation checks ABI, edition, module_id, and semver progression.
    const auto ok_newer = runtime::ValidateGameModuleHotfixCandidate(
        valid_path, host, ops,
        {.current_module_version = "0.9.0", .expected_module_id = "bof3-fixture-game"});
    if (!ok_newer || ok_newer->module_version != "1.0.0" ||
        ok_newer->abi_version != runtime::kGameModuleABIVersion)
    {
        std::fprintf(stderr, "FAIL [hotfix-validate]: expected newer candidate to pass\n");
        return false;
    }
    const auto reject_downgrade = runtime::ValidateGameModuleHotfixCandidate(
        valid_path, host, ops, {.current_module_version = "2.0.0"});
    if (reject_downgrade.has_value())
    {
        std::fprintf(stderr, "FAIL [hotfix-validate]: downgrade should be rejected\n");
        return false;
    }
    const auto reject_same = runtime::ValidateGameModuleHotfixCandidate(
        valid_path, host, ops, {.current_module_version = "1.0.0", .allow_same_version = false});
    if (reject_same.has_value())
    {
        std::fprintf(stderr,
                     "FAIL [hotfix-validate]: same version should be rejected by default\n");
        return false;
    }
    const auto reject_id = runtime::ValidateGameModuleHotfixCandidate(
        valid_path, host, ops, {.expected_module_id = "wrong-module"});
    if (reject_id.has_value())
    {
        std::fprintf(stderr, "FAIL [hotfix-validate]: wrong module ID should be rejected\n");
        return false;
    }
    const auto reject_abi = runtime::ValidateGameModuleHotfixCandidate(bad_abi_path, host, ops);
    if (reject_abi.has_value() ||
        reject_abi.error().code != runtime::GameModuleErrorCode::ABIVersionMismatch)
    {
        std::fprintf(stderr, "FAIL [hotfix-validate]: bad ABI candidate should be rejected\n");
        return false;
    }

    // Atomic install + automatic rollback when active module is corrupted on startup.
    const std::filesystem::path work_dir =
        valid_path.parent_path() / "game_module_hotfix_rollback_test";
    std::error_code ec;
    std::filesystem::remove_all(work_dir, ec);
    std::filesystem::create_directories(work_dir, ec);
    const std::filesystem::path installed = work_dir / runtime::DefaultGameModuleFilename(false);

    const auto first_install = runtime::InstallValidatedGameModule(
        valid_path, installed, host, ops, {.current_module_version = "0.8.0"});
    if (!first_install.ok || first_install.had_previous || !std::filesystem::exists(installed, ec))
    {
        std::fprintf(stderr, "FAIL [hotfix-install]: initial install failed (%s)\n",
                     first_install.message.c_str());
        std::filesystem::remove_all(work_dir, ec);
        return false;
    }

    // Second install creates last-known-good .previous backup.
    const auto second_install = runtime::InstallValidatedGameModule(
        valid_path, installed, host, ops,
        {.current_module_version = "1.0.0", .allow_same_version = true});
    const std::filesystem::path backup = runtime::GameModuleBackupPath(installed);
    if (!second_install.ok || !second_install.had_previous ||
        second_install.backup_path != backup || !std::filesystem::exists(backup, ec))
    {
        std::fprintf(stderr, "FAIL [hotfix-install]: second install backup failed (%s)\n",
                     second_install.message.c_str());
        std::filesystem::remove_all(work_dir, ec);
        return false;
    }

    // Bad-ABI install is rejected without overwriting the active module.
    const auto bad_install =
        runtime::InstallValidatedGameModule(bad_abi_path, installed, host, ops);
    if (bad_install.ok)
    {
        std::fprintf(stderr, "FAIL [hotfix-install]: bad ABI candidate should not install\n");
        std::filesystem::remove_all(work_dir, ec);
        return false;
    }

    // Corrupt the active module on disk; startup loader must automatically roll back to .previous.
    {
        std::ofstream corrupt(installed, std::ios::binary | std::ios::trunc);
        corrupt << "corrupted game module bytes";
    }
    const auto recovered = runtime::CreateGameModuleSlotWithRollback(installed, host, ops, true);
    if (!recovered.slot || !recovered.rolled_back || recovered.primary_error.empty() ||
        std::string_view(recovered.slot->GameDescriptor().title) != "Fixture Game")
    {
        std::fprintf(stderr, "FAIL [rollback-corrupt]: expected automatic rollback (%s)\n",
                     recovered.error.c_str());
        std::filesystem::remove_all(work_dir, ec);
        return false;
    }

    // Subsequent normal startup load succeeds directly from restored active module.
    const auto clean_boot = runtime::CreateGameModuleSlotWithRollback(installed, host, ops, true);
    if (!clean_boot.slot || clean_boot.rolled_back)
    {
        std::fprintf(stderr, "FAIL [rollback-reboot]: restored active module failed to boot\n");
        std::filesystem::remove_all(work_dir, ec);
        return false;
    }

    // Corrupt both active and backup -> clean failure without rollback claim.
    {
        std::ofstream corrupt_a(installed, std::ios::binary | std::ios::trunc);
        corrupt_a << "corrupt active";
        std::ofstream corrupt_b(backup, std::ios::binary | std::ios::trunc);
        corrupt_b << "corrupt backup";
    }
    const auto both_bad = runtime::CreateGameModuleSlotWithRollback(installed, host, ops, true);
    if (both_bad.slot != nullptr || both_bad.rolled_back || both_bad.error.empty())
    {
        std::fprintf(stderr,
                     "FAIL [rollback-both-bad]: expected clean failure when backup is corrupt\n");
        std::filesystem::remove_all(work_dir, ec);
        return false;
    }

    std::filesystem::remove_all(work_dir, ec);
    return true;
}

bool TestPureCPodBufferCallbacks()
{
    std::string out_str;
    const runtime::AbiBufferSink str_sink = runtime::MakeStringSink(out_str);
    if (!str_sink.WriteString("pure-c-pod-abi") || out_str != "pure-c-pod-abi")
    {
        std::fprintf(stderr, "FAIL [pod-sink]: string sink mismatch\n");
        return false;
    }
    bool freed = false;
    int dummy_val = 7;
    runtime::AbiOwnedBuffer owned{
        .data = &dummy_val,
        .size = sizeof(dummy_val),
        .user = &freed,
        .free_fn =
            [](void* user, void* ptr) noexcept
        {
            if (user != nullptr && ptr != nullptr)
            {
                *static_cast<bool*>(user) = true;
            }
        },
    };
    owned.Release();
    if (!freed || owned.data != nullptr || owned.size != 0U)
    {
        std::fprintf(stderr, "FAIL [pod-owned]: explicit free callback did not run\n");
        return false;
    }
    return true;
}
}

namespace
{
bool TestTailoredAuraAbiAndHostTail()
{
    runtime::GameModuleHost old_host{};
    old_host.edition = runtime::GameModuleEdition::kEnhanced;
    old_host.struct_size = offsetof(runtime::GameModuleHost, aura_host);
    if (!runtime::IsGameModuleHostCompatible(old_host, runtime::GameModuleEdition::kEnhanced,
                                             runtime::kGameModuleMinABIVersion,
                                             runtime::kGameModuleABIVersion))
    {
        std::fprintf(stderr, "FAIL: old GameModuleHost prefix rejected\n");
        return false;
    }
    if (runtime::HasGameModuleAuraHost(old_host))
    {
        std::fprintf(stderr, "FAIL: old GameModuleHost erroneously reported aura host\n");
        return false;
    }

    auto dummy_submit = [](void*, const EngineAuraSample*, std::uint32_t) noexcept -> std::uint32_t
    { return 1U; };
    runtime::GameModuleHost new_host{};
    new_host.edition = runtime::GameModuleEdition::kEnhanced;
    new_host.submit_auras = dummy_submit;
    if (!runtime::HasGameModuleAuraHost(new_host))
    {
        std::fprintf(stderr, "FAIL: new GameModuleHost missing aura host\n");
        return false;
    }

    // ValidateEngineAuraSamples contract: valid, null non-empty, count overflow, wrong stride,
    // wrong version, NaN, bad normal, duplicate owner.
    EngineAuraSample s{};
    s.abi_version = psx::kEngineAuraAbiVersion;
    s.struct_size = sizeof(EngineAuraSample);
    s.instance = 0x1001ULL;
    s.owner = 1U;
    s.pose[0] = 1.0F;
    s.pose[3] = 1.0F;
    s.limits[0] = 0.02F;
    s.limits[1] = 0.10F;
    s.limits[2] = 0.004F;
    s.limits[3] = 0.035F;
    s.layer[0].radiance[0] = 0.5F;
    s.layer[0].radiance[3] = 0.018F;
    s.layer[0].motion[0] = 2.0F;
    s.layer[0].motion[3] = 6.0F;
    s.layer[0].band[0] = 0.6F;
    s.layer[0].band[1] = 0.2F;
    s.layer[0].segment[0] = 4.0F;
    s.layer[0].segment[1] = -24.0F;
    s.layer[0].segment[2] = 8.0F;
    s.layer[0].segment[3] = -12.0F;
    s.layer[0].shape[0] = 1.0F;
    s.layer[0].shape[1] = 0.0F;
    s.layer[0].shape[2] = 10.0F;
    s.layer[0].shape[3] = 0.8F;

    if (!psx::ValidateEngineAuraSamples(nullptr, 0U, 11U) ||
        psx::ValidateEngineAuraSamples(nullptr, 1U, 11U) ||
        !psx::ValidateEngineAuraSamples(&s, 1U, 11U) ||
        psx::ValidateEngineAuraSamples(&s, 12U, 11U))
    {
        std::fprintf(stderr, "FAIL: ValidateEngineAuraSamples basic checks\n");
        return false;
    }

    EngineAuraSample bad = s;
    bad.struct_size = 256U;
    if (psx::ValidateEngineAuraSamples(&bad, 1U, 11U))
    {
        std::fprintf(stderr, "FAIL: accepted wrong struct_size\n");
        return false;
    }
    bad = s;
    bad.abi_version = 99U;
    if (psx::ValidateEngineAuraSamples(&bad, 1U, 11U))
    {
        std::fprintf(stderr, "FAIL: accepted wrong abi_version\n");
        return false;
    }
    bad = s;
    bad.layer[0].radiance[0] = std::numeric_limits<float>::quiet_NaN();
    if (psx::ValidateEngineAuraSamples(&bad, 1U, 11U))
    {
        std::fprintf(stderr, "FAIL: accepted NaN scalar\n");
        return false;
    }
    bad = s;
    bad.layer[0].shape[0] = 0.0F;
    bad.layer[0].shape[1] = 0.0F;
    if (psx::ValidateEngineAuraSamples(&bad, 1U, 11U))
    {
        std::fprintf(stderr, "FAIL: accepted zero outward normal\n");
        return false;
    }
    const std::array<EngineAuraSample, 2> dup{s, s};
    if (psx::ValidateEngineAuraSamples(dup.data(), 2U, 11U))
    {
        std::fprintf(stderr, "FAIL: accepted duplicate owner\n");
        return false;
    }

    // O(1) SelectAuraProfile & EvaluateAuraCurve checks.
    const std::array<psx::AuraHandle, 4> pages{0U, 1U, 0U, 1U};
    const std::array<psx::AuraHandle, 4> prof_idx{0U, 0U, 1U, 1U};
    const std::array<psx::AuraProfile, 2> profs{{
        {},
        {.foundation = 2U, .gesture = 5U, .rank = 1U, .flags = 0U, .bounce_share = 0.04F},
    }};
    const psx::AuraAtlasView atlas{
        .page_of = pages, .profile_of = prof_idx, .profiles = profs, .states = 2U, .actions = 2U};
    const auto silent = psx::SelectAuraProfile(
        atlas, {.character_archetype = 0U, .status_state = 0U, .action_type = 0U});
    const auto active = psx::SelectAuraProfile(
        atlas, {.character_archetype = 1U, .status_state = 1U, .action_type = 1U});
    const auto oob = psx::SelectAuraProfile(
        atlas, {.character_archetype = 99U, .status_state = 0U, .action_type = 0U});
    if (silent.foundation != 0U || active.foundation != 2U || active.gesture != 5U ||
        oob.foundation != 0U)
    {
        std::fprintf(stderr, "FAIL: SelectAuraProfile lookup mismatch\n");
        return false;
    }

    const psx::AuraPhaseEnvelope env{
        .duration_ms = {180U, 80U, 150U, 300U},
        .gain = {0.0F, 0.58F, 1.0F, 0.47F, 0.0F},
        .travel = {0.0F, 0.32F, 0.77F, 1.0F, 1.0F},
        .centre_shift = {-0.16F, -0.05F, 0.04F, 0.09F, 0.11F},
    };
    const auto end_pt = psx::EvaluateAuraCurve(env, {.anim_phase = 3U, .anim_progress = 1.0F});
    const auto nan_pt = psx::EvaluateAuraCurve(
        env, {.anim_phase = 1U, .anim_progress = std::numeric_limits<float>::quiet_NaN()});
    if (end_pt.gain != 0.0F || nan_pt.gain != 0.0F)
    {
        std::fprintf(stderr, "FAIL: EvaluateAuraCurve finite zero/NaN guard\n");
        return false;
    }
    return true;
}

int RunTest(int argc, char** argv)
{
    if (argc != 4)
    {
        std::fprintf(stderr,
                     "Usage: game_module_test <valid_module> <bad_abi_module> <no_entry_module>\n");
        return 2;
    }

    const std::filesystem::path valid_path(argv[1]);
    const std::filesystem::path bad_abi_path(argv[2]);
    const std::filesystem::path no_entry_path(argv[3]);
    const runtime::SharedLibraryOps ops{
        .open = &platform::OpenSharedLibrary,
        .find_function = &platform::FindSharedLibraryFunction,
        .close = &platform::CloseSharedLibrary,
    };
    const runtime::GameModuleHost host{
        .edition = runtime::GameModuleEdition::kEnhanced,
        .field_camera = {.reset_field_motion = &OnResetFieldMotion},
    };
    runtime::GameModuleHost bad_host = host;
    bad_host.abi_version = runtime::kGameModuleABIVersion + 7U;
    runtime::GameModuleHost wrong_edition_host = host;
    wrong_edition_host.edition = runtime::GameModuleEdition::kClassic;

    const bool ok =
        ExpectLoadFailure(valid_path.parent_path() / "does_not_exist_game.bin", host, ops,
                          "failed to load game module", "missing") &&
        TestCorruptModule(valid_path.parent_path(), host, ops) &&
        ExpectLoadFailure(no_entry_path, host, ops, runtime::kGameModuleEntrySymbol, "no_entry") &&
        ExpectLoadFailure(bad_abi_path, host, ops, "ABI version mismatch", "bad_abi") &&
        ExpectLoadFailure(valid_path, bad_host, ops, "rejected host ABI", "bad_host") &&
        ExpectLoadFailure(valid_path, wrong_edition_host, ops, "rejected host ABI",
                          "wrong_edition") &&
        TestValidModule(valid_path, host, ops) && TestShadowCopyLoad(valid_path, host, ops) &&
        TestSlotReloadLifecycle(valid_path, bad_abi_path, host, ops) &&
        TestSlotShutdownOrder(valid_path.parent_path(), host) && TestDefaultModuleFilename() &&
        TestAbiRangeNegotiation(valid_path.parent_path()) &&
        TestHotfixValidationAndStartupRollback(valid_path, bad_abi_path, host, ops) &&
        TestPureCPodBufferCallbacks() && TestTailoredAuraAbiAndHostTail();
    if (!ok)
    {
        return 1;
    }
    std::printf("game_module_test: PASS\n");
    return 0;
}

const test_suite::Entry kEntry{"game_module_test", RunTest};

} // namespace
