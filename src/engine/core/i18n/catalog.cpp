#include "engine/core/i18n/catalog.h"

#include "engine/core/fs/fs.h"
#include "engine/core/i18n/nfc.h"
#include "engine/core/log/log.h"
#include "engine/core/math/hash.h"
#include "engine/core/text/utf8.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace core::i18n
{
namespace
{

void HashBytes(std::uint64_t& hash, std::string_view bytes) noexcept
{
    hash = core::hash::Fnv1a64Update(hash, bytes);
}

void HashU64(std::uint64_t& hash, std::uint64_t value) noexcept
{
    hash = core::hash::Fnv1a64UpdateLe64(hash, value);
}

void HashFileStat(std::uint64_t& hash, const std::filesystem::path& path)
{
    HashBytes(hash, path.filename().generic_string());
    std::error_code ec;
    const auto status = std::filesystem::status(path, ec);
    if (ec || status.type() == std::filesystem::file_type::not_found ||
        !std::filesystem::is_regular_file(status))
    {
        HashU64(hash, 0U);
        return;
    }
    HashU64(hash, 1U);
    HashU64(hash, static_cast<std::uint64_t>(std::filesystem::file_size(path, ec)));
    const auto mtime = std::filesystem::last_write_time(path, ec);
    HashU64(hash, static_cast<std::uint64_t>(mtime.time_since_epoch().count()));
}

std::string JoinTableKey(std::string_view prefix, std::string_view key)
{
    if (prefix.empty())
    {
        return std::string(key);
    }
    std::string full_key;
    full_key.reserve(prefix.size() + 1U + key.size());
    full_key.append(prefix);
    full_key.push_back('.');
    full_key.append(key);
    return full_key;
}

bool FlattenTable(const toml::table& table, std::string_view prefix, std::size_t depth,
                  StringMap& out);

bool InsertTableEntry(std::string full_key, const toml::node& value, std::size_t depth,
                      StringMap& out)
{
    if (const auto* nested = value.as_table())
    {
        return FlattenTable(*nested, full_key, depth + 1U, out);
    }
    const auto* translated = value.as_string();
    if (translated == nullptr || !ValidEntry(full_key, translated->get()))
    {
        return false;
    }
    return out.try_emplace(std::move(full_key), NormalizeNfc(translated->get())).second;
}

bool FlattenTable(const toml::table& table, std::string_view prefix, std::size_t depth,
                  StringMap& out)
{
    if (depth > kMaxTableDepth)
    {
        return false;
    }
    for (const auto& [key, value] : table)
    {
        if (!InsertTableEntry(JoinTableKey(prefix, key.str()), value, depth, out))
        {
            return false;
        }
    }
    return true;
}

bool HasValidSchemaVersion(const toml::table& parsed) noexcept
{
    return parsed["version"].value_exact<std::int64_t>() == kCatalogSchemaVersion ||
           parsed["schema"].value_exact<std::int64_t>() == kCatalogSchemaVersion ||
           parsed["schema_version"].value_exact<std::int64_t>() == kCatalogSchemaVersion;
}

bool IsMetadataKey(std::string_view key) noexcept
{
    return key == "version" || key == "schema" || key == "schema_version" || key == "locale" ||
           key == "fallback";
}

bool ParseCatalogRoot(const toml::table& parsed, StringMap& out)
{
    bool found_any_table = false;
    if (const auto* strings = parsed["strings"].as_table())
    {
        found_any_table = true;
        if (!FlattenTable(*strings, {}, 0U, out))
        {
            return false;
        }
    }
    else if (parsed.get("strings") != nullptr)
    {
        return false;
    }

    for (const auto& [key, node] : parsed)
    {
        const std::string_view name = key.str();
        if (name == "strings" || IsMetadataKey(name))
        {
            continue;
        }
        const auto* subtable = node.as_table();
        if (subtable == nullptr || !ValidKey(name) || !FlattenTable(*subtable, name, 0U, out))
        {
            return false;
        }
        found_any_table = true;
    }
    return found_any_table;
}

} // namespace

bool IsUnicodeScalar(std::uint32_t cp) noexcept
{
    constexpr auto kLastScalar = 0x10FFFFU;
    constexpr auto kFirstSurrogate = 0xD800U;
    constexpr auto kLastSurrogate = 0xDFFFU;
    return cp <= kLastScalar && (cp < kFirstSurrogate || cp > kLastSurrogate);
}

bool ValidKey(std::string_view id) noexcept
{
    return !id.empty() && id.size() <= kMaxIdentifierBytes &&
           std::ranges::all_of(id,
                               [](char c) noexcept
                               {
                                   return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                                          c == '.' || c == '_' || c == '-';
                               });
}

bool ValidValue(std::string_view text) noexcept
{
    if (text.empty() || text.size() > kMaxTranslationBytes)
    {
        return false;
    }
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        const std::size_t start = pos;
        const char32_t cp = core::string::NextUTF8Codepoint(text, pos);
        constexpr auto kDelete = 0x7FU;
        constexpr auto kLastControl = 0x9FU;
        if (!IsUnicodeScalar(static_cast<std::uint32_t>(cp)) || cp < U' ' ||
            (cp >= kDelete && cp <= kLastControl) ||
            (cp == core::string::kReplacementCodepoint && pos - start == 1U))
        {
            return false;
        }
    }
    return true;
}

bool ValidEntry(std::string_view id, std::string_view value) noexcept
{
    return ValidKey(id) && ValidValue(value);
}

std::optional<std::string> ReadBoundedTextFile(const std::filesystem::path& path, std::size_t limit)
{
    std::error_code err;
    const auto status = std::filesystem::status(path, err);
    if (status.type() == std::filesystem::file_type::not_found)
    {
        return std::nullopt;
    }
    const auto file_size = std::filesystem::file_size(path, err);
    if (err || !std::filesystem::is_regular_file(status) || file_size > limit)
    {
        core::Log::Warn("localization", "Cannot read {} as a bounded regular file", path.string());
        return std::nullopt;
    }
    const auto file = core::fs::OpenFile(path, "rb");
    if (!file)
    {
        core::Log::Warn("localization", "Cannot open {}", path.string());
        return std::nullopt;
    }
    std::string data(std::min<std::size_t>(static_cast<std::size_t>(file_size), limit) + 1U, '\0');
    const auto bytes = std::fread(data.data(), 1U, data.size(), file.get());
    if (bytes > limit || std::ferror(file.get()) != 0)
    {
        core::Log::Warn("localization", "Cannot read {} within the size limit", path.string());
        return std::nullopt;
    }
    data.resize(bytes);
    return data;
}

std::vector<std::uint8_t> ReadBoundedBinaryFile(const std::filesystem::path& path,
                                                std::size_t limit)
{
    std::error_code ec;
    const auto status = std::filesystem::status(path, ec);
    if (ec || !std::filesystem::is_regular_file(status))
    {
        return {};
    }
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size == 0U || size > limit)
    {
        return {};
    }
    auto bytes = core::fs::ReadFileBytes(path);
    if (!bytes || bytes->empty() || bytes->size() > limit)
    {
        return {};
    }
    return std::move(*bytes);
}

std::vector<std::filesystem::path> SortedTomlFiles(const std::filesystem::path& directory,
                                                   std::error_code& error)
{
    constexpr int kMaxSubdirDepth = 4;
    std::vector<std::filesystem::path> files;
    if (directory.empty() || !core::fs::Exists(directory))
    {
        return files;
    }
    const std::filesystem::recursive_directory_iterator end;
    for (std::filesystem::recursive_directory_iterator it(directory, error); !error && it != end;
         it.increment(error))
    {
        if (it.depth() > kMaxSubdirDepth)
        {
            it.disable_recursion_pending();
            continue;
        }
        const auto& path = it->path();
        if (it->is_directory(error) || path.extension() != ".toml")
        {
            continue;
        }
        if (files.size() >= kMaxTables ||
            !std::filesystem::is_regular_file(it->symlink_status(error)) || error)
        {
            files.clear();
            return files;
        }
        files.push_back(path);
    }
    std::ranges::sort(files);
    return files;
}

std::uint64_t ComputeTableDirFingerprint(const std::filesystem::path& directory)
{
    std::uint64_t hash = core::hash::kFnv1a64OffsetBasis;
    std::error_code ec;
    const auto files = SortedTomlFiles(directory, ec);
    HashU64(hash, static_cast<std::uint64_t>(files.size()));
    for (const auto& path : files)
    {
        HashFileStat(hash, path);
    }
    return hash;
}

bool StringTable::ParseToml(std::string_view data)
{
    if (data.size() > kMaxCatalogBytes)
    {
        return false;
    }
    const auto parsed = toml::parse(data);
    if (!parsed || !HasValidSchemaVersion(parsed))
    {
        return false;
    }
    StringMap strings;
    if (!ParseCatalogRoot(parsed, strings))
    {
        return false;
    }
    m_entries = std::move(strings);
    return true;
}

bool StringTable::MergeToml(std::string_view data, std::size_t& remaining_bytes,
                            bool allow_override)
{
    if (data.size() > remaining_bytes || data.size() > kMaxCatalogBytes)
    {
        return false;
    }
    StringTable parsed;
    if (!parsed.ParseToml(data))
    {
        return false;
    }
    remaining_bytes -= data.size();
    for (auto& [key, value] : parsed.m_entries)
    {
        auto [it, inserted] = m_entries.try_emplace(key, std::move(value));
        if (!inserted)
        {
            if (!allow_override)
            {
                return false;
            }
            it->second = std::move(value);
        }
    }
    return true;
}

bool StringTable::MergeExtraTables(std::span<const std::string> extra_tables,
                                   std::size_t& remaining_bytes)
{
    for (const std::string& table_text : extra_tables)
    {
        if (!MergeToml(table_text, remaining_bytes, false))
        {
            return false;
        }
    }
    return true;
}

bool StringTable::MergeTableFile(const std::filesystem::path& path, std::size_t& remaining_bytes,
                                 bool allow_override)
{
    const auto data = ReadBoundedTextFile(path, std::min(remaining_bytes, kMaxCatalogBytes));
    if (!data)
    {
        return false;
    }
    return MergeToml(*data, remaining_bytes, allow_override);
}

bool StringTable::LoadDirectoryTables(const std::filesystem::path& directory)
{
    if (directory.empty())
    {
        return true;
    }
    std::error_code error;
    const auto files = SortedTomlFiles(directory, error);
    if (error)
    {
        return false;
    }
    std::size_t remaining = kMaxTotalTableBytes;
    for (const auto& path : files)
    {
        if (!MergeTableFile(path, remaining, false))
        {
            return false;
        }
    }
    return true;
}

void StringTable::AssignEntries(CatalogEntries entries)
{
    m_entries.clear();
    for (auto& [key, value] : entries)
    {
        m_entries.insert_or_assign(std::move(key), std::move(value));
    }
}

void StringTable::InsertOrAssign(std::string key, std::string value)
{
    m_entries.insert_or_assign(std::move(key), std::move(value));
}

std::optional<std::string_view> StringTable::TryFind(std::string_view id) const noexcept
{
    const auto found = m_entries.find(id);
    if (found == m_entries.end())
    {
        return std::nullopt;
    }
    return std::string_view{found->second};
}

bool StringTable::ContainsPrefix(std::string_view prefix) const noexcept
{
    const auto first = m_entries.lower_bound(prefix);
    return first != m_entries.end() && first->first.starts_with(prefix);
}

} // namespace core::i18n
