#include "engine/assets/pack_archive.h"

#include "base/fs/fs.h"
#include "base/text/strings.h"
#include "engine/assets/asset_source.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>
#include <zip.h>
#include <zipconf.h>

namespace runtime
{
namespace
{
// The canonical key of a file: relative, '/' separated, ASCII lowercase, no empty, "." or ".."
// components, and no version suffix. Delegates traversal and character checks to AssetSource.
std::optional<std::string> Normalize(std::string_view path)
{
    const auto normalized = AssetSource::NormalizePath(path);
    if (!normalized)
    {
        return std::nullopt;
    }
    return core::LowerAscii(*normalized);
}

// An entry's header is complete, readable and within the limits; `total` is what came before it.
bool Acceptable(const zip_stat_t& status, const PackLimits& limits, std::uint64_t total)
{
    // size / comp_size > max_ratio without overflow: (size - 1) / comp_size >= max_ratio.
    const bool dense =
        status.size > 0 &&
        (status.comp_size == 0 || (status.size - 1) / status.comp_size >= limits.max_ratio);
    return status.encryption_method == ZIP_EM_NONE &&
           zip_compression_method_supported(status.comp_method, 0) != 0 && !dense &&
           status.size <= limits.max_file_size && status.size <= limits.max_total_size - total;
}

struct File
{
    std::string path;
    zip_uint64_t index = 0;
    std::uint64_t size = 0;
};
} // namespace

struct PackArchive::State
{
    explicit State(zip_t* opened) : archive(opened) {}

    State(const State&) = delete;
    State& operator=(const State&) = delete;

    ~State() { zip_discard(archive); }

    [[nodiscard]] bool Index(const PackLimits& limits);
    [[nodiscard]] bool AddFile(zip_uint64_t index, const PackLimits& limits, std::uint64_t& total);
    [[nodiscard]] bool SortAndCheck();

    [[nodiscard]] const File* FindFile(std::string_view path) const
    {
        const auto it = std::ranges::lower_bound(files, path, {}, &File::path);
        return it != files.end() && it->path == path ? &*it : nullptr;
    }

    [[nodiscard]] std::optional<std::vector<std::byte>> Load(const File& file) const;

    const File* partial_file = nullptr;
    std::vector<std::byte> partial;
    zip_t* archive;
    std::vector<File> files;
    std::vector<std::string> directories;
    std::unordered_set<std::string> directory_set;
    mutable std::mutex mutex;
};

bool PackArchive::State::Index(const PackLimits& limits)
{
    const auto count = zip_get_num_entries(archive, 0);
    if (count < 0 || std::cmp_greater(count, limits.max_entries))
    {
        return false;
    }
    std::uint64_t total = 0;
    for (zip_uint64_t i = 0; std::cmp_less(i, count); ++i)
    {
        if (!AddFile(i, limits, total))
        {
            return false;
        }
    }
    return SortAndCheck();
}

bool PackArchive::State::AddFile(zip_uint64_t index, const PackLimits& limits, std::uint64_t& total)
{
    zip_stat_t status;
    zip_stat_init(&status);
    constexpr auto kRequired = ZIP_STAT_NAME | ZIP_STAT_SIZE | ZIP_STAT_COMP_SIZE |
                               ZIP_STAT_COMP_METHOD | ZIP_STAT_ENCRYPTION_METHOD;
    if (zip_stat_index(archive, index, 0, &status) != 0 || (status.valid & kRequired) != kRequired)
    {
        return false;
    }
    const std::string_view name = status.name;
    if (name.ends_with('/'))
    {
        return true;
    }
    if (!Acceptable(status, limits, total))
    {
        return false;
    }
    total += status.size;
    auto path = Normalize(name);
    if (!path)
    {
        return false;
    }
    constexpr std::size_t kMaxDirectories = 65536;
    for (auto slash = path->find('/'); slash != std::string::npos;
         slash = path->find('/', slash + 1))
    {
        auto dir = path->substr(0, slash);
        if (directory_set.insert(dir).second)
        {
            if (directory_set.size() > kMaxDirectories)
            {
                return false;
            }
            directories.push_back(std::move(dir));
        }
    }
    files.push_back({.path = std::move(*path), .index = index, .size = status.size});
    return true;
}

// No two files share a key and no file is also a directory.
bool PackArchive::State::SortAndCheck()
{
    directory_set.clear();
    std::ranges::sort(files, {}, &File::path);
    std::ranges::sort(directories);
    const auto [first, last] = std::ranges::unique(directories);
    directories.erase(first, last);
    const auto same = [](const File& a, const File& b) { return a.path == b.path; };
    return std::ranges::adjacent_find(files, same) == files.end() &&
           std::ranges::none_of(files, [&](const File& file)
                                { return std::ranges::binary_search(directories, file.path); });
}

PackArchive::PackArchive(std::unique_ptr<State> state) : m_state(std::move(state)) {}

PackArchive::~PackArchive() = default;

std::unique_ptr<const PackArchive> PackArchive::Open(const std::filesystem::path& path,
                                                     const PackLimits& limits)
{
    // libzip's file source takes UTF-8 on Windows.
    const std::string name = core::PathUTF8(path);
    zip_error_t error;
    zip_error_init(&error);
    zip_source_t* source = zip_source_file_create(name.c_str(), 0, -1, &error);
    zip_t* archive =
        source ? zip_open_from_source(source, ZIP_RDONLY | ZIP_CHECKCONS, &error) : nullptr;
    zip_error_fini(&error);
    if (!archive)
    {
        zip_source_free(source);
        return nullptr;
    }
    auto state = std::make_unique<State>(archive);
    if (!state->Index(limits))
    {
        return nullptr;
    }
    return std::unique_ptr<const PackArchive>(new PackArchive(std::move(state)));
}

std::vector<std::string_view> PackArchive::Files() const
{
    std::vector<std::string_view> files;
    files.reserve(m_state->files.size());
    for (const auto& file : m_state->files)
    {
        files.push_back(file.path);
    }
    return files;
}

PackEntry PackArchive::Find(std::string_view path) const
{
    const auto key = Normalize(path);
    if (!key)
    {
        return PackEntry::Missing;
    }
    if (m_state->FindFile(*key))
    {
        return PackEntry::File;
    }
    if (std::ranges::binary_search(m_state->directories, *key))
    {
        return PackEntry::Directory;
    }
    for (auto slash = key->find('/'); slash != std::string::npos; slash = key->find('/', slash + 1))
    {
        if (m_state->FindFile(std::string_view(*key).substr(0, slash)))
        {
            return PackEntry::Hidden;
        }
    }
    return PackEntry::Missing;
}

std::optional<std::uint64_t> PackArchive::FileSize(std::string_view path) const
{
    const auto key = Normalize(path);
    const File* file = key ? m_state->FindFile(*key) : nullptr;
    return file ? std::optional(file->size) : std::nullopt;
}

std::optional<std::vector<std::byte>> PackArchive::State::Load(const File& file) const
{
    std::vector<std::byte> bytes(static_cast<std::size_t>(file.size));
    const std::unique_ptr<zip_file_t, int (*)(zip_file_t*)> entry(
        zip_fopen_index(archive, file.index, 0), zip_fclose);
    std::byte extra{};
    if (!entry ||
        zip_fread(entry.get(), bytes.data(), bytes.size()) !=
            static_cast<zip_int64_t>(bytes.size()) ||
        zip_fread(entry.get(), &extra, 1) != 0)
    {
        return std::nullopt;
    }
    return bytes;
}

std::optional<std::vector<std::byte>> PackArchive::ReadAll(std::string_view path,
                                                           std::size_t limit) const
{
    const auto key = Normalize(path);
    const File* file = key ? m_state->FindFile(*key) : nullptr;
    if (!file || file->size > limit)
    {
        return std::nullopt;
    }
    const std::scoped_lock lock(m_state->mutex);
    return m_state->Load(*file);
}

std::optional<std::size_t> PackArchive::Read(std::string_view path, std::uint64_t offset,
                                             std::span<std::byte> out) const
{
    const auto key = Normalize(path);
    const File* file = key ? m_state->FindFile(*key) : nullptr;
    if (!file || offset > file->size)
    {
        return std::nullopt;
    }
    const std::scoped_lock lock(m_state->mutex);
    const auto count = std::min(out.size(), static_cast<std::size_t>(file->size - offset));
    const auto pos = static_cast<std::ptrdiff_t>(offset);
    if (m_state->partial_file == file)
    {
        std::copy_n(m_state->partial.begin() + pos, count, out.begin());
        return count;
    }
    auto bytes = m_state->Load(*file);
    if (!bytes)
    {
        return std::nullopt;
    }
    std::copy_n(bytes->begin() + pos, count, out.begin());
    constexpr std::size_t kMaxPartialBytes = 1024UZ * 1024;
    if (count < bytes->size() && bytes->size() <= kMaxPartialBytes)
    {
        m_state->partial_file = file;
        m_state->partial = std::move(*bytes);
    }
    return count;
}

void PackSet::Add(std::unique_ptr<const PackArchive> pack)
{
    m_packs.emplace_back(std::move(pack));
}

const PackArchive* PackSet::Resolve(std::string_view path) const
{
    for (const auto& pack : m_packs | std::views::reverse)
    {
        switch (pack->Find(path))
        {
        case PackEntry::File:
            return pack.get();
        case PackEntry::Directory:
        case PackEntry::Hidden:
            return nullptr;
        case PackEntry::Missing:
            break;
        }
    }
    return nullptr;
}

std::optional<std::uint64_t> PackSet::FileSize(std::string_view path) const
{
    const PackArchive* pack = Resolve(path);
    return pack ? pack->FileSize(path) : std::nullopt;
}

std::optional<std::vector<std::byte>> PackSet::ReadAll(std::string_view path,
                                                       std::size_t limit) const
{
    const PackArchive* pack = Resolve(path);
    return pack ? pack->ReadAll(path, limit) : std::nullopt;
}

std::optional<std::size_t> PackSet::Read(std::string_view path, std::uint64_t offset,
                                         std::span<std::byte> out) const
{
    const PackArchive* pack = Resolve(path);
    return pack ? pack->Read(path, offset, out) : std::nullopt;
}
} // namespace runtime
