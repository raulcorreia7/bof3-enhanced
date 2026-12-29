#include "engine/assets/http_vfs_backend.h"

#include "engine/assets/asset_cache.h"
#include "engine/core/json/json.h"
#include "engine/core/log/log.h"
#include "engine/core/memory/string_map.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <optional>
#include <set>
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
          m_cache({.max_bytes = kHttpVfsCacheBytes, .max_entries = kHttpVfsCacheEntries})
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
        return m_entries.emplace(*normalized, Entry{*size->AsU64(), etag}).second;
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
        const auto size = FileSize(path);
        if (!size || *size > kMaxHttpVfsFileBytes || (max_bytes && *size > max_bytes))
        {
            return std::nullopt;
        }
        std::vector<std::uint8_t> data(static_cast<std::size_t>(*size));
        if (!ReadAt(path, 0, data))
        {
            return std::nullopt;
        }
        return data;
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
        if (const auto full = m_cache.Get(path))
        {
            std::memcpy(out.data(), full->data() + offset, count);
            return count;
        }
        const bool whole = count == entry.size;
        auto key = whole ? std::string(path) : std::format("{}:{}:{}", path, offset, count);
        if (!whole)
        {
            if (const auto cached = m_cache.Get(key))
            {
                std::memcpy(out.data(), cached->data(), count);
                return count;
            }
        }
        platform::net::StreamRequest request{.max_bytes = count, .if_match = entry.etag};
        if (!whole)
        {
            request.offset = offset;
        }
        const auto response =
            m_transport.GetStream(m_prefix + platform::net::EncodePath(path), request);
        const bool valid = whole ? response.status == 200 && response.body.size() == count &&
                                       response.error.empty()
                                 : response.MatchesRange(offset, count, entry.size);
        if (!valid || (!entry.etag.empty() && response.etag != entry.etag))
        {
            core::Log::Warn("vfs", "Cannot read {} (HTTP {} {})", path, response.status,
                            response.error);
            return std::nullopt;
        }
        std::memcpy(out.data(), response.body.data(), count);
        if (count <= kHttpVfsCacheBytes)
        {
            const auto bytes = out.first(count);
            m_cache.Put(std::move(key), {bytes.begin(), bytes.end()});
        }
        return count;
    }

    std::vector<std::string> Enumerate(std::string_view directory) const override
    {
        const std::string prefix = directory.empty() ? "" : std::format("{}/", directory);
        std::set<std::string> children;
        for (const auto& [name, entry] : m_entries)
        {
            if (name.starts_with(prefix))
            {
                const auto tail = std::string_view(name).substr(prefix.size());
                children.emplace(tail.substr(0, tail.find('/')));
            }
        }
        return {children.begin(), children.end()};
    }

    std::optional<std::vector<std::uint8_t>> FindEmiOverride(std::string_view archive,
                                                             std::size_t entry,
                                                             std::size_t max_bytes) const override
    {
        const auto path = AssetSource::EmiOverridePath(archive, entry);
        return path ? ReadAll(*path, max_bytes) : std::nullopt;
    }

private:
    std::string m_prefix;
    const platform::net::ITransport& m_transport;
    core::memory::StringMap<Entry> m_entries;
    mutable BoundedByteLruCache m_cache;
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
    const auto response = transport.GetStream(std::format("{}/api/v1/vfs/index", root),
                                              {.max_bytes = kMaxIndexBytes});
    if (response.status != 200 || !response.error.empty())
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
    return backend;
}
}
