#include "game/mod_host_adapter.h"

#include "console/bus/address_space.h"
#include "game/data_tables.h"
#include "game/extended_state.h"
#include "game/hooks.h"
#include "game/mod_dispatch.h"
#include "game/mod_hook_table.h"
#include "game/mod_records.h"

#include "api/hooks/bof3_hook_abi.h"
#include "base/log.h"
#include "features/mods/script/runtime.h"
#include "features/mods/script/vm.h"
#include "mod/mod_api.h"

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
void AppendHookKindSpecs(std::vector<modding::HookSpec>& specs, const Range& items,
                         modding::HookKind kind)
{
    for (const ModHook& item : items)
    {
        specs.push_back(modding::HookSpec{.api = item.api, .kind = kind});
    }
}

void AppendTableSpecs(std::vector<modding::HookSpec>& specs)
{
    for (const ModTable& table : kModTables)
    {
        const DataTable* dt = DataTables_Find(table.row);
        specs.push_back(modding::HookSpec{
            .api = table.api,
            .kind = modding::HookKind::Table,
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

Bof3HookResult DispatchGenericFilter(modding::IModRuntime& runtime, std::string_view api,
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

std::span<const std::int64_t> HookArgSpan(const ModHook* hook, const std::int64_t* args) noexcept
{
    if (hook == nullptr || args == nullptr)
    {
        return {};
    }
    return {args, std::min<std::size_t>(hook->argc, MOD_HOOK_MAX_ARGS)};
}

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

constexpr std::string_view kDataPrefix = "data.";

std::string_view StripDataPrefix(std::string_view name) noexcept
{
    if (name.starts_with(kDataPrefix))
    {
        name.remove_prefix(kDataPrefix.size());
    }
    return name;
}

const ModTable* TableForHookBaseName(std::string_view name) noexcept
{
    if (name == "abilities")
    {
        return nullptr;
    }
    const std::string_view expected_suffix = name == "spells" ? "abilities" : name;
    for (const ModTable& table : kModTables)
    {
        const std::string_view api(table.api);
        if (api.starts_with(kDataPrefix) && StripDataPrefix(api) == expected_suffix)
        {
            return &table;
        }
    }
    return nullptr;
}

std::size_t ExpandedRowCount(const DataTable& dt, std::span<const modding::RowOverride> rows)
{
    std::size_t max_count = dt.count;
    for (const modding::RowOverride& entry : rows)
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
                                             std::span<const modding::RowOverride> rows)
{
    const std::size_t max_count = ExpandedRowCount(dt, rows);
    if (max_count == 0U)
    {
        return {};
    }
    std::vector<std::uint8_t> expanded(max_count * dt.size, 0U);
    std::memcpy(expanded.data(), dt.base, static_cast<std::size_t>(dt.count) * dt.size);
    for (const modding::RowOverride& entry : rows)
    {
        if (entry.bytes.size() == dt.size && entry.index < max_count)
        {
            std::memcpy(expanded.data() + (static_cast<std::size_t>(entry.index) * dt.size),
                        entry.bytes.data(), dt.size);
        }
    }
    return expanded;
}

bool ContainsAddressRange(std::uint32_t start, std::size_t length, std::uint32_t address,
                          std::uint32_t size) noexcept
{
    return start != 0U && address >= start && size <= length && address - start <= length - size;
}

template <typename Visitor> bool VisitTableSymbols(Visitor&& visit)
{
    return std::ranges::any_of(kModTables,
                               [&](const auto& table)
                               {
                                   const auto* data = DataTables_Find(table.row);
                                   if (data == nullptr || data->valid != nullptr)
                                   {
                                       return false;
                                   }
                                   const std::size_t length =
                                       static_cast<std::size_t>(data->count) * data->size;
                                   return visit(table.symbol, data->base, length);
                               });
}

template <typename Visitor> bool VisitGlobalSymbols(Visitor&& visit)
{
    for (int i = 0;; ++i)
    {
        const char* gname = nullptr;
        void* gptr = nullptr;
        std::size_t gsize = 0;
        if (ModNamedGlobalAt(i, &gname, &gptr, &gsize) == 0)
        {
            return false;
        }
        if (visit(gname, gptr, gsize))
        {
            return true;
        }
    }
}

template <typename Visitor> bool VisitSymbols(bool include_globals, Visitor&& visit)
{
    if (VisitTableSymbols(visit))
    {
        return true;
    }
    return include_globals && VisitGlobalSymbols(visit);
}

bool BindScripts(modding::IModRuntime* runtime)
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
    if (name == nullptr)
    {
        return 0U;
    }
    const std::string_view target(name);
    std::uint32_t found = 0U;
    (void)VisitSymbols(true,
                       [&](const char* sym_name, void* base, std::size_t length)
                       {
                           if (sym_name != nullptr && target == sym_name)
                           {
                               found = RegisterGlobalAddr(base, length);
                               return true;
                           }
                           return false;
                       });
    return found;
}

std::uint32_t SymbolAt(int index, const char** out_name)
{
    if (out_name == nullptr || index < 0)
    {
        return 0U;
    }
    int seen = 0;
    std::uint32_t found = 0U;
    const bool matched = VisitSymbols(true,
                                      [&](const char* sym_name, void* base, std::size_t length)
                                      {
                                          if (seen == index)
                                          {
                                              *out_name = sym_name;
                                              found = RegisterGlobalAddr(base, length);
                                              return true;
                                          }
                                          ++seen;
                                          return false;
                                      });
    if (!matched)
    {
        *out_name = nullptr;
    }
    return found;
}

int TableInfo(const char* name, int* out_count, int* out_row_size)
{
    if (name == nullptr)
    {
        return 0;
    }
    const char* target_ptr = ModCanonicalTableName(name);
    const std::string_view target(target_ptr != nullptr ? target_ptr : name);
    const ModTable* found = nullptr;
    for (const ModTable& table : kModTables)
    {
        const char* api_canon = ModCanonicalTableName(table.api);
        if (std::string_view(table.api) == name ||
            (api_canon != nullptr && std::string_view(api_canon) == target))
        {
            found = &table;
            break;
        }
    }
    const auto* data = found != nullptr ? DataTables_Find(found->row) : nullptr;
    if (data == nullptr)
    {
        return 0;
    }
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

std::uint8_t* ScriptMemoryEx(std::uint32_t address, std::uint32_t size, int full_ram)
{
    if (!psx::FitsSnapshotRegion(address, size))
    {
        return nullptr;
    }
    if (psx::InRam(address))
    {
        const bool allowed = full_ram != 0 || address - psx::kRamBase < psx::LowGuestRam().size();
        return allowed ? psx::HostPointer(address) : nullptr;
    }
    if (full_ram != 0 && psx::InScratchpad(address))
    {
        return psx::HostPointer(address);
    }
    const bool matched = VisitSymbols(full_ram != 0,
                                      [&](const char* /*sym_name*/, void* base, std::size_t length)
                                      {
                                          const std::uint32_t start =
                                              RegisterGlobalAddr(base, length);
                                          return ContainsAddressRange(start, length, address, size);
                                      });
    return matched ? psx::HostPointer(address) : nullptr;
}

std::uint8_t* ScriptMemory(std::uint32_t address, std::uint32_t size)
{
    return ScriptMemoryEx(address, size, 0);
}
} // namespace

CModHostAdapter::CModHostAdapter(modding::IModRuntime& runtime) : m_runtime(runtime)
{
    m_host = ModHost{
        .magic = MOD_ABI_MAGIC,
        .version = MOD_HOST_VERSION,
        .min_abi_version = MOD_HOST_MIN_ABI_VERSION,
        .edition = MOD_EDITION_ENHANCED,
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
    constexpr auto kRoles = std::to_array<std::pair<std::string_view, FilterRole>>({
        {"party.exp_recipient", FilterRole::ExpRecipient},
        {"party.master_levels", FilterRole::MasterLevels},
        {"battle.damage", FilterRole::Damage},
        {"battle.steal_chance", FilterRole::StealChance},
    });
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

std::vector<modding::HookSpec> CModHostAdapter::BuildSpecs()
{
    std::vector<modding::HookSpec> specs;
    specs.reserve(kModHooks.size() + kModFuncs.size() + kModFixes.size() + kModFeatures.size() +
                  kModTables.size() + 2U);
    for (const ModHook& hook : kModHooks)
    {
        specs.push_back(modding::HookSpec{
            .api = hook.api,
            .kind =
                hook.kind == MOD_HOOK_EVENT ? modding::HookKind::Event : modding::HookKind::Value,
            .cancel = hook.cancel != 0U,
        });
    }
    AppendHookKindSpecs(specs, kModFuncs, modding::HookKind::Func);
    AppendHookKindSpecs(specs, kModFixes, modding::HookKind::Fix);
    AppendHookKindSpecs(specs, kModFeatures, modding::HookKind::Feature);
    AppendTableSpecs(specs);
    specs.push_back({.api = "overlay.dispatch", .kind = modding::HookKind::Event});
    specs.push_back({.api = "emi.load_entry", .kind = modding::HookKind::Event, .cancel = true});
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
    for (const auto& [key, _] : m_expanded_tables)
    {
        ClearHookTableCount(key);
    }
    m_expanded_tables.clear();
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
    const std::span<const std::int64_t> arg_span = HookArgSpan(hook, args);
    const FilterRole role = self.RoleForHook(hook->id);
    if (role == FilterRole::ExpRecipient && !arg_span.empty() &&
        ModLocked(static_cast<int>(arg_span[0])) != 0)
    {
        return 0;
    }
    if (role == FilterRole::MasterLevels && arg_span.size() >= 2U)
    {
        const int levels = ModLesson(static_cast<int>(arg_span[0]), static_cast<int>(arg_span[1]));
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
    const std::span<const std::int64_t> arg_span = HookArgSpan(hook, args);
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
    for (const modding::RowOverride& entry : rows)
    {
        if (entry.bytes.size() > std::numeric_limits<std::uint16_t>::max())
        {
            continue;
        }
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
    if (!self.m_runtime.HasFunc(hook->api))
    {
        return 0;
    }
    modding::OriginalFunc original;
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
    auto result = self.m_runtime.FuncCall(hook->api, HookArgSpan(hook, args), original);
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
    const std::size_t expanded_count = ExpandedRowCount(*dt, rows);
    std::vector<std::uint8_t> expanded = BuildExpandedTable(*dt, rows);
    if (expanded.empty() || expanded_count == 0U)
    {
        return fallback;
    }
    SetHookTableCount(key, static_cast<std::uint32_t>(expanded_count));
    const auto [it, inserted] =
        self.m_expanded_tables.emplace(std::string(key), std::move(expanded));
    (void)inserted;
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

game::EnemyScaleSpec ToEnemyScale(const modding::ExtendedEnemyScaleSpec& s) noexcept
{
    game::EnemyScaleSpec out{};
    out.level = {s.level.mult, s.level.flat, s.level.cap};
    out.hp = {s.hp.mult, s.hp.flat, s.hp.cap};
    out.ap = {s.ap.mult, s.ap.flat, s.ap.cap};
    out.power = {s.power.mult, s.power.flat, s.power.cap};
    out.defense = {s.defense.mult, s.defense.flat, s.defense.cap};
    out.agility = {s.agility.mult, s.agility.flat, s.agility.cap};
    out.intelligence = {s.intelligence.mult, s.intelligence.flat, s.intelligence.cap};
    out.phys_out_mult = s.phys_out_mult;
    out.phys_in_mult = s.phys_in_mult;
    out.mag_out_mult = s.mag_out_mult;
    out.mag_in_mult = s.mag_in_mult;
    out.ability_power_mult = s.ability_power_mult;
    out.ap_cost_mult = s.ap_cost_mult;
    out.resistance_overrides = s.resistance_overrides;
    out.hit_rate_delta = s.hit_rate_delta;
    out.evasion_rate_delta = s.evasion_rate_delta;
    out.crit_rate_delta = s.crit_rate_delta;
    out.counter_rate_delta = s.counter_rate_delta;
    out.phase_override = s.phase_override;
    out.exp_mult = s.exp_mult;
    out.zenny_mult = s.zenny_mult;
    out.exp_flat = s.exp_flat;
    out.zenny_flat = s.zenny_flat;
    out.drop_item_id = s.drop_item_id;
    out.drop_rate = s.drop_rate;
    out.steal_item_id = s.steal_item_id;
    out.steal_rate = s.steal_rate;
    return out;
}

modding::ExtendedEnemyScaleSpec FromEnemyScale(const game::EnemyScaleSpec& s) noexcept
{
    modding::ExtendedEnemyScaleSpec out{};
    out.level = {s.level.mult, s.level.flat, s.level.cap};
    out.hp = {s.hp.mult, s.hp.flat, s.hp.cap};
    out.ap = {s.ap.mult, s.ap.flat, s.ap.cap};
    out.power = {s.power.mult, s.power.flat, s.power.cap};
    out.defense = {s.defense.mult, s.defense.flat, s.defense.cap};
    out.agility = {s.agility.mult, s.agility.flat, s.agility.cap};
    out.intelligence = {s.intelligence.mult, s.intelligence.flat, s.intelligence.cap};
    out.phys_out_mult = s.phys_out_mult;
    out.phys_in_mult = s.phys_in_mult;
    out.mag_out_mult = s.mag_out_mult;
    out.mag_in_mult = s.mag_in_mult;
    out.ability_power_mult = s.ability_power_mult;
    out.ap_cost_mult = s.ap_cost_mult;
    out.resistance_overrides = s.resistance_overrides;
    out.hit_rate_delta = s.hit_rate_delta;
    out.evasion_rate_delta = s.evasion_rate_delta;
    out.crit_rate_delta = s.crit_rate_delta;
    out.counter_rate_delta = s.counter_rate_delta;
    out.phase_override = s.phase_override;
    out.exp_mult = s.exp_mult;
    out.zenny_mult = s.zenny_mult;
    out.exp_flat = s.exp_flat;
    out.zenny_flat = s.zenny_flat;
    out.drop_item_id = s.drop_item_id;
    out.drop_rate = s.drop_rate;
    out.steal_item_id = s.steal_item_id;
    out.steal_rate = s.steal_rate;
    return out;
}

const modding::ExtendedSdkOps& ExtendedOps() noexcept
{
    static const modding::ExtendedSdkOps s_ops{
        .get_limit = &game::GetHookCap,
        .set_limit =
            [](std::string_view name, std::int64_t value)
        {
            if (!game::IsVanillaMode())
            {
                game::SetHookCap(name, value);
            }
        },
        .clear_limit =
            [](std::string_view name)
        {
            if (!game::IsVanillaMode())
            {
                if (name.empty())
                {
                    game::ClearAllHookCaps();
                }
                else
                {
                    game::ClearHookCap(name);
                }
            }
        },
        .visit_limits = &game::VisitHookCaps,
        .table_count = &game::GetHookTableCount,
        .set_table_count =
            [](std::string_view name, std::uint32_t count)
        {
            if (!game::IsVanillaMode())
            {
                game::SetHookTableCount(name, count);
            }
        },
        .has_table_count = &game::HasHookTableCount,
        .get_entity = [](std::string_view id, modding::ExtendedEntitySnapshot& out) -> bool
        {
            if (game::IsVanillaMode())
            {
                return false;
            }
            const game::ExtendedEntity* e = game::ActiveExtendedState().FindEntity(id);
            if (e == nullptr)
            {
                return false;
            }
            out = {e->id,       e->kind,         e->active,    e->stats.hp,    e->stats.max_hp,
                   e->stats.ap, e->stats.max_ap, e->stats.exp, e->stats.zenny, e->stats.level};
            return true;
        },
        .set_entity =
            [](const modding::ExtendedEntitySnapshot& spec)
        {
            if (game::IsVanillaMode() || spec.id.empty())
            {
                return;
            }
            game::ExtendedEntity& e = game::ActiveExtendedState().UpsertEntity(spec.id, spec.kind);
            e.active = spec.active;
            e.stats.hp = spec.hp;
            e.stats.max_hp = spec.max_hp;
            e.stats.ap = spec.ap;
            e.stats.max_ap = spec.max_ap;
            e.stats.exp = spec.exp;
            e.stats.zenny = spec.zenny;
            e.stats.level = spec.level;
        },
        .set_entity_attr =
            [](std::string_view id, std::string_view key, double value)
        {
            if (game::IsVanillaMode() || id.empty() || key.empty())
            {
                return;
            }
            game::ActiveExtendedState().UpsertEntity(id).stats.SetAttr(key, value);
        },
        .visit_entity_attrs =
            [](std::string_view id, void* ctx, void (*cb)(void*, std::string_view, double))
        {
            if (game::IsVanillaMode() || cb == nullptr)
            {
                return;
            }
            const game::ExtendedEntity* e = game::ActiveExtendedState().FindEntity(id);
            if (e == nullptr)
            {
                return;
            }
            for (const game::ExtendedAttr& attr : e->stats.attrs)
            {
                cb(ctx, attr.key, attr.value);
            }
        },
        .remove_entity = [](std::string_view id) -> bool
        { return !game::IsVanillaMode() && game::ActiveExtendedState().RemoveEntity(id); },
        .entity_count = []() -> std::size_t
        { return game::IsVanillaMode() ? 0U : game::ActiveExtendedState().Entities().size(); },
        .visit_entities =
            [](void* ctx, void (*cb)(void*, const modding::ExtendedEntitySnapshot&))
        {
            if (game::IsVanillaMode() || cb == nullptr)
            {
                return;
            }
            for (const game::ExtendedEntity& e : game::ActiveExtendedState().Entities())
            {
                const modding::ExtendedEntitySnapshot snap{
                    e.id,       e.kind,         e.active,    e.stats.hp,    e.stats.max_hp,
                    e.stats.ap, e.stats.max_ap, e.stats.exp, e.stats.zenny, e.stats.level};
                cb(ctx, snap);
            }
        },
        .clear_entities =
            []()
        {
            if (!game::IsVanillaMode())
            {
                game::ActiveExtendedState().ClearEntities();
            }
        },
        .set_enemy_scale =
            [](std::int32_t enemy_id, const modding::ExtendedEnemyScaleSpec& spec)
        {
            if (game::IsVanillaMode())
            {
                return;
            }
            const game::EnemyScaleSpec native = ToEnemyScale(spec);
            if (enemy_id < 0)
            {
                game::ActiveExtendedState().SetGlobalEnemyScale(native);
            }
            else
            {
                game::ActiveExtendedState().SetEnemyScale(static_cast<std::uint32_t>(enemy_id),
                                                          native);
            }
        },
        .get_enemy_scale = [](std::int32_t enemy_id, modding::ExtendedEnemyScaleSpec& out) -> bool
        {
            if (game::IsVanillaMode())
            {
                return false;
            }
            const game::EnemyScaleSpec* found = enemy_id < 0
                                                    ? game::ActiveExtendedState().GlobalEnemyScale()
                                                    : game::ActiveExtendedState().FindEnemyScale(
                                                          static_cast<std::uint32_t>(enemy_id));
            if (found == nullptr)
            {
                return false;
            }
            out = FromEnemyScale(*found);
            return true;
        },
        .clear_enemy_scale = [](std::int32_t enemy_id) -> bool
        {
            if (game::IsVanillaMode())
            {
                return false;
            }
            if (enemy_id < 0)
            {
                game::ActiveExtendedState().ClearAllEnemyScales();
                return true;
            }
            return game::ActiveExtendedState().ClearEnemyScale(
                static_cast<std::uint32_t>(enemy_id));
        },
        .queue_enemy_spawn = [](const modding::ExtendedSpawnSpec& spec) -> std::size_t
        {
            if (game::IsVanillaMode())
            {
                return 0U;
            }
            game::EnemySpawnRequest req{};
            req.enemy_id = spec.enemy_id;
            req.slot = spec.slot;
            req.x = spec.x;
            req.y = spec.y;
            req.has_scale = spec.has_scale;
            if (spec.has_scale)
            {
                req.scale = ToEnemyScale(spec.scale);
            }
            game::ActiveExtendedState().QueueEnemySpawn(req);
            return game::ActiveExtendedState().PendingSpawns().size();
        },
        .pending_spawn_count = []() -> std::size_t
        { return game::IsVanillaMode() ? 0U : game::ActiveExtendedState().PendingSpawns().size(); },
    };
    return s_ops;
}

const modding::ScriptBridge& ScriptServices()
{
    static const modding::ScriptBridge s_bridge{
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
            return modding::VictoryFacts{fallen, wounded, turns, battles, enemies, party};
        },
        &ExtendedOps()};
    return s_bridge;
}
}
