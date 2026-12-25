#include "features/mods/script/runtime.h"

#include "features/mods/script/vm.h"

#include <algorithm>
#include <array>
#include <cstddef>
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

namespace modding
{
namespace
{

constexpr std::uint64_t kRuntimeFnvOffset = 14695981039346656037ULL;
constexpr std::uint64_t kRuntimeFnvPrime = 1099511628211ULL;
constexpr std::uint8_t kHashSeparator = 0xFFU;
constexpr std::uint16_t kByteMask = 0xFFU;
constexpr unsigned kByteShift = 8U;

void HashBytes(std::uint64_t& hash, std::span<const std::uint8_t> bytes)
{
    for (const std::uint8_t byte : bytes)
    {
        hash ^= byte;
        hash *= kRuntimeFnvPrime;
    }
}

void HashText(std::uint64_t& hash, std::string_view text)
{
    for (const char ch : text)
    {
        hash ^= static_cast<std::uint8_t>(ch);
        hash *= kRuntimeFnvPrime;
    }
    hash ^= kHashSeparator;
    hash *= kRuntimeFnvPrime;
}

}

ModScriptRuntime::ModScriptRuntime(ModScriptRuntime&& other) noexcept
    : m_mods(std::move(other.m_mods)), m_table_apis(std::move(other.m_table_apis)),
      m_merged_rows(std::move(other.m_merged_rows)), m_dispatch(std::move(other.m_dispatch)),
      m_script_opcodes(std::move(other.m_script_opcodes)),
      m_data_stage(std::move(other.m_data_stage)), m_emit_depth(other.m_emit_depth),
      m_dispatch_dirty(other.m_dispatch_dirty)
{
    if (!m_data_stage)
    {
        m_data_stage = std::make_unique<DataStageState>();
    }
    RebindCustomEmitters();
}

ModScriptRuntime& ModScriptRuntime::operator=(ModScriptRuntime&& other) noexcept
{
    if (this != &other)
    {
        m_mods = std::move(other.m_mods);
        m_table_apis = std::move(other.m_table_apis);
        m_merged_rows = std::move(other.m_merged_rows);
        m_dispatch = std::move(other.m_dispatch);
        m_script_opcodes = std::move(other.m_script_opcodes);
        m_data_stage = std::move(other.m_data_stage);
        if (!m_data_stage)
        {
            m_data_stage = std::make_unique<DataStageState>();
        }
        m_emit_depth = other.m_emit_depth;
        m_dispatch_dirty = other.m_dispatch_dirty;
        RebindCustomEmitters();
    }
    return *this;
}

void ModScriptRuntime::RebindCustomEmitters()
{
    for (LoadedMod& mod : m_mods)
    {
        if (mod.vm)
        {
            mod.vm->SetCustomEventCallback([this](std::string_view event, std::string_view payload)
                                           { EmitCustom(event, payload); });
            mod.vm->SetHooksChangedCallback([this] { m_dispatch_dirty = true; });
            mod.vm->SetRuntimeQueriesCallback([this] { return LoadedMods(); });
            mod.vm->SetExportCallCallback(
                [this](std::string_view target, std::string_view name, std::string_view args)
                { return CallModExport(target, name, args); });
        }
    }
}

std::vector<ModInfo> ModScriptRuntime::LoadedMods() const
{
    std::vector<ModInfo> out;
    out.reserve(m_mods.size());
    for (const LoadedMod& mod : m_mods)
    {
        out.push_back(ModInfo{.id = mod.id, .version = mod.version});
    }
    return out;
}

std::expected<std::string, std::string>
ModScriptRuntime::CallModExport(std::string_view target_id, std::string_view name,
                                std::string_view encoded_args) const
{
    Vm* target = FindVm(target_id);
    if (target == nullptr || target->Disabled())
    {
        return std::unexpected(std::format("mod '{}' is not loaded or disabled", target_id));
    }
    return target->CallExport(name, encoded_args);
}

void ModScriptRuntime::EmitCustom(std::string_view event, std::string_view payload)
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

void ModScriptRuntime::RegisterTableSpecs(std::span<const HookSpec> specs)
{
    for (const HookSpec& spec : specs)
    {
        if (spec.kind == HookKind::Table && !std::ranges::contains(m_table_apis, spec.api))
        {
            m_table_apis.emplace_back(spec.api);
        }
    }
}

std::unique_ptr<Vm> ModScriptRuntime::CreateConfiguredVm(const ModLoadRequest& request,
                                                         std::string& error)
{
    auto vm = Vm::Create(request.config);
    if (!vm)
    {
        error = std::move(vm.error());
        return nullptr;
    }
    RegisterTableSpecs(request.config.specs);
    (*vm)->SetCustomEventCallback([this](std::string_view event, std::string_view payload)
                                  { EmitCustom(event, payload); });
    (*vm)->SetHooksChangedCallback([this] { m_dispatch_dirty = true; });
    (*vm)->SetRuntimeQueriesCallback([this] { return LoadedMods(); });
    (*vm)->SetExportCallCallback(
        [this](std::string_view target, std::string_view name, std::string_view args)
        { return CallModExport(target, name, args); });
    (*vm)->SetDataStage(m_data_stage.get(), "data");
    return std::move(*vm);
}

namespace
{

std::expected<void, std::string> RunAllDataPasses(Vm& vm, const ModLoadRequest& request,
                                                  DataStageState& stage)
{
    const bool prev_frozen = stage.frozen;
    const DataStageState snapshot = stage;
    stage.frozen = false;
    const auto fail = [&](std::expected<void, std::string> err)
    {
        stage = snapshot;
        vm.ClearDataOverrides();
        return err;
    };
    if (!request.data_source.empty())
    {
        if (auto res = vm.RunStageChunk(request.id + "/data.luau", request.data_source, "data");
            !res)
        {
            return fail(std::move(res));
        }
    }
    if (!request.data_updates_source.empty())
    {
        if (auto res = vm.RunStageChunk(request.id + "/data-updates.luau",
                                        request.data_updates_source, "data-updates");
            !res)
        {
            return fail(std::move(res));
        }
    }
    if (!request.data_final_fixes_source.empty())
    {
        if (auto res = vm.RunStageChunk(request.id + "/data-final-fixes.luau",
                                        request.data_final_fixes_source, "data-final-fixes");
            !res)
        {
            return fail(std::move(res));
        }
    }
    stage.frozen = prev_frozen;
    return {};
}

}

std::expected<void, std::string> ModScriptRuntime::AddMod(ModLoadRequest request)
{
    if (request.id.empty())
    {
        return std::unexpected("mod id cannot be empty");
    }
    if (FindVm(request.id) != nullptr)
    {
        return std::unexpected("mod already loaded: " + request.id);
    }
    std::string error;
    auto vm = CreateConfiguredVm(request, error);
    if (!vm)
    {
        return std::unexpected(std::move(error));
    }
    const DataStageState snapshot = *m_data_stage;
    if (auto data_res = RunAllDataPasses(*vm, request, *m_data_stage); !data_res)
    {
        return data_res;
    }
    m_data_stage->frozen = true;
    if (!request.control_source.empty())
    {
        if (auto loaded =
                vm->RunStageChunk(request.id + "/control.luau", request.control_source, "control");
            !loaded)
        {
            *m_data_stage = snapshot;
            return loaded;
        }
    }
    m_mods.push_back(LoadedMod{
        .id = std::move(request.id), .version = std::move(request.version), .vm = std::move(vm)});
    RebindCustomEmitters();
    RebuildDispatchTable();
    RebuildTableCache();
    return {};
}

std::expected<void, std::string> ModScriptRuntime::ReloadMod(ModLoadRequest request)
{
    const auto it = std::ranges::find(m_mods, request.id, &LoadedMod::id);
    if (it == m_mods.end())
    {
        return AddMod(std::move(request));
    }
    std::string error;
    auto vm = CreateConfiguredVm(request, error);
    if (!vm)
    {
        return std::unexpected(std::move(error));
    }
    const DataStageState snapshot = *m_data_stage;
    if (auto data_res = RunAllDataPasses(*vm, request, *m_data_stage); !data_res)
    {
        return data_res;
    }
    m_data_stage->frozen = true;
    if (!request.control_source.empty())
    {
        if (auto loaded =
                vm->RunStageChunk(request.id + "/control.luau", request.control_source, "control");
            !loaded)
        {
            *m_data_stage = snapshot;
            return loaded;
        }
    }
    it->version = std::move(request.version);
    it->vm = std::move(vm);
    RebindCustomEmitters();
    RebuildDispatchTable();
    RebuildTableCache();
    return {};
}

struct StagedLoadMod
{
    ModLoadRequest request;
    std::unique_ptr<Vm> vm;
    bool alive = true;
};

struct DataStagePass
{
    const char* stage;
    const char* file;
    std::string ModLoadRequest::* source;
};

std::vector<StagedLoadMod> StageRequests(std::vector<ModLoadRequest> requests,
                                         std::vector<ModLoadError>& errors, const auto& create_vm)
{
    std::vector<StagedLoadMod> staged;
    staged.reserve(requests.size());
    for (auto& request : requests)
    {
        if (request.id.empty())
        {
            errors.push_back(ModLoadError{.id = {}, .stage = "init", .message = "empty mod id"});
            continue;
        }
        const bool duplicate = std::ranges::any_of(staged, [&](const StagedLoadMod& entry)
                                                   { return entry.request.id == request.id; });
        if (duplicate)
        {
            errors.push_back(ModLoadError{
                .id = request.id, .stage = "init", .message = "duplicate mod id: " + request.id});
            continue;
        }
        std::string error;
        auto vm = create_vm(request, error);
        if (!vm)
        {
            errors.push_back(
                ModLoadError{.id = request.id, .stage = "init", .message = std::move(error)});
            continue;
        }
        staged.push_back(StagedLoadMod{.request = std::move(request), .vm = std::move(vm)});
    }
    return staged;
}

void RunDataStagePass(const DataStagePass& pass, std::vector<StagedLoadMod>& staged,
                      DataStageState& data_stage, std::vector<ModLoadError>& errors)
{
    for (auto& entry : staged)
    {
        if (!entry.alive)
        {
            continue;
        }
        const std::string& source = entry.request.*pass.source;
        if (source.empty())
        {
            continue;
        }
        const DataStageState snapshot = data_stage;
        auto res = entry.vm->RunStageChunk(entry.request.id + "/" + pass.file, source, pass.stage);
        if (!res)
        {
            data_stage = snapshot;
            entry.vm->ClearDataOverrides();
            entry.alive = false;
            errors.push_back(ModLoadError{
                .id = entry.request.id, .stage = pass.stage, .message = std::move(res.error())});
        }
    }
}

template <typename ModVec>
void CollectControlSources(std::vector<StagedLoadMod>& staged,
                           std::vector<std::pair<std::string, std::string>>& control_sources,
                           ModVec& loaded_mods)
{
    control_sources.reserve(staged.size());
    for (auto& entry : staged)
    {
        if (!entry.alive)
        {
            continue;
        }
        if (!entry.request.control_source.empty())
        {
            control_sources.emplace_back(entry.request.id, std::move(entry.request.control_source));
        }
        loaded_mods.push_back(
            {std::move(entry.request.id), std::move(entry.request.version), std::move(entry.vm)});
    }
}

std::vector<ModLoadError> ModScriptRuntime::LoadAll(std::vector<ModLoadRequest> requests)
{
    Clear();
    std::vector<ModLoadError> errors;
    auto staged = StageRequests(std::move(requests), errors,
                                [this](const ModLoadRequest& req, std::string& err)
                                { return CreateConfiguredVm(req, err); });
    constexpr std::array<DataStagePass, 3> kPasses{
        DataStagePass{"data", "data.luau", &ModLoadRequest::data_source},
        DataStagePass{"data-updates", "data-updates.luau", &ModLoadRequest::data_updates_source},
        DataStagePass{"data-final-fixes", "data-final-fixes.luau",
                      &ModLoadRequest::data_final_fixes_source},
    };
    for (const auto& pass : kPasses)
    {
        RunDataStagePass(pass, staged, *m_data_stage, errors);
    }
    m_data_stage->frozen = true;
    std::vector<std::pair<std::string, std::string>> control_sources;
    CollectControlSources(staged, control_sources, m_mods);
    RebindCustomEmitters();
    for (const auto& [id, source] : control_sources)
    {
        Vm* vm = FindVm(id);
        if (vm == nullptr)
        {
            continue;
        }
        if (auto res = vm->RunStageChunk(id + "/control.luau", source, "control"); !res)
        {
            errors.push_back(
                ModLoadError{.id = id, .stage = "control", .message = std::move(res.error())});
            std::erase_if(m_mods, [&](const LoadedMod& mod) { return mod.id == id; });
        }
    }
    RebuildDispatchTable();
    RebuildTableCache();
    return errors;
}

bool ModScriptRuntime::RemoveMod(std::string_view id)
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

void ModScriptRuntime::Clear()
{
    m_mods.clear();
    m_merged_rows.clear();
    m_dispatch.clear();
    m_script_opcodes.clear();
    if (!m_data_stage)
    {
        m_data_stage = std::make_unique<DataStageState>();
    }
    else
    {
        *m_data_stage = DataStageState{};
    }
}

std::int64_t ModScriptRuntime::Filter(std::string_view api, std::int64_t value,
                                      std::span<const std::int64_t> args, std::int64_t min,
                                      std::int64_t max)
{
    if (m_dispatch_dirty && m_emit_depth == 0U)
    {
        RebuildDispatchTable();
    }
    const auto it = m_dispatch.find(api);
    if (it == m_dispatch.end() || it->second.filters.empty())
    {
        return value;
    }
    const std::vector<Vm*> filters = it->second.filters;
    std::int64_t current = value;
    for (Vm* vm : filters)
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

bool ModScriptRuntime::Notify(std::string_view api, std::span<const std::int64_t> args,
                              bool allow_cancel)
{
    if (m_dispatch_dirty && m_emit_depth == 0U)
    {
        RebuildDispatchTable();
    }
    const auto it = m_dispatch.find(api);
    if (it == m_dispatch.end() || it->second.events.empty())
    {
        return false;
    }
    const std::vector<Vm*> events = it->second.events;
    bool cancelled = false;
    for (Vm* vm : events)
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

FuncCallResult ModScriptRuntime::RunFuncPre(const HookDispatchSlot& slot, std::string_view api,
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

std::int64_t CallReplaceOrNext(Vm* vm, std::string_view api, std::span<const std::int64_t> args,
                               const OriginalFunc& next)
{
    if (const auto res = vm->CallFuncReplace(api, args, next); res && res->handled)
    {
        return res->value;
    }
    return next ? next(args) : 0;
}

FuncCallResult ModScriptRuntime::RunFuncReplace(const HookDispatchSlot& slot, std::string_view api,
                                                std::span<const std::int64_t> args,
                                                const OriginalFunc& original)
{
    std::vector<Vm*> replacers;
    for (Vm* vm : slot.func_replace)
    {
        if (!vm->Disabled())
        {
            replacers.push_back(vm);
        }
    }
    if (replacers.empty())
    {
        return original ? FuncCallResult{.handled = true, .value = original(args)}
                        : FuncCallResult{};
    }
    OriginalFunc chain = original;
    for (std::size_t i = 0; i + 1U < replacers.size(); ++i)
    {
        Vm* prev_vm = replacers[i];
        OriginalFunc next_orig = std::move(chain);
        chain = [prev_vm, api_copy = std::string(api),
                 next = std::move(next_orig)](std::span<const std::int64_t> call_args)
        { return CallReplaceOrNext(prev_vm, api_copy, call_args, next); };
    }
    Vm* outer = replacers.back();
    if (auto rep = outer->CallFuncReplace(api, args, chain); rep && rep->handled)
    {
        return *rep;
    }
    return {};
}

std::int32_t ModScriptRuntime::RunFuncPost(const HookDispatchSlot& slot, std::string_view api,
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

bool ModScriptRuntime::HasFunc(std::string_view api) const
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

FuncCallResult ModScriptRuntime::FuncCall(std::string_view api, std::span<const std::int64_t> args,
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

int ModScriptRuntime::Toggle(std::string_view api) const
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

std::int64_t ModScriptRuntime::Cap(std::string_view name, std::int64_t default_val) const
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

bool ModScriptRuntime::ScriptOpcode(int op, std::uint32_t ctx_addr)
{
    if (m_dispatch_dirty && m_emit_depth == 0U)
    {
        RebuildDispatchTable();
    }
    const auto it = m_script_opcodes.find(op);
    if (it == m_script_opcodes.end() || it->second.empty())
    {
        return false;
    }
    const std::vector<Vm*> handlers = it->second;
    for (Vm* vm : handlers)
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

std::span<const RowOverride> ModScriptRuntime::Rows(std::string_view table_api) const
{
    const auto it = m_merged_rows.find(table_api);
    if (it == m_merged_rows.end())
    {
        return {};
    }
    return it->second;
}

std::string ModScriptRuntime::ActiveModDigest() const
{
    if (m_mods.empty())
    {
        return {};
    }
    std::uint64_t hash = kRuntimeFnvOffset;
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

Vm* ModScriptRuntime::FindVm(std::string_view id) const
{
    const auto it = std::ranges::find(m_mods, id, &LoadedMod::id);
    return it == m_mods.end() ? nullptr : it->vm.get();
}

void ModScriptRuntime::RebuildDispatchTable()
{
    m_dispatch_dirty = false;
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

void ModScriptRuntime::RebuildTableCache()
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
