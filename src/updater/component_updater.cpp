#include "updater/component_updater.h"

#include "base/fs/fs.h"
#include "base/os/os.h"
#include "platform/net/transport.h"
#include "runtime/game_module.h"
#include "runtime/game_module_loader.h"
#include "updater/update.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <limits>
#include <optional>
#include <ranges>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace runtime
{
namespace
{
constexpr std::size_t kMaxComponentDownloadBytes = 256UZ * 1024UZ * 1024UZ;
constexpr std::size_t kMaxComponentStateBytes = 4UZ * 1024UZ * 1024UZ;
constexpr std::size_t kMaxComponentPathChars = 512UZ;
constexpr std::size_t kMaxComponentIDChars = 64UZ;
constexpr std::size_t kComponentSHA256HexChars = 64UZ;
constexpr unsigned char kComponentMinPrintableAscii = 0x20U;
constexpr std::uint64_t kMaxArchiveFileCount = 4096ULL;

constexpr std::array<std::string_view, 7> kComponentProtectedDirs{
    "saves", "mods", "mod-storage", "guides", "states", "crashes", "cache",
};
constexpr std::array<std::string_view, 8> kComponentProtectedFiles{
    "bof3.toml",         "portable.txt",          "bof3.log",
    "bof3.previous.log", "content-registry.toml", "content-state.toml",
    "update-check.txt",  kComponentStateFileName,
};

std::string ToLowerAscii(std::string_view text)
{
    std::string out(text);
    std::ranges::transform(out, out.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return out;
}

std::string NormalizeSlashes(std::string_view path)
{
    std::string out(path);
    std::ranges::replace(out, '\\', '/');
    while (out.starts_with("./"))
    {
        out.erase(0U, 2U);
    }
    return out;
}

bool IsSafeRelativePath(std::string_view raw) noexcept
{
    if (raw.empty() || raw.size() > kMaxComponentPathChars || raw.front() == '/' ||
        raw.front() == '\\' || raw.find(':') != std::string_view::npos ||
        raw.find('\0') != std::string_view::npos)
    {
        return false;
    }
    const bool bad_char = std::ranges::any_of(
        raw, [](char ch) { return static_cast<unsigned char>(ch) < kComponentMinPrintableAscii; });
    if (bad_char)
    {
        return false;
    }
    std::size_t pos = 0U;
    while (pos <= raw.size())
    {
        const std::size_t sep = raw.find_first_of("/\\", pos);
        const std::string_view seg =
            sep == std::string_view::npos ? raw.substr(pos) : raw.substr(pos, sep - pos);
        if (seg.empty() || seg == "." || seg == "..")
        {
            return false;
        }
        if (sep == std::string_view::npos)
        {
            break;
        }
        pos = sep + 1U;
    }
    return true;
}

bool IsValidComponentID(std::string_view id) noexcept
{
    if (id.empty() || id.size() > kMaxComponentIDChars)
    {
        return false;
    }
    return std::ranges::all_of(id,
                               [](unsigned char ch)
                               {
                                   return (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
                                          ch == '-' || ch == '_' || ch == '.';
                               }) &&
           id.find("..") == std::string_view::npos;
}

bool IsValidSHA256Hex(std::string_view hex) noexcept
{
    if (hex.size() != kComponentSHA256HexChars)
    {
        return false;
    }
    return std::ranges::all_of(hex, [](unsigned char ch) { return std::isxdigit(ch) != 0; });
}

std::optional<ComponentKind> ParseComponentKind(std::string_view text) noexcept
{
    const std::string lower = ToLowerAscii(text);
    if (lower == "engine")
    {
        return ComponentKind::Engine;
    }
    if (lower == "game_module" || lower == "game-module" || lower == "module")
    {
        return ComponentKind::GameModule;
    }
    if (lower == "assets" || lower == "asset")
    {
        return ComponentKind::Assets;
    }
    if (lower == "mod" || lower == "pack")
    {
        return ComponentKind::Mod;
    }
    return std::nullopt;
}

std::string DefaultDestinationFor(const ComponentEntry& entry)
{
    switch (entry.kind)
    {
    case ComponentKind::Engine:
        return std::string(ReleaseExecutableName());
    case ComponentKind::GameModule:
        return core::SharedLibraryFilename(runtime::kDefaultGameModuleStem);
    case ComponentKind::Mod:
        return entry.id + ".pk4";
    case ComponentKind::Assets:
        return {};
    }
    return {};
}

bool ReadRequiredString(const toml::table& table, std::string_view key, std::string& out,
                        std::string& error)
{
    const auto* node = table.get(key);
    if (node == nullptr || !node->is_string())
    {
        error = std::format("component field '{}' must be a string", key);
        return false;
    }
    out = node->as_string()->get();
    if (out.empty())
    {
        error = std::format("component field '{}' cannot be empty", key);
        return false;
    }
    return true;
}

bool ValidateComponentDestination(const ComponentEntry& entry, std::string& error)
{
    if (entry.is_archive && entry.destination.empty())
    {
        return true;
    }
    if (!IsSafeRelativePath(entry.destination))
    {
        error =
            std::format("component '{}' has unsafe destination '{}'", entry.id, entry.destination);
        return false;
    }
    if (entry.kind == ComponentKind::Mod)
    {
        if (entry.destination.find_first_of("/\\") != std::string::npos ||
            !ToLowerAscii(entry.destination).ends_with(".pk4"))
        {
            error = std::format("mod component '{}' destination must be a .pk4 filename", entry.id);
            return false;
        }
        return true;
    }
    if (IsProtectedComponentPath(entry.destination))
    {
        error = std::format("component '{}' cannot overwrite protected user path '{}'", entry.id,
                            entry.destination);
        return false;
    }
    if (IsForbiddenBundledMoviePath(entry.destination))
    {
        error = std::format("component '{}' cannot bundle forbidden opening movie '{}'", entry.id,
                            entry.destination);
        return false;
    }
    return true;
}

bool ApplyOptionalABIVersion(const toml::table& table, ComponentEntry& entry, std::string& error)
{
    if (const toml::node* abi_node = table.get("abi_version"); abi_node != nullptr)
    {
        const auto abi = abi_node->value<std::int64_t>();
        if (!abi || *abi <= 0 || !std::in_range<std::uint32_t>(*abi))
        {
            error = std::format("component '{}' has invalid abi_version (expected integer 1..{})",
                                entry.id, std::numeric_limits<std::uint32_t>::max());
            return false;
        }
        entry.abi_version = static_cast<std::uint32_t>(*abi);
    }
    if (entry.kind == ComponentKind::GameModule && !entry.abi_version.has_value())
    {
        error = std::format("game_module component '{}' must specify abi_version", entry.id);
        return false;
    }
    return true;
}

bool ApplyOptionalComponentFields(const toml::table& table, ComponentEntry& entry,
                                  std::string& error)
{
    if (const auto target = table["target"].value<std::string>())
    {
        entry.target = *target;
    }
    if (!ApplyOptionalABIVersion(table, entry, error))
    {
        return false;
    }
    if (const toml::node* size_node = table.get("size"); size_node != nullptr)
    {
        const auto sz = size_node->value<std::int64_t>();
        if (!sz || *sz < 0)
        {
            error = std::format("component '{}' has invalid size (expected non-negative integer)",
                                entry.id);
            return false;
        }
        entry.size = static_cast<std::uint64_t>(*sz);
    }
    if (const auto arch = table["archive"].value<bool>())
    {
        entry.is_archive = *arch;
    }
    const auto dest = table["destination"].value<std::string>();
    entry.destination = dest ? NormalizeSlashes(*dest) : DefaultDestinationFor(entry);
    return true;
}

bool ParseComponentIdentity(const toml::table& table, ComponentEntry& entry, std::string& error)
{
    std::string kind_text;
    if (!ReadRequiredString(table, "id", entry.id, error))
    {
        return false;
    }
    if (!IsValidComponentID(entry.id))
    {
        error = std::format("invalid component id '{}'", entry.id);
        return false;
    }
    if (!ReadRequiredString(table, "kind", kind_text, error))
    {
        return false;
    }
    const auto kind = ParseComponentKind(kind_text);
    if (!kind)
    {
        error = std::format("unknown component kind '{}'", kind_text);
        return false;
    }
    entry.kind = *kind;
    return true;
}

bool ParseComponentTable(const toml::table& table, std::string_view manifest_uri,
                         ComponentEntry& entry, std::string& error)
{
    std::string raw_url;
    if (!ParseComponentIdentity(table, entry, error) ||
        !ReadRequiredString(table, "version", entry.version, error) ||
        !ReadRequiredString(table, "url", raw_url, error) ||
        !ReadRequiredString(table, "sha256", entry.sha256, error))
    {
        return false;
    }
    if (!IsValidSHA256Hex(entry.sha256))
    {
        error = std::format("component '{}' has invalid sha256 digest", entry.id);
        return false;
    }
    entry.sha256 = ToLowerAscii(entry.sha256);
    entry.url =
        manifest_uri.empty() ? raw_url : platform::net::ResolveRelativeUri(manifest_uri, raw_url);
    if (!ApplyOptionalComponentFields(table, entry, error))
    {
        return false;
    }
    return ValidateComponentDestination(entry, error);
}

bool ValidateExtractedFile(const ComponentEntry& entry, std::string_view rel_path,
                           std::string& error)
{
    if (!IsSafeRelativePath(rel_path))
    {
        error = std::format("component '{}' archive contains unsafe path '{}'", entry.id, rel_path);
        return false;
    }
    if (entry.kind != ComponentKind::Mod && IsProtectedComponentPath(rel_path))
    {
        error =
            std::format("component '{}' archive touches protected path '{}'", entry.id, rel_path);
        return false;
    }
    if (entry.kind != ComponentKind::Mod && IsForbiddenBundledMoviePath(rel_path))
    {
        error = std::format("component '{}' archive contains forbidden opening movie '{}'",
                            entry.id, rel_path);
        return false;
    }
    return true;
}

bool AppendExtractedEntry(const ComponentEntry& entry, const std::filesystem::path& payload_dir,
                          const std::filesystem::directory_entry& dir_entry,
                          std::vector<ComponentStagedFile>& out, std::string& error)
{
    std::error_code ec;
    const std::filesystem::path rel = std::filesystem::relative(dir_entry.path(), payload_dir, ec);
    if (ec)
    {
        error = std::format("failed resolving relative path in '{}'", entry.id);
        return false;
    }
    const std::string rel_str = NormalizeSlashes(rel.generic_string());
    if (!ValidateExtractedFile(entry, rel_str, error))
    {
        return false;
    }
    const bool is_exec = entry.kind == ComponentKind::Engine && rel_str == ReleaseExecutableName();
    out.push_back(ComponentStagedFile{
        .kind = entry.kind,
        .relative_dest = rel_str,
        .staged_path = dir_entry.path(),
        .executable = is_exec,
    });
    return true;
}

bool CollectExtractedFiles(const ComponentEntry& entry, const std::filesystem::path& payload_dir,
                           std::vector<ComponentStagedFile>& out, std::string& error)
{
    std::error_code ec;
    std::uint64_t count = 0U;
    for (const auto& dir_entry : std::filesystem::recursive_directory_iterator(payload_dir, ec))
    {
        if (ec)
        {
            error = std::format("failed iterating extracted files for '{}'", entry.id);
            return false;
        }
        if (!dir_entry.is_regular_file(ec) || dir_entry.is_symlink(ec))
        {
            continue;
        }
        if (++count > kMaxArchiveFileCount)
        {
            error = std::format("component '{}' archive exceeds file count limit", entry.id);
            return false;
        }
        if (!AppendExtractedEntry(entry, payload_dir, dir_entry, out, error))
        {
            return false;
        }
    }
    return !out.empty();
}

bool ProbeGameModuleStaged(const ComponentEntry& entry,
                           const std::vector<ComponentStagedFile>& files,
                           const runtime::SharedLibraryOps* ops, runtime::GameModuleEdition edition,
                           std::string& error)
{
    if (entry.kind != ComponentKind::GameModule)
    {
        return true;
    }
    if (!entry.abi_version.has_value() || *entry.abi_version != runtime::kGameModuleABIVersion)
    {
        error = entry.abi_version.has_value()
                    ? std::format("game module '{}' ABI version {} does not match host ABI {}",
                                  entry.id, *entry.abi_version, runtime::kGameModuleABIVersion)
                    : std::format("game module '{}' is missing required ABI version (expected {})",
                                  entry.id, runtime::kGameModuleABIVersion);
        return false;
    }
    if (ops == nullptr)
    {
        return true;
    }
    const std::string expected_lib = core::SharedLibraryFilename(runtime::kDefaultGameModuleStem);
    const auto it = std::ranges::find_if(
        files, [&](const ComponentStagedFile& file)
        { return file.relative_dest == expected_lib || file.relative_dest == entry.destination; });
    if (it == files.end())
    {
        error = std::format("game module '{}' did not stage a shared library", entry.id);
        return false;
    }
    const runtime::GameModuleHost host{.edition = edition};
    const auto probed = runtime::LoadedGameModule::Probe(it->staged_path, host, *ops);
    if (!probed)
    {
        error = probed.error().message.empty()
                    ? std::format("game module '{}' failed ABI probe", entry.id)
                    : probed.error().message;
        return false;
    }
    return true;
}

bool PopulateStagedFiles(const ComponentEntry& entry, const std::filesystem::path& comp_dir,
                         const std::filesystem::path& dl_path,
                         std::vector<ComponentStagedFile>& files, std::string& error)
{
    if (!entry.is_archive)
    {
        files.push_back(ComponentStagedFile{
            .kind = entry.kind,
            .relative_dest = entry.destination,
            .staged_path = dl_path,
            .executable = entry.kind == ComponentKind::Engine,
        });
        return true;
    }
    const std::filesystem::path extract_dir = comp_dir / "extracted";
    const UpdateExtractResult extracted = entry.kind == ComponentKind::Engine
                                              ? ExtractUpdateArchive(dl_path, extract_dir)
                                              : ExtractContentArchive(dl_path, extract_dir);
    if (!extracted.ok)
    {
        error = std::format("extract failed for '{}': {}", entry.id, extracted.message);
        return false;
    }
    if (!CollectExtractedFiles(entry, extracted.payload_dir, files, error))
    {
        if (error.empty())
        {
            error = std::format("component '{}' archive contained no files", entry.id);
        }
        return false;
    }
    return true;
}

void NotifyProgress(const UpdateProgressFn& progress, UpdatePhase phase)
{
    if (progress)
    {
        progress(phase);
    }
}

bool DownloadAndVerifyComponent(const ComponentEntry& entry, const std::filesystem::path& comp_dir,
                                const platform::net::ITransport& transport,
                                platform::net::TransferPolicy policy,
                                const UpdateProgressFn& progress, std::filesystem::path& dl_path,
                                std::string& error)
{
    const std::size_t max_bytes = entry.size > 0U && entry.size < kMaxComponentDownloadBytes
                                      ? static_cast<std::size_t>(entry.size)
                                      : kMaxComponentDownloadBytes;
    NotifyProgress(progress, UpdatePhase::Downloading);
    const auto fetched = transport.Fetch(entry.url, max_bytes, policy);
    if (!fetched.ok)
    {
        error = std::format("download failed for '{}': {}", entry.id, fetched.error);
        return false;
    }
    NotifyProgress(progress, UpdatePhase::Verifying);
    if (!VerifySHA256(fetched.body, entry.sha256))
    {
        error = std::format("SHA-256 verification failed for '{}'", entry.id);
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(comp_dir, ec);
    if (ec)
    {
        error = std::format("could not create staging directory for '{}'", entry.id);
        return false;
    }
    dl_path = comp_dir / (entry.is_archive ? "payload.archive" : entry.destination);
    const std::span<const std::uint8_t> raw_bytes(
        reinterpret_cast<const std::uint8_t*>(fetched.body.data()), fetched.body.size());
    return core::WriteFileAtomic(dl_path, raw_bytes, &error);
}

bool StageSingleComponent(const ComponentEntry& entry, const std::filesystem::path& comp_dir,
                          const platform::net::ITransport& transport,
                          platform::net::TransferPolicy policy,
                          const runtime::SharedLibraryOps* probe_ops,
                          runtime::GameModuleEdition edition, const UpdateProgressFn& progress,
                          ComponentStagedEntry& out, std::string& error)
{
    std::filesystem::path dl_path;
    if (!DownloadAndVerifyComponent(entry, comp_dir, transport, policy, progress, dl_path, error))
    {
        return false;
    }
    out.installed = ComponentInstalled{
        .id = entry.id,
        .kind = entry.kind,
        .version = entry.version,
        .sha256 = entry.sha256,
        .files = {},
    };
    NotifyProgress(progress, UpdatePhase::Extracting);
    if (!PopulateStagedFiles(entry, comp_dir, dl_path, out.files, error) ||
        !ProbeGameModuleStaged(entry, out.files, probe_ops, edition, error))
    {
        return false;
    }
    for (const auto& file : out.files)
    {
        out.installed.files.push_back(file.relative_dest);
    }
    return true;
}

bool MatchesSelection(const ComponentEntry& entry, std::string_view target_triple,
                      std::span<const std::string_view> selected_ids,
                      std::span<const ComponentKind> selected_kinds) noexcept
{
    if (!entry.target.empty() && !target_triple.empty() && entry.target != target_triple)
    {
        return false;
    }
    if (!selected_ids.empty() && !std::ranges::contains(selected_ids, entry.id))
    {
        return false;
    }
    if (!selected_kinds.empty() && !std::ranges::contains(selected_kinds, entry.kind))
    {
        return false;
    }
    return true;
}

bool MoveFileReplace(const std::filesystem::path& src, const std::filesystem::path& dst,
                     std::string& error)
{
    std::error_code ec;
    const auto parent = dst.parent_path();
    if (!parent.empty())
    {
        std::filesystem::create_directories(parent, ec);
        if (ec)
        {
            error = std::format("could not create directory '{}'", parent.string());
            return false;
        }
    }
    std::filesystem::rename(src, dst, ec);
    if (!ec)
    {
        return true;
    }
    if (ec != std::errc::cross_device_link)
    {
        // On Windows, rename fails when overwriting an existing file; remove or copy-replace.
        const std::filesystem::path temp = dst.string() + ".tmp";
        std::error_code copy_ec;
        std::filesystem::copy_file(src, temp, std::filesystem::copy_options::overwrite_existing,
                                   copy_ec);
        if (copy_ec)
        {
            error = std::format("failed replacing '{}'", dst.string());
            return false;
        }
        std::filesystem::rename(temp, dst, copy_ec);
        if (copy_ec)
        {
            std::error_code rm_ec;
            std::filesystem::remove(dst, rm_ec);
            std::filesystem::rename(temp, dst, copy_ec);
        }
        if (copy_ec)
        {
            std::error_code rm_ec;
            std::filesystem::remove(temp, rm_ec);
            error = std::format("failed committing '{}'", dst.string());
            return false;
        }
        std::error_code rm_ec;
        std::filesystem::remove(src, rm_ec);
        return true;
    }
    std::error_code copy_ec;
    std::filesystem::copy_file(src, dst, std::filesystem::copy_options::overwrite_existing,
                               copy_ec);
    if (copy_ec)
    {
        error = std::format("failed copying '{}' to '{}'", src.string(), dst.string());
        return false;
    }
    std::error_code rm_ec;
    std::filesystem::remove(src, rm_ec);
    return true;
}

bool BackupExistingFile(const std::filesystem::path& dest, const std::filesystem::path& backup_root,
                        std::size_t index, std::vector<ComponentBackupRecord>& backups,
                        std::string& error)
{
    std::error_code ec;
    const bool existed = std::filesystem::is_regular_file(dest, ec);
    ComponentBackupRecord rec{
        .dest_path = dest,
        .backup_path = backup_root / std::format("{}.bak", index),
        .existed = existed,
    };
    if (existed)
    {
        std::filesystem::create_directories(backup_root, ec);
        if (ec)
        {
            error = "could not create component backup directory";
            return false;
        }
        if (!MoveFileReplace(dest, rec.backup_path, error))
        {
            return false;
        }
    }
    backups.push_back(std::move(rec));
    return true;
}

std::string EscapeTOML(std::string_view value)
{
    std::string out;
    out.reserve(value.size());
    for (const char ch : value)
    {
        if (ch == '\\' || ch == '"')
        {
            out.push_back('\\');
        }
        out.push_back(ch);
    }
    return out;
}

std::optional<ComponentInstalled> ParseInstalledEntry(const toml::table& tbl)
{
    ComponentInstalled inst;
    inst.id = tbl["id"].value_or(std::string{});
    if (inst.id.empty())
    {
        return std::nullopt;
    }
    inst.version = tbl["version"].value_or(std::string{});
    inst.sha256 = tbl["sha256"].value_or(std::string{});
    if (const auto kind = ParseComponentKind(tbl["kind"].value_or(std::string{})))
    {
        inst.kind = *kind;
    }
    if (const auto* files = tbl.get_as<toml::array>("files"))
    {
        for (const auto& item : *files)
        {
            if (const auto str = item.value<std::string>())
            {
                inst.files.push_back(*str);
            }
        }
    }
    return inst;
}

bool PrepareStageDirectory(const std::filesystem::path& work_root, std::string& error)
{
    if (work_root.empty())
    {
        error = "component staging directory is empty";
        return false;
    }
    std::error_code ec;
    std::filesystem::remove_all(work_root, ec);
    std::filesystem::create_directories(work_root, ec);
    if (ec)
    {
        error = "could not prepare component staging directory";
        return false;
    }
    return true;
}

bool InstallStagedFile(const ComponentStagedFile& file, const ComponentApplyRoots& roots,
                       ComponentApplyResult& result)
{
    const std::filesystem::path& base =
        file.kind == ComponentKind::Mod ? roots.mods_dir : roots.install_dir;
    if (base.empty())
    {
        result.error = "component apply root directory is empty";
        return false;
    }
    const std::filesystem::path dest = base / file.relative_dest;
    if (!BackupExistingFile(dest, roots.backup_dir, result.backups.size(), result.backups,
                            result.error))
    {
        return false;
    }
    if (!MoveFileReplace(file.staged_path, dest, result.error))
    {
        return false;
    }
    if (file.executable)
    {
        MarkExecutable(dest);
    }
    return true;
}

bool CleanupStaleModPack(const ComponentStagedEntry& entry, const ComponentApplyRoots& roots,
                         ComponentApplyResult& result)
{
    if (entry.installed.kind != ComponentKind::Mod || roots.mods_dir.empty())
    {
        return true;
    }
    const std::filesystem::path stale =
        roots.mods_dir / std::format("bof3-{}.pk4", entry.installed.id);
    const bool same_as_installed =
        std::ranges::any_of(entry.files, [&](const ComponentStagedFile& file)
                            { return (roots.mods_dir / file.relative_dest) == stale; });
    std::error_code ec;
    if (same_as_installed || !std::filesystem::is_regular_file(stale, ec))
    {
        return true;
    }
    if (!BackupExistingFile(stale, roots.backup_dir, result.backups.size(), result.backups,
                            result.error))
    {
        return false;
    }
    std::filesystem::remove(stale, ec);
    return true;
}

void RecordInstalledEntry(ComponentState& state, const ComponentInstalled& installed)
{
    const auto existing =
        std::ranges::find(state.components, installed.id, &ComponentInstalled::id);
    if (existing != state.components.end())
    {
        *existing = installed;
    }
    else
    {
        state.components.push_back(installed);
    }
}

bool ApplySingleEntry(const ComponentStagedEntry& entry, const ComponentApplyRoots& roots,
                      ComponentState& next_state, ComponentApplyResult& result)
{
    for (const auto& file : entry.files)
    {
        if (!InstallStagedFile(file, roots, result))
        {
            return false;
        }
    }
    if (!CleanupStaleModPack(entry, roots, result))
    {
        return false;
    }
    RecordInstalledEntry(next_state, entry.installed);
    result.updated_ids.push_back(entry.installed.id);
    return true;
}

ComponentApplyResult FinishRollback(ComponentApplyResult& result, const ComponentApplyRoots& roots,
                                    std::string msg)
{
    std::string rb_err;
    (void)RollbackComponentUpdate(result, roots, rb_err);
    result.ok = false;
    result.error = rb_err.empty() ? std::move(msg) : std::format("{} (rollback: {})", msg, rb_err);
    return std::move(result);
}

bool RestoreBackupRecord(const ComponentBackupRecord& record, std::string& error)
{
    std::error_code ec;
    if (record.existed)
    {
        return MoveFileReplace(record.backup_path, record.dest_path, error);
    }
    if (std::filesystem::exists(record.dest_path, ec))
    {
        std::filesystem::remove(record.dest_path, ec);
        if (ec)
        {
            error = std::format("failed removing '{}'", record.dest_path.string());
            return false;
        }
    }
    return true;
}

} // namespace

bool IsForbiddenBundledMoviePath(std::string_view relative_path) noexcept
{
    const std::string normalized = ToLowerAscii(NormalizeSlashes(relative_path));
    if (normalized.empty())
    {
        return false;
    }
    const std::size_t slash = normalized.rfind('/');
    const std::string_view name = slash == std::string_view::npos
                                      ? std::string_view(normalized)
                                      : std::string_view(normalized).substr(slash + 1U);
    if ((name.starts_with("opening-60fps") || name.starts_with("bof3-opening-60fps")) &&
        name.ends_with(".pk4"))
    {
        return true;
    }
    if (name.starts_with("opening-") && name.ends_with(".mpg"))
    {
        return true;
    }
    return normalized.find("media/movies/") != std::string_view::npos &&
           normalized.ends_with(".mpg");
}

bool IsProtectedComponentPath(std::string_view relative_path) noexcept
{
    const std::string normalized = NormalizeSlashes(relative_path);
    const std::size_t slash = normalized.find('/');
    const std::string_view first = std::string_view(normalized).substr(0U, slash);
    if (std::ranges::contains(kComponentProtectedDirs, first))
    {
        return true;
    }
    return slash == std::string_view::npos &&
           std::ranges::contains(kComponentProtectedFiles, first);
}

bool ParseComponentManifest(std::string_view toml_text, std::string_view manifest_uri,
                            ComponentManifest& out, std::string& error)
{
    out = {};
    error.clear();
    const toml::parse_result parsed = toml::parse(toml_text);
    if (!parsed)
    {
        error = std::format("invalid component manifest TOML: {}", parsed.error().description());
        return false;
    }
    const toml::table& root = parsed.table();
    const auto schema = root["schema"].value<std::int64_t>();
    const auto schema_version = root["schema_version"].value<std::int64_t>();
    const std::optional<std::int64_t> version = schema ? schema : schema_version;
    if (!version || *version != kComponentSchemaVersion)
    {
        error = "component manifest requires schema = 1";
        return false;
    }
    if (const auto channel = root["channel"].value<std::string>())
    {
        out.channel = *channel;
    }
    const auto* arr = root.get_as<toml::array>("components");
    if (arr == nullptr)
    {
        error = "component manifest requires [[components]] array";
        return false;
    }
    for (const auto& node : *arr)
    {
        if (!node.is_table())
        {
            error = "component entry must be a TOML table";
            return false;
        }
        ComponentEntry entry;
        if (!ParseComponentTable(*node.as_table(), manifest_uri, entry, error))
        {
            return false;
        }
        out.components.push_back(std::move(entry));
    }
    return true;
}

bool LoadComponentState(const std::filesystem::path& state_file, ComponentState& out,
                        std::string& error)
{
    out = {};
    error.clear();
    std::error_code ec;
    if (!std::filesystem::exists(state_file, ec))
    {
        return true;
    }
    const auto bytes = core::ReadFileBytes(state_file, &error, kMaxComponentStateBytes);
    if (!bytes)
    {
        error = std::format("could not read component state '{}'", state_file.string());
        return false;
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    const toml::parse_result parsed = toml::parse(text);
    if (!parsed)
    {
        error = std::format("invalid component state TOML: {}", parsed.error().description());
        return false;
    }
    const toml::table& root = parsed.table();
    const auto schema = root["schema"].value<std::int64_t>();
    if (!schema || *schema != kComponentSchemaVersion)
    {
        error = "component state requires schema = 1";
        return false;
    }
    const auto* arr = root.get_as<toml::array>("components");
    if (arr == nullptr)
    {
        return true;
    }
    for (const auto& node : *arr)
    {
        if (node.is_table())
        {
            if (auto inst = ParseInstalledEntry(*node.as_table()))
            {
                out.components.push_back(std::move(*inst));
            }
        }
    }
    return true;
}

bool SaveComponentState(const std::filesystem::path& state_file, const ComponentState& state,
                        std::string& error)
{
    std::ostringstream oss;
    oss << "schema = " << kComponentSchemaVersion << "\n";
    for (const auto& comp : state.components)
    {
        oss << "\n[[components]]\n"
            << "id = \"" << EscapeTOML(comp.id) << "\"\n"
            << "kind = \"" << ComponentKindName(comp.kind) << "\"\n"
            << "version = \"" << EscapeTOML(comp.version) << "\"\n"
            << "sha256 = \"" << EscapeTOML(comp.sha256) << "\"\n"
            << "files = [";
        for (std::size_t i = 0; i < comp.files.size(); ++i)
        {
            if (i > 0U)
            {
                oss << ", ";
            }
            oss << '"' << EscapeTOML(comp.files[i]) << '"';
        }
        oss << "]\n";
    }
    const std::string text = oss.str();
    const std::span<const std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(text.data()),
                                              text.size());
    return core::WriteFileAtomic(state_file, bytes, &error);
}

ComponentPlan PlanComponentUpdates(const ComponentManifest& manifest, const ComponentState& state,
                                   std::string_view target_triple,
                                   std::span<const std::string_view> selected_ids,
                                   std::span<const ComponentKind> selected_kinds)
{
    ComponentPlan plan{.ok = true, .error = {}, .updates = {}};
    for (const auto& entry : manifest.components)
    {
        if (!MatchesSelection(entry, target_triple, selected_ids, selected_kinds))
        {
            continue;
        }
        const auto existing =
            std::ranges::find(state.components, entry.id, &ComponentInstalled::id);
        if (existing != state.components.end() && existing->sha256 == entry.sha256 &&
            existing->version == entry.version)
        {
            continue;
        }
        plan.updates.push_back(entry);
    }
    return plan;
}

ComponentStaged StageComponentUpdates(const ComponentPlan& plan,
                                      const std::filesystem::path& work_root,
                                      const platform::net::ITransport& transport,
                                      platform::net::TransferPolicy policy,
                                      const runtime::SharedLibraryOps* module_probe_ops,
                                      runtime::GameModuleEdition module_edition,
                                      const UpdateProgressFn& progress)
{
    ComponentStaged staged;
    if (!plan.ok)
    {
        staged.error = plan.error.empty() ? "component plan failed" : plan.error;
        return staged;
    }
    if (!PrepareStageDirectory(work_root, staged.error))
    {
        return staged;
    }
    staged.work_dir = work_root;
    for (const auto& entry : plan.updates)
    {
        ComponentStagedEntry item;
        if (!StageSingleComponent(entry, work_root / entry.id, transport, policy, module_probe_ops,
                                  module_edition, progress, item, staged.error))
        {
            NotifyProgress(progress, UpdatePhase::Failed);
            return staged;
        }
        staged.entries.push_back(std::move(item));
    }
    NotifyProgress(progress, UpdatePhase::Ready);
    staged.ok = true;
    return staged;
}

ComponentApplyResult ApplyComponentUpdates(const ComponentStaged& staged,
                                           const ComponentApplyRoots& roots)
{
    ComponentApplyResult result;
    if (!staged.ok)
    {
        result.error = staged.error.empty() ? "component staging failed" : staged.error;
        return result;
    }
    std::error_code ec;
    result.had_previous_state = std::filesystem::exists(roots.state_file, ec);
    if (!LoadComponentState(roots.state_file, result.previous_state, result.error))
    {
        return result;
    }
    ComponentState next_state = result.previous_state;
    std::filesystem::remove_all(roots.backup_dir, ec);
    std::filesystem::create_directories(roots.backup_dir, ec);
    for (const auto& entry : staged.entries)
    {
        if (!ApplySingleEntry(entry, roots, next_state, result))
        {
            return FinishRollback(result, roots, result.error);
        }
    }
    if (!roots.state_file.empty() &&
        !SaveComponentState(roots.state_file, next_state, result.error))
    {
        return FinishRollback(result, roots, result.error);
    }
    result.ok = true;
    return result;
}

bool RollbackComponentUpdate(const ComponentApplyResult& applied, const ComponentApplyRoots& roots,
                             std::string& error)
{
    error.clear();
    bool ok = true;
    for (const auto& record : std::ranges::reverse_view(applied.backups))
    {
        if (!RestoreBackupRecord(record, error))
        {
            ok = false;
        }
    }
    if (roots.state_file.empty())
    {
        return ok;
    }
    if (!applied.had_previous_state)
    {
        std::error_code ec;
        std::filesystem::remove(roots.state_file, ec);
        return ok;
    }
    std::string st_err;
    if (!SaveComponentState(roots.state_file, applied.previous_state, st_err))
    {
        error = error.empty() ? st_err : error;
        return false;
    }
    return ok;
}

} // namespace runtime
