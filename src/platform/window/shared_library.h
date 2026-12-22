#pragma once

#include <filesystem>
#include <string>

namespace platform
{

using SharedFunction = void (*)();

[[nodiscard]] void* OpenSharedLibrary(const std::filesystem::path& path, std::string& error_out);

[[nodiscard]] SharedFunction FindSharedLibraryFunction(void* handle, const char* symbol_name,
                                                       std::string& error_out);

void CloseSharedLibrary(void* handle) noexcept;

}
