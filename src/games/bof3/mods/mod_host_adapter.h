#pragma once

#include "mod/mod_api.h"
#include "sdk/hooks/bof3_hook_abi.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace modding
{
class IModRuntime;
struct HookSpec;
struct PrototypeChange;
struct ScriptBridge;
} // namespace modding

namespace bof3
{

const modding::ScriptBridge& ScriptServices();

class ModHostAdapter final
{
public:
    explicit ModHostAdapter(modding::IModRuntime& runtime);
    ~ModHostAdapter();

    ModHostAdapter(const ModHostAdapter&) = delete;
    ModHostAdapter& operator=(const ModHostAdapter&) = delete;

    [[nodiscard]] static std::vector<modding::HookSpec> BuildSpecs();

    [[nodiscard]] const ModHost* Host() const noexcept { return &m_host; }

    bool Install() noexcept;
    void Uninstall() noexcept;

    Bof3HookResult DispatchGeneric(const Bof3HookEvent& event, Bof3HookPayload& payload);
    static Bof3HookResult OnGenericDispatch(void* registry, const Bof3HookEvent* event,
                                            Bof3HookPayload* payload);

private:
    enum class FilterRole : std::uint8_t
    {
        None = 0,
        ExpRecipient,
        MasterLevels,
        Damage,
        StealChance,
    };

    [[nodiscard]] FilterRole RoleForHook(std::uint16_t id) const noexcept;

    static std::int64_t OnFilter(void* context, const ModHook* hook, std::int64_t value,
                                 const std::int64_t* args, std::int64_t low, std::int64_t high);
    static int OnNotify(void* context, const ModHook* hook, const std::int64_t* args);
    static void OnReject(void* context, const ModHook* hook, std::int64_t result);
    static std::uint32_t OnRows(void* context, std::uint16_t row, const ModRowOverride** out);
    static void OnRejectRows(void* context, std::uint16_t row);
    static int OnFuncCall(void* context, const ModHook* hook, std::int32_t* out_ret,
                          const std::int64_t* args);
    static int OnToggle(void* context, const ModHook* hook);
    static void* OnTableBase(void* context, const char* name, const volatile void* default_base);
    static std::int64_t OnCap(void* context, const char* name, std::int64_t default_val);
    static ModOverlayFn OnOverlayDispatch(void* context, int overlay_id, ModOverlayFn fn);
    static int OnScriptOpcode(void* context, void* ctx, int op);
    static int OnEmiLoadEntry(void* context, std::uint32_t load_arg, std::uint32_t first_word,
                              std::uint32_t bytes_left);

    [[nodiscard]] int ValueHookId(std::uint16_t id) const noexcept;
    [[nodiscard]] int EventHookId(std::uint16_t id) const noexcept;
    [[nodiscard]] int FuncHookId(std::uint16_t id) const noexcept;
    void OnPrototypeChanged(const modding::PrototypeChange& change);
    void SyncAllPrototypes();

    modding::IModRuntime& m_runtime;
    ModHost m_host{};
    std::vector<FilterRole> m_filter_roles;
    std::vector<int> m_value_hook_ids;
    std::vector<int> m_event_hook_ids;
    std::vector<int> m_func_hook_ids;
    int m_damage_event_id = -1;
    int m_steal_event_id = -1;
    int m_overlay_dispatch_id = -1;
    int m_emi_load_entry_id = -1;
    std::vector<const ModTable*> m_tables_by_row;
    std::map<std::uint16_t, std::vector<ModRowOverride>> m_row_views;
    std::map<std::string, std::vector<std::uint8_t>, std::less<>> m_expanded_tables;
    std::uint64_t m_proto_sub_handle = 0U;
    bool m_installed = false;
};

}
