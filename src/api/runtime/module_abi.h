#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace runtime
{

struct SharedLibraryOps
{
    using FunctionPtr = void (*)();

    void* (*open)(const std::filesystem::path& path, std::string& error_out) = nullptr;
    FunctionPtr (*find_function)(void* handle, const char* symbol_name,
                                 std::string& error_out) = nullptr;
    void (*close)(void* handle) noexcept = nullptr;
};

enum class ModuleErrorCode : std::uint8_t
{
    InvalidArgument = 0U,
    OpenFailed,
    MissingEntrySymbol,
    HostABIRejected,
    MagicMismatch,
    ABIVersionMismatch,
    EditionMismatch,
    StructSizeMismatch,
    InvalidDescriptor,
    InitFailed,
};

[[nodiscard]] constexpr std::string_view ModuleErrorCodeName(ModuleErrorCode code) noexcept
{
    switch (code)
    {
    case ModuleErrorCode::InvalidArgument:
        return "invalid_argument";
    case ModuleErrorCode::OpenFailed:
        return "open_failed";
    case ModuleErrorCode::MissingEntrySymbol:
        return "missing_entry_symbol";
    case ModuleErrorCode::HostABIRejected:
        return "host_abi_rejected";
    case ModuleErrorCode::MagicMismatch:
        return "magic_mismatch";
    case ModuleErrorCode::ABIVersionMismatch:
        return "abi_version_mismatch";
    case ModuleErrorCode::EditionMismatch:
        return "edition_mismatch";
    case ModuleErrorCode::StructSizeMismatch:
        return "struct_size_mismatch";
    case ModuleErrorCode::InvalidDescriptor:
        return "invalid_descriptor";
    case ModuleErrorCode::InitFailed:
        return "init_failed";
    }
    return "unknown";
}

struct ModuleError
{
    ModuleErrorCode code = ModuleErrorCode::InvalidArgument;
    std::string message;
};

struct ModuleAbiHeader
{
    std::uint32_t magic = 0U;
    std::uint32_t abi_version = 0U;
    std::size_t struct_size = 0U;
};

} // namespace runtime
