#include "features/mods/v1/runtime.h"

#include "features/mods/v1/vm.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace modding::v1
{
namespace
{

constexpr std::uint64_t kFnvOffset = 14695981039346656037ULL;
constexpr std::uint64_t kFnvPrime = 1099511628211ULL;
constexpr std::uint8_t kHashSeparator = 0xFFU;
constexpr std::uint16_t kByteMask = 0xFFU;
constexpr unsigned kByteShift = 8U;

void HashBytes(std::uint64_t& hash, std::span<const std::uint8_t> bytes)
{
    for (const std::uint8_t byte : bytes)
    {
        hash ^= byte;
        hash *= kFnvPrime;
    }
}

void HashText(std::uint64_t& hash, std::string_view text)
{
    for (const char ch : text)
    {
        hash ^= static_cast<std::uint8_t>(ch);
        hash *= kFnvPrime;
    }
    hash ^= kHashSeparator;
    hash *= kFnvPrime;
}

}

CModRuntime::CModRuntime(CModRuntime&& other) noexcept
    : m_mods(std::move(other.m_mods)), m_table_apis(std::move(other.m_table_apis)),
      m_merged_rows(std::move(other.m_merged_rows)), m_dispatch(std::move(other.m_dispatch)),
      m_script_opcodes(std::move(other.m_script_opcodes)), m_emit_depth(other.m_emit_depth)
{
    RebindCustomEmitters();
}

CModRuntime& CModRuntime::operator=(CModRuntime&& other) noexcept
{
    if (this != &other)
    {
        m_mods = std::move(other.m_mods);
        m_table_apis = std::move(other.m_table_apis);
        m_merged_rows = std::move(other.m_merged_rows);
        m_dispatch = std::move(other.m_dispatch);
        m_script_opcodes = std::move(other.m_script_opcodes);
        m_emit_depth = other.m_emit_depth;
        RebindCustomEmitters();
    }
    return *this;
}

void CModRuntime::RebindCustomEmitters()
{
    for (LoadedMod& mod : m_mods)
    {
        if (mod.vm)
        {
            mod.vm->SetCustomEventCallback([this](std::string_view event, std::string_view payload)
                                           { EmitCustom(event, payload); });
        }
    }
}

void CModRuntime::EmitCustom(std::string_view event, std::string_view payload)
{
    constexpr unsigned kMaxEmitDepth = 8U;
    if (m_emit_depth >= kMaxEmitDepth || event.empty())
    {
        return;
    }
    ++m_emit_depth;
    for (LoadedMod& mod : m_mods)
    {
        if (mod.vm && !mod.vm->Disabled())
        {
            mod.vm->DeliverCustom(event, payload);
        }
    }
    --m_emit_depth;
}

void CModRuntime::RegisterTableSpecs(std::span<const HookSpec> specs)
{
    for (const HookSpec& spec : specs)
    {
        if (spec.kind == HookKind::Table && !std::ranges::contains(m_table_apis, spec.api))
        {
            m_table_apis.emplace_back(spec.api);
        }
    }
}

std::expected<void, std::string> CModRuntime::AddMod(ModLoadRequest request)
{
    if (request.id.empty())
    {
        return std::unexpected("mod id cannot be empty");
    }
    if (FindVm(request.id) != nullptr)
    {
        return std::unexpected("mod already loaded: " + request.id);
    }
    auto vm = Vm::Create(request.config);
    if (!vm)
    {
        return std::unexpected(std::move(vm.error()));
    }
    RegisterTableSpecs(request.config.specs);
    if (auto loaded = (*vm)->LoadPack(request.id, request.data_source, request.control_source);
        !loaded)
    {
        return loaded;
    }
    m_mods.push_back(LoadedMod{
        .id = std::move(request.id), .version = std::move(request.version), .vm = std::move(*vm)});
    RebindCustomEmitters();
    RebuildDispatchTable();
    RebuildTableCache();
    return {};
}

std::expected<void, std::string> CModRuntime::ReloadMod(ModLoadRequest request)
{
    const auto it = std::ranges::find(m_mods, request.id, &LoadedMod::id);
    if (it == m_mods.end())
    {
        return AddMod(std::move(request));
    }
    CModRuntime next;
    if (auto loaded = next.AddMod(std::move(request)); !loaded)
    {
        return loaded;
    }
    *it = std::move(next.m_mods.front());
    RebindCustomEmitters();
    RebuildDispatchTable();
    RebuildTableCache();
    return {};
}

bool CModRuntime::RemoveMod(std::string_view id)
{
    const auto it = std::ranges::find(m_mods, id, &LoadedMod::id);
    if (it == m_mods.end())
    {
        return false;
    }
    m_mods.erase(it);
    RebuildDispatchTable();
    RebuildTableCache();
    return true;
}

void CModRuntime::Clear()
{
    m_mods.clear();
    m_merged_rows.clear();
    m_dispatch.clear();
    m_script_opcodes.clear();
}

std::int64_t CModRuntime::Filter(std::string_view api, std::int64_t value,
                                 std::span<const std::int64_t> args, std::int64_t min,
                                 std::int64_t max)
{
    const auto it = m_dispatch.find(api);
    if (it == m_dispatch.end() || it->second.filters.empty())
    {
        return value;
    }
    std::int64_t current = value;
    for (Vm* vm : it->second.filters)
    {
        if (vm->Disabled())
        {
            continue;
        }
        if (auto next = vm->Filter(api, current, args, min, max); next)
        {
            current = *next;
        }
    }
    return current;
}

bool CModRuntime::Notify(std::string_view api, std::span<const std::int64_t> args,
                         bool allow_cancel)
{
    const auto it = m_dispatch.find(api);
    if (it == m_dispatch.end() || it->second.events.empty())
    {
        return false;
    }
    bool cancelled = false;
    for (Vm* vm : it->second.events)
    {
        if (vm->Disabled())
        {
            continue;
        }
        if (auto res = vm->Notify(api, args, allow_cancel); res && *res && allow_cancel)
        {
            cancelled = true;
        }
    }
    return cancelled;
}

FuncCallResult CModRuntime::RunFuncPre(const HookDispatchSlot& slot, std::string_view api,
                                       std::span<const std::int64_t> args)
{
    for (Vm* vm : slot.func_pre)
    {
        if (vm->Disabled())
        {
            continue;
        }
        if (auto pre = vm->CallFuncPre(api, args); pre && pre->handled)
        {
            return *pre;
        }
    }
    return {};
}

FuncCallResult CModRuntime::RunFuncReplace(const HookDispatchSlot& slot, std::string_view api,
                                           std::span<const std::int64_t> args,
                                           const OriginalFunc& original)
{
    Vm* replacer = nullptr;
    for (Vm* vm : slot.func_replace)
    {
        if (!vm->Disabled())
        {
            replacer = vm;
        }
    }
    if (replacer != nullptr)
    {
        if (auto rep = replacer->CallFuncReplace(api, args, original); rep && rep->handled)
        {
            return *rep;
        }
        return {};
    }
    if (original)
    {
        return FuncCallResult{.handled = true, .value = original(args)};
    }
    return {};
}

std::int32_t CModRuntime::RunFuncPost(const HookDispatchSlot& slot, std::string_view api,
                                      std::int32_t value, std::span<const std::int64_t> args)
{
    std::int32_t current = value;
    for (Vm* vm : slot.func_post)
    {
        if (vm->Disabled())
        {
            continue;
        }
        if (auto post = vm->CallFuncPost(api, current, args); post)
        {
            current = *post;
        }
    }
    return current;
}

bool CModRuntime::HasFunc(std::string_view api) const
{
    const auto it = m_dispatch.find(api);
    if (it == m_dispatch.end())
    {
        return false;
    }
    const HookDispatchSlot& slot = it->second;
    const auto active = [](const std::vector<Vm*>& vms)
    { return std::ranges::any_of(vms, [](const Vm* vm) { return !vm->Disabled(); }); };
    return active(slot.func_pre) || active(slot.func_replace) || active(slot.func_post);
}

FuncCallResult CModRuntime::FuncCall(std::string_view api, std::span<const std::int64_t> args,
                                     const OriginalFunc& original)
{
    const auto it = m_dispatch.find(api);
    if (it == m_dispatch.end())
    {
        return original ? FuncCallResult{.handled = true, .value = original(args)}
                        : FuncCallResult{};
    }
    HookDispatchSlot& slot = it->second;
    if (slot.in_func)
    {
        return {};
    }
    slot.in_func = true;
    FuncCallResult outcome = RunFuncPre(slot, api, args);
    if (!outcome.handled)
    {
        outcome = RunFuncReplace(slot, api, args, original);
    }
    if (outcome.handled)
    {
        outcome.value = RunFuncPost(slot, api, outcome.value, args);
    }
    slot.in_func = false;
    return outcome;
}

int CModRuntime::Toggle(std::string_view api) const
{
    int state = -1;
    for (const LoadedMod& mod : m_mods)
    {
        if (mod.vm->Disabled())
        {
            continue;
        }
        if (const std::optional<bool> value = mod.vm->Toggle(api); value)
        {
            state = *value ? 1 : 0;
        }
    }
    return state;
}

std::int64_t CModRuntime::Cap(std::string_view name, std::int64_t default_val) const
{
    std::int64_t current = default_val;
    for (const LoadedMod& mod : m_mods)
    {
        if (mod.vm->Disabled())
        {
            continue;
        }
        if (const std::optional<std::int64_t> value = mod.vm->Cap(name); value)
        {
            current = *value;
        }
    }
    return current;
}

bool CModRuntime::ScriptOpcode(int op, std::uint32_t ctx_addr)
{
    const auto it = m_script_opcodes.find(op);
    if (it == m_script_opcodes.end() || it->second.empty())
    {
        return false;
    }
    for (Vm* vm : it->second)
    {
        if (vm->Disabled())
        {
            continue;
        }
        if (auto res = vm->CallScriptOpcode(op, ctx_addr); res && *res)
        {
            return true;
        }
    }
    return false;
}

std::span<const RowOverride> CModRuntime::Rows(std::string_view table_api) const
{
    const auto it = m_merged_rows.find(table_api);
    if (it == m_merged_rows.end())
    {
        return {};
    }
    return it->second;
}

std::string CModRuntime::ActiveModDigest() const
{
    if (m_mods.empty())
    {
        return {};
    }
    std::uint64_t hash = kFnvOffset;
    for (const LoadedMod& mod : m_mods)
    {
        HashText(hash, mod.id);
        HashText(hash, mod.version);
    }
    for (const auto& [table, rows] : m_merged_rows)
    {
        HashText(hash, table);
        for (const RowOverride& row : rows)
        {
            const auto idx_lo = static_cast<std::uint8_t>(row.index & kByteMask);
            const auto idx_hi = static_cast<std::uint8_t>((row.index >> kByteShift) & kByteMask);
            const std::array<std::uint8_t, 2> idx_bytes{idx_lo, idx_hi};
            HashBytes(hash, idx_bytes);
            HashBytes(hash, row.bytes);
        }
    }
    return std::format("{:016x}", hash);
}

Vm* CModRuntime::FindVm(std::string_view id) const
{
    const auto it = std::ranges::find(m_mods, id, &LoadedMod::id);
    return it == m_mods.end() ? nullptr : it->vm.get();
}

void CModRuntime::RebuildDispatchTable()
{
    m_dispatch.clear();
    m_script_opcodes.clear();
    const auto add = [this](const std::vector<std::string_view>& apis,
                            std::vector<Vm*> HookDispatchSlot::* slot, Vm* vm)
    {
        for (const std::string_view api : apis)
        {
            (m_dispatch[std::string(api)].*slot).push_back(vm);
        }
    };
    for (const LoadedMod& mod : m_mods)
    {
        Vm* vm = mod.vm.get();
        const RegisteredHookSummary hooks = vm->RegisteredHooks();
        add(hooks.filters, &HookDispatchSlot::filters, vm);
        add(hooks.events, &HookDispatchSlot::events, vm);
        add(hooks.func_pre, &HookDispatchSlot::func_pre, vm);
        add(hooks.func_replace, &HookDispatchSlot::func_replace, vm);
        add(hooks.func_post, &HookDispatchSlot::func_post, vm);
        for (const int op : hooks.script_opcodes)
        {
            m_script_opcodes[op].push_back(vm);
        }
    }
}

void CModRuntime::RebuildTableCache()
{
    m_merged_rows.clear();
    for (const std::string& table : m_table_apis)
    {
        std::map<std::uint16_t, std::vector<std::uint8_t>> by_index;
        for (const LoadedMod& mod : m_mods)
        {
            for (const RowOverride& row : mod.vm->DataOverrides(table))
            {
                by_index[row.index] = row.bytes;
            }
        }
        if (by_index.empty())
        {
            continue;
        }
        std::vector<RowOverride> merged;
        merged.reserve(by_index.size());
        for (auto& [idx, bytes] : by_index)
        {
            merged.push_back(RowOverride{.index = idx, .bytes = std::move(bytes)});
        }
        m_merged_rows.emplace(table, std::move(merged));
    }
}

}
