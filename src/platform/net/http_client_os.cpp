#include "base/build_info.h"
#include "platform/net/http_client.h"

#include <array>
#include <charconv>
#include <cstddef>
#include <format>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
// clang-format off
#include <windows.h>
#include <winhttp.h>
// clang-format on
#else
  #include "base/text/strings.h"
  #include "platform/net/curl_process.h"
  #include <SDL3/SDL_error.h>
  #include <SDL3/SDL_iostream.h>
  #include <SDL3/SDL_process.h>
  #include <SDL3/SDL_properties.h>
  #include <SDL3/SDL_timer.h>
#endif

namespace platform::net
{
#ifdef BOF3_HAVE_LIBCURL
[[nodiscard]] HTTPResponse HTTPPostCurl(std::string_view url, std::string_view post_data,
                                        std::string_view content_type, std::string_view user_agent,
                                        std::size_t max_bytes);
#endif
namespace
{
constexpr int kMaxHTTPRedirects = 5;
constexpr int kHTTPStatusOk = 200;
constexpr int kHTTPRedirectMoved = 301;
constexpr int kHTTPRedirectFound = 302;
constexpr int kHTTPRedirectSeeOther = 303;
constexpr int kHTTPRedirectTemp = 307;
constexpr int kHTTPRedirectPerm = 308;

[[nodiscard]] std::string DefaultUserAgent()
{
    const std::string_view version = core::GetBuildInfo().version;
    return version.empty() ? std::string("bof3-enhanced")
                           : std::format("bof3-enhanced/{}", version);
}

[[nodiscard]] bool IsGitHubApiUrl(std::string_view url) noexcept
{
    return url.starts_with("https://api.github.com/");
}

[[nodiscard]] bool IsRedirectStatus(int status) noexcept
{
    return status == kHTTPRedirectMoved || status == kHTTPRedirectFound ||
           status == kHTTPRedirectSeeOther || status == kHTTPRedirectTemp ||
           status == kHTTPRedirectPerm;
}

#ifdef _WIN32
struct WinHttpHandle
{
    HINTERNET handle = nullptr;

    ~WinHttpHandle()
    {
        if (handle != nullptr)
        {
            WinHttpCloseHandle(handle);
        }
    }
};

[[nodiscard]] std::wstring ToWideAscii(std::string_view text)
{
    std::wstring out;
    out.reserve(text.size());
    for (const char ch : text)
    {
        out.push_back(static_cast<wchar_t>(static_cast<unsigned char>(ch)));
    }
    return out;
}

[[nodiscard]] HTTPResult ReadWinHTTPBody(HINTERNET request, std::size_t max_bytes)
{
    HTTPResult result{};
    for (;;)
    {
        DWORD available = 0U;
        if (WinHttpQueryDataAvailable(request, &available) == FALSE)
        {
            result.error = "WinHTTP failed while checking response size";
            return result;
        }
        if (available == 0U)
        {
            break;
        }
        if (static_cast<std::size_t>(available) > max_bytes - result.body.size())
        {
            result.error = "Download exceeded maximum allowed size";
            result.body.clear();
            return result;
        }
        const std::size_t offset = result.body.size();
        result.body.resize(offset + static_cast<std::size_t>(available));
        DWORD read_bytes = 0U;
        if (WinHttpReadData(request, result.body.data() + offset, available, &read_bytes) == FALSE)
        {
            result.error = "WinHTTP failed while reading response body";
            result.body.clear();
            return result;
        }
        result.body.resize(offset + static_cast<std::size_t>(read_bytes));
    }
    result.ok = true;
    return result;
}

[[nodiscard]] std::string ReadWinHTTPLocation(HINTERNET request)
{
    DWORD size_bytes = 0U;
    WinHttpQueryHeaders(request, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                        WINHTTP_NO_OUTPUT_BUFFER, &size_bytes, WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size_bytes < sizeof(wchar_t))
    {
        return {};
    }
    std::wstring wide(size_bytes / sizeof(wchar_t), L'\0');
    if (WinHttpQueryHeaders(request, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                            wide.data(), &size_bytes, WINHTTP_NO_HEADER_INDEX) == FALSE)
    {
        return {};
    }
    while (!wide.empty() && wide.back() == L'\0')
    {
        wide.pop_back();
    }
    constexpr wchar_t kAsciiMax = 0x7F;
    std::string ascii;
    ascii.reserve(wide.size());
    for (const wchar_t ch : wide)
    {
        if (ch <= 0 || ch > kAsciiMax)
        {
            return {};
        }
        ascii.push_back(static_cast<char>(ch));
    }
    return ascii;
}

[[nodiscard]] HTTPResult HTTPGetWindowsHop(std::string_view url, std::size_t max_bytes,
                                           std::string& redirect_out)
{
    HTTPResult result{};
    const std::wstring wurl = ToWideAscii(url);
    URL_COMPONENTS comps{};
    comps.dwStructSize = sizeof(comps);
    std::array<wchar_t, 256> host_buf{};
    std::array<wchar_t, 2048> path_buf{};
    comps.lpszHostName = host_buf.data();
    comps.dwHostNameLength = static_cast<DWORD>(host_buf.size());
    comps.lpszUrlPath = path_buf.data();
    comps.dwUrlPathLength = static_cast<DWORD>(path_buf.size());
    if (WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0U, &comps) == FALSE)
    {
        result.error = "Failed to parse HTTPS URL";
        return result;
    }

    const std::wstring wide_agent = ToWideAscii(DefaultUserAgent());
    const WinHttpHandle session{WinHttpOpen(wide_agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0U)};
    if (session.handle == nullptr)
    {
        result.error = "Failed to open WinHTTP session";
        return result;
    }
    constexpr int kConnectTimeoutMs = 10000;
    constexpr int kTransferTimeoutMs = 30000;
    WinHttpSetTimeouts(session.handle, kConnectTimeoutMs, kConnectTimeoutMs, kTransferTimeoutMs,
                       kTransferTimeoutMs);

    const WinHttpHandle conn{WinHttpConnect(session.handle, host_buf.data(), comps.nPort, 0U)};
    if (conn.handle == nullptr)
    {
        result.error = "Failed to connect to GitHub";
        return result;
    }

    const WinHttpHandle req{WinHttpOpenRequest(conn.handle, L"GET", path_buf.data(), nullptr,
                                               WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                               WINHTTP_FLAG_SECURE)};
    if (req.handle == nullptr)
    {
        result.error = "Failed to create HTTPS request";
        return result;
    }
    // GitHub's API requires a User-Agent and returns JSON for the release endpoint.
    // Scope GitHub API headers strictly to api.github.com so asset redirects stay clean.
    std::wstring req_headers = L"User-Agent: " + wide_agent + L"\r\n";
    if (IsGitHubApiUrl(url))
    {
        req_headers += L"Accept: application/vnd.github+json\r\n"
                       L"X-GitHub-Api-Version: 2022-11-28\r\n";
    }
    if (WinHttpAddRequestHeaders(req.handle, req_headers.c_str(), static_cast<DWORD>(-1L),
                                 WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE) == FALSE)
    {
        result.error = "Failed to set HTTPS request headers";
        return result;
    }
    DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(req.handle, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy,
                     sizeof(redirect_policy));
    if (WinHttpSendRequest(req.handle, WINHTTP_NO_ADDITIONAL_HEADERS, 0U, WINHTTP_NO_REQUEST_DATA,
                           0U, 0U, 0U) == FALSE ||
        WinHttpReceiveResponse(req.handle, nullptr) == FALSE)
    {
        result.error = "HTTPS request to GitHub failed";
        return result;
    }

    DWORD status = 0U;
    DWORD status_size = sizeof(status);
    if (WinHttpQueryHeaders(req.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
                            WINHTTP_NO_HEADER_INDEX) == FALSE)
    {
        result.error = "Failed to read HTTP status from GitHub";
        return result;
    }
    if (IsRedirectStatus(static_cast<int>(status)))
    {
        redirect_out = ReadWinHTTPLocation(req.handle);
        if (redirect_out.empty())
        {
            result.error = "GitHub redirect missing Location header";
        }
        return result;
    }
    if (status != static_cast<DWORD>(kHTTPStatusOk))
    {
        result.error = std::format("GitHub returned HTTP {}", status);
        return result;
    }
    return ReadWinHTTPBody(req.handle, max_bytes);
}

[[nodiscard]] HTTPResult HTTPGetOsBackend(std::string_view url, std::size_t max_bytes,
                                          URLPolicy policy)
{
    std::string current(url);
    for (int hop = 0; hop <= kMaxHTTPRedirects; ++hop)
    {
        if (!IsAllowedURL(current, policy))
        {
            return HTTPResult{.ok = false, .body = {}, .error = "Redirect URL is not allowed"};
        }
        std::string next_url;
        HTTPResult res = HTTPGetWindowsHop(current, max_bytes, next_url);
        if (res.ok || next_url.empty())
        {
            return res;
        }
        current = std::move(next_url);
    }
    return HTTPResult{.ok = false, .body = {}, .error = "Too many HTTP redirects"};
}
#else
constexpr std::size_t kMaxHTTPHeaderBytes = 64UZ * 1024UZ;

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

[[nodiscard]] std::string ExtractLocationHeader(std::string_view headers)
{
    constexpr std::string_view kLocationPrefix = "location:";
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
        if (core::StartsWithIgnoreCaseAscii(line, kLocationPrefix))
        {
            line.remove_prefix(kLocationPrefix.size());
            return std::string(core::TrimAscii(line));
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

[[nodiscard]] bool ParseCurlHTTPResponse(std::vector<std::byte>& raw, std::size_t max_bytes,
                                         int& status_out, std::string& location_out)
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
        location_out = ExtractLocationHeader(block);
        if (raw.size() - offset > max_bytes)
        {
            return false;
        }
        raw.erase(raw.begin(), raw.begin() + static_cast<std::ptrdiff_t>(offset));
        return true;
    }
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
        "--proto",           "=https",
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

[[nodiscard]] HTTPResult HTTPGetPosixHop(std::string_view url, std::size_t max_bytes,
                                         std::string& redirect_out)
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
        auto* const proc = static_cast<SDL_Process*>(SpawnCurlProcessRaw(argv));
        if (proc == nullptr)
        {
            last_error =
                std::format("could not start curl executable \"{}\": {}", curl_exe, SDL_GetError());
            continue;
        }
        const std::size_t pipe_cap =
            max_bytes > std::numeric_limits<std::size_t>::max() - kMaxHTTPHeaderBytes
                ? std::numeric_limits<std::size_t>::max()
                : max_bytes + kMaxHTTPHeaderBytes;
        HTTPResult result{};
        result.ok =
            ReadProcessPipeRaw(SDL_GetProcessOutput(proc), pipe_cap, result.body, result.error);
        if (!result.ok)
        {
            (void)SDL_KillProcess(proc, true);
        }
        int exit_code = -1;
        const bool exited = SDL_WaitProcess(proc, true, &exit_code);
        SDL_DestroyProcess(proc);
        return FinalizeCurlHop(std::move(result), exited, exit_code, max_bytes, redirect_out);
    }
    return {.ok = false,
            .body = {},
            .error = std::format("{}; install curl or download with the installer", last_error)};
}

[[nodiscard]] HTTPResult HTTPGetOsBackend(std::string_view url, std::size_t max_bytes,
                                          URLPolicy policy)
{
    std::string current(url);
    for (int hop = 0; hop <= kMaxHTTPRedirects; ++hop)
    {
        if (!IsAllowedURL(current, policy))
        {
            return HTTPResult{.ok = false, .body = {}, .error = "Redirect URL is not allowed"};
        }
        std::string next_url;
        HTTPResult res = HTTPGetPosixHop(current, max_bytes, next_url);
        if (res.ok || next_url.empty())
        {
            return res;
        }
        current = std::move(next_url);
    }
    return HTTPResult{.ok = false, .body = {}, .error = "Too many HTTP redirects"};
}
#endif
}

HTTPResult HTTPGet(std::string_view url, std::size_t max_bytes, URLPolicy policy)
{
    if (!IsAllowedURL(url, policy))
    {
        return HTTPResult{.ok = false,
                          .body = {},
                          .error = policy == URLPolicy::UserConfigured
                                       ? "URL is not a valid HTTPS source"
                                       : "URL is not in the GitHub allowlist"};
    }
    if (max_bytes == 0U)
    {
        return HTTPResult{.ok = false, .body = {}, .error = "Invalid download size limit"};
    }
    return HTTPGetOsBackend(url, max_bytes, policy);
}

#ifdef BOF3_HAVE_LIBCURL
namespace
{
[[nodiscard]] HTTPResponse HTTPPostOsBackend(std::string_view url, std::string_view post_data,
                                             std::string_view content_type,
                                             std::string_view user_agent, std::size_t max_bytes)
{
    return HTTPPostCurl(url, post_data, content_type, user_agent, max_bytes);
}
} // namespace
#elif !defined(_WIN32)
namespace
{
[[nodiscard]] std::vector<const char*> BuildCurlPostArgs(const std::string& curl_exe,
                                                         const std::string& max_size_str,
                                                         const std::string& agent_str,
                                                         const std::string& content_header,
                                                         const std::string& url_str)
{
    std::vector<const char*> argv{
        curl_exe.c_str(), "--silent", "--show-error",      "--include",
        "--proto",        "=https",   "--connect-timeout", "10",
        "--max-time",     "30",       "--max-filesize",    max_size_str.c_str(),
        "--data-binary",  "@-",
    };
    if (!agent_str.empty())
    {
        argv.push_back("--user-agent");
        argv.push_back(agent_str.c_str());
    }
    if (!content_header.empty())
    {
        argv.push_back("--header");
        argv.push_back(content_header.c_str());
    }
    argv.push_back("--");
    argv.push_back(url_str.c_str());
    argv.push_back(nullptr);
    return argv;
}

[[nodiscard]] SDL_Process* StartCurlPostProcess(std::vector<const char*>& argv, bool& props_failed,
                                                std::string& last_error)
{
    const SDL_PropertiesID props = SDL_CreateProperties();
    if (props == 0U)
    {
        props_failed = true;
        last_error = "Failed to configure curl";
        return nullptr;
    }
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER,
                           static_cast<void*>(argv.data()));
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_Process* const proc = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (proc == nullptr)
    {
        last_error = std::format("could not start curl: {}", SDL_GetError());
    }
    return proc;
}

void WriteCurlPostInput(SDL_Process* proc, std::string_view post_data)
{
    SDL_IOStream* const stdin_stream = SDL_GetProcessInput(proc);
    if (stdin_stream == nullptr)
    {
        return;
    }
    std::size_t written = 0U;
    while (written < post_data.size())
    {
        const std::size_t n =
            SDL_WriteIO(stdin_stream, post_data.data() + written, post_data.size() - written);
        if (n != 0U)
        {
            written += n;
            continue;
        }
        if (SDL_GetIOStatus(stdin_stream) != SDL_IO_STATUS_NOT_READY)
        {
            break;
        }
        SDL_Delay(1);
    }
    (void)SDL_CloseIO(stdin_stream);
}

[[nodiscard]] HTTPResponse FinishCurlPost(SDL_Process* proc, std::size_t max_bytes)
{
    const std::size_t pipe_cap =
        max_bytes > std::numeric_limits<std::size_t>::max() - kMaxHTTPHeaderBytes
            ? std::numeric_limits<std::size_t>::max()
            : max_bytes + kMaxHTTPHeaderBytes;
    HTTPResult raw{};
    raw.ok = ReadProcessPipeRaw(SDL_GetProcessOutput(proc), pipe_cap, raw.body, raw.error);
    if (!raw.ok)
    {
        (void)SDL_KillProcess(proc, true);
    }
    int exit_code = -1;
    const bool exited = SDL_WaitProcess(proc, true, &exit_code);
    SDL_DestroyProcess(proc);
    if (!raw.ok)
    {
        return {.ok = false, .status = 0, .body = {}, .error = std::move(raw.error)};
    }
    if (!exited || exit_code != 0)
    {
        return {.ok = false,
                .status = 0,
                .body = {},
                .error = std::format("curl POST failed (exit {})", exit_code)};
    }
    int http_code = 0;
    std::string location;
    if (!ParseCurlHTTPResponse(raw.body, max_bytes, http_code, location))
    {
        return {
            .ok = false, .status = 0, .body = {}, .error = "Malformed or oversized HTTP response"};
    }
    std::string text;
    text.resize(raw.body.size());
    for (std::size_t i = 0U; i < raw.body.size(); ++i)
    {
        text[i] = static_cast<char>(raw.body[i]);
    }
    return {.ok = http_code > 0, .status = http_code, .body = std::move(text), .error = {}};
}

[[nodiscard]] HTTPResponse HTTPPostPosixFallback(std::string_view url, std::string_view post_data,
                                                 std::string_view content_type,
                                                 std::string_view user_agent, std::size_t max_bytes)
{
    const std::string max_size_str = std::to_string(max_bytes);
    const std::string url_str(url);
    const std::string content_header =
        content_type.empty() ? std::string{} : std::format("Content-Type: {}", content_type);
    const std::string agent_str(user_agent);
    std::string last_error = "curl was not found; install curl or set BOF3_CURL";
    for (const std::string& curl_exe : CurlCandidates())
    {
        std::vector<const char*> argv =
            BuildCurlPostArgs(curl_exe, max_size_str, agent_str, content_header, url_str);
        bool props_failed = false;
        SDL_Process* const proc = StartCurlPostProcess(argv, props_failed, last_error);
        if (props_failed)
        {
            return {.ok = false, .status = 0, .body = {}, .error = std::move(last_error)};
        }
        if (proc == nullptr)
        {
            continue;
        }
        WriteCurlPostInput(proc, post_data);
        return FinishCurlPost(proc, max_bytes);
    }
    return {.ok = false, .status = 0, .body = {}, .error = std::move(last_error)};
}

[[nodiscard]] HTTPResponse HTTPPostOsBackend(std::string_view url, std::string_view post_data,
                                             std::string_view content_type,
                                             std::string_view user_agent, std::size_t max_bytes)
{
    return HTTPPostPosixFallback(url, post_data, content_type, user_agent, max_bytes);
}
} // namespace
#else
namespace
{
[[nodiscard]] HTTPResponse HTTPPostOsBackend(std::string_view url, std::string_view post_data,
                                             std::string_view content_type,
                                             std::string_view user_agent, std::size_t max_bytes)
{
    const std::wstring wurl = ToWideAscii(url);
    URL_COMPONENTS comps{};
    comps.dwStructSize = sizeof(comps);
    std::array<wchar_t, 256> host_buf{};
    std::array<wchar_t, 2048> path_buf{};
    comps.lpszHostName = host_buf.data();
    comps.dwHostNameLength = static_cast<DWORD>(host_buf.size());
    comps.lpszUrlPath = path_buf.data();
    comps.dwUrlPathLength = static_cast<DWORD>(path_buf.size());
    if (WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0U, &comps) == FALSE ||
        comps.nScheme != INTERNET_SCHEME_HTTPS || host_buf[0] == L'\0')
    {
        return {.ok = false, .status = 0, .body = {}, .error = "URL is not a valid HTTPS source"};
    }
    const WinHttpHandle session{WinHttpOpen(L"bof3-enhanced", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0U)};
    if (session.handle == nullptr)
    {
        return {.ok = false, .status = 0, .body = {}, .error = "Failed to initialize WinHTTP"};
    }
    constexpr int kConnectTimeoutMs = 10000;
    constexpr int kRequestTimeoutMs = 30000;
    WinHttpSetTimeouts(session.handle, kConnectTimeoutMs, kConnectTimeoutMs, kRequestTimeoutMs,
                       kRequestTimeoutMs);
    const WinHttpHandle conn{WinHttpConnect(session.handle, host_buf.data(), comps.nPort, 0U)};
    if (conn.handle == nullptr)
    {
        return {.ok = false, .status = 0, .body = {}, .error = "Failed to connect over HTTPS"};
    }
    const WinHttpHandle req{WinHttpOpenRequest(conn.handle, L"POST", path_buf.data(), nullptr,
                                               WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                               WINHTTP_FLAG_SECURE)};
    if (req.handle == nullptr)
    {
        return {.ok = false, .status = 0, .body = {}, .error = "Failed to create HTTPS request"};
    }
    std::wstring headers;
    if (!user_agent.empty())
    {
        headers += L"User-Agent: " + ToWideAscii(user_agent) + L"\r\n";
    }
    if (!content_type.empty())
    {
        headers += L"Content-Type: " + ToWideAscii(content_type) + L"\r\n";
    }
    if (!headers.empty())
    {
        WinHttpAddRequestHeaders(req.handle, headers.c_str(), static_cast<DWORD>(-1L),
                                 WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }
    DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(req.handle, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy,
                     sizeof(redirect_policy));
    const DWORD body_len = static_cast<DWORD>(post_data.size());
    void* body_ptr =
        post_data.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(post_data.data());
    if (WinHttpSendRequest(req.handle, WINHTTP_NO_ADDITIONAL_HEADERS, 0U, body_ptr, body_len,
                           body_len, 0U) == FALSE ||
        WinHttpReceiveResponse(req.handle, nullptr) == FALSE)
    {
        return {.ok = false, .status = 0, .body = {}, .error = "HTTPS POST request failed"};
    }
    DWORD status = 0U;
    DWORD status_size = sizeof(status);
    if (WinHttpQueryHeaders(req.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
                            WINHTTP_NO_HEADER_INDEX) == FALSE)
    {
        return {.ok = false, .status = 0, .body = {}, .error = "Failed to read HTTP status"};
    }
    HTTPResult res = ReadWinHTTPBody(req.handle, max_bytes);
    if (!res.ok)
    {
        return {.ok = false, .status = 0, .body = {}, .error = std::move(res.error)};
    }
    std::string text;
    text.resize(res.body.size());
    for (std::size_t i = 0U; i < res.body.size(); ++i)
    {
        text[i] = static_cast<char>(res.body[i]);
    }
    return {.ok = status > 0U,
            .status = static_cast<int>(status),
            .body = std::move(text),
            .error = {}};
}
} // namespace
#endif

HTTPResponse HTTPPost(std::string_view url, std::string_view post_data,
                      std::string_view content_type, std::string_view user_agent,
                      std::size_t max_bytes)
{
    if (!IsAllowedUserSourceURL(url))
    {
        return {.ok = false, .status = 0, .body = {}, .error = "URL is not a valid HTTPS source"};
    }
    if (max_bytes == 0U)
    {
        return {.ok = false, .status = 0, .body = {}, .error = "Invalid response size limit"};
    }
    return HTTPPostOsBackend(url, post_data, content_type, user_agent, max_bytes);
}

}
