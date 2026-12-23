#include "base/log.h"

#include "base/fs.h"
#include "base/math.h"
#include "base/os.h"
#include "base/raii.h"
#include "base/strings.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <format>
#include <iterator>
#ifdef CORE_ENABLE_SPDLOG
  #include <memory>
#endif
#include <mutex>
#include <optional>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef CORE_ENABLE_SPDLOG
  #ifndef SPDLOG_NO_EXCEPTIONS
    #define SPDLOG_NO_EXCEPTIONS
  #endif
  #include <spdlog/common.h>
  #include <spdlog/logger.h>
  #include <spdlog/sinks/basic_file_sink.h>
  #include <spdlog/sinks/stdout_color_sinks.h>
#endif

namespace core
{
namespace
{
constexpr std::array<std::string_view, 5> kNames = {"error", "warn", "info", "debug", "trace"};
#ifndef CORE_ENABLE_SPDLOG
constexpr std::array<std::string_view, 5> kColors = {"\x1b[31m", "\x1b[33m", "", "\x1b[90m",
                                                     "\x1b[90m"};
constexpr std::string_view kReset = "\x1b[0m";
#endif
constexpr int kMillisecondsPerSecond = 1000;
constexpr std::size_t kTailRingBytes = std::size_t{64U} * 1024U;
constexpr std::size_t kConsoleRingCapacity = 512U;
constexpr std::size_t kQueueCapacity = 256U;
constexpr std::size_t kQueueMask = kQueueCapacity - 1U;
constexpr std::size_t kMaxCategoryBytes = 24U;
constexpr std::size_t kMaxMessageBytes = 512U;
constexpr std::size_t kMaxChannelOverrides = 64U;
constexpr int kInheritGlobalLevel = -2;

std::array<char, kTailRingBytes> s_tail_ring{};
std::atomic<std::size_t> s_tail_written{0};

struct ChannelOverride
{
    std::array<char, kMaxCategoryBytes> name{};
    std::uint8_t len = 0U;
    std::atomic<int> level{kInheritGlobalLevel};
};

struct ChannelFilterState
{
    std::mutex lock;
    std::array<ChannelOverride, kMaxChannelOverrides> entries{};
    std::atomic<std::size_t> count{0U};
    std::atomic<bool> has_active{false};
};

ChannelFilterState s_channels;

void AppendTailLine(std::string_view line) noexcept
{
    std::size_t pos = s_tail_written.load(std::memory_order_relaxed);
    for (const char ch : line)
    {
        s_tail_ring[pos % kTailRingBytes] = ch;
        ++pos;
    }
    s_tail_ring[pos % kTailRingBytes] = '\n';
    ++pos;
    s_tail_written.store(pos, std::memory_order_release);
}

struct LogSlot
{
    std::atomic<std::size_t> seq{0U};
    std::int64_t epoch_ms = 0;
    LogLevel level = LogLevel::Info;
    std::uint16_t cat_len = 0U;
    std::uint16_t msg_len = 0U;
    std::array<char, kMaxCategoryBytes> category{};
    std::array<char, kMaxMessageBytes> message{};
};

bool ColorWanted()
{
    if (!IsStderrTty())
    {
        return false;
    }
    const char* no_color = core::GetEnv("NO_COLOR");
    return no_color == nullptr || *no_color == '\0';
}

std::int64_t NowEpochMs() noexcept
{
    const auto now = std::chrono::system_clock::now();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
}

std::string FormatStamp(std::int64_t epoch_ms)
{
    const auto seconds = static_cast<std::time_t>(epoch_ms / kMillisecondsPerSecond);
    const int millis = static_cast<int>(epoch_ms % kMillisecondsPerSecond);
    std::tm local{};
    if (!LocalTimePlatform(seconds, local))
    {
        return "00:00:00.000";
    }
    return std::format("{:02}:{:02}:{:02}.{:03}", local.tm_hour, local.tm_min, local.tm_sec,
                       millis < 0 ? 0 : millis);
}

std::string FormatLine(std::int64_t epoch_ms, LogLevel level, std::string_view category,
                       std::string_view message)
{
    const auto idx = static_cast<std::size_t>(std::max(0, static_cast<int>(level)));
    std::string name(kNames[std::min(idx, kNames.size() - 1U)]);
    for (char& c : name)
    {
        c = static_cast<char>(c - ('a' - 'A'));
    }
    return std::format("{}  {:<5} {:<7} {}", FormatStamp(epoch_ms), name, category, message);
}

std::filesystem::path PreviousLogPath(const std::filesystem::path& file)
{
    std::filesystem::path previous = file;
    previous.replace_extension(".previous" + file.extension().string());
    return previous;
}

void FillSlot(LogSlot& slot, LogLevel level, std::string_view category,
              std::string_view message) noexcept
{
    slot.epoch_ms = NowEpochMs();
    slot.level = level;
    const std::size_t c_len = std::min(category.size(), kMaxCategoryBytes);
    const std::size_t m_len = std::min(message.size(), kMaxMessageBytes);
    slot.cat_len = static_cast<std::uint16_t>(c_len);
    slot.msg_len = static_cast<std::uint16_t>(m_len);
    if (c_len > 0U)
    {
        std::memcpy(slot.category.data(), category.data(), c_len);
    }
    if (m_len > 0U)
    {
        std::memcpy(slot.message.data(), message.data(), m_len);
    }
}

#ifdef CORE_ENABLE_SPDLOG
spdlog::level::level_enum ToSpdlogLevel(LogLevel level) noexcept
{
    switch (level)
    {
    case LogLevel::Off:
        return spdlog::level::off;
    case LogLevel::Error:
        return spdlog::level::err;
    case LogLevel::Warn:
        return spdlog::level::warn;
    case LogLevel::Info:
        return spdlog::level::info;
    case LogLevel::Debug:
        return spdlog::level::debug;
    case LogLevel::Trace:
        return spdlog::level::trace;
    }
    return spdlog::level::info;
}

std::shared_ptr<spdlog::logger> MakeStderrLogger()
{
    const auto mode = ColorWanted() ? spdlog::color_mode::always : spdlog::color_mode::never;
    auto sink = std::make_shared<spdlog::sinks::stderr_color_sink_mt>(mode);
    sink->set_pattern("%^%v%$");
    auto logger = std::make_shared<spdlog::logger>("bof3_stderr", std::move(sink));
    logger->set_level(spdlog::level::trace);
    logger->flush_on(spdlog::level::err);
    return logger;
}

std::shared_ptr<spdlog::logger> MakeFileLogger(const std::filesystem::path& file)
{
    // Verify writability first since we build with -fno-exceptions (SPDLOG_NO_EXCEPTIONS).
    UniqueFile probe = OpenFile(file, "w");
    if (!probe)
    {
        return nullptr;
    }
    probe.reset();
    auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(file.string(), true);
    sink->set_pattern("%v");
    auto logger = std::make_shared<spdlog::logger>("bof3_file", std::move(sink));
    logger->set_level(spdlog::level::trace);
    logger->flush_on(spdlog::level::err);
    return logger;
}
#endif

struct Sink
{
    std::array<LogSlot, kQueueCapacity> slots{};
    std::atomic<std::size_t> write_head{0U};
    std::atomic<std::size_t> read_tail{0U};
    std::atomic<std::uint64_t> dropped{0U};
    std::atomic<std::uint32_t> wake_epoch{0U};
    std::mutex flush_lock;
    std::atomic<std::uint32_t> flush_req{0U};
    std::atomic<std::uint32_t> flush_ack{0U};
    std::atomic<bool> stopping{false};
    std::atomic<LogLevel> level{LogLevel::Info};
    std::atomic<bool> to_stderr{true};
    std::mutex ring_lock;
    std::array<LogEntry, kConsoleRingCapacity> console_ring{};
    std::size_t console_head = 0U;
    std::size_t console_count = 0U;
    std::uint64_t console_next_seq = 1U;
    std::mutex file_lock;
#ifdef CORE_ENABLE_SPDLOG
    std::shared_ptr<spdlog::logger> stderr_logger = MakeStderrLogger();
    std::shared_ptr<spdlog::logger> file_logger;
#else
    UniqueFile file;
#endif
    std::filesystem::path path;
    std::size_t file_bytes = 0U;
    std::size_t max_file_bytes = Log::kDefaultMaxFileBytes;
    LogLevel last_level = LogLevel::Info;
    std::string last_category;
    std::string last_message;
    std::int64_t repeats = 0;
    std::thread writer;

    Sink();
    ~Sink();
    Sink(const Sink&) = delete;
    Sink& operator=(const Sink&) = delete;
    Sink(Sink&&) = delete;
    Sink& operator=(Sink&&) = delete;
};

void PushConsoleEntry(Sink& sink, std::int64_t epoch_ms, LogLevel level, std::string_view category,
                      std::string_view message)
{
    const std::scoped_lock guard(sink.ring_lock);
    LogEntry& dst = sink.console_ring[sink.console_head];
    dst.seq = sink.console_next_seq++;
    dst.epoch_ms = epoch_ms;
    dst.level = level;
    dst.category.assign(category);
    dst.message.assign(message);
    sink.console_head = (sink.console_head + 1U) % kConsoleRingCapacity;
    if (sink.console_count < kConsoleRingCapacity)
    {
        ++sink.console_count;
    }
}

void RotateFileLocked(Sink& sink)
{
#ifdef CORE_ENABLE_SPDLOG
    if (!sink.file_logger || sink.path.empty())
    {
        return;
    }
    sink.file_logger->flush();
    sink.file_logger.reset();
    std::error_code ec;
    std::filesystem::rename(sink.path, PreviousLogPath(sink.path), ec);
    sink.file_logger = MakeFileLogger(sink.path);
    sink.file_bytes = 0U;
#else
    if (!sink.file || sink.path.empty())
    {
        return;
    }
    (void)std::fflush(sink.file.get());
    sink.file.reset();
    std::error_code ec;
    std::filesystem::rename(sink.path, PreviousLogPath(sink.path), ec);
    sink.file = OpenFile(sink.path, "w");
    sink.file_bytes = 0U;
#endif
}

void WriteFileLineLocked(Sink& sink, LogLevel level, std::string_view line)
{
#ifdef CORE_ENABLE_SPDLOG
    if (!sink.file_logger)
    {
        return;
    }
    sink.file_logger->log(ToSpdlogLevel(level), "{}", line);
    sink.file_bytes += line.size() + 1U;
    if (sink.max_file_bytes > 0U && sink.file_bytes >= sink.max_file_bytes)
    {
        RotateFileLocked(sink);
    }
#else
    if (!sink.file)
    {
        return;
    }
    (void)std::fwrite(line.data(), 1U, line.size(), sink.file.get());
    (void)std::fputc('\n', sink.file.get());
    sink.file_bytes += line.size() + 1U;
    if (level == LogLevel::Error)
    {
        (void)std::fflush(sink.file.get());
    }
    if (sink.max_file_bytes > 0U && sink.file_bytes >= sink.max_file_bytes)
    {
        RotateFileLocked(sink);
    }
#endif
}

void WriteFormattedLine(Sink& sink, std::int64_t epoch_ms, LogLevel level,
                        std::string_view category, std::string_view message, std::string_view line)
{
    AppendTailLine(line);
    PushConsoleEntry(sink, epoch_ms, level, category, message);
    {
        const std::scoped_lock guard(sink.file_lock);
        WriteFileLineLocked(sink, level, line);
    }
    if (sink.to_stderr.load(std::memory_order_relaxed))
    {
#ifdef CORE_ENABLE_SPDLOG
        if (sink.stderr_logger)
        {
            sink.stderr_logger->log(ToSpdlogLevel(level), "{}", line);
        }
#else
        static const bool s_color = ColorWanted();
        const auto lvl_idx = static_cast<std::size_t>(std::max(0, static_cast<int>(level)));
        const std::string_view tint =
            s_color ? kColors[std::min(lvl_idx, kColors.size() - 1U)] : "";
        const std::string_view reset = s_color && !tint.empty() ? kReset : "";
        (void)std::fprintf(stderr, "%.*s%.*s%.*s\n", static_cast<int>(tint.size()), tint.data(),
                           static_cast<int>(line.size()), line.data(),
                           static_cast<int>(reset.size()), reset.data());
        if (level == LogLevel::Error)
        {
            (void)std::fflush(stderr);
        }
#endif
    }
}

void EmitRepeats(Sink& sink)
{
    if (sink.repeats > 0)
    {
        const std::int64_t now = NowEpochMs();
        const std::string msg = std::format("last message repeated {} times", sink.repeats);
        const std::string line = FormatLine(now, sink.last_level, sink.last_category, msg);
        WriteFormattedLine(sink, now, sink.last_level, sink.last_category, msg, line);
        sink.repeats = 0;
    }
}

void EmitDropped(Sink& sink)
{
    const std::uint64_t lost = sink.dropped.exchange(0U, std::memory_order_relaxed);
    if (lost > 0U)
    {
        EmitRepeats(sink);
        const std::int64_t now = NowEpochMs();
        const std::string msg = std::format("dropped {} log messages", lost);
        const std::string line = FormatLine(now, LogLevel::Warn, "log", msg);
        WriteFormattedLine(sink, now, LogLevel::Warn, "log", msg, line);
    }
}

void ProcessEntry(Sink& sink, const LogSlot& slot)
{
    const std::string_view category(slot.category.data(), slot.cat_len);
    const std::string_view message(slot.message.data(), slot.msg_len);
    if (sink.last_level == slot.level && sink.last_category == category &&
        sink.last_message == message)
    {
        ++sink.repeats;
        return;
    }
    EmitRepeats(sink);
    sink.last_level = slot.level;
    sink.last_category.assign(category);
    sink.last_message.assign(message);
    WriteFormattedLine(sink, slot.epoch_ms, slot.level, category, message,
                       FormatLine(slot.epoch_ms, slot.level, category, message));
}

bool DrainOne(Sink& sink)
{
    const std::size_t tail = sink.read_tail.load(std::memory_order_relaxed);
    LogSlot& slot = sink.slots[tail & kQueueMask];
    if (slot.seq.load(std::memory_order_acquire) != tail + 1U)
    {
        return false;
    }
    ProcessEntry(sink, slot);
    slot.seq.store(tail + kQueueCapacity, std::memory_order_release);
    sink.read_tail.store(tail + 1U, std::memory_order_release);
    return true;
}

void FlushOutputs(Sink& sink)
{
    EmitDropped(sink);
    EmitRepeats(sink);
    {
        const std::scoped_lock guard(sink.file_lock);
#ifdef CORE_ENABLE_SPDLOG
        if (sink.file_logger)
        {
            sink.file_logger->flush();
        }
#else
        if (sink.file)
        {
            (void)std::fflush(sink.file.get());
        }
#endif
    }
    if (sink.to_stderr.load(std::memory_order_relaxed))
    {
#ifdef CORE_ENABLE_SPDLOG
        if (sink.stderr_logger)
        {
            sink.stderr_logger->flush();
        }
#else
        (void)std::fflush(stderr);
#endif
    }
}

void WriterLoop(Sink& sink)
{
    for (;;)
    {
        const std::uint32_t seen_wake = sink.wake_epoch.load(std::memory_order_acquire);
        // Only acknowledge requests observed before draining their queued messages.
        const std::uint32_t req = sink.flush_req.load(std::memory_order_acquire);
        while (DrainOne(sink))
        {
        }
        EmitDropped(sink);
        if (req != sink.flush_ack.load(std::memory_order_relaxed))
        {
            FlushOutputs(sink);
            sink.flush_ack.store(req, std::memory_order_release);
            sink.flush_ack.notify_all();
        }
        if (sink.stopping.load(std::memory_order_acquire) && !DrainOne(sink))
        {
            FlushOutputs(sink);
            return;
        }
        sink.wake_epoch.wait(seen_wake, std::memory_order_acquire);
    }
}

std::atomic<Sink*> s_active_sink{nullptr};

Sink::Sink()
{
    for (std::size_t i = 0U; i < kQueueCapacity; ++i)
    {
        slots[i].seq.store(i, std::memory_order_relaxed);
    }
    // libstdc++ can allocate a static waiter table on the first notification.
    // Initialize it before this sink finishes construction so shutdown can wake the writer.
    wake_epoch.notify_one();
    s_active_sink.store(this, std::memory_order_release);
    writer = std::thread([this]() { WriterLoop(*this); });
}

Sink::~Sink()
{
    s_active_sink.store(nullptr, std::memory_order_release);
    stopping.store(true, std::memory_order_release);
    wake_epoch.fetch_add(1U, std::memory_order_release);
    wake_epoch.notify_one();
    if (writer.joinable())
    {
        writer.join();
    }
}

std::size_t AppendSpanUnsafe(std::span<char> out, std::size_t written,
                             std::string_view text) noexcept
{
    if (written >= out.size() || text.empty())
    {
        return written;
    }
    const std::size_t n = std::min(text.size(), out.size() - written);
    std::memcpy(out.data() + written, text.data(), n);
    return written + n;
}

Sink& Instance()
{
    static Sink s_sink;
    return s_sink;
}

void RequestFlush(Sink& sink)
{
    // One outstanding request keeps the writer from skipping a caller's acknowledgement.
    const std::scoped_lock guard(sink.flush_lock);
    const std::uint32_t target = sink.flush_req.fetch_add(1U, std::memory_order_release) + 1U;
    sink.wake_epoch.fetch_add(1U, std::memory_order_release);
    sink.wake_epoch.notify_one();
    std::uint32_t ack = sink.flush_ack.load(std::memory_order_acquire);
    while (ack != target)
    {
        sink.flush_ack.wait(ack, std::memory_order_acquire);
        ack = sink.flush_ack.load(std::memory_order_acquire);
    }
}

void RefreshChannelOverrideFlagLocked()
{
    const std::size_t n = s_channels.count.load(std::memory_order_relaxed);
    bool any = false;
    for (std::size_t i = 0U; i < n; ++i)
    {
        if (s_channels.entries[i].level.load(std::memory_order_relaxed) != kInheritGlobalLevel)
        {
            any = true;
            break;
        }
    }
    s_channels.has_active.store(any, std::memory_order_release);
}

int FindChannelLocked(std::string_view channel)
{
    const std::size_t n = s_channels.count.load(std::memory_order_relaxed);
    for (std::size_t i = 0U; i < n; ++i)
    {
        const ChannelOverride& e = s_channels.entries[i];
        if (std::string_view(e.name.data(), e.len) == channel)
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool SetLogError(std::string* error_out, std::string message)
{
    if (error_out != nullptr)
    {
        *error_out = std::move(message);
    }
    return false;
}

bool ApplySingleChannelToken(std::string_view token, std::string* error_out)
{
    if (token.empty())
    {
        return true;
    }
    std::string_view ch = token;
    LogLevel lvl = LogLevel::Debug;
    if (token.starts_with('-'))
    {
        ch = TrimAscii(token.substr(1U));
        lvl = LogLevel::Off;
    }
    else if (const std::size_t sep = token.find_first_of("=:"); sep != std::string_view::npos)
    {
        ch = TrimAscii(token.substr(0U, sep));
        const std::string rhs = LowerAscii(TrimAscii(token.substr(sep + 1U)));
        if (rhs == "default" || rhs == "reset")
        {
            Log::ClearChannelLevel(ch);
            return true;
        }
        const auto parsed = Log::ParseChannelLevel(rhs);
        if (!parsed)
        {
            return SetLogError(error_out, std::format("unknown log level \"{}\"", rhs));
        }
        lvl = *parsed;
    }
    if (ch.empty())
    {
        return SetLogError(error_out, "empty log channel name");
    }
    Log::SetChannelLevel(ch, lvl);
    return true;
}

} // namespace

std::optional<Log::Level> Log::ParseLevel(std::string_view name)
{
    const std::string lower = LowerAscii(TrimAscii(name));
    for (std::size_t i = 0U; i < kNames.size(); ++i)
    {
        if (lower == kNames[i])
        {
            return static_cast<Level>(i);
        }
    }
    return std::nullopt;
}

std::optional<Log::Level> Log::ParseChannelLevel(std::string_view name)
{
    const std::string lower = LowerAscii(TrimAscii(name));
    if (lower == "off" || lower == "none")
    {
        return Level::Off;
    }
    return ParseLevel(lower);
}

Log::Level Log::Shift(Level level, int steps)
{
    const int min_lvl = static_cast<int>(Level::Error);
    const int max_lvl = static_cast<int>(Level::Trace);
    const int base = core::Clamp(static_cast<int>(level), min_lvl, max_lvl);
    return static_cast<Level>(core::Clamp(base + steps, min_lvl, max_lvl));
}

void Log::SetLevel(Level level)
{
    Instance().level.store(level, std::memory_order_relaxed);
}

Log::Level Log::GetLevel()
{
    return Instance().level.load(std::memory_order_relaxed);
}

void Log::SetChannelLevel(std::string_view channel, Level level)
{
    if (channel.empty() || channel.size() > kMaxCategoryBytes)
    {
        return;
    }
    const std::string lower = LowerAscii(channel);
    const std::scoped_lock guard(s_channels.lock);
    const int idx = FindChannelLocked(lower);
    if (idx >= 0)
    {
        s_channels.entries[static_cast<std::size_t>(idx)].level.store(static_cast<int>(level),
                                                                      std::memory_order_relaxed);
    }
    else
    {
        const std::size_t count = s_channels.count.load(std::memory_order_relaxed);
        if (count >= kMaxChannelOverrides)
        {
            return;
        }
        ChannelOverride& slot = s_channels.entries[count];
        std::memcpy(slot.name.data(), lower.data(), lower.size());
        slot.len = static_cast<std::uint8_t>(lower.size());
        slot.level.store(static_cast<int>(level), std::memory_order_relaxed);
        s_channels.count.store(count + 1U, std::memory_order_release);
    }
    s_channels.has_active.store(true, std::memory_order_release);
}

void Log::ClearChannelLevel(std::string_view channel)
{
    const std::string lower = LowerAscii(channel);
    const std::scoped_lock guard(s_channels.lock);
    const int idx = FindChannelLocked(lower);
    if (idx >= 0)
    {
        s_channels.entries[static_cast<std::size_t>(idx)].level.store(kInheritGlobalLevel,
                                                                      std::memory_order_relaxed);
        RefreshChannelOverrideFlagLocked();
    }
}

void Log::ClearChannelLevels()
{
    const std::scoped_lock guard(s_channels.lock);
    const std::size_t n = s_channels.count.load(std::memory_order_relaxed);
    for (std::size_t i = 0U; i < n; ++i)
    {
        s_channels.entries[i].level.store(kInheritGlobalLevel, std::memory_order_relaxed);
    }
    s_channels.has_active.store(false, std::memory_order_release);
}

bool Log::ApplyChannelSpec(std::string_view spec, std::string* error_out)
{
    bool ok = true;
    for (const std::string_view chunk : SplitTrimmed(spec, ','))
    {
        for (const std::string_view token : SplitTrimmed(chunk, ';'))
        {
            if (!ApplySingleChannelToken(token, error_out))
            {
                ok = false;
            }
        }
    }
    return ok;
}

Log::Level Log::EffectiveChannelLevel(std::string_view channel) noexcept
{
    const Level global_level = GetLevel();
    if (!s_channels.has_active.load(std::memory_order_acquire) || channel.empty())
    {
        return global_level;
    }
    const std::size_t n = s_channels.count.load(std::memory_order_acquire);
    for (std::size_t i = 0U; i < n; ++i)
    {
        const ChannelOverride& e = s_channels.entries[i];
        if (EqualsIgnoreCaseAscii(std::string_view(e.name.data(), e.len), channel))
        {
            const int ov = e.level.load(std::memory_order_relaxed);
            if (ov != kInheritGlobalLevel)
            {
                return static_cast<Level>(ov);
            }
            break;
        }
    }
    return global_level;
}

bool Log::ShouldLog(Level level, std::string_view channel) noexcept
{
    if (level == Level::Off)
    {
        return false;
    }
    const Level eff = EffectiveChannelLevel(channel);
    return eff != Level::Off && static_cast<int>(level) <= static_cast<int>(eff);
}

void Log::SetStderr(bool on)
{
    Instance().to_stderr.store(on, std::memory_order_relaxed);
}

void Log::SetMaxFileBytes(std::size_t max_bytes)
{
    Sink& sink = Instance();
    RequestFlush(sink);
    const std::scoped_lock guard(sink.file_lock);
    sink.max_file_bytes = max_bytes;
}

bool Log::Open(const std::filesystem::path& file)
{
    Close();
    std::error_code ec;
    if (file.has_parent_path())
    {
        std::filesystem::create_directories(file.parent_path(), ec);
    }
    const std::filesystem::path previous = PreviousLogPath(file);
    if (std::filesystem::exists(file, ec))
    {
        std::filesystem::rename(file, previous, ec);
    }
#ifdef CORE_ENABLE_SPDLOG
    auto opened = MakeFileLogger(file);
    if (!opened)
    {
        Warn("log", "cannot write the log file \"{}\"; logging to the terminal only",
             file.string());
        return false;
    }
    Sink& sink = Instance();
    RequestFlush(sink);
    const std::scoped_lock guard(sink.file_lock);
    sink.file_logger = std::move(opened);
    sink.path = file;
    sink.file_bytes = 0U;
    return true;
#else
    UniqueFile opened = OpenFile(file, "w");
    if (!opened)
    {
        Warn("log", "cannot write the log file \"{}\"; logging to the terminal only",
             file.string());
        return false;
    }
    Sink& sink = Instance();
    RequestFlush(sink);
    const std::scoped_lock guard(sink.file_lock);
    sink.file = std::move(opened);
    sink.path = file;
    sink.file_bytes = 0U;
    return true;
#endif
}

std::filesystem::path Log::Path()
{
    Sink& sink = Instance();
    const std::scoped_lock guard(sink.file_lock);
#ifdef CORE_ENABLE_SPDLOG
    return sink.file_logger ? sink.path : std::filesystem::path{};
#else
    return sink.file ? sink.path : std::filesystem::path{};
#endif
}

void Log::Flush()
{
    RequestFlush(Instance());
}

void Log::Close()
{
    Sink& sink = Instance();
    RequestFlush(sink);
    const std::scoped_lock guard(sink.file_lock);
#ifdef CORE_ENABLE_SPDLOG
    if (sink.file_logger)
    {
        sink.file_logger->flush();
        sink.file_logger.reset();
    }
#else
    if (sink.file)
    {
        (void)std::fflush(sink.file.get());
        sink.file.reset();
    }
#endif
    sink.file_bytes = 0U;
}

std::size_t Log::CopyTailUnsafe(std::span<char> out) noexcept
{
    const std::size_t total = s_tail_written.load(std::memory_order_acquire);
    const std::size_t available = std::min(total, kTailRingBytes);
    std::size_t count = std::min(available, out.size());
    if (count > 0U)
    {
        const std::size_t start = (total - count) % kTailRingBytes;
        const std::size_t first = std::min(count, kTailRingBytes - start);
        std::memcpy(out.data(), s_tail_ring.data() + start, first);
        if (count > first)
        {
            std::memcpy(out.data() + first, s_tail_ring.data(), count - first);
        }
    }
    const Sink* sink = s_active_sink.load(std::memory_order_acquire);
    if (sink == nullptr)
    {
        return count;
    }
    std::size_t idx = sink->read_tail.load(std::memory_order_acquire);
    for (std::size_t step = 0U; step < kQueueCapacity && count < out.size(); ++step, ++idx)
    {
        const LogSlot& slot = sink->slots[idx & kQueueMask];
        if (slot.seq.load(std::memory_order_acquire) != idx + 1U)
        {
            break;
        }
        const std::size_t c_len =
            std::min(static_cast<std::size_t>(slot.cat_len), kMaxCategoryBytes);
        const std::size_t m_len =
            std::min(static_cast<std::size_t>(slot.msg_len), kMaxMessageBytes);
        count = AppendSpanUnsafe(out, count, std::string_view(slot.category.data(), c_len));
        count = AppendSpanUnsafe(out, count, " ");
        count = AppendSpanUnsafe(out, count, std::string_view(slot.message.data(), m_len));
        count = AppendSpanUnsafe(out, count, "\n");
    }
    return count;
}

std::size_t Log::ReadRing(std::uint64_t since_seq, std::vector<LogEntry>& out,
                          std::size_t max_entries)
{
    Sink& sink = Instance();
    const std::scoped_lock guard(sink.ring_lock);
    if (sink.console_count == 0U)
    {
        return 0U;
    }
    const std::size_t start =
        (sink.console_head + kConsoleRingCapacity - sink.console_count) % kConsoleRingCapacity;
    std::size_t added = 0U;
    for (std::size_t i = 0U; i < sink.console_count; ++i)
    {
        const LogEntry& e = sink.console_ring[(start + i) % kConsoleRingCapacity];
        if (e.seq <= since_seq)
        {
            continue;
        }
        out.push_back(e);
        ++added;
        if (max_entries > 0U && added >= max_entries)
        {
            break;
        }
    }
    return added;
}

void Log::Write(Level level, std::string_view category, std::string_view message)
{
    if (!ShouldLog(level, category))
    {
        return;
    }
    Sink& sink = Instance();
    std::size_t pos = sink.write_head.load(std::memory_order_relaxed);
    for (;;)
    {
        LogSlot& slot = sink.slots[pos & kQueueMask];
        const std::size_t seq = slot.seq.load(std::memory_order_acquire);
        const auto diff = static_cast<std::ptrdiff_t>(seq) - static_cast<std::ptrdiff_t>(pos);
        if (diff == 0)
        {
            if (sink.write_head.compare_exchange_weak(pos, pos + 1U, std::memory_order_relaxed))
            {
                FillSlot(slot, level, category, message);
                slot.seq.store(pos + 1U, std::memory_order_release);
                sink.wake_epoch.fetch_add(1U, std::memory_order_release);
                sink.wake_epoch.notify_one();
                return;
            }
        }
        else if (diff < 0)
        {
            sink.dropped.fetch_add(1U, std::memory_order_relaxed);
            return;
        }
        else
        {
            pos = sink.write_head.load(std::memory_order_relaxed);
        }
    }
}

void Log::VWrite(Level level, std::string_view category, std::string_view format,
                 std::format_args args)
{
    Write(level, category, std::vformat(format, args));
}

void Log::VError(std::string_view category, std::source_location loc, std::string_view format,
                 std::format_args args)
{
    constexpr std::size_t kSourceLocationPadding = 64U;
    std::string message;
    message.reserve(format.size() + kSourceLocationPadding);
    std::format_to(std::back_inserter(message), "[{}:{}] ", Basename(loc.file_name()), loc.line());
    std::vformat_to(std::back_inserter(message), format, args);
    Write(Level::Error, category, message);
}

} // namespace core
