#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <optional>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace core
{

enum class LogLevel : std::int8_t
{
    Off = -1,
    Error = 0,
    Warn = 1,
    Info = 2,
    Debug = 3,
    Trace = 4,
};

struct LogEntry
{
    std::uint64_t seq = 0U;
    std::int64_t epoch_ms = 0;
    LogLevel level = LogLevel::Info;
    std::string category{};
    std::string message{};
};

struct Log
{
    using Level = LogLevel;

    static constexpr std::size_t kDefaultMaxFileBytes = std::size_t{4U} * 1024U * 1024U;

    static std::optional<Level> ParseLevel(std::string_view name);
    static std::optional<Level> ParseChannelLevel(std::string_view name);
    static Level Shift(Level level, int steps);
    static void SetLevel(Level level);
    static Level GetLevel();
    static void SetChannelLevel(std::string_view channel, Level level);
    static void ClearChannelLevel(std::string_view channel);
    static void ClearChannelLevels();
    static bool ApplyChannelSpec(std::string_view spec, std::string* error_out = nullptr);
    [[nodiscard]] static Level EffectiveChannelLevel(std::string_view channel) noexcept;
    [[nodiscard]] static bool ShouldLog(Level level, std::string_view channel) noexcept;
    static void SetStderr(bool on);
    static void SetMaxFileBytes(std::size_t max_bytes);
    static bool Open(const std::filesystem::path& file);
    static std::filesystem::path Path();
    static void Flush();
    static void Close();
    static std::size_t CopyTailUnsafe(std::span<char> out) noexcept;
    static std::size_t ReadRing(std::uint64_t since_seq, std::vector<LogEntry>& out,
                                std::size_t max_entries = 0U);
    static void Write(Level level, std::string_view category, std::string_view message);
    static void VWrite(Level level, std::string_view category, std::string_view format,
                       std::format_args args);
    static void VError(std::string_view category, std::source_location loc, std::string_view format,
                       std::format_args args);

    template <typename... Args>
    static void WriteFormatted(Level level, std::string_view category,
                               std::format_string<Args...> format, Args&&... args)
    {
        VWrite(level, category, format.get(), std::make_format_args(args...));
    }

    template <typename... Args>
    static void Print(Level level, std::string_view category, std::format_string<Args...> format,
                      Args&&... args)
    {
        if (ShouldLog(level, category))
        {
            VWrite(level, category, format.get(), std::make_format_args(args...));
        }
    }

    template <typename... Args> struct FormatWithLocation
    {
        std::format_string<Args...> fmt;
        std::source_location loc;

        template <typename S>
            requires std::convertible_to<const S&, std::string_view>
        consteval FormatWithLocation(const S& s,
                                     std::source_location l = std::source_location::current())
            : fmt(s), loc(l)
        {
        }
    };

    static constexpr std::string_view Basename(std::string_view path) noexcept
    {
        const std::size_t pos = path.find_last_of("/\\");
        return pos == std::string_view::npos ? path : path.substr(pos + 1U);
    }

    template <typename... Args>
    static void Error(std::string_view category,
                      FormatWithLocation<std::type_identity_t<Args>...> format, Args&&... args)
    {
        if (ShouldLog(Level::Error, category))
        {
            VError(category, format.loc, format.fmt.get(), std::make_format_args(args...));
        }
    }

    template <typename... Args>
    static void Warn(std::string_view category, std::format_string<Args...> format, Args&&... args)
    {
        Print(Level::Warn, category, format, std::forward<Args>(args)...);
    }

    template <typename... Args>
    static void Info(std::string_view category, std::format_string<Args...> format, Args&&... args)
    {
        Print(Level::Info, category, format, std::forward<Args>(args)...);
    }

    template <typename... Args>
    static void Debug(std::string_view category, std::format_string<Args...> format, Args&&... args)
    {
        Print(Level::Debug, category, format, std::forward<Args>(args)...);
    }

    template <typename... Args>
    static void Trace(std::string_view category, std::format_string<Args...> format, Args&&... args)
    {
        Print(Level::Trace, category, format, std::forward<Args>(args)...);
    }
};

} // namespace core
