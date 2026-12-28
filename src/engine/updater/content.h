#pragma once

#include "engine/updater/update.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{

inline constexpr std::string_view kContentRegistryFileName = "content-registry.toml";
inline constexpr std::string_view kContentStateFileName = "content-state.toml";
inline constexpr std::size_t kMaxContentManifestBytes = 512UZ * 1024UZ;
inline constexpr std::size_t kMaxContentDownloadBytes = 256UZ * 1024UZ * 1024UZ;
inline constexpr std::size_t kMaxContentFiles = 4096UZ;
inline constexpr std::uint64_t kMaxContentExtractedBytes = 1024ULL * 1024ULL * 1024ULL;

enum class ContentType : std::uint8_t
{
    Archive = 0,
    Pk4,
    File,
    Files,
};

enum class ContentRoot : std::uint8_t
{
    Install = 0,
    Data,
};

struct ContentSourceConfig
{
    bool enabled = true;
    bool allow_custom = false;
    std::string manifest_url;
    std::filesystem::path manifest_file;
};

struct ResolvedContentSource
{
    bool enabled = false;
    bool local_file = false;
    bool custom = false;
    std::string manifest_url;
    std::filesystem::path manifest_file;
};

struct ContentFileSource
{
    std::string path;
    std::string url;
    std::uint64_t size = 0U;
    std::string sha256;
};

struct ContentEntry
{
    std::string id;
    ContentType type = ContentType::File;
    std::string revision;
    std::string channel;
    ContentRoot root = ContentRoot::Install;
    std::string target;
    std::string url;
    std::uint64_t size = 0U;
    std::string sha256;
    std::vector<ContentFileSource> files;
};

struct ContentRegistry
{
    std::vector<ContentEntry> entries;
};

struct ContentInstalledFile
{
    std::string path;
    std::uint64_t size = 0U;
    std::string sha256;
};

struct ContentInstalledEntry
{
    std::string id;
    std::string revision;
    std::string source_digest;
    ContentRoot root = ContentRoot::Install;
    std::vector<ContentInstalledFile> files;
};

struct ContentState
{
    std::vector<ContentInstalledEntry> entries;
};

struct ContentUpdate
{
    ContentEntry entry;
    ContentInstalledEntry previous;
    bool replace = false;
};

struct ContentPlan
{
    bool ok = false;
    bool custom = false;
    std::string error;
    std::vector<ContentUpdate> updates;
    std::vector<ContentInstalledEntry> removals;
    std::vector<ContentInstalledEntry> unchanged;

    [[nodiscard]] bool Empty() const noexcept { return updates.empty() && removals.empty(); }
};

struct ContentStagedFile
{
    ContentRoot root = ContentRoot::Install;
    std::string path;
    std::uint64_t size = 0U;
    std::string sha256;
    std::filesystem::path staged_path;
};

struct ContentStagedEntry
{
    ContentInstalledEntry installed;
    std::vector<ContentStagedFile> files;
};

struct ContentStaged
{
    bool ok = false;
    std::string error;
    std::filesystem::path work_dir;
    std::filesystem::path stage_root;
    std::vector<ContentStagedEntry> updated;
    std::vector<ContentInstalledEntry> removals;
    std::vector<ContentInstalledEntry> unchanged;

    [[nodiscard]] bool HasChanges() const noexcept { return !updated.empty() || !removals.empty(); }
};

class ContentTransaction final
{
public:
    ContentTransaction();
    ~ContentTransaction();

    ContentTransaction(const ContentTransaction&) = delete;
    ContentTransaction& operator=(const ContentTransaction&) = delete;

    [[nodiscard]] bool Apply(const ContentStaged& staged, const std::filesystem::path& install_dir,
                             const std::filesystem::path& data_dir,
                             const std::filesystem::path& state_file,
                             const std::filesystem::path& backup_dir, std::string& error);

    [[nodiscard]] bool Rollback(std::string& error);
    void Finalize() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

[[nodiscard]] bool ResolveContentSource(const ContentSourceConfig& config,
                                        const std::filesystem::path& install_dir,
                                        const std::filesystem::path& data_dir,
                                        ResolvedContentSource& out, std::string& error);

[[nodiscard]] bool ParseContentRegistry(std::string_view toml, ContentRegistry& out,
                                        std::string& error);

[[nodiscard]] bool LoadContentRegistry(const ResolvedContentSource& source,
                                       const UpdateFetchFn& fetch, ContentRegistry& out,
                                       std::string& error);

[[nodiscard]] bool LoadContentState(const std::filesystem::path& state_file, ContentState& out,
                                    std::string& error);

[[nodiscard]] bool SaveContentState(const std::filesystem::path& state_file,
                                    const ContentState& state, std::string& error);

[[nodiscard]] ContentPlan PlanContentUpdates(const ContentRegistry& registry,
                                             const ContentState& state,
                                             const std::filesystem::path& install_dir,
                                             const std::filesystem::path& data_dir,
                                             std::string_view channel, bool custom_source);

[[nodiscard]] ContentStaged StageContentUpdates(const ContentPlan& plan,
                                                const std::filesystem::path& work_root,
                                                const UpdateFetchFn& fetch,
                                                const UpdateProgressFn& progress = {});

[[nodiscard]] std::string ContentPlanSummary(const ContentPlan& plan);

} // namespace runtime
