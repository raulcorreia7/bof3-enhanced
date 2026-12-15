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
    RebuildTableCache();
    return true;
}

void CModRuntime::Clear()
{
    m_mods.clear();
    m_merged_rows.clear();
    m_in_func.clear();
}

std::int64_t CModRuntime::Filter(std::string_view api, std::int64_t value,
                                 std::span<const std::int64_t> args, std::int64_t min,
                                 std::int64_t max)
{
    std::int64_t current = value;
    for (const LoadedMod& mod : m_mods)
    {
        if (mod.vm->Disabled() || !mod.vm->HasFilter(api))
        {
            continue;
        }
        if (auto next = mod.vm->Filter(api, current, args, min, max); next)
        {
            current = *next;
        }
    }
    return current;
}

bool CModRuntime::Notify(std::string_view api, std::span<const std::int64_t> args,
                         bool allow_cancel)
{
    bool cancelled = false;
    for (const LoadedMod& mod : m_mods)
    {
        if (mod.vm->Disabled() || !mod.vm->HasEvent(api))
        {
            continue;
        }
        if (auto res = mod.vm->Notify(api, args, allow_cancel); res && *res && allow_cancel)
        {
            cancelled = true;
        }
    }
    return cancelled;
}

FuncCallResult CModRuntime::RunFuncPre(std::string_view api, std::span<const std::int64_t> args)
{
    for (const LoadedMod& mod : m_mods)
    {
        if (mod.vm->Disabled() || !mod.vm->HasFuncPre(api))
        {
            continue;
        }
        if (auto pre = mod.vm->CallFuncPre(api, args); pre && pre->handled)
        {
            return *pre;
        }
    }
    return {};
}

FuncCallResult CModRuntime::RunFuncReplace(std::string_view api, std::span<const std::int64_t> args,
                                           const OriginalFunc& original)
{
    Vm* replacer = nullptr;
    for (const LoadedMod& mod : m_mods)
    {
        if (!mod.vm->Disabled() && mod.vm->HasFuncReplace(api))
        {
            replacer = mod.vm.get();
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

std::int32_t CModRuntime::RunFuncPost(std::string_view api, std::int32_t value,
                                      std::span<const std::int64_t> args)
{
    std::int32_t current = value;
    for (const LoadedMod& mod : m_mods)
    {
        if (mod.vm->Disabled() || !mod.vm->HasFuncPost(api))
        {
            continue;
        }
        if (auto post = mod.vm->CallFuncPost(api, current, args); post)
        {
            current = *post;
        }
    }
    return current;
}

bool CModRuntime::HasFunc(std::string_view api) const
{
    return std::ranges::any_of(m_mods,
                               [api](const LoadedMod& mod)
                               {
                                   return !mod.vm->Disabled() &&
                                          (mod.vm->HasFuncPre(api) || mod.vm->HasFuncReplace(api) ||
                                           mod.vm->HasFuncPost(api));
                               });
}

FuncCallResult CModRuntime::FuncCall(std::string_view api, std::span<const std::int64_t> args,
                                     const OriginalFunc& original)
{
    const std::string key(api);
    if (m_in_func[key])
    {
        return {};
    }
    m_in_func[key] = true;
    FuncCallResult outcome = RunFuncPre(api, args);
    if (!outcome.handled)
    {
        outcome = RunFuncReplace(api, args, original);
    }
    if (outcome.handled)
    {
        outcome.value = RunFuncPost(api, outcome.value, args);
    }
    m_in_func[key] = false;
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
