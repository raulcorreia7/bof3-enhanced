#include "console/bus/console.h"

#include "console/bus/address_space.h"
#include "console/bus/arena.h"
#include "console/kernel/vsync.h"
#include "console/psyq/kernel.h"
#include "console/psyq/libetc.h"

#include "base/memory.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace psx
{
namespace
{
constexpr std::uint32_t kEventSlotMask = 0xFFFFU;

constexpr std::uint32_t kSystemClockHz = 33868800U;
constexpr std::uint32_t kSystemClockDiv8 = 8U;
constexpr std::uint32_t kDotClockHz = 6711647U;
constexpr std::uint32_t kHBlankNtscHz = 15734U;
constexpr std::uint32_t kHBlankPalHz = 15625U;
constexpr std::uint32_t kMinPeriodUs = 32U;
constexpr std::int32_t kMaxCatchupUs = 200000;
constexpr std::uint64_t kPalVBlankUs = 20000U;
constexpr std::uint64_t kNtscVBlankUsNum = 1001000U;
constexpr std::uint64_t kNtscVBlankUsDen = 60U;
constexpr std::uint32_t kScaleBase = 15625U;
constexpr std::uint32_t kScaleShift = 64U;
constexpr std::uint32_t kQ15Mul = 512U;
constexpr std::uint32_t kDefaultTarget = 0x10000U;

constexpr int kIrqVBlank = 0;
constexpr int kIrqDma = 3;
constexpr int kIrqRCnt0 = 4;
constexpr int kIrqRCnt2 = 6;

constexpr int kBaseHBlankLine = 0x20;
constexpr int kHBlankStep = 0x10;
constexpr int kMaxIdleHBlankLine = 0xC0;
// PSX-SPX GPU Video Timings: 3413 GPU cycles/HBlank (263 lines) NTSC, 3406 (314 lines) PAL.
constexpr std::uint64_t kNtscGPUCyclesPerHBlank = 3413ULL;
constexpr std::uint64_t kPalGPUCyclesPerHBlank = 3406ULL;
constexpr int kNtscMaxHBlankLine = 262;
constexpr int kPalMaxHBlankLine = 313;

bool IsDue(std::uint32_t deadline_us, std::uint32_t now_us)
{
    return static_cast<std::int32_t>(now_us - deadline_us) >= 0;
}

Console* s_active_console = nullptr;

Console& DefaultConsole()
{
    static Console s_default_console;
    return s_default_console;
}

} // namespace

EventKernel::EventKernel() noexcept
{
    SeedXoshiro(0U, m_xoshiro_state);
}

int EventKernel::MixOriginal(std::uint32_t seed) noexcept
{
    constexpr unsigned kRandShift = 16U;
    constexpr std::uint32_t kRandMask = 0x7FFFU;
    return static_cast<int>((seed >> kRandShift) & kRandMask);
}

void EventKernel::SeedXoshiro(std::uint32_t seed,
                              std::array<std::uint64_t, kXoshiroStateWords>& state) noexcept
{
    // Expand 32-bit seed via SplitMix64 (Vigna, recommended seeding for xoshiro256++).
    constexpr std::uint64_t kSplitMixGamma = 0x9E3779B97F4A7C15ULL;
    constexpr std::uint64_t kMulShiftA = 0xBF58476D1CE4E5B9ULL;
    constexpr std::uint64_t kMulShiftB = 0x94D049BB133111EBULL;
    constexpr unsigned kShiftA = 30U;
    constexpr unsigned kShiftB = 27U;
    constexpr unsigned kShiftFinal = 31U;
    std::uint64_t sm = seed;
    const auto next_sm = [&sm]() noexcept
    {
        std::uint64_t z = (sm += kSplitMixGamma);
        z = (z ^ (z >> kShiftA)) * kMulShiftA;
        z = (z ^ (z >> kShiftB)) * kMulShiftB;
        return z ^ (z >> kShiftFinal);
    };
    for (std::uint64_t& word : state)
    {
        word = next_sm();
    }
}

int EventKernel::NextXoshiro() noexcept
{
    // True stateful xoshiro256++ (2^256 - 1 period, advancing all 4 state words per draw).
    constexpr int kRotlOut = 23;
    constexpr int kRotlState = 45;
    constexpr unsigned kShiftState = 17U;
    constexpr unsigned kOutputShift = 49U;
    constexpr std::uint64_t kRandMask = 0x7FFFULL;
    auto& [s0, s1, s2, s3] = m_xoshiro_state;
    const std::uint64_t result = std::rotl(s0 + s3, kRotlOut) + s0;
    const std::uint64_t t = s1 << kShiftState;
    s2 ^= s0;
    s3 ^= s1;
    s1 ^= s2;
    s0 ^= s3;
    s2 ^= t;
    s3 = std::rotl(s3, kRotlState);
    return static_cast<int>((result >> kOutputShift) & kRandMask);
}

void EventKernel::SetRandSeed(std::uint32_t seed) noexcept
{
    m_rand_seed = seed;
    SeedXoshiro(seed, m_xoshiro_state);
}

void EventKernel::SetRngBackend(RngBackend backend) noexcept
{
    m_rng_backend = backend;
}

int EventKernel::NextRand() noexcept
{
    if (m_rng_backend == RngBackend::Modern)
    {
        return NextXoshiro();
    }
    constexpr std::uint32_t kRandMult = 1103515245U;
    constexpr std::uint32_t kRandInc = 12345U;
    m_rand_seed = (m_rand_seed * kRandMult) + kRandInc;
    return MixOriginal(m_rand_seed);
}

bool EventKernel::IsPal() const noexcept
{
    return m_video_mode != nullptr && m_video_mode() == MODE_PAL;
}

std::uint32_t EventKernel::NowUs() const
{
    const bool pal = m_video_mode != nullptr && m_video_mode() == MODE_PAL;
    return static_cast<std::uint32_t>(pal ? m_vsync_count * kPalVBlankUs
                                          : m_vsync_count * kNtscVBlankUsNum / kNtscVBlankUsDen);
}

void EventKernel::Reset()
{
    const VideoModeFn saved_video = m_video_mode;
    const RngBackend saved_rng = m_rng_backend;
    *this = EventKernel{};
    m_video_mode = saved_video;
    SetRngBackend(saved_rng);
}

void EventKernel::ResetVSyncState()
{
    m_vsync_count = 0;
    m_gpu_cycles_in_vblank = 0;
    m_pending_vblanks = 0;
    m_hblank_queries = 0;
    m_last_yield_mode = 0;
}

void EventKernel::ConsumeOneVBlank() noexcept
{
    ++m_vsync_count;
    m_gpu_cycles_in_vblank = 0;
    m_hblank_queries = 0;
    if (m_pending_vblanks > 0)
    {
        --m_pending_vblanks;
    }
}

void EventKernel::NoteGPUCycles(std::uint32_t cycles) noexcept
{
    m_gpu_cycles_in_vblank += cycles;
}

int EventKernel::SyntheticHBlank() noexcept
{
    const bool pal = m_video_mode != nullptr && m_video_mode() == MODE_PAL;
    const std::uint64_t per_line = pal ? kPalGPUCyclesPerHBlank : kNtscGPUCyclesPerHBlank;
    const int max_line = pal ? kPalMaxHBlankLine : kNtscMaxHBlankLine;
    const int poll_line =
        std::min(kBaseHBlankLine + (m_hblank_queries * kHBlankStep), kMaxIdleHBlankLine);
    ++m_hblank_queries;
    const std::uint64_t gpu_lines = std::min<std::uint64_t>(m_gpu_cycles_in_vblank / per_line,
                                                            static_cast<std::uint64_t>(max_line));
    return std::min(poll_line + static_cast<int>(gpu_lines), max_line);
}

void EventKernel::SetPadBuffers(char* buf_a, int len_a, char* buf_b, int len_b) noexcept
{
    m_pad_buffers = {buf_a, buf_b};
    m_pad_lens = {len_a, len_b};
}

EventKernel::EventSlot* EventKernel::EventAt(std::int32_t event)
{
    const auto slot = static_cast<std::size_t>(static_cast<std::uint32_t>(event) & kEventSlotMask);
    return slot < kEventCount ? &m_events[slot] : nullptr;
}

std::int32_t EventKernel::SetEventStatus(std::int32_t event, std::int32_t status)
{
    EventSlot* ev = EventAt(event);
    if (ev == nullptr)
    {
        return 0;
    }
    if (ev->status != EvStUNUSED)
    {
        ev->status = status;
    }
    return 1;
}

void EventKernel::DeliverNow(std::uint32_t desc, std::uint32_t spec)
{
    for (EventSlot& ev : m_events)
    {
        if (ev.status != EvStACTIVE || ev.desc != desc || ev.spec != spec)
        {
            continue;
        }
        if (ev.mode == EvMdNOINTR)
        {
            ev.status = EvStALREADY;
        }
        else if (ev.mode == EvMdINTR && ev.handler != nullptr)
        {
            ev.handler();
        }
    }
}

void EventKernel::DispatchDmaCallbacks()
{
    const unsigned completed = m_dma_pending;
    m_dma_pending = 0;
    for (std::size_t i = 0; i < kDmaChCount; ++i)
    {
        const CallbackFn cb = m_dma_callbacks[i];
        if (((completed & (1U << i)) != 0U) && cb != nullptr)
        {
            cb();
        }
    }
}

void EventKernel::ServiceLine(int line)
{
    if (line < 0 || line >= kIrqCount)
    {
        return;
    }
    m_irq_latched &= ~(1U << static_cast<unsigned>(line));
    if (line == kIrqVBlank)
    {
        DeliverNow(RCntCNT3, EvSpINT);
        DeliverNow(HwVBLANK, EvSpTRAP);
    }
    else if (line >= kIrqRCnt0 && line <= kIrqRCnt2)
    {
        DeliverNow(RCntCNT0 + static_cast<std::uint32_t>(line - kIrqRCnt0), EvSpINT);
    }
    else if (line == kIrqDma)
    {
        DispatchDmaCallbacks();
    }
    const auto idx = static_cast<std::size_t>(line);
    const CallbackFn cb =
        (line == kIrqVBlank && m_default_vsync_dispatch) ? m_vsync_callback : m_irq_callbacks[idx];
    if (cb != nullptr)
    {
        cb();
    }
}

void EventKernel::ServicePending()
{
    if (m_in_interrupt || m_in_critical_section)
    {
        return;
    }
    m_in_interrupt = true;
    for (;;)
    {
        if (const unsigned ready = m_irq_latched & m_irq_mask & kValidIrqMask; ready != 0U)
        {
            ServiceLine(std::countr_zero(ready));
        }
        else if (m_pending_len > 0U)
        {
            const PendingEvent ev = m_pending[0];
            --m_pending_len;
            std::move(m_pending.begin() + 1,
                      m_pending.begin() + static_cast<std::ptrdiff_t>(m_pending_len + 1U),
                      m_pending.begin());
            DeliverNow(ev.desc, ev.spec);
        }
        else
        {
            break;
        }
    }
    m_in_interrupt = false;
}

std::uint32_t EventKernel::CounterClock(std::size_t index, std::int32_t mode) const
{
    if ((mode & RCntMdSC) != 0)
    {
        return kSystemClockHz;
    }
    if (index == 0U)
    {
        return kDotClockHz;
    }
    if (index == 1U)
    {
        const bool pal = (m_video_mode != nullptr && m_video_mode() == MODE_PAL);
        return pal ? kHBlankPalHz : kHBlankNtscHz;
    }
    return kSystemClockHz / kSystemClockDiv8;
}

void EventKernel::ServiceSingleTimer(std::size_t idx, std::uint32_t now)
{
    RootCounter& c = m_counters[idx];
    if (c.period_us == 0U || !c.irq)
    {
        return;
    }
    const int line = kIrqRCnt0 + static_cast<int>(idx);
    const unsigned bit = 1U << static_cast<unsigned>(line);
    if (static_cast<std::int32_t>(now - c.next_us) > kMaxCatchupUs)
    {
        c.last_us = now;
        c.next_us = now + c.period_us;
        c.frac_acc = 0;
    }
    while (IsDue(c.next_us, now))
    {
        c.last_us = c.next_us;
        c.next_us += c.period_us;
        c.frac_acc += c.period_frac;
        if (c.frac_acc >= c.clock_hz)
        {
            c.frac_acc -= c.clock_hz;
            ++c.next_us;
        }
        if ((m_irq_mask & bit) != 0U)
        {
            ServiceLine(line);
        }
        else
        {
            m_irq_latched |= bit;
        }
    }
}

void EventKernel::ServiceTimers()
{
    if (!m_any_timer_active || m_in_interrupt || m_in_critical_section)
    {
        return;
    }
    const std::uint32_t now = NowUs();
    m_in_interrupt = true;
    for (std::size_t i = 0; i < kCounterCount; ++i)
    {
        ServiceSingleTimer(i, now);
    }
    m_in_interrupt = false;
    ServicePending();
}

void EventKernel::DmaComplete(int channel)
{
    if (channel < 0 || std::cmp_greater_equal(channel, kDmaChCount))
    {
        return;
    }
    if (m_dma_callbacks[static_cast<std::size_t>(channel)] != nullptr)
    {
        m_dma_pending |= 1U << static_cast<unsigned>(channel);
        m_irq_latched |= 1U << kIrqDma;
        ServicePending();
    }
}

void* EventKernel::DmaCallback(int channel, CallbackFn callback)
{
    if (channel < 0 || std::cmp_greater_equal(channel, kDmaChCount))
    {
        return nullptr;
    }
    const auto idx = static_cast<std::size_t>(channel);
    RegisterAllowedCallback(callback);
    const CallbackFn prev = m_dma_callbacks[idx];
    m_dma_callbacks[idx] = callback;
    if (callback == nullptr)
    {
        m_dma_pending &= ~(1U << static_cast<unsigned>(channel));
        if (m_dma_pending == 0U)
        {
            m_irq_latched &= ~(1U << kIrqDma);
        }
    }
    const bool any_dma =
        std::ranges::any_of(m_dma_callbacks, [](CallbackFn fn) { return fn != nullptr; });
    unsigned& mask = m_callbacks_running ? m_irq_mask : m_irq_saved_mask;
    if (any_dma || m_irq_callbacks[kIrqDma] != nullptr)
    {
        mask |= 1U << kIrqDma;
    }
    else
    {
        mask &= ~(1U << kIrqDma);
    }
    ServicePending();
    return reinterpret_cast<void*>(prev);
}

void EventKernel::Raise(std::uint32_t desc, std::uint32_t spec)
{
    if (m_pending_len < kPendingCap)
    {
        m_pending[m_pending_len++] = PendingEvent{.desc = desc, .spec = spec};
    }
    ServicePending();
}

void EventKernel::Poll()
{
    ServiceTimers();
}

void EventKernel::VBlank()
{
    ServiceTimers();
    m_irq_latched |= 1U << kIrqVBlank;
    ServicePending();
}

void EventKernel::ExitCriticalSection()
{
    if (!m_in_critical_section)
    {
        return;
    }
    m_in_critical_section = false;
    ServicePending();
}

std::int32_t EventKernel::OpenEvent(std::uint32_t desc, std::uint32_t spec, std::int32_t mode,
                                    EventHandlerFn func)
{
    for (std::size_t i = 0; i < kEventCount; ++i)
    {
        EventSlot& ev = m_events[i];
        if (ev.status == EvStUNUSED)
        {
            ev.desc = desc;
            ev.spec = spec;
            ev.mode = mode;
            RegisterAllowedEventHandler(func);
            ev.handler = func;
            ev.status = EvStWAIT;
            return static_cast<std::int32_t>(DescEv | static_cast<std::uint32_t>(i));
        }
    }
    return -1;
}

std::int32_t EventKernel::CloseEvent(std::int32_t event)
{
    EventSlot* ev = EventAt(event);
    if (ev == nullptr)
    {
        return 0;
    }
    ev->status = EvStUNUSED;
    return 1;
}

std::int32_t EventKernel::EnableEvent(std::int32_t event)
{
    return SetEventStatus(event, EvStACTIVE);
}

std::int32_t EventKernel::DisableEvent(std::int32_t event)
{
    return SetEventStatus(event, EvStWAIT);
}

std::int32_t EventKernel::TestEvent(std::int32_t event)
{
    EventSlot* ev = EventAt(event);
    if (ev == nullptr)
    {
        return 0;
    }
    if (ev->status == EvStALREADY)
    {
        ev->status = EvStACTIVE;
        return 1;
    }
    ServiceTimers();
    if (ev->status == EvStALREADY)
    {
        ev->status = EvStACTIVE;
        return 1;
    }
    return 0;
}

std::int32_t EventKernel::WaitEvent(std::int32_t event)
{
    EventSlot* ev = EventAt(event);
    if (ev == nullptr)
    {
        return 0;
    }
    if (ev->status == EvStALREADY)
    {
        ev->status = EvStACTIVE;
        return 1;
    }
    if (ev->status != EvStACTIVE)
    {
        return 0;
    }
    const bool was_crit = m_in_critical_section;
    if (was_crit)
    {
        ExitCriticalSection();
    }
    ServiceTimers();
    const std::int32_t ret = (ev->status == EvStALREADY) ? (ev->status = EvStACTIVE, 1) : 0;
    if (was_crit)
    {
        EnterCriticalSection();
    }
    return ret;
}

void EventKernel::DeliverEvent(std::uint32_t ev1, std::uint32_t ev2)
{
    DeliverNow(ev1, ev2);
}

std::int32_t EventKernel::SetRCnt(std::int32_t spec, std::uint16_t target, std::int32_t mode)
{
    const auto idx = static_cast<std::size_t>(static_cast<unsigned>(spec) & kEventSlotMask);
    if (idx >= kCounterCount)
    {
        return 0;
    }
    RootCounter& c = m_counters[idx];
    const std::uint32_t clock = CounterClock(idx, mode);
    const std::uint32_t effective_target = target != 0U ? target : kDefaultTarget;
    const std::uint32_t scaled = effective_target * kScaleBase;
    const std::uint32_t rem = (scaled % clock) * kScaleShift;
    c.clock_hz = clock;
    c.target = effective_target;
    c.period_us = ((scaled / clock) * kScaleShift) + (rem / clock);
    c.period_frac = rem % clock;
    if (c.period_us < kMinPeriodUs)
    {
        c.period_us = kMinPeriodUs;
        c.period_frac = 0;
    }
    c.ticks_per_us_q15 =
        ((clock / kScaleBase) * kQ15Mul) + (((clock % kScaleBase) * kQ15Mul) / kScaleBase);
    c.irq = (mode & RCntMdINTR) != 0;
    const std::uint32_t now_us = NowUs();
    c.last_us = now_us;
    c.next_us = now_us + c.period_us;
    c.frac_acc = 0;
    m_any_timer_active = true;
    return 1;
}

std::int32_t EventKernel::ResetRCnt(std::int32_t spec)
{
    const auto idx = static_cast<std::size_t>(static_cast<unsigned>(spec) & kEventSlotMask);
    if (idx >= kCounterCount)
    {
        return 0;
    }
    RootCounter& c = m_counters[idx];
    const std::uint32_t now_us = NowUs();
    c.last_us = now_us;
    c.next_us = now_us + c.period_us;
    c.frac_acc = 0;
    return 1;
}

std::intptr_t EventKernel::VSyncCallback(CallbackFn f)
{
    RegisterAllowedCallback(f);
    return reinterpret_cast<std::intptr_t>(std::exchange(m_vsync_callback, f));
}

void* EventKernel::InterruptCallback(int irq, CallbackFn cb)
{
    if (irq < 0 || irq >= kIrqCount)
    {
        return nullptr;
    }
    RegisterAllowedCallback(cb);
    const auto idx = static_cast<std::size_t>(irq);
    const CallbackFn prev = std::exchange(m_irq_callbacks[idx], cb);
    if (irq == kIrqVBlank)
    {
        m_default_vsync_dispatch = false;
    }
    const unsigned bit = 1U << static_cast<unsigned>(irq);
    m_irq_mask = cb != nullptr ? (m_irq_mask | bit) : (m_irq_mask & ~bit);
    ServicePending();
    return reinterpret_cast<void*>(prev);
}

int EventKernel::ResetCallback()
{
    if (m_callbacks_running)
    {
        return 0;
    }
    m_irq_callbacks.fill(nullptr);
    m_vsync_callback = nullptr;
    m_dma_callbacks.fill(nullptr);
    m_dma_pending = 0;
    m_default_vsync_dispatch = true;
    m_irq_mask = 1U << kIrqVBlank;
    m_irq_latched = 0;
    m_callbacks_running = true;
    return 1;
}

int EventKernel::StopCallback()
{
    if (!m_callbacks_running)
    {
        return 0;
    }
    m_irq_saved_mask = m_irq_mask;
    m_irq_mask = 0;
    m_irq_latched = 0;
    m_dma_pending = 0;
    m_callbacks_running = false;
    return 1;
}

int EventKernel::RestartCallback()
{
    if (m_callbacks_running)
    {
        return 0;
    }
    m_irq_mask = m_irq_saved_mask;
    m_callbacks_running = true;
    ServicePending();
    return 1;
}

struct EventSlotSnapshotPod
{
    std::int32_t status = 0;
    std::uint32_t desc = 0;
    std::uint32_t spec = 0;
    std::int32_t mode = 0;
    std::uint32_t handler_guest = 0;
};

struct RootCounterSnapshotPod
{
    std::uint32_t last_us = 0;
    std::uint32_t next_us = 0;
    std::uint32_t period_us = 0;
    std::uint32_t period_frac = 0;
    std::uint32_t frac_acc = 0;
    std::uint32_t clock_hz = 0;
    std::uint32_t ticks_per_us_q15 = 0;
    std::uint32_t target = 0;
    std::uint32_t irq = 0;
};

struct PendingEventSnapshotPod
{
    std::uint32_t desc = 0;
    std::uint32_t spec = 0;
};

struct EventKernelSnapshotPod
{
    std::uint64_t count = 0;
    std::uint64_t gpu_cycles_in_vblank = 0;
    std::int32_t pending_vblanks = 0;
    std::int32_t hblank_queries = 0;
    std::int32_t last_yield_mode = 0;
    std::uint32_t pending_len = 0;
    std::uint32_t irq_mask = 1U;
    std::uint32_t irq_latched = 0;
    std::uint32_t irq_saved_mask = 0;
    std::uint32_t dma_pending = 0;
    std::uint32_t flags = 0;
    std::uint32_t vsync_callback = 0;
    std::uint32_t rand_seed = 0;
    std::array<EventSlotSnapshotPod, EventKernel::kEventCount> events{};
    std::array<RootCounterSnapshotPod, EventKernel::kCounterCount> counters{};
    std::array<PendingEventSnapshotPod, EventKernel::kPendingCap> pending{};
    std::array<std::uint32_t, EventKernel::kIrqCount> irq_callbacks{};
    std::array<std::uint32_t, EventKernel::kDmaChCount> dma_callbacks{};
};

struct EventKernelSnapshotV2Pod
{
    EventKernelSnapshotPod base{};
    std::array<std::uint64_t, EventKernel::kXoshiroStateWords> xoshiro_state{};
};

constexpr std::uint32_t kEventFlagDefaultVSync = 1U << 0U;
constexpr std::uint32_t kEventFlagCallbacksRunning = 1U << 1U;
constexpr std::uint32_t kEventFlagInCritical = 1U << 2U;
constexpr std::uint32_t kEventFlagInInterrupt = 1U << 3U;
constexpr std::uint32_t kEventFlagAnyTimerActive = 1U << 4U;
constexpr std::uint32_t kEventFlagPalVideoMode = 1U << 5U;
// Bit 6 is reserved; snapshots with it set are rejected.
constexpr std::uint32_t kEventFlagModernRng = 1U << 7U;
constexpr std::uint32_t kEventFlagsValidMask =
    kEventFlagDefaultVSync | kEventFlagCallbacksRunning | kEventFlagInCritical |
    kEventFlagInInterrupt | kEventFlagAnyTimerActive | kEventFlagPalVideoMode | kEventFlagModernRng;

namespace
{
CallbackAllowlist<EventKernel::CallbackFn>& EventCallbacks() noexcept
{
    static CallbackAllowlist<EventKernel::CallbackFn> s_callbacks;
    return s_callbacks;
}

CallbackAllowlist<EventKernel::EventHandlerFn>& EventHandlers() noexcept
{
    static CallbackAllowlist<EventKernel::EventHandlerFn> s_handlers;
    return s_handlers;
}

bool ValidEventKernelMasks(const EventKernelSnapshotPod& pod) noexcept
{
    return (pod.flags & ~kEventFlagsValidMask) == 0U &&
           pod.pending_len <= EventKernel::kPendingCap &&
           (pod.irq_mask & ~EventKernel::kValidIrqMask) == 0U &&
           (pod.irq_latched & ~EventKernel::kValidIrqMask) == 0U &&
           (pod.irq_saved_mask & ~EventKernel::kValidIrqMask) == 0U &&
           (pod.dma_pending & ~EventKernel::kValidDmaMask) == 0U;
}

bool ValidEventKernelCallbacks(const EventKernelSnapshotPod& pod) noexcept
{
    EventKernel::CallbackFn cb = nullptr;
    if (!EventCallbacks().Resolve(pod.vsync_callback, cb))
    {
        return false;
    }
    for (const EventSlotSnapshotPod& slot : pod.events)
    {
        EventKernel::EventHandlerFn handler = nullptr;
        if (!EventHandlers().Resolve(slot.handler_guest, handler))
        {
            return false;
        }
    }
    for (const std::uint32_t guest : pod.irq_callbacks)
    {
        if (!EventCallbacks().Resolve(guest, cb))
        {
            return false;
        }
    }
    for (const std::uint32_t guest : pod.dma_callbacks)
    {
        if (!EventCallbacks().Resolve(guest, cb))
        {
            return false;
        }
    }
    return true;
}
} // namespace

void EventKernel::RegisterAllowedCallback(CallbackFn fn) noexcept
{
    EventCallbacks().Register(fn);
}

void EventKernel::RegisterAllowedEventHandler(EventHandlerFn fn) noexcept
{
    EventHandlers().Register(fn);
}

bool EventKernel::ValidateVSyncSnapshot(std::span<const std::uint8_t> data,
                                        std::optional<std::uint64_t> expected) noexcept
{
    if (data.size() != sizeof(EventKernelSnapshotPod) &&
        data.size() != sizeof(EventKernelSnapshotV2Pod))
    {
        return false;
    }
    EventKernelSnapshotPod pod{};
    core::MemoryCopy(&pod, data.data(), sizeof(pod));
    return ValidEventKernelMasks(pod) && (!expected || pod.count == *expected) &&
           ValidEventKernelCallbacks(pod);
}

namespace
{
std::uint32_t RngBackendFlag(RngBackend backend) noexcept
{
    return backend == RngBackend::Modern ? kEventFlagModernRng : 0U;
}

RngBackend RngBackendFromFlags(std::uint32_t flags) noexcept
{
    return (flags & kEventFlagModernRng) != 0U ? RngBackend::Modern : RngBackend::Original;
}

template <typename FnPtr> std::uint32_t PackCallbackPtr(FnPtr fn) noexcept
{
    return PackableGuestAddress(
        reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(fn)));
}

template <typename FnPtr, std::size_t N>
void PackCallbackArray(const std::array<FnPtr, N>& src, std::array<std::uint32_t, N>& dst) noexcept
{
    for (std::size_t i = 0; i < N; ++i)
    {
        dst[i] = PackCallbackPtr(src[i]);
    }
}

template <std::size_t N>
void ResolveCallbackArray(const std::array<std::uint32_t, N>& src,
                          std::array<EventKernel::CallbackFn, N>& dst) noexcept
{
    for (std::size_t i = 0; i < N; ++i)
    {
        EventKernel::CallbackFn cb = nullptr;
        (void)EventCallbacks().Resolve(src[i], cb);
        dst[i] = cb;
    }
}
}

bool EventKernel::CaptureVSyncSnapshot(std::vector<std::uint8_t>& out) const
{
    EventKernelSnapshotPod pod{
        .count = m_vsync_count,
        .gpu_cycles_in_vblank = m_gpu_cycles_in_vblank,
        .pending_vblanks = static_cast<std::int32_t>(m_pending_vblanks),
        .hblank_queries = static_cast<std::int32_t>(m_hblank_queries),
        .last_yield_mode = static_cast<std::int32_t>(m_last_yield_mode),
        .pending_len = static_cast<std::uint32_t>(m_pending_len),
        .irq_mask = m_irq_mask,
        .irq_latched = m_irq_latched,
        .irq_saved_mask = m_irq_saved_mask,
        .dma_pending = m_dma_pending,
        .flags = (m_default_vsync_dispatch ? kEventFlagDefaultVSync : 0U) |
                 (m_callbacks_running ? kEventFlagCallbacksRunning : 0U) |
                 (m_in_critical_section ? kEventFlagInCritical : 0U) |
                 (m_in_interrupt ? kEventFlagInInterrupt : 0U) |
                 (m_any_timer_active ? kEventFlagAnyTimerActive : 0U) |
                 (IsPal() ? kEventFlagPalVideoMode : 0U) | RngBackendFlag(m_rng_backend),
        .vsync_callback = PackCallbackPtr(m_vsync_callback),
        .rand_seed = m_rand_seed,
    };
    for (std::size_t i = 0; i < kEventCount; ++i)
    {
        pod.events[i] = {m_events[i].status, m_events[i].desc, m_events[i].spec, m_events[i].mode,
                         PackCallbackPtr(m_events[i].handler)};
    }
    for (std::size_t i = 0; i < kCounterCount; ++i)
    {
        const RootCounter& c = m_counters[i];
        pod.counters[i] = {c.last_us,  c.next_us,          c.period_us, c.period_frac,  c.frac_acc,
                           c.clock_hz, c.ticks_per_us_q15, c.target,    c.irq ? 1U : 0U};
    }
    for (std::size_t i = 0; i < kPendingCap; ++i)
    {
        pod.pending[i] = {m_pending[i].desc, m_pending[i].spec};
    }
    PackCallbackArray(m_irq_callbacks, pod.irq_callbacks);
    PackCallbackArray(m_dma_callbacks, pod.dma_callbacks);
    EventKernelSnapshotV2Pod v2{.base = pod, .xoshiro_state = m_xoshiro_state};
    out.resize(sizeof(v2));
    core::MemoryCopy(out.data(), &v2, sizeof(v2));
    return true;
}

namespace
{
void RestoreKernelTables(const EventKernelSnapshotPod& pod, auto& events, auto& counters,
                         auto& pending)
{
    for (std::size_t i = 0; i < EventKernel::kEventCount; ++i)
    {
        const auto& e = pod.events[i];
        EventKernel::EventHandlerFn handler = nullptr;
        (void)EventHandlers().Resolve(e.handler_guest, handler);
        events[i] = {e.status, e.desc, e.spec, e.mode, handler};
    }
    for (std::size_t i = 0; i < EventKernel::kCounterCount; ++i)
    {
        const RootCounterSnapshotPod& s = pod.counters[i];
        counters[i] = {s.last_us,  s.next_us,          s.period_us, s.period_frac, s.frac_acc,
                       s.clock_hz, s.ticks_per_us_q15, s.target,    s.irq != 0U};
    }
    for (std::size_t i = 0; i < EventKernel::kPendingCap; ++i)
    {
        pending[i] = {pod.pending[i].desc, pod.pending[i].spec};
    }
}
} // namespace

bool EventKernel::RestoreVSyncSnapshot(std::span<const std::uint8_t> data)
{
    if (!ValidateVSyncSnapshot(data))
    {
        return false;
    }
    EventKernelSnapshotPod pod{};
    core::MemoryCopy(&pod, data.data(), sizeof(pod));
    m_vsync_count = pod.count;
    m_gpu_cycles_in_vblank = pod.gpu_cycles_in_vblank;
    m_pending_vblanks = static_cast<int>(pod.pending_vblanks);
    m_hblank_queries = static_cast<int>(pod.hblank_queries);
    m_last_yield_mode = static_cast<int>(pod.last_yield_mode);
    m_pending_len = pod.pending_len;
    m_irq_mask = pod.irq_mask;
    m_irq_latched = pod.irq_latched;
    m_irq_saved_mask = pod.irq_saved_mask;
    m_dma_pending = pod.dma_pending;
    m_default_vsync_dispatch = (pod.flags & kEventFlagDefaultVSync) != 0U;
    m_callbacks_running = (pod.flags & kEventFlagCallbacksRunning) != 0U;
    m_in_critical_section = (pod.flags & kEventFlagInCritical) != 0U;
    m_in_interrupt = (pod.flags & kEventFlagInInterrupt) != 0U;
    m_any_timer_active = (pod.flags & kEventFlagAnyTimerActive) != 0U;
    m_rand_seed = pod.rand_seed;
    if (data.size() == sizeof(EventKernelSnapshotV2Pod))
    {
        EventKernelSnapshotV2Pod v2{};
        core::MemoryCopy(&v2, data.data(), sizeof(v2));
        m_xoshiro_state = v2.xoshiro_state;
    }
    else
    {
        SeedXoshiro(m_rand_seed, m_xoshiro_state);
    }
    SetRngBackend(RngBackendFromFlags(pod.flags));
    (void)EventCallbacks().Resolve(pod.vsync_callback, m_vsync_callback);
    RestoreKernelTables(pod, m_events, m_counters, m_pending);
    ResolveCallbackArray(pod.irq_callbacks, m_irq_callbacks);
    ResolveCallbackArray(pod.dma_callbacks, m_dma_callbacks);
    return true;
}

Console::Console()
{
    cd.SetXaDecoder(&xa);
}

void Console::Init()
{
    if (arenas.HasBorrows())
    {
        return;
    }
    spu.Init();
    xa.Reset();
    cd.SetXaDecoder(&xa);
    cd.Reset();
    events.Reset();
    memcards.Reset();
    arenas.Reset();
}

void Console::SoftReset()
{
    if (arenas.HasBorrows())
    {
        return;
    }
    spu.Reset(true);
    xa.Reset();
    cd.Reset();
    events.ResetVSyncState();
    memcards.Reset();
    arenas.Reset();
}

void Console::Shutdown()
{
    memcards.FlushDirty();
    xa.Reset();
    cd.Reset();
    events.Reset();
}

bool HasActiveConsole() noexcept
{
    return s_active_console != nullptr;
}

Console* ActiveConsole()
{
    if (s_active_console == nullptr)
    {
        s_active_console = &DefaultConsole();
        SetActiveArenas(&s_active_console->arenas);
    }
    return s_active_console;
}

Console* SetActiveConsole(Console* console) noexcept
{
    Console* prev = s_active_console;
    s_active_console = console;
    SetActiveArenas(console != nullptr ? &console->arenas : nullptr);
    return prev;
}

std::span<const std::uint8_t> ActiveArenaRamSpan() noexcept
{
    const MemoryArenas* arenas = ActiveArenas();
    if (arenas == nullptr)
    {
        return {};
    }
    return {arenas->Resolve(kArenaRangeBase), kArenaTotalBytes};
}

bool CanonicalizeActiveScratchpad(std::span<std::uint8_t> out) noexcept
{
    const MemoryArenas* arenas = ActiveArenas();
    if (arenas == nullptr || out.size() < kArenaScratchpadBytes)
    {
        return false;
    }
    return arenas->CanonicalizeScratchpad(out.first<kArenaScratchpadBytes>());
}

std::uint8_t* ResolveGuestByte(std::uint32_t address) noexcept
{
    return HostPointer(address);
}

std::uint32_t TryPackGuestAddress(const void* host) noexcept
{
    return PackableGuestAddress(host);
}

bool IsValidConsoleGuestAddress(std::uint32_t address) noexcept
{
    return IsValidGuestAddress(address);
}

bool FitsConsoleSnapshotRegion(std::uint32_t address, std::uint64_t size) noexcept
{
    return FitsSnapshotRegion(address, size);
}

std::span<const std::uint8_t> ConsoleLowGuestRam() noexcept
{
    return LowGuestRam();
}

bool RestoreConsoleLowGuestRam(std::span<const std::uint8_t> bytes) noexcept
{
    return RestoreLowGuestRam(bytes);
}

void ResetConsoleGuestRam() noexcept
{
    ResetGuestRam();
}

void SeedConsoleKernelRam()
{
    SeedKernelRam();
}

void SetConsoleStaticImageAnchor(const void* anchor) noexcept
{
    SetStaticImageAnchor(anchor);
}

bool ConsoleHasGPUTagHostFallback() noexcept
{
    return HasGPUTagHostFallback();
}

void ClearConsoleGPUTagHostFallback() noexcept
{
    ClearGPUTagHostFallback();
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C" void psx_register_event_callback(void (*fn)())
{
    psx::EventKernel::RegisterAllowedCallback(fn);
}

extern "C" int psx_resolve_event_callback(std::uint32_t guest, void (**out)())
{
    psx::EventKernel::CallbackFn resolved = nullptr;
    if (!psx::EventCallbacks().Resolve(guest, resolved))
    {
        return 0;
    }
    if (out != nullptr)
    {
        *out = resolved;
    }
    return 1;
}

// NOLINTEND(readability-identifier-naming)
