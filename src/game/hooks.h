#pragma once

#include "sdk/hooks/bof3_hook_abi.h"
#include "sdk/runtime/game_module.h"

#include <cstdarg>
#include <cstdint>
#include <string_view>
#include <utility>

namespace runtime
{
struct NativeHookSeamOps;
} // namespace runtime

namespace bof3
{

class IListener;
class TextPresentation;

enum class HookSlot : std::uint8_t
{
    Gameplay = 0,
    Observer = 1,
    Mod = 2,
    Sandbox = 3,
    Count = 4,
};

enum class HookToggleDomain : std::uint8_t
{
    Fix = 0,
    Feature = 1,
};

enum class HookToggleLayer : std::uint8_t
{
    User = 0,
    Mod = 1,
};

inline constexpr int kMaxHookFixID = 64;
inline constexpr int kMaxHookFeatureID = 64;
inline constexpr int kMaxHookFuncID = 32;
inline constexpr int kMaxScriptOpcode = 256;
inline constexpr int kHookFixItemRollback = 0;

using HookValueFn = std::int64_t (*)(int id, std::int64_t value, std::va_list context);
using HookEventFn = int (*)(int id, std::va_list context);
using HookFuncFn = int (*)(int id, std::int32_t* out_ret, std::va_list args);
using HookOverlayFn = void (*)();
using HookTableBaseFn = void* (*)(const char* name, const volatile void* default_base);
using HookCapFn = std::int64_t (*)(const char* name, std::int64_t default_val);
using HookOverlayDispatchFn = HookOverlayFn (*)(int overlay_id, HookOverlayFn fn);
using HookScriptOpcodeFn = int (*)(void* ctx, int op);
using HookEmiLoadEntryFn = int (*)(std::uint32_t load_arg, std::uint32_t first_word,
                                   std::uint32_t bytes_left);

class ScopedHook;
class ScopedHookSlot;
class ScopedHookListener;

struct HookSystem
{
    // Mode and lifecycle.
    static void SetVanillaMode(bool vanilla) noexcept;
    [[nodiscard]] static bool IsVanillaMode() noexcept;
    static void ResetAll() noexcept;

    // Unified toggles (User vs Mod layer precedence across Fix and Feature domains).
    static void SetToggle(HookToggleDomain domain, HookToggleLayer layer, int id,
                          bool enabled) noexcept;
    [[nodiscard]] static bool IsToggleEnabled(HookToggleDomain domain, int id) noexcept;
    static void ClearToggles(HookToggleDomain domain) noexcept;
    static void ClearModToggles() noexcept;

    // Dispatch slots and RAII bindings.
    static void BindSlot(HookSlot slot, HookValueFn value, HookEventFn event) noexcept;
    static void BindListener(HookSlot slot, IListener* listener) noexcept;
    static void UnbindSlot(HookSlot slot) noexcept;
    [[nodiscard]] static ScopedHookSlot ScopedSlot(HookSlot slot, HookValueFn value,
                                                   HookEventFn event) noexcept;
    [[nodiscard]] static ScopedHookListener ScopedListener(HookSlot slot,
                                                           IListener* listener) noexcept;

    // Named override channels (self-maintaining active flags).
    struct TableBases
    {
        static void Set(std::string_view name, void* base) noexcept;
        static void Clear(std::string_view name) noexcept;
        static void ClearAll() noexcept;
        static void BindResolver(HookTableBaseFn fn) noexcept;
        [[nodiscard]] static bool HasAny() noexcept;
    };

    struct TableCounts
    {
        static void Set(std::string_view name, std::uint32_t count) noexcept;
        static void Clear(std::string_view name) noexcept;
        static void ClearAll() noexcept;
        [[nodiscard]] static std::uint32_t Get(std::string_view name,
                                               std::uint32_t default_count) noexcept;
        [[nodiscard]] static bool Has(std::string_view name) noexcept;
        [[nodiscard]] static bool HasAny() noexcept;
    };

    struct Caps
    {
        static void Set(std::string_view name, std::int64_t value) noexcept;
        static void Clear(std::string_view name) noexcept;
        static void ClearAll() noexcept;
        [[nodiscard]] static std::int64_t Get(std::string_view name,
                                              std::int64_t default_val) noexcept;
        static void Visit(void* ctx, void (*cb)(void* ctx, std::string_view name,
                                                std::int64_t value)) noexcept;
        static void BindResolver(HookCapFn fn) noexcept;
        [[nodiscard]] static bool HasAny() noexcept;
    };

    // Extension points.
    static void BindFunc(int func_id, HookFuncFn fn) noexcept;
    static void ClearFuncs() noexcept;

    static void BindOverlayDispatch(HookOverlayDispatchFn fn) noexcept;
    static void RegisterOverlayReplacement(int overlay_id, HookOverlayFn target,
                                           HookOverlayFn replacement) noexcept;
    static void ClearOverlays() noexcept;

    static void BindScriptOpcode(int op, HookScriptOpcodeFn fn) noexcept;
    static void BindScriptOpcodeFallback(HookScriptOpcodeFn fn) noexcept;
    static void ClearScriptOpcodes() noexcept;

    static void BindEmiLoadEntry(HookEmiLoadEntryFn fn) noexcept;
    static void ClearEmiLoadEntry() noexcept;
    static void ClearBattleSpawn() noexcept;

    // Composable generic hooks and RAII registration.
    [[nodiscard]] static ScopedHook Register(const Bof3HookRegistration& registration) noexcept;
    [[nodiscard]] static std::uint64_t
    RegisterRaw(const Bof3HookRegistration& registration) noexcept;
    static bool Unregister(std::uint64_t handle) noexcept;
    static void ClearAllGeneric() noexcept;
    [[nodiscard]] static bool HasGeneric() noexcept;
    static Bof3HookResult DispatchGeneric(const Bof3HookEvent& event,
                                          Bof3HookPayload& payload) noexcept;
    [[nodiscard]] static Bof3HookRegistryApi RegistryApi() noexcept;

    // Host bridges.
    static void SetFieldCameraHost(runtime::FieldCameraHost host) noexcept;
    static void SetAuraHost(void* host, EngineSubmitAuras submit,
                            EngineAuraControls controls = nullptr) noexcept;
    [[nodiscard]] static std::uint32_t AuraControls() noexcept;
    [[nodiscard]] static std::pair<void*, EngineSubmitAuras> AuraHost() noexcept;
    static void SetTextPresentation(TextPresentation* presentation) noexcept;
    [[nodiscard]] static TextPresentation* ActiveTextPresentation() noexcept;
    [[nodiscard]] static const runtime::NativeHookSeamOps& NativeBindings() noexcept;
};

class ScopedHook
{
public:
    ScopedHook() noexcept = default;

    explicit ScopedHook(std::uint64_t handle) noexcept : m_handle(handle) {}

    ScopedHook(const ScopedHook&) = delete;
    ScopedHook& operator=(const ScopedHook&) = delete;

    ScopedHook(ScopedHook&& other) noexcept : m_handle(other.Release()) {}

    ScopedHook& operator=(ScopedHook&& other) noexcept
    {
        if (this != &other)
        {
            Reset();
            m_handle = other.Release();
        }
        return *this;
    }

    ~ScopedHook() { Reset(); }

    [[nodiscard]] std::uint64_t Handle() const noexcept { return m_handle; }

    [[nodiscard]] explicit operator bool() const noexcept
    {
        return m_handle != BOF3_HOOK_INVALID_HANDLE;
    }

    std::uint64_t Release() noexcept
    {
        const std::uint64_t h = m_handle;
        m_handle = BOF3_HOOK_INVALID_HANDLE;
        return h;
    }

    void Reset() noexcept
    {
        if (m_handle != BOF3_HOOK_INVALID_HANDLE)
        {
            (void)HookSystem::Unregister(m_handle);
            m_handle = BOF3_HOOK_INVALID_HANDLE;
        }
    }

private:
    std::uint64_t m_handle = BOF3_HOOK_INVALID_HANDLE;
};

class ScopedHookSlot
{
public:
    ScopedHookSlot() noexcept = default;

    ScopedHookSlot(HookSlot slot, HookValueFn value, HookEventFn event) noexcept
        : m_slot(slot), m_active(true)
    {
        HookSystem::BindSlot(slot, value, event);
    }

    ScopedHookSlot(const ScopedHookSlot&) = delete;
    ScopedHookSlot& operator=(const ScopedHookSlot&) = delete;

    ScopedHookSlot(ScopedHookSlot&& other) noexcept : m_slot(other.m_slot), m_active(other.m_active)
    {
        other.m_active = false;
    }

    ScopedHookSlot& operator=(ScopedHookSlot&& other) noexcept
    {
        if (this != &other)
        {
            Reset();
            m_slot = other.m_slot;
            m_active = other.m_active;
            other.m_active = false;
        }
        return *this;
    }

    ~ScopedHookSlot() { Reset(); }

    void Reset() noexcept
    {
        if (m_active)
        {
            HookSystem::UnbindSlot(m_slot);
            m_active = false;
        }
    }

private:
    HookSlot m_slot = HookSlot::Gameplay;
    bool m_active = false;
};

class ScopedHookListener
{
public:
    ScopedHookListener() noexcept = default;

    ScopedHookListener(HookSlot slot, IListener* listener) noexcept : m_slot(slot), m_active(true)
    {
        HookSystem::BindListener(slot, listener);
    }

    ScopedHookListener(const ScopedHookListener&) = delete;
    ScopedHookListener& operator=(const ScopedHookListener&) = delete;

    ScopedHookListener(ScopedHookListener&& other) noexcept
        : m_slot(other.m_slot), m_active(other.m_active)
    {
        other.m_active = false;
    }

    ScopedHookListener& operator=(ScopedHookListener&& other) noexcept
    {
        if (this != &other)
        {
            Reset();
            m_slot = other.m_slot;
            m_active = other.m_active;
            other.m_active = false;
        }
        return *this;
    }

    ~ScopedHookListener() { Reset(); }

    void Reset() noexcept
    {
        if (m_active)
        {
            HookSystem::BindListener(m_slot, nullptr);
            m_active = false;
        }
    }

private:
    HookSlot m_slot = HookSlot::Gameplay;
    bool m_active = false;
};

inline ScopedHookSlot HookSystem::ScopedSlot(HookSlot slot, HookValueFn value,
                                             HookEventFn event) noexcept
{
    return {slot, value, event};
}

inline ScopedHookListener HookSystem::ScopedListener(HookSlot slot, IListener* listener) noexcept
{
    return {slot, listener};
}

} // namespace bof3
