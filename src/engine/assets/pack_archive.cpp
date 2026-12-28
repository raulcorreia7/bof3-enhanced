#include "engine/assets/pack_archive.h"

#include "engine/assets/asset_source.h"
#include "engine/core/fs/fs.h"
#include "engine/core/memory/string_map.h"
#include "engine/core/text/strings.h"

#include <algorithm>
#include <ankerl/unordered_dense.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <zip.h>
#include <zipconf.h>

namespace runtime
{
namespace
{
constexpr std::uint32_t kDirIndex = std::numeric_limits<std::uint32_t>::max();
constexpr std::size_t kMaxPathBytes = 4096U;
constexpr std::size_t kMaxComponentBytes = 255U;

// The canonical key of a file: relative, '/' separated, ASCII lowercase, no empty, "." or ".."
// components, and no version suffix. Delegates traversal and character checks to AssetSource.
std::optional<std::string> Normalize(std::string_view path)
{
    const auto normalized = AssetSource::NormalizePath(path);
    if (!normalized)
    {
        return std::nullopt;
    }
    return core::string::LowerAscii(*normalized);
}

bool IsAlreadyNormalized(std::string_view path) noexcept
{
    if (path.empty() || path.size() > kMaxPathBytes || path.front() == '/' || path.back() == '/')
    {
        return false;
    }
    std::size_t component_start = 0U;
    for (std::size_t i = 0U; i <= path.size(); ++i)
    {
        if (i == path.size() || path[i] == '/')
        {
            const std::size_t len = i - component_start;
            if (len == 0U || len > kMaxComponentBytes)
            {
                return false;
            }
            const std::string_view part = path.substr(component_start, len);
            if (part == "." || part == "..")
            {
                return false;
            }
            component_start = i + 1U;
            continue;
        }
        const auto c = static_cast<unsigned char>(path[i]);
        if (c < ' ' || c == 0x7FU || c == '\\' || c == ':' || c == ';' || (c >= 'A' && c <= 'Z'))
        {
            return false;
        }
    }
    return true;
}

class NormalizedKey
{
public:
    explicit NormalizedKey(std::string_view path)
    {
        if (IsAlreadyNormalized(path))
        {
            m_view = path;
            m_valid = true;
            return;
        }
        m_owned = Normalize(path);
        if (m_owned)
        {
            m_view = *m_owned;
            m_valid = true;
        }
    }

    [[nodiscard]] explicit operator bool() const noexcept { return m_valid; }

    [[nodiscard]] std::string_view View() const noexcept { return m_view; }

private:
    std::optional<std::string> m_owned;
    std::string_view m_view;
    bool m_valid = false;
};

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
    [[nodiscard]] bool AddFile(zip_uint64_t index, const PackLimits& limits, std::uint64_t& total,
                               core::memory::StringSet& directory_set);
    [[nodiscard]] bool SortAndCheck(core::memory::StringSet& directory_set);

    [[nodiscard]] const File* FindFile(std::string_view path) const
    {
        const auto it = std::ranges::lower_bound(files, path, {}, &File::path);
        return it != files.end() && it->path == path ? &*it : nullptr;
    }

    [[nodiscard]] std::optional<std::vector<std::byte>> Load(const File& file) const;
    [[nodiscard]] std::optional<std::vector<std::byte>> ReadAllFile(const File& file,
                                                                    std::size_t limit) const;
    [[nodiscard]] std::optional<std::size_t> ReadFile(const File& file, std::uint64_t offset,
                                                      std::span<std::byte> out) const;

    mutable const File* partial_file = nullptr;
    mutable std::vector<std::byte> partial;
    zip_t* archive;
    std::vector<File> files;
    std::vector<std::string> directories;
    mutable std::mutex mutex;
};

bool PackArchive::State::Index(const PackLimits& limits)
{
    const auto count = zip_get_num_entries(archive, 0);
    if (count < 0 || std::cmp_greater(count, limits.max_entries))
    {
        return false;
    }
    files.reserve(static_cast<std::size_t>(count));
    core::memory::StringSet directory_set;
    std::uint64_t total = 0;
    for (zip_uint64_t i = 0; std::cmp_less(i, count); ++i)
    {
        if (!AddFile(i, limits, total, directory_set))
        {
            return false;
        }
    }
    return SortAndCheck(directory_set);
}

bool PackArchive::State::AddFile(zip_uint64_t index, const PackLimits& limits, std::uint64_t& total,
                                 core::memory::StringSet& directory_set)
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
        const std::string_view dir(path->data(), slash);
        if (!directory_set.contains(dir))
        {
            if (directory_set.size() >= kMaxDirectories)
            {
                return false;
            }
            directory_set.emplace(dir);
        }
    }
    files.push_back({.path = std::move(*path), .index = index, .size = status.size});
    return true;
}

// No two files share a key and no file is also a directory.
bool PackArchive::State::SortAndCheck(core::memory::StringSet& directory_set)
{
    directories.assign(directory_set.begin(), directory_set.end());
    std::ranges::sort(files, {}, &File::path);
    std::ranges::sort(directories);
    const auto same = [](const File& a, const File& b) { return a.path == b.path; };
    return std::ranges::adjacent_find(files, same) == files.end() &&
           std::ranges::none_of(files, [&](const File& file)
                                { return directory_set.contains(file.path); });
}

PackArchive::PackArchive(std::unique_ptr<State> state) : m_state(std::move(state)) {}

PackArchive::~PackArchive() = default;

std::unique_ptr<const PackArchive> PackArchive::Open(const std::filesystem::path& path,
                                                     const PackLimits& limits)
{
    // libzip's file source takes UTF-8 on Windows.
    const std::string name = core::fs::PathUTF8(path);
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

std::optional<std::vector<std::byte>> PackArchive::State::ReadAllFile(const File& file,
                                                                      std::size_t limit) const
{
    if (file.size > limit)
    {
        return std::nullopt;
    }
    const std::scoped_lock lock(mutex);
    return Load(file);
}

std::optional<std::size_t> PackArchive::State::ReadFile(const File& file, std::uint64_t offset,
                                                        std::span<std::byte> out) const
{
    if (offset > file.size)
    {
        return std::nullopt;
    }
    const std::scoped_lock lock(mutex);
    const auto count = std::min(out.size(), static_cast<std::size_t>(file.size - offset));
    const auto pos = static_cast<std::ptrdiff_t>(offset);
    if (partial_file == &file)
    {
        std::copy_n(partial.begin() + pos, count, out.begin());
        return count;
    }
    auto bytes = Load(file);
    if (!bytes)
    {
        return std::nullopt;
    }
    std::copy_n(bytes->begin() + pos, count, out.begin());
    constexpr std::size_t kMaxPartialBytes = 1024UZ * 1024;
    if (count < bytes->size() && bytes->size() <= kMaxPartialBytes)
    {
        partial_file = &file;
        partial = std::move(*bytes);
    }
    return count;
}

std::optional<std::vector<std::byte>> PackArchive::ReadAll(std::string_view path,
                                                           std::size_t limit) const
{
    const auto key = Normalize(path);
    const File* file = key ? m_state->FindFile(*key) : nullptr;
    return file ? m_state->ReadAllFile(*file, limit) : std::nullopt;
}

std::optional<std::size_t> PackArchive::Read(std::string_view path, std::uint64_t offset,
                                             std::span<std::byte> out) const
{
    const auto key = Normalize(path);
    const File* file = key ? m_state->FindFile(*key) : nullptr;
    return file ? m_state->ReadFile(*file, offset, out) : std::nullopt;
}

struct PackSet::IndexState
{
    struct Index
    {
        struct Entry
        {
            std::uint32_t pack_index = 0U;
            std::uint32_t file_index = 0U;
        };

        std::vector<std::shared_ptr<const PackArchive>> packs;
        ankerl::unordered_dense::map<std::string_view, Entry, core::memory::StringHash,
                                     std::equal_to<>>
            map;
        bool has_file_dir_collision = false;
        bool overflow = false;
    };

    std::mutex mutex;
    std::shared_ptr<const Index> index;
};

PackSet::PackSet() : m_index_state(std::make_unique<IndexState>()) {}

PackSet::~PackSet() = default;

void PackSet::EnsureIndex() const
{
    const std::scoped_lock lock(m_index_state->mutex);
    if (m_index_state->index)
    {
        return;
    }
    auto index = std::make_shared<IndexState::Index>();
    index->packs = m_packs;
    std::size_t total = 0U;
    for (const auto& pack : index->packs)
    {
        if (pack)
        {
            total += pack->m_state->files.size() + pack->m_state->directories.size();
        }
    }
    index->map.reserve(total);
    for (std::size_t p = 0U; p < index->packs.size(); ++p)
    {
        const auto& pack = index->packs[p];
        if (!pack)
        {
            continue;
        }
        if (p >= kDirIndex || pack->m_state->files.size() >= kDirIndex)
        {
            index->overflow = true;
            break;
        }
        const auto pack_idx = static_cast<std::uint32_t>(p);
        for (const std::string& dir : pack->m_state->directories)
        {
            const IndexState::Index::Entry entry{.pack_index = pack_idx, .file_index = kDirIndex};
            if (const auto it = index->map.find(dir); it != index->map.end())
            {
                if (it->second.file_index != kDirIndex)
                {
                    index->has_file_dir_collision = true;
                }
                it->second = entry;
            }
            else
            {
                index->map.emplace(dir, entry);
            }
        }
        const auto& files = pack->m_state->files;
        for (std::size_t f = 0U; f < files.size(); ++f)
        {
            const IndexState::Index::Entry entry{.pack_index = pack_idx,
                                                 .file_index = static_cast<std::uint32_t>(f)};
            if (const auto it = index->map.find(files[f].path); it != index->map.end())
            {
                if (it->second.file_index == kDirIndex)
                {
                    index->has_file_dir_collision = true;
                }
                it->second = entry;
            }
            else
            {
                index->map.emplace(files[f].path, entry);
            }
        }
    }
    m_index_state->index = std::move(index);
}

void PackSet::Add(std::unique_ptr<const PackArchive> pack)
{
    const std::scoped_lock lock(m_index_state->mutex);
    m_packs.emplace_back(std::move(pack));
    m_index_state->index.reset();
}

const PackArchive* PackSet::Resolve(std::string_view path) const
{
    const NormalizedKey key(path);
    if (!key)
    {
        return nullptr;
    }
    const std::string_view key_view = key.View();
    EnsureIndex();
    std::shared_ptr<const IndexState::Index> snapshot;
    {
        const std::scoped_lock lock(m_index_state->mutex);
        snapshot = m_index_state->index;
    }
    if (!snapshot || snapshot->packs.empty())
    {
        return nullptr;
    }
    if (!snapshot->has_file_dir_collision && !snapshot->overflow)
    {
        const auto it = snapshot->map.find(key_view);
        if (it == snapshot->map.end() || it->second.file_index == kDirIndex)
        {
            return nullptr;
        }
        return snapshot->packs[it->second.pack_index].get();
    }
    for (const auto& pack : snapshot->packs | std::views::reverse)
    {
        if (!pack)
        {
            continue;
        }
        switch (pack->Find(key_view))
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

PackEntry PackSet::Find(std::string_view path) const
{
    const NormalizedKey key(path);
    if (!key)
    {
        return PackEntry::Missing;
    }
    const std::string_view key_view = key.View();
    EnsureIndex();
    std::shared_ptr<const IndexState::Index> snapshot;
    {
        const std::scoped_lock lock(m_index_state->mutex);
        snapshot = m_index_state->index;
    }
    if (!snapshot || snapshot->packs.empty())
    {
        return PackEntry::Missing;
    }
    if (!snapshot->has_file_dir_collision && !snapshot->overflow)
    {
        if (const auto it = snapshot->map.find(key_view); it != snapshot->map.end())
        {
            return it->second.file_index == kDirIndex ? PackEntry::Directory : PackEntry::File;
        }
        for (auto slash = key_view.find('/'); slash != std::string_view::npos;
             slash = key_view.find('/', slash + 1))
        {
            const auto it = snapshot->map.find(key_view.substr(0, slash));
            if (it != snapshot->map.end() && it->second.file_index != kDirIndex)
            {
                return PackEntry::Hidden;
            }
        }
        return PackEntry::Missing;
    }
    for (const auto& pack : snapshot->packs | std::views::reverse)
    {
        if (!pack)
        {
            continue;
        }
        const PackEntry entry = pack->Find(key_view);
        if (entry != PackEntry::Missing)
        {
            return entry;
        }
    }
    return PackEntry::Missing;
}

std::optional<std::uint64_t> PackSet::FileSize(std::string_view path) const
{
    const NormalizedKey key(path);
    if (!key)
    {
        return std::nullopt;
    }
    const std::string_view key_view = key.View();
    EnsureIndex();
    std::shared_ptr<const IndexState::Index> snapshot;
    {
        const std::scoped_lock lock(m_index_state->mutex);
        snapshot = m_index_state->index;
    }
    if (!snapshot || snapshot->packs.empty())
    {
        return std::nullopt;
    }
    if (!snapshot->has_file_dir_collision && !snapshot->overflow)
    {
        const auto it = snapshot->map.find(key_view);
        if (it == snapshot->map.end() || it->second.file_index == kDirIndex)
        {
            return std::nullopt;
        }
        return snapshot->packs[it->second.pack_index]->m_state->files[it->second.file_index].size;
    }
    const PackArchive* pack = Resolve(key_view);
    return pack ? pack->FileSize(key_view) : std::nullopt;
}

std::optional<std::vector<std::byte>> PackSet::ReadAll(std::string_view path,
                                                       std::size_t limit) const
{
    const NormalizedKey key(path);
    if (!key)
    {
        return std::nullopt;
    }
    const std::string_view key_view = key.View();
    EnsureIndex();
    std::shared_ptr<const IndexState::Index> snapshot;
    {
        const std::scoped_lock lock(m_index_state->mutex);
        snapshot = m_index_state->index;
    }
    if (!snapshot || snapshot->packs.empty())
    {
        return std::nullopt;
    }
    if (!snapshot->has_file_dir_collision && !snapshot->overflow)
    {
        const auto it = snapshot->map.find(key_view);
        if (it == snapshot->map.end() || it->second.file_index == kDirIndex)
        {
            return std::nullopt;
        }
        const auto& state = *snapshot->packs[it->second.pack_index]->m_state;
        return state.ReadAllFile(state.files[it->second.file_index], limit);
    }
    const PackArchive* pack = Resolve(key_view);
    return pack ? pack->ReadAll(key_view, limit) : std::nullopt;
}

std::optional<std::size_t> PackSet::Read(std::string_view path, std::uint64_t offset,
                                         std::span<std::byte> out) const
{
    const NormalizedKey key(path);
    if (!key)
    {
        return std::nullopt;
    }
    const std::string_view key_view = key.View();
    EnsureIndex();
    std::shared_ptr<const IndexState::Index> snapshot;
    {
        const std::scoped_lock lock(m_index_state->mutex);
        snapshot = m_index_state->index;
    }
    if (!snapshot || snapshot->packs.empty())
    {
        return std::nullopt;
    }
    if (!snapshot->has_file_dir_collision && !snapshot->overflow)
    {
        const auto it = snapshot->map.find(key_view);
        if (it == snapshot->map.end() || it->second.file_index == kDirIndex)
        {
            return std::nullopt;
        }
        const auto& state = *snapshot->packs[it->second.pack_index]->m_state;
        return state.ReadFile(state.files[it->second.file_index], offset, out);
    }
    const PackArchive* pack = Resolve(key_view);
    return pack ? pack->Read(key_view, offset, out) : std::nullopt;
}

std::vector<std::string> PackSet::Enumerate(std::string_view directory) const
{
    std::string match_prefix;
    if (!directory.empty())
    {
        const auto key = Normalize(directory);
        if (!key)
        {
            return {};
        }
        const PackEntry entry = Find(*key);
        if (entry == PackEntry::File || entry == PackEntry::Hidden)
        {
            return {};
        }
        match_prefix = *key + "/";
    }
    EnsureIndex();
    std::shared_ptr<const IndexState::Index> snapshot;
    {
        const std::scoped_lock lock(m_index_state->mutex);
        snapshot = m_index_state->index;
    }
    if (!snapshot || snapshot->packs.empty())
    {
        return {};
    }
    const bool check_shadow = snapshot->has_file_dir_collision || snapshot->overflow;
    core::memory::StringSet names;
    std::string skip_key;
    for (const auto& pack : snapshot->packs)
    {
        if (!pack)
        {
            continue;
        }
        const auto& files = pack->m_state->files;
        auto it = match_prefix.empty()
                      ? files.begin()
                      : std::ranges::lower_bound(files, match_prefix, {}, &File::path);
        while (it != files.end())
        {
            if (!match_prefix.empty() && !it->path.starts_with(match_prefix))
            {
                break;
            }
            const std::string_view rest = std::string_view(it->path).substr(match_prefix.size());
            const std::size_t slash = rest.find('/');
            const std::string_view child =
                slash == std::string_view::npos ? rest : rest.substr(0U, slash);
            if (!names.contains(child))
            {
                if (!check_shadow || Find(match_prefix + std::string(child)) != PackEntry::Hidden)
                {
                    names.emplace(child);
                }
            }
            if (slash == std::string_view::npos)
            {
                ++it;
            }
            else
            {
                skip_key.assign(match_prefix);
                skip_key.append(child);
                skip_key.push_back('0');
                it =
                    std::ranges::lower_bound(std::next(it), files.end(), skip_key, {}, &File::path);
            }
        }
    }
    std::vector<std::string> out(names.begin(), names.end());
    std::ranges::sort(out);
    return out;
}
} // namespace runtime
