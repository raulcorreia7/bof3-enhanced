#include "engine/assets/pack_archive.h"

#include "engine/assets/asset_source.h"
#include "engine/core/fs/fs.h"
#include "engine/core/memory/string_map.h"
#include "engine/core/text/strings.h"
#include "engine/platform/os/os.h"

#include <algorithm>
#include <ankerl/unordered_dense.h>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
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
#include <system_error>
#include <utility>
#include <vector>
#include <zip.h>
#include <zipconf.h>

namespace runtime
{
namespace
{
constexpr std::uint32_t kDirIndex = std::numeric_limits<std::uint32_t>::max();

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
    if (path.empty() || path.front() == '/' || path.back() == '/')
    {
        return false;
    }
    std::size_t component_start = 0U;
    for (std::size_t i = 0U; i <= path.size(); ++i)
    {
        if (i == path.size() || path[i] == '/')
        {
            const std::size_t len = i - component_start;
            if (len == 0U)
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

    ~State()
    {
        stream.reset();
        if (archive)
        {
            zip_discard(archive);
        }
    }

    [[nodiscard]] bool Index(const PackLimits& limits);
    [[nodiscard]] bool AddFile(zip_uint64_t index, const PackLimits& limits, std::uint64_t& total,
                               core::memory::StringSet& directory_set);
    [[nodiscard]] bool AddPath(std::string_view name, zip_uint64_t index, std::uint64_t size,
                               core::memory::StringSet& directory_set);
    void AddNormalizedPath(std::string path, zip_uint64_t index, std::uint64_t size,
                           core::memory::StringSet& directory_set);
    [[nodiscard]] bool SortAndCheck(core::memory::StringSet& directory_set);

    [[nodiscard]] const File* FindFile(std::string_view path) const
    {
        const auto it = std::ranges::lower_bound(files, path, {}, &File::path);
        return it != files.end() && it->path == path ? &*it : nullptr;
    }

    [[nodiscard]] std::optional<std::vector<std::byte>> ReadAllFile(const File& file,
                                                                    std::size_t limit) const;
    [[nodiscard]] std::optional<std::size_t> ReadFile(const File& file, std::uint64_t offset,
                                                      std::span<std::byte> out) const;

    // Sequential range reads share the inflater while this archive is locked.
    mutable std::unique_ptr<zip_file_t, decltype(&zip_fclose)> stream{nullptr, zip_fclose};
    mutable const File* current = nullptr;
    mutable std::uint64_t position = 0;
    zip_t* archive;
    std::filesystem::path root;
    std::vector<std::string> loose_paths;
    std::vector<File> files;
    std::size_t ordinary_entries = 0;
    std::vector<std::string> directories;
    mutable std::mutex mutex;
};

bool PackArchive::State::Index(const PackLimits& limits)
{
    const auto count = zip_get_num_entries(archive, 0);
    if (count < 0 || std::cmp_greater(count, files.max_size()) ||
        (!limits.separate_sprite_assets && std::cmp_greater(count, limits.max_entries)))
    {
        return false;
    }
    files.reserve(std::min(static_cast<std::size_t>(count), limits.max_entries));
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
    const bool directory = name.ends_with('/');
    auto path = Normalize(directory ? name.substr(0, name.size() - 1U) : name);
    if (!path)
    {
        return false;
    }
    const bool sprite = limits.separate_sprite_assets && path->starts_with(kSpriteExtensionsPrefix);
    if (!sprite && ++ordinary_entries > limits.max_entries)
    {
        return false;
    }
    if (directory)
    {
        return true;
    }
    // Sprite banks may contain entire animation libraries. Their resources are loaded
    // individually, outside the budget for scripts and other conventional pack entries.
    if (sprite)
    {
        if (status.encryption_method != ZIP_EM_NONE ||
            zip_compression_method_supported(status.comp_method, 0) == 0 ||
            status.size > std::vector<std::byte>().max_size() || (status.size && !status.comp_size))
        {
            return false;
        }
    }
    else
    {
        if (!Acceptable(status, limits, total))
        {
            return false;
        }
        total += status.size;
    }
    AddNormalizedPath(std::move(*path), index, status.size, directory_set);
    return true;
}

void PackArchive::State::AddNormalizedPath(std::string path, zip_uint64_t index, std::uint64_t size,
                                           core::memory::StringSet& directory_set)
{
    for (auto slash = path.find('/'); slash != std::string::npos; slash = path.find('/', slash + 1))
    {
        const std::string_view dir(path.data(), slash);
        if (!directory_set.contains(dir))
        {
            directory_set.emplace(dir);
        }
    }
    files.push_back({.path = std::move(path), .index = index, .size = size});
}

bool PackArchive::State::AddPath(std::string_view name, zip_uint64_t index, std::uint64_t size,
                                 core::memory::StringSet& directory_set)
{
    auto path = Normalize(name);
    if (!path)
    {
        return false;
    }
    AddNormalizedPath(std::move(*path), index, size, directory_set);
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
    std::error_code ec;
    if (!std::filesystem::is_regular_file(core::os::LinkStatus(path, ec)))
    {
        return nullptr;
    }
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
        if (source)
        {
            zip_source_free(source);
        }
        return nullptr;
    }
    auto state = std::make_unique<State>(archive);
    if (!state->Index(limits))
    {
        return nullptr;
    }
    return std::unique_ptr<const PackArchive>(new PackArchive(std::move(state)));
}

std::unique_ptr<const PackArchive> PackArchive::OpenDirectory(const std::filesystem::path& root)
{
    std::error_code ec;
    if (!std::filesystem::is_directory(core::os::LinkStatus(root, ec)))
    {
        return nullptr;
    }
    auto state = std::make_unique<State>(nullptr);
    state->root = root;
    core::memory::StringSet dirs;
    for (std::filesystem::recursive_directory_iterator it(root, ec), end; !ec && it != end;
         it.increment(ec))
    {
        const auto status = core::os::LinkStatus(it->path(), ec);
        if (ec)
        {
            return nullptr;
        }
        if (!std::filesystem::is_regular_file(status))
        {
            continue;
        }
        auto name = it->path().lexically_relative(root).generic_string();
        const auto size = it->file_size(ec);
        if (ec || !core::fs::IsSafeRelativePath(name) ||
            !state->AddPath(name, state->loose_paths.size(), size, dirs))
        {
            return nullptr;
        }
        state->loose_paths.push_back(std::move(name));
    }
    if (ec || !state->SortAndCheck(dirs))
    {
        return nullptr;
    }
    return std::unique_ptr<const PackArchive>(new PackArchive(std::move(state)));
}

bool PackArchive::IsDirectory() const noexcept
{
    return m_state->archive == nullptr;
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
    const NormalizedKey key(path);
    if (!key)
    {
        return PackEntry::Missing;
    }
    const std::string_view key_view = key.View();
    if (m_state->FindFile(key_view))
    {
        return PackEntry::File;
    }
    if (std::ranges::binary_search(m_state->directories, key_view))
    {
        return PackEntry::Directory;
    }
    for (auto slash = key_view.find('/'); slash != std::string_view::npos;
         slash = key_view.find('/', slash + 1))
    {
        if (m_state->FindFile(key_view.substr(0, slash)))
        {
            return PackEntry::Hidden;
        }
    }
    return PackEntry::Missing;
}

std::optional<std::uint64_t> PackArchive::FileSize(std::string_view path) const
{
    const NormalizedKey key(path);
    const File* file = key ? m_state->FindFile(key.View()) : nullptr;
    return file ? std::optional(file->size) : std::nullopt;
}

std::optional<std::vector<std::byte>> PackArchive::State::ReadAllFile(const File& file,
                                                                      std::size_t limit) const
{
    std::vector<std::byte> bytes;
    if (file.size > limit || file.size > bytes.max_size())
    {
        return std::nullopt;
    }
    // Grow on successful reads. An untrusted directory size alone cannot commit the allocation.
    constexpr std::size_t kChunk = 1024UZ * 1024UZ;
    const auto size = static_cast<std::size_t>(file.size);
    while (bytes.size() < size)
    {
        const auto offset = bytes.size();
        const auto count = std::min(kChunk, size - offset);
        bytes.resize(offset + count);
        if (ReadFile(file, offset, std::span(bytes).subspan(offset, count)) != count)
        {
            return std::nullopt;
        }
    }
    return bytes;
}

std::optional<std::size_t> PackArchive::State::ReadFile(const File& file, std::uint64_t offset,
                                                        std::span<std::byte> out) const
{
    if (offset > file.size)
    {
        return std::nullopt;
    }
    const auto count =
        static_cast<std::size_t>(std::min<std::uint64_t>(out.size(), file.size - offset));
    if (!archive)
    {
        const auto path =
            AssetSource::ResolveLooseFile(root, loose_paths[static_cast<std::size_t>(file.index)]);
        if (!path || !std::in_range<std::int64_t>(offset))
        {
            return std::nullopt;
        }
        auto input = core::fs::OpenFile(*path, "rb");
        if (!input || !core::fs::SeekFile(input.get(), static_cast<std::int64_t>(offset)) ||
            (count && std::fread(out.data(), 1, count, input.get()) != count))
        {
            return std::nullopt;
        }
        return count;
    }
    const std::scoped_lock lock(mutex);
    if (!stream || current != &file || offset < position)
    {
        stream.reset(zip_fopen_index(archive, file.index, 0));
        if (!stream)
        {
            return std::nullopt;
        }
        current = &file;
        position = 0;
    }
    if (offset != position && std::in_range<zip_int64_t>(offset) &&
        zip_file_is_seekable(stream.get()) == 1)
    {
        if (zip_fseek(stream.get(), static_cast<zip_int64_t>(offset), SEEK_SET) != 0)
        {
            stream.reset();
            return std::nullopt;
        }
        position = offset;
    }
    if (position < offset)
    {
        constexpr std::size_t kSkipChunk = 16UZ * 1024;
        std::array<std::byte, kSkipChunk> skip;
        while (position < offset)
        {
            const auto got = zip_fread(stream.get(), skip.data(),
                                       std::min<std::uint64_t>(offset - position, kSkipChunk));
            if (got <= 0)
            {
                stream.reset();
                return std::nullopt;
            }
            position += static_cast<std::uint64_t>(got);
        }
    }
    const auto end = offset + count;
    while (position < end)
    {
        const auto dest = out.subspan(static_cast<std::size_t>(position - offset));
        const auto remaining = end - position;
        const auto got =
            zip_fread(stream.get(), dest.data(), std::min<std::uint64_t>(remaining, dest.size()));
        if (got <= 0)
        {
            stream.reset();
            return std::nullopt;
        }
        position += static_cast<std::uint64_t>(got);
    }
    if (end == file.size)
    {
        std::byte extra{};
        const auto eof = zip_fread(stream.get(), &extra, 1);
        stream.reset();
        if (eof != 0)
        {
            return std::nullopt;
        }
    }
    return count;
}

std::optional<std::vector<std::byte>> PackArchive::ReadAll(std::string_view path,
                                                           std::size_t limit) const
{
    const NormalizedKey key(path);
    const File* file = key ? m_state->FindFile(key.View()) : nullptr;
    return file ? m_state->ReadAllFile(*file, limit) : std::nullopt;
}

std::optional<std::size_t> PackArchive::Read(std::string_view path, std::uint64_t offset,
                                             std::span<std::byte> out) const
{
    const NormalizedKey key(path);
    const File* file = key ? m_state->FindFile(key.View()) : nullptr;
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
    index->packs.reserve(m_packs.size());
    for (const auto& pack : m_packs)
    {
        index->packs.push_back(pack);
    }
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

namespace
{
template <typename IndexT>
[[nodiscard]] std::optional<typename IndexT::Entry>
LookupFastPathFile(const IndexT& snapshot, std::string_view key_view) noexcept
{
    const auto it = snapshot.map.find(key_view);
    if (it == snapshot.map.end() || it->second.file_index == kDirIndex)
    {
        return std::nullopt;
    }
    return it->second;
}

template <typename IndexStateT, typename EnsureFn>
[[nodiscard]] auto SnapshotNonEmptyIndex(IndexStateT& index_state, EnsureFn&& ensure_index)
{
    ensure_index();
    std::shared_ptr<const typename IndexStateT::Index> snapshot;
    {
        const std::scoped_lock lock(index_state.mutex);
        snapshot = index_state.index;
    }
    if (!snapshot || snapshot->packs.empty())
    {
        snapshot.reset();
    }
    return snapshot;
}
} // namespace

const PackArchive* PackSet::Resolve(std::string_view path) const
{
    const NormalizedKey key(path);
    if (!key)
    {
        return nullptr;
    }
    const std::string_view key_view = key.View();
    const auto snapshot = SnapshotNonEmptyIndex(*m_index_state, [this] { EnsureIndex(); });
    if (!snapshot)
    {
        return nullptr;
    }
    if (!snapshot->has_file_dir_collision && !snapshot->overflow)
    {
        const auto entry = LookupFastPathFile(*snapshot, key_view);
        return entry ? snapshot->packs[entry->pack_index].get() : nullptr;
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
    const auto snapshot = SnapshotNonEmptyIndex(*m_index_state, [this] { EnsureIndex(); });
    if (!snapshot)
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

template <typename FastFn, typename SlowFn>
auto PackSet::WithResolvedFile(std::string_view path, FastFn&& fast_fn, SlowFn&& slow_fn) const
{
    using Result = decltype(slow_fn(*std::declval<const PackArchive*>(), std::string_view{}));
    const NormalizedKey key(path);
    if (!key)
    {
        return Result{};
    }
    const std::string_view key_view = key.View();
    const auto snapshot = SnapshotNonEmptyIndex(*m_index_state, [this] { EnsureIndex(); });
    if (!snapshot)
    {
        return Result{};
    }
    if (!snapshot->has_file_dir_collision && !snapshot->overflow)
    {
        const auto entry = LookupFastPathFile(*snapshot, key_view);
        if (!entry)
        {
            return Result{};
        }
        const auto& state = *snapshot->packs[entry->pack_index]->m_state;
        return Result(fast_fn(state, state.files[entry->file_index]));
    }
    const PackArchive* pack = Resolve(key_view);
    return pack ? slow_fn(*pack, key_view) : Result{};
}

std::optional<std::uint64_t> PackSet::FileSize(std::string_view path) const
{
    return WithResolvedFile(
        path, [](const PackArchive::State& /*state*/, const auto& file) { return file.size; },
        [](const PackArchive& pack, std::string_view key) { return pack.FileSize(key); });
}

std::optional<std::vector<std::byte>> PackSet::ReadAll(std::string_view path,
                                                       std::size_t limit) const
{
    return WithResolvedFile(
        path, [limit](const PackArchive::State& state, const auto& file)
        { return state.ReadAllFile(file, limit); },
        [limit](const PackArchive& pack, std::string_view key)
        { return pack.ReadAll(key, limit); });
}

std::optional<std::size_t> PackSet::Read(std::string_view path, std::uint64_t offset,
                                         std::span<std::byte> out) const
{
    return WithResolvedFile(
        path, [offset, out](const PackArchive::State& state, const auto& file)
        { return state.ReadFile(file, offset, out); },
        [offset, out](const PackArchive& pack, std::string_view key)
        { return pack.Read(key, offset, out); });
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
