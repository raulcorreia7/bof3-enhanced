#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace platform
{

using SharedFunction = void (*)();

[[nodiscard]] void* OpenSharedLibrary(const std::filesystem::path& path, std::string& error_out);

[[nodiscard]] SharedFunction FindSharedLibraryFunction(void* handle, const char* symbol_name,
                                                       std::string& error_out);

void CloseSharedLibrary(void* handle) noexcept;

void ReportStartupError(std::string_view title, std::string_view message);

namespace detail
{
[[nodiscard]] std::filesystem::path ResolveFallbackLibraryPath(const std::filesystem::path& path);
} // namespace detail

}
