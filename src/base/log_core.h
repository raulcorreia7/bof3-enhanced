#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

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

} // namespace core
