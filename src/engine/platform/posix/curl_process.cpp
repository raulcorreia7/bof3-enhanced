#include "engine/platform/net/curl_process.h"

#include "engine/platform/os/os.h"
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_process.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace platform::net
{
namespace
{

bool AppendPipeChunk(std::span<const std::byte> chunk, std::size_t max_bytes,
                     std::vector<std::byte>& body, std::string& error_out)
{
    if (chunk.size() > max_bytes || body.size() > max_bytes - chunk.size())
    {
        error_out = "Download exceeded maximum allowed size";
        body.clear();
        return false;
    }
    body.insert(body.end(), chunk.begin(), chunk.end());
    return true;
}

} // namespace

std::vector<std::string> CurlCandidates()
{
    std::vector<std::string> candidates;
    const auto add = [&candidates](std::string_view item)
    {
        if (!item.empty() && std::ranges::find(candidates, item) == candidates.end())
        {
            candidates.emplace_back(item);
        }
    };
    if (const char* override_curl = core::os::GetEnv("BOF3_CURL");
        override_curl != nullptr && override_curl[0] != '\0')
    {
        add(override_curl);
    }
    add("curl");
    add("/usr/bin/curl");
    add("/usr/local/bin/curl");
    add("/opt/homebrew/bin/curl");
    add("/opt/local/bin/curl");
    add("/bin/curl");
    return candidates;
}

void* SpawnCurlProcessRaw(std::span<const char* const> argv)
{
    const SDL_PropertiesID props = SDL_CreateProperties();
    if (props == 0U)
    {
        return nullptr;
    }
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER,
                           const_cast<void*>(static_cast<const void*>(argv.data())));
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_Process* const proc = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    return proc;
}

bool ReadProcessPipeRaw(void* raw_stream, std::size_t max_bytes, std::vector<std::byte>& body,
                        std::string& error_out)
{
    auto* stream = static_cast<SDL_IOStream*>(raw_stream);
    if (stream == nullptr)
    {
        error_out = "Failed to open curl output stream";
        return false;
    }
    constexpr std::size_t kChunkBytes = 16384UZ;
    std::array<std::byte, kChunkBytes> chunk{};
    const SDL_PropertiesID props = SDL_GetIOProperties(stream);
    const int fd = props != 0U ? static_cast<int>(SDL_GetNumberProperty(
                                     props, SDL_PROP_IOSTREAM_FILE_DESCRIPTOR_NUMBER, -1))
                               : -1;
    for (;;)
    {
        const std::size_t count = SDL_ReadIO(stream, chunk.data(), chunk.size());
        if (count > 0U)
        {
            if (!AppendPipeChunk(std::span(chunk).first(count), max_bytes, body, error_out))
            {
                return false;
            }
            continue;
        }
        const SDL_IOStatus status = SDL_GetIOStatus(stream);
        if (status == SDL_IO_STATUS_EOF)
        {
            return true;
        }
        if (status != SDL_IO_STATUS_NOT_READY)
        {
            error_out = "Failed while reading curl output";
            body.clear();
            return false;
        }
        // SDL process pipes are non-blocking; block until curl writes or closes.
        if (fd < 0 || !core::os::WaitFdReadable(fd))
        {
            SDL_Delay(1);
        }
    }
}

bool ReadAndWaitCurlProcess(void* raw_proc, std::size_t max_bytes, std::vector<std::byte>& body,
                            std::string& error_out, bool& exited_out, int& exit_code_out)
{
    auto* proc = static_cast<SDL_Process*>(raw_proc);
    const bool ok_read = ReadProcessPipeRaw(SDL_GetProcessOutput(proc), max_bytes, body, error_out);
    if (!ok_read)
    {
        (void)SDL_KillProcess(proc, true);
    }
    exit_code_out = -1;
    exited_out = SDL_WaitProcess(proc, true, &exit_code_out);
    SDL_DestroyProcess(proc);
    return ok_read;
}

} // namespace platform::net
