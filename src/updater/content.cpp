#include "updater/content.h"

#include "base/fs/fs.h"
#include "base/math/sha256.h"
#include "base/os/os.h"
#include "base/text/strings.h"
#include "updater/content_internal.h"
#include "updater/update.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <optional>
#include <ranges>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace runtime
{
namespace
{
constexpr std::size_t kContentMaxPathChars = 512U;
constexpr std::size_t kMaxManifestEntries = 256U;
constexpr std::size_t kMaxIDChars = 64U;
constexpr std::size_t kMaxRevisionChars = 128U;
constexpr std::size_t kMaxStateBytes = 16UZ * 1024UZ * 1024UZ;
constexpr std::size_t kMaxStateFiles = 65536U;
constexpr unsigned char kContentMinPrintableAscii = static_cast<unsigned char>(' ');

bool ValidRelativePart(std::string_view part) noexcept
{
    if (part.empty() || part == "." || part == ".." || part.back() == '.' || part.back() == ' ')
    {
        return false;
    }
    return std::ranges::all_of(part,
                               [](char ch) noexcept
                               {
                                   const auto uch = static_cast<unsigned char>(ch);
                                   return uch >= kContentMinPrintableAscii && ch != '<' &&
                                          ch != '>' && ch != '"' && ch != '|' && ch != '?' &&
                                          ch != '*';
                               });
}
} // namespace

namespace detail
{
bool HashFile(const std::filesystem::path& path, std::uint64_t& size_out, std::string& hash_out)
{
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(path, ec);
    if (ec || !std::filesystem::is_regular_file(status))
    {
        return false;
    }
    const std::uintmax_t raw_size = std::filesystem::file_size(path, ec);
    if (ec || raw_size > static_cast<std::uintmax_t>(kMaxContentDownloadBytes))
    {
        return false;
    }
    size_out = static_cast<std::uint64_t>(raw_size);
    if (size_out == 0U)
    {
        hash_out = core::Sha256::Hex(std::string_view{});
        return !hash_out.empty();
    }
    core::MappedFile mapped = core::MappedFile::Open(path, true);
    if (!mapped.IsOpen() || mapped.Size() != size_out)
    {
        return false;
    }
    const std::span<const std::uint8_t> view(reinterpret_cast<const std::uint8_t*>(mapped.Data()),
                                             mapped.Size());
    hash_out = core::Sha256::Hex(view);
    return !hash_out.empty();
}

bool SafeRelativePath(std::string_view path) noexcept
{
    if (path.empty() || path.size() > kContentMaxPathChars || path.front() == '/' ||
        path.find('\\') != std::string_view::npos || path.find(':') != std::string_view::npos ||
        path.find('\0') != std::string_view::npos)
    {
        return false;
    }
    std::size_t start = 0U;
    while (start <= path.size())
    {
        const std::size_t slash = path.find('/', start);
        const std::string_view part = path.substr(
            start, slash == std::string_view::npos ? path.size() - start : slash - start);
        if (!ValidRelativePart(part))
        {
            return false;
        }
        if (slash == std::string_view::npos)
        {
            break;
        }
        start = slash + 1U;
    }
    return true;
}

bool IsProtectedContentPath(std::string_view path) noexcept
{
    const std::string lower = core::LowerAscii(path);
    const std::size_t slash = lower.find('/');
    const std::string_view first = std::string_view(lower).substr(0U, slash);
    constexpr std::array<std::string_view, 4> kContentProtectedDirs = {"saves", "states", "crashes",
                                                                       "mod-storage"};
    if (std::ranges::find(kContentProtectedDirs, first) != kContentProtectedDirs.end())
    {
        return true;
    }
    constexpr std::array<std::string_view, 11> kContentProtectedFiles = {
        "bof3.toml",          "portable.txt",      "bof3.log",      "bof3.previous.log",
        "content-state.toml", "update-check.txt",  "bof3-enhanced", "bof3-enhanced.exe",
        "bof3-launcher",      "bof3-launcher.exe", "game.so"};
    if (slash == std::string_view::npos &&
        std::ranges::find(kContentProtectedFiles, lower) != kContentProtectedFiles.end())
    {
        return true;
    }
    if (slash == std::string_view::npos && lower == "game.dll")
    {
        return true;
    }
    return false;
}

bool ValidContentURL(std::string_view url, bool custom) noexcept
{
    return IsAllowedUpdateURL(url, custom);
}

std::string JoinRelative(std::string_view base, std::string_view child)
{
    if (base.empty())
    {
        return std::string(child);
    }
    if (child.empty())
    {
        return std::string(base);
    }
    return std::format("{}/{}", base, child);
}

std::string RootName(ContentRoot root)
{
    return root == ContentRoot::Install ? "install" : "data";
}

std::string NormalizeSha(std::string_view sha)
{
    return core::LowerAscii(core::TrimAscii(sha));
}

std::string SourceDigest(const ContentEntry& entry)
{
    if (entry.type != ContentType::Files)
    {
        return NormalizeSha(entry.sha256);
    }
    std::vector<const ContentFileSource*> files;
    files.reserve(entry.files.size());
    for (const auto& file : entry.files)
    {
        files.push_back(&file);
    }
    std::ranges::sort(files, [](const ContentFileSource* lhs, const ContentFileSource* rhs)
                      { return lhs->path < rhs->path; });
    std::string canonical;
    for (const ContentFileSource* file : files)
    {
        canonical += file->path;
        canonical.push_back('\0');
        canonical += std::to_string(file->size);
        canonical.push_back('\0');
        canonical += NormalizeSha(file->sha256);
        canonical.push_back('\n');
    }
    return core::Sha256::Hex(canonical);
}
} // namespace detail

using detail::HashFile;
using detail::IsProtectedContentPath;
using detail::JoinRelative;
using detail::kContentSHA256HexChars;
using detail::NormalizeSha;
using detail::RootName;
using detail::SafeRelativePath;
using detail::SourceDigest;
using detail::ValidContentURL;

namespace
{
bool ValidBasicHttpsURL(std::string_view url) noexcept
{
    return IsAllowedUpdateURL(url, true);
}

bool ValidID(std::string_view id) noexcept
{
    if (id.empty() || id.size() > kMaxIDChars || id == "." || id == "..")
    {
        return false;
    }
    return std::ranges::all_of(id,
                               [](char c) noexcept
                               {
                                   return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                                          (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                                          c == '.';
                               });
}

bool ValidRevision(std::string_view revision) noexcept
{
    return !revision.empty() && revision.size() <= kMaxRevisionChars &&
           std::ranges::none_of(
               revision, [](char c) noexcept
               { return static_cast<unsigned char>(c) < kContentMinPrintableAscii || c == '\0'; });
}

bool ValidChannel(std::string_view channel) noexcept
{
    return channel.empty() || channel == "stable" || channel == "prerelease" || channel == "any";
}

std::optional<ContentRoot> ParseRoot(std::string_view text)
{
    const std::string lower = core::LowerAscii(core::TrimAscii(text));
    if (lower == "install")
    {
        return ContentRoot::Install;
    }
    if (lower == "data")
    {
        return ContentRoot::Data;
    }
    return std::nullopt;
}

std::optional<ContentType> ParseType(std::string_view text)
{
    const std::string lower = core::LowerAscii(core::TrimAscii(text));
    if (lower == "archive")
    {
        return ContentType::Archive;
    }
    if (lower == "pk4")
    {
        return ContentType::Pk4;
    }
    if (lower == "file")
    {
        return ContentType::File;
    }
    if (lower == "files" || lower == "loose")
    {
        return ContentType::Files;
    }
    return std::nullopt;
}

std::optional<std::string> TOMLString(const toml::table& table, std::string_view key)
{
    const auto* value = table[key].as_string();
    if (value == nullptr)
    {
        return std::nullopt;
    }
    return value->get();
}

std::optional<std::uint64_t> TOMLSize(const toml::table& table, std::string_view key)
{
    const auto* value = table[key].as_integer();
    if (value == nullptr)
    {
        return std::nullopt;
    }
    const std::int64_t raw = value->get();
    if (raw < 0)
    {
        return std::nullopt;
    }
    const auto size = static_cast<std::uint64_t>(raw);
    if (size > static_cast<std::uint64_t>(kMaxContentDownloadBytes))
    {
        return std::nullopt;
    }
    return size;
}

bool ParseFileSource(const toml::table& table, ContentFileSource& source, std::string& error)
{
    const auto path = TOMLString(table, "path");
    const auto url = TOMLString(table, "url");
    const auto size = TOMLSize(table, "size");
    const auto sha = TOMLString(table, "sha256");
    if (!path || !url || !size || !sha)
    {
        error = "registered content file source needs path, url, size and sha256";
        return false;
    }
    if (!SafeRelativePath(*path))
    {
        error = std::format("registered content file path is unsafe: {}", *path);
        return false;
    }
    if (!ValidBasicHttpsURL(*url))
    {
        error = std::format("registered content file URL must be HTTPS: {}", *url);
        return false;
    }
    if (!core::IsHexDigest(*sha, kContentSHA256HexChars, true))
    {
        error = std::format("registered content file {} has an invalid sha256", *path);
        return false;
    }
    source.path = *path;
    source.url = *url;
    source.size = *size;
    source.sha256 = NormalizeSha(*sha);
    return true;
}

bool ParseEntryTypeRevision(const toml::table& table, ContentEntry& entry, std::string& error)
{
    const auto type = TOMLString(table, "type");
    if (!type)
    {
        error = std::format("content entry {} needs a type", entry.id);
        return false;
    }
    const auto parsed_type = ParseType(*type);
    if (!parsed_type)
    {
        error = std::format("content entry {} has unsupported type {}", entry.id, *type);
        return false;
    }
    entry.type = *parsed_type;
    const auto revision = TOMLString(table, "revision");
    const auto version = TOMLString(table, "version");
    if ((!revision && !version) || (revision && version && *revision != *version))
    {
        error = std::format("content entry {} needs revision (or version)", entry.id);
        return false;
    }
    entry.revision = revision.has_value() ? revision.value() : version.value();
    if (!ValidRevision(entry.revision))
    {
        error = std::format("content entry {} has an invalid revision", entry.id);
        return false;
    }
    return true;
}

bool ParseEntryChannelRoot(const toml::table& table, ContentEntry& entry, std::string& error)
{
    if (const auto channel = TOMLString(table, "channel"); channel)
    {
        entry.channel = core::LowerAscii(core::TrimAscii(*channel));
        if (!ValidChannel(entry.channel))
        {
            error = std::format("content entry {} has invalid channel {}", entry.id, *channel);
            return false;
        }
    }
    if (const auto root = TOMLString(table, "target_root"); root)
    {
        const auto parsed = ParseRoot(*root);
        if (!parsed)
        {
            error = std::format("content entry {} has invalid target_root {}", entry.id, *root);
            return false;
        }
        entry.root = *parsed;
    }
    return true;
}

bool ParseEntryTarget(const toml::table& table, ContentEntry& entry, std::string& error)
{
    const auto target = TOMLString(table, "target");
    if (!target || !SafeRelativePath(*target) || IsProtectedContentPath(*target))
    {
        error = std::format("content entry {} has an unsafe target", entry.id);
        return false;
    }
    entry.target = *target;
    return true;
}

bool ParseEntryFiles(const toml::table& table, ContentEntry& entry, std::string& error)
{
    const auto* files = table["files"].as_array();
    if (files == nullptr || files->empty() || files->size() > kMaxContentFiles)
    {
        error = std::format("content entry {} needs a files array", entry.id);
        return false;
    }
    std::unordered_set<std::string> seen;
    for (const auto& node : *files)
    {
        const auto* file_table = node.as_table();
        if (file_table == nullptr)
        {
            error = std::format("content entry {} has an invalid files item", entry.id);
            return false;
        }
        ContentFileSource source;
        if (!ParseFileSource(*file_table, source, error))
        {
            error = std::format("content entry {}: {}", entry.id, error);
            return false;
        }
        const std::string output = JoinRelative(entry.target, source.path);
        if (!SafeRelativePath(output) || IsProtectedContentPath(output))
        {
            error = std::format("content entry {} target path is unsafe: {}", entry.id, output);
            return false;
        }
        if (!seen.insert(source.path).second)
        {
            error = std::format("content entry {} repeats file path {}", entry.id, source.path);
            return false;
        }
        entry.files.push_back(std::move(source));
    }
    return true;
}

bool ParseEntrySource(const toml::table& table, ContentEntry& entry, std::string& error)
{
    const auto url = TOMLString(table, "url");
    const auto size = TOMLSize(table, "size");
    const auto sha = TOMLString(table, "sha256");
    if (!url || !size || !sha)
    {
        error = std::format("content entry {} needs url, size and sha256", entry.id);
        return false;
    }
    if (!ValidBasicHttpsURL(*url))
    {
        error = std::format("content entry {} URL must be HTTPS", entry.id);
        return false;
    }
    if (!core::IsHexDigest(*sha, kContentSHA256HexChars, true))
    {
        error = std::format("content entry {} has an invalid sha256", entry.id);
        return false;
    }
    entry.url = *url;
    entry.size = *size;
    entry.sha256 = NormalizeSha(*sha);
    return true;
}

bool ParseRegistryEntry(const toml::table& table, ContentEntry& entry, std::string& error)
{
    const auto id = TOMLString(table, "id");
    if (!id || !ValidID(*id))
    {
        error = "registered content entry needs a safe id";
        return false;
    }
    entry.id = *id;
    if (!ParseEntryTypeRevision(table, entry, error) ||
        !ParseEntryChannelRoot(table, entry, error) || !ParseEntryTarget(table, entry, error))
    {
        return false;
    }
    if (entry.type == ContentType::Files)
    {
        return ParseEntryFiles(table, entry, error);
    }
    return ParseEntrySource(table, entry, error);
}

bool VerifyInstalledEntry(const ContentInstalledEntry& entry,
                          const std::filesystem::path& install_dir,
                          const std::filesystem::path& data_dir)
{
    if (entry.files.empty())
    {
        return false;
    }
    const std::filesystem::path& root = entry.root == ContentRoot::Install ? install_dir : data_dir;
    if (root.empty())
    {
        return false;
    }
    for (const auto& file : entry.files)
    {
        if (!SafeRelativePath(file.path) || IsProtectedContentPath(file.path) ||
            !core::IsHexDigest(file.sha256, kContentSHA256HexChars, true))
        {
            return false;
        }
        std::uint64_t size = 0U;
        std::string digest;
        if (!HashFile(root / file.path, size, digest) || size != file.size ||
            digest != NormalizeSha(file.sha256))
        {
            return false;
        }
    }
    return true;
}

bool ParseStateFileRecord(const toml::table& file_table, const std::string& entry_id,
                          ContentInstalledEntry& entry, std::unordered_set<std::string>& seen,
                          std::string& error)
{
    const auto path = TOMLString(file_table, "path");
    const auto size = TOMLSize(file_table, "size");
    const auto sha = TOMLString(file_table, "sha256");
    if (!path || !size || !sha || !SafeRelativePath(*path) || IsProtectedContentPath(*path) ||
        !core::IsHexDigest(*sha, kContentSHA256HexChars, true) || !seen.insert(*path).second)
    {
        error = std::format("content state entry {} has invalid file record", entry_id);
        return false;
    }
    entry.files.push_back(
        ContentInstalledFile{.path = *path, .size = *size, .sha256 = NormalizeSha(*sha)});
    return true;
}

bool ParseStateFiles(const toml::table& table, const std::string& entry_id,
                     ContentInstalledEntry& entry, std::string& error)
{
    const auto* files = table["files"].as_array();
    if (files == nullptr || files->size() > kMaxStateFiles)
    {
        error = std::format("content state entry {} has invalid files", entry_id);
        return false;
    }
    std::unordered_set<std::string> seen;
    for (const auto& node : *files)
    {
        const auto* file_table = node.as_table();
        if (file_table == nullptr)
        {
            error = std::format("content state entry {} has invalid file", entry_id);
            return false;
        }
        if (!ParseStateFileRecord(*file_table, entry_id, entry, seen, error))
        {
            return false;
        }
    }
    return true;
}

bool ParseStateEntry(const toml::table& table, ContentInstalledEntry& entry, std::string& error)
{
    const auto id = TOMLString(table, "id");
    const auto revision = TOMLString(table, "revision");
    const auto digest = TOMLString(table, "source_digest");
    const auto root = TOMLString(table, "root");
    if (!id || !revision || !root || !ValidID(*id) || !ValidRevision(*revision))
    {
        error = "content state has an invalid entry";
        return false;
    }
    const auto parsed_root = ParseRoot(*root);
    if (!parsed_root)
    {
        error = std::format("content state entry {} has invalid root {}", *id, *root);
        return false;
    }
    entry.id = *id;
    entry.revision = *revision;
    entry.root = *parsed_root;
    entry.source_digest = digest ? NormalizeSha(*digest) : std::string{};
    if (!entry.source_digest.empty() &&
        !core::IsHexDigest(entry.source_digest, kContentSHA256HexChars, true))
    {
        error = std::format("content state entry {} has invalid source digest", *id);
        return false;
    }
    return ParseStateFiles(table, entry.id, entry, error);
}

bool SerializeState(const ContentState& state, std::string& output, std::string& error)
{
    toml::table root;
    root.insert_or_assign("version", 1);
    toml::array entries;
    std::vector<ContentInstalledEntry> sorted = state.entries;
    std::ranges::sort(sorted, [](const ContentInstalledEntry& lhs, const ContentInstalledEntry& rhs)
                      { return lhs.id < rhs.id; });
    for (const auto& entry : sorted)
    {
        if (!ValidID(entry.id) || !ValidRevision(entry.revision) ||
            (!entry.source_digest.empty() &&
             !core::IsHexDigest(entry.source_digest, kContentSHA256HexChars, true)))
        {
            error = "cannot write invalid content state entry";
            return false;
        }
        toml::table item;
        item.insert_or_assign("id", entry.id);
        item.insert_or_assign("revision", entry.revision);
        item.insert_or_assign("source_digest", entry.source_digest);
        item.insert_or_assign("root", RootName(entry.root));
        toml::array files;
        for (const auto& file : entry.files)
        {
            if (!SafeRelativePath(file.path) || IsProtectedContentPath(file.path) ||
                !core::IsHexDigest(file.sha256, kContentSHA256HexChars, true))
            {
                error = "cannot write invalid content state file record";
                return false;
            }
            toml::table file_table;
            file_table.insert_or_assign("path", file.path);
            file_table.insert_or_assign("size", static_cast<std::int64_t>(file.size));
            file_table.insert_or_assign("sha256", file.sha256);
            files.push_back(std::move(file_table));
        }
        item.insert_or_assign("files", std::move(files));
        entries.push_back(std::move(item));
    }
    root.insert_or_assign("entries", std::move(entries));
    std::ostringstream stream;
    stream << root << '\n';
    output = stream.str();
    return true;
}

} // namespace

bool ResolveLocalManifest(const ContentSourceConfig& config,
                          const std::filesystem::path& install_dir,
                          const std::filesystem::path& data_dir, ResolvedContentSource& out,
                          std::string& error)
{
    if (!config.allow_custom)
    {
        error = "local content manifests require system.content.allow_custom_source = true";
        return false;
    }
    std::filesystem::path path = config.manifest_file;
    if (path.is_relative())
    {
        path = (data_dir.empty() ? install_dir : data_dir) / path;
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec))
    {
        error = std::format("content manifest does not exist: {}", path.string());
        return false;
    }
    out.enabled = true;
    out.local_file = true;
    out.custom = true;
    out.manifest_file = path;
    return true;
}

bool ResolveManifestURL(const ContentSourceConfig& config, ResolvedContentSource& out,
                        std::string& error)
{
    const std::string url(core::TrimAscii(config.manifest_url));
    if (!ValidContentURL(url, config.allow_custom))
    {
        error = config.allow_custom
                    ? "content manifest URL must be a valid HTTPS source"
                    : "content manifest URL is outside the official release allowlist; set "
                      "system.content.allow_custom_source = true for a custom HTTPS source";
        return false;
    }
    out.enabled = true;
    out.custom = config.allow_custom;
    out.manifest_url = url;
    return true;
}

void ResolveBundledManifest(const std::filesystem::path& install_dir, ResolvedContentSource& out)
{
    const std::filesystem::path bundled = install_dir / kContentRegistryFileName;
    std::error_code ec;
    if (!install_dir.empty() && std::filesystem::is_regular_file(bundled, ec))
    {
        out.enabled = true;
        out.local_file = true;
        out.custom = false;
        out.manifest_file = bundled;
    }
}

bool ResolveContentSource(const ContentSourceConfig& config,
                          const std::filesystem::path& install_dir,
                          const std::filesystem::path& data_dir, ResolvedContentSource& out,
                          std::string& error)
{
    out = {};
    error.clear();
    if (!config.enabled)
    {
        return true;
    }
    if (!config.manifest_file.empty() && !config.manifest_url.empty())
    {
        error = "set only one of system.content.manifest_file or manifest_url";
        return false;
    }
    if (!config.manifest_file.empty())
    {
        return ResolveLocalManifest(config, install_dir, data_dir, out, error);
    }
    if (!config.manifest_url.empty())
    {
        return ResolveManifestURL(config, out, error);
    }
    ResolveBundledManifest(install_dir, out);
    return true;
}

bool RecordRegistryEntry(const ContentEntry& entry, std::unordered_set<std::string>& ids,
                         std::unordered_set<std::string>& targets, std::string& error)
{
    if (!ids.insert(entry.id).second)
    {
        error = std::format("content manifest repeats id {}", entry.id);
        return false;
    }
    const std::string target_key = RootName(entry.root) + "|" + entry.target;
    if (entry.type != ContentType::Files && !targets.insert(target_key).second)
    {
        error = std::format("content manifest repeats target {}", entry.target);
        return false;
    }
    return true;
}

bool ParseRegistryEntries(const toml::table& root, ContentRegistry& out, std::string& error)
{
    const auto* entries = root["entries"].as_array();
    if (entries == nullptr)
    {
        if (root.contains("entries"))
        {
            error = "content manifest entries must be an array";
            return false;
        }
        return true;
    }
    if (entries->size() > kMaxManifestEntries)
    {
        error = "content manifest has too many entries";
        return false;
    }
    std::unordered_set<std::string> ids;
    std::unordered_set<std::string> targets;
    for (const auto& node : *entries)
    {
        const auto* table = node.as_table();
        if (table == nullptr)
        {
            error = "content manifest entry must be a table";
            return false;
        }
        ContentEntry entry;
        if (!ParseRegistryEntry(*table, entry, error) ||
            !RecordRegistryEntry(entry, ids, targets, error))
        {
            return false;
        }
        out.entries.push_back(std::move(entry));
    }
    return true;
}

bool ParseContentRegistry(std::string_view toml, ContentRegistry& out, std::string& error)
{
    out = {};
    error.clear();
    const toml::parse_result parsed = toml::parse(toml);
    if (!parsed)
    {
        error = std::format("content manifest parse error: {}", parsed.error().description());
        return false;
    }
    const toml::table& root = parsed.table();
    if (const auto* schema = root["schema"].as_integer(); schema != nullptr && schema->get() != 1)
    {
        error = "unsupported content manifest version";
        return false;
    }
    if (const auto* version = root["version"].as_integer();
        version != nullptr && version->get() != 1)
    {
        error = "unsupported content manifest version";
        return false;
    }
    return ParseRegistryEntries(root, out, error);
}

bool ReadLocalManifestText(const std::filesystem::path& path, std::string& text, std::string& error)
{
    std::string read_error;
    const auto bytes = core::ReadFileBytes(path, &read_error, kMaxContentManifestBytes);
    if (!bytes)
    {
        error = read_error.empty() ? "cannot read content manifest" : read_error;
        return false;
    }
    text.assign(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    return true;
}

bool FetchManifestText(const ResolvedContentSource& source, const UpdateFetchFn& fetch,
                       std::string& text, std::string& error)
{
    if (!ValidContentURL(source.manifest_url, source.custom))
    {
        error = "content manifest URL is outside the HTTPS source policy";
        return false;
    }
    if (!fetch)
    {
        error = "content manifest has no transport";
        return false;
    }
    const UpdateFetchResult response = fetch(source.manifest_url, kMaxContentManifestBytes);
    if (!response.ok)
    {
        error = response.error.empty() ? "content manifest download failed" : response.error;
        return false;
    }
    text.assign(reinterpret_cast<const char*>(response.body.data()), response.body.size());
    return true;
}

bool LoadContentRegistry(const ResolvedContentSource& source, const UpdateFetchFn& fetch,
                         ContentRegistry& out, std::string& error)
{
    out = {};
    error.clear();
    if (!source.enabled)
    {
        return true;
    }
    std::string text;
    const bool loaded = source.local_file ? ReadLocalManifestText(source.manifest_file, text, error)
                                          : FetchManifestText(source, fetch, text, error);
    if (!loaded)
    {
        return false;
    }
    return ParseContentRegistry(text, out, error);
}

bool ParseStateEntries(const toml::table& root, ContentState& out, std::string& error)
{
    const auto* entries = root["entries"].as_array();
    if (entries == nullptr)
    {
        if (root.contains("entries"))
        {
            error = "content state entries must be an array";
            return false;
        }
        return true;
    }
    for (const auto& node : *entries)
    {
        const auto* table = node.as_table();
        if (table == nullptr)
        {
            error = "content state entry must be a table";
            return false;
        }
        ContentInstalledEntry entry;
        if (!ParseStateEntry(*table, entry, error))
        {
            return false;
        }
        out.entries.push_back(std::move(entry));
    }
    return true;
}

bool ParseStateDocument(std::string_view text, ContentState& out, std::string& error)
{
    const toml::parse_result parsed = toml::parse(text);
    if (!parsed)
    {
        error = std::format("content state parse error: {}", parsed.error().description());
        return false;
    }
    const toml::table& root = parsed.table();
    const auto* schema = root["schema"].as_integer();
    const auto* version = root["version"].as_integer();
    const bool has_valid_schema = schema != nullptr && schema->get() == 1;
    const bool has_valid_version = version != nullptr && version->get() == 1;
    if ((!has_valid_schema && !has_valid_version) || (schema != nullptr && !has_valid_schema) ||
        (version != nullptr && !has_valid_version))
    {
        error = "unsupported content state version";
        return false;
    }
    return ParseStateEntries(root, out, error);
}

bool LoadContentState(const std::filesystem::path& state_file, ContentState& out,
                      std::string& error)
{
    out = {};
    error.clear();
    std::error_code ec;
    if (state_file.empty())
    {
        error = "no content state file path";
        return false;
    }
    if (!std::filesystem::exists(state_file, ec))
    {
        return true;
    }
    if (!std::filesystem::is_regular_file(state_file, ec))
    {
        error = std::format("content state is not a regular file: {}", state_file.string());
        return false;
    }
    std::string read_error;
    const auto bytes = core::ReadFileBytes(state_file, &read_error, kMaxStateBytes);
    if (!bytes)
    {
        error = read_error.empty() ? "cannot read content state" : read_error;
        return false;
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    return ParseStateDocument(text, out, error);
}

bool SaveContentState(const std::filesystem::path& state_file, const ContentState& state,
                      std::string& error)
{
    error.clear();
    std::string text;
    if (!SerializeState(state, text, error))
    {
        return false;
    }
    const auto bytes = std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    if (!core::WriteFileAtomic(state_file, bytes, &error))
    {
        if (error.empty())
        {
            error = "cannot write content state";
        }
        return false;
    }
    return true;
}

bool ValidateFilesEntry(const ContentEntry& entry, bool custom_source, std::string& error)
{
    if (entry.files.empty())
    {
        error = std::format("content entry {} has no files", entry.id);
        return false;
    }
    for (const ContentFileSource& file : entry.files)
    {
        if (!ValidContentURL(file.url, custom_source))
        {
            error = std::format("content entry {} file URL is not allowed by the source policy",
                                entry.id);
            return false;
        }
    }
    return true;
}

bool ValidateRegistrySources(const ContentRegistry& registry, bool custom_source,
                             std::string& error)
{
    for (const ContentEntry& entry : registry.entries)
    {
        if (entry.type == ContentType::Files)
        {
            if (!ValidateFilesEntry(entry, custom_source, error))
            {
                return false;
            }
        }
        else if (!ValidContentURL(entry.url, custom_source))
        {
            error =
                std::format("content entry {} URL is not allowed by the source policy", entry.id);
            return false;
        }
    }
    return true;
}

bool CollectInstalledState(const ContentState& state,
                           std::unordered_map<std::string, const ContentInstalledEntry*>& installed,
                           std::unordered_set<std::string>& state_paths, std::string& error)
{
    for (const auto& entry : state.entries)
    {
        if (entry.id.empty())
        {
            error = "content state has an empty id";
            return false;
        }
        if (!installed.emplace(entry.id, &entry).second)
        {
            error = std::format("content state repeats id {}", entry.id);
            return false;
        }
        for (const auto& file : entry.files)
        {
            if (!state_paths.insert(RootName(entry.root) + "|" + file.path).second)
            {
                error = std::format("content state repeats installed path {}", file.path);
                return false;
            }
        }
    }
    return true;
}

void PlanRegistryEntry(
    const ContentEntry& entry,
    const std::unordered_map<std::string, const ContentInstalledEntry*>& installed,
    const std::filesystem::path& install_dir, const std::filesystem::path& data_dir,
    const std::string& channel_text, std::unordered_set<std::string>& registry_ids,
    std::unordered_set<std::string>& selected_ids, ContentPlan& plan)
{
    registry_ids.insert(entry.id);
    const bool selected =
        entry.channel.empty() || entry.channel == "any" || entry.channel == channel_text;
    if (!selected)
    {
        return;
    }
    selected_ids.insert(entry.id);
    const auto it = installed.find(entry.id);
    const bool found = it != installed.end();
    const std::string digest = SourceDigest(entry);
    const bool changed = !found || it->second->root != entry.root ||
                         it->second->revision != entry.revision ||
                         NormalizeSha(it->second->source_digest) != digest ||
                         !VerifyInstalledEntry(*it->second, install_dir, data_dir);
    if (changed)
    {
        ContentUpdate update;
        update.entry = entry;
        if (found)
        {
            update.previous = *it->second;
            update.replace = true;
        }
        plan.updates.push_back(std::move(update));
    }
    else
    {
        plan.unchanged.push_back(*it->second);
    }
}

void CollectRemovedEntries(const ContentState& state,
                           const std::unordered_set<std::string>& registry_ids,
                           const std::unordered_set<std::string>& selected_ids, ContentPlan& plan)
{
    for (const auto& entry : state.entries)
    {
        if (!registry_ids.contains(entry.id))
        {
            plan.removals.push_back(entry);
        }
        else if (!selected_ids.contains(entry.id))
        {
            plan.unchanged.push_back(entry);
        }
    }
}

bool InsertDesiredPath(std::unordered_set<std::string>& desired, ContentRoot root,
                       std::string_view path, std::string& error)
{
    const std::string key = RootName(root) + "|" + std::string(path);
    if (!desired.insert(key).second)
    {
        error = std::format("content target path conflicts with another entry: {}", path);
        return false;
    }
    return true;
}

bool CollectUpdatePaths(const ContentUpdate& update, std::unordered_set<std::string>& desired,
                        std::string& error)
{
    const ContentEntry& entry = update.entry;
    if (entry.type == ContentType::Files)
    {
        for (const auto& file : entry.files)
        {
            if (!InsertDesiredPath(desired, entry.root, JoinRelative(entry.target, file.path),
                                   error))
            {
                return false;
            }
        }
        return true;
    }
    if (entry.type != ContentType::Archive)
    {
        return InsertDesiredPath(desired, entry.root, entry.target, error);
    }
    return true;
}

bool CheckDesiredPaths(ContentPlan& plan)
{
    std::unordered_set<std::string> desired_paths;
    for (const auto& entry : plan.unchanged)
    {
        for (const auto& file : entry.files)
        {
            desired_paths.insert(RootName(entry.root) + "|" + file.path);
        }
    }
    for (const auto& update : plan.updates)
    {
        if (!CollectUpdatePaths(update, desired_paths, plan.error))
        {
            return false;
        }
    }
    return true;
}

ContentPlan PlanContentUpdates(const ContentRegistry& registry, const ContentState& state,
                               const std::filesystem::path& install_dir,
                               const std::filesystem::path& data_dir, std::string_view channel,
                               bool custom_source)
{
    ContentPlan plan;
    plan.custom = custom_source;
    plan.error.clear();
    const std::string channel_text = core::LowerAscii(core::TrimAscii(channel));
    if (!ValidateRegistrySources(registry, custom_source, plan.error))
    {
        return plan;
    }
    std::unordered_map<std::string, const ContentInstalledEntry*> installed;
    std::unordered_set<std::string> state_paths;
    if (!CollectInstalledState(state, installed, state_paths, plan.error))
    {
        return plan;
    }
    std::unordered_set<std::string> registry_ids;
    std::unordered_set<std::string> selected_ids;
    for (const ContentEntry& entry : registry.entries)
    {
        PlanRegistryEntry(entry, installed, install_dir, data_dir, channel_text, registry_ids,
                          selected_ids, plan);
    }
    CollectRemovedEntries(state, registry_ids, selected_ids, plan);
    if (!CheckDesiredPaths(plan))
    {
        return plan;
    }
    plan.ok = true;
    return plan;
}

std::string ContentPlanSummary(const ContentPlan& plan)
{
    std::vector<std::string> items;
    items.reserve(plan.updates.size() + plan.removals.size());
    for (const auto& update : plan.updates)
    {
        items.push_back(std::format("{} {}", update.entry.id, update.entry.revision));
    }
    for (const auto& old : plan.removals)
    {
        items.push_back(std::format("remove {}", old.id));
    }
    std::string out;
    for (const auto& item : items)
    {
        if (!out.empty())
        {
            out += ", ";
        }
        out += item;
    }
    return out;
}

} // namespace runtime
