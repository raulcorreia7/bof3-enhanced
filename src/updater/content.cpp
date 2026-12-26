#include "updater/content.h"

#include "base/fs/fs.h"
#include "base/math/sha256.h"
#include "base/memory/string_map.h"
#include "base/os/os.h"
#include "base/text/strings.h"
#include "updater/update.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <iterator>
#include <memory>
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
constexpr std::size_t kMaxBackupState = 16UZ * 1024UZ * 1024UZ;
constexpr std::size_t kMaxStateFiles = 65536U;
constexpr std::size_t kContentSHA256HexChars = 64U;
constexpr unsigned char kContentMinPrintableAscii = 0x20U;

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

bool ValidBasicHttpsURL(std::string_view url) noexcept
{
    return IsAllowedUpdateURL(url, true);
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

std::string RootName(ContentRoot root)
{
    return root == ContentRoot::Install ? "install" : "data";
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

std::string NormalizeSha(std::string_view sha)
{
    return core::LowerAscii(core::TrimAscii(sha));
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

std::string ArchiveExtensionForURL(std::string_view url)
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
    return {destination.string() + std::format(".bof3-content-{}-{}", tag, seq)};
}

bool ValidateContentRoot(const std::filesystem::path& root, std::string& error)
{
    std::error_code ec;
    const auto root_status = std::filesystem::status(root, ec);
    if (ec || !std::filesystem::is_directory(root_status))
    {
        error = std::format("content target root does not exist: {}", root.string());
        return false;
    }
    return true;
}

bool EnsureParentComponent(const std::filesystem::path& current, std::string& error)
{
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(current, ec);
    if (!ec)
    {
        if (std::filesystem::is_symlink(status) || !std::filesystem::is_directory(status))
        {
            error = std::format("content target parent is not a directory: {}", current.string());
            return false;
        }
        return true;
    }
    if (ec == std::errc::no_such_file_or_directory)
    {
        std::filesystem::create_directory(current, ec);
        if (ec)
        {
            error = std::format("cannot create content directory {}: {}", current.string(),
                                ec.message());
            return false;
        }
        return true;
    }
    error = std::format("cannot inspect content directory {}: {}", current.string(), ec.message());
    return false;
}

bool EnsureRegularParent(const std::filesystem::path& root, const std::filesystem::path& relative,
                         std::filesystem::path& destination, std::string& error)
{
    if (!SafeRelativePath(relative.generic_string()))
    {
        error = "content path is unsafe";
        return false;
    }
    if (!ValidateContentRoot(root, error))
    {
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
        if (!EnsureParentComponent(current, error))
        {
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

struct StageJob
{
    const ContentEntry* entry = nullptr;
    const ContentFileSource* file = nullptr;
    std::string url;
    std::uint64_t size = 0U;
    std::string sha256;
    std::filesystem::path download_path;
};

struct ArchiveTotals
{
    std::uint64_t extracted_bytes = 0U;
    std::size_t files = 0U;
};

struct StageFileTarget
{
    const ContentEntry* entry = nullptr;
    ContentStagedEntry* staged_entry = nullptr;
    const std::filesystem::path* stage_root = nullptr;
    std::unordered_set<std::string>* desired = nullptr;
};

struct StageSession
{
    ContentStaged staged;
    const UpdateProgressFn* progress = nullptr;

    ContentStaged Fail(std::string message)
    {
        if (!staged.work_dir.empty())
        {
            core::RemoveDirectoryQuietly(staged.work_dir);
            staged.work_dir.clear();
        }
        if (progress != nullptr && *progress)
        {
            (*progress)(UpdatePhase::Failed);
        }
        staged.ok = false;
        staged.error = std::move(message);
        return staged;
    }
};

void CollectStageRemovals(const ContentPlan& plan, std::vector<ContentInstalledEntry>& removals)
{
    removals = plan.removals;
    for (const auto& update : plan.updates)
    {
        if (update.replace)
        {
            removals.push_back(update.previous);
        }
    }
}

bool InitializeStage(const std::filesystem::path& work_root, ContentStaged& staged,
                     std::string& error)
{
    if (!core::CreateUniqueDirectory(work_root, "bof3-update-", staged.work_dir, &error))
    {
        if (error.empty())
        {
            error = "could not create the content staging folder";
        }
        return false;
    }
    const std::filesystem::path downloads = staged.work_dir / "downloads";
    const std::filesystem::path stage_root = staged.work_dir / "stage";
    std::error_code ec;
    std::filesystem::create_directories(downloads, ec);
    std::filesystem::create_directories(stage_root, ec);
    if (ec)
    {
        error = "could not create content staging folders";
        return false;
    }
    staged.stage_root = stage_root;
    return true;
}

bool AppendFileJobs(const ContentEntry& entry, bool custom_source,
                    const std::filesystem::path& downloads, std::vector<StageJob>& jobs,
                    std::string& error)
{
    for (const auto& file : entry.files)
    {
        if (!ValidContentURL(file.url, custom_source) || file.size > kMaxContentDownloadBytes ||
            !core::IsHexDigest(file.sha256, kContentSHA256HexChars, true))
        {
            error = std::format("content entry {} has an invalid source", entry.id);
            return false;
        }
        jobs.push_back(StageJob{.entry = &entry,
                                .file = &file,
                                .url = file.url,
                                .size = file.size,
                                .sha256 = NormalizeSha(file.sha256),
                                .download_path = downloads / std::to_string(jobs.size())});
    }
    return true;
}

bool AppendSingleJob(const ContentEntry& entry, bool custom_source,
                     const std::filesystem::path& downloads, std::vector<StageJob>& jobs,
                     std::string& error)
{
    if (!ValidContentURL(entry.url, custom_source) || entry.size > kMaxContentDownloadBytes ||
        !core::IsHexDigest(entry.sha256, kContentSHA256HexChars, true) || entry.size == 0U)
    {
        error = std::format("content entry {} has an invalid source", entry.id);
        return false;
    }
    std::string extension;
    if (entry.type == ContentType::Archive)
    {
        extension = ArchiveExtensionForURL(entry.url);
        if (extension.empty())
        {
            error =
                std::format("content archive {} URL must end with .zip, .tar.gz or .tgz", entry.id);
            return false;
        }
    }
    jobs.push_back(
        StageJob{.entry = &entry,
                 .file = nullptr,
                 .url = entry.url,
                 .size = entry.size,
                 .sha256 = NormalizeSha(entry.sha256),
                 .download_path = downloads / std::format("{}{}", jobs.size(), extension)});
    return true;
}

bool BuildStageJobs(const ContentPlan& plan, const std::filesystem::path& downloads,
                    std::vector<StageJob>& jobs, std::string& error)
{
    for (const auto& update : plan.updates)
    {
        const ContentEntry& entry = update.entry;
        if (entry.type == ContentType::Files)
        {
            if (!AppendFileJobs(entry, plan.custom, downloads, jobs, error))
            {
                return false;
            }
            continue;
        }
        if (!AppendSingleJob(entry, plan.custom, downloads, jobs, error))
        {
            return false;
        }
    }
    return true;
}

bool DownloadJob(const StageJob& job, const UpdateFetchFn& fetch, std::string& error)
{
    const auto max_bytes = static_cast<std::size_t>(job.size == 0U ? 1U : job.size);
    const UpdateFetchResult response = fetch(job.url, max_bytes);
    if (!response.ok)
    {
        error = std::format("content download failed: {}",
                            response.error.empty() ? job.url : response.error);
        return false;
    }
    if (static_cast<std::uint64_t>(response.body.size()) != job.size)
    {
        error = std::format("content size mismatch for {} (expected {} bytes, got {})", job.url,
                            job.size, response.body.size());
        return false;
    }
    const auto bytes = std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(response.body.data()), response.body.size());
    std::string write_error;
    if (!core::WriteFileAtomic(job.download_path, bytes, &write_error))
    {
        error = write_error.empty() ? "cannot write downloaded content" : write_error;
        return false;
    }
    return true;
}

bool DownloadJobs(const std::vector<StageJob>& jobs, const UpdateFetchFn& fetch, std::string& error)
{
    for (const StageJob& job : jobs)
    {
        if (!DownloadJob(job, fetch, error))
        {
            return false;
        }
    }
    return true;
}

bool VerifyJobs(const std::vector<StageJob>& jobs, std::string& error)
{
    for (const StageJob& job : jobs)
    {
        std::uint64_t size = 0U;
        std::string digest;
        if (!HashFile(job.download_path, size, digest) || size != job.size ||
            digest != NormalizeSha(job.sha256))
        {
            error = std::format("downloaded content failed SHA-256 verification: {}", job.url);
            return false;
        }
    }
    return true;
}

bool RunDownloadAndVerify(const std::vector<StageJob>& jobs, const UpdateFetchFn& fetch,
                          const UpdateProgressFn& progress, std::string& error)
{
    if (progress)
    {
        progress(UpdatePhase::Downloading);
    }
    if (!DownloadJobs(jobs, fetch, error))
    {
        return false;
    }
    if (progress)
    {
        progress(UpdatePhase::Verifying);
    }
    return VerifyJobs(jobs, error);
}

void CollectDesiredPaths(const std::vector<ContentInstalledEntry>& unchanged,
                         std::unordered_set<std::string>& desired)
{
    for (const auto& entry : unchanged)
    {
        for (const auto& file : entry.files)
        {
            desired.insert(RootName(entry.root) + "|" + file.path);
        }
    }
}

bool AddStagedFile(const StageFileTarget& target, const std::string& relative,
                   const std::filesystem::path& source, std::uint64_t size,
                   const std::string& sha256)
{
    const ContentEntry& entry = *target.entry;
    const std::string key = RootName(entry.root) + "|" + relative;
    if (!target.desired->insert(key).second)
    {
        return false;
    }
    if (target.staged_entry->files.size() >= kMaxContentFiles)
    {
        return false;
    }
    const std::filesystem::path staged_path = *target.stage_root / RootName(entry.root) / relative;
    std::error_code copy_ec;
    std::filesystem::create_directories(staged_path.parent_path(), copy_ec);
    if (copy_ec)
    {
        return false;
    }
    std::filesystem::copy_file(source, staged_path,
                               std::filesystem::copy_options::overwrite_existing, copy_ec);
    if (copy_ec)
    {
        return false;
    }
    const std::string normalized = NormalizeSha(sha256);
    target.staged_entry->files.push_back(ContentStagedFile{.root = entry.root,
                                                           .path = relative,
                                                           .size = size,
                                                           .sha256 = normalized,
                                                           .staged_path = staged_path});
    target.staged_entry->installed.files.push_back(
        ContentInstalledFile{.path = relative, .size = size, .sha256 = normalized});
    return true;
}

bool StageLooseEntry(const ContentEntry& entry, const std::vector<StageJob>& jobs,
                     std::size_t& job_index, const StageFileTarget& target, std::string& error)
{
    if (entry.type == ContentType::Files)
    {
        for (const auto& file : entry.files)
        {
            if (job_index >= jobs.size())
            {
                error = std::format("cannot stage content entry {}", entry.id);
                return false;
            }
            const StageJob& job = jobs[job_index++];
            const std::string output = JoinRelative(entry.target, file.path);
            if (!SafeRelativePath(output) || IsProtectedContentPath(output) ||
                !AddStagedFile(target, output, job.download_path, job.size, job.sha256))
            {
                error = std::format("cannot stage content entry {}", entry.id);
                return false;
            }
        }
    }
    else
    {
        if (job_index >= jobs.size())
        {
            error = std::format("cannot stage content entry {}", entry.id);
            return false;
        }
        const StageJob& job = jobs[job_index++];
        if (!SafeRelativePath(entry.target) || IsProtectedContentPath(entry.target) ||
            !AddStagedFile(target, entry.target, job.download_path, job.size, job.sha256))
        {
            error = std::format("cannot stage content entry {}", entry.id);
            return false;
        }
    }
    return true;
}

bool EnumerateArchiveFiles(const std::filesystem::path& payload_dir,
                           std::vector<std::filesystem::path>& files, std::string& error)
{
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(payload_dir, ec), end; !ec && it != end;
         it.increment(ec))
    {
        const auto status = std::filesystem::symlink_status(it->path(), ec);
        if (ec || std::filesystem::is_symlink(status))
        {
            error = "content archive contains an unsupported link";
            return false;
        }
        if (std::filesystem::is_directory(status))
        {
            continue;
        }
        if (!std::filesystem::is_regular_file(status))
        {
            error = "content archive contains an unsupported entry";
            return false;
        }
        files.push_back(it->path());
    }
    if (ec)
    {
        error = "could not enumerate extracted content archive";
        return false;
    }
    if (files.empty())
    {
        error = "content archive is empty";
        return false;
    }
    std::ranges::sort(files);
    return true;
}

bool StageExtractedFile(const ContentEntry& entry, const std::filesystem::path& payload_dir,
                        const std::filesystem::path& file, const StageFileTarget& target,
                        ArchiveTotals& totals, std::string& error)
{
    const auto relative_path = file.lexically_relative(payload_dir);
    const std::string relative = relative_path.generic_string();
    if (!SafeRelativePath(relative))
    {
        error = "content archive contains an unsafe path";
        return false;
    }
    const std::string output = JoinRelative(entry.target, relative);
    if (!SafeRelativePath(output) || IsProtectedContentPath(output))
    {
        error = std::format("content archive target path is unsafe: {}", output);
        return false;
    }
    std::uint64_t size = 0U;
    std::string digest;
    if (!HashFile(file, size, digest))
    {
        error = "could not hash extracted content file";
        return false;
    }
    totals.extracted_bytes += size;
    ++totals.files;
    if (size > kMaxContentDownloadBytes || totals.extracted_bytes > kMaxContentExtractedBytes ||
        totals.files > kMaxContentFiles)
    {
        error = "content archive exceeds size or file limits";
        return false;
    }
    if (!AddStagedFile(target, output, file, size, digest))
    {
        error = "content archive contains a duplicate or unsafe target";
        return false;
    }
    return true;
}

bool StageArchiveEntry(const ContentEntry& entry, const StageJob& job,
                       const std::filesystem::path& work_dir, const StageFileTarget& target,
                       ArchiveTotals& totals, std::string& error)
{
    const std::filesystem::path extracted_dir = work_dir / "extracted" / entry.id;
    const UpdateExtractResult extracted = ExtractContentArchive(job.download_path, extracted_dir);
    if (!extracted.ok)
    {
        error = extracted.message.empty() ? "could not extract content archive" : extracted.message;
        return false;
    }
    std::vector<std::filesystem::path> files;
    if (!EnumerateArchiveFiles(extracted.payload_dir, files, error))
    {
        return false;
    }
    for (const auto& file : files)
    {
        if (!StageExtractedFile(entry, extracted.payload_dir, file, target, totals, error))
        {
            return false;
        }
    }
    return true;
}

bool StageUpdatedEntry(const ContentEntry& entry, const std::vector<StageJob>& jobs,
                       std::size_t& job_index, const std::filesystem::path& work_dir,
                       const std::filesystem::path& stage_root,
                       std::unordered_set<std::string>& desired, ArchiveTotals& totals,
                       ContentStagedEntry& staged_entry, std::string& error)
{
    staged_entry.installed.id = entry.id;
    staged_entry.installed.revision = entry.revision;
    staged_entry.installed.source_digest = SourceDigest(entry);
    staged_entry.installed.root = entry.root;
    const StageFileTarget target{
        .entry = &entry,
        .staged_entry = &staged_entry,
        .stage_root = &stage_root,
        .desired = &desired,
    };
    if (entry.type == ContentType::Files || entry.type == ContentType::File ||
        entry.type == ContentType::Pk4)
    {
        return StageLooseEntry(entry, jobs, job_index, target, error);
    }
    return StageArchiveEntry(entry, jobs[job_index++], work_dir, target, totals, error);
}

bool StageAllUpdates(const ContentPlan& plan, const std::vector<StageJob>& jobs,
                     ContentStaged& staged, std::unordered_set<std::string>& desired,
                     std::size_t& job_index, ArchiveTotals& totals, std::string& error)
{
    for (const auto& update : plan.updates)
    {
        ContentStagedEntry staged_entry;
        if (!StageUpdatedEntry(update.entry, jobs, job_index, staged.work_dir, staged.stage_root,
                               desired, totals, staged_entry, error))
        {
            return false;
        }
        staged.updated.push_back(std::move(staged_entry));
    }
    return true;
}

bool StagePlan(const ContentPlan& plan, const std::filesystem::path& work_root,
               const UpdateFetchFn& fetch, const UpdateProgressFn& progress, ContentStaged& staged,
               std::string& error)
{
    if (!InitializeStage(work_root, staged, error))
    {
        return false;
    }
    const std::filesystem::path downloads = staged.work_dir / "downloads";
    std::vector<StageJob> jobs;
    if (!BuildStageJobs(plan, downloads, jobs, error))
    {
        return false;
    }
    if (!RunDownloadAndVerify(jobs, fetch, progress, error))
    {
        return false;
    }
    if (progress)
    {
        progress(UpdatePhase::Extracting);
    }
    std::unordered_set<std::string> desired;
    CollectDesiredPaths(plan.unchanged, desired);
    std::size_t job_index = 0U;
    ArchiveTotals totals;
    return StageAllUpdates(plan, jobs, staged, desired, job_index, totals, error);
}

ContentStaged StageContentUpdates(const ContentPlan& plan, const std::filesystem::path& work_root,
                                  const UpdateFetchFn& fetch, const UpdateProgressFn& progress)
{
    StageSession session{};
    session.progress = &progress;
    ContentStaged& staged = session.staged;
    CollectStageRemovals(plan, staged.removals);
    staged.unchanged = plan.unchanged;
    if (!plan.ok)
    {
        return session.Fail(plan.error.empty() ? "content plan is not valid" : plan.error);
    }
    if (plan.Empty())
    {
        staged.ok = true;
        return staged;
    }
    if (!fetch)
    {
        return session.Fail("content update has no transport");
    }
    if (work_root.empty())
    {
        return session.Fail("no content staging directory");
    }
    std::string error;
    if (!StagePlan(plan, work_root, fetch, progress, staged, error))
    {
        return session.Fail(error);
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

bool EnsureRestoreParent(const std::filesystem::path& destination, std::string& error)
{
    const std::filesystem::path parent = destination.parent_path();
    if (parent.empty())
    {
        return true;
    }
    std::error_code ec;
    std::filesystem::create_directories(parent, ec);
    if (ec)
    {
        error = std::format("cannot create content restore directory: {}", ec.message());
        return false;
    }
    return true;
}

bool ReplaceWithRestoreFile(const std::filesystem::path& temp, const std::filesystem::path& old,
                            const std::filesystem::path& destination, std::string& error)
{
    std::error_code ec;
    if (std::filesystem::exists(destination, ec))
    {
        std::filesystem::rename(destination, old, ec);
        if (ec)
        {
            std::error_code cleanup_ec;
            std::filesystem::remove(temp, cleanup_ec);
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
        std::filesystem::remove(temp, restore_ec);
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

bool RestoreBackup(const std::filesystem::path& backup, const std::filesystem::path& destination,
                   std::string& error)
{
    if (!EnsureRestoreParent(destination, error))
    {
        return false;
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
    return ReplaceWithRestoreFile(temp, old, destination, error);
}

bool PrepareNewTemp(const std::filesystem::path& source, const std::filesystem::path& destination,
                    std::filesystem::path& new_temp, std::string& error)
{
    std::error_code ec;
    const auto src_status = std::filesystem::symlink_status(source, ec);
    if (ec || !std::filesystem::is_regular_file(src_status))
    {
        error = "staged content source is missing";
        return false;
    }
    new_temp = UniqueTempName(destination, "new");
    std::filesystem::copy_file(source, new_temp, std::filesystem::copy_options::overwrite_existing,
                               ec);
    if (ec)
    {
        error = std::format("cannot stage content file {}: {}", destination.string(), ec.message());
        return false;
    }
    return true;
}

bool MoveOldFileAside(const std::filesystem::path& destination,
                      const std::filesystem::path& new_temp, bool& old_existed,
                      std::filesystem::path& old_temp, std::string& error)
{
    std::error_code ec;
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
            std::error_code cleanup_ec;
            std::filesystem::remove(new_temp, cleanup_ec);
            error = std::format("cannot back up content file {}: {}", destination.string(),
                                ec.message());
            return false;
        }
        return true;
    }
    if (ec != std::errc::no_such_file_or_directory)
    {
        std::error_code cleanup_ec;
        std::filesystem::remove(new_temp, cleanup_ec);
        error = std::format("cannot inspect content destination {}: {}", destination.string(),
                            ec.message());
        return false;
    }
    return true;
}

bool InstallNewFile(const std::filesystem::path& new_temp, const std::filesystem::path& destination,
                    bool old_existed, const std::filesystem::path& old_temp, std::string& error)
{
    std::error_code ec;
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
    return true;
}

bool CommitNewBackup(const std::filesystem::path& destination,
                     const std::filesystem::path& old_temp, bool old_existed,
                     const std::filesystem::path& backup_dir, std::uint64_t& backup_seq,
                     std::filesystem::path& backup, std::string& error)
{
    backup = backup_dir / std::format("backup-{}", backup_seq++);
    if (old_existed)
    {
        if (!CopyBackupFile(old_temp, backup, error))
        {
            std::error_code undo_ec;
            std::filesystem::remove(destination, undo_ec);
            std::filesystem::rename(old_temp, destination, undo_ec);
            return false;
        }
        std::error_code ec;
        std::filesystem::remove(old_temp, ec);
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
    std::filesystem::path new_temp;
    if (!PrepareNewTemp(source, destination, new_temp, error))
    {
        return false;
    }
    bool old_existed = false;
    std::filesystem::path old_temp;
    if (!MoveOldFileAside(destination, new_temp, old_existed, old_temp, error))
    {
        return false;
    }
    if (!InstallNewFile(new_temp, destination, old_existed, old_temp, error))
    {
        return false;
    }
    std::filesystem::path backup;
    if (!CommitNewBackup(destination, old_temp, old_existed, backup_dir, backup_seq, backup, error))
    {
        return false;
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
    if (!std::filesystem::is_directory(root, missing_ec))
    {
        return true;
    }
    const std::filesystem::path candidate = root / std::filesystem::path(relative);
    std::error_code probe_ec;
    (void)std::filesystem::symlink_status(candidate, probe_ec);
    if (probe_ec == std::errc::no_such_file_or_directory)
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

namespace
{
bool PrepareApplyBackupDir(const std::filesystem::path& backup_dir, std::string& error)
{
    std::error_code ec;
    std::filesystem::create_directories(backup_dir, ec);
    if (ec)
    {
        error = std::format("cannot create content backup directory: {}", ec.message());
        return false;
    }
    return true;
}

bool ReadExistingState(const std::filesystem::path& state_file, bool& state_existed,
                       std::vector<std::uint8_t>& old_state, std::string& error)
{
    std::error_code ec;
    state_existed = std::filesystem::exists(state_file, ec);
    if (!state_existed)
    {
        return true;
    }
    std::string read_error;
    const auto bytes = core::ReadFileBytes(state_file, &read_error, kMaxBackupState);
    if (!bytes)
    {
        error = read_error.empty() ? "cannot read existing content state" : read_error;
        return false;
    }
    old_state = *bytes;
    return true;
}

void BuildApplyDesiredPaths(const ContentStaged& staged, core::memory::StringSet& desired)
{
    std::size_t total = 0U;
    for (const auto& entry : staged.unchanged)
    {
        total += entry.files.size();
    }
    for (const auto& entry : staged.updated)
    {
        total += entry.files.size();
    }
    desired.reserve(total);
    std::string key;
    for (const auto& entry : staged.unchanged)
    {
        const std::string root = RootName(entry.root);
        for (const auto& file : entry.files)
        {
            key.assign(root);
            key.push_back('|');
            key.append(file.path);
            desired.insert(key);
        }
    }
    for (const auto& entry : staged.updated)
    {
        const std::string root = RootName(entry.installed.root);
        for (const auto& file : entry.files)
        {
            key.assign(root);
            key.push_back('|');
            key.append(file.path);
            desired.insert(key);
        }
    }
}

void CollectStalePaths(const ContentStaged& staged, const core::memory::StringSet& desired,
                       std::vector<std::pair<ContentRoot, std::string>>& stale)
{
    core::memory::StringSet seen_stale;
    std::string key;
    for (const auto& entry : staged.removals)
    {
        const std::string root = RootName(entry.root);
        for (const auto& file : entry.files)
        {
            key.assign(root);
            key.push_back('|');
            key.append(file.path);
            if (!desired.contains(key) && seen_stale.insert(key).second)
            {
                stale.emplace_back(entry.root, file.path);
            }
        }
    }
}

bool ValidateRemovalPaths(const ContentStaged& staged, std::string& error)
{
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
    return true;
}

bool ApplyUpdatedEntry(const ContentStagedEntry& entry, const std::filesystem::path& install_root,
                       const std::filesystem::path& data_root,
                       const std::filesystem::path& backup_dir, std::uint64_t& backup_seq,
                       std::vector<Operation>& ops, std::string& error)
{
    const std::filesystem::path& root =
        entry.installed.root == ContentRoot::Install ? install_root : data_root;
    if (root.empty())
    {
        error = "content install root is unavailable";
        return false;
    }
    for (const auto& file : entry.files)
    {
        if (file.root != entry.installed.root || !SafeRelativePath(file.path) ||
            IsProtectedContentPath(file.path))
        {
            error = "staged content path is unsafe";
            return false;
        }
        if (!ApplyNewFile(root, file.path, file.staged_path, backup_dir, backup_seq, ops, error))
        {
            return false;
        }
    }
    return true;
}

bool ApplyUpdatedFiles(const ContentStaged& staged, const std::filesystem::path& install_root,
                       const std::filesystem::path& data_root,
                       const std::filesystem::path& backup_dir, std::uint64_t& backup_seq,
                       std::vector<Operation>& ops, std::string& error)
{
    for (const auto& entry : staged.updated)
    {
        if (!ApplyUpdatedEntry(entry, install_root, data_root, backup_dir, backup_seq, ops, error))
        {
            return false;
        }
    }
    return true;
}

bool RemoveStaleFiles(const std::vector<std::pair<ContentRoot, std::string>>& stale,
                      const std::filesystem::path& install_root,
                      const std::filesystem::path& data_root,
                      const std::filesystem::path& backup_dir, std::uint64_t& backup_seq,
                      std::vector<Operation>& ops, std::string& error)
{
    for (const auto& [root_kind, relative] : stale)
    {
        const std::filesystem::path& root =
            root_kind == ContentRoot::Install ? install_root : data_root;
        if (root.empty())
        {
            error = "content removal root is unavailable";
            return false;
        }
        if (!RemoveOldFile(root, relative, backup_dir, backup_seq, ops, error))
        {
            return false;
        }
    }
    return true;
}

bool SaveTransactionState(const std::filesystem::path& state_file, const ContentStaged& staged,
                          std::string& error)
{
    if (state_file.empty())
    {
        return true;
    }
    const ContentState state = BuildState(staged);
    return SaveContentState(state_file, state, error);
}

bool RollbackOperation(const Operation& op, std::string& error)
{
    bool ok = true;
    std::string op_error;
    if (op.added_new && !RemoveNewFile(op.destination, op_error))
    {
        ok = false;
        if (error.empty())
        {
            error = op_error;
        }
    }
    if (op.old_existed && !RestoreBackup(op.backup, op.destination, op_error))
    {
        ok = false;
        if (error.empty())
        {
            error = op_error;
        }
    }
    return ok;
}

bool RestoreRollbackState(const std::filesystem::path& state_file, bool state_existed,
                          const std::vector<std::uint8_t>& old_state, std::string& error)
{
    if (state_existed)
    {
        const auto bytes = std::span<const std::uint8_t>(old_state.data(), old_state.size());
        std::string state_error;
        if (!core::WriteFileAtomic(state_file, bytes, &state_error))
        {
            if (error.empty())
            {
                error = state_error;
            }
            return false;
        }
        return true;
    }
    std::error_code ec;
    std::filesystem::remove(state_file, ec);
    if (ec)
    {
        if (error.empty())
        {
            error = std::format("cannot remove content state: {}", ec.message());
        }
        return false;
    }
    return true;
}

bool ApplyTransactionFiles(const ContentStaged& staged, const std::filesystem::path& state_file,
                           const std::filesystem::path& backup_dir,
                           const std::filesystem::path& install_root,
                           const std::filesystem::path& data_root, std::vector<Operation>& ops,
                           std::string& error)
{
    core::memory::StringSet desired;
    BuildApplyDesiredPaths(staged, desired);
    std::vector<std::pair<ContentRoot, std::string>> stale;
    CollectStalePaths(staged, desired, stale);
    std::uint64_t backup_seq = 0U;
    if (!ApplyUpdatedFiles(staged, install_root, data_root, backup_dir, backup_seq, ops, error))
    {
        return false;
    }
    if (!RemoveStaleFiles(stale, install_root, data_root, backup_dir, backup_seq, ops, error))
    {
        return false;
    }
    return SaveTransactionState(state_file, staged, error);
}
} // namespace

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
    if (!PrepareApplyBackupDir(backup_dir, error))
    {
        return false;
    }
    if (!state_file.empty() &&
        !ReadExistingState(state_file, m_impl->state_existed, m_impl->old_state, error))
    {
        return false;
    }
    if (!ValidateRemovalPaths(staged, error))
    {
        return false;
    }
    const std::filesystem::path install_root = core::NormalizeDirectoryPath(install_dir);
    const std::filesystem::path data_root = core::NormalizeDirectoryPath(data_dir);
    m_impl->active = true;
    if (!ApplyTransactionFiles(staged, state_file, backup_dir, install_root, data_root, m_impl->ops,
                               error))
    {
        std::string rollback_error;
        (void)Rollback(rollback_error);
        return false;
    }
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
    for (auto& op : std::ranges::reverse_view(m_impl->ops))
    {
        if (!RollbackOperation(op, error))
        {
            ok = false;
        }
    }
    if (!m_impl->state_file.empty() &&
        !RestoreRollbackState(m_impl->state_file, m_impl->state_existed, m_impl->old_state, error))
    {
        ok = false;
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
    if (!m_impl->backup_dir.empty())
    {
        core::RemoveDirectoryQuietly(m_impl->backup_dir);
    }
}

} // namespace runtime
