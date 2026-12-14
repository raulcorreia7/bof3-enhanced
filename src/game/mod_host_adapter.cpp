#include "game/mod_host_adapter.h"

#include "game/data_tables.h"
#include "game/mod_dispatch.h"
#include "game/mod_hook_table.h"

#include "features/mods/v1/runtime.h"
#include "features/mods/v1/vm.h"
#include "mod/mod_api_v1.h"

#include <cstdint>
#include <span>
#include <vector>

namespace game
{

CModHostAdapter::CModHostAdapter(modding::v1::CModRuntime& runtime) noexcept : m_runtime(runtime)
{
    m_host = ModHost{
        .version = MOD_HOST_VERSION,
        .size = static_cast<std::uint32_t>(sizeof(ModHost)),
        .context = this,
        .filter = &OnFilter,
        .notify = &OnNotify,
        .reject = &OnReject,
        .rows = &OnRows,
        .reject_rows = &OnRejectRows,
        .func_call = &OnFuncCall,
        .toggle = &OnToggle,
    };
}

CModHostAdapter::~CModHostAdapter()
{
    Uninstall();
}

std::vector<modding::v1::HookSpec> CModHostAdapter::BuildSpecs()
{
    std::vector<modding::v1::HookSpec> specs;
    specs.reserve(kModHooks.size() + kModFuncs.size() + kModFixes.size() + kModFeatures.size() +
                  kModTables.size());
    for (const ModHook& hook : kModHooks)
    {
        specs.push_back(modding::v1::HookSpec{
            .api = hook.api,
            .kind = hook.kind == MOD_HOOK_EVENT ? modding::v1::HookKind::Event
                                                : modding::v1::HookKind::Value,
            .cancel = hook.cancel != 0U,
        });
    }
    for (const ModHook& func : kModFuncs)
    {
        specs.push_back(modding::v1::HookSpec{
            .api = func.api,
            .kind = modding::v1::HookKind::Func,
        });
    }
    for (const ModHook& fix : kModFixes)
    {
        specs.push_back(modding::v1::HookSpec{
            .api = fix.api,
            .kind = modding::v1::HookKind::Fix,
        });
    }
    for (const ModHook& feature : kModFeatures)
    {
        specs.push_back(modding::v1::HookSpec{
            .api = feature.api,
            .kind = modding::v1::HookKind::Feature,
        });
    }
    for (const ModTable& table : kModTables)
    {
        const DataTable* dt = DataTables_Find(table.row);
        specs.push_back(modding::v1::HookSpec{
            .api = table.api,
            .kind = modding::v1::HookKind::Table,
            .row_size = dt != nullptr ? dt->size : 0U,
            .row_count = dt != nullptr ? dt->count : 0U,
        });
    }
    return specs;
}

bool CModHostAdapter::Install() noexcept
{
    if (!SetModHost(&m_host))
    {
        return false;
    }
    m_installed = true;
    return true;
}

void CModHostAdapter::Uninstall() noexcept
{
    if (m_installed && InstalledModHost() == &m_host)
    {
        SetModHost(nullptr);
    }
    m_installed = false;
}

std::int64_t CModHostAdapter::OnFilter(void* context, const ModHook* hook, std::int64_t value,
                                       const std::int64_t* args, std::int64_t low,
                                       std::int64_t high)
{
    auto& self = *static_cast<CModHostAdapter*>(context);
    const std::span<const std::int64_t> arg_span(args, hook->argc);
    return self.m_runtime.Filter(hook->api, value, arg_span, low, high);
}

int CModHostAdapter::OnNotify(void* context, const ModHook* hook, const std::int64_t* args)
{
    auto& self = *static_cast<CModHostAdapter*>(context);
    const std::span<const std::int64_t> arg_span(args, hook->argc);
    return self.m_runtime.Notify(hook->api, arg_span, hook->cancel != 0U) ? 1 : 0;
}

void CModHostAdapter::OnReject([[maybe_unused]] void* context, [[maybe_unused]] const ModHook* hook,
                               [[maybe_unused]] std::int64_t result)
{
}

std::uint32_t CModHostAdapter::OnRows(void* context, std::uint16_t row, const ModRowOverride** out)
{
    auto& self = *static_cast<CModHostAdapter*>(context);
    const ModTable* found = nullptr;
    for (const ModTable& table : kModTables)
    {
        if (table.row == row)
        {
            found = &table;
            break;
        }
    }
    if (found == nullptr)
    {
        return 0;
    }
    const auto rows = self.m_runtime.Rows(found->api);
    if (rows.empty())
    {
        return 0;
    }
    auto& cache = self.m_row_views[row];
    cache.clear();
    cache.reserve(rows.size());
    for (const modding::v1::RowOverride& entry : rows)
    {
        cache.push_back(ModRowOverride{
            .bytes = entry.bytes.data(),
            .index = entry.index,
            .size = static_cast<std::uint16_t>(entry.bytes.size()),
        });
    }
    *out = cache.data();
    return static_cast<std::uint32_t>(cache.size());
}

void CModHostAdapter::OnRejectRows([[maybe_unused]] void* context,
                                   [[maybe_unused]] std::uint16_t row)
{
}

int CModHostAdapter::OnFuncCall(void* context, const ModHook* hook, std::int32_t* out_ret,
                                const std::int64_t* args)
{
    auto& self = *static_cast<CModHostAdapter*>(context);
    const std::span<const std::int64_t> arg_span(args, hook->argc);
    const auto result = self.m_runtime.FuncCall(hook->api, arg_span);
    if (!result.handled)
    {
        return 0;
    }
    if (out_ret != nullptr)
    {
        *out_ret = result.value;
    }
    return 1;
}

int CModHostAdapter::OnToggle(void* context, const ModHook* hook)
{
    const auto& self = *static_cast<const CModHostAdapter*>(context);
    return self.m_runtime.Toggle(hook->api);
}

}
