#include "game/mod_host_adapter.h"

#include "console/bus/address_space.h"
#include "game/data_tables.h"
#include "game/hooks.h"
#include "game/mod_dispatch.h"
#include "game/mod_hook_table.h"
#include "game/mod_records.h"

#include "api/hooks/bof3_hook_abi.h"
#include "base/log.h"
#include "features/mods/v1/runtime.h"
#include "features/mods/v1/vm.h"
#include "mod/mod_api_v1.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace game
{

namespace
{
template <typename Range>
void AppendHookKindSpecs(std::vector<modding::v1::HookSpec>& specs, const Range& items,
                         modding::v1::HookKind kind)
{
    for (const ModHook& item : items)
    {
        specs.push_back(modding::v1::HookSpec{.api = item.api, .kind = kind});
    }
}

void AppendTableSpecs(std::vector<modding::v1::HookSpec>& specs)
{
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
}

void PopulateTablesByRow(std::vector<const ModTable*>& tables_by_row)
{
    std::size_t max_row = 0U;
    for (const ModTable& table : kModTables)
    {
        max_row = std::max<std::size_t>(max_row, static_cast<std::size_t>(table.row) + 1U);
    }
    tables_by_row.assign(max_row, nullptr);
    for (const ModTable& table : kModTables)
    {
        tables_by_row[table.row] = &table;
    }
}

Bof3HookResult DispatchGenericFilter(modding::v1::IModRuntime& runtime, std::string_view api,
                                     std::span<const std::int64_t> args, Bof3HookPayload& payload)
{
    const std::int64_t low =
        payload.has_range != 0U ? payload.min_value : std::numeric_limits<std::int64_t>::min();
    const std::int64_t high =
        payload.has_range != 0U ? payload.max_value : std::numeric_limits<std::int64_t>::max();
    const std::int64_t next = runtime.Filter(api, payload.value, args, low, high);
    if (next == payload.value)
    {
        return BOF3_HOOK_CONTINUE;
    }
    payload.value = next;
    return BOF3_HOOK_MODIFY;
}
} // namespace

CModHostAdapter::CModHostAdapter(modding::v1::IModRuntime& runtime) : m_runtime(runtime)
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
        .table_base = &OnTableBase,
        .cap = &OnCap,
        .overlay_dispatch = &OnOverlayDispatch,
        .script_opcode = &OnScriptOpcode,
        .emi_load_entry = &OnEmiLoadEntry,
    };
    m_filter_roles.assign(kModHookIndex.size(), FilterRole::None);
    constexpr std::size_t kFilterRoleCount = 4U;
    constexpr std::array<std::pair<std::string_view, FilterRole>, kFilterRoleCount> kRoles{{
        {"party.exp_recipient", FilterRole::ExpRecipient},
        {"party.master_levels", FilterRole::MasterLevels},
        {"battle.damage", FilterRole::Damage},
        {"battle.steal_chance", FilterRole::StealChance},
    }};
    for (const ModHook& hook : kModHooks)
    {
        if (const auto* const it =
                std::ranges::find(kRoles, std::string_view(hook.api),
                                  &std::pair<std::string_view, FilterRole>::first);
            hook.id < m_filter_roles.size() && it != kRoles.end())
        {
            m_filter_roles[hook.id] = it->second;
        }
    }
    PopulateTablesByRow(m_tables_by_row);
}

CModHostAdapter::FilterRole CModHostAdapter::RoleForHook(std::uint16_t id) const noexcept
{
    return id < m_filter_roles.size() ? m_filter_roles[id] : FilterRole::None;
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
    AppendHookKindSpecs(specs, kModFuncs, modding::v1::HookKind::Func);
    AppendHookKindSpecs(specs, kModFixes, modding::v1::HookKind::Fix);
    AppendHookKindSpecs(specs, kModFeatures, modding::v1::HookKind::Feature);
    AppendTableSpecs(specs);
    specs.push_back({.api = "overlay.dispatch", .kind = modding::v1::HookKind::Event});
    specs.push_back(
        {.api = "emi.load_entry", .kind = modding::v1::HookKind::Event, .cancel = true});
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

Bof3HookResult CModHostAdapter::DispatchGeneric(const Bof3HookEvent& event,
                                                Bof3HookPayload& payload)
{
    if (IsVanillaMode() || event.abi_version != BOF3_HOOK_ABI_VERSION || event.name == nullptr)
    {
        return BOF3_HOOK_CONTINUE;
    }
    const char* canonical = Bof3HookToRuntimeName(event.name);
    const std::string_view api = canonical != nullptr ? canonical : event.name;
    if ((event.flags & BOF3_HOOK_FLAG_CUSTOM) != 0U)
    {
        const auto* ptr = static_cast<const char*>(payload.user_data);
        m_runtime.EmitCustom(api, ptr != nullptr ? std::string_view(ptr, payload.user_size)
                                                 : std::string_view{});
        return BOF3_HOOK_CONTINUE;
    }
    const std::span<const std::int64_t> args(
        payload.args, std::min<std::size_t>(payload.argc, BOF3_HOOK_MAX_ARGS));
    const bool cancelable = (event.flags & BOF3_HOOK_FLAG_CANCELABLE) != 0U;
    if ((event.flags & BOF3_HOOK_FLAG_INTERCEPTOR) != 0U && !cancelable)
    {
        return DispatchGenericFilter(m_runtime, api, args, payload);
    }
    if ((event.flags & (BOF3_HOOK_FLAG_EVENT | BOF3_HOOK_FLAG_CANCELABLE)) != 0U &&
        m_runtime.Notify(api, args, cancelable))
    {
        return BOF3_HOOK_CANCEL;
    }
    return BOF3_HOOK_CONTINUE;
}

Bof3HookResult CModHostAdapter::OnGenericDispatch(void* registry, const Bof3HookEvent* event,
                                                  Bof3HookPayload* payload)
{
    if (registry == nullptr || event == nullptr || payload == nullptr)
    {
        return BOF3_HOOK_ERROR;
    }
    return static_cast<CModHostAdapter*>(registry)->DispatchGeneric(*event, *payload);
}

Bof3HookRegistryApi CModHostAdapter::GenericApi() noexcept
{
    Bof3HookRegistryApi api = GenericHookRegistryApi();
    api.registry = this;
    api.dispatch = &OnGenericDispatch;
    return api;
}

std::int64_t CModHostAdapter::OnFilter(void* context, const ModHook* hook, std::int64_t value,
                                       const std::int64_t* args, std::int64_t low,
                                       std::int64_t high)
{
    auto& self = *static_cast<CModHostAdapter*>(context);
    const std::span<const std::int64_t> arg_span(args, hook->argc);
    const FilterRole role = self.RoleForHook(hook->id);
    if (role == FilterRole::ExpRecipient && ModLocked(static_cast<int>(args[0])) != 0)
    {
        return 0;
    }
    if (role == FilterRole::MasterLevels)
    {
        const int levels = ModLesson(static_cast<int>(args[0]), static_cast<int>(args[1]));
        if (levels != 0)
        {
            value = levels;
        }
    }
    const auto result = self.m_runtime.Filter(hook->api, value, arg_span, low, high);
    if (role == FilterRole::Damage || role == FilterRole::StealChance)
    {
        std::array<std::int64_t, MOD_HOOK_MAX_ARGS + 1> event{result};
        std::ranges::copy(arg_span, event.begin() + 1);
        (void)self.m_runtime.Notify(role == FilterRole::Damage ? "damage" : "steal",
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
    if (row >= self.m_tables_by_row.size() || self.m_tables_by_row[row] == nullptr)
    {
        return 0;
    }
    const auto rows = self.m_runtime.Rows(self.m_tables_by_row[row]->api);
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

namespace
{
std::int32_t InvokeOriginalWithArgs(const ModHook& hook, const std::int64_t* base_args,
                                    std::span<const std::int64_t> call_args)
{
    std::array<std::int64_t, MOD_HOOK_MAX_ARGS> forwarded{};
    const std::size_t count = std::min<std::size_t>(hook.argc, MOD_HOOK_MAX_ARGS);
    for (std::size_t i = 0U; i < count; ++i)
    {
        forwarded[i] = i < call_args.size() ? call_args[i] : base_args[i];
    }
    return ModOriginal(hook.id, forwarded.data());
}
} // namespace

int CModHostAdapter::OnFuncCall(void* context, const ModHook* hook, std::int32_t* out_ret,
                                const std::int64_t* args)
{
    auto& self = *static_cast<CModHostAdapter*>(context);
    if (!self.m_runtime.HasFunc(hook->api))
    {
        return 0;
    }
    modding::v1::OriginalFunc original;
    std::optional<std::int32_t> called;
    if (ModOriginal(hook->id, nullptr) != 0)
    {
        original = [&](std::span<const std::int64_t> call_args)
        {
            const std::int32_t value = InvokeOriginalWithArgs(*hook, args, call_args);
            called = value;
            return value;
        };
    }
    auto result = self.m_runtime.FuncCall(
        hook->api, std::span<const std::int64_t>(args, hook->argc), original);
    if (!result.handled && called)
    {
        result = {true, *called};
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
struct TableBase
{
    std::string_view name;
    const ModTable* table;
};

constexpr std::string_view kDataPrefix = "data.";
constexpr auto kTableBases = []
{
    constexpr auto kIsData = [](const ModTable& table)
    { return std::string_view(table.api).starts_with(kDataPrefix); };
    std::array<TableBase, std::ranges::count_if(kModTables, kIsData)> bindings{};
    std::size_t index = 0;
    for (const ModTable& table : kModTables)
    {
        if (kIsData(table))
        {
            // Only the native spells hook differs from its generated data API suffix.
            const std::string_view api(table.api);
            const auto name = api.substr(kDataPrefix.size());
            bindings[index++] = {name == "abilities" ? "spells" : name, &table};
        }
    }
    return bindings;
}();

const ModTable* TableForHookBaseName(std::string_view name) noexcept
{
    for (const auto& binding : kTableBases)
    {
        if (binding.name == name)
        {
            return binding.table;
        }
    }
    return nullptr;
}

std::size_t ExpandedRowCount(const DataTable& dt, std::span<const modding::v1::RowOverride> rows)
{
    std::size_t max_count = dt.count;
    for (const modding::v1::RowOverride& entry : rows)
    {
        if (entry.bytes.size() != dt.size)
        {
            continue;
        }
        if (dt.valid != nullptr && dt.valid(entry.bytes.data()) == 0)
        {
            return 0U;
        }
        max_count = std::max<std::size_t>(max_count, static_cast<std::size_t>(entry.index) + 1U);
    }
    return max_count > dt.count ? max_count : 0U;
}

std::vector<std::uint8_t> BuildExpandedTable(const DataTable& dt,
                                             std::span<const modding::v1::RowOverride> rows)
{
    const std::size_t max_count = ExpandedRowCount(dt, rows);
    if (max_count == 0U)
    {
        return {};
    }
    std::vector<std::uint8_t> expanded(max_count * dt.size, 0U);
    std::memcpy(expanded.data(), dt.base, static_cast<std::size_t>(dt.count) * dt.size);
    for (const modding::v1::RowOverride& entry : rows)
    {
        if (entry.bytes.size() == dt.size && entry.index < max_count)
        {
            std::memcpy(expanded.data() + (static_cast<std::size_t>(entry.index) * dt.size),
                        entry.bytes.data(), dt.size);
        }
    }
    return expanded;
}
} // namespace

void* CModHostAdapter::OnTableBase(void* context, const char* name,
                                   const volatile void* default_base)
{
    auto& self = *static_cast<CModHostAdapter*>(context);
    auto* fallback = const_cast<void*>(default_base);
    if (name == nullptr)
    {
        return fallback;
    }
    const std::string_view key(name);
    if (const auto cached = self.m_expanded_tables.find(key);
        cached != self.m_expanded_tables.end())
    {
        return cached->second.empty() ? fallback : cached->second.data();
    }
    const ModTable* table = TableForHookBaseName(key);
    if (table == nullptr)
    {
        return fallback;
    }
    const auto rows = self.m_runtime.Rows(table->api);
    const DataTable* dt = rows.empty() ? nullptr : DataTables_Find(table->row);
    if (dt == nullptr || dt->size == 0U || dt->base == nullptr)
    {
        return fallback;
    }
    std::vector<std::uint8_t> expanded = BuildExpandedTable(*dt, rows);
    if (expanded.empty())
    {
        return fallback;
    }
    auto [it, inserted] = self.m_expanded_tables.emplace(std::string(key), std::move(expanded));
    return it->second.data();
}

std::int64_t CModHostAdapter::OnCap(void* context, const char* name, std::int64_t default_val)
{
    const auto& self = *static_cast<const CModHostAdapter*>(context);
    return name != nullptr ? self.m_runtime.Cap(name, default_val) : default_val;
}

ModOverlayFn CModHostAdapter::OnOverlayDispatch(void* context, int overlay_id, ModOverlayFn fn)
{
    auto& self = *static_cast<CModHostAdapter*>(context);
    const std::array<std::int64_t, 1> args{overlay_id};
    (void)self.m_runtime.Notify("overlay.dispatch", args, false);
    return fn;
}

int CModHostAdapter::OnScriptOpcode(void* context, void* ctx, int op)
{
    auto& self = *static_cast<CModHostAdapter*>(context);
    const std::uint32_t addr = ctx != nullptr ? psx::PackableGuestAddress(ctx) : 0U;
    return self.m_runtime.ScriptOpcode(op, addr) ? 1 : 0;
}

int CModHostAdapter::OnEmiLoadEntry(void* context, std::uint32_t load_arg, std::uint32_t first_word,
                                    std::uint32_t bytes_left)
{
    auto& self = *static_cast<CModHostAdapter*>(context);
    const std::array<std::int64_t, 3> args{load_arg, first_word, bytes_left};
    return self.m_runtime.Notify("emi.load_entry", args, true) ? 1 : 0;
}

namespace
{
bool BindScripts(modding::v1::IModRuntime* runtime)
{
    static std::unique_ptr<CModHostAdapter> s_adapter;
    s_adapter.reset();
    if (runtime == nullptr)
    {
        ModReset();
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
    core::Log::Debug("mods", "bound script host adapter (tables={})", kModTables.size());
    return true;
}

std::uint32_t RegisterGlobalAddr(void* base, std::size_t length)
{
    auto address = psx::PackableGuestAddress(base);
    if (!psx::FitsSnapshotRegion(address, length))
    {
        psx::RegisterResidentRegion(static_cast<std::uint8_t*>(base), length);
        address = psx::PackableGuestAddress(base);
    }
    return (psx::FitsSnapshotRegion(address, length) && psx::HostPointer(address) == base) ? address
                                                                                           : 0U;
}

std::uint32_t Symbol(const char* name)
{
    for (const auto& table : kModTables)
    {
        const auto* data = DataTables_Find(table.row);
        if (data != nullptr && std::string_view(name) == table.symbol && data->valid == nullptr)
        {
            return RegisterGlobalAddr(data->base,
                                      static_cast<std::size_t>(data->count) * data->size);
        }
    }
    for (int i = 0;; ++i)
    {
        const char* gname = nullptr;
        void* gptr = nullptr;
        std::size_t gsize = 0;
        if (ModNamedGlobalAt(i, &gname, &gptr, &gsize) == 0)
        {
            break;
        }
        if (std::string_view(name) == gname)
        {
            return RegisterGlobalAddr(gptr, gsize);
        }
    }
    return 0;
}

std::uint32_t SymbolAt(int index, const char** out_name)
{
    if (out_name == nullptr || index < 0)
    {
        return 0;
    }
    int seen = 0;
    for (const auto& table : kModTables)
    {
        const auto* data = DataTables_Find(table.row);
        if (data != nullptr && data->valid == nullptr)
        {
            if (seen == index)
            {
                *out_name = table.symbol;
                return RegisterGlobalAddr(data->base,
                                          static_cast<std::size_t>(data->count) * data->size);
            }
            ++seen;
        }
    }
    for (int i = 0;; ++i)
    {
        const char* gname = nullptr;
        void* gptr = nullptr;
        std::size_t gsize = 0;
        if (ModNamedGlobalAt(i, &gname, &gptr, &gsize) == 0)
        {
            break;
        }
        if (seen == index)
        {
            *out_name = gname;
            return RegisterGlobalAddr(gptr, gsize);
        }
        ++seen;
    }
    *out_name = nullptr;
    return 0;
}

int TableInfo(const char* name, int* out_count, int* out_row_size)
{
    if (name == nullptr)
    {
        return 0;
    }
    const std::string_view target(name);
    for (const auto& table : kModTables)
    {
        const auto* data = DataTables_Find(table.row);
        if (data == nullptr)
        {
            continue;
        }
        std::string_view suffix(table.api);
        if (const auto dot = suffix.find('.'); dot != std::string_view::npos)
        {
            suffix.remove_prefix(dot + 1U);
        }
        if (suffix == "abilities")
        {
            suffix = "spells";
        }
        else if (suffix == "armors")
        {
            suffix = "armor";
        }
        else if (suffix == "level_growth")
        {
            suffix = "growth";
        }
        if (suffix == target || table.api == target)
        {
            if (out_count != nullptr)
            {
                *out_count = static_cast<int>(data->count);
            }
            if (out_row_size != nullptr)
            {
                *out_row_size = static_cast<int>(data->size);
            }
            return 1;
        }
    }
    return 0;
}

std::uint8_t* ScriptMemoryEx(std::uint32_t address, std::uint32_t size, int full_ram)
{
    if (!psx::FitsSnapshotRegion(address, size))
    {
        return nullptr;
    }
    if (psx::InRam(address))
    {
        if (full_ram != 0 || address - psx::kRamBase < psx::LowGuestRam().size())
        {
            return psx::HostPointer(address);
        }
        return nullptr;
    }
    if (full_ram != 0 && psx::InScratchpad(address))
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
    if (full_ram != 0)
    {
        for (int i = 0;; ++i)
        {
            const char* gname = nullptr;
            void* gptr = nullptr;
            std::size_t gsize = 0;
            if (ModNamedGlobalAt(i, &gname, &gptr, &gsize) == 0)
            {
                break;
            }
            const auto start = RegisterGlobalAddr(gptr, gsize);
            if (start != 0 && address >= start && size <= gsize && address - start <= gsize - size)
            {
                return psx::HostPointer(address);
            }
        }
    }
    return nullptr;
}

std::uint8_t* ScriptMemory(std::uint32_t address, std::uint32_t size)
{
    return ScriptMemoryEx(address, size, 0);
}
}

const modding::v1::ScriptBridge& ScriptServices()
{
    static const modding::v1::ScriptBridge s_bridge{
        &CModHostAdapter::BuildSpecs,
        &BindScripts,
        {&ModView, &ModInventory, &ModCommand, &Symbol, &ScriptMemory, &TableInfo, &SymbolAt,
         &ScriptMemoryEx},
        []
        {
            constexpr std::size_t kFacts = 6;
            std::array<int, kFacts> values{};
            ModVictory(values.data());
            const auto [fallen, wounded, turns, battles, enemies, party] = values;
            return modding::v1::VictoryFacts{fallen, wounded, turns, battles, enemies, party};
        }};
    return s_bridge;
}
}
