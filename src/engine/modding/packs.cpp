#include "engine/assets/pack_archive.h"
#include "engine/core/fs/fs.h"
#include "engine/settings/cli_options.h"

#include <cstddef>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace modding
{
using runtime::Options;
using runtime::PackArchive;
using runtime::PackSet;

namespace
{
constexpr std::string_view kPrefix = "pack:";

bool ReadEntry(const PackSet& files, const std::filesystem::path& path,
               std::optional<std::string>& source)
{
    const auto name = path.string();
    if (!name.starts_with(kPrefix))
    {
        return true;
    }
    const auto entry = std::string_view(name).substr(kPrefix.size());
    const auto size = files.FileSize(entry);
    if (!size || *size == 0 || *size > std::string{}.max_size())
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
    auto files = std::make_shared<PackSet>();
    for (const auto& path : options.packs)
    {
        auto pack = core::fs::IsDirectory(path) ? PackArchive::OpenDirectory(path)
                                                : PackArchive::Open(path);
        if (!pack)
        {
            options.parse_error = std::format("invalid or unsupported pack '{}'", path.string());
            return;
        }
        files->Add(std::move(pack));
    }

    if (!ReadEntry(*files, options.config, options.packed_config))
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
