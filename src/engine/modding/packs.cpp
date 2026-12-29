#include "engine/assets/pack_archive.h"
#include "engine/settings/cli_options.h"

#include <cstddef>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace modding
{
using runtime::Options;
using runtime::PackArchive;
using runtime::PackSet;

namespace
{
constexpr std::size_t kMaxSettingsBytes = 1024UZ * 1024;
constexpr std::size_t kMaxPacks = 1024;
constexpr std::string_view kPrefix = "pack:";

bool ReadEntry(const PackSet& files, const std::filesystem::path& path, std::size_t limit,
               std::optional<std::string>& source)
{
    const auto name = path.string();
    if (!name.starts_with(kPrefix))
    {
        return true;
    }
    const auto entry = std::string_view(name).substr(kPrefix.size());
    const auto size = files.FileSize(entry);
    if (!size || *size == 0 || *size > limit)
    {
        return false;
    }
    std::string text(static_cast<std::size_t>(*size), '\0');
    const auto count = files.Read(entry, 0, std::as_writable_bytes(std::span(text)));
    if (!count || *count != text.size() || text.contains('\0'))
    {
        return false;
    }
    source = std::move(text);
    return true;
}
}

namespace
{
void LoadPacksImpl(Options& options)
{
    if (options.packs.size() > kMaxPacks)
    {
        options.parse_error = std::format("at most {} packs are supported", kMaxPacks);
        return;
    }

    auto files = std::make_shared<PackSet>();
    for (const auto& path : options.packs)
    {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec))
        {
            options.parse_error = std::format("cannot open pack '{}'", path.string());
            return;
        }
        auto pack = PackArchive::Open(path);
        if (!pack)
        {
            options.parse_error = std::format("invalid or unsupported pack '{}'", path.string());
            return;
        }
        files->Add(std::move(pack));
    }

    if (!ReadEntry(*files, options.config, kMaxSettingsBytes, options.packed_config))
    {
        options.parse_error = std::format("cannot read settings '{}'", options.config.string());
    }
    options.pack_files = std::move(files);
}
} // namespace

void RegisterPackLoader() noexcept
{
    runtime::SetPackLoader(&LoadPacksImpl);
}
} // namespace modding
