#include "platform/net/http_client.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <format>
#include <windows.h>
#include <winhttp.h>
#else
#include <cerrno>
#include <cstdlib>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace platform::net
{
namespace
{
constexpr std::string_view kHttpsPrefix = "https://";
constexpr std::string_view kGithubHost = "github.com";
constexpr std::string_view kGithubReleasePath = "/raulcorreia7/bof3-mods/releases/";
constexpr std::array<std::string_view, 2> kRedirectHosts = {
    "objects.githubusercontent.com",
    "release-assets.githubusercontent.com",
};

[[nodiscard]] bool HasForbiddenChars(std::string_view text) noexcept
{
    constexpr unsigned char kMinPrintable = 0x21U;
    constexpr unsigned char kMaxPrintable = 0x7EU;
    return std::ranges::any_of(text,
                               [](char ch) noexcept
                               {
                                   const auto uch = static_cast<unsigned char>(ch);
                                   return uch < kMinPrintable || uch > kMaxPrintable || ch == '\\';
                               });
}

[[nodiscard]] bool IsAllowedHostAndPath(std::string_view host, std::string_view path) noexcept
{
    if (host == kGithubHost)
    {
        return path.starts_with(kGithubReleasePath);
    }
    if (std::ranges::find(kRedirectHosts, host) != kRedirectHosts.end())
    {
        return path.starts_with('/');
    }
    return false;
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

[[nodiscard]] HttpResult ReadWinHttpBody(HINTERNET request, std::size_t max_bytes)
{
    HttpResult result{};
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
        if (result.body.size() + static_cast<std::size_t>(available) > max_bytes)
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

[[nodiscard]] HttpResult HttpGetWindows(std::string_view url, std::size_t max_bytes)
{
    HttpResult result{};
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

    const WinHttpHandle session{WinHttpOpen(L"bof3-enhanced/0.2", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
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

    const WinHttpHandle conn{
        WinHttpConnect(session.handle, host_buf.data(), comps.nPort, 0U)};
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
    if (WinHttpSendRequest(req.handle, WINHTTP_NO_ADDITIONAL_HEADERS, 0U, WINHTTP_NO_REQUEST_DATA,
                           0U, 0U, 0U) == FALSE ||
        WinHttpReceiveResponse(req.handle, nullptr) == FALSE)
    {
        result.error = "HTTPS request to GitHub failed";
        return result;
    }

    DWORD status = 0U;
    DWORD status_size = sizeof(status);
    constexpr DWORD kHttpOk = 200U;
    if (WinHttpQueryHeaders(req.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
                            WINHTTP_NO_HEADER_INDEX) == FALSE ||
        status != kHttpOk)
    {
        result.error = std::format("GitHub returned HTTP {}", status);
        return result;
    }
    return ReadWinHttpBody(req.handle, max_bytes);
}
#else
[[nodiscard]] HttpResult ReadCurlPipe(int fd, std::size_t max_bytes)
{
    HttpResult result{};
    constexpr std::size_t kChunkSize = 16384UZ;
    std::array<std::byte, kChunkSize> buf{};
    for (;;)
    {
        const ssize_t n = read(fd, buf.data(), buf.size());
        if (n < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            result.error = "Failed while reading curl output";
            result.body.clear();
            return result;
        }
        if (n == 0)
        {
            break;
        }
        const auto count = static_cast<std::size_t>(n);
        if (result.body.size() + count > max_bytes)
        {
            result.error = "Download exceeded maximum allowed size";
            result.body.clear();
            return result;
        }
        result.body.insert(result.body.end(), buf.begin(), buf.begin() + n);
    }
    result.ok = true;
    return result;
}

[[noreturn]] void ExecCurlChild(int write_fd, std::string_view url, std::size_t max_bytes)
{
    constexpr int kExecFailedExit = 127;
    if (dup2(write_fd, STDOUT_FILENO) < 0)
    {
        _exit(kExecFailedExit);
    }
    close(write_fd);
    const std::string max_size_str = std::to_string(max_bytes);
    const std::string url_str(url);
    auto argv = std::to_array<const char*>({
        "curl",
        "--fail",
        "--silent",
        "--show-error",
        "--location",
        "--proto",
        "=https",
        "--proto-redir",
        "=https",
        "--connect-timeout",
        "10",
        "--max-time",
        "30",
        "--max-filesize",
        max_size_str.c_str(),
        "--",
        url_str.c_str(),
        nullptr,
    });
    execvp("curl", const_cast<char* const*>(argv.data()));
    _exit(kExecFailedExit);
}

[[nodiscard]] HttpResult HttpGetPosix(std::string_view url, std::size_t max_bytes)
{
    HttpResult result{};
    std::array<int, 2> pipefd{-1, -1};
    if (pipe(pipefd.data()) != 0)
    {
        result.error = "Failed to open pipe for curl";
        return result;
    }

    const pid_t pid = fork();
    if (pid < 0)
    {
        close(pipefd[0]);
        close(pipefd[1]);
        result.error = "Failed to start curl process";
        return result;
    }

    if (pid == 0)
    {
        close(pipefd[0]);
        ExecCurlChild(pipefd[1], url, max_bytes);
    }

    close(pipefd[1]);
    result = ReadCurlPipe(pipefd[0], max_bytes);
    close(pipefd[0]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0)
    {
        if (errno != EINTR)
        {
            break;
        }
    }
    if (!result.ok)
    {
        return result;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
    {
        result.ok = false;
        result.body.clear();
        result.error = "curl failed to download from GitHub";
    }
    return result;
}
#endif
}

bool IsAllowedModStoreUrl(std::string_view url) noexcept
{
    if (!url.starts_with(kHttpsPrefix) || HasForbiddenChars(url))
    {
        return false;
    }
    const std::string_view rest = url.substr(kHttpsPrefix.size());
    const std::size_t slash = rest.find('/');
    if (slash == std::string_view::npos || slash == 0U)
    {
        return false;
    }
    const std::string_view authority = rest.substr(0, slash);
    const std::string_view path = rest.substr(slash);
    if (authority.contains('@') || authority.contains(':') || path.contains("..") ||
        path.contains('#'))
    {
        return false;
    }
    return IsAllowedHostAndPath(authority, path);
}

HttpResult HttpGet(std::string_view url, std::size_t max_bytes)
{
    if (!IsAllowedModStoreUrl(url))
    {
        return HttpResult{.ok = false, .body = {}, .error = "URL is not in the GitHub allowlist"};
    }
    if (max_bytes == 0U)
    {
        return HttpResult{.ok = false, .body = {}, .error = "Invalid download size limit"};
    }
#ifdef _WIN32
    return HttpGetWindows(url, max_bytes);
#else
    return HttpGetPosix(url, max_bytes);
#endif
}

}
