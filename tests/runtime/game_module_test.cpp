#include "platform/window/shared_library.h"
#include "runtime/game.h"
#include "runtime/game_module.h"
#include "runtime/game_module_loader.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <ios>
#include <string>
#include <system_error>
#include <utility>

namespace
{
int s_reset_calls = 0;

void OnResetFieldMotion()
{
    ++s_reset_calls;
}

bool ExpectLoadFailure(const std::filesystem::path& path, const machine::GameModuleHost& host,
                       const machine::SharedLibraryOps& ops, const char* expected_substring,
                       const char* label)
{
    std::string error;
    if (machine::LoadedGameModule::Load(path, host, ops, error).has_value())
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

bool TestCorruptModule(const std::filesystem::path& dir, const machine::GameModuleHost& host,
                       const machine::SharedLibraryOps& ops)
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

bool TestValidModule(const std::filesystem::path& valid_path, const machine::GameModuleHost& host,
                     const machine::SharedLibraryOps& ops)
{
    std::string error;
    s_reset_calls = 0;
    auto loaded = machine::LoadedGameModule::Load(valid_path, host, ops, error);
    if (!loaded.has_value() || s_reset_calls != 1)
    {
        std::fprintf(stderr, "FAIL [valid]: load failed (%s) or reset_calls=%d\n", error.c_str(),
                     s_reset_calls);
        return false;
    }
    const machine::Game& desc = loaded->GameDescriptor();
    if (desc.title != "Fixture Game" || desc.main == nullptr || desc.on_boot == nullptr)
    {
        std::fprintf(stderr, "FAIL [valid]: unexpected descriptor fields\n");
        return false;
    }
    const machine::LoadedGameModule moved = std::move(*loaded);
    return moved.GameDescriptor().title == "Fixture Game" && moved.Path() == valid_path;
}
}

int main(int argc, char** argv)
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
    const machine::SharedLibraryOps ops{
        .open = &frontend::OpenSharedLibrary,
        .find_function = &frontend::FindSharedLibraryFunction,
        .close = &frontend::CloseSharedLibrary,
    };
    const machine::GameModuleHost host{
        .edition = machine::GameModuleEdition::kEnhanced,
        .field_camera = {.reset_field_motion = &OnResetFieldMotion},
    };
    machine::GameModuleHost bad_host = host;
    bad_host.abi_version = machine::kGameModuleAbiVersion + 7U;
    machine::GameModuleHost wrong_edition_host = host;
    wrong_edition_host.edition = machine::GameModuleEdition::kClassic;

    const bool ok =
        ExpectLoadFailure(valid_path.parent_path() / "does_not_exist_game.bin", host, ops,
                          "failed to load game module", "missing") &&
        TestCorruptModule(valid_path.parent_path(), host, ops) &&
        ExpectLoadFailure(no_entry_path, host, ops, machine::kGameModuleEntrySymbol, "no_entry") &&
        ExpectLoadFailure(bad_abi_path, host, ops, "ABI version mismatch", "bad_abi") &&
        ExpectLoadFailure(valid_path, bad_host, ops, "rejected host ABI", "bad_host") &&
        ExpectLoadFailure(valid_path, wrong_edition_host, ops, "rejected host ABI",
                          "wrong_edition") &&
        TestValidModule(valid_path, host, ops);
    const std::string resolved_name =
        machine::LoadedGameModule::ResolvePath("/tmp/bof3-enhanced").filename().string();
    if (resolved_name != "game.so" && resolved_name != "game.dylib" && resolved_name != "game.dll")
    {
        std::fprintf(stderr, "FAIL [resolve-name]: unexpected default module filename \"%s\"\n",
                     resolved_name.c_str());
        return 1;
    }
    if (!ok)
    {
        return 1;
    }
    std::printf("game_module_test: PASS\n");
    return 0;
}
