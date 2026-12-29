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
    if (desc.title != "Fixture Game" || desc.main == nullptr || desc.on_boot == nullptr)
    {
        std::fprintf(stderr, "FAIL [valid]: unexpected descriptor fields\n");
        return false;
    }
    const runtime::LoadedGameModule moved = std::move(*loaded);
    return moved.GameDescriptor().title == "Fixture Game" && moved.Path() == valid_path &&
           moved.SourcePath() == valid_path;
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
        slot.Generation() != 1U || slot.GameDescriptor().title != "Fixture Game")
    {
        std::fprintf(stderr, "FAIL [slot-bad-abi]: expected preserved active module (%s)\n",
                     error.c_str());
        return false;
    }
    std::filesystem::remove(staging_path, ec);
    error.clear();
    if (slot.TryReload(error) || slot.Generation() != 1U ||
        slot.GameDescriptor().title != "Fixture Game")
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
        .abi_version = runtime::kGameModuleABIVersion,
        .edition = runtime::GameModuleEdition::kEnhanced,
        .struct_size = sizeof(runtime::GameModuleDescriptor),
        .game_struct_size = sizeof(runtime::Game),
        .module_id = "mock-game",
        .module_version = "1.0.0",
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
}

namespace
{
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
        TestSlotShutdownOrder(valid_path.parent_path(), host) && TestDefaultModuleFilename();
    if (!ok)
    {
        return 1;
    }
    std::printf("game_module_test: PASS\n");
    return 0;
}

const test_suite::Entry kEntry{"game_module_test", RunTest};

} // namespace
