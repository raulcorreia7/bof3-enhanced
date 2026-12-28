#include "engine/core/log/trace.h"

#include "engine/core/fs/fs.h"
#include "engine/core/memory/raii.h"
#include "engine/platform/os/os.h"

#include <chrono>
#include <cstdio>
#include <string_view>

namespace core
{
namespace
{
memory::UniqueFile s_trace_file;
} // namespace

Trace& Trace::Get() noexcept
{
    static Trace s_instance;
    return s_instance;
}

Trace::Trace()
{
    const char* path = core::os::GetEnv("CORE_TRACE");
    if (path != nullptr && *path != '\0')
    {
        (void)Open(path);
    }
}

bool Trace::Open(const std::filesystem::path& path)
{
    s_trace_file.reset();
    m_enabled = false;
    if (path.empty())
    {
        return false;
    }
    s_trace_file = core::fs::OpenFile(path, "wb");
    m_enabled = static_cast<bool>(s_trace_file);
    return m_enabled;
}

Trace::~Trace()
{
    s_trace_file.reset();
    m_enabled = false;
}

void Trace::WriteEvent(std::string_view kind, std::string_view detail) noexcept
{
    if (!s_trace_file)
    {
        return;
    }
    const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                         std::chrono::steady_clock::now().time_since_epoch())
                         .count();
    (void)std::fprintf(s_trace_file.get(), "%lld\t%.*s\t%.*s\n", static_cast<long long>(now),
                       static_cast<int>(kind.size()), kind.data(), static_cast<int>(detail.size()),
                       detail.data());
}

} // namespace core
