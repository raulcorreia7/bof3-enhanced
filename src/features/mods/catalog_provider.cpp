#include "features/mods/catalog_provider.h"

#include "features/mods/mod_store.h"
#include "platform/net/transport.h"

#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace modding
{
namespace
{
[[nodiscard]] std::string NormalizeCatalogUri(std::string_view raw)
{
    if (raw.empty())
    {
        return {};
    }
    std::string normalized = platform::net::NormalizeSourceUri(raw);
    if (const auto path = platform::net::ResolveFileUri(normalized))
    {
        std::error_code ec;
        if (std::filesystem::is_directory(*path, ec))
        {
            return platform::net::NormalizeSourceUri((*path / "catalog.toml").string());
        }
    }
    return normalized;
}

[[nodiscard]] std::string BuildGitHubCatalogURL(std::string_view owner_repo, std::string_view tag)
{
    if (tag.empty() || tag == "latest")
    {
        return std::format("https://github.com/{}/releases/latest/download/catalog.toml",
                           owner_repo);
    }
    return std::format("https://github.com/{}/releases/download/{}/catalog.toml", owner_repo, tag);
}
} // namespace

TransportCatalogProvider::TransportCatalogProvider(
    CatalogSource source, std::shared_ptr<const platform::net::ITransport> transport)
    : m_source(std::move(source)),
      m_transport(transport ? std::move(transport) : platform::net::MakeDefaultTransport())
{
    m_source.uri = NormalizeCatalogUri(m_source.uri);
    if (m_source.label.empty())
    {
        m_source.label = m_source.uri;
    }
}

StoreCatalogResult TransportCatalogProvider::FetchCatalog() const
{
    const auto policy = m_source.official ? platform::net::TransferPolicy::ReleaseOnly
                                          : platform::net::TransferPolicy::UserConfigured;
    if (!platform::net::IsAllowedTransferUri(m_source.uri, policy))
    {
        return {.ok = false, .entries = {}, .error = "Catalog source URI is not allowed by policy"};
    }
    const auto response = m_transport->Fetch(m_source.uri, kMaxModCatalogBytes, policy);
    if (!response.ok)
    {
        return {.ok = false, .entries = {}, .error = response.error};
    }
    const std::string_view text(reinterpret_cast<const char*>(response.body.data()),
                                response.body.size());
    return ParseModCatalog(text, !m_source.official, m_source.uri);
}

platform::net::TransferResult TransportCatalogProvider::FetchPack(const StorePackEntry& entry) const
{
    const auto policy = m_source.official ? platform::net::TransferPolicy::ReleaseOnly
                                          : platform::net::TransferPolicy::UserConfigured;
    if (!platform::net::IsAllowedTransferUri(entry.url, policy))
    {
        return {.ok = false, .body = {}, .error = "Pack URL is not allowed"};
    }
    return m_transport->Fetch(entry.url, kMaxModPackBytes, policy);
}

std::shared_ptr<const CatalogProvider>
GitHubReleasesProvider::Official(std::shared_ptr<const platform::net::ITransport> transport)
{
    CatalogSource source{
        .uri = std::string(kDefaultModCatalogURL), .label = "GitHub (bof3-mods)", .official = true};
    return std::shared_ptr<const CatalogProvider>(
        new GitHubReleasesProvider(std::move(source), std::move(transport)));
}

std::shared_ptr<const CatalogProvider>
GitHubReleasesProvider::ForRepository(std::string_view owner_repo, std::string_view tag,
                                      std::shared_ptr<const platform::net::ITransport> transport)
{
    const bool is_official = owner_repo == kDefaultRepository && (tag.empty() || tag == "latest");
    CatalogSource source{.uri = BuildGitHubCatalogURL(owner_repo, tag),
                         .label = std::format("GitHub ({})", owner_repo),
                         .official = is_official};
    return std::shared_ptr<const CatalogProvider>(
        new GitHubReleasesProvider(std::move(source), std::move(transport)));
}

} // namespace modding
