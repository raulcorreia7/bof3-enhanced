#include "../test_util.h"
#include "engine/modding/catalog_provider.h"
#include "engine/modding/mod_store.h"
#include "engine/platform/net/http_client.h"
#include "engine/platform/net/transport.h"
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
  #include <algorithm>
  #include <mutex>
  #include <netinet/in.h>
  #include <netinet/tcp.h>
  #include <poll.h>
  #include <sys/socket.h>
  #include <unistd.h>
#endif

namespace
{

std::vector<std::byte> BuildSamplePk4(std::string_view id)
{
    const std::filesystem::path tmp = std::filesystem::temp_directory_path() /
                                      ("bof3_transport_pack_" + std::string(id) + ".zip");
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

std::vector<modding::ModStoreResult> WaitForResults(modding::ModStoreWorker& worker,
                                                    std::size_t count)
{
    std::vector<modding::ModStoreResult> out;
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
    WriteBytes(source_dir / "packs" / "local-sample.zip", pk4);
    const std::string good_hash = SHA256Hex(pk4);
    WriteText(source_dir / "catalog.toml", std::format("schema = 1\n"
                                                       "[[packs]]\n"
                                                       "id = \"local-sample\"\n"
                                                       "name = \"Local Sample\"\n"
                                                       "version = \"1.0.0\"\n"
                                                       "category = \"example\"\n"
                                                       "url = \"packs/local-sample.zip\"\n"
                                                       "sha256 = \"{}\"\n"
                                                       "bytes = {}\n",
                                                       good_hash, pk4.size()));

    auto provider = std::make_shared<modding::TransportCatalogProvider>(
        modding::CatalogSource{.uri = source_dir.string(), .label = "Local", .official = false},
        platform::net::MakeFileTransport());
    modding::ModStoreWorker worker(mods_dir, modding::CatalogProviders({provider}));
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
            CHECK(std::filesystem::exists(mods_dir / "local-sample.zip"));
        }
    }

    // Tampered SHA-256 is rejected.
    WriteText(source_dir / "catalog.toml", std::format("schema = 1\n"
                                                       "[[packs]]\n"
                                                       "id = \"local-sample\"\n"
                                                       "name = \"Local Sample\"\n"
                                                       "url = \"packs/local-sample.zip\"\n"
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
        const auto fail = modding::InstallModFromBytes(bad_catalog.entries[0], fetched.body,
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

    auto sftp_provider = std::make_shared<modding::TransportCatalogProvider>(
        modding::CatalogSource{.uri = "sftp://alice@files.example.org/bof3/catalog.toml",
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
    mock->files[std::string(modding::kDefaultModCatalogURL)] = ToBytes(gh_catalog);
    auto gh_provider = modding::OfficialGitHubCatalogProvider(mock);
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
                        const auto rc = write(client, ptr + written, total_bytes - written);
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
    auto provider = std::make_shared<modding::TransportCatalogProvider>(
        modding::CatalogSource{.uri = base_url, .label = "Loopback HTTP", .official = false},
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

  #ifdef BOF3_HAVE_LIBCURL
bool WriteAllFd(int fd, const void* data, std::size_t bytes) noexcept
{
    #ifdef MSG_NOSIGNAL
    constexpr int kSendFlags = MSG_NOSIGNAL;
    #else
    constexpr int kSendFlags = 0;
    #endif
    const auto* ptr = static_cast<const char*>(data);
    std::size_t written = 0U;
    while (written < bytes)
    {
        const auto rc = send(fd, ptr + written, bytes - written, kSendFlags);
        if (rc <= 0)
        {
            return false;
        }
        written += static_cast<std::size_t>(rc);
    }
    return true;
}

std::vector<std::byte> MakePatternBytes(std::size_t size)
{
    std::vector<std::byte> out(size);
    for (std::size_t i = 0U; i < size; ++i)
    {
        out[i] = static_cast<std::byte>((i * 131U + 17U) & 0xFFU);
    }
    return out;
}

std::string ReadHTTPRequest(int client)
{
    std::string req;
    char buf[2048]{};
    while (!req.contains("\r\n\r\n") && req.size() < 8192U)
    {
        const auto n = read(client, buf, sizeof(buf));
        if (n <= 0)
        {
            return {};
        }
        req.append(buf, static_cast<std::size_t>(n));
    }
    return req;
}

std::string ExtractRequestPath(std::string_view req)
{
    if (!req.starts_with("GET "))
    {
        return {};
    }
    const std::size_t end = req.find(' ', 4U);
    if (end == std::string_view::npos)
    {
        return {};
    }
    return std::string(req.substr(4U, end - 4U));
}

std::string ExtractHeaderValue(std::string_view req, std::string_view header_name)
{
    std::size_t pos = 0U;
    while (pos < req.size())
    {
        const std::size_t line_end = req.find("\r\n", pos);
        if (line_end == std::string_view::npos || line_end == pos)
        {
            break;
        }
        const std::string_view line = req.substr(pos, line_end - pos);
        pos = line_end + 2U;
        if (line.size() > header_name.size() + 1U &&
            line.substr(0U, header_name.size()) == header_name && line[header_name.size()] == ':')
        {
            std::string_view value = line.substr(header_name.size() + 1U);
            while (!value.empty() && value.front() == ' ')
            {
                value.remove_prefix(1U);
            }
            return std::string(value);
        }
    }
    return {};
}

class ResilientLoopbackServer
{
public:
    static constexpr std::size_t kDropPayloadBytes = 2UZ * 1024UZ * 1024UZ;
    static constexpr std::size_t kDropCutBytes = 1UZ * 1024UZ * 1024UZ;

    ResilientLoopbackServer() : m_drop_payload(MakePatternBytes(kDropPayloadBytes))
    {
        m_server_fd = socket(AF_INET, SOCK_STREAM, 0);
        CHECK(m_server_fd >= 0);
        if (m_server_fd < 0)
        {
            return;
        }
        int opt = 1;
        // NOLINTNEXTLINE(misc-include-cleaner): SOL_SOCKET/SO_REUSEADDR come from <sys/socket.h>
        setsockopt(m_server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        CHECK(bind(m_server_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
        socklen_t len = sizeof(addr);
        CHECK(getsockname(m_server_fd, reinterpret_cast<sockaddr*>(&addr), &len) == 0);
        m_port = ntohs(addr.sin_port);
        CHECK(listen(m_server_fd, 8) == 0);
        m_thread = std::thread([this] { Serve(); });
    }

    ~ResilientLoopbackServer()
    {
        m_stop.store(true);
        if (m_server_fd >= 0)
        {
            shutdown(m_server_fd, SHUT_RDWR);
            close(m_server_fd);
            m_server_fd = -1;
        }
        if (m_thread.joinable())
        {
            m_thread.join();
        }
    }

    ResilientLoopbackServer(const ResilientLoopbackServer&) = delete;
    ResilientLoopbackServer& operator=(const ResilientLoopbackServer&) = delete;
    ResilientLoopbackServer(ResilientLoopbackServer&&) = delete;
    ResilientLoopbackServer& operator=(ResilientLoopbackServer&&) = delete;

    [[nodiscard]] unsigned short Port() const noexcept { return m_port; }

    [[nodiscard]] const std::vector<std::byte>& DropPayload() const noexcept
    {
        return m_drop_payload;
    }

    void ResetCounters()
    {
        const std::lock_guard lock(m_mutex);
        m_accepts = 0;
        m_not_found_hits = 0;
        m_drop206_hits = 0;
        m_drop200_hits = 0;
        m_drop_no_range_hits = 0;
        m_drop_mismatch_hits = 0;
        m_drop_total_too_big_hits = 0;
        m_drop_416_hits = 0;
        m_drop_redir_hits = 0;
        m_echo_range_hits = 0;
        m_range_headers.clear();
    }

    [[nodiscard]] int Accepts() const
    {
        const std::lock_guard lock(m_mutex);
        return m_accepts;
    }

    [[nodiscard]] int NotFoundHits() const
    {
        const std::lock_guard lock(m_mutex);
        return m_not_found_hits;
    }

    [[nodiscard]] int Drop200Hits() const
    {
        const std::lock_guard lock(m_mutex);
        return m_drop200_hits;
    }

    [[nodiscard]] int Drop416Hits() const
    {
        const std::lock_guard lock(m_mutex);
        return m_drop_416_hits;
    }

    [[nodiscard]] int EchoRangeHits() const
    {
        const std::lock_guard lock(m_mutex);
        return m_echo_range_hits;
    }

    [[nodiscard]] std::vector<std::string> RangeHeaders() const
    {
        const std::lock_guard lock(m_mutex);
        return m_range_headers;
    }

private:
    static bool SendResponse(int client, std::string_view status, std::string_view extra_headers,
                             const void* body, std::size_t body_len) noexcept
    {
        const std::string header = std::format("HTTP/1.1 {}\r\nContent-Length: {}\r\n{}\r\n",
                                               status, body_len, extra_headers);
        if (!WriteAllFd(client, header.data(), header.size()))
        {
            return false;
        }
        return body_len == 0U || WriteAllFd(client, body, body_len);
    }

    void RecordRange(std::string range)
    {
        if (!range.empty())
        {
            const std::lock_guard lock(m_mutex);
            m_range_headers.push_back(std::move(range));
        }
    }

    bool HandleDropRoute(int client, const std::string& path, const std::string& range)
    {
        if (path == "/drop206")
        {
            int hit = 0;
            {
                const std::lock_guard lock(m_mutex);
                hit = ++m_drop206_hits;
            }
            RecordRange(range);
            if (hit == 1)
            {
                const std::string head = std::format(
                    "HTTP/1.1 200 OK\r\nAccept-Ranges: bytes\r\nContent-Length: {}\r\n\r\n",
                    m_drop_payload.size());
                (void)WriteAllFd(client, head.data(), head.size());
                (void)WriteAllFd(client, m_drop_payload.data(), kDropCutBytes);
                shutdown(client, SHUT_WR);
                return false;
            }
            const std::size_t rem = m_drop_payload.size() - kDropCutBytes;
            const std::string extra =
                std::format("Accept-Ranges: bytes\r\nContent-Range: bytes {}-{}/{}\r\n",
                            kDropCutBytes, m_drop_payload.size() - 1U, m_drop_payload.size());
            return SendResponse(client, "206 Partial Content", extra,
                                m_drop_payload.data() + kDropCutBytes, rem);
        }
        if (path == "/drop200")
        {
            int hit = 0;
            {
                const std::lock_guard lock(m_mutex);
                hit = ++m_drop200_hits;
            }
            RecordRange(range);
            if (hit == 1)
            {
                const std::string head = std::format(
                    "HTTP/1.1 200 OK\r\nAccept-Ranges: bytes\r\nContent-Length: {}\r\n\r\n",
                    m_drop_payload.size());
                (void)WriteAllFd(client, head.data(), head.size());
                (void)WriteAllFd(client, m_drop_payload.data(), kDropCutBytes);
                shutdown(client, SHUT_WR);
                return false;
            }
            return SendResponse(client, "200 OK", "", m_drop_payload.data(), m_drop_payload.size());
        }
        if (path == "/drop_no_range")
        {
            int hit = 0;
            {
                const std::lock_guard lock(m_mutex);
                hit = ++m_drop_no_range_hits;
            }
            RecordRange(range);
            if (hit == 1)
            {
                const std::string head = std::format(
                    "HTTP/1.1 200 OK\r\nAccept-Ranges: none\r\nContent-Length: {}\r\n\r\n",
                    m_drop_payload.size());
                (void)WriteAllFd(client, head.data(), head.size());
                (void)WriteAllFd(client, m_drop_payload.data(), kDropCutBytes);
                shutdown(client, SHUT_WR);
                return false;
            }
            return SendResponse(client, "200 OK", "Accept-Ranges: none\r\n", m_drop_payload.data(),
                                m_drop_payload.size());
        }
        if (path == "/drop_mismatch")
        {
            int hit = 0;
            {
                const std::lock_guard lock(m_mutex);
                hit = ++m_drop_mismatch_hits;
            }
            RecordRange(range);
            if (hit == 1)
            {
                const std::string head = std::format(
                    "HTTP/1.1 200 OK\r\nAccept-Ranges: bytes\r\nContent-Length: {}\r\n\r\n",
                    m_drop_payload.size());
                (void)WriteAllFd(client, head.data(), head.size());
                (void)WriteAllFd(client, m_drop_payload.data(), kDropCutBytes);
                shutdown(client, SHUT_WR);
                return false;
            }
            const std::string extra =
                std::format("Accept-Ranges: bytes\r\nContent-Range: bytes 5-{}/{}\r\n",
                            m_drop_payload.size() - 1U, m_drop_payload.size());
            return SendResponse(client, "206 Partial Content", extra, m_drop_payload.data() + 5U,
                                m_drop_payload.size() - 5U);
        }
        if (path == "/drop_total_too_big")
        {
            int hit = 0;
            {
                const std::lock_guard lock(m_mutex);
                hit = ++m_drop_total_too_big_hits;
            }
            RecordRange(range);
            if (hit == 1)
            {
                const std::string head = std::format(
                    "HTTP/1.1 200 OK\r\nAccept-Ranges: bytes\r\nContent-Length: {}\r\n\r\n",
                    m_drop_payload.size());
                (void)WriteAllFd(client, head.data(), head.size());
                (void)WriteAllFd(client, m_drop_payload.data(), kDropCutBytes);
                shutdown(client, SHUT_WR);
                return false;
            }
            const std::string extra =
                std::format("Accept-Ranges: bytes\r\nContent-Range: bytes {}-{}/{}\r\n",
                            kDropCutBytes, m_drop_payload.size() - 1U, 64UZ * 1024UZ * 1024UZ);
            return SendResponse(client, "206 Partial Content", extra, "", 0U);
        }
        if (path == "/drop_416")
        {
            int hit = 0;
            {
                const std::lock_guard lock(m_mutex);
                hit = ++m_drop_416_hits;
            }
            RecordRange(range);
            if (hit == 1)
            {
                const std::string head = std::format(
                    "HTTP/1.1 200 OK\r\nAccept-Ranges: bytes\r\nContent-Length: {}\r\n\r\n",
                    m_drop_payload.size());
                (void)WriteAllFd(client, head.data(), head.size());
                (void)WriteAllFd(client, m_drop_payload.data(), kDropCutBytes);
                shutdown(client, SHUT_WR);
                return false;
            }
            (void)SendResponse(client, "416 Range Not Satisfiable", "Connection: close\r\n", "",
                               0U);
            return false;
        }
        if (path == "/drop_redir")
        {
            int hit = 0;
            {
                const std::lock_guard lock(m_mutex);
                hit = ++m_drop_redir_hits;
            }
            RecordRange(range);
            if (hit == 1)
            {
                const std::string head = std::format(
                    "HTTP/1.1 200 OK\r\nAccept-Ranges: bytes\r\nContent-Length: {}\r\n\r\n",
                    m_drop_payload.size());
                (void)WriteAllFd(client, head.data(), head.size());
                (void)WriteAllFd(client, m_drop_payload.data(), kDropCutBytes);
                shutdown(client, SHUT_WR);
                return false;
            }
            return SendResponse(client, "302 Found", "Location: /echo_no_range\r\n", "", 0U);
        }
        return false;
    }

    bool HandleRequest(int client, const std::string& req)
    {
        const std::string path = ExtractRequestPath(req);
        const std::string range = ExtractHeaderValue(req, "Range");
        if (path == "/item")
        {
            constexpr std::string_view kBody = "reuse-ok";
            return SendResponse(client, "200 OK", "", kBody.data(), kBody.size());
        }
        if (path == "/echo_no_range")
        {
            if (!range.empty())
            {
                const std::lock_guard lock(m_mutex);
                ++m_echo_range_hits;
            }
            constexpr std::string_view kBody = "clean-hdr";
            return SendResponse(client, "200 OK", "", kBody.data(), kBody.size());
        }
        if (path == "/r0" || path == "/r1" || path == "/r2")
        {
            const std::string_view next = path == "/r0" ? "/r1" : (path == "/r1" ? "/r2" : "/ok");
            const std::string extra = std::format("Location: {}\r\n", next);
            return SendResponse(client, "302 Found", extra, "redir", 5U);
        }
        if (path == "/ok")
        {
            constexpr std::string_view kBody = "final-ok";
            return SendResponse(client, "200 OK", "", kBody.data(), kBody.size());
        }
        if (path == "/redir_remote")
        {
            return SendResponse(client, "302 Found", "Location: http://example.org/blocked\r\n", "",
                                0U);
        }
        if (path == "/redir_file")
        {
            return SendResponse(client, "302 Found", "Location: file:///etc/passwd\r\n", "", 0U);
        }
        if (path == "/loop")
        {
            return SendResponse(client, "302 Found", "Location: /loop\r\n", "", 0U);
        }
        if (path == "/huge_hdr")
        {
            constexpr std::string_view kHead =
                "HTTP/1.1 200 OK\r\nContent-Length: 52428800\r\nConnection: close\r\n\r\n";
            (void)WriteAllFd(client, kHead.data(), kHead.size());
            return false;
        }
        if (path == "/exact128k")
        {
            constexpr std::size_t kSize = 128UZ * 1024UZ;
            return SendResponse(client, "200 OK", "", m_drop_payload.data(), kSize);
        }
        if (path == "/notfound")
        {
            {
                const std::lock_guard lock(m_mutex);
                ++m_not_found_hits;
            }
            (void)SendResponse(client, "404 Not Found", "Connection: close\r\n", "missing", 7U);
            return false;
        }
        if (path == "/require_ua")
        {
            const std::string ua = ExtractHeaderValue(req, "User-Agent");
            if (ua.empty())
            {
                (void)SendResponse(client, "403 Forbidden", "Connection: close\r\n",
                                   "User-Agent required", 19U);
                return false;
            }
            return SendResponse(client, "200 OK", "", ua.data(), ua.size());
        }
        if (path == "/rate_limited")
        {
            (void)SendResponse(client, "403 Forbidden",
                               "X-RateLimit-Remaining: 0\r\nConnection: close\r\n", "limit", 5U);
            return false;
        }
        if (path == "/stall")
        {
            pollfd pfd{};
            pfd.fd = client;
            pfd.events = POLLIN;
            // Wait up to 25s, returning early as soon as the client times out and disconnects.
            (void)poll(&pfd, 1U, 25000);
            return false;
        }
        if (path.starts_with("/drop"))
        {
            return HandleDropRoute(client, path, range);
        }
        (void)SendResponse(client, "404 Not Found", "Connection: close\r\n", "", 0U);
        return false;
    }

    void Serve()
    {
        while (!m_stop.load())
        {
            const int client = accept(m_server_fd, nullptr, nullptr);
            if (client < 0)
            {
                break;
            }
            int nodelay = 1;
            setsockopt(client, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
    #ifdef SO_NOSIGPIPE
            int nosigpipe = 1;
            setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &nosigpipe, sizeof(nosigpipe));
    #endif
            {
                const std::lock_guard lock(m_mutex);
                ++m_accepts;
            }
            for (;;)
            {
                const std::string req = ReadHTTPRequest(client);
                if (req.empty() || !HandleRequest(client, req))
                {
                    break;
                }
            }
            close(client);
        }
    }

    int m_server_fd = -1;
    unsigned short m_port = 0U;
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
    std::vector<std::byte> m_drop_payload;
    mutable std::mutex m_mutex;
    int m_accepts = 0;
    int m_not_found_hits = 0;
    int m_drop206_hits = 0;
    int m_drop200_hits = 0;
    int m_drop_no_range_hits = 0;
    int m_drop_mismatch_hits = 0;
    int m_drop_total_too_big_hits = 0;
    int m_drop_416_hits = 0;
    int m_drop_redir_hits = 0;
    int m_echo_range_hits = 0;
    std::vector<std::string> m_range_headers;
};

TEST_CASE("catalog_transport: reuse, redirect policy, Content-Length cap, Range resume")
{
    ResilientLoopbackServer server;
    if (server.Port() == 0U)
    {
        return;
    }
    const std::string base = std::format("http://127.0.0.1:{}", server.Port());
    auto transport = platform::net::MakeDefaultTransport();
    constexpr auto kPolicy = platform::net::TransferPolicy::UserConfigured;

    // Repeated GETs reuse the same keep-alive connection.
    server.ResetCounters();
    for (int i = 0; i < 6; ++i)
    {
        const auto res = transport->Fetch(base + "/item", 1024U, kPolicy);
        CHECK(res.ok);
        CHECK(res.body == ToBytes("reuse-ok"));
    }
    CHECK(server.Accepts() == 1);

    // Valid 3-hop redirect succeeds; disallowed targets and loops fail.
    const auto redir_ok = transport->Fetch(base + "/r0", 1024U, kPolicy);
    CHECK(redir_ok.ok);
    CHECK(redir_ok.body == ToBytes("final-ok"));
    CHECK(!transport->Fetch(base + "/redir_remote", 1024U, kPolicy).ok);
    CHECK(!transport->Fetch(base + "/redir_file", 1024U, kPolicy).ok);
    const auto loop_res = transport->Fetch(base + "/loop", 1024U, kPolicy);
    CHECK(!loop_res.ok);
    CHECK(loop_res.error == "Too many HTTP redirects");

    // Oversized Content-Length is rejected upfront; exact Content-Length returns all bytes.
    const auto huge_res = transport->Fetch(base + "/huge_hdr", 64UZ * 1024UZ, kPolicy);
    CHECK(!huge_res.ok);
    CHECK(huge_res.error.contains("maximum allowed size"));
    const auto exact_res = transport->Fetch(base + "/exact128k", 256UZ * 1024UZ, kPolicy);
    CHECK(exact_res.ok);
    CHECK(exact_res.body.size() == 128UZ * 1024UZ);
    CHECK(std::equal(exact_res.body.begin(), exact_res.body.end(), server.DropPayload().begin()));

    // Dropped mid-body download resumes via Range: bytes=<offset>- with 206 Partial Content.
    server.ResetCounters();
    const auto resumed = transport->Fetch(base + "/drop206", 4UZ * 1024UZ * 1024UZ, kPolicy);
    CHECK(resumed.ok);
    CHECK(resumed.body == server.DropPayload());
    const auto ranges = server.RangeHeaders();
    CHECK(ranges.size() == 1U);
    if (ranges.size() == 1U)
    {
        CHECK(ranges[0] == std::format("bytes={}-", ResilientLoopbackServer::kDropCutBytes));
    }

    // Server ignoring Range with 200 OK restarts cleanly from byte 0 with no duplication.
    server.ResetCounters();
    const auto restarted = transport->Fetch(base + "/drop200", 4UZ * 1024UZ * 1024UZ, kPolicy);
    CHECK(restarted.ok);
    CHECK(restarted.body == server.DropPayload());
    CHECK(server.Drop200Hits() == 2);

    // Server advertising Accept-Ranges: none restarts cleanly without sending Range.
    server.ResetCounters();
    const auto no_range = transport->Fetch(base + "/drop_no_range", 4UZ * 1024UZ * 1024UZ, kPolicy);
    CHECK(no_range.ok);
    CHECK(no_range.body == server.DropPayload());
    CHECK(server.RangeHeaders().empty());

    // Mismatched Content-Range on 206 is rejected instead of corrupting output.
    const auto mismatch = transport->Fetch(base + "/drop_mismatch", 4UZ * 1024UZ * 1024UZ, kPolicy);
    CHECK(!mismatch.ok);

    // 206 reporting total > max_bytes is rejected upfront.
    const auto too_big =
        transport->Fetch(base + "/drop_total_too_big", 4UZ * 1024UZ * 1024UZ, kPolicy);
    CHECK(!too_big.ok);
    CHECK(too_big.error.contains("maximum allowed size"));

    // 416 Range Not Satisfiable fails cleanly without further retries.
    server.ResetCounters();
    const auto r416 = transport->Fetch(base + "/drop_416", 4UZ * 1024UZ * 1024UZ, kPolicy);
    CHECK(!r416.ok);
    CHECK(server.Drop416Hits() == 2);

    // Redirect after a partial download clears Range and stale bytes on the next hop.
    server.ResetCounters();
    const auto redir_after_drop =
        transport->Fetch(base + "/drop_redir", 4UZ * 1024UZ * 1024UZ, kPolicy);
    CHECK(redir_after_drop.ok);
    CHECK(redir_after_drop.body == ToBytes("clean-hdr"));
    CHECK(server.EchoRangeHits() == 0);

    // Reused handle carries no Range header into the next unrelated GET.
    const auto clean_next = transport->Fetch(base + "/echo_no_range", 1024U, kPolicy);
    CHECK(clean_next.ok);
    CHECK(server.EchoRangeHits() == 0);

    // 4xx responses are never retried.
    server.ResetCounters();
    const auto not_found = transport->Fetch(base + "/notfound", 1024U, kPolicy);
    CHECK(!not_found.ok);
    CHECK(server.NotFoundHits() == 1);

    // Every GET sends a bof3-enhanced User-Agent (required by api.github.com), and HTTP 403
    // with X-RateLimit-Remaining: 0 reports a clear rate-limit diagnostic.
    const auto ua_res = transport->Fetch(base + "/require_ua", 1024U, kPolicy);
    CHECK(ua_res.ok);
    const std::string ua_body(reinterpret_cast<const char*>(ua_res.body.data()),
                              ua_res.body.size());
    CHECK(ua_body.starts_with("bof3-enhanced"));
    const auto rl_res = transport->Fetch(base + "/rate_limited", 1024U, kPolicy);
    CHECK(!rl_res.ok);
    CHECK(rl_res.error.contains("rate limit"));
}

TEST_CASE("catalog_transport: low-speed stall fails before legacy 300s cap")
{
    ResilientLoopbackServer server;
    if (server.Port() == 0U)
    {
        return;
    }
    const std::string base = std::format("http://127.0.0.1:{}", server.Port());
    auto transport = platform::net::MakeDefaultTransport();
    const auto start = std::chrono::steady_clock::now();
    const auto res = transport->Fetch(base + "/stall", 32UZ * 1024UZ * 1024UZ,
                                      platform::net::TransferPolicy::UserConfigured);
    const auto elapsed_s =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    CHECK(!res.ok);
    CHECK(elapsed_s >= 14.0);
    CHECK(elapsed_s < 30.0);
}
  #endif
#endif

TEST_CASE(
    "catalog_transport: URL policy accepts port/IPv6 for user sources and rejects for releases")
{
    CHECK(platform::net::IsAllowedUserSourceURL("https://example.org:8443/mods/catalog.toml"));
    CHECK(platform::net::IsAllowedUserSourceURL("https://[::1]:8443/mods/catalog.toml"));
    CHECK(platform::net::IsAllowedUserSourceURL("https://[2001:db8::1]/mods/catalog.toml"));
    CHECK_FALSE(platform::net::IsAllowedUserSourceURL("https://example.org:0/mods/catalog.toml"));
    CHECK_FALSE(
        platform::net::IsAllowedUserSourceURL("https://example.org:70000/mods/catalog.toml"));
    CHECK_FALSE(platform::net::IsAllowedUserSourceURL("https://example.org:abc/mods/catalog.toml"));
    CHECK_FALSE(platform::net::IsAllowedUserSourceURL("https://[::1]:0/mods/catalog.toml"));

    CHECK_FALSE(platform::net::IsAllowedReleaseURL(
        "https://github.com:443/raulcorreia7/bof3-enhanced/releases/download/v1.0/a.zip"));
    CHECK_FALSE(platform::net::IsAllowedReleaseURL(
        "https://[::1]/raulcorreia7/bof3-enhanced/releases/download/v1.0/a.zip"));
    CHECK(platform::net::IsAllowedReleaseURL(
        "https://github.com/raulcorreia7/bof3-enhanced/releases.atom"));
    CHECK_FALSE(platform::net::IsAllowedReleaseURL(
        "https://github.com/raulcorreia7/bof3-enhanced/releases.atom/evil"));
}

} // namespace
