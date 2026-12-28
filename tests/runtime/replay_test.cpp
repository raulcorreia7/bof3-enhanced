#include "replay_test.h"

#include "compat/psx/bus/arena.h"
#include "compat/psx/bus/console.h"
#include "compat/psx/cdrom/cd.h"
#include "compat/psx/cdrom/disc.h"
#include "compat/psx/gpu/video.h"
#include "compat/psx/kernel/vsync.h"
#include "compat/psx/pad/pad_bits.h"
#include "compat/psx/psyq/libetc.h"
#include "compat/psx/spu/spu.h"
#include "compat/psx/state/snapshot.h"
#include "engine/core/clock.h"
#include "engine/core/math/hash.h"
#include "engine/runtime/machine.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/overlay_registry.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <thread>
#include <vector>

namespace runtime::test
{
namespace
{
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr std::size_t kTicks = 360;
constexpr std::size_t kPress = 240;
using Recording = std::array<runtime::Pads, kTicks>;

constexpr Recording RecordInput()
{
    constexpr std::size_t kHold = 12;
    Recording recording{};
    for (std::size_t i = kPress; i < kPress + kHold; ++i)
    {
        recording[i].port1 = psx::detail::kStart;
    }
    return recording;
}

enum class Schedule : std::uint8_t
{
    Fixed,
    Uncapped,
    Stepped,
    Jittered,
};

struct Pacer
{
    Schedule schedule;
    core::clock::FrameClock clock;
    Clock::time_point deadline = Clock::now();
    std::size_t polls = 0;

    std::uint32_t Next()
    {
        constexpr std::array kJitter{3ms, 42ms, 1ms, 21ms};
        if (schedule == Schedule::Uncapped)
        {
            return 1;
        }
        if (schedule == Schedule::Stepped)
        {
            clock.RequestSingleStep();
            return clock.Advance(0).vblanks;
        }
        const auto dt = schedule == Schedule::Fixed
                            ? std::chrono::nanoseconds(clock.VBlankDurationNs())
                            : kJitter[polls++ % kJitter.size()];
        deadline += std::chrono::duration_cast<Clock::duration>(dt);
        std::this_thread::sleep_until(deadline);
        return clock.Advance(dt.count()).vblanks;
    }
};

constexpr std::array kDomains{"vsync", "pad",    "frame",         "presented", "rng",     "kernel",
                              "cd",    "images", "pending-image", "ram",       "spu-ram", "pcm"};

struct Observation
{
    std::array<std::uint64_t, kDomains.size()> values{};
    std::chrono::microseconds host_time{};
};

using Trace = std::vector<Observation>;

bool Observe(const runtime::Machine& machine, runtime::VBlankStep step, Observation& out)
{
    const auto& console = *psx::ActiveConsole();
    std::vector<std::uint8_t> ram;
    std::vector<std::uint8_t> cd;
    std::vector<std::uint8_t> kernel;
    if (!console.arenas.CaptureSnapshot(ram) || !console.cd.CaptureSnapshot(cd) ||
        !console.events.CaptureVSyncSnapshot(kernel))
    {
        return false;
    }
    const auto& images = machine.Images();
    out.values = {step.vsync,
                  PadRead(0),
                  static_cast<std::uint64_t>(step.frame),
                  step.presented,
                  console.events.RandSeed(),
                  core::hash::FastHash64(kernel),
                  core::hash::FastHash64(cd),
                  core::hash::FastHash64(images.SerializeImagesChunk()),
                  images.PendingTransferImage().value_or(runtime::OverlayRegistry::kNoExecImage),
                  core::hash::FastHash64(ram),
                  core::hash::FastHash64({console.spu.Ram(), psx::kSPURamSize}),
                  core::hash::Fnv1a64Le16(machine.Audio())};
    return true;
}

bool Replay(psx::IDiscSource& disc, const runtime::Game& game, psx::IVideo& video,
            Schedule schedule, const Recording& input, Trace& trace)
{
    auto machine = runtime::Machine::Create(disc, game, video);
    if (!machine)
    {
        return false;
    }
    machine->SetSkipLogo(true);
    psx::SetFastCdLoad(true);
    const auto standard =
        game.is_pal ? core::clock::VideoStandard::Pal : core::clock::VideoStandard::Ntsc;
    Pacer pace{schedule, core::clock::FrameClock(standard)};
    pace.clock.SetPaused(schedule == Schedule::Stepped);
    const auto start = pace.deadline;
    trace.clear();
    trace.reserve(input.size());
    while (trace.size() < input.size())
    {
        const auto count = pace.Next();
        for (std::uint32_t i = 0; i < count && trace.size() < input.size(); ++i)
        {
            const auto step = machine->RunVBlank(input[trace.size()]);
            auto& row = trace.emplace_back();
            row.host_time =
                std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start);
            if (!step.running || !Observe(*machine, step, row))
            {
                std::fprintf(stderr, "replay capture failed at tick %zu\n", trace.size());
                return false;
            }
        }
    }
    return true;
}

bool Matches(const Observation& expected, const Observation& actual)
{
    for (std::size_t j = 0; j < kDomains.size(); ++j)
    {
        if (expected.values[j] != actual.values[j])
        {
            std::fprintf(stderr,
                         "first difference tick=%" PRIu64 " subsystem=%s expected=%016" PRIx64
                         " actual=%016" PRIx64 " host_us=%lld/%lld\n",
                         expected.values.front(), kDomains[j], expected.values[j], actual.values[j],
                         static_cast<long long>(expected.host_time.count()),
                         static_cast<long long>(actual.host_time.count()));
            return false;
        }
    }
    return true;
}

struct Checkpoint
{
    std::size_t tick = 0;
    std::vector<std::uint8_t> bytes;
};

bool RunTick(Machine& machine, Observation& row)
{
    constexpr std::uint64_t kInputPeriod = 17;
    const auto buttons =
        machine.VSync() % kInputPeriod == 0 ? psx::detail::kCross : std::uint16_t{};
    const auto step = machine.RunVBlank({.port1 = buttons});
    return step.running && Observe(machine, step, row);
}

constexpr std::size_t kBootLimit = 1200;

bool SaveAt(Machine& machine, Trace& trace, bool reading, Checkpoint& saved)
{
    while (!machine.CanSnapshot() || psx::ActiveConsole()->cd.IsReading() != reading)
    {
        if (trace.size() == kBootLimit || !RunTick(machine, trace.emplace_back()))
        {
            return false;
        }
    }
    saved.tick = trace.size();
    std::fprintf(stderr, "checkpoint tick=%zu reading=%d\n", saved.tick, reading);
    return machine.VSync() == saved.tick && machine.Snapshot(saved.bytes) == psx::SnapshotError::Ok;
}

bool VerifyFuture(Machine& machine, const Checkpoint& saved, std::span<const Observation> trace)
{
    const auto error = machine.Restore(saved.bytes);
    if (error != psx::SnapshotError::Ok || machine.VSync() != saved.tick)
    {
        const auto reason = psx::SnapshotErrorString(error);
        std::fprintf(stderr, "cannot restore checkpoint at tick %zu (%.*s)\n", saved.tick,
                     static_cast<int>(reason.size()), reason.data());
        return false;
    }
    for (const auto& expected : trace.subspan(saved.tick))
    {
        Observation actual;
        if (!RunTick(machine, actual) || !Matches(expected, actual))
        {
            return false;
        }
    }
    return true;
}

} // namespace

bool CheckContinuation(psx::IDiscSource& disc, const runtime::Game& game, psx::IVideo& video)
{
    auto machine = Machine::Create(disc, game, video);
    Trace trace;
    Checkpoint idle;
    Checkpoint loading;
    if (!machine || !SaveAt(*machine, trace, false, idle) ||
        !SaveAt(*machine, trace, true, loading))
    {
        return false;
    }
    constexpr std::size_t kFuture = 120;
    while (trace.size() < loading.tick + kFuture || !machine->CanSnapshot())
    {
        if (trace.size() == kBootLimit || !RunTick(*machine, trace.emplace_back()))
        {
            return false;
        }
    }
    // A snapshot can resume only while its suspended callers still exist. Replay from
    // idle to a later sector in the same load before restoring the in-flight transfer.
    constexpr std::size_t kReadAhead = 12;
    const auto during = std::span(trace).first(loading.tick + kReadAhead);
    for (int pass = 0; pass < 2; ++pass)
    {
        if (!VerifyFuture(*machine, idle, trace) || !VerifyFuture(*machine, idle, during) ||
            !psx::ActiveConsole()->cd.IsReading() || !VerifyFuture(*machine, loading, trace))
        {
            return false;
        }
    }
    return true;
}

bool CheckSchedules(psx::IDiscSource& disc, const runtime::Game& game, psx::IVideo& video)
{
    constexpr auto kRecording = RecordInput();
    Trace expected;
    Trace actual;
    if (!Replay(disc, game, video, Schedule::Uncapped, kRecording, expected))
    {
        return false;
    }
    for (auto schedule :
         {Schedule::Uncapped, Schedule::Fixed, Schedule::Stepped, Schedule::Jittered})
    {
        const int repeats = schedule == Schedule::Uncapped ? 1 : 2;
        for (int pass = 0; pass < repeats; ++pass)
        {
            if (!Replay(disc, game, video, schedule, kRecording, actual) ||
                !std::ranges::equal(expected, actual, Matches))
            {
                std::fprintf(stderr, "replay failed schedule=%d pass=%d\n",
                             static_cast<int>(schedule), pass);
                return false;
            }
        }
    }
    return true;
}
} // namespace machine::test
