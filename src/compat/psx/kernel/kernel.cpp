#include "compat/psx/kernel/kernel.h"

#include "compat/psx/bus/console.h"
#include "compat/psx/kernel/vsync.h"
#include "compat/psx/psyq/kernel.h"
#include "engine/core/log/log.h"
#include "engine/core/memory/raii.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>

#if defined(__SANITIZE_ADDRESS__)
  #define PSX_KERNEL_ASAN 1
#elif defined(__has_feature)
  #if __has_feature(address_sanitizer)
    #define PSX_KERNEL_ASAN 1
  #endif
#endif

#if defined(PSX_KERNEL_ASAN) && defined(__linux__)
  #define PSX_KERNEL_USE_UCONTEXT 1
  #include <memory>
  #include <sanitizer/common_interface_defs.h>
  #include <ucontext.h>
  #include <vector>
#else
  #define PSX_KERNEL_USE_UCONTEXT 0
  // Pre-include Emscripten headers outside minicoro's extern "C" block.
  #if defined(__EMSCRIPTEN__)
    #include <emscripten/emscripten.h>
    #include <emscripten/fiber.h>
    #define MCO_ASYNCFY_STACK_SIZE 65536
  #endif
  #define MINICORO_IMPL
  #define MCO_NO_MULTITHREAD
  #include <minicoro.h>
#endif

namespace
{
constexpr std::uint32_t kThreadIDBase = 0xFF000000U;
constexpr std::int32_t kInvalidThreadID = -1;
constexpr std::uint32_t kThreadIndexMask = 0xFFFFU;
constexpr int kMaxThreads = static_cast<int>(psx::ResumeSites{}.size());
constexpr std::uint8_t kMainResumeSite = 1;
constexpr std::uint8_t kFirstWorkerSite = 2;
constexpr std::uint8_t kGameLoadSite = 4;
constexpr std::uint8_t kTitleLoopSite = 5;
constexpr std::uint8_t kTitleLoadSite = 6;
constexpr std::uint8_t kLastWorkerSite = 7;
constexpr std::size_t kStackSize = std::size_t{128U} * 1024U;
constexpr std::size_t kMainStackSize = std::size_t{1024U} * 1024U;
constexpr std::size_t kWorkerPoolSlots = 4U;

using ThreadEntryFn = std::int32_t (*)();

#if PSX_KERNEL_USE_UCONTEXT
struct Fiber
{
    ucontext_t ctx{};
    ucontext_t caller_ctx{};
    std::vector<std::byte> stack;
    void (*fn)(int) = nullptr;
    int index = 0;
    bool dead = false;
    void* caller_fake_stack = nullptr;
    const void* caller_stack_bottom = nullptr;
    std::size_t caller_stack_size = 0;
};

struct UContextWorkerPool
{
    std::array<std::unique_ptr<Fiber>, kWorkerPoolSlots> free_list{};
    std::size_t count = 0U;

    std::unique_ptr<Fiber> Acquire(std::size_t stack_size)
    {
        if (count > 0U && stack_size == kStackSize)
        {
            std::unique_ptr<Fiber> reused = std::move(free_list[--count]);
            reused->dead = false;
            reused->caller_fake_stack = nullptr;
            reused->caller_stack_bottom = nullptr;
            reused->caller_stack_size = 0U;
            return reused;
        }
        auto fiber = std::make_unique<Fiber>();
        fiber->stack.resize(stack_size);
        return fiber;
    }

    void Release(std::unique_ptr<Fiber> fiber) noexcept
    {
        if (!fiber)
        {
            return;
        }
        if (fiber->stack.size() == kStackSize && count < kWorkerPoolSlots)
        {
            free_list[count++] = std::move(fiber);
        }
    }

    void ReleaseAll() noexcept
    {
        free_list = {};
        count = 0U;
    }
};
#endif

#if !PSX_KERNEL_USE_UCONTEXT
// Pre-allocated 4-slot worker coroutine memory pool: eliminates calloc/free/mmap churn
// across repeated PS1 OpenTh()/CloseTh() cycles while keeping ShutdownKernel() leak-free.
struct WorkerCoroPool
{
    struct Slot
    {
        void* mem = nullptr;
        std::size_t size = 0U;
        bool in_use = false;
    };

    std::array<Slot, kWorkerPoolSlots> slots{};

    void* Alloc(std::size_t size) noexcept
    {
        Slot* empty_slot = nullptr;
        for (Slot& slot : slots)
        {
            if (slot.in_use)
            {
                continue;
            }
            if (slot.mem != nullptr && slot.size == size)
            {
                slot.in_use = true;
                std::memset(slot.mem, 0, sizeof(mco_coro));
                return slot.mem;
            }
            if (slot.mem == nullptr && empty_slot == nullptr)
            {
                empty_slot = &slot;
            }
        }
        void* mem = std::calloc(1U, size);
        if (mem != nullptr && empty_slot != nullptr)
        {
            *empty_slot = Slot{mem, size, true};
        }
        return mem;
    }

    void Dealloc(void* ptr) noexcept
    {
        if (ptr == nullptr)
        {
            return;
        }
        for (Slot& slot : slots)
        {
            if (slot.mem == ptr)
            {
                slot.in_use = false;
                return;
            }
        }
        std::free(ptr);
    }

    void ReleaseAll() noexcept
    {
        for (Slot& slot : slots)
        {
            std::free(slot.mem);
            slot = {};
        }
    }
};

struct McoCoroDeleter
{
    void operator()(mco_coro* coro) const noexcept
    {
        if (coro != nullptr)
        {
            mco_destroy(coro);
        }
    }
};

using UniqueCoro = core::memory::UniqueHandle<mco_coro, McoCoroDeleter>;
#endif

struct KernelState
{
    void (*main_fn)() = nullptr;
    std::array<ThreadEntryFn, kMaxThreads> entry{};
    std::array<bool, kMaxThreads> entry_returns_int{};
#if PSX_KERNEL_USE_UCONTEXT
    std::array<std::unique_ptr<Fiber>, kMaxThreads> coro{};
    UContextWorkerPool worker_pool{};
    Fiber* active_fiber = nullptr;
#else
    std::array<UniqueCoro, kMaxThreads> coro{};
    WorkerCoroPool worker_pool{};
#endif
    std::array<bool, kMaxThreads> open{};
    std::array<bool, kMaxThreads> pending_retire{};
    psx::ResumeSites resume_sites{};
    int current = 0;
    int next = 0;
    bool at_vsync = false;
    bool runtime_initialized = false;
    psx::ProgramRunner program_runner = nullptr;
};

KernelState s_kernel;

void RunThreadBody(int index)
{
    if (index == 0)
    {
        s_kernel.main_fn();
        return;
    }
    const auto self = static_cast<std::size_t>(index);
    if (s_kernel.entry_returns_int[self])
    {
        (void)s_kernel.entry[self]();
    }
    else
    {
        reinterpret_cast<void (*)()>(s_kernel.entry[self])();
    }
    s_kernel.open[self] = false;
    s_kernel.resume_sites[self] = 0;
    s_kernel.next = 0;
}

#if PSX_KERNEL_USE_UCONTEXT
void FiberTrampoline(int index)
{
    Fiber& fiber = *s_kernel.coro[static_cast<std::size_t>(index)];
    __sanitizer_finish_switch_fiber(nullptr, &fiber.caller_stack_bottom, &fiber.caller_stack_size);
    fiber.fn(fiber.index);
    fiber.dead = true;
    __sanitizer_start_switch_fiber(nullptr, fiber.caller_stack_bottom, fiber.caller_stack_size);
    setcontext(&fiber.caller_ctx);
}

void DestroyFiber(std::size_t slot)
{
    s_kernel.pending_retire[slot] = false;
    if (slot == 0U)
    {
        s_kernel.coro[slot].reset();
    }
    else
    {
        s_kernel.worker_pool.Release(std::move(s_kernel.coro[slot]));
    }
}

bool CreateFiber(int index, std::size_t stack_size)
{
    const auto slot = static_cast<std::size_t>(index);
    s_kernel.pending_retire[slot] = false;
    DestroyFiber(slot);
    auto fiber = s_kernel.worker_pool.Acquire(stack_size);
    fiber->fn = RunThreadBody;
    fiber->index = index;
    if (getcontext(&fiber->ctx) != 0)
    {
        s_kernel.worker_pool.Release(std::move(fiber));
        return false;
    }
    fiber->ctx.uc_stack.ss_sp = fiber->stack.data();
    fiber->ctx.uc_stack.ss_size = fiber->stack.size();
    fiber->ctx.uc_link = nullptr;
    makecontext(&fiber->ctx, reinterpret_cast<void (*)()>(FiberTrampoline), 1, index);
    s_kernel.coro[slot] = std::move(fiber);
    return true;
}

void ResumeActiveFiber(std::size_t slot)
{
    Fiber& fiber = *s_kernel.coro[slot];
    if (fiber.dead)
    {
        return;
    }
    s_kernel.active_fiber = &fiber;
    __sanitizer_start_switch_fiber(&fiber.caller_fake_stack, fiber.stack.data(),
                                   fiber.stack.size());
    swapcontext(&fiber.caller_ctx, &fiber.ctx);
    s_kernel.active_fiber = nullptr;
    __sanitizer_finish_switch_fiber(fiber.caller_fake_stack, nullptr, nullptr);
}

void YieldCurrentFiber()
{
    Fiber& fiber = *s_kernel.active_fiber;
    void* fiber_fake_stack = nullptr;
    __sanitizer_start_switch_fiber(&fiber_fake_stack, fiber.caller_stack_bottom,
                                   fiber.caller_stack_size);
    swapcontext(&fiber.ctx, &fiber.caller_ctx);
    __sanitizer_finish_switch_fiber(fiber_fake_stack, &fiber.caller_stack_bottom,
                                    &fiber.caller_stack_size);
}

bool IsMainFiberDead()
{
    return s_kernel.coro[0] == nullptr || s_kernel.coro[0]->dead;
}
#else
void MinicoroEntry(mco_coro* co)
{
    const auto index = static_cast<int>(reinterpret_cast<std::intptr_t>(mco_get_user_data(co)));
    RunThreadBody(index);
}

bool CreateFiber(int index, std::size_t stack_size)
{
    const auto slot = static_cast<std::size_t>(index);
    s_kernel.pending_retire[slot] = false;
    s_kernel.coro[slot].reset();
    mco_desc desc = mco_desc_init(MinicoroEntry, stack_size);
    desc.user_data = reinterpret_cast<void*>(static_cast<std::intptr_t>(index));
    if (index > 0)
    {
        desc.alloc_cb = +[](std::size_t size, void* data) noexcept
        { return static_cast<WorkerCoroPool*>(data)->Alloc(size); };
        desc.dealloc_cb = +[](void* ptr, std::size_t, void* data) noexcept
        { static_cast<WorkerCoroPool*>(data)->Dealloc(ptr); };
        desc.allocator_data = &s_kernel.worker_pool;
    }
    mco_coro* raw = nullptr;
    if (mco_create(&raw, &desc) != MCO_SUCCESS)
    {
        return false;
    }
    s_kernel.coro[slot].reset(raw);
    return true;
}

void DestroyFiber(std::size_t slot)
{
    s_kernel.pending_retire[slot] = false;
    s_kernel.coro[slot].reset();
}

void ResumeActiveFiber(std::size_t slot)
{
    mco_resume(s_kernel.coro[slot].get());
}

void YieldCurrentFiber()
{
    mco_yield(mco_running());
}

bool IsMainFiberDead()
{
    return mco_status(s_kernel.coro[0].get()) == MCO_DEAD;
}
#endif

void ReclaimRetiredWorkers() noexcept
{
    for (std::size_t i = 1U; i < s_kernel.coro.size(); ++i)
    {
        if (s_kernel.coro[i] != nullptr && (s_kernel.pending_retire[i] || !s_kernel.open[i]))
        {
            DestroyFiber(i);
            s_kernel.entry[i] = nullptr;
        }
    }
}

void SwitchTo(int index)
{
    if (index == s_kernel.current)
    {
        return;
    }
    s_kernel.next = index;
    YieldCurrentFiber();
}

}

namespace psx
{
void SetProgramRunner(ProgramRunner runner)
{
    s_kernel.program_runner = runner;
}

bool StartGame(void (*entry)())
{
    ShutdownKernel();
    s_kernel.main_fn = entry;
    return CreateFiber(0, kMainStackSize);
}

void ShutdownKernel()
{
    for (std::size_t i = 0; i < s_kernel.coro.size(); ++i)
    {
        DestroyFiber(i);
        s_kernel.open[i] = false;
        s_kernel.pending_retire[i] = false;
        s_kernel.entry[i] = nullptr;
    }
    s_kernel.worker_pool.ReleaseAll();
#if PSX_KERNEL_USE_UCONTEXT
    s_kernel.active_fiber = nullptr;
#endif
    s_kernel.resume_sites.fill(0);
    s_kernel.runtime_initialized = false;
    s_kernel.current = 0;
    s_kernel.next = 0;
    s_kernel.at_vsync = false;
}

bool ResumeGame()
{
    for (;;)
    {
        s_kernel.at_vsync = false;
        s_kernel.next = s_kernel.current;
        const auto slot = static_cast<std::size_t>(s_kernel.current);
        s_kernel.resume_sites[slot] = 0;
        ResumeActiveFiber(slot);
        ReclaimRetiredWorkers();
        if (IsMainFiberDead())
        {
            return false;
        }
        if (s_kernel.at_vsync)
        {
            return true;
        }
        s_kernel.current = s_kernel.next;
    }
}

void YieldAtVSync()
{
    s_kernel.at_vsync = true;
    YieldCurrentFiber();
}

void YieldOneVBlank()
{
    EventKernel& events = ActiveConsole()->events;
    events.SetPendingVBlanks(1);
    events.SetLastYieldMode(0);
    YieldAtVSync();
}

bool IsInGameFiber() noexcept
{
#if PSX_KERNEL_USE_UCONTEXT
    return s_kernel.active_fiber != nullptr;
#else
    return mco_running() != nullptr;
#endif
}

int ActiveThreadIndex()
{
    return s_kernel.current;
}

bool ValidResumeSites(const ResumeSites& sites) noexcept
{
    if (sites[0] != kMainResumeSite)
    {
        return false;
    }
    for (std::size_t i = 1; i < sites.size(); ++i)
    {
        if (sites[i] != 0 && (sites[i] < kFirstWorkerSite || sites[i] > kLastWorkerSite))
        {
            return false;
        }
    }
    return true;
}

// Game_UpdateMain publishes this site after the mode handler has returned.
// The next dispatch uses only restored globals. Nested waits have no such guarantee.
static_assert(kGameLoopSites[0] == kMainResumeSite && kGameLoopSites[1] == kLastWorkerSite);

constexpr int kNoWorkerSlot = -1;

int FindSoloWorkerSite(const ResumeSites& sites, std::uint8_t target_site) noexcept
{
    if (sites[0] != kMainResumeSite)
    {
        return kNoWorkerSlot;
    }
    int found = kNoWorkerSlot;
    for (std::size_t i = 1; i < sites.size(); ++i)
    {
        if (sites[i] == 0)
        {
            continue;
        }
        if (sites[i] != target_site || found != kNoWorkerSlot)
        {
            return kNoWorkerSlot;
        }
        found = static_cast<int>(i);
    }
    return found;
}

bool IsGameLoopSites(const ResumeSites& sites) noexcept
{
    return FindSoloWorkerSite(sites, kLastWorkerSite) > 0;
}

bool CanResume(const ResumeSites& saved, WorkerEntry game_loop) noexcept
{
    // A saved worker needs either its suspended caller or an audited continuation.
    if (!s_kernel.at_vsync || s_kernel.current != 0)
    {
        return false;
    }
    if (game_loop && IsGameLoopSites(saved) && s_kernel.runtime_initialized &&
        s_kernel.resume_sites[0] == kMainResumeSite)
    {
        return true;
    }
    for (std::size_t i = 0; i < saved.size(); ++i)
    {
        if (saved[i] != 0 && s_kernel.resume_sites[i] != saved[i])
        {
            return false;
        }
    }
    return true;
}

bool RestoreWorkers(const ResumeSites& saved, WorkerEntry game_loop)
{
    if (!CanResume(saved, game_loop))
    {
        return false;
    }
    if (const int target = FindSoloWorkerSite(saved, kLastWorkerSite);
        target > 0 && game_loop != nullptr &&
        s_kernel.resume_sites[static_cast<std::size_t>(target)] != kLastWorkerSite)
    {
        const auto slot = static_cast<std::size_t>(target);
        if (!CreateFiber(target, kStackSize))
        {
            return false;
        }
        s_kernel.entry[slot] = game_loop;
        s_kernel.entry_returns_int[slot] = true;
        s_kernel.open[slot] = true;
        s_kernel.resume_sites[slot] = kLastWorkerSite;
    }
    RetireUnsavedWorkers(saved);
    return true;
}

void RetireUnsavedWorkers(const ResumeSites& saved) noexcept
{
    for (std::size_t i = 1; i < saved.size(); ++i)
    {
        if (saved[i] == 0 && s_kernel.open[i])
        {
            s_kernel.open[i] = false;
            s_kernel.entry[i] = nullptr;
            s_kernel.resume_sites[i] = 0;
            DestroyFiber(i);
        }
    }
}

std::optional<ResumeSites> CurrentResumeSites() noexcept
{
    const auto& sites = s_kernel.resume_sites;
    if (!s_kernel.at_vsync || !ValidResumeSites(sites))
    {
        return std::nullopt;
    }
    for (std::size_t i = 1; i < sites.size(); ++i)
    {
        if (s_kernel.open[i] != (sites[i] != 0))
        {
            return std::nullopt;
        }
    }
    return sites;
}

void SetResumeSite(std::uint8_t site) noexcept
{
    const auto slot = static_cast<std::size_t>(s_kernel.current);
    if (IsInGameFiber() && (slot == 0 || s_kernel.open[slot]))
    {
        s_kernel.resume_sites[slot] = site;
        // Allow boot to finish SND_Start and install SDK callbacks before replacing any worker.
        if (slot != 0 && (site == kGameLoadSite || site == kTitleLoopSite ||
                          site == kTitleLoadSite || site == kLastWorkerSite))
        {
            s_kernel.runtime_initialized = true;
        }
    }
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    std::int32_t OpenTh(std::int32_t (*func)(), [[maybe_unused]] std::uint32_t sp,
                        [[maybe_unused]] std::uint32_t gp)
    {
        for (int i = 1; i < kMaxThreads; ++i)
        {
            const auto slot = static_cast<std::size_t>(i);
            if (s_kernel.open[slot] || i == s_kernel.current)
            {
                continue;
            }
            s_kernel.resume_sites[slot] = 0;
            s_kernel.entry[slot] = func;
            // Retail BOF3 boot.c casts void(*)() thread entries to s32(*)() with a non-zero PS1 SP.
            // WebAssembly call_indirect traps on ()->void vs ()->i32 mismatch unless matched here.
            s_kernel.entry_returns_int[slot] = (sp == 0U && gp == 0U);
            if (!CreateFiber(i, kStackSize))
            {
                break;
            }
            s_kernel.open[slot] = true;
            return static_cast<std::int32_t>(kThreadIDBase | static_cast<std::uint32_t>(i));
        }
        core::Log::Warn(
            "game", "the game asked for a thread but all of them are in use; the request failed");
        return kInvalidThreadID;
    }

    std::int32_t CloseTh(std::int32_t thread)
    {
        const auto index =
            static_cast<std::size_t>(static_cast<std::uint32_t>(thread) & kThreadIndexMask);
        if (index == 0 || index >= kMaxThreads)
        {
            return 0;
        }
        s_kernel.open[index] = false;
        s_kernel.resume_sites[index] = 0;
        s_kernel.entry[index] = nullptr;
        if (static_cast<int>(index) == s_kernel.current)
        {
            // Cannot destroy the currently executing fiber stack; reclaim after returning to host.
            s_kernel.pending_retire[index] = true;
        }
        else
        {
            DestroyFiber(index);
        }
        return 1;
    }

    std::int32_t ChangeTh(std::int32_t thread)
    {
        const auto index =
            static_cast<std::size_t>(static_cast<std::uint32_t>(thread) & kThreadIndexMask);
        if (index >= kMaxThreads || (index != 0 && !s_kernel.open[index]))
        {
            return 0;
        }
        SwitchTo(static_cast<int>(index));
        return 1;
    }

    std::int32_t Exec(struct EXEC* header, [[maybe_unused]] std::int32_t argc,
                      [[maybe_unused]] char** argv)
    {
        constexpr std::uintptr_t kHeaderToExec = offsetof(psx::ExecHeader, pc0);
        const auto* exec_header = reinterpret_cast<const psx::ExecHeader*>(
            reinterpret_cast<std::uintptr_t>(header) - kHeaderToExec);
        if (s_kernel.program_runner == nullptr)
        {
            return 0;
        }
        return static_cast<std::int32_t>(s_kernel.program_runner(*exec_header));
    }

    std::uint32_t GetSp(void)
    {
        return 0;
    }

    std::uint32_t SetSp([[maybe_unused]] std::uint32_t sp)
    {
        return 0;
    }

    void FlushCache(void) {}
}
// NOLINTEND(readability-identifier-naming)
