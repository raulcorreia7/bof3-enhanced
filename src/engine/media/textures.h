#pragma once

#include <filesystem>
#include <span>

namespace engine
{
class DiskWorker;
struct Options;
struct Settings;
bool InstallTextures(const Options& options, const Settings* settings = nullptr,
                     DiskWorker* worker = nullptr,
                     std::span<const std::filesystem::path> mod_packs = {});
}
