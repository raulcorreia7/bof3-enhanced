#include "engine/core/fs/fs.h"
#include "engine/core/memory/string_map.h"
#include "engine/core/text/strings.h"
#include "engine/platform/os/os.h"
#include "engine/updater/content.h"
#include "engine/updater/content_internal.h"
#include "engine/updater/update.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <iterator>
#include <memory>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{
using detail::HashFile;
using detail::IsProtectedContentPath;
using detail::JoinRelative;
using detail::kContentSHA256HexChars;
using detail::NormalizeSha;
using detail::RootName;
using detail::SafeRelativePath;
using detail::SourceDigest;
using detail::ValidContentURL;

constexpr std::size_t kMaxBackupState = 16UZ * 1024UZ * 1024UZ;

std::string ArchiveExtensionForURL(std::string_view url)
{
    const std::size_t end = url.find_first_of("?#");
    const std::string lower = core::string::LowerAscii(url.substr(0U, end));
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
    core::memory::StringSet* desired = nullptr;
};

struct StageSession
{
    ContentStaged staged;
    const UpdateProgressFn* progress = nullptr;

    ContentStaged Fail(std::string message)
    {
        if (!staged.work_dir.empty())
        {
            core::os::RemoveDirectoryQuietly(staged.work_dir);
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
    if (!core::os::CreateUniqueDirectory(work_root, "bof3-update-", staged.work_dir, &error))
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
            !core::string::IsHexDigest(file.sha256, kContentSHA256HexChars, true))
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
        !core::string::IsHexDigest(entry.sha256, kContentSHA256HexChars, true) || entry.size == 0U)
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
    if (!core::fs::WriteFileAtomic(job.download_path, bytes, &write_error))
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
                         core::memory::StringSet& desired)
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
                       const std::filesystem::path& stage_root, core::memory::StringSet& desired,
                       ArchiveTotals& totals, ContentStagedEntry& staged_entry, std::string& error)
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
                     ContentStaged& staged, core::memory::StringSet& desired,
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
    core::memory::StringSet desired;
    CollectDesiredPaths(plan.unchanged, desired);
    std::size_t job_index = 0U;
    ArchiveTotals totals;
    return StageAllUpdates(plan, jobs, staged, desired, job_index, totals, error);
}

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
    const auto bytes = core::fs::ReadFileBytes(state_file, &read_error, kMaxBackupState);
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
        if (!core::fs::WriteFileAtomic(state_file, bytes, &state_error))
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
    const std::filesystem::path install_root = core::os::NormalizeDirectoryPath(install_dir);
    const std::filesystem::path data_root = core::os::NormalizeDirectoryPath(data_dir);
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
        core::os::RemoveDirectoryQuietly(m_impl->backup_dir);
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
        core::os::RemoveDirectoryQuietly(m_impl->backup_dir);
    }
}

} // namespace runtime
