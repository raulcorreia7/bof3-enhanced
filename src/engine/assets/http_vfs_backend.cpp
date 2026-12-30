#include "engine/assets/http_vfs_backend.h"

#include "engine/assets/lru_cache.h"
#include "engine/core/json/json.h"
#include "engine/core/log/log.h"
#include "engine/core/memory/string_map.h"

#include <algorithm>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <mutex>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{
constexpr std::uint64_t kMaxHttpVfsFileBytes = 64ULL * 1024ULL * 1024ULL;
constexpr std::size_t kHttpVfsCacheBytes = 32UZ * 1024UZ * 1024UZ;
constexpr std::size_t kHttpVfsCacheEntries = 256UZ;

struct Entry
{
    std::uint64_t size;
    std::string etag;
};

class HttpVfsBackend final : public IAssetSource
{
public:
    HttpVfsBackend(std::string_view root, const platform::net::ITransport& transport)
        : m_prefix(std::format("{}/api/v1/vfs/", root)), m_transport(transport),
          m_cache(kHttpVfsCacheBytes, kHttpVfsCacheEntries)
    {
    }

    bool Add(const core::json::Value& item)
    {
        const auto* path = item.Find("path");
        const auto* size = item.Find("size");
        const auto* tag = item.Find("etag");
        if (!path || !path->AsString() || !size || !size->AsU64() || (tag && !tag->AsString()))
        {
            return false;
        }
        const auto name = *path->AsString();
        const auto normalized = AssetSource::NormalizePath(name);
        const auto etag = tag ? platform::net::QuoteETag(*tag->AsString()) : std::string{};
        if (!normalized || *normalized != name || name.find_first_of("%?#") != name.npos ||
            (tag && !platform::net::IsStrongETag(etag)))
        {
            return false;
        }
        if (!m_entries.emplace(*normalized, Entry{*size->AsU64(), etag}).second)
        {
            return false;
        }
        std::string_view child = name;
        while (true)
        {
            const auto slash = child.rfind('/');
            const auto parent = slash == child.npos ? std::string_view{} : child.substr(0, slash);
            auto [dir, added] = m_children.try_emplace(std::string(parent));
            dir->second.emplace_back(slash == child.npos ? child : child.substr(slash + 1U));
            if (!added || parent.empty())
            {
                return true;
            }
            child = parent;
        }
    }

    void FinishIndex()
    {
        for (auto& [path, names] : m_children)
        {
            std::ranges::sort(names);
            names.erase(std::unique(names.begin(), names.end()), names.end());
        }
    }

    bool Exists(std::string_view path) const override { return FileSize(path).has_value(); }

    std::optional<std::uint64_t> FileSize(std::string_view path) const override
    {
        const auto it = m_entries.find(path);
        if (it == m_entries.end())
        {
            return std::nullopt;
        }
        return it->second.size;
    }

    std::optional<std::vector<std::uint8_t>> ReadAll(std::string_view path,
                                                     std::size_t max_bytes) const override
    {
        const auto it = m_entries.find(path);
        if (it == m_entries.end() || it->second.size > kMaxHttpVfsFileBytes ||
            (max_bytes && it->second.size > max_bytes))
        {
            return std::nullopt;
        }
        const auto count = static_cast<std::size_t>(it->second.size);
        if (!count)
        {
            return std::vector<std::uint8_t>{};
        }
        const auto bytes = Load(path, it->second, 0, count);
        if (!bytes)
        {
            return std::nullopt;
        }
        const auto* data = reinterpret_cast<const std::uint8_t*>(bytes->data());
        return std::vector<std::uint8_t>(data, data + count);
    }

    std::optional<std::size_t> ReadAt(std::string_view path, std::uint64_t offset,
                                      std::span<std::uint8_t> out) const override
    {
        const auto it = m_entries.find(path);
        if (it == m_entries.end() || offset > it->second.size)
        {
            return std::nullopt;
        }
        const auto& entry = it->second;
        const auto count =
            static_cast<std::size_t>(std::min<std::uint64_t>(out.size(), entry.size - offset));
        if (count == 0)
        {
            return 0U;
        }
        if (count > kMaxHttpVfsFileBytes)
        {
            return std::nullopt;
        }
        const auto bytes = Load(path, entry, offset, count);
        if (!bytes)
        {
            return std::nullopt;
        }
        const auto begin = bytes->size() == entry.size ? offset : 0U;
        std::memcpy(out.data(), bytes->data() + begin, count);
        return count;
    }

    std::vector<std::string> Enumerate(std::string_view directory) const override
    {
        const auto it = m_children.find(directory);
        return it == m_children.end() ? std::vector<std::string>{} : it->second;
    }

    std::optional<std::vector<std::uint8_t>> FindEmiOverride(std::string_view archive,
                                                             std::size_t entry,
                                                             std::size_t max_bytes) const override
    {
        const auto path = AssetSource::EmiOverridePath(archive, entry);
        return path ? ReadAll(*path, max_bytes) : std::nullopt;
    }

private:
    using Bytes = std::vector<std::byte>;
    using Cache = BoundedLruCache<Bytes, decltype([](const Bytes& bytes) { return bytes.size(); })>;

    struct LoadState
    {
        std::condition_variable changed;
        Cache::ValuePtr data;
        bool done = false;
    };

    Cache::ValuePtr Load(std::string_view path, const Entry& entry, std::uint64_t offset,
                         std::size_t count) const
    {
        if (auto full = m_cache.Get(path))
        {
            return full;
        }
        const bool whole = count == entry.size;
        auto key = whole ? std::string(path) : std::format("{}:{}:{}", path, offset, count);
        std::unique_lock lock(m_mutex);
        if (const auto found = m_loading.find(key); found != m_loading.end())
        {
            const auto state = found->second;
            state->changed.wait(lock, [&] { return state->done; });
            return state->data;
        }
        if (auto cached = m_cache.Get(key))
        {
            return cached;
        }
        auto state = std::make_shared<LoadState>();
        m_loading.emplace(key, state);
        lock.unlock();
        platform::net::StreamRequest request{
            .max_bytes = count, .if_match = entry.etag, .accept_encoding = whole};
        if (!whole)
        {
            request.offset = offset;
        }
        auto response = m_transport.GetStream(m_prefix + platform::net::EncodePath(path), request);
        const bool valid = whole ? response.status == 200 && response.body.size() == count &&
                                       response.error.empty()
                                 : response.MatchesRange(offset, count, entry.size);
        if (valid && (entry.etag.empty() || response.etag == entry.etag))
        {
            state->data = m_cache.Put(key, std::move(response.body));
        }
        else
        {
            core::Log::Warn("vfs", "Cannot read {} (HTTP {} {})", path, response.status,
                            response.error);
        }
        lock.lock();
        m_loading.erase(key);
        state->done = true;
        state->changed.notify_all();
        return state->data;
    }

    std::string m_prefix;
    const platform::net::ITransport& m_transport;
    core::memory::StringMap<Entry> m_entries;
    core::memory::StringMap<std::vector<std::string>> m_children;
    mutable Cache m_cache;
    mutable std::mutex m_mutex;
    mutable core::memory::StringMap<std::shared_ptr<LoadState>> m_loading;
};
}

std::expected<std::unique_ptr<IAssetSource>, std::string>
OpenHttpVfsBackend(std::string_view root, const platform::net::ITransport& transport)
{
    while (root.ends_with('/'))
    {
        root.remove_suffix(1);
    }
    constexpr std::size_t kMaxIndexBytes = 4UZ * 1024UZ * 1024UZ;
    const auto response =
        transport.GetStream(std::format("{}/api/v1/vfs/index", root),
                            {.max_bytes = kMaxIndexBytes, .accept_encoding = true});
    if (response.status != 200 || !response.error.empty() || response.body.size() > kMaxIndexBytes)
    {
        return std::unexpected(
            std::format("vfs/index HTTP {} {}", response.status, response.error));
    }
    const auto index = core::json::Parse(response.Text());
    const auto* entries = index ? index->Find("entries") : nullptr;
    if (!entries && index)
    {
        entries = index->Find("files");
    }
    if (!entries || !entries->AsArray())
    {
        return std::unexpected("Invalid HTTP asset index");
    }
    auto backend = std::make_unique<HttpVfsBackend>(root, transport);
    for (const auto& item : *entries->AsArray())
    {
        if (!backend->Add(item))
        {
            return std::unexpected("Unsafe, duplicate or invalid HTTP asset index entry");
        }
    }
    backend->FinishIndex();
    return backend;
}
}
