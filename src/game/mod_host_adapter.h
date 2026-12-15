#pragma once

#include "features/mods/v1/runtime.h"
#include "features/mods/v1/vm.h"
#include "mod/mod_api_v1.h"

#include <cstdint>
#include <map>
#include <vector>

namespace game
{

const modding::v1::ScriptBridge& ScriptServices();

class CModHostAdapter final
{
public:
    explicit CModHostAdapter(modding::v1::IModRuntime& runtime);
    ~CModHostAdapter();

    CModHostAdapter(const CModHostAdapter&) = delete;
    CModHostAdapter& operator=(const CModHostAdapter&) = delete;

    [[nodiscard]] static std::vector<modding::v1::HookSpec> BuildSpecs();

    [[nodiscard]] const ModHost* Host() const noexcept { return &m_host; }

    bool Install() noexcept;
    void Uninstall() noexcept;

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

    modding::v1::IModRuntime& m_runtime;
    ModHost m_host{};
    std::vector<FilterRole> m_filter_roles;
    std::vector<const ModTable*> m_tables_by_row;
    std::map<std::uint16_t, std::vector<ModRowOverride>> m_row_views;
    bool m_installed = false;
};

}
