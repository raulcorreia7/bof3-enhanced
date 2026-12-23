#pragma once

#include "game/listener.h"
#include "game/text_presentation.h"

#include "api/hooks/bof3_hook_abi.h"
#include "runtime/game.h"
#include "runtime/game_module.h"

#include <cstdarg>
#include <cstdint>
#include <string_view>

namespace bof3
{

enum class HookSlot : std::uint8_t
{
    Gameplay = 0,
    Observer = 1,
    Mod = 2,
    Count = 3,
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
    static void SetTextPresentation(TextPresentation* presentation) noexcept;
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

// Temporary compatibility wrappers for sibling-owned callers during integration.
inline void SetVanillaMode(bool vanilla) noexcept
{
    HookSystem::SetVanillaMode(vanilla);
}

[[nodiscard]] inline bool IsVanillaMode() noexcept
{
    return HookSystem::IsVanillaMode();
}

inline void SetItemRollbackFix(bool enabled) noexcept
{
    HookSystem::SetToggle(HookToggleDomain::Fix, HookToggleLayer::User, kHookFixItemRollback,
                          enabled);
}

inline void SetHookFix(int fix_id, bool enabled) noexcept
{
    HookSystem::SetToggle(HookToggleDomain::Fix, HookToggleLayer::User, fix_id, enabled);
}

inline void SetModHookFix(int fix_id, bool enabled) noexcept
{
    HookSystem::SetToggle(HookToggleDomain::Fix, HookToggleLayer::Mod, fix_id, enabled);
}

inline void ClearAllHookFixes() noexcept
{
    HookSystem::ClearToggles(HookToggleDomain::Fix);
}

inline void SetHookFeature(int feature_id, bool enabled) noexcept
{
    HookSystem::SetToggle(HookToggleDomain::Feature, HookToggleLayer::User, feature_id, enabled);
}

inline void SetModHookFeature(int feature_id, bool enabled) noexcept
{
    HookSystem::SetToggle(HookToggleDomain::Feature, HookToggleLayer::Mod, feature_id, enabled);
}

inline void ClearAllHookFeatures() noexcept
{
    HookSystem::ClearToggles(HookToggleDomain::Feature);
}

inline void ClearModHookOverrides() noexcept
{
    HookSystem::ClearModToggles();
}

inline void SetHookHandlers(HookValueFn value, HookEventFn event) noexcept
{
    HookSystem::BindSlot(HookSlot::Gameplay, value, event);
}

inline void SetFieldCameraHost(runtime::FieldCameraHost host) noexcept
{
    HookSystem::SetFieldCameraHost(host);
}

inline void SetHookSlot(HookSlot slot, HookValueFn value, HookEventFn event) noexcept
{
    HookSystem::BindSlot(slot, value, event);
}

inline void SetHookListener(HookSlot slot, IListener* listener) noexcept
{
    HookSystem::BindListener(slot, listener);
}

inline void SetHookFuncHandler(int func_id, HookFuncFn fn) noexcept
{
    HookSystem::BindFunc(func_id, fn);
}

inline void ClearAllHookFuncs() noexcept
{
    HookSystem::ClearFuncs();
}

inline void SetHookTableBase(std::string_view name, void* base) noexcept
{
    HookSystem::TableBases::Set(name, base);
}

inline void ClearHookTableBase(std::string_view name) noexcept
{
    HookSystem::TableBases::Clear(name);
}

inline void ClearAllHookTableBases() noexcept
{
    HookSystem::TableBases::ClearAll();
}

inline void SetHookTableBaseHandler(HookTableBaseFn fn) noexcept
{
    HookSystem::TableBases::BindResolver(fn);
}

inline void SetHookTableCount(std::string_view name, std::uint32_t count) noexcept
{
    HookSystem::TableCounts::Set(name, count);
}

inline void ClearHookTableCount(std::string_view name) noexcept
{
    HookSystem::TableCounts::Clear(name);
}

inline void ClearAllHookTableCounts() noexcept
{
    HookSystem::TableCounts::ClearAll();
}

[[nodiscard]] inline std::uint32_t GetHookTableCount(std::string_view name,
                                                     std::uint32_t default_count) noexcept
{
    return HookSystem::TableCounts::Get(name, default_count);
}

[[nodiscard]] inline bool HasHookTableCount(std::string_view name) noexcept
{
    return HookSystem::TableCounts::Has(name);
}

inline void SetHookCap(std::string_view name, std::int64_t value) noexcept
{
    HookSystem::Caps::Set(name, value);
}

inline void ClearHookCap(std::string_view name) noexcept
{
    HookSystem::Caps::Clear(name);
}

inline void ClearAllHookCaps() noexcept
{
    HookSystem::Caps::ClearAll();
}

[[nodiscard]] inline std::int64_t GetHookCap(std::string_view name,
                                             std::int64_t default_val) noexcept
{
    return HookSystem::Caps::Get(name, default_val);
}

inline void VisitHookCaps(void* ctx,
                          void (*cb)(void* ctx, std::string_view name, std::int64_t value)) noexcept
{
    HookSystem::Caps::Visit(ctx, cb);
}

inline void SetHookCapHandler(HookCapFn fn) noexcept
{
    HookSystem::Caps::BindResolver(fn);
}

inline void SetHookOverlayDispatchHandler(HookOverlayDispatchFn fn) noexcept
{
    HookSystem::BindOverlayDispatch(fn);
}

inline void RegisterOverlayReplacement(int overlay_id, HookOverlayFn target,
                                       HookOverlayFn replacement) noexcept
{
    HookSystem::RegisterOverlayReplacement(overlay_id, target, replacement);
}

inline void ClearAllOverlayHooks() noexcept
{
    HookSystem::ClearOverlays();
}

inline void RegisterScriptOpcode(int op, HookScriptOpcodeFn fn) noexcept
{
    HookSystem::BindScriptOpcode(op, fn);
}

inline void SetHookScriptOpcodeHandler(HookScriptOpcodeFn fn) noexcept
{
    HookSystem::BindScriptOpcodeFallback(fn);
}

inline void ClearAllScriptOpcodeHooks() noexcept
{
    HookSystem::ClearScriptOpcodes();
}

inline void SetHookEmiLoadEntryHandler(HookEmiLoadEntryFn fn) noexcept
{
    HookSystem::BindEmiLoadEntry(fn);
}

inline void ClearHookEmiLoadEntryHandler() noexcept
{
    HookSystem::ClearEmiLoadEntry();
}

inline void ClearBattleSpawnBinding() noexcept
{
    HookSystem::ClearBattleSpawn();
}

inline void ClearAllUnblockHooks() noexcept
{
    HookSystem::ResetAll();
}

[[nodiscard]] inline const runtime::NativeHookSeamOps& NativeHookBindings() noexcept
{
    return HookSystem::NativeBindings();
}

[[nodiscard]] inline std::uint64_t
RegisterGenericHook(const Bof3HookRegistration& registration) noexcept
{
    return HookSystem::RegisterRaw(registration);
}

inline bool UnregisterGenericHook(std::uint64_t handle) noexcept
{
    return HookSystem::Unregister(handle);
}

inline void ClearAllGenericHooks() noexcept
{
    HookSystem::ClearAllGeneric();
}

[[nodiscard]] inline bool HasGenericHooks() noexcept
{
    return HookSystem::HasGeneric();
}

inline Bof3HookResult DispatchGenericHook(const Bof3HookEvent& event,
                                          Bof3HookPayload& payload) noexcept
{
    return HookSystem::DispatchGeneric(event, payload);
}

[[nodiscard]] inline Bof3HookRegistryApi GenericHookRegistryAPI() noexcept
{
    return HookSystem::RegistryApi();
}

inline void SetTextPresentation(TextPresentation* presentation) noexcept
{
    HookSystem::SetTextPresentation(presentation);
}

} // namespace bof3
