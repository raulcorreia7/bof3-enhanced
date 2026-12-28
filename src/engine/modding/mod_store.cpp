#include "engine/modding/mod_store.h"

#include "engine/assets/pack_archive.h"
#include "engine/core/fs/fs.h"
#include "engine/core/math/sha256.h"
#include "engine/core/memory/string_map.h"
#include "engine/core/text/strings.h"
#include "engine/modding/catalog_provider.h"
#include "engine/modding/mod_catalog.h"
#include "engine/modding/script/manifest.h"
#include "engine/platform/net/transport.h"
#include "engine/platform/os/os.h"
#include <toml++/toml.hpp>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <format>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace modding
{
using namespace runtime;

namespace
{
constexpr std::size_t kSHA256HexLength = 64UZ;
constexpr std::size_t kMaxManifestBytes = 64UZ * 1024UZ;
constexpr std::size_t kMaxStoreArchiveEntries = 1024UZ;
constexpr std::size_t kMaxStoreDescriptionBytes = 512UZ;

[[nodiscard]] bool ValidStoreDescription(std::string_view text) noexcept
{
    constexpr unsigned char kDelete = 0x7FU;
    return text.size() <= kMaxStoreDescriptionBytes &&
           std::ranges::none_of(text,
                                [](char c) noexcept
                                {
                                    return static_cast<unsigned char>(c) < ' ' ||
                                           static_cast<unsigned char>(c) == kDelete;
                                });
}

[[nodiscard]] bool ValidatePackArchiveFile(const std::filesystem::path& path,
                                           std::string_view expected_id)
{
    constexpr PackLimits kLimits{.max_entries = kMaxStoreArchiveEntries,
                                 .max_total_size = kArchiveLimit};
    const auto archive = PackArchive::Open(path, kLimits);
    if (!archive)
    {
        return false;
    }
    const auto manifest_bytes = archive->ReadAll("mod.toml", kMaxManifestBytes);
    if (!manifest_bytes || manifest_bytes->empty())
    {
        return false;
    }
    const std::string_view text(reinterpret_cast<const char*>(manifest_bytes->data()),
                                manifest_bytes->size());
    if (text.contains('\0'))
    {
        return false;
    }
    const auto parsed = modding::ParseCatalogManifest(text);
    if (!parsed)
    {
        return false;
    }
    if (const auto* pack = std::get_if<modding::PackManifest>(&*parsed))
    {
        if (pack->id != expected_id)
        {
            return false;
        }
        const auto loaded = ReadModFile(path);
        return loaded && loaded->id == expected_id;
    }
    const auto* bundle = std::get_if<modding::BundleManifest>(&*parsed);
    return bundle != nullptr && bundle->id == expected_id && !ReadBundleFile(path).empty();
}

[[nodiscard]] bool ReadOptionalSemVer(const toml::table& tbl, std::string_view key,
                                      std::string& out)
{
    if (!tbl.contains(key))
    {
        return true;
    }
    const auto ver = tbl[key].value<std::string_view>();
    if (!ver || (!ver->empty() && !ParseSemVer(*ver)))
    {
        return false;
    }
    out = std::string(*ver);
    return true;
}

void ApplyOptionalRestartFlag(const toml::table& tbl, StorePackEntry& out)
{
    if (const auto restart = tbl["restart_required"].value<bool>())
    {
        out.restart_required = *restart;
    }
    else if (out.category == "movie")
    {
        out.restart_required = true;
    }
}

[[nodiscard]] bool ReadOptionalDefaultEnabled(const toml::table& tbl, StorePackEntry& out)
{
    if (!tbl.contains("default_enabled"))
    {
        return true;
    }
    const auto enabled = tbl["default_enabled"].value_exact<bool>();
    if (!enabled)
    {
        return false;
    }
    out.default_enabled = *enabled;
    return true;
}

[[nodiscard]] bool ReadOptionalApiVersion(const toml::table& tbl, StorePackEntry& out)
{
    const std::string_view key = tbl.contains("api_version") ? "api_version" : "schema";
    if (!tbl.contains(key))
    {
        return true;
    }
    const auto ver = tbl[key].value<std::int64_t>();
    if (!ver || *ver < 1)
    {
        return false;
    }
    out.api_version = *ver;
    return true;
}

[[nodiscard]] bool ReadOptionalEntryMetadata(const toml::table& tbl, StorePackEntry& out)
{
    if (!ReadOptionalSemVer(tbl, "version", out.version) ||
        !ReadOptionalSemVer(tbl, "min_engine_version", out.min_engine_version))
    {
        return false;
    }
    if (const auto cat = tbl["category"].value<std::string_view>())
    {
        out.category = std::string(*cat);
    }
    ApplyOptionalRestartFlag(tbl, out);
    return ReadOptionalDefaultEnabled(tbl, out) && ReadOptionalApiVersion(tbl, out);
}

[[nodiscard]] bool ParseSingleEntry(const toml::table& tbl, StorePackEntry& out, bool custom_source,
                                    std::string_view base_uri)
{
    const auto id = tbl["id"].value<std::string_view>();
    const auto name = tbl["name"].value<std::string_view>();
    const auto raw_url = tbl["url"].value<std::string_view>();
    const auto sha = tbl["sha256"].value<std::string_view>();
    const auto bytes = tbl["bytes"].value<std::int64_t>();
    if (!id || !name || !raw_url || !sha || !bytes)
    {
        return false;
    }
    const std::string resolved_url = base_uri.empty()
                                         ? std::string(*raw_url)
                                         : platform::net::ResolveRelativeUri(base_uri, *raw_url);
    const std::string_view desc = tbl["description"].value<std::string_view>().value_or("");
    const std::string sha_lower = core::string::LowerAscii(*sha);
    const auto policy = custom_source ? platform::net::TransferPolicy::UserConfigured
                                      : platform::net::TransferPolicy::ReleaseOnly;
    const bool valid = IsValidStorePackID(*id) && ValidModLabel(*name) &&
                       ValidStoreDescription(desc) &&
                       platform::net::IsAllowedTransferUri(resolved_url, policy) &&
                       core::string::IsHexDigest(sha_lower, kSHA256HexLength, false) &&
                       *bytes > 0 && !std::cmp_greater(*bytes, kMaxModPackBytes);
    if (!valid || !ReadOptionalEntryMetadata(tbl, out))
    {
        return false;
    }
    out.id = std::string(*id);
    out.name = std::string(*name);
    out.description = std::string(desc);
    out.url = resolved_url;
    out.sha256 = sha_lower;
    out.bytes = static_cast<std::uint64_t>(*bytes);
    out.custom_source = custom_source;
    return true;
}

std::vector<StorePackEntry> ParseCatalogEntries(const toml::array& packs, bool custom_source,
                                                std::string_view base_uri)
{
    std::vector<StorePackEntry> entries;
    core::memory::StringSet seen_ids;
    for (const toml::node& node : packs)
    {
        const auto* tbl = node.as_table();
        StorePackEntry entry{};
        if (tbl != nullptr && ParseSingleEntry(*tbl, entry, custom_source, base_uri) &&
            seen_ids.insert(entry.id).second)
        {
            entries.push_back(std::move(entry));
        }
    }
    return entries;
}

bool ParseUintPart(std::string_view part, std::uint32_t& out) noexcept
{
    if (part.empty() || (part.size() > 1U && part.front() == '0'))
    {
        return false;
    }
    if (!std::ranges::all_of(part, [](char ch) noexcept { return ch >= '0' && ch <= '9'; }))
    {
        return false;
    }
    const auto [ptr, ec] = std::from_chars(part.data(), part.data() + part.size(), out);
    return ec == std::errc{} && ptr == part.data() + part.size();
}

template <typename T> int CompareOrder(const T& lhs, const T& rhs) noexcept
{
    if (lhs < rhs)
    {
        return -1;
    }
    return lhs > rhs ? 1 : 0;
}

std::string_view TakeDotPart(std::string_view& rest) noexcept
{
    const std::size_t dot = rest.find('.');
    const std::string_view part = rest.substr(0U, dot);
    rest.remove_prefix(std::min(part.size() + 1U, rest.size()));
    return part;
}

int ComparePrereleasePart(std::string_view lhs, std::string_view rhs) noexcept
{
    std::uint32_t ln = 0U;
    std::uint32_t rn = 0U;
    const bool l_num = ParseUintPart(lhs, ln);
    const bool r_num = ParseUintPart(rhs, rn);
    if (l_num && r_num)
    {
        return CompareOrder(ln, rn);
    }
    if (l_num != r_num)
    {
        return l_num ? -1 : 1;
    }
    return CompareOrder(lhs, rhs);
}

int ComparePrerelease(std::string_view lhs, std::string_view rhs) noexcept
{
    if (lhs.empty() || rhs.empty())
    {
        return CompareOrder(lhs.empty(), rhs.empty());
    }
    while (!lhs.empty() && !rhs.empty())
    {
        if (const int cmp = ComparePrereleasePart(TakeDotPart(lhs), TakeDotPart(rhs)); cmp != 0)
        {
            return cmp;
        }
    }
    return CompareOrder(rhs.empty(), lhs.empty());
}

std::optional<ModUpdateStatus> CheckEntryCompatibility(const StorePackEntry& entry,
                                                       std::int64_t host_api_version,
                                                       std::string_view engine_version)
{
    if (entry.api_version < 1 || entry.api_version > host_api_version)
    {
        return ModUpdateStatus{.state = ModUpdateState::Incompatible,
                               .badge = "Incompatible",
                               .reason = std::format("Requires mod API v{}", entry.api_version)};
    }
    if (entry.min_engine_version.empty())
    {
        return std::nullopt;
    }
    const auto min_v = ParseSemVer(entry.min_engine_version);
    const auto eng_v = ParseSemVer(engine_version);
    if (min_v && eng_v && CompareSemVer(*eng_v, *min_v) < 0)
    {
        return ModUpdateStatus{.state = ModUpdateState::Incompatible,
                               .badge = "Incompatible",
                               .reason =
                                   std::format("Requires engine v{}", entry.min_engine_version)};
    }
    return std::nullopt;
}
}

std::optional<SemVer> ParseSemVer(std::string_view text)
{
    if (text.starts_with('v'))
    {
        text.remove_prefix(1U);
    }
    if (const std::size_t plus = text.find('+'); plus != std::string_view::npos)
    {
        text = text.substr(0U, plus);
    }
    std::string prerelease;
    if (const std::size_t dash = text.find('-'); dash != std::string_view::npos)
    {
        prerelease = std::string(text.substr(dash + 1U));
        if (prerelease.empty())
        {
            return std::nullopt;
        }
        text = text.substr(0U, dash);
    }
    const std::size_t dot1 = text.find('.');
    if (dot1 == std::string_view::npos)
    {
        return std::nullopt;
    }
    const std::size_t dot2 = text.find('.', dot1 + 1U);
    const std::string_view maj = text.substr(0U, dot1);
    const std::string_view min = dot2 == std::string_view::npos
                                     ? text.substr(dot1 + 1U)
                                     : text.substr(dot1 + 1U, dot2 - dot1 - 1U);
    const std::string_view pat = dot2 == std::string_view::npos ? "0" : text.substr(dot2 + 1U);
    SemVer out{.prerelease = std::move(prerelease)};
    if (!ParseUintPart(maj, out.major) || !ParseUintPart(min, out.minor) ||
        !ParseUintPart(pat, out.patch))
    {
        return std::nullopt;
    }
    return out;
}

int CompareSemVer(const SemVer& lhs, const SemVer& rhs) noexcept
{
    if (lhs.major != rhs.major)
    {
        return lhs.major < rhs.major ? -1 : 1;
    }
    if (lhs.minor != rhs.minor)
    {
        return lhs.minor < rhs.minor ? -1 : 1;
    }
    if (lhs.patch != rhs.patch)
    {
        return lhs.patch < rhs.patch ? -1 : 1;
    }
    return ComparePrerelease(lhs.prerelease, rhs.prerelease);
}

ModUpdateStatus CheckModUpdateStatus(const StorePackEntry& entry,
                                     std::string_view installed_version, bool installed,
                                     std::string_view installed_sha256,
                                     std::int64_t host_api_version, std::string_view engine_version)
{
    if (auto incompat = CheckEntryCompatibility(entry, host_api_version, engine_version))
    {
        return *incompat;
    }
    if (!installed)
    {
        return {.state = ModUpdateState::NotInstalled};
    }
    const auto remote_v = entry.version.empty() ? std::nullopt : ParseSemVer(entry.version);
    const auto local_v = installed_version.empty() ? std::nullopt : ParseSemVer(installed_version);
    if (remote_v && local_v)
    {
        return CompareSemVer(*remote_v, *local_v) > 0
                   ? ModUpdateStatus{.state = ModUpdateState::UpdateAvailable,
                                     .badge = "Update Available"}
                   : ModUpdateStatus{.state = ModUpdateState::UpToDate};
    }
    if (!installed_sha256.empty() && !entry.sha256.empty() &&
        core::string::LowerAscii(installed_sha256) != core::string::LowerAscii(entry.sha256))
    {
        return {.state = ModUpdateState::UpdateAvailable, .badge = "Update Available"};
    }
    return {.state = ModUpdateState::UpToDate};
}

bool IsValidStorePackID(std::string_view id) noexcept
{
    return ValidModID(id);
}

StoreCatalogResult ParseModCatalog(std::string_view toml_text, bool custom_source,
                                   std::string_view base_uri)
{
    StoreCatalogResult result{};
    if (toml_text.size() > kMaxModCatalogBytes || toml_text.contains('\0'))
    {
        result.error = "Invalid catalog TOML";
        return result;
    }
    const toml::parse_result parsed = toml::parse(toml_text);
    if (!parsed)
    {
        result.error = "Invalid catalog TOML";
        return result;
    }
    const toml::table& root = parsed.table();
    const bool has_schema = root.contains("schema");
    const bool has_version = root.contains("version");
    const auto schema_v = root["schema"].value<std::int64_t>();
    const auto version = root["version"].value<std::int64_t>();
    if ((!has_schema && !has_version) || (has_schema && (!schema_v || *schema_v != 1)) ||
        (has_version && (!version || *version != 1)))
    {
        result.error = "Unsupported catalog version";
        return result;
    }
    const auto* packs = root["packs"].as_array();
    if (packs == nullptr)
    {
        result.error = "Catalog contains no packs";
        return result;
    }
    if (packs->size() > kMaxStoreCatalogEntries)
    {
        result.error = "Catalog exceeds maximum entry limit";
        return result;
    }
    result.entries = ParseCatalogEntries(*packs, custom_source, base_uri);
    result.ok = true;
    return result;
}

StoreActionResult InstallModFromBytes(const StorePackEntry& entry, std::span<const std::byte> data,
                                      const std::filesystem::path& mods_dir,
                                      std::function<void(PackTransferPhase)> progress)
{
    if (!IsValidStorePackID(entry.id) || mods_dir.empty())
    {
        return {.ok = false, .message = "Invalid mod ID or mods directory"};
    }
    if (progress)
    {
        progress(PackTransferPhase::Verifying);
    }
    if (data.size() != entry.bytes || entry.bytes == 0U || entry.bytes > kMaxModPackBytes)
    {
        return {.ok = false, .message = "Downloaded size does not match catalog"};
    }
    if (core::hash::Sha256::Hex(data) != core::string::LowerAscii(entry.sha256))
    {
        return {.ok = false, .message = "SHA-256 verification failed"};
    }
    std::error_code ec;
    std::filesystem::create_directories(mods_dir, ec);
    if (ec)
    {
        return {.ok = false, .message = "Failed to create mods directory"};
    }
    const std::filesystem::path tmp_path = mods_dir / std::format(".{}.pk4.tmp", entry.id);
    const std::filesystem::path dst_path = mods_dir / std::format("{}.pk4", entry.id);
    const std::span<const std::uint8_t> raw_bytes(
        reinterpret_cast<const std::uint8_t*>(data.data()), data.size());
    if (!core::fs::WriteFileAtomic(tmp_path, raw_bytes))
    {
        std::filesystem::remove(tmp_path, ec);
        return {.ok = false, .message = "Failed to write temporary pack file"};
    }
    if (!ValidatePackArchiveFile(tmp_path, entry.id))
    {
        std::filesystem::remove(tmp_path, ec);
        return {.ok = false, .message = "Downloaded archive failed PK4 manifest validation"};
    }
    if (progress)
    {
        progress(PackTransferPhase::Installing);
    }
    std::string replace_err;
    if (!core::os::ReplaceFileAtomicPlatform(tmp_path, dst_path, &replace_err))
    {
        std::filesystem::remove(tmp_path, ec);
        return {.ok = false, .message = "Failed to install pack into mods directory"};
    }
    const std::filesystem::path prefixed = mods_dir / std::format("bof3-{}.pk4", entry.id);
    if (std::filesystem::exists(prefixed, ec))
    {
        std::filesystem::remove(prefixed, ec);
    }
    return {.ok = true, .message = std::format("Installed {}", entry.name)};
}

StoreActionResult DownloadAndInstallMod(const StorePackEntry& entry,
                                        const std::filesystem::path& mods_dir,
                                        const platform::net::ITransport* transport,
                                        std::function<void(PackTransferPhase)> progress)
{
    const auto policy = entry.custom_source ? platform::net::TransferPolicy::UserConfigured
                                            : platform::net::TransferPolicy::ReleaseOnly;
    if (!platform::net::IsAllowedTransferUri(entry.url, policy))
    {
        return {.ok = false, .message = "Pack URL is not allowed"};
    }
    if (progress)
    {
        progress(PackTransferPhase::Downloading);
    }
    const platform::net::ITransport& active =
        transport != nullptr ? *transport : platform::net::DefaultTransport();
    const auto response = active.Fetch(entry.url, kMaxModPackBytes, policy);
    if (!response.ok)
    {
        return {.ok = false, .message = response.error};
    }
    return InstallModFromBytes(entry, response.body, mods_dir, std::move(progress));
}

StoreActionResult RemoveInstalledMod(std::string_view id, const std::filesystem::path& mods_dir)
{
    if (!IsValidStorePackID(id) || mods_dir.empty())
    {
        return {.ok = false, .message = "Invalid mod ID or mods directory"};
    }
    const std::filesystem::path primary = mods_dir / std::format("{}.pk4", id);
    const std::filesystem::path prefixed = mods_dir / std::format("bof3-{}.pk4", id);
    std::error_code ec;
    const bool has_primary = std::filesystem::exists(primary, ec);
    const bool has_prefixed = std::filesystem::exists(prefixed, ec);
    if (!has_primary && !has_prefixed)
    {
        return {.ok = false, .message = "Pack is not installed"};
    }
    bool ok = true;
    if (has_primary)
    {
        ok = std::filesystem::remove(primary, ec) && !ec && ok;
    }
    if (has_prefixed)
    {
        ok = std::filesystem::remove(prefixed, ec) && !ec && ok;
    }
    if (!ok)
    {
        return {.ok = false, .message = "Failed to remove installed pack"};
    }
    return {.ok = true, .message = std::format("Removed {}.pk4", id)};
}

namespace
{
std::vector<std::shared_ptr<const CatalogProvider>>
BuildDefaultProviders(const std::vector<std::string>& extra_catalog_urls)
{
    auto transport = platform::net::MakeDefaultTransport();
    std::vector<std::shared_ptr<const CatalogProvider>> providers;
    providers.push_back(OfficialGitHubCatalogProvider(transport));
    for (const std::string& raw : extra_catalog_urls)
    {
        const std::string uri = platform::net::NormalizeSourceUri(raw);
        if (!platform::net::IsAllowedTransferUri(uri,
                                                 platform::net::TransferPolicy::UserConfigured))
        {
            continue;
        }
        providers.push_back(std::make_shared<TransportCatalogProvider>(
            CatalogSource{.uri = uri, .label = uri, .official = false}, transport));
    }
    return providers;
}
} // namespace

bool PackState::Transition(PackStatus next, std::string error)
{
    if (!CanTransition(m_state, next, m_prior_stable))
    {
        return false;
    }
    if (m_state == PackStatus::NotInstalled || m_state == PackStatus::Installed)
    {
        m_prior_stable = m_state;
    }
    m_state = next;
    if (!modding::IsBusy(next))
    {
        m_transfer_phase = PackTransferPhase::Idle;
    }
    if (next == PackStatus::Installed || next == PackStatus::NotInstalled)
    {
        m_prior_stable = next;
        m_last_error.clear();
    }
    else if (next == PackStatus::Failed)
    {
        m_last_error = error.empty() ? std::string("Operation failed") : std::move(error);
    }
    ++m_revision;
    return true;
}

bool PackState::Finish()
{
    if (!IsBusy())
    {
        return false;
    }
    return Transition(m_state == PackStatus::Removing ? PackStatus::NotInstalled
                                                      : PackStatus::Installed);
}

bool PackState::Fail(std::string error)
{
    return IsBusy() && Transition(PackStatus::Failed, std::move(error));
}

bool PackState::Revert()
{
    if (m_state != PackStatus::Failed)
    {
        return false;
    }
    m_state = m_prior_stable;
    m_transfer_phase = PackTransferPhase::Idle;
    ++m_revision;
    return true;
}

bool PackState::SetFailed(PackStatus prior_stable, std::string error)
{
    if (prior_stable != PackStatus::NotInstalled && prior_stable != PackStatus::Installed)
    {
        return false;
    }
    m_prior_stable = prior_stable;
    m_state = PackStatus::Failed;
    m_transfer_phase = PackTransferPhase::Idle;
    m_last_error = error.empty() ? std::string("Operation failed") : std::move(error);
    ++m_revision;
    return true;
}

void PackState::SetTransferPhase(PackTransferPhase phase) noexcept
{
    if (m_transfer_phase == phase)
    {
        return;
    }
    m_transfer_phase = phase;
    ++m_revision;
}

void PackState::SyncInstalled(bool installed)
{
    if (IsBusy())
    {
        return;
    }
    const PackStatus target = installed ? PackStatus::Installed : PackStatus::NotInstalled;
    if (m_state == PackStatus::Failed)
    {
        m_prior_stable = target;
        return;
    }
    if (m_state != target)
    {
        (void)Transition(target);
    }
}

namespace
{
struct ModStoreJob
{
    ModStoreTask task = ModStoreTask::RefreshCatalog;
    PackStatus intent = PackStatus::Installing;
    StorePackEntry entry{};
};

void MergeProviderCatalog(const std::shared_ptr<const CatalogProvider>& provider,
                          std::vector<StorePackEntry>& merged,
                          std::map<std::string, std::shared_ptr<const CatalogProvider>>& owners,
                          core::memory::StringSet& seen, std::vector<std::string>& failed)
{
    if (!provider)
    {
        return;
    }
    StoreCatalogResult fetched = provider->FetchCatalog();
    if (!fetched.ok)
    {
        failed.push_back(fetched.error.empty() ? std::string("catalog fetch failed")
                                               : std::move(fetched.error));
        return;
    }
    for (StorePackEntry& entry : fetched.entries)
    {
        if (merged.size() >= kMaxStoreCatalogEntries)
        {
            return;
        }
        if (seen.insert(entry.id).second)
        {
            owners.emplace(entry.id, provider);
            merged.push_back(std::move(entry));
        }
    }
}

StoreActionResult DownloadPack(const std::shared_ptr<const CatalogProvider>& provider,
                               const StorePackEntry& entry, const std::filesystem::path& mods_dir,
                               std::function<void(PackTransferPhase)> progress = {})
{
    if (!provider)
    {
        return DownloadAndInstallMod(entry, mods_dir, nullptr, std::move(progress));
    }
    if (progress)
    {
        progress(PackTransferPhase::Downloading);
    }
    const auto response = provider->FetchPack(entry);
    if (response.ok)
    {
        return InstallModFromBytes(entry, response.body, mods_dir, std::move(progress));
    }
    return StoreActionResult{.ok = false,
                             .message = response.error.empty()
                                            ? std::format("Failed to download {}", entry.id)
                                            : response.error};
}
} // namespace

struct ModStoreWorker::Impl
{
    std::filesystem::path mods_dir;
    std::vector<std::shared_ptr<const CatalogProvider>> providers;
    mutable std::mutex mutex;
    std::condition_variable cv;
    std::deque<ModStoreJob> jobs;
    std::vector<ModStoreResult> results;
    std::vector<StorePackEntry> catalog;
    std::map<std::string, std::shared_ptr<const CatalogProvider>> entry_providers;
    CatalogState catalog_state;
    std::map<std::string, PackState> packs;
    std::uint64_t revision = 0U;
    bool stop = false;
    std::atomic<bool> has_results{false};
    std::atomic<std::size_t> pending{0U};
    std::thread thread;

    Impl(std::filesystem::path dir, CatalogProviders list)
        : mods_dir(std::move(dir)), providers(std::move(list.items))
    {
        thread = std::thread([this] { Run(); });
    }

    ~Impl()
    {
        {
            const std::scoped_lock lock(mutex);
            stop = true;
            jobs.clear();
        }
        cv.notify_all();
        if (thread.joinable())
        {
            thread.join();
        }
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    void Run()
    {
        for (;;)
        {
            ModStoreJob job;
            {
                std::unique_lock lock(mutex);
                cv.wait(lock, [this] { return stop || !jobs.empty(); });
                if (stop)
                {
                    return;
                }
                job = std::move(jobs.front());
                jobs.pop_front();
            }
            ModStoreResult result = job.task == ModStoreTask::RefreshCatalog
                                        ? RunRefresh()
                                        : RunInstall(job.entry, job.intent);
            {
                const std::scoped_lock lock(mutex);
                results.push_back(std::move(result));
                has_results.store(true, std::memory_order_release);
            }
            pending.fetch_sub(1U, std::memory_order_acq_rel);
        }
    }

    [[nodiscard]] ModStoreResult RunRefresh()
    {
        ModStoreResult result{.task = ModStoreTask::RefreshCatalog,
                              .ok = false,
                              .id = {},
                              .message = {},
                              .catalog = {}};
        std::vector<std::string> failed;
        std::vector<StorePackEntry> merged;
        std::map<std::string, std::shared_ptr<const CatalogProvider>> owners;
        core::memory::StringSet seen;
        for (const auto& provider : providers)
        {
            {
                const std::scoped_lock lock(mutex);
                if (stop)
                {
                    result.message = "Canceled";
                    return result;
                }
            }
            MergeProviderCatalog(provider, merged, owners, seen, failed);
        }
        if (merged.empty())
        {
            result.message =
                failed.empty() ? std::string("Catalog contains no packs") : failed.front();
            const std::scoped_lock lock(mutex);
            (void)catalog_state.Transition(CatalogStatus::Error, result.message);
            ++revision;
            result.catalog_status = catalog_state.Status();
            result.revision = revision;
            return result;
        }
        if (!failed.empty())
        {
            result.message =
                std::format("Loaded {} pack(s); {} source(s) failed", merged.size(), failed.size());
        }
        {
            const std::scoped_lock lock(mutex);
            catalog = merged;
            entry_providers = std::move(owners);
            for (const auto& entry : catalog)
            {
                (void)packs[entry.id];
            }
            (void)catalog_state.Transition(CatalogStatus::Ready);
            ++revision;
            result.catalog_status = catalog_state.Status();
            result.revision = revision;
        }
        result.catalog = std::move(merged);
        result.ok = true;
        return result;
    }

    [[nodiscard]] ModStoreResult RunInstall(const StorePackEntry& entry, PackStatus intent)
    {
        (void)intent;
        std::shared_ptr<const CatalogProvider> provider;
        {
            const std::scoped_lock lock(mutex);
            if (const auto it = entry_providers.find(entry.id); it != entry_providers.end())
            {
                provider = it->second;
            }
        }
        auto on_phase = [this, &entry](PackTransferPhase phase)
        {
            const std::scoped_lock lock(mutex);
            packs[entry.id].SetTransferPhase(phase);
            ++revision;
        };
        const StoreActionResult action = DownloadPack(provider, entry, mods_dir, on_phase);
        PackStatus final_state = PackStatus::Failed;
        PackStatus previous_status = PackStatus::NotInstalled;
        std::uint64_t next_rev = 0U;
        {
            const std::scoped_lock lock(mutex);
            PackState& lifecycle = packs[entry.id];
            previous_status = lifecycle.LastStable();
            (void)(action.ok ? lifecycle.Finish() : lifecycle.Fail(action.message));
            final_state = lifecycle.Status();
            ++revision;
            next_rev = revision;
        }
        return ModStoreResult{
            .task = ModStoreTask::InstallPack,
            .ok = action.ok,
            .default_enabled = entry.default_enabled,
            .catalog_status = CatalogStatus::Ready,
            .pack_status = final_state,
            .previous_status = previous_status,
            .revision = next_rev,
            .id = entry.id,
            .message = action.message,
            .catalog = {},
        };
    }
};

ModStoreWorker::ModStoreWorker(std::filesystem::path mods_dir,
                               const std::vector<std::string>& extra_catalog_urls)
    : ModStoreWorker(std::move(mods_dir),
                     CatalogProviders(BuildDefaultProviders(extra_catalog_urls)))
{
}

ModStoreWorker::ModStoreWorker(std::filesystem::path mods_dir, CatalogProviders providers)
    : m_impl(std::make_unique<Impl>(std::move(mods_dir), std::move(providers)))
{
}

ModStoreWorker::~ModStoreWorker() = default;

bool ModStoreWorker::RequestRefresh()
{
    {
        const std::scoped_lock lock(m_impl->mutex);
        if (m_impl->stop || !m_impl->catalog_state.Transition(CatalogStatus::Refreshing))
        {
            return false;
        }
        ++m_impl->revision;
        m_impl->jobs.push_back(ModStoreJob{.task = ModStoreTask::RefreshCatalog});
    }
    m_impl->pending.fetch_add(1U, std::memory_order_acq_rel);
    m_impl->cv.notify_one();
    return true;
}

bool ModStoreWorker::RequestInstall(std::string_view id, PackStatus intent)
{
    if (intent != PackStatus::Installing && intent != PackStatus::Updating &&
        intent != PackStatus::Reinstalling)
    {
        return false;
    }
    {
        const std::scoped_lock lock(m_impl->mutex);
        if (m_impl->stop)
        {
            return false;
        }
        const auto it = std::ranges::find(m_impl->catalog, id, &StorePackEntry::id);
        if (it == m_impl->catalog.end())
        {
            return false;
        }
        PackState& lifecycle = m_impl->packs[it->id];
        if (lifecycle.IsBusy())
        {
            return false;
        }
        const PackStatus effective =
            (intent == PackStatus::Installing && lifecycle.LastStable() == PackStatus::Installed)
                ? PackStatus::Reinstalling
                : intent;
        if (!lifecycle.Transition(effective))
        {
            return false;
        }
        ++m_impl->revision;
        m_impl->jobs.push_back(
            ModStoreJob{.task = ModStoreTask::InstallPack, .intent = effective, .entry = *it});
    }
    m_impl->pending.fetch_add(1U, std::memory_order_acq_rel);
    m_impl->cv.notify_one();
    return true;
}

void ModStoreWorker::SetInstalled(std::span<const std::string> installed_ids)
{
    core::memory::StringSet present;
    present.reserve(installed_ids.size());
    for (const std::string& id : installed_ids)
    {
        present.insert(id);
    }
    const std::scoped_lock lock(m_impl->mutex);
    bool changed = false;
    for (const auto& entry : m_impl->catalog)
    {
        PackState& lc = m_impl->packs[entry.id];
        const std::uint64_t before = lc.Revision();
        lc.SyncInstalled(present.contains(entry.id));
        changed = changed || (lc.Revision() != before);
    }
    for (const std::string& id : installed_ids)
    {
        PackState& lc = m_impl->packs[id];
        const std::uint64_t before = lc.Revision();
        lc.SyncInstalled(true);
        changed = changed || (lc.Revision() != before);
    }
    if (changed)
    {
        ++m_impl->revision;
    }
}

void ModStoreWorker::FailInstall(std::string_view id, std::string error, PackStatus previous_status)
{
    const std::scoped_lock lock(m_impl->mutex);
    if (m_impl->packs[std::string(id)].SetFailed(previous_status, std::move(error)))
    {
        ++m_impl->revision;
    }
}

void ModStoreWorker::MarkRemoved(std::string_view id)
{
    const std::scoped_lock lock(m_impl->mutex);
    PackState& lc = m_impl->packs[std::string(id)];
    if (!lc.IsBusy())
    {
        (void)lc.Transition(PackStatus::NotInstalled);
        ++m_impl->revision;
    }
}

CatalogStatus ModStoreWorker::Status() const noexcept
{
    const std::scoped_lock lock(m_impl->mutex);
    return m_impl->catalog_state.Status();
}

std::uint64_t ModStoreWorker::Revision() const noexcept
{
    const std::scoped_lock lock(m_impl->mutex);
    return m_impl->revision;
}

PackState ModStoreWorker::Pack(std::string_view id) const
{
    const std::scoped_lock lock(m_impl->mutex);
    if (const auto it = m_impl->packs.find(std::string(id)); it != m_impl->packs.end())
    {
        return it->second;
    }
    return {};
}

std::vector<StorePackEntry> ModStoreWorker::Entries() const
{
    const std::scoped_lock lock(m_impl->mutex);
    return m_impl->catalog;
}

std::vector<ModStoreResult> ModStoreWorker::Poll()
{
    if (!m_impl->has_results.load(std::memory_order_acquire))
    {
        return {};
    }
    std::vector<ModStoreResult> out;
    const std::scoped_lock lock(m_impl->mutex);
    out.swap(m_impl->results);
    m_impl->has_results.store(false, std::memory_order_release);
    return out;
}

bool ModStoreWorker::Busy() const noexcept
{
    return m_impl->pending.load(std::memory_order_acquire) > 0U;
}

std::size_t ModStoreWorker::Pending() const noexcept
{
    return m_impl->pending.load(std::memory_order_acquire);
}

} // namespace modding
