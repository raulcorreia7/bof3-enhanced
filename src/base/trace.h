#pragma once

#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <string_view>
#include <utility>

namespace core
{

// Opt-in TSV trace (CORE_TRACE=path; legacy BOF3_TRACE): monotonic ns, event kind, detail.
// Events are main-thread only so the audio callback stays allocation-free and lock-free.
class Trace
{
public:
    static Trace& Get() noexcept
    {
        static Trace s_instance;
        return s_instance;
    }

    [[nodiscard]] bool Enabled() const noexcept { return m_file != nullptr; }

    template <typename... Args>
    void Event(std::string_view kind, std::format_string<Args...> fmt, Args&&... args)
    {
        if (m_file == nullptr)
        {
            return;
        }
        const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count();
        std::array<char, 512> detail{};
        const auto result =
            std::format_to_n(detail.data(), detail.size() - 1U, fmt, std::forward<Args>(args)...);
        *result.out = '\0';
        std::fprintf(m_file, "%lld\t%.*s\t%.*s\n", static_cast<long long>(now),
                     static_cast<int>(kind.size()), kind.data(),
                     static_cast<int>(result.out - detail.data()), detail.data());
    }

private:
    Trace()
    {
        const char* path = std::getenv("CORE_TRACE");
        if (path == nullptr || *path == '\0')
        {
            path = std::getenv("BOF3_TRACE");
        }
        if (path != nullptr && *path != '\0')
        {
            m_file = std::fopen(path, "wb");
        }
    }

    ~Trace()
    {
        if (m_file != nullptr)
        {
            std::fclose(m_file);
        }
    }

    std::FILE* m_file = nullptr;
};

} // namespace core

#define CORE_TRACE_EVENT(kind, ...) ::core::Trace::Get().Event(kind, __VA_ARGS__)
