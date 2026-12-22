#pragma once

#include <filesystem>
#include <memory>
#include <span>

namespace platform
{
class ITextureSource;
}

namespace runtime
{
class DiskWorker;
struct Options;
struct Settings;
[[nodiscard]] std::unique_ptr<platform::ITextureSource>
CreateTextureSource(const Options& options, bool use_decode_cache,
                    std::span<const std::filesystem::path> mod_packs = {});
bool InstallTextures(const Options& options, const Settings* settings = nullptr,
                     DiskWorker* worker = nullptr,
                     std::span<const std::filesystem::path> mod_packs = {});
}
