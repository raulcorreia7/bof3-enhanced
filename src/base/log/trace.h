#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <format>
#include <string_view>
#include <utility>

namespace core
{

// Opt-in TSV trace (--trace-file PATH or CORE_TRACE=path): monotonic ns, event kind, detail.
// Events are main-thread only so the audio callback stays allocation-free and lock-free.
class Trace
{
public:
    static Trace& Get() noexcept;

    bool Open(const std::filesystem::path& path);

    [[nodiscard]] bool Enabled() const noexcept { return m_enabled; }

    template <typename... Args>
    void Event(std::string_view kind, std::format_string<Args...> fmt, Args&&... args)
    {
        if (!m_enabled)
        {
            return;
        }
        std::array<char, 512> detail{};
        const auto result =
            std::format_to_n(detail.data(), detail.size() - 1U, fmt, std::forward<Args>(args)...);
        WriteEvent(kind, std::string_view(detail.data(),
                                          static_cast<std::size_t>(result.out - detail.data())));
    }

private:
    Trace();
    ~Trace();

    Trace(const Trace&) = delete;
    Trace& operator=(const Trace&) = delete;

    void WriteEvent(std::string_view kind, std::string_view detail) noexcept;

    bool m_enabled = false;
};

} // namespace core

#define CORE_TRACE_EVENT(kind, ...) ::core::Trace::Get().Event(kind, __VA_ARGS__)
