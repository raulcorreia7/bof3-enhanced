#include "../test_util.h"
#include "features/mods/catalog_provider.h"
#include "features/mods/mod_store.h"
#include "platform/net/transport.h"
#include <picosha2.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <doctest.h>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>
#include <zip.h>

#ifndef _WIN32
  #include <netinet/in.h>
  #include <sys/socket.h>
  #include <sys/types.h>
  #include <unistd.h>
#endif

namespace
{

std::vector<std::byte> BuildSamplePk4(std::string_view id)
{
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path() / ("bof3_transport_pk4_" + std::string(id) + ".pk4");
    std::error_code ec;
    std::filesystem::remove(tmp, ec);

    int err = 0;
    zip_t* z = zip_open(tmp.string().c_str(), ZIP_CREATE | ZIP_TRUNCATE, &err);
    CHECK(z != nullptr);
    if (z != nullptr)
    {
        const std::string manifest =
            std::format("schema = 1\nscripts = true\nid = \"{}\"\nname = \"{}\"\n"
                        "version = \"1.0.0\"\ncategory = \"example\"\n",
                        id, id);
        const std::string script = "return {}\n";
        zip_source_t* s1 = zip_source_buffer(z, manifest.data(), manifest.size(), 0);
        zip_source_t* s2 = zip_source_buffer(z, script.data(), script.size(), 0);
        if (s1 != nullptr && s2 != nullptr)
        {
            CHECK(zip_file_add(z, "mod.toml", s1, ZIP_FL_ENC_UTF_8) >= 0);
            CHECK(zip_file_add(z, "scripts/control.luau", s2, ZIP_FL_ENC_UTF_8) >= 0);
        }
        CHECK(zip_close(z) == 0);
    }

    std::ifstream in(tmp, std::ios::binary | std::ios::ate);
    std::vector<std::byte> bytes;
    if (in)
    {
        const auto sz = in.tellg();
        in.seekg(0);
        bytes.resize(static_cast<std::size_t>(sz));
        in.read(reinterpret_cast<char*>(bytes.data()), sz);
    }
    std::filesystem::remove(tmp, ec);
    return bytes;
}

std::string SHA256Hex(const std::vector<std::byte>& bytes)
{
    const auto* begin = reinterpret_cast<const unsigned char*>(bytes.data());
    return picosha2::hash256_hex_string(begin, begin + bytes.size());
}

void WriteBytes(const std::filesystem::path& path, const std::vector<std::byte>& bytes)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
}

void WriteText(const std::filesystem::path& path, std::string_view text)
{
    CHECK(test_util::WriteText(path, text));
}

std::vector<std::byte> ToBytes(std::string_view text)
{
    const auto* raw = reinterpret_cast<const std::byte*>(text.data());
    return {raw, raw + text.size()};
}

std::vector<runtime::ModStoreResult> WaitForResults(runtime::ModStoreWorker& worker,
                                                    std::size_t count)
{
    std::vector<runtime::ModStoreResult> out;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (out.size() < count && std::chrono::steady_clock::now() < deadline)
    {
        auto polled = worker.Poll();
        for (auto& item : polled)
        {
            out.push_back(std::move(item));
        }
        if (out.size() < count)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    return out;
}

class MockTransport final : public platform::net::ITransport
{
public:
    std::map<std::string, std::vector<std::byte>> files;
    mutable std::vector<std::string> requested;

    [[nodiscard]] bool Supports(platform::net::TransportScheme scheme) const noexcept override
    {
        return scheme != platform::net::TransportScheme::Unknown;
    }

    [[nodiscard]] platform::net::TransferResult
    Fetch(std::string_view uri, std::size_t max_bytes,
          platform::net::TransferPolicy policy) const override
    {
        requested.emplace_back(uri);
        if (!platform::net::IsAllowedTransferUri(uri, policy))
        {
            return {.ok = false, .body = {}, .error = "blocked by policy"};
        }
        const auto it = files.find(std::string(uri));
        if (it == files.end())
        {
            return {.ok = false, .body = {}, .error = "not found"};
        }
        if (it->second.size() > max_bytes)
        {
            return {.ok = false, .body = {}, .error = "too large"};
        }
        return {.ok = true, .body = it->second, .error = {}};
    }
};

TEST_CASE("catalog_transport: URI scheme and security policies")
{
    using platform::net::DetectScheme;
    using platform::net::IsAllowedFileUri;
    using platform::net::IsAllowedSftpURL;
    using platform::net::IsAllowedTransferUri;
    using platform::net::IsLoopbackHTTPURL;
    using platform::net::ResolveRelativeUri;
    using platform::net::TransferPolicy;
    using platform::net::TransportScheme;

    CHECK(DetectScheme("https://example.org/catalog.toml") == TransportScheme::Https);
    CHECK(DetectScheme("http://127.0.0.1:8080/catalog.toml") == TransportScheme::HTTP);
    CHECK(DetectScheme("sftp://mods@example.org:2222/bof3/catalog.toml") == TransportScheme::Sftp);
    CHECK(DetectScheme("file:///tmp/mods/catalog.toml") == TransportScheme::File);
    CHECK(DetectScheme("ftp://example.org/catalog.toml") == TransportScheme::Unknown);

    // Loopback HTTP allowed for UserConfigured, remote plaintext HTTP rejected.
    CHECK(IsLoopbackHTTPURL("http://127.0.0.1:8080/catalog.toml"));
    CHECK(IsLoopbackHTTPURL("http://localhost/mods/catalog.toml"));
    CHECK(IsLoopbackHTTPURL("http://[::1]:9000/catalog.toml"));
    CHECK(!IsLoopbackHTTPURL("http://example.org/catalog.toml"));
    CHECK(!IsLoopbackHTTPURL("http://user@127.0.0.1/catalog.toml"));
    CHECK(!IsLoopbackHTTPURL("http://127.0.0.1/../secret"));
    CHECK(!IsAllowedTransferUri("http://127.0.0.1:8080/catalog.toml", TransferPolicy::ReleaseOnly));
    CHECK(
        IsAllowedTransferUri("http://127.0.0.1:8080/catalog.toml", TransferPolicy::UserConfigured));
    CHECK(!IsAllowedTransferUri("http://example.org/catalog.toml", TransferPolicy::UserConfigured));

    // SFTP allowed without embedded passwords.
    CHECK(IsAllowedSftpURL("sftp://example.org/bof3/catalog.toml"));
    CHECK(IsAllowedSftpURL("sftp://alice@example.org:2222/bof3/catalog.toml"));
    CHECK(!IsAllowedSftpURL("sftp://alice:secret@example.org/bof3/catalog.toml"));
    CHECK(!IsAllowedSftpURL("sftp://example.org/bof3/../etc/passwd"));
    CHECK(!IsAllowedSftpURL("sftp://example.org/bof3/%2e%2e/secret"));
    CHECK(
        !IsAllowedTransferUri("sftp://example.org/bof3/catalog.toml", TransferPolicy::ReleaseOnly));

    // file:// requires absolute path with no traversal, query, or fragment.
    CHECK(IsAllowedFileUri("file:///tmp/bof3/catalog.toml"));
    CHECK(!IsAllowedFileUri("file://relative/catalog.toml"));
    CHECK(!IsAllowedFileUri("file:///tmp/../etc/passwd"));
    CHECK(!IsAllowedFileUri("file:///tmp/catalog.toml#frag"));
    CHECK(!IsAllowedFileUri("file:///tmp/catalog.toml?x=1"));
    CHECK(!IsAllowedTransferUri("file:///tmp/bof3/catalog.toml", TransferPolicy::ReleaseOnly));

    // Relative URI resolution across transports.
    CHECK(ResolveRelativeUri("https://cdn.example.org/bof3/catalog.toml", "packs/demo.pk4") ==
          "https://cdn.example.org/bof3/packs/demo.pk4");
    CHECK(ResolveRelativeUri("sftp://alice@host/mods/catalog.toml", "./demo.pk4") ==
          "sftp://alice@host/mods/demo.pk4");
    CHECK(ResolveRelativeUri("file:///tmp/mods/catalog.toml", "demo.pk4") ==
          "file:///tmp/mods/demo.pk4");
    CHECK(ResolveRelativeUri("file:///tmp/mods/catalog.toml", "https://cdn.example.org/demo.pk4") ==
          "https://cdn.example.org/demo.pk4");
}

TEST_CASE("catalog_transport: local file directory and relative pack install")
{
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() / "bof3_catalog_file_transport_test";
    const std::filesystem::path source_dir = root / "source";
    const std::filesystem::path mods_dir = root / "installed";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);

    const auto pk4 = BuildSamplePk4("local-sample");
    WriteBytes(source_dir / "packs" / "local-sample.pk4", pk4);
    const std::string good_hash = SHA256Hex(pk4);
    WriteText(source_dir / "catalog.toml", std::format("schema = 1\n"
                                                       "[[packs]]\n"
                                                       "id = \"local-sample\"\n"
                                                       "name = \"Local Sample\"\n"
                                                       "version = \"1.0.0\"\n"
                                                       "category = \"example\"\n"
                                                       "url = \"packs/local-sample.pk4\"\n"
                                                       "sha256 = \"{}\"\n"
                                                       "bytes = {}\n",
                                                       good_hash, pk4.size()));

    auto provider = std::make_shared<runtime::TransportCatalogProvider>(
        runtime::CatalogSource{.uri = source_dir.string(), .label = "Local", .official = false},
        platform::net::MakeFileTransport());
    runtime::ModStoreWorker worker(mods_dir, runtime::CatalogProviders({provider}));
    CHECK(worker.RequestRefresh());
    const auto refreshed = WaitForResults(worker, 1U);
    CHECK(refreshed.size() == 1U);
    if (refreshed.size() == 1U)
    {
        CHECK(refreshed[0].ok);
        CHECK(refreshed[0].catalog.size() == 1U);
        CHECK(worker.RequestInstall("local-sample"));
        const auto installed = WaitForResults(worker, 1U);
        CHECK(installed.size() == 1U);
        if (installed.size() == 1U)
        {
            CHECK(installed[0].ok);
            CHECK(std::filesystem::exists(mods_dir / "local-sample.pk4"));
        }
    }

    // Tampered SHA-256 is rejected.
    WriteText(source_dir / "catalog.toml", std::format("schema = 1\n"
                                                       "[[packs]]\n"
                                                       "id = \"local-sample\"\n"
                                                       "name = \"Local Sample\"\n"
                                                       "url = \"packs/local-sample.pk4\"\n"
                                                       "sha256 = \"{}\"\n"
                                                       "bytes = {}\n",
                                                       std::string(64U, '0'), pk4.size()));
    const auto bad_catalog = provider->FetchCatalog();
    CHECK(bad_catalog.ok);
    CHECK(bad_catalog.entries.size() == 1U);
    if (bad_catalog.entries.size() == 1U)
    {
        const auto fetched = provider->FetchPack(bad_catalog.entries[0]);
        CHECK(fetched.ok);
        const auto fail = runtime::InstallModFromBytes(bad_catalog.entries[0], fetched.body,
                                                       root / "bad-install");
        CHECK(!fail.ok);
    }

    std::filesystem::remove_all(root, ec);
}

TEST_CASE("catalog_transport: SFTP provider and GitHub adapter via mock transport")
{
    auto mock = std::make_shared<MockTransport>();
    const auto sftp_pk4 = BuildSamplePk4("sftp-sample");
    const std::string sftp_catalog =
        std::format("schema = 1\n[[packs]]\nid = \"sftp-sample\"\nname = \"SFTP Sample\"\n"
                    "url = \"sftp-sample.pk4\"\nsha256 = \"{}\"\nbytes = {}\n",
                    SHA256Hex(sftp_pk4), sftp_pk4.size());
    mock->files["sftp://alice@files.example.org/bof3/catalog.toml"] = ToBytes(sftp_catalog);
    mock->files["sftp://alice@files.example.org/bof3/sftp-sample.pk4"] = sftp_pk4;

    auto sftp_provider = std::make_shared<runtime::TransportCatalogProvider>(
        runtime::CatalogSource{.uri = "sftp://alice@files.example.org/bof3/catalog.toml",
                               .label = "SFTP",
                               .official = false},
        mock);
    const auto sftp_res = sftp_provider->FetchCatalog();
    CHECK(sftp_res.ok);
    CHECK(sftp_res.entries.size() == 1U);
    if (sftp_res.entries.size() == 1U)
    {
        CHECK(sftp_res.entries[0].url == "sftp://alice@files.example.org/bof3/sftp-sample.pk4");
        const auto pack_res = sftp_provider->FetchPack(sftp_res.entries[0]);
        CHECK(pack_res.ok);
        CHECK(pack_res.body.size() == sftp_pk4.size());
    }

    const auto gh_pk4 = BuildSamplePk4("gh-sample");
    const std::string gh_catalog = std::format(
        "schema = 1\n[[packs]]\nid = \"gh-sample\"\nname = \"GH Sample\"\n"
        "url = "
        "\"https://github.com/raulcorreia7/bof3-mods/releases/download/v1.0.0/gh-sample.pk4\"\n"
        "sha256 = \"{}\"\nbytes = {}\n",
        SHA256Hex(gh_pk4), gh_pk4.size());
    mock->files[std::string(runtime::kDefaultModCatalogURL)] = ToBytes(gh_catalog);
    auto gh_provider = runtime::GitHubReleasesProvider::Official(mock);
    const auto gh_res = gh_provider->FetchCatalog();
    CHECK(gh_res.ok);
    CHECK(gh_res.entries.size() == 1U);
}

#ifndef _WIN32
TEST_CASE("catalog_transport: live loopback HTTP server")
{
    const auto pk4 = BuildSamplePk4("http-sample");
    const std::string catalog_toml =
        std::format("schema = 1\n[[packs]]\nid = \"http-sample\"\nname = \"HTTP Sample\"\n"
                    "url = \"http-sample.pk4\"\nsha256 = \"{}\"\nbytes = {}\n",
                    SHA256Hex(pk4), pk4.size());

    const int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(server_fd >= 0);
    if (server_fd < 0)
    {
        return;
    }
    int opt = 1;
    // NOLINTNEXTLINE(misc-include-cleaner): SOL_SOCKET/SO_REUSEADDR come from <sys/socket.h>
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(bind(server_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    socklen_t len = sizeof(addr);
    CHECK(getsockname(server_fd, reinterpret_cast<sockaddr*>(&addr), &len) == 0);
    const unsigned short port = ntohs(addr.sin_port);
    CHECK(listen(server_fd, 4) == 0);

    std::atomic<bool> stop{false};
    std::thread server(
        [&]
        {
            for (int served = 0; served < 2 && !stop.load(); ++served)
            {
                const int client = accept(server_fd, nullptr, nullptr);
                if (client < 0)
                {
                    break;
                }
                char req[1024]{};
                const auto n = read(client, req, sizeof(req) - 1U);
                const std::string_view req_view(req, n > 0 ? static_cast<std::size_t>(n) : 0U);
                const bool is_pack = req_view.starts_with("GET /http-sample.pk4 ");
                const std::vector<std::byte> body = is_pack ? pk4 : ToBytes(catalog_toml);
                const std::string header = std::format(
                    "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
                    body.size());
                const auto write_all =
                    [client](const void* payload_data, std::size_t total_bytes) noexcept
                {
                    const auto* ptr = static_cast<const char*>(payload_data);
                    std::size_t written = 0U;
                    while (written < total_bytes)
                    {
                        const ssize_t rc = write(client, ptr + written, total_bytes - written);
                        if (rc <= 0)
                        {
                            return false;
                        }
                        written += static_cast<std::size_t>(rc);
                    }
                    return true;
                };
                if (!write_all(header.data(), header.size()) ||
                    !write_all(body.data(), body.size()))
                {
                    close(client);
                    break;
                }
                close(client);
            }
        });

    const std::string base_url = std::format("http://127.0.0.1:{}/catalog.toml", port);
    auto provider = std::make_shared<runtime::TransportCatalogProvider>(
        runtime::CatalogSource{.uri = base_url, .label = "Loopback HTTP", .official = false},
        platform::net::MakeDefaultTransport());
    const auto catalog = provider->FetchCatalog();
    CHECK(catalog.ok);
    CHECK(catalog.entries.size() == 1U);
    if (catalog.entries.size() == 1U)
    {
        const auto pack_res = provider->FetchPack(catalog.entries[0]);
        CHECK(pack_res.ok);
        CHECK(pack_res.body == pk4);
    }
    stop.store(true);
    close(server_fd);
    if (server.joinable())
    {
        server.join();
    }
}
#endif

} // namespace
