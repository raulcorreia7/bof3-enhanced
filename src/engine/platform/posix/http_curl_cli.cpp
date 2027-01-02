#include "engine/core/text/strings.h"
#include "engine/platform/net/curl_process.h"
#include "engine/platform/net/http_client.h"
#include "engine/platform/net/http_internal.h"
#include "engine/platform/net/transport.h"
#include <SDL3/SDL_error.h>

#include <array>
#include <charconv>
#include <cstddef>
#include <format>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace platform::net::detail
{
namespace
{

[[nodiscard]] int ParseHTTPStatusLine(std::string_view line) noexcept
{
    if (!line.starts_with("HTTP/"))
    {
        return 0;
    }
    const std::size_t sp = line.find(' ');
    if (sp == std::string_view::npos || sp + 1U >= line.size())
    {
        return 0;
    }
    const std::string_view tail = line.substr(sp + 1U);
    int code = 0;
    const auto [ptr, ec] = std::from_chars(tail.data(), tail.data() + tail.size(), code);
    return ec == std::errc{} ? code : 0;
}

[[nodiscard]] std::string ExtractHeader(std::string_view headers, std::string_view prefix)
{
    std::size_t pos = 0U;
    while (pos < headers.size())
    {
        const std::size_t end = headers.find('\n', pos);
        const std::size_t line_end = end == std::string_view::npos ? headers.size() : end;
        std::string_view line = headers.substr(pos, line_end - pos);
        if (!line.empty() && line.back() == '\r')
        {
            line.remove_suffix(1U);
        }
        if (core::string::StartsWithIgnoreCaseAscii(line, prefix))
        {
            line.remove_prefix(prefix.size());
            return std::string(core::string::TrimAscii(line));
        }
        pos = end == std::string_view::npos ? headers.size() : end + 1U;
    }
    return {};
}

[[nodiscard]] bool IsInterimHTTPHeader(int code, std::string_view first_line) noexcept
{
    constexpr int kHTTPInterimMin = 100;
    constexpr int kHTTPInterimMax = 199;
    const bool proxy_connect =
        code == kHTTPStatusOk && first_line.contains("Connection established");
    return (code >= kHTTPInterimMin && code <= kHTTPInterimMax) || proxy_connect;
}

[[nodiscard]] HTTPResult FinalizeCurlHop(HTTPResult result, bool exited, int exit_code,
                                         std::size_t max_bytes, std::string& redirect_out)
{
    if (!result.ok)
    {
        return result;
    }
    if (!exited || exit_code != 0)
    {
        return {.ok = false,
                .body = {},
                .error = std::format("curl failed to download the file (exit {})", exit_code)};
    }
    int http_code = 0;
    std::string location;
    if (!ParseCurlHTTPResponse(result.body, max_bytes, http_code, location))
    {
        return {.ok = false, .body = {}, .error = "Malformed or oversized HTTP response"};
    }
    if (IsRedirectStatus(http_code))
    {
        redirect_out = std::move(location);
        return {.ok = false,
                .body = {},
                .error = redirect_out.empty() ? "HTTP redirect missing Location header" : ""};
    }
    if (http_code != kHTTPStatusOk)
    {
        return {
            .ok = false, .body = {}, .error = std::format("Server returned HTTP {}", http_code)};
    }
    return result;
}

[[nodiscard]] std::vector<const char*> MakeCurlArgv(const std::string& curl_exe,
                                                    const std::string& max_time_str,
                                                    const std::string& max_size_str,
                                                    const std::string& user_agent, bool github_api,
                                                    const std::string& url_str)
{
    std::vector<const char*> argv{
        curl_exe.c_str(),    "--silent",
        "--show-error",      "--include",
        "--proto",           IsLoopbackHTTPURL(url_str) ? "=http" : "=https",
        "--connect-timeout", "10",
        "--max-time",        max_time_str.c_str(),
        "--max-filesize",    max_size_str.c_str(),
        "--user-agent",      user_agent.c_str(),
    };
    if (github_api)
    {
        argv.push_back("--header");
        argv.push_back("Accept: application/vnd.github+json");
        argv.push_back("--header");
        argv.push_back("X-GitHub-Api-Version: 2022-11-28");
    }
    argv.push_back("--");
    argv.push_back(url_str.c_str());
    argv.push_back(nullptr);
    return argv;
}

[[nodiscard]] TransferResult ExecuteCurlAttempt(const std::string& exe, const std::string& uri,
                                                const std::string& proto_arg,
                                                std::string_view proto, const std::string& max_time,
                                                const std::string& max_size, std::size_t max_bytes,
                                                std::string& last_error)
{
    const auto full_argv = std::to_array<const char*>({
        exe.c_str(),
        "--silent",
        "--show-error",
        "--fail",
        "--proto",
        proto_arg.c_str(),
        "--connect-timeout",
        "10",
        "--max-time",
        max_time.c_str(),
        "--max-filesize",
        max_size.c_str(),
        "--",
        uri.c_str(),
        nullptr,
    });
    void* const proc = SpawnCurlProcessRaw(full_argv);
    if (proc == nullptr)
    {
        last_error = std::format("could not start curl \"{}\": {}", exe, SDL_GetError());
        return {.ok = false, .body = {}, .error = {}};
    }
    std::vector<std::byte> body;
    std::string read_error;
    bool exited = false;
    int exit_code = -1;
    if (!ReadAndWaitCurlProcess(proc, max_bytes, body, read_error, exited, exit_code))
    {
        return {.ok = false, .body = {}, .error = std::move(read_error)};
    }
    if (!exited || exit_code != 0)
    {
        return {.ok = false,
                .body = {},
                .error = std::format("curl failed for {} (exit {})", proto, exit_code)};
    }
    return {.ok = true, .body = std::move(body), .error = {}};
}

[[nodiscard]] TransferResult FetchViaCurlSubprocess(std::string_view uri, std::string_view proto,
                                                    std::size_t max_bytes)
{
    constexpr std::size_t kLargeBytes = 16UZ * 1024UZ * 1024UZ;
    const std::string max_size = std::to_string(max_bytes);
    const std::string max_time = max_bytes > kLargeBytes ? "300" : "30";
    const std::string proto_arg = std::format("={}", proto);
    const std::string uri_str(uri);
    std::string last_error = "curl was not found; install curl or set BOF3_CURL";
    for (const std::string& exe : CurlCandidates())
    {
        const std::string prev_err = last_error;
        TransferResult res = ExecuteCurlAttempt(exe, uri_str, proto_arg, proto, max_time, max_size,
                                                max_bytes, last_error);
        if (res.ok || !res.error.empty() || last_error == prev_err)
        {
            return res;
        }
    }
    return {.ok = false, .body = {}, .error = last_error};
}

class CurlCliFallbackTransport final : public ITransport
{
public:
    [[nodiscard]] bool Supports(TransportScheme scheme) const noexcept override
    {
        return scheme == TransportScheme::Https || scheme == TransportScheme::HTTP ||
               scheme == TransportScheme::Sftp;
    }

    [[nodiscard]] TransferResult Fetch(std::string_view uri, std::size_t max_bytes,
                                       TransferPolicy policy) const override
    {
        const TransportScheme scheme = DetectScheme(uri);
        if (!IsAllowedTransferUri(uri, policy))
        {
            return {.ok = false, .body = {}, .error = "Source URI is not allowed by policy"};
        }
        if (scheme == TransportScheme::Https)
        {
            return FetchHttpsViaHTTPGet(uri, max_bytes, policy);
        }
        if (scheme == TransportScheme::HTTP)
        {
            return FetchViaCurlSubprocess(uri, "http", max_bytes);
        }
        if (scheme == TransportScheme::Sftp)
        {
            return FetchViaCurlSubprocess(uri, "sftp", max_bytes);
        }
        return {.ok = false, .body = {}, .error = "Unsupported transport scheme"};
    }
};

} // namespace

bool ParseCurlHTTPResponse(std::vector<std::byte>& raw, std::size_t max_bytes, int& status_out,
                           std::string& location_out, StreamResponse* stream)
{
    constexpr std::string_view kHeaderSep = "\r\n\r\n";
    const std::string_view view(reinterpret_cast<const char*>(raw.data()), raw.size());
    std::size_t offset = 0U;
    for (;;)
    {
        const std::size_t sep = view.find(kHeaderSep, offset);
        if (sep == std::string_view::npos || sep - offset > kMaxHTTPHeaderBytes)
        {
            return false;
        }
        const std::string_view block = view.substr(offset, sep - offset);
        const std::string_view first_line = block.substr(0U, block.find('\n'));
        const int code = ParseHTTPStatusLine(first_line);
        if (code == 0)
        {
            return false;
        }
        offset = sep + kHeaderSep.size();
        if (IsInterimHTTPHeader(code, first_line))
        {
            continue;
        }
        status_out = code;
        location_out = ExtractHeader(block, "location:");
        if (stream)
        {
            stream->etag = ExtractHeader(block, "etag:");
            stream->content_range = ExtractHeader(block, "content-range:");
        }
        if (raw.size() - offset > max_bytes)
        {
            return false;
        }
        raw.erase(raw.begin(), raw.begin() + static_cast<std::ptrdiff_t>(offset));
        return true;
    }
}

#ifdef ENGINE_STREAM_CURL_CLI
StreamResponse GetStreamBackend(const std::string& url, StreamRequest request)
{
    const auto limit = std::to_string(request.max_bytes);
    const auto range = "Range: " + request.Range();
    const auto match = std::format("If-Match: {}", request.if_match);
    for (const auto& exe : CurlCandidates())
    {
        std::vector<const char*> args{
            exe.c_str(), "--disable",      "--globoff",         "--silent", "--include",
            "--proto",   "=http,https",    "--connect-timeout", "10",       "--max-time",
            "30",        "--max-filesize", limit.c_str()};
        if (request.offset)
        {
            args.insert(args.end(), {"--header", range.c_str()});
        }
        if (!request.if_match.empty())
        {
            args.insert(args.end(), {"--header", match.c_str()});
        }
        args.insert(args.end(), {"--", url.c_str(), nullptr});
        auto* proc = SpawnCurlProcessRaw(args);
        if (!proc)
        {
            continue;
        }
        StreamResponse response;
        bool exited = false;
        int code = -1;
        std::string location;
        if (!ReadAndWaitCurlProcess(proc, PipeCapBytes(request.max_bytes), response.body,
                                    response.error, exited, code) ||
            !ParseCurlHTTPResponse(response.body, request.max_bytes, response.status, location,
                                   &response) ||
            !exited || code != 0)
        {
            response.error = "Invalid or oversized curl stream";
            response.body.clear();
        }
        return response;
    }
    return {.error = "curl unavailable"};
}
#endif

HTTPResult HTTPGetHop(std::string_view url, std::size_t max_bytes, std::string& redirect_out)
{
    constexpr std::size_t kLargeDownloadBytes = 16UZ * 1024UZ * 1024UZ;
    const std::string max_size_str = std::to_string(max_bytes);
    const std::string max_time_str = max_bytes > kLargeDownloadBytes ? "300" : "30";
    const std::string user_agent = DefaultUserAgent();
    const bool github_api = IsGitHubApiUrl(url);
    const std::string url_str(url);
    std::string last_error = "curl was not found; install curl or set BOF3_CURL";
    for (const std::string& curl_exe : CurlCandidates())
    {
        const std::vector<const char*> argv =
            MakeCurlArgv(curl_exe, max_time_str, max_size_str, user_agent, github_api, url_str);
        void* const proc = SpawnCurlProcessRaw(argv);
        if (proc == nullptr)
        {
            last_error =
                std::format("could not start curl executable \"{}\": {}", curl_exe, SDL_GetError());
            continue;
        }
        HTTPResult result{};
        bool exited = false;
        int exit_code = -1;
        result.ok = ReadAndWaitCurlProcess(proc, PipeCapBytes(max_bytes), result.body, result.error,
                                           exited, exit_code);
        return FinalizeCurlHop(std::move(result), exited, exit_code, max_bytes, redirect_out);
    }
    return {.ok = false,
            .body = {},
            .error = std::format("{}; install curl or download with the installer", last_error)};
}

std::shared_ptr<const ITransport> MakePlatformFallbackTransport()
{
    return std::make_shared<CurlCliFallbackTransport>();
}

} // namespace platform::net::detail
