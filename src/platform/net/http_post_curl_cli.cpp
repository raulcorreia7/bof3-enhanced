#include "platform/net/http_internal.h"

#include "platform/net/curl_process.h"
#include "platform/net/http_client.h"
#include "platform/net/transport.h"
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_process.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_timer.h>

#include <cstddef>
#include <format>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace platform::net::detail
{
namespace
{

constexpr std::size_t kMaxHTTPHeaderBytes = 64UZ * 1024UZ;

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

} // namespace

std::shared_ptr<const ITransport> TryMakeCurlLibraryTransport()
{
    return nullptr;
}

HTTPResponse HTTPPostBackend(std::string_view url, std::string_view post_data,
                             std::string_view content_type, std::string_view user_agent,
                             std::size_t max_bytes)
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

} // namespace platform::net::detail
