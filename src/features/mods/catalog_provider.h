#pragma once

#include "features/mods/mod_store.h"
#include "platform/net/transport.h"

#include <memory>
#include <string>
#include <string_view>

namespace modding
{

struct CatalogSource
{
    std::string uri;
    std::string label;
    bool official = false;
};

/// Decouples catalog consumers (ModStore, UI) from how catalogs and packs are fetched.
class CatalogProvider
{
public:
    CatalogProvider() = default;
    virtual ~CatalogProvider() = default;

    CatalogProvider(const CatalogProvider&) = delete;
    CatalogProvider& operator=(const CatalogProvider&) = delete;
    CatalogProvider(CatalogProvider&&) = delete;
    CatalogProvider& operator=(CatalogProvider&&) = delete;

    [[nodiscard]] virtual std::string_view Name() const noexcept = 0;
    [[nodiscard]] virtual StoreCatalogResult FetchCatalog() const = 0;
    [[nodiscard]] virtual platform::net::TransferResult
    FetchPack(const StorePackEntry& entry) const = 0;
};

/// Generic provider backed by any platform::net::ITransport (HTTPS, loopback HTTP, SFTP, file://).
class TransportCatalogProvider final : public CatalogProvider
{
public:
    TransportCatalogProvider(CatalogSource source,
                             std::shared_ptr<const platform::net::ITransport> transport = {});

    [[nodiscard]] std::string_view Name() const noexcept override { return m_source.label; }

    [[nodiscard]] const CatalogSource& Source() const noexcept { return m_source; }

    [[nodiscard]] StoreCatalogResult FetchCatalog() const override;
    [[nodiscard]] platform::net::TransferResult
    FetchPack(const StorePackEntry& entry) const override;

private:
    CatalogSource m_source;
    std::shared_ptr<const platform::net::ITransport> m_transport;
};

/// Thin adapter exposing GitHub Releases catalogs through TransportCatalogProvider.
class GitHubReleasesProvider final : public CatalogProvider
{
public:
    static constexpr std::string_view kDefaultRepository = "raulcorreia7/bof3-mods";

    [[nodiscard]] static std::shared_ptr<const CatalogProvider>
    Official(std::shared_ptr<const platform::net::ITransport> transport = {});

    [[nodiscard]] static std::shared_ptr<const CatalogProvider>
    ForRepository(std::string_view owner_repo, std::string_view tag = "latest",
                  std::shared_ptr<const platform::net::ITransport> transport = {});

    [[nodiscard]] std::string_view Name() const noexcept override { return m_inner.Name(); }

    [[nodiscard]] StoreCatalogResult FetchCatalog() const override
    {
        return m_inner.FetchCatalog();
    }

    [[nodiscard]] platform::net::TransferResult
    FetchPack(const StorePackEntry& entry) const override
    {
        return m_inner.FetchPack(entry);
    }

private:
    GitHubReleasesProvider(CatalogSource source,
                           std::shared_ptr<const platform::net::ITransport> transport)
        : m_inner(std::move(source), std::move(transport))
    {
    }

    TransportCatalogProvider m_inner;
};

} // namespace modding
