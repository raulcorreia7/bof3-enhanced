#include "updater/content.h"

#include "base/fs.h"
#include "base/os.h"
#include "base/strings.h"
#include <picosha2.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace engine
{
namespace
{
constexpr std::size_t kMaxPathChars = 512U;
constexpr std::size_t kMaxManifestEntries = 256U;
constexpr std::size_t kMaxIdChars = 64U;
constexpr std::size_t kMaxRevisionChars = 128U;
constexpr std::size_t kMaxStateBytes = 16UZ * 1024UZ * 1024UZ;
constexpr std::size_t kMaxBackupState = 16UZ * 1024UZ * 1024UZ;
constexpr std::size_t kMaxStateFiles = 65536U;

std::string TrimSource(std::string_view text)
{
    return std::string(core::TrimAscii(text));
}

bool IsHex64(std::string_view text) noexcept
{
    return text.size() == 64U && std::ranges::all_of(text,
                                                     [](char c) noexcept
                                                     {
                                                         return (c >= '0' && c <= '9') ||
                                                                (c >= 'a' && c <= 'f') ||
                                                                (c >= 'A' && c <= 'F');
                                                     });
}

std::string Sha256Text(std::string_view text)
{
    const auto* begin = reinterpret_cast<const unsigned char*>(text.data());
    return picosha2::hash256_hex_string(begin, begin + text.size());
}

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
        hash_out = Sha256Text({});
        return true;
    }
    core::MappedFile mapped = core::MappedFile::Open(path, true);
    if (!mapped.IsOpen() || mapped.Size() != size_out)
    {
        return false;
    }
    const auto* begin = reinterpret_cast<const unsigned char*>(mapped.Data());
    hash_out = picosha2::hash256_hex_string(begin, begin + mapped.Size());
    return true;
}

bool SafeRelativePath(std::string_view path) noexcept
{
    if (path.empty() || path.size() > kMaxPathChars || path.front() == '/' ||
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
        if (part.empty() || part == "." || part == ".." || part.back() == '.' || part.back() == ' ')
        {
            return false;
        }
        for (const char ch : part)
        {
            const auto uch = static_cast<unsigned char>(ch);
            if (uch < 0x20U || ch == '<' || ch == '>' || ch == '"' || ch == '|' || ch == '?' ||
                ch == '*')
            {
                return false;
            }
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
    constexpr std::array<std::string_view, 3> kProtectedDirs = {"saves", "states", "crashes"};
    if (std::ranges::find(kProtectedDirs, first) != kProtectedDirs.end())
    {
        return true;
    }
    constexpr std::array<std::string_view, 11> kProtectedFiles = {
        "bof3.toml",          "portable.txt",      "bof3.log",      "bof3.previous.log",
        "content-state.toml", "update-check.txt",  "bof3-enhanced", "bof3-enhanced.exe",
        "bof3-launcher",      "bof3-launcher.exe", "game.so"};
    if (slash == std::string_view::npos &&
        std::ranges::find(kProtectedFiles, lower) != kProtectedFiles.end())
    {
        return true;
    }
    if (slash == std::string_view::npos && lower == "game.dll")
    {
        return true;
    }
    return false;
}

bool ValidContentUrl(std::string_view url, bool custom) noexcept
{
    return IsAllowedUpdateUrl(url, custom);
}

bool ValidBasicHttpsUrl(std::string_view url) noexcept
{
    return IsAllowedUpdateUrl(url, true);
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

bool ValidId(std::string_view id) noexcept
{
    if (id.empty() || id.size() > kMaxIdChars || id == "." || id == "..")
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
           std::ranges::none_of(revision, [](char c) noexcept
                                { return static_cast<unsigned char>(c) < 0x20U || c == '\0'; });
}

bool ValidChannel(std::string_view channel) noexcept
{
    return channel.empty() || channel == "stable" || channel == "prerelease" || channel == "any";
}

std::string RootName(ContentRoot root)
{
    return root == ContentRoot::Install ? "install" : "data";
}

std::optional<ContentRoot> ParseRoot(std::string_view text)
{
    const std::string lower = core::LowerAscii(TrimSource(text));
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
    const std::string lower = core::LowerAscii(TrimSource(text));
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

std::optional<std::string> TomlString(const toml::table& table, std::string_view key)
{
    const auto* value = table[key].as_string();
    if (value == nullptr)
    {
        return std::nullopt;
    }
    return value->get();
}

std::optional<std::uint64_t> TomlSize(const toml::table& table, std::string_view key)
{
    const auto* value = table[key].as_integer();
    if (value == nullptr)
    {
        return std::nullopt;
    }
    const std::int64_t raw = value->get();
    if (raw < 0 || static_cast<std::uint64_t>(raw) > kMaxContentDownloadBytes)
    {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(raw);
}

std::string NormalizeSha(std::string_view sha)
{
    return core::LowerAscii(TrimSource(sha));
}

bool ParseFileSource(const toml::table& table, std::string& error)
{
    const auto path = TomlString(table, "path");
    const auto url = TomlString(table, "url");
    const auto size = TomlSize(table, "size");
    const auto sha = TomlString(table, "sha256");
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
    if (!ValidBasicHttpsUrl(*url))
    {
        error = std::format("registered content file URL must be HTTPS: {}", *url);
        return false;
    }
    if (!IsHex64(*sha))
    {
        error = std::format("registered content file {} has an invalid sha256", *path);
        return false;
    }
    return true;
}

bool ParseRegistryEntry(const toml::table& table, ContentEntry& entry, std::string& error)
{
    const auto id = TomlString(table, "id");
    if (!id || !ValidId(*id))
    {
        error = "registered content entry needs a safe id";
        return false;
    }
    entry.id = *id;
    const auto type = TomlString(table, "type");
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
    const auto revision = TomlString(table, "revision");
    const auto version = TomlString(table, "version");
    if ((!revision && !version) || (revision && version && *revision != *version))
    {
        error = std::format("content entry {} needs revision (or version)", entry.id);
        return false;
    }
    entry.revision = revision ? *revision : *version;
    if (!ValidRevision(entry.revision))
    {
        error = std::format("content entry {} has an invalid revision", entry.id);
        return false;
    }
    if (const auto channel = TomlString(table, "channel"); channel)
    {
        entry.channel = core::LowerAscii(TrimSource(*channel));
        if (!ValidChannel(entry.channel))
        {
            error = std::format("content entry {} has invalid channel {}", entry.id, *channel);
            return false;
        }
    }
    if (const auto root = TomlString(table, "target_root"); root)
    {
        const auto parsed = ParseRoot(*root);
        if (!parsed)
        {
            error = std::format("content entry {} has invalid target_root {}", entry.id, *root);
            return false;
        }
        entry.root = *parsed;
    }
    const auto target = TomlString(table, "target");
    if (!target || !SafeRelativePath(*target) || IsProtectedContentPath(*target))
    {
        error = std::format("content entry {} has an unsafe target", entry.id);
        return false;
    }
    entry.target = *target;

    if (entry.type == ContentType::Files)
    {
        const auto* files = table["files"].as_array();
        if (files == nullptr || files->empty() || files->size() > kMaxContentFiles)
        {
            error = std::format("content entry {} needs a files array", entry.id);
            return false;
        }
        std::set<std::string> seen;
        for (const auto& node : *files)
        {
            const auto* file_table = node.as_table();
            if (file_table == nullptr)
            {
                error = std::format("content entry {} has an invalid files item", entry.id);
                return false;
            }
            ContentFileSource source;
            if (!ParseFileSource(*file_table, error))
            {
                error = std::format("content entry {}: {}", entry.id, error);
                return false;
            }
            source.path = *TomlString(*file_table, "path");
            source.url = *TomlString(*file_table, "url");
            source.size = *TomlSize(*file_table, "size");
            source.sha256 = NormalizeSha(*TomlString(*file_table, "sha256"));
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

    const auto url = TomlString(table, "url");
    const auto size = TomlSize(table, "size");
    const auto sha = TomlString(table, "sha256");
    if (!url || !size || !sha)
    {
        error = std::format("content entry {} needs url, size and sha256", entry.id);
        return false;
    }
    if (!ValidBasicHttpsUrl(*url))
    {
        error = std::format("content entry {} URL must be HTTPS", entry.id);
        return false;
    }
    if (!IsHex64(*sha))
    {
        error = std::format("content entry {} has an invalid sha256", entry.id);
        return false;
    }
    entry.url = *url;
    entry.size = *size;
    entry.sha256 = NormalizeSha(*sha);
    return true;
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
    return Sha256Text(canonical);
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
            !IsHex64(file.sha256))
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

bool ParseStateEntry(const toml::table& table, ContentInstalledEntry& entry, std::string& error)
{
    const auto id = TomlString(table, "id");
    const auto revision = TomlString(table, "revision");
    const auto digest = TomlString(table, "source_digest");
    const auto root = TomlString(table, "root");
    if (!id || !revision || !root || !ValidId(*id) || !ValidRevision(*revision))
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
    if (!entry.source_digest.empty() && !IsHex64(entry.source_digest))
    {
        error = std::format("content state entry {} has invalid source digest", *id);
        return false;
    }
    const auto* files = table["files"].as_array();
    if (files == nullptr || files->size() > kMaxStateFiles)
    {
        error = std::format("content state entry {} has invalid files", *id);
        return false;
    }
    std::set<std::string> seen;
    for (const auto& node : *files)
    {
        const auto* file_table = node.as_table();
        if (file_table == nullptr)
        {
            error = std::format("content state entry {} has invalid file", *id);
            return false;
        }
        const auto path = TomlString(*file_table, "path");
        const auto size = TomlSize(*file_table, "size");
        const auto sha = TomlString(*file_table, "sha256");
        if (!path || !size || !sha || !SafeRelativePath(*path) || IsProtectedContentPath(*path) ||
            !IsHex64(*sha) || !seen.insert(*path).second)
        {
            error = std::format("content state entry {} has invalid file record", *id);
            return false;
        }
        entry.files.push_back(
            ContentInstalledFile{.path = *path, .size = *size, .sha256 = NormalizeSha(*sha)});
    }
    return true;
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
        if (!ValidId(entry.id) || !ValidRevision(entry.revision) ||
            (!entry.source_digest.empty() && !IsHex64(entry.source_digest)))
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
                !IsHex64(file.sha256))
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

std::string ArchiveExtensionForUrl(std::string_view url)
{
    const std::size_t end = url.find_first_of("?#");
    const std::string lower = core::LowerAscii(url.substr(0U, end));
    if (lower.ends_with(".tar.gz"))
    {
        return ".tar.gz";
    }
    if (lower.ends_with(".tgz"))
    {
        return ".tgz";
    }
    if (lower.ends_with(".zip"))
    {
        return ".zip";
    }
    return {};
}

struct PendingFiles
{
    ContentRoot root = ContentRoot::Install;
    std::string path;
    std::uint64_t size = 0U;
    std::string sha256;
    std::filesystem::path source;
};

std::filesystem::path UniqueTempName(const std::filesystem::path& destination, std::string_view tag)
{
    static std::atomic<std::uint64_t> s_seq{0U};
    const std::uint64_t seq = s_seq.fetch_add(1U, std::memory_order_relaxed);
    return std::filesystem::path(destination.string() +
                                 std::format(".bof3-content-{}-{}", tag, seq));
}

bool EnsureRegularParent(const std::filesystem::path& root, const std::filesystem::path& relative,
                         std::filesystem::path& destination, std::string& error)
{
    if (!SafeRelativePath(relative.generic_string()))
    {
        error = "content path is unsafe";
        return false;
    }
    std::error_code ec;
    const auto root_status = std::filesystem::status(root, ec);
    if (ec || !std::filesystem::is_directory(root_status))
    {
        error = std::format("content target root does not exist: {}", root.string());
        return false;
    }
    std::filesystem::path current = root;
    auto it = relative.begin();
    for (; it != relative.end(); ++it)
    {
        const auto next = std::next(it);
        if (next == relative.end())
        {
            break;
        }
        current /= *it;
        const auto status = std::filesystem::symlink_status(current, ec);
        if (!ec)
        {
            if (std::filesystem::is_symlink(status) || !std::filesystem::is_directory(status))
            {
                error =
                    std::format("content target parent is not a directory: {}", current.string());
                return false;
            }
        }
        else if (ec == std::errc::no_such_file_or_directory)
        {
            std::filesystem::create_directory(current, ec);
            if (ec)
            {
                error = std::format("cannot create content directory {}: {}", current.string(),
                                    ec.message());
                return false;
            }
        }
        else
        {
            error = std::format("cannot inspect content directory {}: {}", current.string(),
                                ec.message());
            return false;
        }
    }
    destination = root / relative;
    return true;
}

bool CopyBackupFile(const std::filesystem::path& from, const std::filesystem::path& to,
                    std::string& error)
{
    std::error_code ec;
    std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec)
    {
        error = std::format("cannot back up content file {}: {}", from.string(), ec.message());
        return false;
    }
    return true;
}

} // namespace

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
    if (!config.manifest_url.empty())
    {
        const std::string url = TrimSource(config.manifest_url);
        if (!ValidContentUrl(url, config.allow_custom))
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
    const std::filesystem::path bundled = install_dir / kContentRegistryFileName;
    std::error_code ec;
    if (!install_dir.empty() && std::filesystem::is_regular_file(bundled, ec))
    {
        out.enabled = true;
        out.local_file = true;
        out.custom = false;
        out.manifest_file = bundled;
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
    if (const auto* version = root["version"].as_integer();
        version != nullptr && version->get() != 1)
    {
        error = "unsupported content manifest version";
        return false;
    }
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
    std::set<std::string> ids;
    std::set<std::string> targets;
    for (const auto& node : *entries)
    {
        const auto* table = node.as_table();
        if (table == nullptr)
        {
            error = "content manifest entry must be a table";
            return false;
        }
        ContentEntry entry;
        if (!ParseRegistryEntry(*table, entry, error))
        {
            return false;
        }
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
        out.entries.push_back(std::move(entry));
    }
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
    if (source.local_file)
    {
        std::string read_error;
        const auto bytes =
            core::ReadFileBytes(source.manifest_file, &read_error, kMaxContentManifestBytes);
        if (!bytes)
        {
            error = read_error.empty() ? "cannot read content manifest" : read_error;
            return false;
        }
        text.assign(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    }
    else
    {
        if (!ValidContentUrl(source.manifest_url, source.custom))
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
    }
    return ParseContentRegistry(text, out, error);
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
    const toml::parse_result parsed = toml::parse(text);
    if (!parsed)
    {
        error = std::format("content state parse error: {}", parsed.error().description());
        return false;
    }
    const toml::table& root = parsed.table();
    if (const auto* version = root["version"].as_integer();
        version == nullptr || version->get() != 1)
    {
        error = "unsupported content state version";
        return false;
    }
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

ContentPlan PlanContentUpdates(const ContentRegistry& registry, const ContentState& state,
                               const std::filesystem::path& install_dir,
                               const std::filesystem::path& data_dir, std::string_view channel,
                               bool custom_source)
{
    ContentPlan plan;
    plan.custom = custom_source;
    plan.error.clear();
    const std::string channel_text = core::LowerAscii(TrimSource(channel));
    for (const ContentEntry& entry : registry.entries)
    {
        if (entry.type == ContentType::Files)
        {
            if (entry.files.empty())
            {
                plan.error = std::format("content entry {} has no files", entry.id);
                return plan;
            }
            for (const ContentFileSource& file : entry.files)
            {
                if (!ValidContentUrl(file.url, custom_source))
                {
                    plan.error = std::format(
                        "content entry {} file URL is not allowed by the source policy", entry.id);
                    return plan;
                }
            }
        }
        else if (!ValidContentUrl(entry.url, custom_source))
        {
            plan.error =
                std::format("content entry {} URL is not allowed by the source policy", entry.id);
            return plan;
        }
    }

    std::map<std::string, const ContentInstalledEntry*> installed;
    std::set<std::string> state_paths;
    for (const auto& entry : state.entries)
    {
        if (entry.id.empty())
        {
            plan.error = "content state has an empty id";
            return plan;
        }
        if (!installed.emplace(entry.id, &entry).second)
        {
            plan.error = std::format("content state repeats id {}", entry.id);
            return plan;
        }
        for (const auto& file : entry.files)
        {
            if (!state_paths.insert(RootName(entry.root) + "|" + file.path).second)
            {
                plan.error = std::format("content state repeats installed path {}", file.path);
                return plan;
            }
        }
    }
    std::set<std::string> registry_ids;
    std::set<std::string> selected_ids;
    for (const ContentEntry& entry : registry.entries)
    {
        registry_ids.insert(entry.id);
        const bool selected =
            entry.channel.empty() || entry.channel == "any" || entry.channel == channel_text;
        if (!selected)
        {
            continue;
        }
        selected_ids.insert(entry.id);
        const auto it = installed.find(entry.id);
        const bool found = it != installed.end();
        const std::string digest = SourceDigest(entry);
        bool changed = !found || it->second->root != entry.root ||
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
    std::set<std::string> desired_paths;
    for (const auto& entry : plan.unchanged)
    {
        for (const auto& file : entry.files)
        {
            desired_paths.insert(RootName(entry.root) + "|" + file.path);
        }
    }
    for (const auto& update : plan.updates)
    {
        const ContentEntry& entry = update.entry;
        if (entry.type == ContentType::Files)
        {
            for (const auto& file : entry.files)
            {
                const std::string key =
                    RootName(entry.root) + "|" + JoinRelative(entry.target, file.path);
                if (!desired_paths.insert(key).second)
                {
                    plan.error = std::format("content target path conflicts with another entry: {}",
                                             JoinRelative(entry.target, file.path));
                    return plan;
                }
            }
        }
        else if (entry.type != ContentType::Archive)
        {
            const std::string key = RootName(entry.root) + "|" + entry.target;
            if (!desired_paths.insert(key).second)
            {
                plan.error = std::format("content target path conflicts with another entry: {}",
                                         entry.target);
                return plan;
            }
        }
    }
    plan.ok = true;
    return plan;
}

std::string ContentPlanSummary(const ContentPlan& plan)
{
    std::vector<std::string> items;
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

ContentStaged StageContentUpdates(const ContentPlan& plan, const std::filesystem::path& work_root,
                                  const UpdateFetchFn& fetch, const UpdateProgressFn& progress)
{
    ContentStaged staged;
    staged.removals = plan.removals;
    for (const auto& update : plan.updates)
    {
        if (update.replace)
        {
            staged.removals.push_back(update.previous);
        }
    }
    staged.unchanged = plan.unchanged;
    auto fail = [&](std::string message)
    {
        if (!staged.work_dir.empty())
        {
            core::RemoveDirectoryQuietly(staged.work_dir);
            staged.work_dir.clear();
        }
        if (progress)
        {
            progress(UpdatePhase::Failed);
        }
        staged.ok = false;
        staged.error = std::move(message);
        return staged;
    };
    if (!plan.ok)
    {
        return fail(plan.error.empty() ? "content plan is not valid" : plan.error);
    }
    if (plan.Empty())
    {
        staged.ok = true;
        return staged;
    }
    if (!fetch)
    {
        return fail("content update has no transport");
    }
    if (work_root.empty())
    {
        return fail("no content staging directory");
    }
    std::string dir_error;
    if (!core::CreateUniqueDirectory(work_root, "bof3-update-", staged.work_dir, &dir_error))
    {
        return fail(dir_error.empty() ? "could not create the content staging folder" : dir_error);
    }
    const std::filesystem::path downloads = staged.work_dir / "downloads";
    const std::filesystem::path stage_root = staged.work_dir / "stage";
    std::error_code ec;
    std::filesystem::create_directories(downloads, ec);
    std::filesystem::create_directories(stage_root, ec);
    if (ec)
    {
        return fail("could not create content staging folders");
    }
    staged.stage_root = stage_root;

    struct Job
    {
        const ContentEntry* entry = nullptr;
        const ContentFileSource* file = nullptr;
        std::string url;
        std::uint64_t size = 0U;
        std::string sha256;
        std::filesystem::path download_path;
    };

    std::vector<Job> jobs;
    for (const auto& update : plan.updates)
    {
        const ContentEntry& entry = update.entry;
        if (entry.type == ContentType::Files)
        {
            for (const auto& file : entry.files)
            {
                if (!ValidContentUrl(file.url, plan.custom) ||
                    file.size > kMaxContentDownloadBytes || !IsHex64(file.sha256))
                {
                    return fail(std::format("content entry {} has an invalid source", entry.id));
                }
                jobs.push_back(Job{.entry = &entry,
                                   .file = &file,
                                   .url = file.url,
                                   .size = file.size,
                                   .sha256 = NormalizeSha(file.sha256),
                                   .download_path = downloads / std::to_string(jobs.size())});
            }
            continue;
        }
        if (!ValidContentUrl(entry.url, plan.custom) || entry.size > kMaxContentDownloadBytes ||
            !IsHex64(entry.sha256) || entry.size == 0U)
        {
            return fail(std::format("content entry {} has an invalid source", entry.id));
        }
        std::string extension;
        if (entry.type == ContentType::Archive)
        {
            extension = ArchiveExtensionForUrl(entry.url);
            if (extension.empty())
            {
                return fail(std::format(
                    "content archive {} URL must end with .zip, .tar.gz or .tgz", entry.id));
            }
        }
        jobs.push_back(
            Job{.entry = &entry,
                .file = nullptr,
                .url = entry.url,
                .size = entry.size,
                .sha256 = NormalizeSha(entry.sha256),
                .download_path = downloads / (std::format("{}{}", jobs.size(), extension))});
    }

    if (progress)
    {
        progress(UpdatePhase::Downloading);
    }
    for (Job& job : jobs)
    {
        const std::size_t max_bytes = static_cast<std::size_t>(job.size == 0U ? 1U : job.size);
        const UpdateFetchResult response = fetch(job.url, max_bytes);
        if (!response.ok)
        {
            return fail(std::format("content download failed: {}",
                                    response.error.empty() ? job.url : response.error));
        }
        if (static_cast<std::uint64_t>(response.body.size()) != job.size)
        {
            return fail(std::format("content size mismatch for {} (expected {} bytes, got {})",
                                    job.url, job.size, response.body.size()));
        }
        const auto bytes = std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(response.body.data()), response.body.size());
        std::string write_error;
        if (!core::WriteFileAtomic(job.download_path, bytes, &write_error))
        {
            return fail(write_error.empty() ? "cannot write downloaded content" : write_error);
        }
    }
    if (progress)
    {
        progress(UpdatePhase::Verifying);
    }
    for (const Job& job : jobs)
    {
        std::uint64_t size = 0U;
        std::string digest;
        if (!HashFile(job.download_path, size, digest) || size != job.size ||
            digest != NormalizeSha(job.sha256))
        {
            return fail(std::format("downloaded content failed SHA-256 verification: {}", job.url));
        }
    }
    if (progress)
    {
        progress(UpdatePhase::Extracting);
    }

    std::set<std::string> desired;
    for (const auto& entry : plan.unchanged)
    {
        for (const auto& file : entry.files)
        {
            desired.insert(RootName(entry.root) + "|" + file.path);
        }
    }
    std::size_t job_index = 0U;
    std::uint64_t total_extracted = 0U;
    std::size_t extracted_files = 0U;
    for (const auto& update : plan.updates)
    {
        const ContentEntry& entry = update.entry;
        ContentStagedEntry staged_entry;
        staged_entry.installed.id = entry.id;
        staged_entry.installed.revision = entry.revision;
        staged_entry.installed.source_digest = SourceDigest(entry);
        staged_entry.installed.root = entry.root;
        auto add_staged_file = [&](std::string relative, const std::filesystem::path& source,
                                   std::uint64_t size, std::string sha256)
        {
            const std::string key = RootName(entry.root) + "|" + relative;
            if (!desired.insert(key).second)
            {
                return false;
            }
            if (staged_entry.files.size() >= kMaxContentFiles)
            {
                return false;
            }
            const std::filesystem::path target = stage_root / RootName(entry.root) / relative;
            std::error_code copy_ec;
            std::filesystem::create_directories(target.parent_path(), copy_ec);
            if (copy_ec)
            {
                return false;
            }
            std::filesystem::copy_file(source, target,
                                       std::filesystem::copy_options::overwrite_existing, copy_ec);
            if (copy_ec)
            {
                return false;
            }
            staged_entry.files.push_back(ContentStagedFile{.root = entry.root,
                                                           .path = relative,
                                                           .size = size,
                                                           .sha256 = NormalizeSha(sha256),
                                                           .staged_path = target});
            staged_entry.installed.files.push_back(ContentInstalledFile{
                .path = relative, .size = size, .sha256 = NormalizeSha(sha256)});
            return true;
        };

        if (entry.type == ContentType::Files || entry.type == ContentType::File ||
            entry.type == ContentType::Pk4)
        {
            for (const auto& file : entry.files)
            {
                const Job& job = jobs[job_index++];
                const std::string output = JoinRelative(entry.target, file.path);
                if (!SafeRelativePath(output) || IsProtectedContentPath(output) ||
                    !add_staged_file(output, job.download_path, job.size, job.sha256))
                {
                    return fail(std::format("cannot stage content entry {}", entry.id));
                }
            }
            if (entry.type != ContentType::Files)
            {
                const Job& job = jobs[job_index++];
                if (!SafeRelativePath(entry.target) || IsProtectedContentPath(entry.target) ||
                    !add_staged_file(entry.target, job.download_path, job.size, job.sha256))
                {
                    return fail(std::format("cannot stage content entry {}", entry.id));
                }
            }
        }
        else
        {
            const Job& job = jobs[job_index++];
            const std::filesystem::path extracted_dir = staged.work_dir / "extracted" / entry.id;
            const UpdateExtractResult extracted =
                ExtractContentArchive(job.download_path, extracted_dir);
            if (!extracted.ok)
            {
                return fail(extracted.message.empty() ? "could not extract content archive"
                                                      : extracted.message);
            }
            std::vector<std::filesystem::path> files;
            for (std::filesystem::recursive_directory_iterator it(extracted.payload_dir, ec), end;
                 !ec && it != end; it.increment(ec))
            {
                const auto status = std::filesystem::symlink_status(it->path(), ec);
                if (ec || std::filesystem::is_symlink(status))
                {
                    return fail("content archive contains an unsupported link");
                }
                if (std::filesystem::is_directory(status))
                {
                    continue;
                }
                if (!std::filesystem::is_regular_file(status))
                {
                    return fail("content archive contains an unsupported entry");
                }
                files.push_back(it->path());
            }
            if (ec)
            {
                return fail("could not enumerate extracted content archive");
            }
            if (files.empty())
            {
                return fail("content archive is empty");
            }
            std::ranges::sort(files);
            for (const auto& file : files)
            {
                const auto relative_path = file.lexically_relative(extracted.payload_dir);
                const std::string relative = relative_path.generic_string();
                if (!SafeRelativePath(relative))
                {
                    return fail("content archive contains an unsafe path");
                }
                const std::string output = JoinRelative(entry.target, relative);
                if (!SafeRelativePath(output) || IsProtectedContentPath(output))
                {
                    return fail(std::format("content archive target path is unsafe: {}", output));
                }
                std::uint64_t size = 0U;
                std::string digest;
                if (!HashFile(file, size, digest))
                {
                    return fail("could not hash extracted content file");
                }
                total_extracted += size;
                ++extracted_files;
                if (size > kMaxContentDownloadBytes ||
                    total_extracted > kMaxContentExtractedBytes ||
                    extracted_files > kMaxContentFiles)
                {
                    return fail("content archive exceeds size or file limits");
                }
                if (!add_staged_file(output, file, size, digest))
                {
                    return fail("content archive contains a duplicate or unsafe target");
                }
            }
        }
        staged.updated.push_back(std::move(staged_entry));
    }
    staged.ok = true;
    return staged;
}

namespace
{
struct Operation
{
    bool added_new = false;
    bool old_existed = false;
    std::filesystem::path destination;
    std::filesystem::path backup;
};

bool RemoveNewFile(const std::filesystem::path& destination, std::string& error)
{
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(destination, ec);
    if (ec == std::errc::no_such_file_or_directory)
    {
        return true;
    }
    if (ec || !std::filesystem::is_regular_file(status))
    {
        error = std::format("cannot roll back non-regular content file: {}", destination.string());
        return false;
    }
    std::filesystem::remove(destination, ec);
    if (ec)
    {
        error = std::format("cannot remove installed content file {}: {}", destination.string(),
                            ec.message());
        return false;
    }
    return true;
}

bool RestoreBackup(const std::filesystem::path& backup, const std::filesystem::path& destination,
                   std::string& error)
{
    std::filesystem::path parent = destination.parent_path();
    if (!parent.empty())
    {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
        if (ec)
        {
            error = std::format("cannot create content restore directory: {}", ec.message());
            return false;
        }
    }
    const std::filesystem::path temp = UniqueTempName(destination, "restore");
    std::error_code ec;
    std::filesystem::copy_file(backup, temp, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec)
    {
        error =
            std::format("cannot restore content backup {}: {}", destination.string(), ec.message());
        return false;
    }
    const auto old = UniqueTempName(destination, "replace");
    if (std::filesystem::exists(destination, ec))
    {
        std::filesystem::rename(destination, old, ec);
        if (ec)
        {
            std::filesystem::remove(temp, ec);
            error = std::format("cannot replace content file {}: {}", destination.string(),
                                ec.message());
            return false;
        }
    }
    std::filesystem::rename(temp, destination, ec);
    if (ec)
    {
        std::error_code restore_ec;
        if (std::filesystem::exists(old, restore_ec))
        {
            std::filesystem::rename(old, destination, restore_ec);
        }
        std::filesystem::remove(temp, ec);
        error =
            std::format("cannot restore content file {}: {}", destination.string(), ec.message());
        return false;
    }
    if (std::filesystem::exists(old, ec))
    {
        std::filesystem::remove(old, ec);
    }
    return true;
}

bool ApplyNewFile(const std::filesystem::path& root, std::string_view relative,
                  const std::filesystem::path& source, const std::filesystem::path& backup_dir,
                  std::uint64_t& backup_seq, std::vector<Operation>& ops, std::string& error)
{
    std::filesystem::path destination;
    if (!EnsureRegularParent(root, std::filesystem::path(relative), destination, error))
    {
        return false;
    }
    std::error_code ec;
    const auto src_status = std::filesystem::symlink_status(source, ec);
    if (ec || !std::filesystem::is_regular_file(src_status))
    {
        error = "staged content source is missing";
        return false;
    }
    const std::filesystem::path new_temp = UniqueTempName(destination, "new");
    std::filesystem::copy_file(source, new_temp, std::filesystem::copy_options::overwrite_existing,
                               ec);
    if (ec)
    {
        error = std::format("cannot stage content file {}: {}", destination.string(), ec.message());
        return false;
    }
    bool old_existed = false;
    std::filesystem::path old_temp;
    const auto dest_status = std::filesystem::symlink_status(destination, ec);
    if (!ec)
    {
        if (std::filesystem::is_symlink(dest_status) ||
            !std::filesystem::is_regular_file(dest_status))
        {
            std::filesystem::remove(new_temp, ec);
            error = std::format("content target is not a regular file: {}", destination.string());
            return false;
        }
        old_existed = true;
        old_temp = UniqueTempName(destination, "old");
        std::filesystem::rename(destination, old_temp, ec);
        if (ec)
        {
            std::filesystem::remove(new_temp, ec);
            error = std::format("cannot back up content file {}: {}", destination.string(),
                                ec.message());
            return false;
        }
    }
    else if (ec != std::errc::no_such_file_or_directory)
    {
        std::filesystem::remove(new_temp, ec);
        error = std::format("cannot inspect content destination {}: {}", destination.string(),
                            ec.message());
        return false;
    }
    std::filesystem::rename(new_temp, destination, ec);
    if (ec)
    {
        std::error_code restore_ec;
        if (old_existed)
        {
            std::filesystem::rename(old_temp, destination, restore_ec);
        }
        std::filesystem::remove(new_temp, restore_ec);
        error =
            std::format("cannot install content file {}: {}", destination.string(), ec.message());
        return false;
    }
    const std::filesystem::path backup = backup_dir / std::format("backup-{}", backup_seq++);
    if (old_existed)
    {
        if (!CopyBackupFile(old_temp, backup, error))
        {
            std::error_code undo_ec;
            std::filesystem::remove(destination, undo_ec);
            std::filesystem::rename(old_temp, destination, undo_ec);
            return false;
        }
        std::filesystem::remove(old_temp, ec);
    }
    ops.push_back(Operation{.added_new = true,
                            .old_existed = old_existed,
                            .destination = destination,
                            .backup = backup});
    return true;
}

bool RemoveOldFile(const std::filesystem::path& root, std::string_view relative,
                   const std::filesystem::path& backup_dir, std::uint64_t& backup_seq,
                   std::vector<Operation>& ops, std::string& error)
{
    if (!SafeRelativePath(relative) || IsProtectedContentPath(relative))
    {
        error = "content state path is unsafe";
        return false;
    }
    std::error_code missing_ec;
    if (root.empty() || !std::filesystem::is_directory(root, missing_ec))
    {
        return true;
    }
    std::filesystem::path destination;
    if (!EnsureRegularParent(root, std::filesystem::path(relative), destination, error))
    {
        return false;
    }
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(destination, ec);
    if (ec == std::errc::no_such_file_or_directory)
    {
        return true;
    }
    if (ec || std::filesystem::is_symlink(status) || !std::filesystem::is_regular_file(status))
    {
        error = std::format("stale content path is not a regular file: {}", destination.string());
        return false;
    }
    const std::filesystem::path old_temp = UniqueTempName(destination, "old");
    std::filesystem::rename(destination, old_temp, ec);
    if (ec)
    {
        error = std::format("cannot remove stale content file {}: {}", destination.string(),
                            ec.message());
        return false;
    }
    const std::filesystem::path backup = backup_dir / std::format("backup-{}", backup_seq++);
    if (!CopyBackupFile(old_temp, backup, error))
    {
        std::error_code restore_ec;
        std::filesystem::rename(old_temp, destination, restore_ec);
        return false;
    }
    std::filesystem::remove(old_temp, ec);
    ops.push_back(Operation{
        .added_new = false, .old_existed = true, .destination = destination, .backup = backup});
    return true;
}

ContentState BuildState(const ContentStaged& staged)
{
    ContentState state;
    state.entries = staged.unchanged;
    for (const auto& entry : staged.updated)
    {
        state.entries.push_back(entry.installed);
    }
    return state;
}

} // namespace

struct ContentTransaction::Impl
{
    std::vector<Operation> ops;
    std::filesystem::path backup_dir;
    std::filesystem::path state_file;
    bool state_existed = false;
    std::vector<std::uint8_t> old_state;
    bool active = false;
    bool finalized = false;
};

ContentTransaction::ContentTransaction() : m_impl(std::make_unique<Impl>()) {}

ContentTransaction::~ContentTransaction()
{
    if (m_impl && m_impl->active)
    {
        std::string ignored;
        (void)Rollback(ignored);
    }
}

bool ContentTransaction::Apply(const ContentStaged& staged,
                               const std::filesystem::path& install_dir,
                               const std::filesystem::path& data_dir,
                               const std::filesystem::path& state_file,
                               const std::filesystem::path& backup_dir, std::string& error)
{
    error.clear();
    if (!m_impl->ops.empty() || m_impl->active)
    {
        error = "content transaction is already active";
        return false;
    }
    if (!staged.ok)
    {
        error = staged.error.empty() ? "content staging is not valid" : staged.error;
        return false;
    }
    if (!staged.HasChanges())
    {
        return true;
    }
    if (backup_dir.empty())
    {
        error = "no content backup directory";
        return false;
    }
    m_impl->state_file = state_file;
    m_impl->backup_dir = backup_dir;
    std::error_code ec;
    if (!backup_dir.empty())
    {
        std::filesystem::create_directories(backup_dir, ec);
        if (ec)
        {
            error = std::format("cannot create content backup directory: {}", ec.message());
            return false;
        }
    }
    if (!state_file.empty())
    {
        m_impl->state_existed = std::filesystem::exists(state_file, ec);
        if (m_impl->state_existed)
        {
            std::string read_error;
            const auto bytes = core::ReadFileBytes(state_file, &read_error, kMaxBackupState);
            if (!bytes)
            {
                error = read_error.empty() ? "cannot read existing content state" : read_error;
                return false;
            }
            m_impl->old_state = *bytes;
        }
    }
    const std::filesystem::path install_root = core::NormalizeDirectoryPath(install_dir);
    const std::filesystem::path data_root = core::NormalizeDirectoryPath(data_dir);
    std::set<std::string> desired;
    for (const auto& entry : staged.unchanged)
    {
        for (const auto& file : entry.files)
        {
            desired.insert(RootName(entry.root) + "|" + file.path);
        }
    }
    for (const auto& entry : staged.updated)
    {
        for (const auto& file : entry.files)
        {
            desired.insert(RootName(entry.installed.root) + "|" + file.path);
        }
    }
    std::vector<std::pair<ContentRoot, std::string>> stale;
    std::set<std::string> seen_stale;
    for (const auto& entry : staged.removals)
    {
        for (const auto& file : entry.files)
        {
            const std::string key = RootName(entry.root) + "|" + file.path;
            if (!desired.contains(key) && seen_stale.insert(key).second)
            {
                stale.emplace_back(entry.root, file.path);
            }
        }
    }
    for (const auto& entry : staged.removals)
    {
        for (const auto& file : entry.files)
        {
            if (IsProtectedContentPath(file.path))
            {
                error = "content state refers to a protected path";
                return false;
            }
        }
    }
    m_impl->active = true;
    const auto fail_and_rollback = [&](std::string message)
    {
        error = std::move(message);
        std::string rollback_error;
        (void)Rollback(rollback_error);
        return false;
    };
    std::uint64_t backup_seq = 0U;
    for (const auto& entry : staged.updated)
    {
        const std::filesystem::path& root =
            entry.installed.root == ContentRoot::Install ? install_root : data_root;
        if (root.empty())
        {
            return fail_and_rollback("content install root is unavailable");
        }
        for (const auto& file : entry.files)
        {
            if (file.root != entry.installed.root || !SafeRelativePath(file.path) ||
                IsProtectedContentPath(file.path))
            {
                return fail_and_rollback("staged content path is unsafe");
            }
            if (!ApplyNewFile(root, file.path, file.staged_path, backup_dir, backup_seq,
                              m_impl->ops, error))
            {
                return fail_and_rollback(error);
            }
        }
    }
    for (const auto& [root_kind, relative] : stale)
    {
        const std::filesystem::path& root =
            root_kind == ContentRoot::Install ? install_root : data_root;
        if (root.empty())
        {
            return fail_and_rollback("content removal root is unavailable");
        }
        if (!RemoveOldFile(root, relative, backup_dir, backup_seq, m_impl->ops, error))
        {
            return fail_and_rollback(error);
        }
    }
    if (!state_file.empty())
    {
        const ContentState state = BuildState(staged);
        if (!SaveContentState(state_file, state, error))
        {
            return fail_and_rollback(error);
        }
    }
    m_impl->active = true;
    m_impl->finalized = false;
    return true;
}

bool ContentTransaction::Rollback(std::string& error)
{
    error.clear();
    if (!m_impl->active)
    {
        return true;
    }
    bool ok = true;
    for (auto it = m_impl->ops.rbegin(); it != m_impl->ops.rend(); ++it)
    {
        std::string op_error;
        if (it->added_new && !RemoveNewFile(it->destination, op_error))
        {
            ok = false;
            if (error.empty())
            {
                error = op_error;
            }
        }
        if (it->old_existed && !RestoreBackup(it->backup, it->destination, op_error))
        {
            ok = false;
            if (error.empty())
            {
                error = op_error;
            }
        }
    }
    if (!m_impl->state_file.empty())
    {
        if (m_impl->state_existed)
        {
            const auto bytes =
                std::span<const std::uint8_t>(m_impl->old_state.data(), m_impl->old_state.size());
            std::string state_error;
            if (!core::WriteFileAtomic(m_impl->state_file, bytes, &state_error))
            {
                ok = false;
                if (error.empty())
                {
                    error = state_error;
                }
            }
        }
        else
        {
            std::error_code ec;
            std::filesystem::remove(m_impl->state_file, ec);
            if (ec)
            {
                ok = false;
                if (error.empty())
                {
                    error = std::format("cannot remove content state: {}", ec.message());
                }
            }
        }
    }
    m_impl->ops.clear();
    m_impl->active = false;
    if (!m_impl->backup_dir.empty())
    {
        core::RemoveDirectoryQuietly(m_impl->backup_dir);
    }
    return ok;
}

void ContentTransaction::Finalize() noexcept
{
    m_impl->ops.clear();
    m_impl->active = false;
    m_impl->old_state.clear();
    m_impl->finalized = true;
    if (!m_impl->backup_dir.empty())
    {
        core::RemoveDirectoryQuietly(m_impl->backup_dir);
    }
}

} // namespace engine
