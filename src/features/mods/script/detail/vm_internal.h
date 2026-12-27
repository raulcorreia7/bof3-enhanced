#pragma once

#include "features/mods/script/manifest.h"
#include "features/mods/script/records.h"
#include "features/mods/script/vm.h"
#include "features/mods/script/vm_codec.h"

#include <algorithm>
#include <ankerl/unordered_dense.h>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <functional>
#include <lua.h>
#include <lualib.h>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace modding
{

struct StringHash : ankerl::unordered_dense::hash<std::string_view>
{
    using is_transparent = void;
    using is_avalanching = void;
};

template <typename V>
using StringMap = ankerl::unordered_dense::map<std::string, V, StringHash, std::equal_to<>>;

inline constexpr double kInt64Limit = 0x1p63;
inline constexpr std::uint64_t kRngMask31 = 0x7FFFFFFFULL;
inline constexpr unsigned kRngFloatShift = 11U;
inline constexpr unsigned kRngU32Shift = 32U;
inline constexpr double kRngFloatScale = 0x1p-53;
inline constexpr std::size_t kRngMethodCount = 4U;
inline constexpr int kMaxRumbleMs = 5000;
inline constexpr int kMaxSeID = 65535;
inline constexpr int kArgThird = 3;
inline constexpr int kMaxPercent = 100;
inline constexpr int kMinArgIdx = 1;
inline constexpr int kSecondArgIdx = 2;
inline constexpr int kThirdArgIdx = 3;
inline constexpr std::uint32_t kRenderRgbMask = 0x00FFFFFFU;

struct FuncRefs
{
    int pre = LUA_NOREF;
    int replace = LUA_NOREF;
    int post = LUA_NOREF;
    int owner_handle = 0;
};

struct SpecCopy
{
    HookKind kind = HookKind::Value;
    std::size_t row_size = 0;
};

[[nodiscard]] inline std::optional<std::int64_t>
CheckExactInt(lua_State* state, int index, std::int64_t low, std::int64_t high) noexcept
{
    if (lua_type(state, index) != LUA_TNUMBER)
    {
        return std::nullopt;
    }
    const double raw = lua_tonumber(state, index);
    const bool fits = raw >= -kInt64Limit && raw < kInt64Limit;
    if (!std::isfinite(raw) || !fits || std::trunc(raw) != raw)
    {
        return std::nullopt;
    }
    const auto integer = static_cast<std::int64_t>(raw);
    if (integer < low || integer > high)
    {
        return std::nullopt;
    }
    return integer;
}

inline void RegisterGlobalTable(lua_State* state, const char* name, const luaL_Reg* funcs)
{
    lua_newtable(state);
    luaL_register(state, nullptr, funcs);
    lua_setglobal(state, name);
}

[[nodiscard]] inline int TableOptInt(lua_State* state, int table_idx, const char* key,
                                     int fallback = 0)
{
    lua_rawgetfield(state, table_idx, key);
    const int out =
        lua_type(state, -1) == LUA_TNUMBER ? static_cast<int>(lua_tonumber(state, -1)) : fallback;
    lua_pop(state, 1);
    return out;
}

[[nodiscard]] inline std::optional<float> TableOptFloat(lua_State* state, int table_idx,
                                                        const char* key)
{
    lua_rawgetfield(state, table_idx, key);
    std::optional<float> out = std::nullopt;
    if (lua_type(state, -1) == LUA_TNUMBER)
    {
        out = static_cast<float>(lua_tonumber(state, -1));
    }
    lua_pop(state, 1);
    return out;
}

[[nodiscard]] inline std::optional<bool> TableOptBool(lua_State* state, int table_idx,
                                                      const char* key)
{
    lua_rawgetfield(state, table_idx, key);
    std::optional<bool> out = std::nullopt;
    if (lua_type(state, -1) == LUA_TBOOLEAN)
    {
        out = lua_toboolean(state, -1) != 0;
    }
    lua_pop(state, 1);
    return out;
}

struct VmImpl
{
    static constexpr std::size_t kMaxArgs = 8;
    static constexpr int kFourth = 4;
    static constexpr int kFifth = 5;
    static constexpr int kSixth = 6;
    static constexpr int kMaxTransfer = 4096;
    static constexpr std::size_t kMaxWrites = 1024;
    static constexpr std::size_t kMaxStructuredListeners = 64U;

    struct Call
    {
        const char* global = nullptr;
        int ref = LUA_NOREF;
        std::span<const std::int64_t> args{};
        std::optional<std::int64_t> value = std::nullopt;
        const OriginalFunc* original = nullptr;
        std::optional<std::int64_t> result = std::nullopt;
        int type = LUA_TNIL;
        bool flag = false;
    };

    enum class HookHandleKind : std::uint8_t
    {
        Event,
        Filter,
        Func,
        Custom,
        Opcode,
    };

    struct HookHandle
    {
        HookHandleKind kind = HookHandleKind::Event;
        std::string key;
        int opcode = 0;
        int ref = LUA_NOREF;
    };

    struct CustomCall
    {
        int ref = LUA_NOREF;
        std::string_view payload;
    };

    struct Chunk
    {
        const char* name;
        const char* code;
        std::size_t length;
    };

    struct Write
    {
        void* address;
        std::string bytes;
    };

    struct Pending
    {
        std::vector<Write> writes;
        std::vector<std::pair<std::pair<int, int>, int>> counts;
        std::vector<std::pair<std::size_t, int>> settings;

        [[nodiscard]] const int* FindCount(std::pair<int, int> key) const noexcept
        {
            const auto it =
                std::ranges::find_if(counts, [&](const auto& entry) { return entry.first == key; });
            return it == counts.end() ? nullptr : &it->second;
        }

        void SetCount(std::pair<int, int> key, int value)
        {
            for (auto& [k, v] : counts)
            {
                if (k == key)
                {
                    v = value;
                    return;
                }
            }
            counts.emplace_back(key, value);
        }

        [[nodiscard]] const int* FindSetting(std::size_t index) const noexcept
        {
            const auto it = std::ranges::find_if(settings, [&](const auto& entry)
                                                 { return entry.first == index; });
            return it == settings.end() ? nullptr : &it->second;
        }

        void SetSetting(std::size_t index, int value)
        {
            for (auto& [k, v] : settings)
            {
                if (k == index)
                {
                    v = value;
                    return;
                }
            }
            settings.emplace_back(index, value);
        }
    };

    struct StructuredListener
    {
        int handle = 0;
        int ref = LUA_NOREF;
        std::string kind;
        bool active = false;
    };

    explicit VmImpl(const VmConfig& config);
    ~VmImpl();
    VmImpl(const VmImpl&) = delete;
    VmImpl& operator=(const VmImpl&) = delete;

    // Inline core accessors
    [[nodiscard]] bool HasCapability(std::string_view capability) const
    {
        if (capability.empty())
        {
            return true;
        }
        if (capability == kInternalsCapability)
        {
            return m_internals_consent &&
                   std::ranges::any_of(m_capabilities, [capability](const std::string& cap)
                                       { return cap == capability; });
        }
        return std::ranges::any_of(m_capabilities,
                                   [capability](const std::string& cap)
                                   { return cap == capability || cap == kUnrestrictedCapability; });
    }

    [[nodiscard]] bool HasInternal(std::string_view path) const
    {
        return HasCapability(kInternalsCapability) &&
               std::ranges::any_of(
                   m_internals,
                   [path](const std::string& item)
                   { return item == path || item == kUnrestrictedCapability; });
    }

    [[nodiscard]] bool IsDisabled() const noexcept
    {
        return m_limits.max_failures > 0 && m_failures >= m_limits.max_failures;
    }

    void NotifyHooksChanged() const
    {
        if (m_hooks_changed)
        {
            m_hooks_changed();
        }
    }

    [[nodiscard]] const SpecCopy* FindSpec(std::string_view api) const
    {
        const auto it = m_specs.find(api);
        return it == m_specs.end() ? nullptr : &it->second;
    }

    [[nodiscard]] bool SpecMatches(std::string_view api, HookKind kind) const
    {
        if (m_specs.empty())
        {
            return true;
        }
        const SpecCopy* spec = FindSpec(api);
        return spec != nullptr && spec->kind == kind;
    }

    [[nodiscard]] DataStageState& ActiveDataStage() noexcept
    {
        return m_data_stage != nullptr ? *m_data_stage : m_own_data_stage;
    }

    [[nodiscard]] const DataStageState& ActiveDataStage() const noexcept
    {
        return m_data_stage != nullptr ? *m_data_stage : m_own_data_stage;
    }

    static VmImpl& Self(lua_State* state)
    {
        return *static_cast<VmImpl*>(lua_callbacks(state)->userdata);
    }

    // Core lifecycle, sandbox, and record helpers (vm.cpp)
    static void* Allocate(void* context, void* block, std::size_t previous, std::size_t requested);
    static void Interrupt(lua_State* state, int gc);
    void Stage(std::function<void()> commit);
    static int Invoke(lua_State* state);
    std::expected<void, std::string> Protected(lua_CFunction function, void* context);
    void ReportError(std::string_view message);

    template <class F>
    std::expected<void, std::string> Transaction(lua_CFunction function, void* context,
                                                 const OriginalFunc* original, F validate)
    {
        if (m_depth >= m_limits.max_depth || IsDisabled())
        {
            return std::unexpected(
                m_depth >= m_limits.max_depth
                    ? "nested callback limit exceeded"
                    : std::format("disabled after {} failures", m_limits.max_failures));
        }
        ++m_depth;
        auto outer = std::exchange(m_staged, std::exchange(m_load_actions, {}));
        auto writes = std::exchange(m_pending, std::exchange(m_load_writes, {}));
        const bool overflow = std::exchange(m_overflow, false);
        const auto* previous = std::exchange(m_active_original, original);
        const auto remaining = std::exchange(m_interrupts_left, m_limits.interrupts);
        auto result = Protected(function, context);
        m_active_original = previous;
        m_interrupts_left = remaining;
        if (result)
        {
            result = validate();
        }
        if (m_overflow)
        {
            result = std::unexpected("action budget exceeded");
        }
        auto staged = std::exchange(m_staged, std::move(outer));
        m_overflow = overflow;
        std::swap(writes, m_pending);
        if (result && m_defer)
        {
            m_load_actions = std::move(staged);
            m_load_writes = std::move(writes);
        }
        else if (result)
        {
            Commit(writes);
            for (auto& action : staged)
            {
                action();
            }
        }
        else
        {
            ReportError(result.error());
        }
        --m_depth;
        return result;
    }

    void RegisterHostTables(lua_State* state) const;
    static int Open(lua_State* state);
    static int OpenThread(lua_State* state);
    static int RunChunk(lua_State* state);
    static int LoadModule(lua_State* state);
    std::expected<void, std::string> CompileAndRun(std::string_view chunk, std::string_view source,
                                                   bool module = false);
    std::expected<void, std::string> Dispatch(Call& call, std::string_view api,
                                              std::int64_t low = INT32_MIN,
                                              std::int64_t high = INT32_MAX, bool pre = false,
                                              bool post = false);
    std::expected<void, std::string>
    LoadHelperModules(const std::map<std::string, std::string>* scripts);
    std::expected<void, std::string> Extensions(const VmConfig& config);
    static int Integer(lua_State* state, int index, int low = INT32_MIN, int high = INT32_MAX);
    static const char* Text(lua_State* state, int index);
    void Read(void* dst, const void* source, std::size_t size) const;
    void Queue(lua_State* state, void* address, const void* bytes, std::size_t size);
    void Commit(const Pending& pending) const;
    static ModRecord& View(lua_State* state);
    static double DecodeFieldNumber(const ModField& field, std::uint32_t value) noexcept;

    // Hooks, mods, RNG, data stage, and prototypes (vm_api_hooks.cpp)
    void RegisterModsOnThread(lua_State* thread);
    static void RegisterDataRawAndStage(lua_State* state);
    void SyncDataStageGlobal();
    void DeliverCustomImpl(std::string_view event, std::string_view payload);
    static int LuaDataHas(lua_State* state);
    static int LuaDataOverride(lua_State* state);
    static int LuaDataExtend(lua_State* state);
    static int LuaDataTableInfo(lua_State* state);
    static int LuaDataStage(lua_State* state);
    static int LuaProtoGet(lua_State* state);
    static int LuaProtoSet(lua_State* state);

    // Render overrides, events, haptics, weather, particles (vm_api_render.cpp)
    static void RegisterRenderAndEffectsTables(lua_State* state);

    // Game, host, entities, battle, records, UI, menu, text (vm_api_game.cpp)
    static void RegisterCoreHostTables(lua_State* state);
    static void RegisterPlatformHostTables(lua_State* state);
    static void RegisterGameSubtables(lua_State* state);
    static int RegisterExtensions(lua_State* state);
    void PushSettingsTable(lua_State* state) const;
    static int LuaInternalsHas(lua_State* state);
    static int LuaOriginalTrampoline(lua_State* state);
    static int SyncSetting(lua_State* state);

    // Data members
    const ModRecords* m_records = nullptr;
    const ExtendedSdkOps* m_extended = nullptr;
    ModRecord m_view{};
    Pending m_pending;
    Pending m_load_writes;
    std::vector<std::function<void()>> m_load_actions;
    bool m_defer = false;
    unsigned m_depth = 0;
    bool m_overflow = false;
    MenuBindings m_menu;
    Vm::Catalog m_text;
    std::function<std::string_view(std::string_view)> m_lookup;
    bool (*m_valid_text)(std::string_view, std::string_view) = nullptr;
    std::string m_id;
    Limits m_limits;
    IModActions* m_actions = nullptr;
    std::array<StructuredListener, kMaxStructuredListeners> m_structured_listeners{};
    std::size_t m_structured_listener_count = 0U;
    std::size_t m_events_dispatched_this_frame = 0U;
    int m_next_event_handle = 1;
    std::uint64_t m_rng_state = 1U;
    std::uint64_t m_rng_base_seed = 1U;
    StringMap<Xoshiro256PlusPlus> m_domain_rngs;
    StringMap<std::vector<int>> m_custom_events;
    Vm::CustomEventCallback m_custom_callback;
    Vm::HooksChangedCallback m_hooks_changed;
    Vm::RuntimeQueriesCallback m_runtime_queries;
    Vm::ExportCallCallback m_export_call;
    unsigned m_custom_depth = 0U;
    bool m_internals_consent = false;
    bool m_in_data_stage = false;
    DataStageState* m_data_stage = nullptr;
    DataStageState m_own_data_stage{};
    std::string m_stage = "control";
    bool m_mem_failed = false;
    std::size_t m_heap_used = 0;
    std::uint32_t m_interrupts_left = 0;
    int m_failures = 0;
    int m_next_handle = 1;
    int m_next_callback_id = 1;
    ankerl::unordered_dense::map<int, HookHandle> m_handles;
    ankerl::unordered_dense::map<int, int> m_callbacks;
    StringMap<int> m_exports;
    int m_storage_ref = LUA_NOREF;
    int m_settings_ref = LUA_NOREF;
    int m_original_ref = LUA_NOREF;
    const OriginalFunc* m_active_original = nullptr;
    std::vector<std::string> m_capabilities;
    std::vector<std::string> m_internals;
    std::vector<std::pair<std::string, SettingValue>> m_settings;
    StringMap<SpecCopy> m_specs;
    StringMap<std::vector<int>> m_events;
    StringMap<std::vector<int>> m_filters;
    StringMap<FuncRefs> m_funcs;
    StringMap<bool> m_toggles;
    StringMap<std::int64_t> m_caps;
    ankerl::unordered_dense::map<int, std::vector<int>> m_script_opcodes;
    StringMap<std::vector<RowOverride>> m_data_overrides;
    std::vector<std::function<void()>> m_staged;
    lua_State* m_state = nullptr;
    lua_State* m_thread = nullptr;
    bool m_in_load = false;
};

struct Vm::Impl final : VmImpl
{
    using VmImpl::VmImpl;
};

} // namespace modding
