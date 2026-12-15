#include "game/mod_host_adapter.h"

#include "console/bus/address_space.h"
#include "game/data_tables.h"
#include "game/mod_dispatch.h"
#include "game/mod_hook_table.h"
#include "game/mod_records.h"

#include "base/log.h"
#include "features/mods/v1/runtime.h"
#include "features/mods/v1/vm.h"
#include "mod/mod_api_v1.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace game
{

CModHostAdapter::CModHostAdapter(modding::v1::IModRuntime& runtime) noexcept : m_runtime(runtime)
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
    const std::string_view api = hook->api;
    if (api == "party.exp_recipient" && Bof3ModLocked(static_cast<int>(args[0])) != 0)
    {
        return 0;
    }
    if (api == "party.master_levels")
    {
        const int levels = Bof3ModLesson(static_cast<int>(args[0]), static_cast<int>(args[1]));
        if (levels != 0)
        {
            value = levels;
        }
    }
    const auto result = self.m_runtime.Filter(api, value, arg_span, low, high);
    if (api == "battle.damage" || api == "battle.steal_chance")
    {
        std::array<std::int64_t, MOD_HOOK_MAX_ARGS + 1> event{result};
        std::ranges::copy(arg_span, event.begin() + 1);
        (void)self.m_runtime.Notify(api == "battle.damage" ? "damage" : "steal",
                                    std::span(event).first(arg_span.size() + 1), false);
    }
    return result;
}

int CModHostAdapter::OnNotify(void* context, const ModHook* hook, const std::int64_t* args)
{
    auto& self = *static_cast<CModHostAdapter*>(context);
    const std::span<const std::int64_t> arg_span(args, hook->argc);
    return self.m_runtime.Notify(hook->api, arg_span, hook->cancel != 0U) ? 1 : 0;
}

void CModHostAdapter::OnReject([[maybe_unused]] void* context, const ModHook* hook,
                               std::int64_t result)
{
    core::Log::Warn("mods", "hook={} rejected result={} (check range or cancellation support)",
                    hook->api, result);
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

void CModHostAdapter::OnRejectRows([[maybe_unused]] void* context, std::uint16_t row)
{
    core::Log::Warn("mods", "table={} rejected rows (check index, byte size and stock entries)",
                    row);
}

int CModHostAdapter::OnFuncCall(void* context, const ModHook* hook, std::int32_t* out_ret,
                                const std::int64_t* args)
{
    auto& self = *static_cast<CModHostAdapter*>(context);
    const std::span<const std::int64_t> arg_span(args, hook->argc);
    if (!self.m_runtime.HasFunc(hook->api))
    {
        return 0;
    }
    modding::v1::OriginalFunc original;
    std::optional<std::int32_t> called;
    if (Bof3ModOriginal(hook->id, nullptr))
    {
        original = [&](auto)
        {
            if (!called)
            {
                called = Bof3ModOriginal(hook->id, args);
            }
            return called.value();
        };
    }
    auto result = self.m_runtime.FuncCall(hook->api, arg_span, original);
    if (!result.handled && called)
    {
        result = {true, called.value()};
    }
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

namespace
{
bool BindScripts(modding::v1::IModRuntime* runtime)
{
    static std::unique_ptr<CModHostAdapter> s_adapter;
    s_adapter.reset();
    if (runtime == nullptr)
    {
        Bof3ModReset();
        return true;
    }
    s_adapter = std::make_unique<CModHostAdapter>(*runtime);
    if (!s_adapter->Install())
    {
        s_adapter.reset();
        return false;
    }
    for (const auto& table : kModTables)
    {
        DataTables_Apply(s_adapter->Host(), DataTables_Find(table.row));
    }
    return true;
}

std::uint32_t Symbol(const char* name)
{
    for (const auto& table : kModTables)
    {
        const auto* data = DataTables_Find(table.row);
        if (data != nullptr && std::string_view(name) == table.symbol && data->valid == nullptr)
        {
            auto address = psx::PackableGuestAddress(data->base);
            const auto length = static_cast<std::size_t>(data->count) * data->size;
            if (!psx::FitsSnapshotRegion(address, length))
            {
                psx::RegisterResidentRegion(static_cast<std::uint8_t*>(data->base), length);
                address = psx::PackableGuestAddress(data->base);
            }
            if (psx::FitsSnapshotRegion(address, length) && psx::HostPointer(address) == data->base)
            {
                return address;
            }
        }
    }
    return 0;
}

std::uint8_t* ScriptMemory(std::uint32_t address, std::uint32_t size)
{
    if (!psx::FitsSnapshotRegion(address, size))
    {
        return nullptr;
    }
    if (psx::InRam(address) && address - psx::kRamBase < psx::LowGuestRam().size())
    {
        return psx::HostPointer(address);
    }
    for (const auto& table : kModTables)
    {
        const auto* data = DataTables_Find(table.row);
        if (data == nullptr || data->valid != nullptr)
        {
            continue;
        }
        const auto start = Symbol(table.symbol);
        const auto length = data->size * data->count;
        if (start != 0 && address >= start && size <= length && address - start <= length - size)
        {
            return psx::HostPointer(address);
        }
    }
    return nullptr;
}
}

const modding::v1::ScriptBridge& ScriptServices()
{
    static const modding::v1::ScriptBridge s_bridge{
        &CModHostAdapter::BuildSpecs,
        &BindScripts,
        {&Bof3ModView, &Bof3ModInventory, &Bof3ModCommand, &Symbol, &ScriptMemory},
        []
        {
            constexpr std::size_t kFacts = 6;
            std::array<int, kFacts> values{};
            Bof3ModVictory(values.data());
            const auto [fallen, wounded, turns, battles, enemies, party] = values;
            return modding::v1::VictoryFacts{fallen, wounded, turns, battles, enemies, party};
        }};
    return s_bridge;
}
}
