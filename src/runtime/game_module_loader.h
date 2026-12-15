#pragma once

#include "runtime/game_module.h"

#include <filesystem>
#include <optional>
#include <string>

namespace machine
{

struct SharedLibraryOps
{
    using FunctionPtr = void (*)();

    void* (*open)(const std::filesystem::path& path, std::string& error_out) = nullptr;
    FunctionPtr (*find_function)(void* handle, const char* symbol_name,
                                 std::string& error_out) = nullptr;
    void (*close)(void* handle) noexcept = nullptr;
};

class LoadedGameModule
{
public:
    LoadedGameModule() = default;
    ~LoadedGameModule();

    LoadedGameModule(const LoadedGameModule&) = delete;
    LoadedGameModule& operator=(const LoadedGameModule&) = delete;

    LoadedGameModule(LoadedGameModule&& other) noexcept;
    LoadedGameModule& operator=(LoadedGameModule&& other) noexcept;

    [[nodiscard]] static std::filesystem::path
    ResolvePath(const std::filesystem::path& executable_path);

    [[nodiscard]] static std::filesystem::path
    ResolvePath(const std::filesystem::path& executable_path,
                const std::filesystem::path& cli_override);

    [[nodiscard]] static std::optional<LoadedGameModule>
    Load(const std::filesystem::path& module_path, const GameModuleHost& host,
         const SharedLibraryOps& ops, std::string& error_out);

    [[nodiscard]] const Game& GameDescriptor() const noexcept { return m_descriptor.game; }

    [[nodiscard]] GameTextExporter TextExporter() const noexcept
    {
        return m_descriptor.export_text;
    }

    [[nodiscard]] GameModuleEdition Edition() const noexcept { return m_descriptor.edition; }

    [[nodiscard]] const char* ModuleId() const noexcept { return m_descriptor.module_id; }

    [[nodiscard]] const char* ModuleVersion() const noexcept { return m_descriptor.module_version; }

    [[nodiscard]] const std::filesystem::path& Path() const noexcept { return m_path; }

private:
    void* m_handle = nullptr;
    SharedLibraryOps m_ops{};
    GameModuleDescriptor m_descriptor{};
    std::filesystem::path m_path;
};

}
