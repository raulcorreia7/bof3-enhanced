#include "games/bof3/mods/mod_host_adapter.h"

#include "compat/psx/bus/address_space.h"
#include "engine/core/log/log.h"
#include "engine/modding/script/prototype_graph.h"
#include "engine/modding/script/records.h"
#include "engine/modding/script/runtime.h"
#include "engine/modding/script/vm.h"
#include "games/bof3/extended_state.h"
#include "games/bof3/hooks.h"
#include "games/bof3/mod_hook_table.h"
#include "games/bof3/mods/data_tables.h"
#include "games/bof3/mods/mod_dispatch.h"
#include "games/bof3/mods/mod_records.h"
#include "mod/mod_api.h"
#include "sdk/hooks/bof3_hook_abi.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace bof3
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

std::string CanonicalExpandedTableKey(std::string_view name)
{
    const std::string stripped(StripDataPrefix(name));
    const char* canonical = ModCanonicalTableName(stripped.c_str());
    return canonical != nullptr ? std::string(canonical) : stripped;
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
    if (max_count <= dt.count || dt.size > std::vector<std::uint8_t>{}.max_size() / max_count)
    {
        return 0U;
    }
    return max_count;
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

struct Bof3PrototypeRowRef
{
    std::string canonical_name;
    const DataTable* table = nullptr;
    std::uint32_t index = 0U;
};

bool TryParseRowIndex(std::string_view id, std::uint32_t& out) noexcept
{
    if (id.empty())
    {
        return false;
    }
    std::uint64_t val = 0U;
    for (const char ch : id)
    {
        if (ch < '0' || ch > '9')
        {
            return false;
        }
        val = (val * 10U) + static_cast<std::uint64_t>(ch - '0');
        if (val > std::numeric_limits<std::uint32_t>::max())
        {
            return false;
        }
    }
    out = static_cast<std::uint32_t>(val);
    return true;
}

const DataTable* FindBof3DataTableByCanonical(std::string_view canonical) noexcept
{
    for (const ModTable& table : kModTables)
    {
        const char* api_canon = ModCanonicalTableName(table.api);
        if (api_canon != nullptr && std::string_view(api_canon) == canonical)
        {
            return DataTables_Find(table.row);
        }
    }
    return nullptr;
}

std::optional<Bof3PrototypeRowRef> ResolveBof3PrototypeRow(std::string_view category,
                                                           std::string_view id)
{
    std::uint32_t index = 0U;
    if (!TryParseRowIndex(id, index))
    {
        return std::nullopt;
    }
    const std::string cat_str(category);
    const char* canon_ptr = ModCanonicalTableName(cat_str.c_str());
    const std::string canonical = canon_ptr != nullptr ? std::string(canon_ptr) : cat_str;
    const DataTable* table = FindBof3DataTableByCanonical(canonical);
    if (table == nullptr || table->base == nullptr || index >= table->count)
    {
        return std::nullopt;
    }
    return Bof3PrototypeRowRef{
        .canonical_name = canonical,
        .table = table,
        .index = index,
    };
}

std::optional<std::int64_t> PrototypeValueAsExactInt(const modding::PrototypeValue& val) noexcept
{
    if (const auto* i = std::get_if<std::int64_t>(&val.data))
    {
        return *i;
    }
    if (const auto* d = std::get_if<double>(&val.data))
    {
        constexpr double kMaxExact = 9007199254740992.0;
        if (std::isfinite(*d) && std::trunc(*d) == *d && *d >= -kMaxExact && *d <= kMaxExact)
        {
            return static_cast<std::int64_t>(*d);
        }
    }
    return std::nullopt;
}

std::expected<std::vector<std::uint8_t>, std::string>
BuildValidatedBof3Row(const Bof3PrototypeRowRef& ref, const modding::PrototypeTable& fields)
{
    const void* original = DataTables_OriginalRow(ref.table, ref.index);
    if (original == nullptr)
    {
        return std::unexpected(
            std::format("retail backup unavailable for {}[{}]", ref.canonical_name, ref.index));
    }
    ModRecord record{};
    if (ModView(ref.canonical_name.c_str(), static_cast<int>(ref.index), &record) == 0 ||
        record.row == nullptr || record.size != ref.table->size)
    {
        return std::unexpected(
            std::format("record layout unavailable for {}[{}]", ref.canonical_name, ref.index));
    }
    std::vector<std::uint8_t> buffer(ref.table->size);
    std::memcpy(buffer.data(), original, ref.table->size);

    const auto* row_base = static_cast<const std::uint8_t*>(record.row);
    const std::span<const ModField> schema(record.fields, record.count);
    for (const auto& [key, val] : fields)
    {
        const auto field_it = std::ranges::find(schema, std::string_view(key), &ModField::name);
        if (field_it == schema.end() || field_it->minimum > field_it->maximum)
        {
            continue;
        }
        const auto integer = PrototypeValueAsExactInt(val);
        if (!integer)
        {
            return std::unexpected(std::format("field '{}' on {}[{}] must be an integer", key,
                                               ref.canonical_name, ref.index));
        }
        if (*integer < field_it->minimum || *integer > field_it->maximum)
        {
            return std::unexpected(std::format("field '{}' on {}[{}] out of range [{}, {}]", key,
                                               ref.canonical_name, ref.index, field_it->minimum,
                                               field_it->maximum));
        }
        const auto* addr = static_cast<const std::uint8_t*>(field_it->address);
        if (addr < row_base)
        {
            continue;
        }
        const auto offset = static_cast<std::size_t>(addr - row_base);
        if (offset + field_it->width > buffer.size() ||
            (field_it->width != 1U && field_it->width != 2U &&
             field_it->width != sizeof(std::uint32_t)))
        {
            continue;
        }
        const auto bits = static_cast<std::uint32_t>(*integer);
        std::memcpy(buffer.data() + offset, &bits, field_it->width);
    }
    if (record.valid != nullptr && record.valid(buffer.data()) == 0)
    {
        return std::unexpected(
            std::format("invalid row contents for {}[{}]", ref.canonical_name, ref.index));
    }
    return buffer;
}

std::expected<void, std::string> ValidateBof3Prototype(std::string_view category,
                                                       std::string_view id,
                                                       const modding::PrototypeTable& fields)
{
    if (HookSystem::IsVanillaMode())
    {
        return {};
    }
    const auto ref = ResolveBof3PrototypeRow(category, id);
    if (!ref)
    {
        return {};
    }
    auto built = BuildValidatedBof3Row(*ref, fields);
    if (!built)
    {
        return std::unexpected(std::move(built.error()));
    }
    return {};
}

bool BindScripts(modding::IModRuntime* runtime)
{
    static std::unique_ptr<ModHostAdapter> s_adapter;
    s_adapter.reset();
    DataTables_RestoreAll();
    if (runtime == nullptr || HookSystem::IsVanillaMode())
    {
        ModReset();
        return true;
    }
    s_adapter = std::make_unique<ModHostAdapter>(*runtime);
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

ModHostAdapter::ModHostAdapter(modding::IModRuntime& runtime) : m_runtime(runtime)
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
    for (const ModHook& hook : kModHooks)
    {
        auto& table = hook.kind == MOD_HOOK_EVENT ? m_event_hook_ids : m_value_hook_ids;
        if (table.size() <= hook.id)
        {
            table.resize(static_cast<std::size_t>(hook.id) + 1U, -1);
        }
        table[hook.id] = m_runtime.ResolveHookId(hook.api);
    }
    for (const ModHook& hook : kModFuncs)
    {
        if (m_func_hook_ids.size() <= hook.id)
        {
            m_func_hook_ids.resize(static_cast<std::size_t>(hook.id) + 1U, -1);
        }
        m_func_hook_ids[hook.id] = m_runtime.ResolveHookId(hook.api);
    }
    m_damage_event_id = m_runtime.ResolveHookId("damage");
    m_steal_event_id = m_runtime.ResolveHookId("steal");
    m_overlay_dispatch_id = m_runtime.ResolveHookId("overlay.dispatch");
    m_emi_load_entry_id = m_runtime.ResolveHookId("emi.load_entry");
    PopulateTablesByRow(m_tables_by_row);
}

int ModHostAdapter::ValueHookId(std::uint16_t id) const noexcept
{
    return id < m_value_hook_ids.size() ? m_value_hook_ids[id] : -1;
}

int ModHostAdapter::EventHookId(std::uint16_t id) const noexcept
{
    return id < m_event_hook_ids.size() ? m_event_hook_ids[id] : -1;
}

int ModHostAdapter::FuncHookId(std::uint16_t id) const noexcept
{
    return id < m_func_hook_ids.size() ? m_func_hook_ids[id] : -1;
}

ModHostAdapter::FilterRole ModHostAdapter::RoleForHook(std::uint16_t id) const noexcept
{
    return id < m_filter_roles.size() ? m_filter_roles[id] : FilterRole::None;
}

ModHostAdapter::~ModHostAdapter()
{
    Uninstall();
}

std::vector<modding::HookSpec> ModHostAdapter::BuildSpecs()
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

void ModHostAdapter::OnPrototypeChanged(const modding::PrototypeChange& change)
{
    if (HookSystem::IsVanillaMode())
    {
        return;
    }
    const auto ref = ResolveBof3PrototypeRow(change.category, change.id);
    if (!ref)
    {
        return;
    }
    const std::string key = CanonicalExpandedTableKey(ref->canonical_name);
    const auto expanded_it = m_expanded_tables.find(key);
    const std::size_t row_size = ref->table->size;
    if (change.kind == modding::PrototypeChangeKind::Removed ||
        (change.kind == modding::PrototypeChangeKind::Restored && change.fields == nullptr))
    {
        (void)DataTables_RestoreRow(ref->table, ref->index);
        if (expanded_it != m_expanded_tables.end())
        {
            const std::size_t expanded_count =
                row_size > 0U ? expanded_it->second.size() / row_size : 0U;
            if (ref->index < expanded_count)
            {
                std::memcpy(expanded_it->second.data() +
                                (static_cast<std::size_t>(ref->index) * row_size),
                            static_cast<const std::uint8_t*>(ref->table->base) +
                                (static_cast<std::size_t>(ref->index) * row_size),
                            row_size);
            }
            else
            {
                m_expanded_tables.erase(expanded_it);
                HookSystem::TableCounts::Clear(key);
            }
        }
        return;
    }
    if (change.fields == nullptr)
    {
        return;
    }
    const auto built = BuildValidatedBof3Row(*ref, *change.fields);
    if (!built || built->size() != row_size)
    {
        return;
    }
    DataTables_Backup(ref->table);
    std::memcpy(static_cast<std::uint8_t*>(ref->table->base) +
                    (static_cast<std::size_t>(ref->index) * row_size),
                built->data(), row_size);
    if (expanded_it != m_expanded_tables.end())
    {
        const std::size_t expanded_count =
            row_size > 0U ? expanded_it->second.size() / row_size : 0U;
        if (ref->index < expanded_count)
        {
            std::memcpy(expanded_it->second.data() +
                            (static_cast<std::size_t>(ref->index) * row_size),
                        built->data(), row_size);
        }
        else
        {
            m_expanded_tables.erase(expanded_it);
            HookSystem::TableCounts::Clear(key);
        }
    }
}

void ModHostAdapter::SyncAllPrototypes()
{
    if (HookSystem::IsVanillaMode())
    {
        return;
    }
    modding::PrototypeGraph* graph = m_runtime.Prototypes();
    if (graph == nullptr)
    {
        return;
    }
    graph->VisitAll(
        [this, gen = graph->Generation()](std::string_view category, std::string_view id,
                                          const modding::PrototypeTable& fields)
        {
            const modding::PrototypeChange change{
                .kind = modding::PrototypeChangeKind::Updated,
                .category = std::string(category),
                .id = std::string(id),
                .generation = gen,
                .fields = &fields,
            };
            OnPrototypeChanged(change);
        });
}

bool ModHostAdapter::Install() noexcept
{
    if (HookSystem::IsVanillaMode())
    {
        return false;
    }
    if (!SetModHost(&m_host))
    {
        return false;
    }
    m_installed = true;
    DataTables_BackupAll();
    if (modding::PrototypeGraph* graph = m_runtime.Prototypes(); graph != nullptr)
    {
        graph->SetValidator(&ValidateBof3Prototype);
        m_proto_sub_handle = graph->Subscribe([this](const modding::PrototypeChange& change)
                                              { OnPrototypeChanged(change); });
        SyncAllPrototypes();
    }
    return true;
}

void ModHostAdapter::Uninstall() noexcept
{
    if (m_proto_sub_handle != 0U)
    {
        if (modding::PrototypeGraph* graph = m_runtime.Prototypes(); graph != nullptr)
        {
            graph->Unsubscribe(m_proto_sub_handle);
            graph->SetValidator({});
        }
        m_proto_sub_handle = 0U;
    }
    if (m_installed && InstalledModHost() == &m_host)
    {
        SetModHost(nullptr);
    }
    for (const auto& [key, _] : m_expanded_tables)
    {
        HookSystem::TableCounts::Clear(key);
    }
    m_expanded_tables.clear();
    if (m_installed)
    {
        DataTables_RestoreAll();
    }
    m_installed = false;
}

Bof3HookResult ModHostAdapter::DispatchGeneric(const Bof3HookEvent& event, Bof3HookPayload& payload)
{
    if (HookSystem::IsVanillaMode() || event.abi_version != BOF3_HOOK_ABI_VERSION ||
        event.name == nullptr)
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

Bof3HookResult ModHostAdapter::OnGenericDispatch(void* registry, const Bof3HookEvent* event,
                                                 Bof3HookPayload* payload)
{
    if (registry == nullptr || event == nullptr || payload == nullptr)
    {
        return BOF3_HOOK_ERROR;
    }
    return static_cast<ModHostAdapter*>(registry)->DispatchGeneric(*event, *payload);
}

std::int64_t ModHostAdapter::OnFilter(void* context, const ModHook* hook, std::int64_t value,
                                      const std::int64_t* args, std::int64_t low, std::int64_t high)
{
    auto& self = *static_cast<ModHostAdapter*>(context);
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
    const int flat_id = self.ValueHookId(hook->id);
    const auto result =
        flat_id >= 0 ? self.m_runtime.FilterById(flat_id, hook->api, value, arg_span, low, high)
                     : self.m_runtime.Filter(hook->api, value, arg_span, low, high);
    if (role == FilterRole::Damage || role == FilterRole::StealChance)
    {
        std::array<std::int64_t, MOD_HOOK_MAX_ARGS + 1> event{result};
        std::ranges::copy(arg_span, event.begin() + 1);
        const int extra_id =
            role == FilterRole::Damage ? self.m_damage_event_id : self.m_steal_event_id;
        const std::string_view extra_api = role == FilterRole::Damage ? "damage" : "steal";
        if (extra_id >= 0)
        {
            (void)self.m_runtime.NotifyById(extra_id, extra_api,
                                            std::span(event).first(arg_span.size() + 1), false);
        }
        else
        {
            (void)self.m_runtime.Notify(extra_api, std::span(event).first(arg_span.size() + 1),
                                        false);
        }
    }
    return result;
}

int ModHostAdapter::OnNotify(void* context, const ModHook* hook, const std::int64_t* args)
{
    auto& self = *static_cast<ModHostAdapter*>(context);
    const std::span<const std::int64_t> arg_span = HookArgSpan(hook, args);
    const int flat_id = self.EventHookId(hook->id);
    const bool cancelled =
        flat_id >= 0 ? self.m_runtime.NotifyById(flat_id, hook->api, arg_span, hook->cancel != 0U)
                     : self.m_runtime.Notify(hook->api, arg_span, hook->cancel != 0U);
    return cancelled ? 1 : 0;
}

void ModHostAdapter::OnReject([[maybe_unused]] void* context, const ModHook* hook,
                              std::int64_t result)
{
    core::Log::Warn("mods", "hook={} rejected result={} (check range or cancellation support)",
                    hook->api, result);
}

std::uint32_t ModHostAdapter::OnRows(void* context, std::uint16_t row, const ModRowOverride** out)
{
    auto& self = *static_cast<ModHostAdapter*>(context);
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

void ModHostAdapter::OnRejectRows([[maybe_unused]] void* context, std::uint16_t row)
{
    core::Log::Warn("mods", "table={} rejected rows (check index, byte size and stock entries)",
                    row);
}

int ModHostAdapter::OnFuncCall(void* context, const ModHook* hook, std::int32_t* out_ret,
                               const std::int64_t* args)
{
    auto& self = *static_cast<ModHostAdapter*>(context);
    const int flat_id = self.FuncHookId(hook->id);
    const bool has_func = flat_id >= 0 ? self.m_runtime.HasFuncById(flat_id, hook->api)
                                       : self.m_runtime.HasFunc(hook->api);
    if (!has_func)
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
    auto result =
        flat_id >= 0
            ? self.m_runtime.FuncCallById(flat_id, hook->api, HookArgSpan(hook, args), original)
            : self.m_runtime.FuncCall(hook->api, HookArgSpan(hook, args), original);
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

int ModHostAdapter::OnToggle(void* context, const ModHook* hook)
{
    const auto& self = *static_cast<const ModHostAdapter*>(context);
    return self.m_runtime.Toggle(hook->api);
}

void* ModHostAdapter::OnTableBase(void* context, const char* name,
                                  const volatile void* default_base)
{
    auto& self = *static_cast<ModHostAdapter*>(context);
    auto* fallback = const_cast<void*>(default_base);
    if (name == nullptr)
    {
        return fallback;
    }
    const ModTable* table = TableForHookBaseName(name);
    if (table == nullptr)
    {
        return fallback;
    }
    const std::string key = CanonicalExpandedTableKey(table->api);
    if (const auto cached = self.m_expanded_tables.find(key);
        cached != self.m_expanded_tables.end())
    {
        return cached->second.empty() ? fallback : cached->second.data();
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
    HookSystem::TableCounts::Set(key, static_cast<std::uint32_t>(expanded_count));
    const auto [it, inserted] = self.m_expanded_tables.emplace(key, std::move(expanded));
    (void)inserted;
    return it->second.data();
}

std::int64_t ModHostAdapter::OnCap(void* context, const char* name, std::int64_t default_val)
{
    const auto& self = *static_cast<const ModHostAdapter*>(context);
    return name != nullptr ? self.m_runtime.Cap(name, default_val) : default_val;
}

ModOverlayFn ModHostAdapter::OnOverlayDispatch(void* context, int overlay_id, ModOverlayFn fn)
{
    auto& self = *static_cast<ModHostAdapter*>(context);
    const std::array<std::int64_t, 1> args{overlay_id};
    if (self.m_overlay_dispatch_id >= 0)
    {
        (void)self.m_runtime.NotifyById(self.m_overlay_dispatch_id, "overlay.dispatch", args,
                                        false);
    }
    else
    {
        (void)self.m_runtime.Notify("overlay.dispatch", args, false);
    }
    return fn;
}

int ModHostAdapter::OnScriptOpcode(void* context, void* ctx, int op)
{
    auto& self = *static_cast<ModHostAdapter*>(context);
    const std::uint32_t addr = ctx != nullptr ? psx::PackableGuestAddress(ctx) : 0U;
    return self.m_runtime.ScriptOpcode(op, addr) ? 1 : 0;
}

int ModHostAdapter::OnEmiLoadEntry(void* context, std::uint32_t load_arg, std::uint32_t first_word,
                                   std::uint32_t bytes_left)
{
    auto& self = *static_cast<ModHostAdapter*>(context);
    const std::array<std::int64_t, 3> args{load_arg, first_word, bytes_left};
    const bool cancelled =
        self.m_emi_load_entry_id >= 0
            ? self.m_runtime.NotifyById(self.m_emi_load_entry_id, "emi.load_entry", args, true)
            : self.m_runtime.Notify("emi.load_entry", args, true);
    return cancelled ? 1 : 0;
}

template <typename Dst, typename Src> Dst ConvertEnemyScale(const Src& s) noexcept
{
    Dst out{};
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

bof3::EnemyScaleSpec ToEnemyScale(const modding::ExtendedEnemyScaleSpec& s) noexcept
{
    return ConvertEnemyScale<bof3::EnemyScaleSpec>(s);
}

modding::ExtendedEnemyScaleSpec FromEnemyScale(const bof3::EnemyScaleSpec& s) noexcept
{
    return ConvertEnemyScale<modding::ExtendedEnemyScaleSpec>(s);
}

void SetLimitOp(std::string_view name, std::int64_t value)
{
    if (!bof3::HookSystem::IsVanillaMode())
    {
        bof3::HookSystem::Caps::Set(name, value);
    }
}

void ClearLimitOp(std::string_view name)
{
    if (bof3::HookSystem::IsVanillaMode())
    {
        return;
    }
    if (name.empty())
    {
        bof3::HookSystem::Caps::ClearAll();
    }
    else
    {
        bof3::HookSystem::Caps::Clear(name);
    }
}

void SetTableCountOp(std::string_view name, std::uint32_t count)
{
    if (!bof3::HookSystem::IsVanillaMode())
    {
        bof3::HookSystem::TableCounts::Set(name, count);
    }
}

bool GetEntityOp(std::string_view id, modding::ExtendedEntitySnapshot& out)
{
    if (bof3::HookSystem::IsVanillaMode())
    {
        return false;
    }
    const bof3::ExtendedEntity* e = bof3::ActiveExtendedState().FindEntity(id);
    if (e == nullptr)
    {
        return false;
    }
    out = {e->id,       e->kind,         e->active,    e->stats.hp,    e->stats.max_hp,
           e->stats.ap, e->stats.max_ap, e->stats.exp, e->stats.zenny, e->stats.level};
    return true;
}

void SetEntityOp(const modding::ExtendedEntitySnapshot& spec)
{
    if (bof3::HookSystem::IsVanillaMode() || spec.id.empty())
    {
        return;
    }
    bof3::ExtendedEntity& e = bof3::ActiveExtendedState().UpsertEntity(spec.id, spec.kind);
    e.active = spec.active;
    e.stats.hp = spec.hp;
    e.stats.max_hp = spec.max_hp;
    e.stats.ap = spec.ap;
    e.stats.max_ap = spec.max_ap;
    e.stats.exp = spec.exp;
    e.stats.zenny = spec.zenny;
    e.stats.level = spec.level;
}

void SetEntityAttrOp(std::string_view id, std::string_view key, double value)
{
    if (bof3::HookSystem::IsVanillaMode() || id.empty() || key.empty())
    {
        return;
    }
    bof3::ActiveExtendedState().UpsertEntity(id).stats.SetAttr(key, value);
}

void VisitEntityAttrsOp(std::string_view id, void* ctx, void (*cb)(void*, std::string_view, double))
{
    if (bof3::HookSystem::IsVanillaMode() || cb == nullptr)
    {
        return;
    }
    const bof3::ExtendedEntity* e = bof3::ActiveExtendedState().FindEntity(id);
    if (e == nullptr)
    {
        return;
    }
    for (const bof3::ExtendedAttr& attr : e->stats.attrs)
    {
        cb(ctx, attr.key, attr.value);
    }
}

bool RemoveEntityOp(std::string_view id)
{
    return !bof3::HookSystem::IsVanillaMode() && bof3::ActiveExtendedState().RemoveEntity(id);
}

std::size_t EntityCountOp()
{
    return bof3::HookSystem::IsVanillaMode() ? 0U : bof3::ActiveExtendedState().Entities().size();
}

void VisitEntitiesOp(void* ctx, void (*cb)(void*, const modding::ExtendedEntitySnapshot&))
{
    if (bof3::HookSystem::IsVanillaMode() || cb == nullptr)
    {
        return;
    }
    for (const bof3::ExtendedEntity& e : bof3::ActiveExtendedState().Entities())
    {
        const modding::ExtendedEntitySnapshot snap{
            e.id,       e.kind,         e.active,    e.stats.hp,    e.stats.max_hp,
            e.stats.ap, e.stats.max_ap, e.stats.exp, e.stats.zenny, e.stats.level};
        cb(ctx, snap);
    }
}

void ClearEntitiesOp()
{
    if (!bof3::HookSystem::IsVanillaMode())
    {
        bof3::ActiveExtendedState().ClearEntities();
    }
}

void SetEnemyScaleOp(std::int32_t enemy_id, const modding::ExtendedEnemyScaleSpec& spec)
{
    if (bof3::HookSystem::IsVanillaMode())
    {
        return;
    }
    const bof3::EnemyScaleSpec native = ToEnemyScale(spec);
    if (enemy_id < 0)
    {
        bof3::ActiveExtendedState().SetGlobalEnemyScale(native);
    }
    else
    {
        bof3::ActiveExtendedState().SetEnemyScale(static_cast<std::uint32_t>(enemy_id), native);
    }
}

bool GetEnemyScaleOp(std::int32_t enemy_id, modding::ExtendedEnemyScaleSpec& out)
{
    if (bof3::HookSystem::IsVanillaMode())
    {
        return false;
    }
    const bof3::EnemyScaleSpec* found =
        enemy_id < 0
            ? bof3::ActiveExtendedState().GlobalEnemyScale()
            : bof3::ActiveExtendedState().FindEnemyScale(static_cast<std::uint32_t>(enemy_id));
    if (found == nullptr)
    {
        return false;
    }
    out = FromEnemyScale(*found);
    return true;
}

bool ClearEnemyScaleOp(std::int32_t enemy_id)
{
    if (bof3::HookSystem::IsVanillaMode())
    {
        return false;
    }
    if (enemy_id < 0)
    {
        bof3::ActiveExtendedState().ClearAllEnemyScales();
        return true;
    }
    return bof3::ActiveExtendedState().ClearEnemyScale(static_cast<std::uint32_t>(enemy_id));
}

std::size_t QueueEnemySpawnOp(const modding::ExtendedSpawnSpec& spec)
{
    if (bof3::HookSystem::IsVanillaMode())
    {
        return 0U;
    }
    bof3::EnemySpawnRequest req{};
    req.enemy_id = spec.enemy_id;
    req.slot = spec.slot;
    req.x = spec.x;
    req.y = spec.y;
    req.has_scale = spec.has_scale;
    if (spec.has_scale)
    {
        req.scale = ToEnemyScale(spec.scale);
    }
    bof3::ActiveExtendedState().QueueEnemySpawn(req);
    return bof3::ActiveExtendedState().PendingSpawns().size();
}

std::size_t PendingSpawnCountOp()
{
    return bof3::HookSystem::IsVanillaMode() ? 0U
                                             : bof3::ActiveExtendedState().PendingSpawns().size();
}

const modding::ExtendedSdkOps& ExtendedOps() noexcept
{
    static const modding::ExtendedSdkOps s_ops{
        .get_limit = &bof3::HookSystem::Caps::Get,
        .set_limit = &SetLimitOp,
        .clear_limit = &ClearLimitOp,
        .visit_limits = &bof3::HookSystem::Caps::Visit,
        .table_count = &bof3::HookSystem::TableCounts::Get,
        .set_table_count = &SetTableCountOp,
        .has_table_count = &bof3::HookSystem::TableCounts::Has,
        .get_entity = &GetEntityOp,
        .set_entity = &SetEntityOp,
        .set_entity_attr = &SetEntityAttrOp,
        .visit_entity_attrs = &VisitEntityAttrsOp,
        .remove_entity = &RemoveEntityOp,
        .entity_count = &EntityCountOp,
        .visit_entities = &VisitEntitiesOp,
        .clear_entities = &ClearEntitiesOp,
        .set_enemy_scale = &SetEnemyScaleOp,
        .get_enemy_scale = &GetEnemyScaleOp,
        .clear_enemy_scale = &ClearEnemyScaleOp,
        .queue_enemy_spawn = &QueueEnemySpawnOp,
        .pending_spawn_count = &PendingSpawnCountOp,
    };
    return s_ops;
}

const modding::ScriptBridge& ScriptServices()
{
    static const modding::ScriptBridge s_bridge{
        &ModHostAdapter::BuildSpecs,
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
